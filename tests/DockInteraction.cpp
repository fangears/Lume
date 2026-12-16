// 只在独立桌面测试程序坞与台前调度窗口。子进程只发出启动成功的信号，不打开其他应用。
#include "src/App.h"
#include <imm.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <source_location>
#include <stdexcept>

namespace lume {
namespace {
constexpr wchar_t signalName[]=L"LUME_DOCK_TEST_CHILD";
void verify(bool ok,std::source_location loc=std::source_location::current()) {
    if (!ok) throw std::runtime_error("桌面交互失败，第 "+std::to_string(loc.line())+" 行");
}
const Button& item(const Layout& layout,int slot) {
    const auto it=std::ranges::find(layout.buttons,slot,&Button::dockSlot);
    verify(it!=layout.buttons.end());
    return *it;
}
POINT at(Box b,int dpi) {
    const auto r=b.pixels(dpi);
    return {(r.left+r.right)/2,(r.top+r.bottom)/2};
}
struct PrivateSettings {
    std::filesystem::path path=std::filesystem::temp_directory_path()/
        (L"LumeDockTest-"+std::to_wstring(GetCurrentProcessId())+L".layout");
    PrivateSettings() {verify(!std::filesystem::exists(path));}
    ~PrivateSettings() {std::error_code ec;std::filesystem::remove(path,ec);}
};
void enumerate(Model& m) {
    EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR screen,HDC,LPRECT,LPARAM data)->BOOL {
        auto& screens=*reinterpret_cast<std::vector<HMONITOR>*>(data);
        MONITORINFO info{sizeof(info)};
        if (GetMonitorInfoW(screen,&info)) {
            if (info.dwFlags&MONITORINFOF_PRIMARY) screens.insert(screens.begin(),screen);
            else screens.push_back(screen);
        }
        return TRUE;
    },reinterpret_cast<LPARAM>(&m.displays));
}
// 使用隔离桌面中本线程的真实窗口，不改变用户桌面的前台。窗口身份分别模拟两个应用，
// 监视器、焦点和最小化状态均来自系统。单屏设备仍会运行常规的多屏模型测试。
void checkMonitorFocus() {
    Model m;
    enumerate(m);
    if (m.displays.size()<2) {std::puts("physical dual-monitor check unavailable");return;}
    std::vector<WindowItem> items(2);
    for (int i=0;i<2;++i) {
        MONITORINFO info{sizeof(info)};
        verify(GetMonitorInfoW(m.displays[i],&info)!=FALSE);
        const auto& r=info.rcMonitor;
        auto& w=items[i];
        w.appName=L"临时窗口 "+std::to_wstring(i);
        w.exePath=L"C:\\Demo\\Test"+std::to_wstring(i)+L".exe";
        w.handle=CreateWindowExW(WS_EX_APPWINDOW,L"STATIC",w.appName.c_str(),WS_OVERLAPPEDWINDOW,
            (r.left+r.right)/2-126,(r.top+r.bottom)/2-100,252,200,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        verify(w.handle!=nullptr);
        GetWindowThreadProcessId(w.handle,&w.processId);
        ShowWindow(w.handle,SW_SHOWNOACTIVATE);
    }
    auto refresh=[&](int focus) {
        SetActiveWindow(items[focus].handle);
        const auto current=GetActiveWindow();
        verify(current==items[focus].handle);
        auto next=items;
        for (int i=0;i<2;++i) {
            auto& w=next[i];
            w.monitor=MonitorFromWindow(w.handle,MONITOR_DEFAULTTONULL);
            verify(w.monitor==m.displays[i] && IsWindowVisible(w.handle));
            w.isActive=w.handle==current;
            w.isMinimized=IsIconic(w.handle)!=FALSE;
        }
        m.PreserveFront(next,nullptr,false);
        m.SetWindows(std::move(next));
        verify(m.Dock().count==2);
        for (int i=0;i<2;++i) {
            const auto screen=m.displays[i];
            const auto rail=m.Rail(true,screen,640);
            if (IsIconic(items[i].handle)) verify(!m.FrontOn(screen) && rail.count==1 && rail.buttons[0].index==i);
            else verify(m.FrontOn(screen)==&m.windows[i] && !rail.count);
        }
    };
    for (int i=0;i<100;++i) refresh(i%2);
    for (int i=0;i<2;++i) {
        ShowWindow(items[i].handle,SW_SHOWMINNOACTIVE);
        verify(IsIconic(items[i].handle)!=FALSE);
        refresh(1-i);
        ShowWindow(items[i].handle,SW_RESTORE);
        verify(!IsIconic(items[i].handle));
        refresh(i);
        refresh(1-i);
    }
    for (const auto& w:items) DestroyWindow(w.handle);
    std::puts("physical monitors=2, native focus changes=100, minimize/restore=2, duplicate cards=0");
}
}
struct PanelTest {
    PrivateSettings settings;
    App app;
    Surface& dock=app.dock_;
    Model& m=app.model_;
    std::wstring self;
    void screenEdges() {
        enumerate(m);
        verify(!m.displays.empty());
        app.settings_=settings.path.wstring();
        app.animations_=true;
        verify(app.Create(app.board_,L"Lume.DockCheck.Board",L""));
        verify(app.Create(app.rail_,L"Lume.DockCheck.Rail",L""));
        app.dpi_=GetDpiForWindow(app.board_.hwnd);
        std::vector<WindowItem> items;
        for (auto screen:m.displays) {
            const auto index=static_cast<int>(items.size());
            const auto& r=m.stageDisplays.emplace_back(StageDisplay::Describe(screen,index)).bounds;
            if (!index) app.work_=r;
            auto& w=items.emplace_back();
            w.monitor=screen;
            w.appName=L"台前调度测试 "+std::to_wstring(index);
            w.exePath=L"C:\\Demo\\Edge"+std::to_wstring(index)+L".exe";
            w.handle=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",w.appName.c_str(),WS_POPUP,
                (r.left+r.right)/2-200,(r.top+r.bottom)/2-120,400,240,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            verify(w.handle!=nullptr);
            GetWindowThreadProcessId(w.handle,&w.processId);
            ShowWindow(w.handle,SW_SHOWNOACTIVATE);
        }
        m.SetWindows(items);
        app.CreateRails();
        app.EachRail([&](Surface& s) {
            s.strip.pinned=false;
            app.RenderRail(s,true);
        });
        const auto host=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"",WS_POPUP,
            0,0,136,39,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        verify(host!=nullptr);
        for (size_t i=0;i<items.size();++i) {
            auto* rail=app.RailFor(items[i].monitor);
            verify(rail!=nullptr);
            auto& s=*rail;
            for (auto side:{StageSide::Auto,StageSide::Left,StageSide::Right}) {
                m.SetStagePosition(i,side);
                app.RenderRail(s,true);
                const bool right=m.StageOnRight(i);
                const auto& band=s.band.bounds;
                RECT edge{};
                verify(s.layout.collapsed && s.layout.count==1 && !s.strip.Count());
                verify(IsWindowVisible(s.strip.Overlay()) && GetWindowRect(s.hwnd,&edge));
                verify(right?edge.right==band.right:edge.left==band.left);
                const POINT p{right?edge.right-1:edge.left,(edge.top+edge.bottom)/2};
                // 系统托盘菜单的隐藏宿主可能长时间持有前台。此时以本屏实际可见窗口判断遮挡。
                const auto x=right?band.right-136:band.left;
                verify(SetWindowPos(host,nullptr,x,p.y,136,39,SWP_NOACTIVATE|SWP_NOZORDER)!=FALSE);
                verify(!app.OverlapsStage(s,host));
                ShowWindow(host,SW_SHOWNOACTIVATE);
                verify(app.OverlapsStage(s,host));
                ShowWindow(host,SW_HIDE);
                auto& front=m.windows[i];
                front.stillOnStage=true;
                RECT original{};
                verify(GetWindowRect(front.handle,&original)!=FALSE);
                const UINT flags=SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOSIZE;
                verify(SetWindowPos(front.handle,nullptr,right?band.right-400:band.left,p.y,0,0,flags)!=FALSE);
                verify(app.OverlapsStage(s,host));
                verify(SetWindowPos(front.handle,nullptr,original.left,original.top,0,0,flags)!=FALSE);
                front.stillOnStage=false;
                verify(WindowFromPoint(p)==s.hwnd);
                verify(WindowFromPoint({p.x,edge.top+1})==s.hwnd);
                const LONG inward=right?-1:1;
                app.RevealEdge(s,{p.x-inward,p.y});
                app.RevealEdge(s,{p.x+inward*MulDiv(32,s.band.dpi,96),p.y});
                verify(!app.AnyRail());
                const auto expected=app.CardFor(items[i],nullptr);
                app.RevealEdge(s,{p.x+inward*MulDiv(12,s.band.dpi,96),p.y});
                verify(s.strip.open && s.strip.slide.duration && !s.layout.collapsed);
                app.EachRail([&](Surface& other){verify(&s==&other || other.layout.collapsed);});
                const auto start=s.strip.slide.began;
                app.MoveRail(s,start+std::chrono::milliseconds(60));
                RECT partial{};
                verify(GetWindowRect(s.hwnd,&partial)!=FALSE);
                verify(right?partial.left<p.x && partial.right>band.right:partial.left<band.left && partial.right>p.x);
                s.strip.slide.began-=std::chrono::seconds(1);
                app.Frame();
                const auto shown=s.strip.Origin(items[i].handle);
                verify(!IsRectEmpty(&shown) && EqualRect(&expected,&shown));
                verify(WindowFromPoint({(shown.left+shown.right)/2,(shown.top+shown.bottom)/2})==s.hwnd);
                app.ArmRail(s,false);
                s.strip.slide.began-=std::chrono::seconds(1);
                app.Frame();
                verify(s.layout.collapsed && !s.strip.Count() && WindowFromPoint(p)==s.hwnd);
                std::printf("monitor=%zu dpi=%d %s edge=%ld width=%ld\n",i,s.band.dpi,right?"right":"left",p.x,edge.right-edge.left);
            }
        }
        DestroyWindow(host);
        m.SetWindows({});
        app.EachRail([&](Surface& s) {
            app.RenderRail(s,true);
            verify(!IsWindowVisible(s.hwnd) && !s.strip.Overlay());
        });
        for (const auto& w:items) DestroyWindow(w.handle);
    }
    void firstOpen() {
        // 在任何面板调用显示函数前，验证静默启动后的第一次显式设置请求。
        app.work_={0,0,980,740};
        app.logo_=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1));
        verify(app.Create(app.board_,L"Lume.DockCheck.Board",L""));
        verify(!app.settingsWindow_);
        app.Dispatch(app.board_,openSettings,0,0);
        const HWND h=app.settingsWindow_;
        verify(h && IsWindowVisible(h) && !IsIconic(h));
        ShowWindow(h,SW_SHOWMINNOACTIVE);
        verify(IsIconic(h)!=FALSE);
        app.Dispatch(app.board_,openSettings,0,0);
        verify(h==app.settingsWindow_ && IsWindowVisible(h) && !IsIconic(h));
        UpdateWindow(h);
        SendMessageW(h,WM_CLOSE,0,0);
        verify(!app.settingsWindow_ && !app.preferences_ && !IsWindow(h));
    }
    void setup(int dpi) {
        wchar_t path[2049]{};
        verify(GetModuleFileNameW(nullptr,path,2049)>0);
        self=path;
        app.settings_=settings.path.wstring();
        app.dpi_=dpi;
        app.work_={0,0,MulDiv(960,dpi,96),MulDiv(480,dpi,96)};
        app.dockBounds_=app.work_;
        m.width=960;
        m.height=480;
        app.animations_=true;
        app.palette_.transparent=false;
        verify(app.Create(app.board_,L"Lume.DockCheck.Board",L""));
        verify(app.Create(dock,L"Lume.DockCheck.Dock",L""));
        std::vector<WindowItem> windows;
        for (int i=0;i<4;++i) {
            auto& w=windows.emplace_back();
            w.handle=reinterpret_cast<HWND>(static_cast<UINT_PTR>(i+1));
            w.processId=i+1;
            w.appName=L"示例 "+std::to_wstring(i);
            w.exePath=i==2?self:L"C:\\Demo\\Demo"+std::to_wstring(i)+L".exe";
            w.icon=LoadIconW(nullptr,i==2?IDI_INFORMATION:IDI_APPLICATION);
        }
        m.SetWindows(windows);
        app.PlaceDock(dock,m.Dock(),true);
        verify(IsWindowVisible(dock.hwnd) && !app.presentFailures_ && m.DockCount()==4);
    }
    void press(int slot) {
        const auto p=at(item(dock.layout,slot).box,app.dpi_);
        SendMessageW(dock.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(p.x,p.y));
        verify(app.drag_.source==&dock && app.drag_.button.dockSlot==slot);
    }
    void drag(int slot,Box target,bool cancel=false,bool skipMove=false) {
        const auto p=at(target,app.dpi_);
        const int source=m.DockWindow(slot);
        auto iconRect=[&](const Layout& layout,int i) {
            auto icon=item(layout,i).icon;
            icon.x+=layout.bounds.x;
            icon.y+=layout.bounds.y;
            return icon.pixels(app.dpi_);
        };
        RECT prediction{};
        int landingSlot=-1;
        press(slot);
        auto point=p;
        verify(ClientToScreen(dock.hwnd,&point)!=FALSE);
        if (!skipMove) {
            app.DragMotion(point);
            verify(app.drag_.moved && app.drag_.dock && app.drag_.ghost);
            app.AdvanceDock(dock,Clock::now()+std::chrono::milliseconds(100));
            verify(!app.presentFailures_);
            const auto& preview=app.drag_.dock->Preview();
            const auto drop=app.drag_.dock->Drop();
            const bool landing=drop.position>=0 && (drop.pin || source>=0);
            verify((item(preview,slot).action==Action::DockGap)==landing);
            if (landing) {
                prediction=iconRect(preview,slot);
                landingSlot=drop.position+(drop.pin?0:m.PinnedCount()-int(m.Pinned(slot)));
            }
        }
        if (cancel) SendMessageW(dock.hwnd,WM_CANCELMODE,0,0);
        else SendMessageW(dock.hwnd,WM_LBUTTONUP,0,MAKELPARAM(p.x,p.y));
        verify(!app.drag_.source && !app.drag_.dock && !app.drag_.ghost && !GetCapture() && !app.presentFailures_);
        if (!cancel && landingSlot>=0) {
            verify(m.DockWindow(landingSlot)==source);
            const auto actual=iconRect(dock.layout,landingSlot);
            verify(EqualRect(&prediction,&actual)!=FALSE);
        }
    }
    void run(int dpi,HANDLE signal) {
        setup(dpi);
        const auto original=dock.layout.bounds;
        auto left=[&]{return dock.layout.buttons[1].box;};
        auto right=[&]{return dock.layout.buttons.back().box;};
        const auto pointer=at(item(dock.layout,2).box,dpi);
        app.AimDock(dock,&pointer);
        app.AdvanceDock(dock,Clock::now()+std::chrono::milliseconds(300));
        verify(dock.layout.viewport.y>0);
        drag(2,left(),true);
        verify(dock.layout.bounds==original && !app.Animating());
        verify(m.pins.empty() && !app.dirty_);
        drag(2,{0,-230,10,10});
        verify(m.pins.empty() && !app.dirty_);
        drag(2,left(),false,true);
        verify(m.PinnedCount()==1 && m.pins.front().target.path==self && m.DockWindow(0)==2);
        verify(m.DockCount()==4 && dock.layout.bounds==original && app.dirty_);
        drag(1,left());
        verify(m.PinnedCount()==2 && m.DockWindow(0)==0 && m.DockWindow(1)==2);
        drag(1,left());
        verify(m.DockWindow(0)==2 && m.DockWindow(1)==0);
        drag(1,right());
        verify(m.PinnedCount()==1 && m.DockWindow(3)==0);
        const auto objects=[](DWORD kind) { return GetGuiResources(GetCurrentProcess(),kind); };
        const auto windows=objects(GR_USEROBJECTS),graphics=objects(GR_GDIOBJECTS);
        for (int k=0;k<48;++k) {
            drag(0,right());
            verify(m.pins.empty() && m.DockWindow(3)==2);
            drag(3,left());
            verify(m.PinnedCount()==1 && m.pins[0].target.path==self && m.DockWindow(0)==2);
        }
        verify(windows && graphics && objects(GR_USEROBJECTS)<=windows && objects(GR_GDIOBJECTS)<=graphics);
        app.Save();
        verify(!app.dirty_);
        m.SetWindows({});
        verify(m.Load(app.settings_) && m.PinnedCount()==1 && m.pins[0].target.path==self);
        app.PlaceDock(dock,m.Dock(),true);
        app.LoadPinIcons();
        app.PinIconsReady();
        verify(m.DockIcon(0) && m.DockWindow(0)==-1 && item(dock.layout,0).action==Action::LaunchPin);
        const auto p=at(item(dock.layout,0).box,dpi);
        press(0);
        SendMessageW(dock.hwnd,WM_LBUTTONUP,0,MAKELPARAM(p.x,p.y));
        verify(WaitForSingleObject(signal,4500)==WAIT_OBJECT_0);
        drag(0,right());
        verify(!m.DockCount() && dock.layout.buttons.size()==4);
        app.Save();
        verify(m.Load(app.settings_) && !m.PinnedCount());
        std::printf("dpi=%d, sustained=48, canceled=2, iconReload=1, launchSelf=1, presents=%d, failed=%d\n",
                    dpi,app.presents_,app.presentFailures_);
    }
};
} // namespace lume

