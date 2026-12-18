#include "BarSpace.h"
#include "ShellVisibility.h"
#include <shellapi.h>
#include <shellscalingapi.h>
#include <dwmapi.h>
#include <algorithm>

namespace lume {
namespace {

constexpr wchar_t windowClass[] = L"Lume.WorkArea.Placeholder.2";
constexpr UINT callback = WM_APP + 73;

APPBARDATA Data(HWND window) {
    APPBARDATA data{};
    data.cbSize = sizeof(data);
    data.hWnd = window;
    return data;
}

// 工作区通知晚到时，系统还可能报告上一次占位前的边界。
// 只看宽度相等会误扣同样宽的第三方工具栏。
bool IncludesPrevious(LONG reported,LONG work,LONG outer,LONG inner) {
    return reported!=outer && (reported==work || (reported==inner && work==outer));
}

// 查询时提交整个目标屏，防止原任务栏比新增空间更高时，矩形相减后为空。
bool Query(HWND window, UINT edge, const MONITORINFO& monitor, const RECT& previous, RECT& area) {
    auto data = Data(window);
    data.uEdge = edge;
    data.rc = monitor.rcMonitor;
    if (!SHAppBarMessage(ABM_QUERYPOS, &data)) return false;
    if (!IntersectRect(&area, &data.rc, &monitor.rcMonitor)) return false;
    // 个别外壳会在结果里扣除调用者上次的占位，不能再次叠加这段高度。
    const LONG ownHeight = previous.bottom - previous.top;
    if (edge == ABE_TOP && IncludesPrevious(area.top,monitor.rcWork.top,previous.top,previous.bottom) &&
        area.top - monitor.rcMonitor.top >= ownHeight) area.top -= ownHeight;
    if (edge == ABE_BOTTOM && IncludesPrevious(area.bottom,monitor.rcWork.bottom,previous.bottom,previous.top) &&
        monitor.rcMonitor.bottom - area.bottom >= ownHeight) area.bottom += ownHeight;
    return !IsRectEmpty(&area);
}

// 只补偿本屏已预留的那一边。顶底栏横向铺满，侧栏只占用两者之间的区域。
void IncludeSide(RECT& area,const MONITORINFO& info,const RECT& previous,bool right) {
    if (IsRectEmpty(&previous) || previous.left<info.rcMonitor.left || previous.right>info.rcMonitor.right)
        return;
    const LONG own=previous.right-previous.left;
    if (right) {
        if (info.rcMonitor.right-area.right>=own &&
            IncludesPrevious(area.right,info.rcWork.right,previous.right,previous.left)) area.right+=own;
    } else if (area.left-info.rcMonitor.left>=own &&
               IncludesPrevious(area.left,info.rcWork.left,previous.left,previous.right)) area.left-=own;
}

// 仅当隐藏任务栏紧邻程序坞时可以共用。其他应用已预留的位置应保持空闲。
LONG SharedBottom(const RECT& screen, LONG edge, bool hidden) {
    if (!hidden || edge >= screen.bottom) return 0;
    auto taskbar = Data(FindWindowW(L"Shell_TrayWnd", nullptr));
    if (SHAppBarMessage(ABM_GETTASKBARPOS, &taskbar)) {
        if (taskbar.uEdge != ABE_BOTTOM) return 0;
    } else if (!taskbar.hWnd || !GetWindowRect(taskbar.hWnd, &taskbar.rc)) {
        return 0;
    }
    const RECT& rect = taskbar.rc;
    if (rect.left >= screen.right || rect.right <= screen.left || rect.bottom < screen.bottom - 2)
        return 0;
    const LONG occupied = screen.bottom - edge;
    const LONG taskHeight = rect.bottom - rect.top;
    // 自动隐藏时系统可能只保留两像素唤出边缘。其他不匹配的高度可能属于第三方栏。
    if (occupied <= 2 || occupied == taskHeight) return occupied;
    return 0;
}

// 只扣回当前仍与本程序的占位吻合的边。其他桌面工具新增的边距保持不变。
RECT WithoutBars(RECT work,RECT menu,RECT dock,RECT side,bool right) {
    if (!IsRectEmpty(&menu) && work.top==menu.bottom) work.top=menu.top;
    if (!IsRectEmpty(&dock) && work.bottom==dock.top) work.bottom=dock.bottom;
    if (!IsRectEmpty(&side)) {
        if (right && work.right==side.left) work.right=side.right;
        if (!right && work.left==side.right) work.left=side.left;
    }
    return work;
}

bool Reposition(HWND window,RECT area) {
    return SetWindowPos(window,nullptr,area.left,area.top,area.right-area.left,area.bottom-area.top,
        SWP_ASYNCWINDOWPOS|SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOOWNERZORDER)!=FALSE;
}

bool Near(RECT a,RECT b,LONG tolerance=2) {
    return std::abs(a.left-b.left)<=tolerance && std::abs(a.right-b.right)<=tolerance &&
           std::abs(a.top-b.top)<=tolerance && std::abs(a.bottom-b.bottom)<=tolerance;
}

} // namespace

BarSpace::~BarSpace() { Restore(); }

RECT BarSpace::Side(HMONITOR screen) const {
    const auto found=std::ranges::find(sides_,screen,&Slot::screen);
    return found==sides_.end()?RECT{}:found->accepted;
}
bool BarSpace::SideReady(HMONITOR screen) const {
    const auto found=std::ranges::find(sides_,screen,&Slot::screen);
    MONITORINFO info{sizeof(info)};
    if (!screen || found==sides_.end() || IsRectEmpty(&found->accepted) ||
        !GetMonitorInfoW(screen,&info) || !EqualRect(&info.rcMonitor,&found->display) ||
        IsRectEmpty(&info.rcWork)) return false;
    return found->right?info.rcWork.right==found->accepted.left:info.rcWork.left==found->accepted.right;
}
bool BarSpace::SideUnavailable(HMONITOR screen) const {
    return std::ranges::any_of(sideChecks_,[&](const auto& c){return c.request.screen==screen && c.unavailable;});
}
bool BarSpace::Right(HMONITOR screen) const {
    const auto found=std::ranges::find(sides_,screen,&Slot::screen);
    return found!=sides_.end() && found->right && !IsRectEmpty(&found->accepted);
}

RECT BarSpace::SideRequest::Proposal(const MONITORINFO& info, RECT available,
                                     const RECT& previous, int dpi) const {
    RECT area{};
    if (!screen || width<=0 || dpi<=0 || !IntersectRect(&area,&available,&info.rcMonitor)) return {};
    IncludeSide(area,info,previous,right);
    const LONG pixels=MulDiv(width,dpi,96);
    if (pixels<=0 || pixels>=area.right-area.left) return {};
    if (right) area.left=area.right-pixels;
    else area.right=area.left+pixels;
    return area;
}

LRESULT CALLBACK BarSpace::Procedure(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        const auto create = reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto self = reinterpret_cast<BarSpace*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (self && msg == callback) {
        if ((w == ABN_POSCHANGED || w == ABN_STATECHANGE) && !self->busy_ &&
            !self->pending_ && self->target_) {
            self->pending_ = !!PostMessageW(self->target_, self->message_, 0, 0);
        }
        return 0;
    }
    if (self && msg == WM_WINDOWPOSCHANGED) {
        const auto pos = reinterpret_cast<WINDOWPOS*>(l);
        constexpr UINT stationary = SWP_NOMOVE | SWP_NOSIZE;
        const auto registered=[window](const Slot& slot){return slot.window==window && slot.registered;};
        if ((pos->flags & stationary) != stationary && (registered(self->menu_) ||
            registered(self->dock_) || std::ranges::any_of(self->sides_,registered))) {
            auto data = Data(window);
            SHAppBarMessage(ABM_WINDOWPOSCHANGED, &data);
        }
    }
    if (msg == WM_CLOSE) return 0;
    return DefWindowProcW(window, msg, w, l);
}

bool BarSpace::Register(Slot& slot, HMONITOR screen, const RECT& display) {
    if (slot.registered) return true;
    if (!slot.window) {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = Procedure;
        wc.lpszClassName = windowClass;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        // 从注册前就将占位窗口放在目标屏，兼容按窗口所在屏幕协商的外壳。
        slot.screen=screen;
        slot.display=display;
        slot.window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
            windowClass, L"", WS_POPUP, display.left, display.top, 1, 1, nullptr, nullptr, wc.hInstance, this);
        if (!slot.window) return false;
    }
    auto data = Data(slot.window);
    data.uCallbackMessage = callback;
    slot.registered = SHAppBarMessage(ABM_NEW, &data) != 0;
    return slot.registered;
}

