// 在私有桌面内重放外壳接管。真实执行窗口可见性、所有权和保护进程逻辑，
// 外壳查找只指向本测试进程。即使桌面隔离失效，测试程序也不允许设置工作区。
#include "Services/ShellVisibility.h"
#include <commctrl.h>
#include <cstdio>
#include <string>

namespace fixture {
constexpr wchar_t prefix[]=L"Lume.Test.Shell.";
constexpr wchar_t hostClass[]=L"Lume.Test.Shell.Host";
constexpr wchar_t key[]=L"Lume.ShellVisibility.Owner.2";
HWND bar{},side{},view{},list{};
constexpr COLORREF tint=RGB(33,88,144);
constexpr BYTE opacity=173;
constexpr UINT verify=WM_APP+33;
bool isolated() {
    DWORD size{};
    wchar_t name[128]{};
    return GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,name,sizeof(name),&size) &&
           std::wstring_view(name).starts_with(prefix);
}
HWND shell() {
    return isolated()?FindWindowW(hostClass,nullptr):nullptr;
}
BOOL noSettings(UINT,UINT,void*,UINT) {
    std::fputs("测试不允许改动系统设置。\n",stderr);
    return FALSE;
}
}
#define GetShellWindow fixture::shell
#define SystemParametersInfoW fixture::noSettings
#include "Services/ShellVisibility.cpp"
#undef SystemParametersInfoW
#undef GetShellWindow

