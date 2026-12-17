#pragma once
#include "WindowService.h"
#include <shobjidl.h>

namespace lume {

// 只对已经核实过归属的窗口使用。普通窗口继续走异步显示队列，保留不激活语义。
// 不同权限的窗口可能拒绝这条请求，却仍接受自己系统菜单里的最小化、还原命令。
// 两条路径都只代表已投递，最终状态由窗口事件和后续快照确认。
inline bool RequestWindowShow(WindowIdentity target,int show,IVirtualDesktopManager* current=nullptr) {
    const auto window=target.handle;
    if (!window || !target.process) return false;
    SetLastError(ERROR_SUCCESS);
    if (ShowWindowAsync(window,show)) return true;
    if (GetLastError()!=ERROR_ACCESS_DENIED) return false;
    const bool minimize=show==SW_SHOWMINNOACTIVE || show==SW_MINIMIZE;
    if (!minimize && show!=SW_RESTORE && show!=SW_SHOWNOACTIVATE) return false;

    // 系统菜单还原可能激活窗口。后台调度不得以此切换到其他虚拟桌面。
    BOOL here{};
    if (current && (current->IsWindowOnCurrentVirtualDesktop(window,&here)!=S_OK || !here)) return false;
    if (!IsWindowVisible(window) || !IsWindowEnabled(window) || GetAncestor(window,GA_ROOT)!=window ||
        (GetWindowLongPtrW(window,GWL_EXSTYLE)&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE)) ||
        (minimize && !(GetWindowLongPtrW(window,GWL_STYLE)&WS_MINIMIZEBOX))) return false;
    DWORD pid{};
    const DWORD thread=GetWindowThreadProcessId(window,&pid);
    if (!thread || thread!=target.thread || pid!=target.process) return false;
    return PostMessageW(window,WM_SYSCOMMAND,minimize?SC_MINIMIZE:SC_RESTORE,0)!=FALSE;
}

} // namespace lume
