#include "BarSpace.h"
#include "ShellVisibility.h"
#include <shellapi.h>
#include <shellscalingapi.h>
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

} // namespace

BarSpace::~BarSpace() { Restore(); }

RECT BarSpace::Side(HMONITOR screen) const {
    const auto found=std::ranges::find(sides_,screen,&Slot::screen);
    return found==sides_.end()?RECT{}:found->accepted;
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
        area.top=std::max(area.top,top_.bottom);
        area.bottom=std::min(area.bottom,bottom_.top);
    }
    const auto proposed=request.Proposal(info,area,slot.accepted,dpi);
    if (IsRectEmpty(&proposed) || !Position(slot,edge,proposed) ||
        slot.accepted.right-slot.accepted.left!=proposed.right-proposed.left) Release(slot);
}

bool BarSpace::Apply(HWND target, UINT message, int dpi, bool systemHidden,
                     std::span<const SideRequest> sides) {
    if (busy_ || !target || !message || dpi <= 0) return false;
    const auto primary=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(primary,&monitor)) return false;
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
    if (menu_.window && (menu_.screen!=primary || !EqualRect(&menu_.display,&monitor.rcMonitor))) {
        Release(dock_);
        Release(menu_);
    }
    const auto oldSide=Side(primary);
    const bool oldRight=Right(primary);
    RECT menu{}, dock{};
    if (!Register(menu_,primary,monitor.rcMonitor) || !Register(dock_,primary,monitor.rcMonitor) ||
        !Query(menu_.window, ABE_TOP, monitor, menu_.accepted, menu) ||
        !Query(dock_.window, ABE_BOTTOM, monitor, dock_.accepted, dock)) {
        Restore();
        return false;
    }
    IncludeSide(menu,monitor,oldSide,oldRight);
    IncludeSide(dock,monitor,oldSide,oldRight);
    const LONG height = MulDiv(68, dpi, 96);
    const LONG shared = SharedBottom(monitor.rcMonitor, dock.bottom, systemHidden);
    menu.bottom = menu.top + MulDiv(28, dpi, 96);
    dock.top = dock.bottom - std::max(0L, height - shared);
    if (dock.top <= menu.bottom || !Position(menu_, ABE_TOP, menu) || !Position(dock_, ABE_BOTTOM, dock)) {
        Restore();
        return false;
    }
    top_ = menu_.accepted;
    bottom_ = IsRectEmpty(&dock_.accepted) ? dock : dock_.accepted;
    bottom_.bottom = std::min(monitor.rcMonitor.bottom, bottom_.bottom + shared);
    bottom_.top = bottom_.bottom - height;
    IncludeSide(top_,monitor,oldSide,oldRight);
    IncludeSide(bottom_,monitor,oldSide,oldRight);
    for (const auto& request:sides) {
        if (request.screen && wanted(request.screen)==&request) ApplySide(request,primary,dpi);
    }
    std::erase_if(sides_,[](const auto& s){return !s.window && !s.anchor;});
    busy_ = false;
    return true;
}

void BarSpace::Restore() {
    busy_ = true;
    target_ = nullptr;
    pending_ = false;
    for (auto& slot:sides_) Release(slot);
    sides_.clear();
    Release(dock_);
    Release(menu_);
    top_ = bottom_ = {};
    busy_ = false;
}

} // namespace lume
