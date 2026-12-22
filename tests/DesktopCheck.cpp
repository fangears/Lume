// 桌面集成检查。默认只读取统计，另有独立测试窗口和临时外壳恢复测试。
#include "Services/WindowService.h"
#include "Services/StageManager.h"
#include "Services/ShellVisibility.h"
#include "Services/ShellOwnership.h"
#include <shobjidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string_view>

namespace {
using lume::shell::IsHidden;
using Microsoft::WRL::ComPtr;
struct WindowScope {
    HWND hwnd{};
    ~WindowScope() { if (hwnd) DestroyWindow(hwnd); }
};
struct ComScope {
    HRESULT result{CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)};
    ~ComScope(){ if (SUCCEEDED(result)) CoUninitialize(); }
};

HWND DesktopList() {
    HWND host=GetShellWindow(),icons{};
    HWND worker{};
    do {
        HWND view=FindWindowExW(host,nullptr,L"SHELLDLL_DefView",nullptr);
        if (view) icons=FindWindowExW(view,nullptr,L"SysListView32",nullptr);
        if (icons) break;
        worker=FindWindowExW(nullptr,worker,L"WorkerW",nullptr);
        host=worker;
    } while (worker);
    return icons;
}

void Report() {
    MONITORINFO screen{sizeof(screen)};
    GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&screen);
    HWND bar=FindWindowW(L"Shell_TrayWnd",nullptr);
    HWND icons=DesktopList();
    HWND side{};
    int secondary=0,sideVisible=0;
    LONG bandHeight{},barHeight{};
    UINT sideDpi{};
    while ((side=FindWindowExW(nullptr,side,L"Shell_SecondaryTrayWnd",nullptr))) {
        ++secondary;
        if (!IsHidden(side)) ++sideVisible;
        MONITORINFO info{sizeof(info)};
        RECT r{};
        if (GetMonitorInfoW(MonitorFromWindow(side,MONITOR_DEFAULTTONULL),&info) && GetWindowRect(side,&r)) {
            bandHeight=info.rcMonitor.bottom-info.rcWork.bottom;
            barHeight=r.bottom-r.top;
            sideDpi=GetDpiForWindow(side);
        }
    }
    const RECT& r=screen.rcWork;
    int visible=0, exposed=0,covered=0;
    lume::WindowService service;
    const auto items=service.Snapshot();
    const int minimized=static_cast<int>(std::count_if(items.begin(),items.end(),[](auto& a){return a.isMinimized;}));
    bool desktop=service.IsDesktopForeground();
    HWND panel{};
    int sideDocks=0,sideFits=0,sideHit=0;
    while ((panel=FindWindowExW(nullptr,panel,L"Lume.SideDock",nullptr))) {
        if (!IsWindowVisible(panel)) continue;
        RECT dock{};
        MONITORINFO display{sizeof(display)};
        if (!GetWindowRect(panel,&dock) || !GetMonitorInfoW(MonitorFromWindow(panel,MONITOR_DEFAULTTONULL),&display))
            continue;
        ++sideDocks;
        if (!(display.dwFlags&MONITORINFOF_PRIMARY) && dock.top>=display.rcWork.bottom &&
            dock.bottom<=display.rcMonitor.bottom && dock.left>=display.rcWork.left && dock.right<=display.rcWork.right)
            ++sideFits;
        if (WindowFromPoint({(dock.left+dock.right)/2,(dock.top+dock.bottom)/2})==panel) ++sideHit;
    }
    int rails=0,railHits=0,railFit=0;
    for (const auto name:{L"Lume.Rail",L"Lume.SideRail"}) {
        panel=nullptr;
        while ((panel=FindWindowExW(nullptr,panel,name,nullptr))) {
            if (!IsWindowVisible(panel)) continue;
            RECT box{};
            MONITORINFO monitor{sizeof(monitor)};
            if (!GetWindowRect(panel,&box) || box.right-box.left<40 ||
                !GetMonitorInfoW(MonitorFromWindow(panel,MONITOR_DEFAULTTONULL),&monitor)) continue;
            ++rails;
            if (box.left>=monitor.rcMonitor.left && box.right<=monitor.rcMonitor.right &&
                box.top>=monitor.rcMonitor.top && box.bottom<=monitor.rcMonitor.bottom &&
                (bool(monitor.dwFlags&MONITORINFOF_PRIMARY)==(name[5]==L'R'))) ++railFit;
            auto mask=CreateRectRgn(0,0,0,0);
            if (GetWindowRgn(panel,mask)!=ERROR) {
                bool hit=false;
                for (int y=3;!hit && y<box.bottom-box.top;y+=9) for (int x=7;!hit && x<box.right-box.left;x+=11)
                    if (PtInRegion(mask,x,y) && WindowFromPoint({box.left+x,box.top+y})==panel) hit=true;
                railHits+=hit;
            }
            DeleteObject(mask);
        }
    }
    while ((panel=FindWindowExW(nullptr,panel,L"Lume.Zone",nullptr))) {
        RECT zone{};
        if (!IsWindowVisible(panel) || IsIconic(panel) || !GetWindowRect(panel,&zone)) continue;
        ++visible;
        POINT middle{(zone.left+zone.right)/2,(zone.top+zone.bottom)/2};
        auto target=WindowFromPoint(middle);
        if (target==panel) ++exposed;
        DWORD pid{},shellPid{};
        GetWindowThreadProcessId(GetShellWindow(),&shellPid);
        GetWindowThreadProcessId(target,&pid);
        if (pid==shellPid) ++covered;
    }
    std::printf("{\"rails\":%d,\"railHits\":%d,\"railFit\":%d,",rails,railHits,railFit);
    std::printf("\"desktop\":%d,\"coveredByShell\":%d,\"windows\":%zu,\"minimized\":%d,",desktop,covered,items.size(),minimized);
    std::printf("\"secondaryTaskbars\":%d,\"secondaryVisible\":%d,",secondary,sideVisible);
    std::printf("\"sideBandHeight\":%ld,\"sideBarHeight\":%ld,\"sideDpi\":%u,",bandHeight,barHeight,sideDpi);
    std::printf("\"sideDocks\":%d,\"sideFits\":%d,\"sideHit\":%d,",sideDocks,sideFits,sideHit);
    std::printf("\"taskbar\":%d,\"icons\":%d,\"zones\":%d,\"exposed\":%d,\"work\":[%ld,%ld,%ld,%ld]}\n",
        bar?!IsHidden(bar):-1,icons?!!IsWindowVisible(icons):-1,visible,exposed,r.left,r.top,r.right,r.bottom);
}

