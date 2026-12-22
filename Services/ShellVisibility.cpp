#include "ShellVisibility.h"
#include "ShellOwnership.h"
#include "Dpi.h"
#include <dwmapi.h>
#include <shellscalingapi.h>

#include <memory>
#include <algorithm>
#include <string>

namespace lume {
namespace {

constexpr wchar_t ownerKey[] = L"Lume.ShellVisibility.Owner.2";
constexpr wchar_t bottomKey[] = L"Lume.ShellVisibility.Bottom.3";
constexpr wchar_t leftKey[] = L"Lume.ShellVisibility.Left.5";
constexpr wchar_t rightKey[] = L"Lume.ShellVisibility.Right.8";
constexpr wchar_t styleKey[] = L"Lume.ShellVisibility.Style.1";
constexpr wchar_t layerKey[] = L"Lume.ShellVisibility.Layer.1";
constexpr wchar_t colorKey[] = L"Lume.ShellVisibility.Color.1";
constexpr LONG_PTR barMask = WS_EX_LAYERED | WS_EX_TRANSPARENT;
constexpr UINT positionFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE;
constexpr std::wstring_view guardPrefix = L"--shell-guard=";
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
using shell::Release;
using shell::Hide;
using shell::Recovery;

DWORD ProcessOf(HWND window) {
    DWORD pid{};
    if (window) GetWindowThreadProcessId(window, &pid);
    return pid;
}

bool ClassIs(HWND window, std::wstring_view name) {
    wchar_t found[64];
    return window && GetClassNameW(window, found, 64) && name == found;
}

struct Targets {
    HWND taskbar{}, icons{};
    std::vector<HWND> secondary, otherLists;

    template<class F> void Each(F action) const {
        if (icons) action(icons);
        if (taskbar) action(taskbar);
        for (const auto h:secondary) action(h);
        for (const auto h:otherLists) action(h);
    }
};

// 资源管理器可能把桌面视图放在程序管理器或独立的壁纸宿主窗口中。
// 保留负责背景和右键菜单的父窗口，只操作图标列表。
Targets Locate() {
    const HWND shell = GetShellWindow();
    const DWORD pid = ProcessOf(shell);
    if (!pid) return {};
    Targets result;
    HWND bar{};
    while ((bar=FindWindowExW(nullptr,bar,L"Shell_TrayWnd",nullptr))) {
        if (ProcessOf(bar)==pid) {result.taskbar=bar;break;}
    }
    HWND side{};
    while ((side=FindWindowExW(nullptr,side,L"Shell_SecondaryTrayWnd",nullptr)))
        if (ProcessOf(side)==pid) result.secondary.push_back(side);
    // 更换壁纸宿主时，旧列表和新列表可能同时存在。优先使用可见列表，
    // 同时保留其他候选用于回收标记，避免第一个隐藏列表挡住归还路径。
    auto rank=[](HWND item) {
        if (GetPropW(item,ownerKey) && IsWindowVisible(GetParent(item))) return 2;
        return IsWindowVisible(item)?1:0;
    };
    auto lists = [&](HWND host) {
        if (ProcessOf(host) != pid) return;
        HWND view{};
        while ((view=FindWindowExW(host,view,L"SHELLDLL_DefView",nullptr))) {
            if (ProcessOf(view)!=pid) continue;
            HWND icons{};
            while ((icons=FindWindowExW(view,icons,L"SysListView32",nullptr))) {
                if (ProcessOf(icons)!=pid) continue;
                if (!result.icons) result.icons=icons;
                else if (rank(icons)>rank(result.icons)) {
                    result.otherLists.push_back(result.icons);
                    result.icons=icons;
                } else result.otherLists.push_back(icons);
            }
        }
    };
    lists(shell);
    HWND worker{};
    while ((worker = FindWindowExW(nullptr, worker, L"WorkerW", nullptr)))
        if (worker!=shell) lists(worker);
    return result;
}

bool IsBar(HWND window) {
    return ClassIs(window,L"Shell_TrayWnd") || ClassIs(window,L"Shell_SecondaryTrayWnd");
}

bool TransparentBar(HWND window) {
    BYTE alpha{};
    DWORD flags{};
    return (GetWindowLongPtrW(window,GWL_EXSTYLE)&barMask)==barMask &&
           GetLayeredWindowAttributes(window,nullptr,&alpha,&flags) && (flags&LWA_ALPHA) && alpha==0;
}

HANDLE Marker(DWORD pid) {
    return reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(pid));
}

bool Owns(HWND window, DWORD pid) {
    return window && GetPropW(window, ownerKey) == Marker(pid);
}

// 无广播更改仅影响后续的最大化。已经最大化的普通窗口只有在仍贴合原工作区时才跟随。
// 不切换焦点或最大化状态，系统保存的普通窗口位置也不变。
struct InsetChange {
    HMONITOR screen;
    RECT before;
    LONG leftDelta,rightDelta;
    DWORD shell;