void BarSpace::Unregister(Slot& slot) {
    if (!slot.registered) return;
    slot.registered = false;
    auto data = Data(slot.window);
    SHAppBarMessage(ABM_REMOVE, &data);
    slot.requested = slot.accepted = {};
}

void BarSpace::Release(Slot& slot) {
    if (slot.anchor) ShellVisibility::Inset(slot.anchor,slot.screen,0);
    Unregister(slot);
    if (slot.window) DestroyWindow(slot.window);
    slot={};
}

bool BarSpace::Position(Slot& slot, UINT edge, const RECT& proposed) {
    if (IsRectEmpty(&proposed)) {
        // 原任务栏预留已足够，取消此前的额外占位。保留注册以接收后续变化。
        if (!IsRectEmpty(&slot.accepted)) Unregister(slot);
        return Register(slot,slot.screen,slot.display);
    }
    // 提交位置本身会再次通知所有应用栏，几何不变时只查询、不提交。
    if (EqualRect(&slot.requested, &proposed)) return true;
    auto data = Data(slot.window);
    data.uEdge = edge;
    data.rc = proposed;
    if (!SHAppBarMessage(ABM_SETPOS, &data) || IsRectEmpty(&data.rc) ||
        MonitorFromRect(&data.rc,MONITOR_DEFAULTTONULL)!=slot.screen) return false;
    const RECT& r = data.rc;
    if (!SetWindowPos(slot.window, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                      SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER)) return false;
    slot.requested = proposed;
    slot.accepted = r;
    return true;
}