// 只核对不同屏幕的命中分类，不发鼠标或激活消息，也不记录窗口标题。
int DesktopPoints() {
    struct Stats {int monitors{},background{},apps{},mismatch{};} stats;
    EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR monitor,HDC,LPRECT bounds,LPARAM value)->BOOL {
        auto& test=*reinterpret_cast<Stats*>(value);
        ++test.monitors;
        DWORD shell{};
        GetWindowThreadProcessId(GetShellWindow(),&shell);
        for (int x:{2,6,16,48,89,98}) for (int y:{7,24,43,58,71,92}) {
            POINT point{bounds->left+MulDiv(bounds->right-bounds->left,x,100),
                        bounds->top+MulDiv(bounds->bottom-bounds->top,y,100)};
            auto before=WindowFromPoint(point);
            auto hit=lume::WindowService::DesktopPoint(point);
            if (!before || WindowFromPoint(point)!=before) continue;
            DWORD owner{};
            GetWindowThreadProcessId(before,&owner);
            if (hit) {
                if (hit!=monitor || !shell || shell!=owner) ++test.mismatch;
                ++test.background;
            } else if (owner && owner!=shell) ++test.apps;
        }
        return TRUE;
    },reinterpret_cast<LPARAM>(&stats));
    std::printf("{\"monitors\":%d,\"blank\":%d,\"nonShell\":%d,\"mismatch\":%d}\n",
                stats.monitors,stats.background,stats.apps,stats.mismatch);
    return stats.mismatch?1:!stats.background?77:0;
}