    static BOOL CALLBACK Follow(HWND h,LPARAM param) {
        const auto& change=*reinterpret_cast<const InsetChange*>(param);
        if (!IsZoomed(h) || IsIconic(h) || !IsWindowVisible(h) || GetWindow(h,GW_OWNER) ||
            MonitorFromWindow(h,MONITOR_DEFAULTTONULL)!=change.screen) return TRUE;
        const auto style=GetWindowLongPtrW(h,GWL_STYLE);
        // 自绘标题栏的应用可能只保留可调整边框和最大化按钮。
        if (((style&WS_CAPTION)!=WS_CAPTION && (style&(WS_THICKFRAME|WS_MAXIMIZEBOX))!=(WS_THICKFRAME|WS_MAXIMIZEBOX)) ||
            (style&(WS_CHILD|WS_DISABLED)) ||
            (GetWindowLongPtrW(h,GWL_EXSTYLE)&(WS_EX_TOOLWINDOW|WS_EX_DLGMODALFRAME)) ||
            IsHungAppWindow(h)) return TRUE;
        DWORD cloaked{};
        RECT rect{};
        const auto pid=ProcessOf(h);
        if (!pid || pid==GetCurrentProcessId() || (pid==change.shell && !ClassIs(h,L"CabinetWClass")) ||
            FAILED(DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) || cloaked ||
            !GetWindowRect(h,&rect)) return TRUE;
        const auto& area=change.before;
        UINT mx=96,my=96;
        const int monitorDpi=SUCCEEDED(GetDpiForMonitor(change.screen,MDT_EFFECTIVE_DPI,&mx,&my)) && mx?int(mx):int(dpi::Window(h));
        const int tolerance=MulDiv(16,monitorDpi?monitorDpi:96,96);
        if (std::abs(rect.left-area.left)>tolerance || std::abs(rect.right-area.right)>tolerance ||
            std::abs(rect.top-area.top)>tolerance || std::abs(rect.bottom-area.bottom)>tolerance) return TRUE;
        const LONG left=rect.left+change.leftDelta,right=rect.right+change.rightDelta;
        if (right-left>=320 && IsZoomed(h) && !IsIconic(h) && ProcessOf(h)==pid)
            SetWindowPos(h,nullptr,left,rect.top,right-left,rect.bottom-rect.top,
                         SWP_ASYNCWINDOWPOS|SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOOWNERZORDER);
        return TRUE;
    }
};

// 切换方向时先记录新边，再一次性更新工作区，最后撤掉旧边记录。
// 即使中途退出，保护进程仍能按实际符合记录的边界恢复。
bool SetInset(HWND bar,HMONITOR screen,LONG pixels,bool right=false) {
    MONITORINFO info{sizeof(info)};
    const auto leftWidth=static_cast<LONG>(reinterpret_cast<ULONG_PTR>(GetPropW(bar,leftKey)));
    const auto rightWidth=static_cast<LONG>(reinterpret_cast<ULONG_PTR>(GetPropW(bar,rightKey)));
    if (!pixels && !leftWidth && !rightWidth) return true;
    if (!screen || !GetMonitorInfoW(screen,&info) || MonitorFromWindow(bar,MONITOR_DEFAULTTONULL)!=screen) {
        if (!pixels) {
            if (leftWidth) RemovePropW(bar,leftKey);
            if (rightWidth) RemovePropW(bar,rightKey);
            return true;
        }
        return false;
    }
    auto work=ShellVisibility::InsetArea(info,leftWidth,rightWidth,pixels,right);
    if (IsRectEmpty(&work)) return false;
    const auto key=right?rightKey:leftKey;
    const auto saved=right?rightWidth:leftWidth;
    const bool record=pixels && pixels!=saved;
    if (record && !SetPropW(bar,key,Marker(pixels))) return false;
    const bool changed=!EqualRect(&info.rcWork,&work);
    if (changed && !SystemParametersInfoW(SPI_SETWORKAREA,0,&work,0)) {
        if (record) {
            if (saved) SetPropW(bar,key,Marker(saved));
            else RemovePropW(bar,key);
        }
        return false;
    }
    if (leftWidth && (!pixels || right)) RemovePropW(bar,leftKey);
    if (rightWidth && (!pixels || !right)) RemovePropW(bar,rightKey);
    if (!changed) return true;
    const InsetChange change{screen,info.rcWork,work.left-info.rcWork.left,work.right-info.rcWork.right,
                             ProcessOf(GetShellWindow())};
    EnumWindows(InsetChange::Follow,reinterpret_cast<LPARAM>(&change));
    return true;
}

// 仅让出与副屏系统任务栏完全吻合的底边。保存高度而非绝对坐标，
// 更换屏幕排列时仍以当前屏幕为准。无配置写入，无全局设置广播。
bool SecondaryBar(HWND window, MONITORINFO& info, RECT& bar) {
    const auto monitor=MonitorFromWindow(window,MONITOR_DEFAULTTONULL);
    const int dpi=static_cast<int>(lume::dpi::Window(window));
    if (!monitor || !dpi || !ClassIs(window,L"Shell_SecondaryTrayWnd") ||
        !GetMonitorInfoW(monitor,&info) || (info.dwFlags&MONITORINFOF_PRIMARY) ||
        !GetWindowRect(window,&bar)) return false;
    const auto& bounds=info.rcMonitor;
    return bar.bottom==bounds.bottom && bar.left==bounds.left && bar.right==bounds.right &&
           bar.bottom-bar.top>=MulDiv(24,dpi,96) && bar.bottom-bar.top<=MulDiv(140,dpi,96);
}

void FreeBottom(HWND window) {
    MONITORINFO info{sizeof(info)};
    RECT bar{};
    if (!SecondaryBar(window,info,bar) || info.rcWork.bottom!=bar.top) return;
    const auto height=Marker(static_cast<DWORD>(bar.bottom-bar.top));
    if (!SetPropW(window,bottomKey,height)) return;
    auto area=info.rcWork;
    area.bottom=bar.bottom;
    if (!SystemParametersInfoW(SPI_SETWORKAREA,0,&area,0)) RemovePropW(window,bottomKey);
}

bool RestoreBottom(HWND window) {
    const auto saved=GetPropW(window,bottomKey);
    if (!saved) return true;
    MONITORINFO info{sizeof(info)};
    RECT bar{};
    // 外壳已重算占位或任务栏移动时，保留新的系统状态。
    if (SecondaryBar(window,info,bar) && info.rcWork.bottom==bar.bottom &&
        saved==Marker(static_cast<DWORD>(bar.bottom-bar.top))) {
        auto area=info.rcWork;
        area.bottom=bar.top;
        if (!SystemParametersInfoW(SPI_SETWORKAREA,0,&area,0)) return false;
        const auto screen=MonitorFromWindow(window,MONITOR_DEFAULTTONULL);
        if (screen) {
            // 同步收缩贴合副屏旧工作区的最大化窗口，避免被恢复后的副屏任务栏遮挡。
            const auto before=info.rcWork;
            struct BottomChange {HMONITOR screen;RECT before;LONG bottomDelta;DWORD shell;} change{
                screen,before,area.bottom-before.bottom,ProcessOf(GetShellWindow())
            };
            EnumWindows([](HWND h,LPARAM param)->BOOL {
                const auto& c=*reinterpret_cast<const BottomChange*>(param);
                if (!IsZoomed(h) || IsIconic(h) || !IsWindowVisible(h) || GetWindow(h,GW_OWNER) ||
                    MonitorFromWindow(h,MONITOR_DEFAULTTONULL)!=c.screen || IsHungAppWindow(h)) return TRUE;
                const auto pid=ProcessOf(h);
                DWORD cloaked{};
                RECT rect{};
                if (!pid || pid==GetCurrentProcessId() || (pid==c.shell && !ClassIs(h,L"CabinetWClass")) ||
                    FAILED(DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) || cloaked ||
                    !GetWindowRect(h,&rect)) return TRUE;
                UINT mx=96,my=96;
                const int mdpi=SUCCEEDED(GetDpiForMonitor(c.screen,MDT_EFFECTIVE_DPI,&mx,&my)) && mx?int(mx):96;
                const int tol=MulDiv(16,mdpi,96);
                if (std::abs(rect.left-c.before.left)>tol || std::abs(rect.right-c.before.right)>tol ||
                    std::abs(rect.top-c.before.top)>tol || std::abs(rect.bottom-c.before.bottom)>tol) return TRUE;
                const LONG height=rect.bottom+c.bottomDelta-rect.top;
                if (height>=180 && IsZoomed(h) && !IsIconic(h) && ProcessOf(h)==pid)
                    SetWindowPos(h,nullptr,rect.left,rect.top,rect.right-rect.left,height,
                                 SWP_ASYNCWINDOWPOS|SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOOWNERZORDER);
                return TRUE;
            },reinterpret_cast<LPARAM>(&change));
        }
    }
    RemovePropW(window,bottomKey);
    return true;
}

bool Responsive(HWND window) {
    DWORD_PTR unused{};
    return SendMessageTimeoutW(window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 120, &unused)!=0;
}

bool Visibility(HWND window, bool show) {
    // 外壳无响应时跳过接管。异步显示只代表消息已投递，不能据此撤销恢复标记。
    if (Responsive(window) &&
        SetWindowPos(window, nullptr, 0, 0, 0, 0, positionFlags | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW)) &&
        ((GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE) != 0) == show)
        return !show || IsWindowVisible(window);
    if (show) ShowWindowAsync(window, SW_SHOWNOACTIVATE);
    return show && IsWindowVisible(window);
}

