#include "ShellVisibility.h"
#include <dwmapi.h>

#include <memory>
#include <algorithm>
#include <string>

namespace lume {
namespace {

constexpr wchar_t ownerKey[] = L"Lume.ShellVisibility.Owner.2";
constexpr wchar_t bottomKey[] = L"Lume.ShellVisibility.Bottom.3";
constexpr wchar_t leftKey[] = L"Lume.ShellVisibility.Left.5";
constexpr wchar_t rightKey[] = L"Lume.ShellVisibility.Right.8";
constexpr std::wstring_view guardPrefix = L"--shell-guard=";
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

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
    std::vector<HWND> secondary;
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
    auto list = [pid](HWND host) -> HWND {
        if (ProcessOf(host) != pid) return nullptr;
        HWND view = FindWindowExW(host, nullptr, L"SHELLDLL_DefView", nullptr);
        if (!view) return nullptr;
        HWND icons = FindWindowExW(view, nullptr, L"SysListView32", nullptr);
        return ProcessOf(icons) == pid ? icons : nullptr;
    };
    result.icons = list(shell);
    HWND worker{};
    while (!result.icons && (worker = FindWindowExW(nullptr, worker, L"WorkerW", nullptr)))
        result.icons = list(worker);
    return result;
}

bool Hidden(HWND window) {
    return window && IsWindow(window) && !IsWindowVisible(window);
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
        const int tolerance=MulDiv(16,static_cast<int>(GetDpiForWindow(h)),96);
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
    if (!screen || !GetMonitorInfoW(screen,&info) || MonitorFromWindow(bar,MONITOR_DEFAULTTONULL)!=screen)
        return false;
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
    const int dpi=static_cast<int>(GetDpiForWindow(window));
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
    }
    RemovePropW(window,bottomKey);
    return true;
}

bool Visibility(HWND window, bool show) {
    constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE;
    // 外壳无响应时跳过接管。归还请求仍投递给其线程，避免拖住退出。
    DWORD_PTR unused{};
    if (!SendMessageTimeoutW(window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 150, &unused))
        return show && ShowWindowAsync(window, SW_SHOWNOACTIVATE);
    if (!SetWindowPos(window, nullptr, 0, 0, 0, 0, flags | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW)))
        return false;
    return ((GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE) != 0) == show;
}

bool Release(HWND window, DWORD pid) {
    if (!Owns(window, pid)) return true;
    const bool inset=SetInset(window,MonitorFromWindow(window,MONITOR_DEFAULTTONULL),0);
    const bool restored=RestoreBottom(window);
    if (!(GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE) && !Visibility(window, true)) return false;
    if (!restored || !inset) return false;
    if (Owns(window, pid)) RemovePropW(window, ownerKey);
    return true;
}

// 用户强制结束整棵进程树时，主程序和守护程序可能同时消失。
// 下次启动仅回收带有本程序标记、且原进程可以确认已经结束的窗口。
void Reclaim(HWND window, DWORD pid) {
    if (!window) return;
    const auto old = reinterpret_cast<ULONG_PTR>(GetPropW(window, ownerKey));
    if (!old || old > MAXDWORD || old == pid) return;
    const auto previous = static_cast<DWORD>(old);
    Handle process(OpenProcess(SYNCHRONIZE, FALSE, previous), CloseHandle);
    const bool ended = process ? WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0
                               : GetLastError() == ERROR_INVALID_PARAMETER;
    if (ended) Release(window, previous);
}

bool Hide(HWND window, DWORD pid) {
    if (!window) return false;
    if (Hidden(window)) return true;
    // 先登记后隐藏。主进程在任意一步中止时，守护进程都能按所有权恢复。
    if (!Owns(window, pid) &&
        (GetPropW(window, ownerKey) || !SetPropW(window, ownerKey, Marker(pid)))) return false;
    if (Visibility(window, false)) return true;
    Release(window, pid);
    return false;
}

std::wstring EventBase(DWORD pid) {
    return L"Local\\Lume.ShellVisibility.2." + std::to_wstring(pid);
}

std::wstring ImagePath(HANDLE process) {
    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(process, 0, path.data(), &size)) return {};
    path.resize(size);
    return path;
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
    if (!hideTaskbar_ || taskbar_!=next.taskbar) peeking_=false;
    const auto pid = GetCurrentProcessId();
    Reclaim(next.taskbar, pid);
    Reclaim(next.icons, pid);
    for (auto side:next.secondary) Reclaim(side,pid);
    for (auto side:secondary_) {
        if ((!hideTaskbar_ || std::ranges::find(next.secondary,side)==next.secondary.end()) &&
            !Release(side,pid)) return false;
    }
    secondary_=next.secondary;
    // 丢弃旧句柄前先交还仍存在的旧外壳窗口。外壳重建时句柄可能变化。
    if ((!hideTaskbar_ || taskbar_ != next.taskbar) && !Release(taskbar_, pid)) return false;
    if ((!hideIcons_ || icons_ != next.icons) && !Release(icons_, pid)) return false;
    taskbar_ = next.taskbar;
    icons_ = next.icons;

    const bool needGuard = (hideTaskbar_ && taskbar_ && (IsWindowVisible(taskbar_) || Owns(taskbar_, pid))) ||
                           (hideIcons_ && icons_ && (IsWindowVisible(icons_) || Owns(icons_, pid))) ||
                           (hideTaskbar_ && std::ranges::any_of(secondary_,[&](auto h){
                               return IsWindowVisible(h) || Owns(h,pid);
                           }));
    if (needGuard && !EnsureGuard()) {
        Release(taskbar_, pid);
        Release(icons_, pid);
        for (auto side:secondary_) Release(side,pid);
        return false;
    }
    const bool barOk = !hideTaskbar_ || peeking_ || Hidden(taskbar_) || (guard_ && Hide(taskbar_, pid));
    const bool iconsOk = !hideIcons_ || Hidden(icons_) || (guard_ && Hide(icons_, pid));
    bool sideOk=true,sideOwned=false;
    if (hideTaskbar_ && guard_) for (auto side:secondary_) {
        if (!Hidden(side) && !Hide(side,pid)) sideOk=false;
        if (Owns(side,pid)) {
            sideOwned=true;
            if (Hidden(side)) FreeBottom(side);
        }
    }
    if (!Owns(taskbar_, pid) && !Owns(icons_, pid) && !sideOwned) StopGuard();
    return barOk && iconsOk && sideOk;
}