void DispatchPending() {
    MSG msg{};
    while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

int ShellRecovery() {
    if (FindWindowW(L"Lume.Desktop.Board.1",nullptr)) return 77;
    std::vector<std::pair<HWND,bool>> windows;
    auto record=[&](HWND h){if (h) windows.emplace_back(h,!IsHidden(h));};
    record(FindWindowW(L"Shell_TrayWnd",nullptr));
    record(DesktopList());
    HWND side{};
    while ((side=FindWindowExW(nullptr,side,L"Shell_SecondaryTrayWnd",nullptr))) record(side);
    if (windows.empty()) return 77;
    std::vector<std::pair<HMONITOR,RECT>> areas;
    for (const auto& [hwnd,visible]:windows) {
        const auto monitor=MonitorFromWindow(hwnd,MONITOR_DEFAULTTONULL);
        MONITORINFO info{sizeof(info)};
        if (visible && monitor && GetMonitorInfoW(monitor,&info)) areas.emplace_back(monitor,info.rcWork);
    }
    wchar_t file[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr,file,MAX_PATH)) return 1;
    std::wstring cmd=L"\""+std::wstring(file)+L"\" --guard-fixture";
    STARTUPINFOW start{sizeof(start)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(file,cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&start,&pi)) return 2;
    CloseHandle(pi.hThread);
    DWORD code=0;
    if (WaitForSingleObject(pi.hProcess,6000)==WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess,&code);
    CloseHandle(pi.hProcess);
    const auto deadline=GetTickCount64()+3000;
    do {
        DispatchPending();
        if (std::ranges::all_of(windows,[](auto& item){
            return IsWindow(item.first) && !IsHidden(item.first)==item.second &&
                   !GetPropW(item.first,L"Lume.ShellVisibility.Owner.2");
        }) && std::ranges::all_of(areas,[](auto& item) {
            MONITORINFO info{sizeof(info)};
            return GetMonitorInfoW(item.first,&info) && EqualRect(&info.rcWork,&item.second);
        })) {
            if (code<100 || code>199) return 3;
            std::printf("Verified crash recovery for work areas, taskbar and desktop icons, including %lu secondary bars.\n",code-100);
            return 0;
        }
        MsgWaitForMultipleObjects(0,nullptr,FALSE,20,QS_ALLINPUT);
    } while (GetTickCount64()<deadline);
    return 4;
}

int ReadOnlyScan(HWND expected) {
    lume::WindowService windows;
    const auto items=windows.Snapshot();
    return std::ranges::find(items,expected,&lume::WindowItem::handle)==items.end()?12:11;
}

bool Included(HWND expected,bool want) {
    // 应用本身跳过自己的窗口，用同一测试的只读子进程执行真实枚举。
    wchar_t file[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr,file,MAX_PATH)) return false;
    std::wstring cmd=L"\""+std::wstring(file)+L"\" --scan "+std::to_wstring(reinterpret_cast<UINT_PTR>(expected));
    PROCESS_INFORMATION pi{};
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags=STARTF_USESHOWWINDOW;
    si.wShowWindow=SW_HIDE;
    if (!CreateProcessW(file,cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi)) return false;
    CloseHandle(pi.hThread);
    DWORD code{};
    const auto deadline=GetTickCount64()+5000;
    while (GetTickCount64()<deadline) {
        DWORD result=MsgWaitForMultipleObjects(1,&pi.hProcess,FALSE,250,QS_ALLINPUT);
        if (result==WAIT_OBJECT_0) {GetExitCodeProcess(pi.hProcess,&code);break;}
        DispatchPending();
    }
    CloseHandle(pi.hProcess);
    std::printf("Expected %s, observed %s\n",want?"present":"absent",
        code==11?"present":code==12?"absent":"error");
    return code==(want?11u:12u);
}

int Desktops() {
    lume::WindowService windows;
    auto initial=windows.CurrentDesktop();
    if (initial.count<2 || !initial.index) return 77;
    std::vector<GUID> ids(initial.count);
    DWORD bytes=static_cast<DWORD>(ids.size()*sizeof(GUID));
    if (RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops",
            L"VirtualDesktopIDs",RRF_RT_REG_BINARY,nullptr,ids.data(),&bytes)!=ERROR_SUCCESS ||
            bytes!=sizeof(GUID)*ids.size()) return 77;
    ComPtr<IVirtualDesktopManager> manager;
    if (FAILED(CoCreateInstance(CLSID_VirtualDesktopManager,nullptr,CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(manager.GetAddressOf())))) return 77;
    WindowScope fixture{CreateWindowExW(WS_EX_APPWINDOW|WS_EX_LAYERED,L"STATIC",L"Lume desktop check",
        WS_POPUP|WS_MINIMIZEBOX,2,2,4,4,nullptr,nullptr,nullptr,nullptr)};
    if (!fixture.hwnd) return 1;
    SetLayeredWindowAttributes(fixture.hwnd,0,0,LWA_ALPHA);
    ShowWindow(fixture.hwnd,SW_SHOWNOACTIVATE);
    DispatchPending();
    if (!Included(fixture.hwnd,true)) return 2;
    ShowWindow(fixture.hwnd,SW_SHOWMINNOACTIVE);
    DispatchPending();
    if (!Included(fixture.hwnd,true)) return 3;
    for (const auto& id:ids) {
        if (id==initial.id) continue;
        if (windows.CurrentDesktop().id!=initial.id) return 77;
        HRESULT hr=manager->MoveWindowToDesktop(fixture.hwnd,id);
        if (FAILED(hr)) {std::printf("MoveWindowToDesktop %08lx\n",hr);return 4;}
        DispatchPending();
        if (!Included(fixture.hwnd,false)) return 5;
    }
    if (!windows.EnsureCurrentDesktop(fixture.hwnd,initial)) return 6;
    DispatchPending();
    if (!Included(fixture.hwnd,true)) return 7;
    std::printf("Verified %d real desktops without changing the active space.\n",initial.count);
    return 0;
}