namespace fixture {
HWND create(const wchar_t* name,HWND parent=nullptr) {
    const auto style=parent?WS_CHILD:WS_POPUP;
    return CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,name,L"",style|WS_VISIBLE,
                           0,0,160,40,parent,nullptr,GetModuleHandleW(nullptr),nullptr);
}
bool checks(HWND window,DWORD pid,bool shown) {
    return window && (IsWindowVisible(window)!=FALSE)==shown &&
           reinterpret_cast<ULONG_PTR>(GetPropW(window,key))==pid;
}
bool barState(HWND window,DWORD pid,bool masked) {
    if (!checks(window,pid,true) || lume::shell::IsHidden(window)!=masked) return false;
    const auto style=GetWindowLongPtrW(window,GWL_EXSTYLE);
    BYTE alpha{};
    DWORD flags{};
    COLORREF color{};
    const bool layered=GetLayeredWindowAttributes(window,&color,&alpha,&flags)!=FALSE;
    if (masked) return (style&lume::barMask)==lume::barMask && layered && (flags&LWA_ALPHA) && !alpha;
    if (GetPropW(window,lume::leftKey) || GetPropW(window,lume::rightKey) || GetPropW(window,lume::bottomKey) ||
        GetPropW(window,lume::styleKey) || GetPropW(window,lume::layerKey) || GetPropW(window,lume::colorKey))
        return false;
    if (window==side) return !(style&lume::barMask);
    return (style&lume::barMask)==WS_EX_LAYERED && layered && flags==(LWA_ALPHA|LWA_COLORKEY) &&
           alpha==opacity && color==tint;
}
bool bars(DWORD pid) {
    return barState(bar,pid,pid!=0) && barState(side,pid,pid!=0);
}
bool roundTripStyles() {
    using namespace lume::shell;
    const auto pid=GetCurrentProcessId();
    const auto base=GetWindowLongPtrW(side,GWL_EXSTYLE);
    constexpr DWORD styles[]{WS_EX_TRANSPARENT,WS_EX_LAYERED,WS_EX_LAYERED|WS_EX_TRANSPARENT};
    constexpr DWORD modes[]{0,LWA_COLORKEY,LWA_ALPHA,LWA_COLORKEY|LWA_ALPHA};
    for (const auto extra:styles) {
        for (const DWORD mode:modes) {
            if (mode && !(extra&WS_EX_LAYERED)) continue;
            SetWindowLongPtrW(side,GWL_EXSTYLE,base);
            SetWindowLongPtrW(side,GWL_EXSTYLE,base|extra);
            if (mode && !SetLayeredWindowAttributes(side,tint,opacity,mode)) return false;
            COLORREF color{},restoredColor{};
            DWORD flags{},restoredFlags{};
            BYTE alpha{},restoredAlpha{};
            const auto layered=GetLayeredWindowAttributes(side,&color,&alpha,&flags);
            if (!Hide(side,pid) || !barState(side,pid,true) || !Release(side,pid) ||
                !checks(side,0,true) || GetWindowLongPtrW(side,GWL_EXSTYLE)!=(base|extra) ||
                GetLayeredWindowAttributes(side,&restoredColor,&restoredAlpha,&restoredFlags)!=layered ||
                flags!=restoredFlags || (flags&LWA_COLORKEY && color!=restoredColor) ||
                (flags&LWA_ALPHA && alpha!=restoredAlpha)) {
                std::fprintf(stderr,"style %lx, mode %lu: restored flags %lu, alpha %u\n",extra,mode,restoredFlags,restoredAlpha);
                return false;
            }
        }
    }
    SetWindowLongPtrW(side,GWL_EXSTYLE,base);
    return true;
}
bool replaceBar() {
    if (bar) DestroyWindow(bar);
    bar=create(L"Shell_TrayWnd");
    if (!bar) return false;
    SetWindowLongPtrW(bar,GWL_EXSTYLE,GetWindowLongPtrW(bar,GWL_EXSTYLE)|WS_EX_LAYERED);
    return SetLayeredWindowAttributes(bar,tint,opacity,LWA_COLORKEY|LWA_ALPHA)!=FALSE;
}
std::wstring resumeEvent(DWORD pid) {
    return L"Local\\Lume.Test.Shell.Resume."+std::to_wstring(pid);
}
LRESULT CALLBACK procedure(HWND h,UINT msg,WPARAM w,LPARAM l) {
    if (msg!=verify) return DefWindowProcW(h,msg,w,l);
    const DWORD pid=static_cast<DWORD>(w);
    switch(l) {
    case 0: return bars(pid) && checks(list,pid,false);
    case 1: return bars(pid) && checks(list,0,true);
    case 2: return bars(0) && checks(list,pid,false);
    case 3: return bars(0) && checks(list,0,true);
    case 4: return checks(bar,0,false) && barState(side,0,true) && checks(list,0,false);
    case 5: return replaceBar();
    case 6: return barState(bar,0,false) && barState(side,pid,true) && checks(list,pid,false);
    case 7: return SetLayeredWindowAttributes(bar,0,255,LWA_ALPHA) && !lume::shell::IsHidden(bar);
    case 8:
        SetWindowLongPtrW(side,GWL_EXSTYLE,GetWindowLongPtrW(side,GWL_EXSTYLE)&~WS_EX_TRANSPARENT);
        return !lume::shell::IsHidden(side);
    case 9:
        ShowWindow(bar,SW_HIDE);
        return checks(bar,pid,false);
    case 10:
        ShowWindow(bar,SW_HIDE);
        return checks(bar,0,false);
    case 11:
        // 先让子进程进入 Restore，再阻塞主副栏共用的消息线程，越过首轮守护探测。
        ReplyMessage(TRUE);
        Sleep(490);
        return TRUE;
    case 12: {
        // 显式握手，确保测试机快慢都能覆盖初次归还和稳定检查两次超时。
        const auto resume=OpenEventW(SYNCHRONIZE,FALSE,resumeEvent(pid).c_str());
        if (!resume) return FALSE;
        ReplyMessage(TRUE);
        WaitForSingleObject(resume,4000);
        CloseHandle(resume);
        return TRUE;
    }
    }
    return 0;
}