// 属性只存数值，守护进程无需访问主进程内存。最后写入样式标记，之后才能改窗口。
// 只保存接管的两位，保留外壳期间对其他样式的修改。最低位区分原样式为零与尚未保存。
bool SaveBar(HWND window,LONG_PTR style) {
    if (GetPropW(window,styleKey)) return true;
    COLORREF color{};
    BYTE alpha{};
    DWORD flags{};
    if ((style&WS_EX_LAYERED) && GetLayeredWindowAttributes(window,&color,&alpha,&flags)) {
        if (color && !SetPropW(window,colorKey,Marker(color))) return false;
        if (!SetPropW(window,layerKey,Marker((flags<<8)|alpha))) return false;
    }
    return SetPropW(window,styleKey,Marker(static_cast<DWORD>(style&barMask)|1u))!=FALSE;
}

bool SetBarStyle(HWND window,LONG_PTR style) {
    SetLastError(ERROR_SUCCESS);
    return SetWindowLongPtrW(window,GWL_EXSTYLE,style)!=0 || GetLastError()==ERROR_SUCCESS;
}

bool HideBar(HWND window,DWORD pid) {
    if (IsWindowVisible(window) && TransparentBar(window)) return true;
    if (!Responsive(window) || !Owns(window,pid)) return false;
    const auto style=GetWindowLongPtrW(window,GWL_EXSTYLE);
    if (!SaveBar(window,style)) return false;
    // Windows 11 依赖任务栏的可见位处理系统快捷键。先透明再修复丢失的可见位。
    if ((style&barMask)!=barMask && !SetBarStyle(window,style|barMask)) return false;
    if (!SetLayeredWindowAttributes(window,0,0,LWA_ALPHA)) return false;
    if (!IsWindowVisible(window) && !Visibility(window,true)) return false;
    return TransparentBar(window);
}