constexpr LONG_PTR stageTag=0x4c5300;
constexpr UINT holdQueue=WM_APP+17;
constexpr wchar_t holding[]=L"Lume.StageTest.Holding";

HMONITOR SideScreen() {
    HMONITOR side{};
    EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR monitor,HDC,LPRECT,LPARAM data)->BOOL {
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(monitor,&info) || (info.dwFlags&MONITORINFOF_PRIMARY)) return TRUE;
        *reinterpret_cast<HMONITOR*>(data)=monitor;
        return FALSE;
    },reinterpret_cast<LPARAM>(&side));
    return side;
}

// 测试子进程不获取焦点。调度用例的窗口无标题，普通应用枚举不会将其列入侧栏。
int Fixture(bool stageOnly=false) {
    WindowScope fixture[5];
    MONITORINFO side{sizeof(side)};
    const bool second=stageOnly && GetMonitorInfoW(SideScreen(),&side);
    const int count=stageOnly?(second?5:4):3;
    for (int i=0;i<count;++i) {
        auto& hwnd=fixture[i].hwnd;
        const DWORD extra=stageOnly?(i==3?WS_EX_TOOLWINDOW:0):WS_EX_APPWINDOW;
        hwnd=CreateWindowExW(extra|WS_EX_LAYERED,L"STATIC",
            stageOnly?L"":i==0?L"Lume A":i==1?L"Lume B":L"Lume C",WS_POPUP|WS_MINIMIZEBOX,
            i==4?side.rcWork.left+2:2+i*10,i==4?side.rcWork.top+2:2,4,4,nullptr,nullptr,nullptr,nullptr);
        if (!hwnd) return 1;
        if (!SetLayeredWindowAttributes(hwnd,0,0,LWA_ALPHA)) return 2;
        ShowWindow(hwnd,i==2?SW_SHOWMINNOACTIVE:SW_SHOWNOACTIVATE);
        if (stageOnly) SetWindowLongPtrW(hwnd,GWLP_USERDATA,stageTag+i);
    }
    MSG msg{};
    auto end=GetTickCount64()+12000;
    while (GetTickCount64()<end) {
        while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            if (msg.message==WM_QUIT) return 0;
            if (stageOnly && !msg.hwnd && msg.message==holdQueue) {
                // 模拟应用短暂忙碌，让本次还原和紧随的收起确实停留在同一消息队列。
                SetPropW(fixture[0].hwnd,holding,fixture[0].hwnd);
                Sleep(250);
                RemovePropW(fixture[0].hwnd,holding);
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        MsgWaitForMultipleObjects(0,nullptr,FALSE,100,QS_ALLINPUT);
    }
    return 0;
}

HWND testForeground{};
HWND WINAPI FocusedFixture() { return testForeground; }
int focusReads{};
HWND WINAPI FocusLeftDesktop() { return ++focusReads<=2?testForeground:nullptr; }

int CheckStage(std::vector<lume::WindowItem> items, const GUID& desktop) {
    using namespace lume;
    if (items.size()!=3) return 10;
    std::ranges::sort(items,{},&WindowItem::title);
    // 同一测试进程的三个透明窗口模拟三个应用。只替换焦点读取，不切换用户的前台应用。
    for (auto& item:items) item.exePath=item.title;
    auto& a=items[0];
    auto& b=items[1];
    auto& c=items[2];
    const auto wait=[&](bool aDown,bool bDown) {
        const auto end=GetTickCount64()+1000;
        do {
            DispatchPending();
            for (auto& item:items) item.isMinimized=!!IsIconic(item.handle);
            if (!c.isMinimized) return false;
            if (a.isMinimized==aDown && b.isMinimized==bDown) return true;
            MsgWaitForMultipleObjects(0,nullptr,FALSE,8,QS_ALLINPUT);
        } while (GetTickCount64()<end);
        return false;
    };
    StageManager stage;
    if (!wait(false,false)) return 11;
    GUID different=desktop;
    ++different.Data1;
    testForeground=a.handle;
    stage.SetEnabled(true);
    stage.Focus(items,a.handle,different,FocusedFixture);
    if (stage.JustParked(b,different)) return 12;
    // 插入后台窗口但前台未变时，既不能收起新窗口，也不能重复发出请求。
    stage.Focus({a,c},a.handle,desktop,FocusedFixture);
    stage.Focus(items,a.handle,desktop,FocusedFixture);
    if (stage.JustParked(b,desktop) || !wait(false,false)) return 18;
    stage.SetEnabled(false);
    for (int i=0;i<10;++i) {
        testForeground=a.handle;
        stage.SetEnabled(true);
        stage.Focus(items,a.handle,desktop,FocusedFixture);
        if (!stage.JustParked(b,desktop) || !wait(false,true)) return 13;
        stage.Join(a,b,desktop);
        stage.Focus(items,a.handle,desktop,FocusedFixture);
        if (!wait(false,false)) return 14;
        stage.Separate(b,desktop);
        testForeground=b.handle;
        stage.Focus(items,b.handle,desktop,FocusedFixture);
        if (!stage.JustParked(a,desktop) || !wait(true,false)) return 15;
        stage.SetEnabled(false);
        if (!wait(false,false)) return 16;
    }
    for (int i=0;i<25;++i) {
        stage.SetEnabled(true);
        stage.Focus(items,b.handle,desktop,FocusedFixture);
        stage.SetEnabled(false);
    }
    MsgWaitForMultipleObjects(0,nullptr,FALSE,100,0);
    if (!wait(false,false)) return 17;
    std::puts("Verified 10 group/ungroup cycles and 25 immediate toggles on isolated child windows.");
    return 0;
}
int CheckDesktopClick(const PROCESS_INFORMATION& child,const GUID& desktop) {
    using namespace lume;
    WindowScope background{CreateWindowW(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr)};
    if (!background.hwnd) return 20;
    const auto side=SideScreen();
    const size_t expected=side?5:4;
    std::vector<WindowItem> items(expected);
    const auto deadline=GetTickCount64()+3000;
    do {
        // 只枚举测试子线程，额外检查专属标记和进程身份，不读取用户应用的快照。
        EnumThreadWindows(child.dwThreadId,[](HWND w,LPARAM data)->BOOL {
            auto& list=*reinterpret_cast<std::vector<WindowItem>*>(data);
            const auto i=static_cast<size_t>(GetWindowLongPtrW(w,GWLP_USERDATA)-stageTag);
            if (i>=list.size()) return TRUE;
            auto& item=list[i];
            item.handle=w;
            GetWindowThreadProcessId(w,&item.processId);
            item.monitor=MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST);
            item.title=item.exePath=L"Fixture "+std::to_wstring(i);
            return TRUE;
        },reinterpret_cast<LPARAM>(&items));
        if (std::ranges::all_of(items,[&](const auto& w){return w.processId==child.dwProcessId;})) break;
        if (WaitForSingleObject(child.hProcess,10)!=WAIT_TIMEOUT) return 21;
    } while (GetTickCount64()<deadline);
    const auto owned=[&](const WindowItem& w) {
        DWORD pid{};
        return GetWindowThreadProcessId(w.handle,&pid)==child.dwThreadId && pid==child.dwProcessId;
    };
    if (!std::ranges::all_of(items,owned)) return 22;
    auto& a=items[0];
    auto& b=items[1];
    auto& manual=items[2];
    auto& tool=items[3];
    const auto monitor=a.monitor;
    if (!monitor || (side && (items[4].monitor!=side || side==monitor))) return 23;
    const auto wait=[&](bool aDown,bool bDown,bool sideDown=false) {
        const auto finish=GetTickCount64()+1000;
        ULONGLONG stable{};
        do {
            if (!std::ranges::all_of(items,owned)) return false;
            for (auto& w:items) w.isMinimized=!!IsIconic(w.handle);
            if (!manual.isMinimized || tool.isMinimized) return false;
            if (a.isMinimized!=aDown || b.isMinimized!=bDown ||
                (side && items[4].isMinimized!=sideDown)) stable=0;
            else if (!stable) stable=GetTickCount64();
            else if (GetTickCount64()-stable>=32) return true;
            if (WaitForSingleObject(child.hProcess,5)!=WAIT_TIMEOUT) return false;
        } while (GetTickCount64()<finish);
        return false;
    };
    if (!wait(false,false)) return 24;
    StageManager stage;
    testForeground=background.hwnd;
    StageManager::DesktopResults report;
    const auto park=[&]{
        report.Observe();
        return stage.ParkDesktop(items,monitor,desktop,background.hwnd,FocusedFixture,&report);
    };
    if (park()) return 25;
    if (side) {
        stage.SetEnabled(true);
        if (!stage.ParkDesktop(items,side,desktop,background.hwnd,FocusedFixture) ||
            !stage.JustParked(items[4],desktop) || !wait(false,false,true)) return 37;
        stage.SetEnabled(false);
        if (!wait(false,false)) return 38;
    }
    stage.SetEnabled(true);
    stage.Join(a,b,desktop);
    testForeground=a.handle;
    stage.Focus(items,a.handle,desktop,FocusedFixture);
    if (park() || stage.ParkDesktop(items,monitor,desktop,a.handle,FocusedFixture)) return 26;
    testForeground=nullptr;
    stage.Focus(items,nullptr,desktop,FocusedFixture);
    if (park()) return 27;
    testForeground=background.hwnd;
    GUID different=desktop;
    ++different.Data1;
    if (stage.ParkDesktop(items,monitor,different,background.hwnd,FocusedFixture)) return 28;
    auto moved=a;
    moved.monitor=side?side:reinterpret_cast<HMONITOR>(UINT_PTR{1});
    if (stage.ParkDesktop({&moved,1},moved.monitor,desktop,background.hwnd,FocusedFixture)) return 29;
    auto stale=a;
    stale.processId=GetCurrentProcessId();
    if (stage.ParkDesktop({&stale,1},monitor,desktop,background.hwnd,FocusedFixture)) return 39;
    focusReads=0;
    if (stage.ParkDesktop(items,monitor,desktop,background.hwnd,FocusLeftDesktop) ||
        !wait(false,false)) return 30;

    // 模拟点击预览：只向测试窗口发出不激活的还原，前台由注入的读取函数提供。
    auto preview=[&](bool delayed=false) {
        if (!owned(a) || !ShowWindowAsync(a.handle,SW_SHOWNOACTIVATE) || !wait(false,true)) return false;
        if (delayed) {
            if (!PostThreadMessageW(child.dwThreadId,holdQueue,0,0)) return false;
            const auto stop=GetTickCount64()+1000;
            while (!GetPropW(a.handle,holding)) {
                if (GetTickCount64()>stop || WaitForSingleObject(child.hProcess,2)!=WAIT_TIMEOUT) return false;
            }
        }
        testForeground=a.handle;
        stage.Focus(items,a.handle,desktop,FocusedFixture);
        return !delayed || (WaitForSingleObject(child.hProcess,140)==WAIT_TIMEOUT && GetPropW(a.handle,holding));
    };
    if (!park() || !stage.JustParked(a,desktop) || !stage.JustParked(b,desktop) ||
        stage.JustParked(manual,desktop) || stage.JustParked(tool,desktop) || !wait(true,true)) return 31;
    report.Observe();
    if (report.Pending() || report.submitted!=2 || report.confirmed!=2 || report.unconfirmed) return 42;
    if (stage.ParkDesktop({},monitor,desktop,background.hwnd,FocusedFixture,&report) ||
        report.empty!=1 || report.skipped!=0) return 43;
    if (park() || !preview() || !wait(false,false)) return 32;
    if (report.skipped!=1 || report.empty!=1) return 44;
    testForeground=background.hwnd;
    if (!park() || !wait(true,true)) return 33;
    for (int i=0;i<5;++i) {
        report.Observe();
        if (!preview(i==4)) return 34;
        testForeground=background.hwnd;
        if (!park() || !wait(true,true)) return 35;
    }
    report.Observe();
    if (report.Pending() || report.submitted!=report.confirmed || report.superseded || report.unconfirmed) return 45;
    std::printf("Confirmed %u of %u asynchronous requests, excluding empty desktop and non-eligible windows.\n",
                report.confirmed,report.submitted);
    stage.SetEnabled(false);
    if (!wait(false,false)) return 36;
    // 已点击桌面，目标窗口还没来得及响应，又被用户点回。收起消息不能在之后抢走这个窗口。
    for (const DWORD delay:{0u,145u}) {
        stage.SetEnabled(true);
        testForeground=background.hwnd;
        if (!PostThreadMessageW(child.dwThreadId,holdQueue,0,0)) return 46;
        const auto heldUntil=GetTickCount64()+800;
        while (!GetPropW(a.handle,holding)) {
            if (GetTickCount64()>=heldUntil || WaitForSingleObject(child.hProcess,2)!=WAIT_TIMEOUT) return 47;
        }
        if (!park() || !stage.JustParked(a,desktop) || IsIconic(a.handle)) return 48;
        if (stage.CancelPendingMinimize(manual,desktop) || stage.CancelPendingMinimize(a,different) ||
            stage.CancelPendingMinimize(stale,desktop)) return 51;
        if (delay && (WaitForSingleObject(child.hProcess,delay)!=WAIT_TIMEOUT || !GetPropW(a.handle,holding) ||
            stage.JustParked(a,desktop) || !stage.CancelPendingMinimize(a,desktop) ||
            stage.CancelPendingMinimize(a,desktop))) return 52;
        testForeground=a.handle;
        stage.Focus(items,a.handle,desktop,FocusedFixture);
        if (WaitForSingleObject(child.hProcess,330)!=WAIT_TIMEOUT || !wait(false,true)) return 49;
        stage.SetEnabled(false);
        if (!wait(false,false)) return 50;
    }
    std::puts("Delayed minimize followed by an immediate return kept the last selected window open.");
    testForeground=background.hwnd;
    stage.SetEnabled(true);
    if (!park()) return 40;
    stage.SetEnabled(false);
    if (!wait(false,false)) return 41;
    std::printf("Desktop click isolation passed on %u screen(s), including group restore and quick reversal.\n",
                side?2u:1u);
    items.resize(3);
    return CheckStage(items,desktop);
}