bool BarSpace::ApplyBand(Slot& slot,UINT edge,HMONITOR primary,const MONITORINFO& info,
                         int dpi,bool systemHidden,RECT& bounds) {
    RECT area{};
    if (!Register(slot,primary,info.rcMonitor) || !Query(slot.window,edge,info,slot.accepted,area))
        return false;
    const auto side=Side(primary);
    const bool right=Right(primary);
    IncludeSide(area,info,side,right);
    const bool menu=edge==ABE_TOP;
    const LONG height=MulDiv(menu?28:68,dpi,96);
    const LONG shared=menu?0:SharedBottom(info.rcMonitor,area.bottom,systemHidden);
    if (height<=0 || height>=area.bottom-area.top+shared) return false;
    if (menu) area.bottom=area.top+height;
    else area.top=area.bottom-std::max(0L,height-shared);
    if (!menu && !IsRectEmpty(&top_) && area.top<=top_.bottom) return false;
    if (!Position(slot,edge,area) || slot.accepted.bottom-slot.accepted.top!=area.bottom-area.top) return false;
    bounds=IsRectEmpty(&slot.accepted)?area:slot.accepted;
    if (!menu) {
        bounds.bottom=std::min(info.rcMonitor.bottom,bounds.bottom+shared);
        bounds.top=bounds.bottom-height;
    }
    IncludeSide(bounds,info,side,right);
    return true;
}