int wmain() {
    using namespace lume;
    wchar_t name[100]{};
    if (GetEnvironmentVariableW(signalName,name,100)) {
        if (!std::wstring_view(name).starts_with(L"Local\\Lume.DockCheck.")) return 41;
        auto event=OpenEventW(EVENT_MODIFY_STATE,FALSE,name);
        const bool ok=event && SetEvent(event);
        if (event) CloseHandle(event);
        return ok?0:42;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto original=GetThreadDesktop(GetCurrentThreadId());
    const auto id=L"Lume.DockCheck."+std::to_wstring(GetCurrentProcessId());
    const auto desktop=CreateDesktopW(id.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) return 77;
    // 本线程不需要文字输入，隔离输入法按需加载的异步窗口和图形资源。
    ImmDisableIME(GetCurrentThreadId());
    if (FAILED(OleInitialize(nullptr))) return 2;
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok) return 3;
    const auto signal=L"Local\\"+id;
    const auto event=CreateEventW(nullptr,FALSE,FALSE,signal.c_str());
    if (!event || !SetEnvironmentVariableW(signalName,signal.c_str())) return 4;
    int code=0;
    try {
        PanelTest{}.firstOpen();
        checkMonitorFocus();
        PanelTest{}.screenEdges();
        for (int dpi:{96,120,144,192}) PanelTest{}.run(dpi,event);
    } catch(const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());code=1;}
    SetEnvironmentVariableW(signalName,nullptr);
    CloseHandle(event);
    Gdiplus::GdiplusShutdown(token);
    OleUninitialize();
    SetThreadDesktop(original);
    CloseDesktop(desktop);
    return code;
}