int CheckReveal(bool stageOnly=false) {
    using namespace lume;
    WindowService service;
    auto space=service.CurrentDesktop();
    if (space.id==GUID{}) return 77;
    wchar_t file[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr,file,MAX_PATH)) return 1;
    std::wstring cmd=L"\""+std::wstring(file)+(stageOnly?L"\" --stage-fixture":L"\" --fixture");
    struct Child {
        PROCESS_INFORMATION info{};
        ~Child() {
            if (!info.hProcess) return;
            PostThreadMessageW(info.dwThreadId,WM_QUIT,0,0);
            WaitForSingleObject(info.hProcess,2000);
            CloseHandle(info.hThread);
            CloseHandle(info.hProcess);
        }
    } child;
    STARTUPINFOW si{sizeof(si)};
    if (!CreateProcessW(file,cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&child.info))
        return 2;
    if (stageOnly) return CheckDesktopClick(child.info,space.id);
    std::vector<WindowItem> items;
    auto ready=[&](bool hidden) {
        auto deadline=GetTickCount64()+3000;
        do {
            DispatchPending();
            items=service.Snapshot();
            std::erase_if(items,[&](auto& item){return item.processId!=child.info.dwProcessId;});
            if (items.size()==3 && std::ranges::all_of(items,[&](auto& item){
                return item.isMinimized==(hidden || item.title==L"Lume C");
            })) return true;
            MsgWaitForMultipleObjects(0,nullptr,FALSE,30,QS_ALLINPUT);
        } while (GetTickCount64()<deadline);
        return false;
    };
    if (!ready(false)) return 3;
    {
        DesktopReveal reveal;
        if (!reveal.Run(DesktopAction::Show,items,space.id) || !ready(true)) return 4;
        if (reveal.Next(items,space.id,false)!=DesktopAction::Restore) return 5;
        GUID other=space.id;
        ++other.Data1;
        if (reveal.Run(DesktopAction::Restore,items,other)) return 6;
        if (!reveal.Run(DesktopAction::Restore,items,space.id) || !ready(false)) return 7;
        if (!reveal.Run(DesktopAction::Show,items,space.id) || !ready(true)) return 8;
    }
    if (!ready(false)) return 9;
    std::puts("Verified reversible show desktop, isolation, retained minimization and exit recovery.");
    return CheckStage(items,space.id);
}
} // namespace
int wmain(int argc,wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc==2 && std::wstring_view(argv[1]).starts_with(L"--shell-guard="))
        return lume::ShellVisibility::Guard(argv[1]);
    if (argc==2 && std::wstring_view(argv[1])==L"--guard-fixture") {
        if (FindWindowW(L"Lume.Desktop.Board.1",nullptr)) return 77;
        lume::ShellVisibility shell;
        if (!shell.Apply(true,true) || !shell.TaskbarHidden() || !shell.IconsHidden()) return 1;
        if (!shell.Refresh()) return 1;
        HWND primary=FindWindowW(L"Shell_TrayWnd",nullptr);
        if (primary && reinterpret_cast<UINT_PTR>(GetPropW(primary,L"Lume.ShellVisibility.Owner.2"))==
                       GetCurrentProcessId()) {
            if (!IsWindowVisible(primary) || !IsHidden(primary) || !shell.PeekPrimary(true) ||
                !shell.Peeking() || !shell.RehideBar(primary) || !shell.Refresh() ||
                IsHidden(primary) || !shell.IconsHidden()) return 2;
            HWND probe{};
            while ((probe=FindWindowExW(nullptr,probe,L"Shell_SecondaryTrayWnd",nullptr)))
                if (!IsHidden(probe)) return 3;
            if (!shell.PeekPrimary(false) || shell.Peeking() || !IsWindowVisible(primary) || !IsHidden(primary)) return 4;
            if (shell.RehideBar(DesktopList()) || shell.RehideBar(GetShellWindow())) return 5;
        }
        shell.SyncWorkArea();
        // 在原任务栏和底部工作区之外也验证动态预留。仅在左侧没有其他工具时操作。
        auto reserve=[&](HWND bar) {
            const auto screen=MonitorFromWindow(bar,MONITOR_DEFAULTTONULL);
            MONITORINFO original{sizeof(original)},now{sizeof(now)};
            if (!screen || !GetMonitorInfoW(screen,&original) || shell.Anchor(screen)!=bar ||
                original.rcWork.left!=original.rcMonitor.left || original.rcWork.right-original.rcWork.left<640)
                return true;
            for (const int width:{120,120,180,0,144}) {
                auto expected=original.rcWork;
                expected.left+=width;
                if (!lume::ShellVisibility::Inset(bar,screen,width) ||
                    !GetMonitorInfoW(screen,&now) || !EqualRect(&now.rcWork,&expected) ||
                    !IsWindowVisible(bar) || !IsHidden(bar))
                    return false;
            }
            return true;
        };
        if (primary && !reserve(primary)) return 7;
        HWND side{};
        UINT hidden=0;
        while ((side=FindWindowExW(nullptr,side,L"Shell_SecondaryTrayWnd",nullptr))) {
            if (reinterpret_cast<UINT_PTR>(GetPropW(side,L"Lume.ShellVisibility.Owner.2"))==GetCurrentProcessId()) {
                if (!shell.RehideBar(side) || !IsWindowVisible(side) || !IsHidden(side)) return 6;
                if (!reserve(side)) return 8;
                ++hidden;
            }
        }
        // 模拟主进程意外退出。仅结束自身，跳过析构，依靠保护进程交还这次接管的项目。
        ExitProcess(100+hidden);
    }
    ComScope com;
    if (argc==2 && std::wstring_view(argv[1])==L"--desktop-points") return DesktopPoints();
    if (argc==2 && std::wstring_view(argv[1])==L"--shell") return ShellRecovery();
    if (argc==3 && std::wstring_view(argv[1])==L"--scan") {
        return ReadOnlyScan(reinterpret_cast<HWND>(std::wcstoull(argv[2],nullptr,10)));
    }
    if (argc==2 && std::wstring_view(argv[1])==L"--desktops") return Desktops();
    if (argc==2 && std::wstring_view(argv[1])==L"--fixture") return Fixture();
    if (argc==2 && std::wstring_view(argv[1])==L"--stage-fixture") return Fixture(true);
    if (argc==2 && std::wstring_view(argv[1])==L"--stage") return CheckReveal(true);
    if (argc==2 && std::wstring_view(argv[1])==L"--reveal") return CheckReveal();
    Report();
    return 0;
}