int owner(std::wstring_view scenario) {
    const auto host=shell();
    if (!host) return 11;
    auto confirm=[&](int step) {return SendMessageW(host,verify,GetCurrentProcessId(),step)!=0;};
    lume::ShellVisibility visibility;
    if (scenario==L"--runtime") {
        for (bool late:{false,true}) {
            lume::Handle resume(CreateEventW(nullptr,TRUE,FALSE,resumeEvent(GetCurrentProcessId()).c_str()),CloseHandle);
            if (!resume || !visibility.Apply(true,false) || !confirm(1) || !confirm(12)) return 32;
            const bool pending=!visibility.Apply(false,false) && visibility.HasPendingRelease() &&
                               visibility.NeedsBarRepair() && visibility.TaskbarHidden();
            const bool waiting=!late || (!visibility.SyncWorkArea() && visibility.HasPendingRelease() &&
                                         visibility.NeedsBarRepair() && visibility.TaskbarHidden());
            SetEvent(resume.get());
            if (!pending || !waiting || !confirm(1)) return 33;
            // 进程仍在运行，只有本次复核能完成归还，下一次应不再报告变化。
            if (!visibility.SyncWorkArea() || visibility.HasPendingRelease() || visibility.NeedsBarRepair() ||
                visibility.TaskbarHidden() || !confirm(3) || visibility.SyncWorkArea()) return 34;
        }
        return 0;
    }
    if (scenario==L"--stall") {
        if (!visibility.Apply(true,false) || !confirm(1) || !confirm(11)) return 27;
        visibility.Restore();
        return confirm(3)?0:28;
    }
    if (!visibility.Apply(true,true)) return 12;
    if (scenario==L"--original") {
        if (!confirm(4)) return 13;
        visibility.Restore();
        return 0;
    }
    if (!confirm(0)) return 14;
    const auto primary=FindWindowW(L"Shell_TrayWnd",nullptr);
    if (!visibility.PeekPrimary(true) || !visibility.RehideBar(primary) || !visibility.Refresh() ||
        !confirm(6)) return 19;
    if (scenario==L"--peek-exit") ExitProcess(0);
    const auto secondary=FindWindowW(L"Shell_SecondaryTrayWnd",nullptr);
    if (visibility.InterestedBar(primary) || !visibility.InterestedBar(secondary) || !confirm(8) ||
        !visibility.NeedsBarRepair() || !visibility.SyncWorkArea() || visibility.NeedsBarRepair() ||
        !visibility.Peeking() || !confirm(6)) return 35;
    if (!confirm(10) || visibility.NeedsBarRepair() || !visibility.PeekPrimary(false) || !confirm(0)) return 25;
    // 只模拟预留标记，不设置实际工作区。
    if (!SetPropW(primary,lume::leftKey,lume::Marker(1)) || !visibility.PeekPrimary(true) ||
        !confirm(9) || visibility.NeedsBarRepair() || !visibility.PeekPrimary(false) ||
        !RemovePropW(primary,lume::leftKey) || !confirm(0)) return 29;
    if (!visibility.InterestedBar(primary) || !visibility.InterestedBar(secondary) ||
        visibility.InterestedBar(FindWindowExW(FindWindowExW(host,nullptr,L"SHELLDLL_DefView",nullptr),
                                              nullptr,L"SysListView32",nullptr))) return 30;
    auto repair=[&] {
        if (!visibility.NeedsBarRepair()) return false;
        if (!visibility.SyncWorkArea()) return false;
        return confirm(0) && !visibility.NeedsBarRepair();
    };
    if (visibility.NeedsBarRepair() || !confirm(7) || !repair()) return 20;
    if (!confirm(8) || !repair()) return 21;
    if (!lume::shell::Release(secondary,GetCurrentProcessId()) || !repair()) return 31;
    if (!confirm(7) || !confirm(8)) return 22;
    visibility.SyncWorkArea();
    if (!confirm(0) || !confirm(9) || !repair()) return 23;
    if (!confirm(7) || !visibility.TaskbarHidden() || !confirm(0)) return 24;
    if (!confirm(5) || !visibility.Refresh() || !confirm(0)) return 15;
    if (scenario==L"--abrupt") {
        // 仅结束本测试分支，守护进程必须独立交还主副任务栏和桌面图标。
        ExitProcess(0);
    }
    if (!visibility.PeekPrimary(true) || !confirm(5) || !visibility.PeekPrimary(false) ||
        visibility.Peeking() || !confirm(0)) return 26;
    if (!visibility.Apply(true,false) || !confirm(1)) return 16;
    if (!visibility.Apply(false,true) || !confirm(2)) return 17;
    visibility.Restore();
    visibility.Restore();
    return confirm(3)?0:18;
}