void ShellVisibility::Restore() {
    peeking_ = hideTaskbar_ = hideIcons_ = false;
    const DWORD pid = GetCurrentProcessId();
    Release(taskbar_, pid);
    Release(icons_, pid);
    for (auto side:secondary_) Release(side,pid);
    secondary_.clear();
    StopGuard();
}

// 用户显式要求查看原生托盘时短暂借回主屏栏，不改变隐藏偏好或副屏。
bool ShellVisibility::PeekPrimary(bool show) {
    if (show==peeking_) return true;
    if (!hideTaskbar_ || !guard_ || !Owns(taskbar_,GetCurrentProcessId())) {
        peeking_=false;
        return false;
    }
    if (!Visibility(taskbar_,show)) return false;
    peeking_=show;
    return true;
}

bool ShellVisibility::TaskbarHidden() const { return peeking_ || Hidden(taskbar_); }
bool ShellVisibility::IconsHidden() const { return Hidden(icons_); }

bool ShellVisibility::RehideBar(HWND window) const {
    if (!hideTaskbar_ || !guard_ || !window || !Owns(window,GetCurrentProcessId())) return false;
    if (window==taskbar_) {
        if (peeking_) return true;
    } else if (std::ranges::find(secondary_,window)==secondary_.end()) return false;
    return Hidden(window) || Visibility(window,false);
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

void ShellVisibility::SyncWorkArea() const {
    // 主屏应用栏协商可能触发资源管理器重算所有屏幕的工作区。
    RehideBar(taskbar_);
    for (auto side:secondary_) if (RehideBar(side)) FreeBottom(side);
}

bool ShellVisibility::Interested(HWND window) const {
    if (!window || (!hideTaskbar_ && !hideIcons_)) return false;
    if (hideTaskbar_ && (ClassIs(window, L"Shell_TrayWnd") || ClassIs(window,L"Shell_SecondaryTrayWnd"))) return true;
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
    const auto base = EventBase(pid);
    Handle ready(CreateEventW(nullptr, TRUE, FALSE, (base + L".ready").c_str()), CloseHandle);
    if (!ready || GetLastError() == ERROR_ALREADY_EXISTS) return false;
    Handle stop(CreateEventW(nullptr, TRUE, FALSE, (base + L".stop").c_str()), CloseHandle);
    if (!stop || GetLastError() == ERROR_ALREADY_EXISTS) return false;
    auto exe = ImagePath(GetCurrentProcess());
    if (exe.empty()) return false;
    auto command = L"\"" + exe + L"\" " + std::wstring(guardPrefix) + std::to_wstring(pid);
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
    if (!guard_) return;
    SetEvent(stop_);
    WaitForSingleObject(guard_, 500);
    CloseHandle(guard_);
    CloseHandle(stop_);
    guard_ = stop_ = nullptr;
}

int ShellVisibility::Guard(std::wstring_view args) {
    if (!args.starts_with(guardPrefix)) return 4;
    args.remove_prefix(guardPrefix.size());
    if (args.empty() || args.size() > 10 || args.find_first_not_of(L"0123456789") != args.npos) return 4;
    unsigned long long number{};
    for (auto c : args) number = number * 10 + (c - L'0');
    if (!number || number > MAXDWORD || number == GetCurrentProcessId()) return 4;
    const DWORD pid = static_cast<DWORD>(number);
    const auto base = EventBase(pid);
    Handle ready(OpenEventW(EVENT_MODIFY_STATE, FALSE, (base + L".ready").c_str()), CloseHandle);
    Handle stop(OpenEventW(SYNCHRONIZE, FALSE, (base + L".stop").c_str()), CloseHandle);
    if (!ready || !stop) return 5;
    Handle parent(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid), CloseHandle);
    const auto self = ImagePath(GetCurrentProcess());
    if (!parent || self.empty() || self != ImagePath(parent.get())) return 5;
    HANDLE signals[]{parent.get(), stop.get()};
    if (!SetEvent(ready.get())) return 5;
    ready.reset();
    if (WaitForMultipleObjects(2, signals, FALSE, INFINITE) == WAIT_FAILED) return 6;
    const auto targets = Locate();
    const bool bar = Release(targets.taskbar, pid);
    const bool icons = Release(targets.icons, pid);
    bool sides=true;
    for (auto side:targets.secondary) if (!Release(side,pid)) sides=false;
    return bar && icons && sides ? 0 : 6;
}

} // namespace lume