bool RestoreBar(HWND window,DWORD pid) {
    const auto saved=reinterpret_cast<LONG_PTR>(GetPropW(window,styleKey));
    if (saved) {
        if (!Responsive(window)) return false;
        const auto layer=static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(GetPropW(window,layerKey)));
        const auto color=static_cast<COLORREF>(reinterpret_cast<ULONG_PTR>(GetPropW(window,colorKey)));
        if (!Owns(window,pid) || !GetPropW(window,styleKey)) return false;
        const auto current=GetWindowLongPtrW(window,GWL_EXSTYLE);
        const auto original=(current&~barMask)|(saved&barMask);
        // 原先有分层样式但未设置全局透明度时，重置分层位以清除本次透明度。
        if (!layer && (original&WS_EX_LAYERED) && !SetBarStyle(window,original&~WS_EX_LAYERED)) return false;
        if (!SetBarStyle(window,original)) return false;
        if (layer && !SetLayeredWindowAttributes(window,color,LOBYTE(layer),layer>>8)) return false;
        if (!SetWindowPos(window,nullptr,0,0,0,0,positionFlags|SWP_FRAMECHANGED) ||
            !RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_FRAME|RDW_ALLCHILDREN)) return false;
        if ((GetWindowLongPtrW(window,GWL_EXSTYLE)&barMask)!=(original&barMask) || !Owns(window,pid)) return false;
        if (layer) {
            COLORREF actualColor{};
            BYTE actualAlpha{};
            DWORD actualFlags{};
            if (!GetLayeredWindowAttributes(window,&actualColor,&actualAlpha,&actualFlags) ||
                actualFlags!=(layer>>8) || ((actualFlags&LWA_ALPHA) && actualAlpha!=LOBYTE(layer)) ||
                ((actualFlags&LWA_COLORKEY) && actualColor!=color)) return false;
        }
        RemovePropW(window,styleKey);
    }
    // 也清理写入快照途中异常退出留下的字段。
    RemovePropW(window,layerKey);
    RemovePropW(window,colorKey);
    return true;
}

bool RestoreVisibility(HWND window,DWORD pid) {
    if (IsBar(window) && !RestoreBar(window,pid)) return false;
    // 旧版任务栏与桌面图标只有可见位被清除。父窗口尚未显示时保留标记供重试。
    if (!(GetWindowLongPtrW(window,GWL_STYLE)&WS_VISIBLE)) Visibility(window,true);
    return IsWindowVisible(window)!=FALSE;
}

std::wstring AliveMutex(DWORD pid) {
    return L"Local\\Lume.ShellVisibility.2." + std::to_wstring(pid) + L".alive";
}

std::wstring ImagePathOf(HANDLE process) {
    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(process, 0, path.data(), &size)) return {};
    path.resize(size);
    return path;
}

} // namespace