bool run(std::wstring& desktop,const wchar_t* scenario,bool original) {
    ShowWindow(list,original?SW_HIDE:SW_SHOWNOACTIVATE);
    if (original) {
        ShowWindow(bar,SW_HIDE);
        SetWindowLongPtrW(side,GWL_EXSTYLE,GetWindowLongPtrW(side,GWL_EXSTYLE)|lume::barMask);
        if (!SetLayeredWindowAttributes(side,0,0,LWA_ALPHA)) return false;
    }
    wchar_t file[32768]{};
    if (!GetModuleFileNameW(nullptr,file,32768)) return false;
    std::wstring cmd=L"\""+std::wstring(file)+L"\" "+scenario;
    STARTUPINFOW start{sizeof(start)};
    start.lpDesktop=desktop.data();
    PROCESS_INFORMATION p{};
    if (!CreateProcessW(file,cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&start,&p)) return false;
    CloseHandle(p.hThread);
    const auto until=GetTickCount64()+8000;
    DWORD code=STILL_ACTIVE;
    bool done=false;
    for (;;) {
        MSG msg{};
        while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&msg);
        if (GetExitCodeProcess(p.hProcess,&code) && code!=STILL_ACTIVE) {
            if (code) break;
            done=original ? checks(bar,0,false) && barState(side,0,true) && checks(list,0,false)
                          : bars(0) && checks(list,0,true);
            if (done) break;
        }
        if (GetTickCount64()>until) break;
        MsgWaitForMultipleObjects(0,nullptr,FALSE,20,QS_ALLINPUT);
    }
    // 进程句柄仍在，确保回收时原进程号不被复用。分别模拟新旧版本的残留。
    if (done && !original) {
        using namespace lume::shell;
        done=Hide(bar,p.dwProcessId) && barState(bar,p.dwProcessId,true) &&
             Reclaim(bar)==Recovery::Done && barState(bar,0,false);
        ShowWindow(side,SW_HIDE);
        done=done && SetPropW(side,key,lume::Marker(p.dwProcessId)) &&
             Reclaim(side)==Recovery::Done && barState(side,0,false);
    }
    CloseHandle(p.hProcess);
    if (!done) std::fwprintf(stderr,L"%ls 测试进程返回 %lu，恢复状态不符。\n",scenario,code);
    return done;
}
int test(std::wstring& desktop) {
    if (!isolated() || shell() || FindWindowW(L"Shell_TrayWnd",nullptr)) return 1;
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_LISTVIEW_CLASSES};
    if (!InitCommonControlsEx(&controls)) return 2;
    for (auto name:{hostClass,L"Shell_TrayWnd",L"Shell_SecondaryTrayWnd",L"SHELLDLL_DefView"}) {
        WNDCLASSW wc{};
        wc.hInstance=GetModuleHandleW(nullptr);
        wc.lpszClassName=name;
        wc.lpfnWndProc=procedure;
        if (!RegisterClassW(&wc)) return 3;
    }
    const auto host=create(hostClass);
    side=create(L"Shell_SecondaryTrayWnd");
    if (!host || !side || !replaceBar() || !bars(0) || !roundTripStyles()) return 4;
    view=create(L"SHELLDLL_DefView",host);
    list=create(L"SysListView32",view);
    if (!view || !list || !checks(list,0,true)) return 5;
    const auto ok=run(desktop,L"--normal",false) && run(desktop,L"--stall",false) &&
                  run(desktop,L"--runtime",false) && run(desktop,L"--abrupt",false) &&
                  run(desktop,L"--peek-exit",false) && run(desktop,L"--original",true);
    DestroyWindow(host);
    DestroyWindow(bar);
    DestroyWindow(side);
    return ok?0:6;
}
}

int wmain(int argc,wchar_t** argv) {
    using namespace fixture;
    if (argc==2) {
        if (!isolated()) return 9;
        const std::wstring_view args=argv[1];
        if (args.starts_with(L"--shell-guard=")) return lume::ShellVisibility::Guard(args);
        return owner(args);
    }
    const auto prior=GetThreadDesktop(GetCurrentThreadId());
    auto name=prefix+std::to_wstring(GetCurrentProcessId());
    const auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) return 77;
    const int code=test(name);
    SetThreadDesktop(prior);
    CloseDesktop(desktop);
    if (!code) std::puts("主副任务栏透明穿透、临时查看、漂移自愈、重建、守护恢复、旧版回收和原始隐藏状态均已验证。");
    return code;
}
