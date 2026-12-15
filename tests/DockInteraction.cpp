// 只在独立桌面测试真实的程序坞窗口。子进程只发出启动成功的信号，不打开其他应用。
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
    if (!ok) throw std::runtime_error("程序坞交互失败，第 "+std::to_string(loc.line())+" 行");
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
}
struct PanelTest {
    PrivateSettings settings;
    App app;
    Surface& dock=app.dock_;
    Model& m=app.model_;
    std::wstring self;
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
        press(slot);
        auto point=p;
        verify(ClientToScreen(dock.hwnd,&point)!=FALSE);
        if (!skipMove) {
            app.DragMotion(point);
            verify(app.drag_.moved && app.drag_.dock && app.drag_.ghost);
            app.AdvanceDock(dock,Clock::now()+std::chrono::milliseconds(100));
            verify(!app.presentFailures_);
        }
        if (cancel) SendMessageW(dock.hwnd,WM_CANCELMODE,0,0);
        else SendMessageW(dock.hwnd,WM_LBUTTONUP,0,MAKELPARAM(p.x,p.y));
        verify(!app.drag_.source && !app.drag_.dock && !app.drag_.ghost && !GetCapture() && !app.presentFailures_);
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