void BarSpace::ApplySide(const SideRequest& request,HMONITOR primary,int dpi) {
    const auto found=std::ranges::find(sides_,request.screen,&Slot::screen);
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(request.screen,&info)) {
        if (found!=sides_.end()) Release(*found);
        return;
    }
    if (request.screen!=primary) {
        UINT x=96,y=96;
        dpi=SUCCEEDED(GetDpiForMonitor(request.screen,MDT_EFFECTIVE_DPI,&x,&y)) && x ?
            static_cast<int>(x) : 96;
    }
    const LONG pixels=MulDiv(request.width,dpi,96);
    if (pixels<=0 || pixels>=info.rcMonitor.right-info.rcMonitor.left) {
        if (found!=sides_.end()) Release(*found);
        return;
    }
    auto& slot=found==sides_.end()?sides_.emplace_back():*found;
    // 系统任务栏隐藏时，动态注册、注销应用栏会让资源管理器在所有屏幕上重建任务栏。
    // 优先仅更新本屏工作区。有其他同侧工具栏或无法保护恢复时仍交给系统协商。
    if (!slot.window && request.anchor && ShellVisibility::Inset(request.anchor,request.screen,pixels,request.right)) {
        slot.anchor=request.anchor;
        slot.screen=request.screen;
        slot.display=info.rcMonitor;
        slot.right=request.right;
        slot.accepted=info.rcWork;
        if (request.right) {
            slot.accepted.right=info.rcMonitor.right;
            slot.accepted.left=slot.accepted.right-pixels;
        } else {
            slot.accepted.left=info.rcMonitor.left;
            slot.accepted.right=slot.accepted.left+pixels;
        }
        return;
    }
    if (slot.anchor) {
        Release(slot);
        if (!GetMonitorInfoW(request.screen,&info)) return;
    }
    slot.right=request.right;
    const UINT edge=request.right?ABE_RIGHT:ABE_LEFT;
    RECT area{};
    if (!Register(slot,request.screen,info.rcMonitor) ||
        !Query(slot.window,edge,info,slot.accepted,area)) {
        Release(slot);
        return;
    }
    if (request.screen==primary) {
        if (!IsRectEmpty(&top_)) area.top=std::max(area.top,top_.bottom);
        if (!IsRectEmpty(&bottom_)) area.bottom=std::min(area.bottom,bottom_.top);
    }
    const auto proposed=request.Proposal(info,area,slot.accepted,dpi);
    if (IsRectEmpty(&proposed) || !Position(slot,edge,proposed) ||
        slot.accepted.right-slot.accepted.left!=proposed.right-proposed.left) Release(slot);
}

bool BarSpace::CheckSides() {
    // 更新重启时，前一个实例注销应用栏引起的工作区重算可能晚于新实例的首次确认。
    // 逐屏检查真实边界，只有丢失的那一侧需要重新申请。副屏同样要确认。
    bool pending=false;
    for (auto& check:sideChecks_) {
        const auto& request=check.request;
        const auto screen=request.screen;
        if (check.unavailable) continue;
        if (SideReady(screen)) {
            check.retries=0;
            check.retryAt=0;
            continue;
        }
        const auto now=GetTickCount64();
        if (now<check.retryAt) {
            pending=true;
            continue;
        }
        MONITORINFO info{sizeof(info)};
        const bool known=GetMonitorInfoW(screen,&info)!=FALSE;
        const auto previous=Side(screen);
        const bool right=Right(screen);
        const auto found=std::ranges::find(sides_,screen,&Slot::screen);
        check.unavailable=check.retries>=2;
        // 原应用栏的登记本身也可能丢失，不能复用相同矩形的缓存。
        // 隐藏任务栏上的标记保留到补做失败，避免先归还再接管造成闪动。
        if (found!=sides_.end() && (found->window || check.unavailable)) Release(*found);
        if (!check.unavailable) {
            if (known) ApplySide(request,change_.screen,change_.dpi);
            check.retryAt=now+80*++check.retries;
            pending=true;
        }
        std::erase_if(sides_,[](const auto& s){return !s.window && !s.anchor;});
        if (!known || screen!=change_.screen) continue;
        // 仅修正主屏发生变化的横向边界。保留尚未确认的上下栏和首次调整前的外框。
        const auto current=Side(screen);
        if (IsRectEmpty(&current) && !check.unavailable) continue;
        const auto base=WithoutBars(info.rcWork,{},{},previous,right);
        auto next=change_.after;
        if (request.right) next.right=IsRectEmpty(&current)?base.right:current.left;
        else next.left=IsRectEmpty(&current)?base.left:current.right;
        if (!change_.started || !EqualRect(&change_.after,&next)) {
            startupWindows_.clear();
            if (!change_.started || change_.scanned) change_.before=info.rcWork;
            change_.after=next;
            change_.scanned=false;
            if (!change_.started && !EqualRect(&info.rcWork,&next)) change_.started=now;
        }
    }
    return !pending;
}

