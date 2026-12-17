#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <string>

namespace lume {
// 新版系统把快速设置放在独立的外壳进程中，普通桌面窗口枚举可能看不到它。
// 只认真实的系统窗口。标题会随语言变化，不能用作身份凭据。
inline HWND QuickSettingsWindow() {
    auto hwnd=FindWindowW(L"ControlCenterWindow",nullptr);
    DWORD cloaked{},pid{};
    if (!hwnd || !IsWindowVisible(hwnd) || IsIconic(hwnd) || !MonitorFromWindow(hwnd,MONITOR_DEFAULTTONULL) ||
        FAILED(DwmGetWindowAttribute(hwnd,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) || cloaked ||
        !GetWindowThreadProcessId(hwnd,&pid)) return nullptr;
    wchar_t directory[MAX_PATH]{},path[MAX_PATH]{};
    const auto size=GetSystemDirectoryW(directory,MAX_PATH);
    if (!size || size>=MAX_PATH) return nullptr;
    const auto process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if (!process) return nullptr;
    DWORD length=MAX_PATH;
    const auto ok=QueryFullProcessImageNameW(process,0,path,&length);
    CloseHandle(process);
    DWORD current{};
    if (!ok || _wcsicmp(path,(std::wstring(directory)+L"\\ShellHost.exe").c_str()) ||
        !GetWindowThreadProcessId(hwnd,&current) || pid!=current) return nullptr;
    return hwnd;
}
}