namespace shell {

bool IsHidden(HWND window) {
    return window && IsWindow(window) && (!IsWindowVisible(window) || (IsBar(window) && TransparentBar(window)));
}

bool Release(HWND window, DWORD pid) {
    if (!pid || !Owns(window, pid)) return true;
    const bool inset=SetInset(window,MonitorFromWindow(window,MONITOR_DEFAULTTONULL),0);
    const bool restored=RestoreBottom(window);
    if (!Owns(window,pid)) return true;
    if (!RestoreVisibility(window,pid) || !restored || !inset) return false;
    if (ClassIs(window,L"SysListView32"))
        RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
    if (Owns(window,pid)) RemovePropW(window,ownerKey);
    return !Owns(window,pid);
}

// 用户强制结束整棵进程树时，主程序和守护程序可能同时消失。
// 下次启动通过会话级活体互斥量、进程退出状态与可执行镜像核对，避免 PID 复用或提权进程锁死恢复。
Recovery Reclaim(HWND window) {
    if (!window) return Recovery::Done;
    const auto old = reinterpret_cast<ULONG_PTR>(GetPropW(window, ownerKey));
    if (!old) return Recovery::Done;
    if (old > MAXDWORD || old == GetCurrentProcessId()) return Recovery::InUse;
    const auto previous = static_cast<DWORD>(old);
    if (Handle lease(OpenMutexW(SYNCHRONIZE, FALSE, AliveMutex(previous).c_str()), CloseHandle); lease)
        return Recovery::InUse;
    Handle process(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, previous), CloseHandle);
    bool ended = false;
    if (process) {
        if (WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0) ended = true;
        else {
            const auto self = ImagePathOf(GetCurrentProcess());
            const auto other = ImagePathOf(process.get());
            if (!self.empty() && !other.empty() &&
                CompareStringOrdinal(self.c_str(), -1, other.c_str(), -1, TRUE) != CSTR_EQUAL)
                ended = true;
        }
    } else {
        const auto err = GetLastError();
        if (err == ERROR_INVALID_PARAMETER || err == ERROR_ACCESS_DENIED) ended = true;
    }
    if (!ended) return Recovery::InUse;
    return Release(window,previous)?Recovery::Done:Recovery::Unconfirmed;
}

bool Hide(HWND window, DWORD pid) {
    if (!window || !pid || !IsWindow(window)) return false;
    const bool bar=IsBar(window);
    if (bar && Owns(window,pid)) return HideBar(window,pid);
    if (IsHidden(window)) return true;
    // 先登记后隐藏。主进程在任意一步中止时，守护进程都能按所有权恢复。
    if (!Owns(window, pid) &&
        (GetPropW(window, ownerKey) || !SetPropW(window, ownerKey, Marker(pid)))) return false;
    if (bar ? HideBar(window,pid) : Visibility(window,false)) return true;
    Release(window, pid);
    return false;
}

} // namespace shell

namespace {

// 主程序异常结束时资源管理器可能正在重建桌面。先核对启动时和当前两组句柄，
// 仅在未确认时短暂重试。正常退出、无残留和存活期间均无周期性检查。
int RecoverTargets(DWORD owner,const Targets& original={},bool abrupt=false) {
    if (abrupt && owner) {
        // 先恢复窗口可见性，再短暂等待资源管理器完成已退出主进程的应用栏移除，
        // 避免 SetInset(0) 读取旧 rcWork 后覆盖资源管理器恢复出的主屏工作区。
        const auto now=Locate();
        auto showOnly=[owner](HWND h) {
            if (Owns(h,owner)) RestoreVisibility(h,owner);
        };
        now.Each(showOnly);
        original.Each(showOnly);
        bool hasInset=false;
        auto checkInset=[&](HWND h) {
            if (Owns(h,owner) && (GetPropW(h,leftKey) || GetPropW(h,rightKey) || GetPropW(h,bottomKey))) hasInset=true;
        };
        now.Each(checkInset);
        original.Each(checkInset);
        if (hasInset) Sleep(140);
    }
    for (const DWORD delay:{0u,50u,150u,350u,750u,1200u}) {
        if (delay) Sleep(delay);
        const auto current=Locate();
        auto result=!current.taskbar && !current.icons ? Recovery::Unconfirmed : Recovery::Done;
        auto restore=[&](HWND target) {
            const auto state=owner?(Release(target,owner)?Recovery::Done:Recovery::Unconfirmed)
                                  :shell::Reclaim(target);
            if (static_cast<int>(state)>static_cast<int>(result)) result=state;
        };
        current.Each(restore);
        original.Each([&](HWND h) {
            if (h!=current.taskbar && h!=current.icons &&
                std::ranges::find(current.secondary,h)==current.secondary.end() &&
                std::ranges::find(current.otherLists,h)==current.otherLists.end()) restore(h);
        });
        if (result!=Recovery::Unconfirmed) return static_cast<int>(result);
    }
    return static_cast<int>(Recovery::Unconfirmed);
}

std::wstring EventBase(DWORD pid,unsigned generation=0) {
    auto base=L"Local\\Lume.ShellVisibility.2." + std::to_wstring(pid);
    if (generation) base+=L"."+std::to_wstring(generation);
    return base;
}

std::wstring ImagePath(HANDLE process) {
    return ImagePathOf(process);
}

} // namespace