bool BarSpace::Apply(HWND target, UINT message, int dpi, bool systemHidden,
                     std::span<const SideRequest> sides,bool showMenu,bool showDock,Update update) {
    if (busy_) return false;
    failed_=true;
    if (!target || !message || dpi <= 0) return false;
    const auto primary=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(primary,&monitor)) return false;
    const auto before=monitor.rcWork;
    auto after=WithoutBars(before,menu_.accepted,dock_.accepted,Side(primary),Right(primary));
    target_ = target;
    message_ = message;
    pending_ = false;
    busy_ = true;
    // 先移除失效占位，再协商其他边。变更单屏的请求无需注销其他显示器。
    const auto wanted=[&](HMONITOR screen) -> const SideRequest* {
        const auto it=std::find_if(sides.rbegin(),sides.rend(),[&](const auto& r){return r.screen==screen;});
        return it==sides.rend() || it->width<=0 ? nullptr : &*it;
    };
    for (auto& slot:sides_) {
        MONITORINFO current{sizeof(current)};
        const auto request=wanted(slot.screen);
        // 应用栏需先注销旧边。隐藏任务栏则保留锚点，左右边界可在一次系统调用中同时换位。
        if (!request || (slot.window && slot.right!=request->right) ||
            (slot.anchor && slot.anchor!=request->anchor) || !GetMonitorInfoW(slot.screen,&current) ||
            !EqualRect(&current.rcMonitor,&slot.display)) Release(slot);
    }
    const auto stale=[&](const Slot& slot) {
        return slot.screen!=primary || !EqualRect(&slot.display,&monitor.rcMonitor);
    };
    if (!showMenu || stale(menu_)) Release(menu_);
    if (!showDock || stale(dock_)) Release(dock_);
    top_=bottom_={};
    const bool menuOk=!showMenu || ApplyBand(menu_,ABE_TOP,primary,monitor,dpi,systemHidden,top_);
    if (!menuOk) Release(menu_);
    const bool dockOk=!showDock || ApplyBand(dock_,ABE_BOTTOM,primary,monitor,dpi,systemHidden,bottom_);
    if (!dockOk) Release(dock_);
    // 占位本身会触发工作区变更。重复通知不可重置同一请求的等待时间或重试次数。
    // 显示器变更、外壳重启或用户主动重试时按新请求处理。
    std::vector<SideCheck> previous;
    if (update==Update::Notification) previous.swap(sideChecks_);
    sideChecks_.clear();
    for (const auto& request:sides) {
        if (!request.screen || wanted(request.screen)!=&request) continue;
        const auto prior=std::ranges::find(previous,request,&SideCheck::request);
        if (prior!=previous.end() && (prior->unavailable || prior->retries || !SideReady(request.screen))) {
            sideChecks_.push_back(*prior);
            continue;
        }
        sideChecks_.push_back({request});
        ApplySide(request,primary,dpi);
    }
    std::erase_if(sides_,[](const auto& s){return !s.window && !s.anchor;});
    if (!IsRectEmpty(&menu_.accepted)) after.top=menu_.accepted.bottom;
    if (!IsRectEmpty(&dock_.accepted)) after.bottom=dock_.accepted.top;
    const auto side=Side(primary);
    if (!IsRectEmpty(&side)) {
        if (Right(primary)) after.right=side.left;
        else after.left=side.right;
    }
    // 相同的外壳通知不可重置确认期限或重复提交调整。
    if (change_.screen!=primary || !EqualRect(&monitor.rcMonitor,&change_.display)) {
        adjusted_.clear();
        change_={};
    }
    if (!EqualRect(&change_.after,&after) || (!change_.started && !EqualRect(&before,&after))) {
        startupWindows_.clear();
        // 更新交接时上个实例的工作区可能尚未撤回。先扣回已经吻合的新占位，
        // 即使系统前后报告相同边界，也要检查仍在使用原始工作区的旧窗口。
        const auto from=initialScan_ && !IsRectEmpty(&side)?
            WithoutBars(before,menu_.accepted,dock_.accepted,side,Right(primary)):before;
        change_={primary,monitor.rcMonitor,from,after,dpi,EqualRect(&from,&after)?0:GetTickCount64()};
    } else if (change_.dpi!=dpi) {
        change_.dpi=dpi;
    }
    busy_ = false;
    // 一栏申请失败时仍须确认另一栏的工作区，交由上层仅关闭失败的模块。
    failed_=false;
    return menuOk && dockOk;
}

