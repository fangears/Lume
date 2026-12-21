#include "App.h"
#include "Services/DesktopPlan.h"
#include "Services/Diagnostics.h"
#include <objidl.h>
#include <gdiplus.h>
#include <commctrl.h>
#include <shellapi.h>
#include <cwchar>
#include <imm.h>
#pragma comment(lib,"imm32.lib")

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR args,int) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    using namespace lume;
    auto started = Clock::now();
    const std::wstring_view option(args);
    if (option.starts_with(L"--shell-guard=")) return ShellVisibility::Guard(option);
    const auto command=[](std::wstring_view arg){return arg.starts_with(L"--desktop-") || arg.starts_with(L"--agent");};
    if (command(option)) return DesktopPlanCommand(mainClass);
    if (option.starts_with(L'"')) {
        int count{};
        auto argv=CommandLineToArgvW(GetCommandLineW(),&count);
        if (!argv) return 2;
        const bool requested=count>1 && command(argv[1]);
        LocalFree(argv);
        if (requested) return DesktopPlanCommand(mainClass);
    }
    if (option==L"--restore-shell") return ShellVisibility::Recover();
    if (option==L"--export-diagnostics") {
        Model model;
        const auto path=DesktopSettingsPath(false);
        if (!path.empty() && GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES) model.Load(path);
        DiagnosticsSummary summary{};
        summary.showDock=model.showDock;
        summary.showMenuBar=model.showMenuBar;
        summary.hideTaskbar=model.hideTaskbar;
        summary.showZones=model.showZones;
        summary.stageMode=model.stageMode;
        summary.displayCount=GetSystemMetrics(SM_CMONITORS);
        const auto exported=Diagnostics::Instance().ExportBundle(summary);
        return exported.ok?0:5;
    }
    if (option.starts_with(update::applyOption)) return update::Apply(option.substr(std::size(update::applyOption)-1));
    App::Startup startup=App::Startup::Normal;
    if (option==L"--settings") startup=App::Startup::Settings;
    if (option==L"--updates") startup=App::Startup::Updates;
    if (option==L"--setup") startup=App::Startup::Setup;
    const bool forceSafeMode=option==L"--safe-mode";
    const bool requestReset=option==L"--reset-defaults";
    for (const std::wstring_view prefix:{update::successOption,update::failureOption}) {
        if (!option.starts_with(prefix)) continue;
        if (!update::CleanAfterRestart(option.substr(prefix.size()))) return 4;
        startup=prefix==update::successOption?App::Startup::Updates:App::Startup::UpdateFailed;
    }
    // 一次性找回指定进程唯一的离屏窗口，不改变焦点或启动第二个常驻实例。
    constexpr std::wstring_view recover = L"--recover-pid=";
    if (option.starts_with(recover)) {
        const auto digits = option.substr(recover.size());
        if (digits.empty() || digits.find_first_not_of(L"0123456789") != digits.npos) return 4;
        const auto pid = std::wcstoull(digits.data(), nullptr, 10);
        if (!pid || pid > MAXDWORD) return 4;
        struct ComScope {
            HRESULT result=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
            ~ComScope() {if (SUCCEEDED(result)) CoUninitialize();}
        } comScope;
        WindowService windows;
        HWND target{};
        for (const auto& item : windows.Snapshot()) {
            if (item.processId != pid) continue;
            if (target) return 5;
            target = item.handle;
        }
        if (!target) return 5;
        return windows.Recover(target) ? 0 : 6;
    }
    // 主屏为 1，后续屏幕采用当前枚举顺序。仅切换指定屏幕的台前调度。
    const bool requestRail=option==L"--rail" || option.starts_with(L"--rail=");
    const bool requestSettings=startup!=App::Startup::Normal;
    constexpr std::wstring_view reservePrefix=L"--reserve=";
    const bool requestSpace=option.starts_with(reservePrefix);
    bool reserve=false;
    unsigned display=0;
    if (requestSpace) {
        const auto spec=option.substr(reservePrefix.size());
        const auto comma=spec.find(L',');
        if (!comma || comma>3 || spec.substr(0,comma).find_first_not_of(L"0123456789")!=spec.npos) return 4;
        const auto setting=spec.substr(comma+1);
        if (setting!=L"on" && setting!=L"off") return 4;
        reserve=setting==L"on";
        display=wcstoul(spec.data(),nullptr,10);
        if (!display) return 4;
    }
    if (option.starts_with(L"--rail=")) {
        const auto digits=option.substr(7);
        if (digits.empty() || digits.size()>3 || digits.find_first_not_of(L"0123456789")!=digits.npos) return 4;
        display=wcstoul(digits.data(),nullptr,10);
        if (!display) return 4;
    }
    HANDLE lock = CreateMutexW(nullptr,FALSE,desktopLock);
    if (!lock) return 1;
    if (GetLastError()==ERROR_ALREADY_EXISTS || requestRail || requestSpace || requestReset || option==L"--quit" || option==L"--status") {
        HWND wnd = FindWindowW(mainClass,nullptr);
        if (wnd && option!=L"--quiet") {
            DWORD pid{};
            GetWindowThreadProcessId(wnd,&pid);
            const auto self=update::ImagePath();
            HANDLE target=pid?OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid):nullptr;
            const auto other=target?update::ImagePath(target):std::wstring{};
            if (target) CloseHandle(target);
            const bool sameImage=!self.empty() && !other.empty() &&
                CompareStringOrdinal(self.c_str(),-1,other.c_str(),-1,TRUE)==CSTR_EQUAL;
            if (sameImage) {
                if (option!=L"--status" && !requestSpace && !requestReset) AllowSetForegroundWindow(pid);
                if (requestSpace) {
                    const bool sent=!!PostMessageW(wnd,setReserve,display,reserve);
                    CloseHandle(lock);
                    return sent?0:5;
                }
                if (requestReset) {
                    const bool sent=!!PostMessageW(wnd,resetDefaults,0,0);
                    CloseHandle(lock);
                    return sent?0:5;
                }
                const WPARAM settingsParam=startup==App::Startup::Setup?2:(startup!=App::Startup::Settings?1:0);
                PostMessageW(wnd,option==L"--quit" ? quit : requestRail ? openRail : requestSettings?openSettings:
                             option==L"--status"?diagnose:openBoard,requestSettings?settingsParam:display,0);
            } else {
                CloseHandle(lock);
                return (requestSpace || requestReset)?5:0;
            }
        } else if (requestReset) {
            Model model;
            const auto path=DesktopSettingsPath(true);
            if (path.empty()) {CloseHandle(lock);return 4;}
            if (GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES) model.Load(path);
            model.ResetDefaults(ResetMode::Defaults);
            const bool saved=model.Save(path);
            CloseHandle(lock);
            return saved?0:4;
        }
        CloseHandle(lock);
        return requestSpace?5:0;
    }
    // 常驻窗口只接收鼠标与快捷键。名称输入由按需启动的独立对话框线程处理。
    ImmDisableIME(GetCurrentThreadId());
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_WIN95_CLASSES|ICC_DATE_CLASSES};
    InitCommonControlsEx(&controls);
    const auto com = OleInitialize(nullptr);
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok) {
        if (SUCCEEDED(com)) OleUninitialize();
        CloseHandle(lock);
        return 2;
    }
    int code;
    const bool profiling=option==L"--profile";
    auto& diagnostics=Diagnostics::Instance();
    SessionOutcome session{};
    if (!profiling) {
        session=diagnostics.BeginSession(Diagnostics::NowEpochSeconds(),GetCurrentProcessId(),forceSafeMode);
        if (session.recoveredFromUnclean || session.safeMode) ShellVisibility::Recover();
        Diagnostics::InstallCrashHandler(diagnostics,[] { ShellVisibility::Recover(); });
    }
    {
        App app;
        code = app.Run(option==L"--quiet" || requestSettings,profiling,started,startup,session.safeMode);
    }
    if (!profiling) {
        Diagnostics::UninstallCrashHandler();
        diagnostics.EndSession();
    }
    Gdiplus::GdiplusShutdown(token);
    if (SUCCEEDED(com)) OleUninitialize();
    CloseHandle(lock);
    return code;
}