ShellVisibility::~ShellVisibility() {
    Restore();
}

bool ShellVisibility::Apply(bool hideTaskbar, bool hideIcons) {
    hideTaskbar_ = hideTaskbar;
    hideIcons_ = hideIcons;
    return Refresh();
}

bool ShellVisibility::Refresh() {
    const auto next = Locate();
    if (!hideTaskbar_ || taskbar_!=next.taskbar) peeked_=nullptr;
    const auto pid = GetCurrentProcessId();
    const auto wanted=[&](HWND window) {
        return (hideIcons_ && window==next.icons) || (hideTaskbar_ &&
            (window==next.taskbar || std::ranges::find(next.secondary,window)!=next.secondary.end()));
    };
    // 某块屏幕暂时未响应不能阻塞其他屏幕和桌面图标。未完成的旧句柄保留到下一次
    // 外壳通知或退出，重新接管同一窗口时则取消待归还操作。
    const auto retire=[&](HWND h) {
        if (h && !wanted(h) && Owns(h,pid) && std::ranges::find(retired_,h)==retired_.end())
            retired_.push_back(h);
    };
    retire(icons_);
    retire(taskbar_);
    for (auto side:secondary_) retire(side);
    next.Each([&](HWND h){if (Owns(h,pid)) retire(h); else shell::Reclaim(h);});
    std::erase_if(retired_,[&](HWND h){return wanted(h) || Release(h,pid);});
    taskbar_ = next.taskbar;
    icons_ = next.icons;
    secondary_=next.secondary;

    const bool pending=HasPendingRelease();
    const auto needsGuard=[pid](HWND h) {return h && (Owns(h,pid) || !shell::IsHidden(h));};
    const bool needGuard = pending || Peeking() ||
                           (hideTaskbar_ && needsGuard(taskbar_)) ||
                           (hideIcons_ && needsGuard(icons_)) ||
                           (hideTaskbar_ && std::ranges::any_of(secondary_,needsGuard));
    if (needGuard && !EnsureGuard()) {
        Release(taskbar_, pid);
        Release(icons_, pid);
        for (auto side:secondary_) Release(side,pid);
        return false;
    }
    const auto hide=[&](HWND h) {return guard_ ? Hide(h,pid) : shell::IsHidden(h);};
    const bool barOk = !hideTaskbar_ || Peeking() || hide(taskbar_);
    const bool iconsOk = !hideIcons_ || hide(icons_);
    bool sideOk=true,sideOwned=false;
    if (hideTaskbar_ && guard_) for (auto side:secondary_) {
        const bool hidden=hide(side);
        if (!hidden) sideOk=false;
        if (Owns(side,pid)) {
            sideOwned=true;
            if (hidden) FreeBottom(side);
        }
    }
    if (!Peeking() && !Owns(taskbar_, pid) && !Owns(icons_, pid) && !sideOwned && !pending) StopGuard();
    return barOk && iconsOk && sideOk && !pending;
}

void ShellVisibility::Restore() {
    peeked_=nullptr;
    hideTaskbar_ = hideIcons_ = false;
    const DWORD pid = GetCurrentProcessId();
    Release(icons_, pid);
    Release(taskbar_, pid);
    for (auto side:secondary_) Release(side,pid);
    for (auto h:retired_) Release(h,pid);
    icons_=taskbar_=nullptr;
    secondary_.clear();
    retired_.clear();
    StopGuard();
}

// 用户显式要求查看原生托盘时短暂借回主屏栏，不改变隐藏偏好或副屏。
bool ShellVisibility::PeekPrimary(bool show) {
    if (show==Peeking()) return true;
    const auto pid=GetCurrentProcessId();
    if (!hideTaskbar_ || !guard_ || !taskbar_ || (show && !Owns(taskbar_,pid))) {
        peeked_=nullptr;
        return false;
    }
    if (show) {
        // 仅当侧栏仍依赖工作区占位时保留其所有权，避免查看托盘引起最大化窗口跳动。
        const bool reserved=GetPropW(taskbar_,leftKey) || GetPropW(taskbar_,rightKey);
        if (!(reserved ? RestoreVisibility(taskbar_,pid) : Release(taskbar_,pid))) return false;
    } else {
        // 查看期间资源管理器可能重建任务栏，不接管已复用的窗口句柄。
        if (taskbar_!=peeked_ || Locate().taskbar!=taskbar_) {
            peeked_=nullptr;
            return Refresh();
        }
        // 同一栏在借出前可见。即使外壳刚隐藏了它，也要先登记，再恢复可见位并透明穿透。
        if (!Owns(taskbar_,pid) &&
            (GetPropW(taskbar_,ownerKey) || !SetPropW(taskbar_,ownerKey,Marker(pid)))) return false;
        if (!HideBar(taskbar_,pid)) return false;
    }
    peeked_=show?taskbar_:nullptr;
    return true;
}