RECT BarSpace::MaximizedFrame(RECT before,RECT after,RECT bounds,RECT visible,int dpi,bool zoomed) {
    if (dpi<=0 || IsRectEmpty(&before) || IsRectEmpty(&after) || IsRectEmpty(&bounds) ||
        after.right-after.left<320 || after.bottom-after.top<180 || EqualRect(&before,&after)) return {};
    // 可见边框排除系统阴影。桌面合成器的结果可能晚一帧，超出外框时改看实际窗口。
    const int border=MulDiv(16,dpi,96);
    if (IsRectEmpty(&visible) || !Near(visible,bounds,border) || visible.left<bounds.left-1 ||
        (!zoomed && (Near(bounds,before,1) || Near(bounds,after,1))) ||
        visible.top<bounds.top-1 || visible.right>bounds.right+1 || visible.bottom>bounds.bottom+1)
        visible=bounds;
    // 一些自绘窗口不报告最大化。只有像素级贴合工作区时才接管，避免移动普通窗口。
    const int tolerance=zoomed?border:1;
    // 高缩放竖屏的一半宽度可能恰好接近预留侧栏后的宽度。两侧非对称的
    // 大块缺口并非最大化边框，不能把贴靠的窗口误判成只调整了一半的应用。
    const auto left=std::min(std::abs(visible.left-before.left),std::abs(visible.left-after.left));
    const auto right=std::min(std::abs(visible.right-before.right),std::abs(visible.right-after.right));
    if (std::abs(left-right)>std::max(2,MulDiv(3,dpi,96))) return {};
    bool changed=false;
    auto edge=[&](LONG previous,LONG target,LONG current,LONG& outer) {
        const auto oldDistance=std::abs(current-previous),newDistance=std::abs(current-target);
        if (std::min(oldDistance,newDistance)>tolerance) return false;
        if (oldDistance<newDistance) {
            outer+=target-previous;
            changed=true;
        }
        return true;
    };
    if (!edge(before.left,after.left,visible.left,bounds.left) ||
        !edge(before.right,after.right,visible.right,bounds.right) ||
        !edge(before.top,after.top,visible.top,bounds.top) ||
        !edge(before.bottom,after.bottom,visible.bottom,bounds.bottom) || !changed || IsRectEmpty(&bounds))
        return {};
    return bounds;
}

bool BarSpace::Adjusted::Current(HMONITOR screen,RECT& bounds) const {
    DWORD owner{},cloaked{};
    return window && thread && pid && GetWindowThreadProcessId(window,&owner)==thread && owner==pid &&
        IsWindowVisible(window) && !IsIconic(window) && (IsZoomed(window)!=FALSE)==zoomed &&
        (!GetWindow(window,GW_OWNER) || GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_APPWINDOW) &&
        MonitorFromWindow(window,MONITOR_DEFAULTTONULL)==screen &&
        !IsHungAppWindow(window) && SUCCEEDED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) &&
        !cloaked && GetWindowRect(window,&bounds);
}

