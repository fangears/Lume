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
HWND bar{},view{},list{};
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
bool replaceBar() {
    if (bar) DestroyWindow(bar);
    bar=create(L"Shell_TrayWnd");
    return bar!=nullptr;
}
LRESULT CALLBACK procedure(HWND h,UINT msg,WPARAM w,LPARAM l) {
    if (msg!=verify) return DefWindowProcW(h,msg,w,l);
    const DWORD pid=static_cast<DWORD>(w);
    switch(l) {
    case 0: return checks(bar,pid,false) && checks(list,pid,false);
    case 1: return checks(bar,pid,false) && checks(list,0,true);
    case 2: return checks(bar,0,true) && checks(list,pid,false);
    case 3: return checks(bar,0,true) && checks(list,0,true);
    case 4: return checks(bar,pid,false) && checks(list,0,false);
    case 5: return replaceBar();
    }
    return 0;
}

int owner(std::wstring_view scenario) {
    const auto host=shell();
    if (!host) return 11;
    auto confirm=[&](int step) {return SendMessageW(host,verify,GetCurrentProcessId(),step)!=0;};
    lume::ShellVisibility visibility;
    if (!visibility.Apply(true,true)) return 12;
    if (scenario==L"--original") {
        if (!confirm(4)) return 13;
        visibility.Restore();
        return 0;
    }
    if (!confirm(0)) return 14;
    if (!confirm(5) || !visibility.Refresh() || !confirm(0)) return 15;
    if (scenario==L"--abrupt") {
        // 模拟在执行清理前进程结束。仅结束本测试分支，守护进程必须独立交还两处。
        ExitProcess(0);
    }
    if (!visibility.Apply(true,false) || !confirm(1)) return 16;
    if (!visibility.Apply(false,true) || !confirm(2)) return 17;
    visibility.Restore();
    visibility.Restore();
    return confirm(3)?0:18;
}

bool run(std::wstring& desktop,const wchar_t* scenario,bool original) {
    ShowWindow(list,original?SW_HIDE:SW_SHOWNOACTIVATE);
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
            done=checks(bar,0,true) && checks(list,0,!original);
            if (done) break;
        }
        if (GetTickCount64()>until) break;
        MsgWaitForMultipleObjects(0,nullptr,FALSE,20,QS_ALLINPUT);
    }
    CloseHandle(p.hProcess);
    if (!done) std::fwprintf(stderr,L"%ls 测试进程返回 %lu，恢复状态不符。\n",scenario,code);
    return done;
}
int test(std::wstring& desktop) {
    if (!isolated() || shell() || FindWindowW(L"Shell_TrayWnd",nullptr)) return 1;
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_LISTVIEW_CLASSES};
    if (!InitCommonControlsEx(&controls)) return 2;
    for (auto name:{hostClass,L"Shell_TrayWnd",L"SHELLDLL_DefView"}) {
        WNDCLASSW wc{};
        wc.hInstance=GetModuleHandleW(nullptr);
        wc.lpszClassName=name;
        wc.lpfnWndProc=procedure;
        if (!RegisterClassW(&wc)) return 3;
    }
    const auto host=create(hostClass);
    if (!host || !replaceBar()) return 4;
    view=create(L"SHELLDLL_DefView",host);
    list=create(L"SysListView32",view);
    if (!view || !list || !checks(list,0,true)) return 5;
    const auto ok=run(desktop,L"--normal",false) && run(desktop,L"--abrupt",false) &&
                  run(desktop,L"--original",true);
    DestroyWindow(host);
    DestroyWindow(bar);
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
    if (!code) std::puts("正常退出、保护进程接手、任务栏重建和原始隐藏状态均已验证。");
    return code;
}