bool ShellVisibility::TaskbarHidden() const {
    if (Peeking()) return true;
    if (hideTaskbar_ && Owns(taskbar_,GetCurrentProcessId())) return RehideBar(taskbar_);
    return shell::IsHidden(taskbar_);
}
bool ShellVisibility::IconsHidden() const { return shell::IsHidden(icons_); }

bool ShellVisibility::RehideBar(HWND window) const {
    if (!hideTaskbar_ || !guard_ || !window) return false;
    if (window==taskbar_) {
        if (Peeking()) return true;
    } else if (std::ranges::find(secondary_,window)==secondary_.end()) return false;
    const auto pid=GetCurrentProcessId();
    return Owns(window,pid) && HideBar(window,pid);
}

HWND ShellVisibility::Anchor(HMONITOR screen) const {
    if (!screen || !hideTaskbar_ || !guard_) return nullptr;
    auto matches=[screen](HWND bar) {
        return Owns(bar,GetCurrentProcessId()) && MonitorFromWindow(bar,MONITOR_DEFAULTTONULL)==screen;
    };
    if (matches(taskbar_)) return taskbar_;
    for (auto side:secondary_) if (matches(side)) return side;
    return nullptr;
}

RECT ShellVisibility::InsetArea(const MONITORINFO& info,LONG savedLeft,LONG savedRight,LONG pixels,bool right) {
    auto work=info.rcWork;
    const auto& screen=info.rcMonitor;
    if (pixels<0 || IsRectEmpty(&screen) || IsRectEmpty(&work)) return {};
    // 保留其他工具新增的边距和副屏底边。零宽度只撤销本程序仍拥有的预留。
    if (savedLeft>0 && work.left-screen.left==savedLeft) work.left=screen.left;
    if (savedRight>0 && screen.right-work.right==savedRight) work.right=screen.right;
    if (!pixels) return work;
    if (pixels>work.right-work.left-320) return {};
    if (right) {
        if (work.right!=screen.right) return {};
        work.right-=pixels;
    } else {
        if (work.left!=screen.left) return {};
        work.left+=pixels;
    }
    return work;
}

bool ShellVisibility::Inset(HWND bar,HMONITOR screen,LONG pixels,bool right) {
    return Owns(bar,GetCurrentProcessId()) && SetInset(bar,screen,pixels,right);
}

bool ShellVisibility::SyncWorkArea() {
    // 主屏应用栏协商可能触发资源管理器重算所有屏幕的工作区。
    bool changed=false;
    if (HasPendingRelease()) {
        changed=std::erase_if(retired_,[](HWND h){return Release(h,GetCurrentProcessId());})!=0;
        if (!HasPendingRelease() && !hideTaskbar_ && !hideIcons_) StopGuard();
    }
    if (!hideTaskbar_) return changed;
    // 首次探测超时可能已撤销所有权。重新定位确认身份，不能直接接管缓存的旧句柄。
    const auto unclaimed=[](HWND h) {
        return h && !Owns(h,GetCurrentProcessId()) && !shell::IsHidden(h);
    };
    if ((!Peeking() && unclaimed(taskbar_)) || std::ranges::any_of(secondary_,unclaimed)) {
        return Refresh() || changed;
    }
    const auto repair=[&](HWND bar) {
        const bool drift=bar && (!IsWindowVisible(bar) || !TransparentBar(bar));
        if (!RehideBar(bar)) return;
        changed|=drift;
        if (bar!=taskbar_) FreeBottom(bar);
    };
    if (!Peeking()) repair(taskbar_);
    for (auto side:secondary_) repair(side);
    return changed;
}

bool ShellVisibility::NeedsBarRepair() const {
    if (HasPendingRelease()) return true;
    if (!hideTaskbar_) return false;
    const auto drift=[](HWND h) {
        if (!h) return false;
        // 未接管且原本不可见的窗口保持原样。已接管的栏必须同时可见、透明、穿透。
        return IsWindowVisible(h) ? !TransparentBar(h) : Owns(h,GetCurrentProcessId());
    };
    return (!Peeking() && drift(taskbar_)) || std::ranges::any_of(secondary_,drift);
}

bool ShellVisibility::InterestedBar(HWND window) const {
    return hideTaskbar_ && window &&
        (window==taskbar_ ? !Peeking() : std::ranges::find(secondary_,window)!=secondary_.end());
}