void BarSpace::FitMaximized(HWND window,bool reviewing) {
    const auto style=GetWindowLongPtrW(window,GWL_STYLE);
    if (!(style&WS_VISIBLE) || style&(WS_CHILD|WS_DISABLED|WS_MINIMIZE) ||
        !(style&(WS_THICKFRAME|WS_MAXIMIZEBOX)) ||
        GetWindowLongPtrW(window,GWL_EXSTYLE)&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_DLGMODALFRAME))
        return;
    Adjusted item{window};
    item.thread=GetWindowThreadProcessId(window,&item.pid);
    item.zoomed=IsZoomed(window)!=FALSE;
    if (item.pid==GetCurrentProcessId() || !item.Current(change_.screen,item.previous)) return;
    RECT visible{};
    if (FAILED(DwmGetWindowAttribute(window,DWMWA_EXTENDED_FRAME_BOUNDS,&visible,sizeof(visible))))
        visible=item.previous;
    // 无边框全屏由全屏策略单独处理，不与应用争抢屏幕。
    const auto& screen=change_.display;
    if ((!item.zoomed || (style&WS_CAPTION)!=WS_CAPTION) && visible.left<=screen.left &&
        visible.top<=screen.top && visible.right>=screen.right && visible.bottom>=screen.bottom) return;
    item.target=MaximizedFrame(change_.before,change_.after,item.previous,visible,change_.dpi,item.zoomed);
    if (initialScan_ && !sideChecks_.empty()) {
        // 有些应用在首轮检查时已贴合新工作区，随后才处理旧实例投递的异步还原。
        // 只记录首轮贴合过新旧工作区的窗口，排除后开的应用及原本普通的窗口。
        const auto reverse=MaximizedFrame(change_.after,change_.before,item.previous,visible,change_.dpi,item.zoomed);
        if (!IsRectEmpty(&item.target) || !IsRectEmpty(&reverse)) startupWindows_.push_back(item);
    }
    RECT current{};
    if (IsRectEmpty(&item.target) || !item.Current(change_.screen,current) || !EqualRect(&current,&item.previous))
        return;
    const auto found=std::ranges::find(adjusted_,window,&Adjusted::window);
    // 外壳可能已替应用改过一条边；从完整目标减去本次工作区变化才是原外框。
    const auto& from=change_.before;
    const auto& to=change_.after;
    item.original={item.target.left+from.left-to.left,item.target.top+from.top-to.top,
                   item.target.right+from.right-to.right,item.target.bottom+from.bottom-to.bottom};
    if (found!=adjusted_.end() && found->pid==item.pid && found->thread==item.thread &&
        found->zoomed==item.zoomed) {
        if (found->waiting && Near(found->target,item.target) && Near(found->previous,item.previous)) return;
        item.original=found->original;
    }
    // 首次接管上下栏时仍须保证已有窗口不会被遮住。仅侧边需要跟随，或旧实例
    // 迟到还原时，个别应用拒绝调整应交给侧栏自动收起，不拆除正常工作的栏。
    item.optional=reviewing || (item.target.top==item.previous.top && item.target.bottom==item.previous.bottom);
    SetLastError(ERROR_SUCCESS);
    if (!Reposition(window,item.target)) {
        // 管理员权限窗口因界面特权隔离拒绝跨权限调整，不因此拆除正常工作的栏。
        if (!item.optional && GetLastError()!=ERROR_ACCESS_DENIED) failed_=true;
        return;
    }
    item.waiting=true;
    if (found==adjusted_.end()) adjusted_.push_back(item);
    else *found=item;
}

bool BarSpace::SettleStartupSides() {
    if (failed_ || busy_) return false;
    // 启动时其他桌面工具可能仍在释放占位。只重开当前仍有请求且已耗尽快重试的边，
    // 不重置尚在等待确认的边，也不重新登记已经就绪的顶栏和程序坞。
    for (auto& check:sideChecks_) {
        if (check.unavailable) check=SideCheck{check.request};
    }
    return Settle();
}

