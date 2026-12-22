#pragma once
#include <windows.h>

namespace lume::shell {

// 归还只面向曾被本程序接管的单个窗口，窗口原本隐藏时不建立标记。
enum class Recovery { Done=0, InUse=5, Unconfirmed=6 };
// 任务栏保留 WS_VISIBLE 时也可能已全透明且穿透鼠标。
bool IsHidden(HWND window);
bool Hide(HWND window,DWORD pid);
bool Release(HWND window,DWORD pid);
Recovery Reclaim(HWND window);

} // namespace lume::shell