bool ShellVisibility::Interested(HWND window) const {
    if (!window || (!hideTaskbar_ && !hideIcons_)) return false;
    if (hideTaskbar_ && IsBar(window)) return !Peeking() || window!=taskbar_;
    if (!hideIcons_) return false;
    if (ClassIs(window, L"SysListView32")) window = GetParent(window);
    if (!ClassIs(window, L"SHELLDLL_DefView")) return false;
    const auto host = GetParent(window);
    return ClassIs(host, L"Progman") || ClassIs(host, L"WorkerW");
}

// 两个会话内事件只用于启动确认和正常退出。守护进程另持有主进程的
// 同步句柄，主进程异常结束时无需磁盘文件或周期性存活检查。
bool ShellVisibility::EnsureGuard() {
    if (guard_ && WaitForSingleObject(guard_, 0) == WAIT_TIMEOUT) return true;
    StopGuard();
    const auto pid = GetCurrentProcessId();
    if (!alive_) alive_ = CreateMutexW(nullptr, FALSE, AliveMutex(pid).c_str());
    const auto gen = ++guardGen_;
    const auto base = EventBase(pid, gen);
    Handle ready(CreateEventW(nullptr, TRUE, FALSE, (base + L".ready").c_str()), CloseHandle);
    if (!ready || GetLastError() == ERROR_ALREADY_EXISTS) return false;
    Handle stop(CreateEventW(nullptr, TRUE, FALSE, (base + L".stop").c_str()), CloseHandle);
    if (!stop || GetLastError() == ERROR_ALREADY_EXISTS) return false;
    auto exe = ImagePath(GetCurrentProcess());
    if (exe.empty()) return false;
    auto command = L"\"" + exe + L"\" " + std::wstring(guardPrefix) + std::to_wstring(pid) + L"," + std::to_wstring(gen);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW | STARTF_FORCEOFFFEEDBACK;
    startup.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child)) return false;
    CloseHandle(child.hThread);
    guard_ = child.hProcess;
    stop_ = stop.release();
    HANDLE signals[]{guard_, ready.get()};
    if (WaitForMultipleObjects(2, signals, FALSE, 2000) == WAIT_OBJECT_0 + 1) return true;
    StopGuard();
    return false;
}

void ShellVisibility::StopGuard() {
    if (guard_) {
        SetEvent(stop_);
        // 正常退出路径下保护进程通常百毫秒内完成恢复；放宽等待上限，
        // 避免更新替换主程序时保护进程仍短暂持有可执行文件镜像锁。
        WaitForSingleObject(guard_, 4000);
        CloseHandle(guard_);
        CloseHandle(stop_);
        guard_ = stop_ = nullptr;
    }
    if (alive_) {
        CloseHandle(alive_);
        alive_ = nullptr;
    }
}

int ShellVisibility::Recover() {
    return RecoverTargets(0);
}

int ShellVisibility::Guard(std::wstring_view args) {
    if (!args.starts_with(guardPrefix)) return 4;
    args.remove_prefix(guardPrefix.size());
    std::wstring_view pidPart = args, genPart;
    if (const auto comma = args.find(L','); comma != args.npos) {
        pidPart = args.substr(0, comma);
        genPart = args.substr(comma + 1);
        if (genPart.empty() || genPart.size() > 10 || genPart.find_first_not_of(L"0123456789") != genPart.npos) return 4;
    }
    if (pidPart.empty() || pidPart.size() > 10 || pidPart.find_first_not_of(L"0123456789") != pidPart.npos) return 4;
    unsigned long long number{}, generation{};
    for (auto c : pidPart) number = number * 10 + (c - L'0');
    for (auto c : genPart) generation = generation * 10 + (c - L'0');
    if (!number || number > MAXDWORD || number == GetCurrentProcessId() || generation > MAXDWORD) return 4;
    const DWORD pid = static_cast<DWORD>(number);
    const auto base = EventBase(pid, static_cast<unsigned>(generation));
    Handle ready(OpenEventW(EVENT_MODIFY_STATE, FALSE, (base + L".ready").c_str()), CloseHandle);
    Handle stop(OpenEventW(SYNCHRONIZE, FALSE, (base + L".stop").c_str()), CloseHandle);
    if (!ready || !stop) return 5;
    Handle parent(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid), CloseHandle);
    const auto self = ImagePath(GetCurrentProcess());
    if (!parent || self.empty() || self != ImagePath(parent.get())) return 5;
    HANDLE signals[]{parent.get(), stop.get()};
    const auto original=Locate();
    if (!SetEvent(ready.get())) return 5;
    ready.reset();
    const auto woke = WaitForMultipleObjects(2, signals, FALSE, INFINITE);
    if (woke == WAIT_FAILED) return 6;
    const bool stopped = woke == WAIT_OBJECT_0 + 1;
    return RecoverTargets(pid, original, !stopped);
}

} // namespace lume