bool BarSpace::Settle(bool verifyWindows) {
    if (failed_ || busy_) return false;
    if (verifyWindows) verifyPending_=true;
    if (!sideChecks_.empty()) {
        busy_=true;
        const bool ready=CheckSides();
        busy_=false;
        if (!ready) return false;
    }
    if (!change_.started) {
        initialScan_=false;
        if (!verifyPending_) return true;
        verifyPending_=false;
        if (startupWindows_.empty()) return true;
        std::vector<Adjusted> candidates;
        candidates.swap(startupWindows_);
        MONITORINFO current{sizeof(current)};
        if (!GetMonitorInfoW(change_.screen,&current) || !EqualRect(&current.rcMonitor,&change_.display) ||
            !EqualRect(&current.rcWork,&change_.after)) return true;
        // 只复核首轮记录一次。线程、进程、屏幕、最大化状态或尺寸改变时仍按原规则退出。
        for (const auto& candidate:candidates) {
            RECT bounds{};
            if (candidate.Current(change_.screen,bounds)) FitMaximized(candidate.window,true);
        }
        if (!std::ranges::any_of(adjusted_,&Adjusted::waiting)) return !failed_;
        change_.started=GetTickCount64();
        change_.scanned=true;
    }
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(change_.screen,&info) || !EqualRect(&info.rcMonitor,&change_.display)) {
        failed_=true;
        return false;
    }
    // 外壳先收到应用栏请求，随后才更新工作区。未确认时不向应用发送位置变更。
    if (EqualRect(&info.rcWork,&change_.after)) {
        if (!change_.scanned) {
            change_.scanned=true;
            change_.started=GetTickCount64();
            if (!EnumWindows([](HWND h,LPARAM data)->BOOL {
                reinterpret_cast<BarSpace*>(data)->FitMaximized(h);
                return TRUE;
            },reinterpret_cast<LPARAM>(this))) failed_=true;
            initialScan_=false;
        }
        bool pending=false;
        const LONG tol=std::max<LONG>(2,MulDiv(2,change_.dpi?change_.dpi:96,96));
        std::erase_if(adjusted_,[&](Adjusted& item) {
            RECT bounds{};
            if (!item.Current(change_.screen,bounds)) return true;
            RECT visible{};
            const bool hasVisible=SUCCEEDED(DwmGetWindowAttribute(item.window,DWMWA_EXTENDED_FRAME_BOUNDS,&visible,sizeof(visible)));
            const bool snappedCell=item.zoomed && hasVisible && !Near(bounds,item.previous,tol) &&
                visible.left>=change_.after.left-tol && visible.top>=change_.after.top-tol &&
                visible.right<=change_.after.right+tol && visible.bottom<=change_.after.bottom+tol &&
                (visible.right-visible.left)*5>=(change_.after.right-change_.after.left)*4 &&
                (visible.bottom-visible.top)*5>=(change_.after.bottom-change_.after.top)*4;
            if (Near(bounds,item.target,tol) || (item.waiting && hasVisible && (Near(visible,change_.after,tol) || snappedCell))) {
                item.waiting=false;
                item.target=bounds;
                return Near(item.original,bounds,tol);
            }
            if (!item.waiting || (!item.zoomed && !Near(bounds,item.previous,tol))) return true;
            if (item.optional && GetTickCount64()-change_.started>=320) {
                // 停止等待，不重复投递。保留未确认标记，退出时按消息顺序抵消迟到的移动。
                return false;
            }
            pending=true;
            return false;
        });
        if (!pending && !failed_) {
            change_.started=0;
            return true;
        }
    }
    if (GetTickCount64()-change_.started>=650) failed_=true;
    return false;
}

void BarSpace::RestoreMaximized() {
    MONITORINFO info{sizeof(info)};
    if (!adjusted_.empty() && GetMonitorInfoW(change_.screen,&info) &&
        EqualRect(&info.rcMonitor,&change_.display)) {
        for (const auto& item:adjusted_) {
            RECT bounds{};
            if (!item.Current(change_.screen,bounds)) continue;
            const auto matches=[](LONG edge,LONG a,LONG b) {
                return std::abs(edge-a)<=2 || std::abs(edge-b)<=2;
            };
            // 某些原生窗口随应用栏注销只还原了一部分边。用户手动调整过的普通窗口保持原状。
            const auto& target=item.target;
            const auto& old=item.original;
            const bool partial=item.zoomed && !Near(bounds,old) &&
                matches(bounds.left,target.left,old.left) && matches(bounds.top,target.top,old.top) &&
                matches(bounds.right,target.right,old.right) && matches(bounds.bottom,target.bottom,old.bottom);
            if (Near(bounds,target) || partial || (item.waiting && Near(bounds,item.previous)))
                Reposition(item.window,old);
        }
    }
    adjusted_.clear();
}

void BarSpace::Restore() {
    busy_ = true;
    target_ = nullptr;
    pending_ = false;
    for (auto& slot:sides_) Release(slot);
    sides_.clear();
    sideChecks_.clear();
    Release(dock_);
    Release(menu_);
    RestoreMaximized();
    startupWindows_.clear();
    initialScan_=true;
    verifyPending_=false;
    change_={};
    failed_=false;
    top_ = bottom_ = {};
    busy_ = false;
}

} // namespace lume
