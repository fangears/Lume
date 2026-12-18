#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <string>

namespace lume {
// 新版系统把快速设置放在独立的外壳进程中，普通桌面窗口枚举可能看不到它。
// 只认真实的系统窗口。标题会随语言变化，不能用作身份凭据。
inline HWND QuickSettingsWindow() {
    wchar_t systemDir[MAX_PATH]{},winDir[MAX_PATH]{};
    const auto sysLen=GetSystemDirectoryW(systemDir,MAX_PATH);
    const auto winLen=GetSystemWindowsDirectoryW(winDir,MAX_PATH);
    if (!sysLen || sysLen>=MAX_PATH || !winLen || winLen>=MAX_PATH) return nullptr;
    const std::wstring hosts[]{
        std::wstring(systemDir,sysLen)+L"\\ShellHost.exe",
        std::wstring(winDir,winLen)+L"\\SystemApps\\MicrosoftWindows.Client.CBS_cw5n1h2txyewy\\ShellExperienceHost.exe",
        std::wstring(winDir,winLen)+L"\\SystemApps\\ShellExperienceHost_cw5n1h2txyewy\\ShellExperienceHost.exe"
    };
    HWND hwnd{};
    while ((hwnd=FindWindowExW(nullptr,hwnd,L"ControlCenterWindow",nullptr))) {
        DWORD cloaked{},pid{};
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || !MonitorFromWindow(hwnd,MONITOR_DEFAULTTONULL) ||
            FAILED(DwmGetWindowAttribute(hwnd,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) || cloaked ||
            !GetWindowThreadProcessId(hwnd,&pid)) continue;
        wchar_t path[MAX_PATH]{};
        const auto process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        if (!process) continue;
        DWORD length=MAX_PATH;
        const auto ok=QueryFullProcessImageNameW(process,0,path,&length);
        CloseHandle(process);
        if (!ok) continue;
        bool match=false;
        for (const auto& host:hosts) if (!_wcsicmp(path,host.c_str())) {match=true;break;}
        DWORD current{};
        if (match && GetWindowThreadProcessId(hwnd,&current) && pid==current) return hwnd;
    }
    return nullptr;
}
}
