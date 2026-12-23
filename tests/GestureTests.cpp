// 单独构建测试替身。只把坐标和捕获操作替换为内存状态，保留真实的跨窗口命中检测。
#include "src/App.h"
#include <cstdio>
#include <objbase.h>
#include <gdiplus.h>
#define GetCursorPos FixturePosition
#define SetCapture BeginFixtureCapture
#define GetCapture ReadFixtureCapture
#define ReleaseCapture EndFixtureCapture
#define SetCursor FixtureCursor
#include <algorithm>
#include <cstdlib>
namespace lume {
// 测试替身只传递测试坐标和捕获标记，不移动真实鼠标或激活窗口。
POINT input{};
HWND captured{};
int moves{},joins{},selected{-1};
BOOL GetCursorPos(LPPOINT pt) {*pt=input;return TRUE;}
HWND SetCapture(HWND hwnd) {return captured=hwnd;}
HWND GetCapture(){return captured;}
BOOL ReleaseCapture(){captured=nullptr;return TRUE;}
HCURSOR SetCursor(HCURSOR h){return h;}
}
#include "src/Drag.cpp"
#undef GetCursorPos
#undef SetCapture
#undef GetCapture
#undef ReleaseCapture
#undef SetCursor
namespace lume {
App::~App()=default;
void App::SetHot(Surface& s,int i){s.pointer.hot=i;}
void App::RedrawButton(Surface&,int) {}
void App::RenderZones(const Surface*){}
void App::Changed(bool) {++moves;}
void App::Position(Surface& s,Layout l,bool){s.layout=std::move(l);}
bool App::SwitchTo(Surface&,int index,Box,bool join,bool,bool,std::optional<HWND>) {
    if (join) {++joins;selected=index;}
    return true;
}
void App::QueueRefresh(bool){}
void App::Fire(Surface&,Button b,HWND){if (b.action==Action::Switch) selected=b.index;}
void App::ToggleRail(Surface&){}
void App::Move(Surface&,POINT){}
void App::PresentDock(Surface&){}
void App::PlaceDock(Surface& s,Layout layout,bool){s.layout=std::move(layout);}
void App::MoveDockItem(int slot,DockDrop drop){model_.MoveDockItem(slot,drop);}
int App::IndexAt(const Surface& s,POINT p)const{
    if (s.view==View::Rail) return s.strip.Hit(p);
    int dpi=s.Scale(dpi_);
    return s.layout.Hit(MulDiv(p.x,96,dpi),MulDiv(p.y,96,dpi));
}
#define REQUIRE(x) do{if(!(x)) {std::printf("拖放检查失败，行号 %i\n",__LINE__);return __LINE__;}}while(false)
struct Window {
    HWND h{};
    explicit Window(int x) {
        WNDCLASSW wc{};wc.hInstance=GetModuleHandleW(nullptr);wc.lpfnWndProc=DefWindowProcW;wc.lpszClassName=L"LumeInputFixture"; RegisterClassW(&wc);
        h=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_LAYERED,
            wc.lpszClassName,L"",WS_POPUP,x,45,10,10,nullptr,nullptr,wc.hInstance,nullptr);
        SetLayeredWindowAttributes(h,0,1,LWA_ALPHA);
        ShowWindow(h,SW_SHOWNOACTIVATE);UpdateWindow(h);
    }
    ~Window(){DestroyWindow(h);}
};
int App::Run(bool,bool,Clock::time_point,Startup,bool) {
    Window before(18),after(240);
    POINT start{22,49},target{245,49};
    DwmFlush();
    REQUIRE(WindowFromPoint(start)==before.h && WindowFromPoint(target)==after.h);
    active_=true;
    model_.files={{L"测试项目.txt",L"测试项目",L"文档",{}}};
    int id=model_.AddZone(L"临时分区");
    model_.autoZones=true;
    model_.Classify();
    model_.zones.at(id).folded=true;
    auto surface=[&](int z,HWND hwnd)->Surface&{
        auto& s=zones_[z];
        s=std::make_unique<Surface>(this,View::Zone);
        s->hwnd=hwnd;s->layout=model_.ZoneView(model_.zones.at(z),{0,80,400,180});
        return *s;
    };
    auto& source=surface(3,before.h);
    auto& dest=surface(id,after.h);
    auto hit=source.layout.buttons.back().box;
    POINT line{hit.x+20,hit.y+20};
    // 单击、移动不足阈值、跨窗取消、快速回到源窗口、拖入叠放、移回自动分类。
    for(int i=0;i<50;++i) {
        input=start;
        Press(source,line);
        REQUIRE(captured==before.h);
        DragMotion({start.x+3,start.y+3});
        REQUIRE(!drag_.moved);
        Release(source,line);
        REQUIRE(!captured && model_.assigned.empty());
        Press(source,line);
        DragMotion(target);
        REQUIRE(dest.pointer.drop && drag_.target==id);
        EndDrag(true);
        REQUIRE(!captured && !dest.pointer.drop && model_.assigned.empty());
        Press(source,line);
        DragMotion(target);
        input=start;
        Release(source,line);
        REQUIRE(!captured && model_.assigned.empty());
        Press(source,line);
        DragMotion(target);
        input=target;
        Release(source,{360,100});
        REQUIRE(!captured && !dest.pointer.drop && model_.assigned.at(model_.files[0].path)==id);
        REQUIRE(!model_.zones.at(id).folded && model_.zones.at(id).files.size()==1);
        REQUIRE(model_.Assign(model_.files[0].path,0));
        model_.zones.at(id).folded=true;
    }
    REQUIRE(moves==50);
    Window host(310);
    rail_.hwnd=host.h;
    const auto screen=MonitorFromWindow(before.h,MONITOR_DEFAULTTONEAREST);
    rail_.band.screen=screen;
    model_.stageMode=true;
    model_.displays={screen};
    WindowItem w{before.h,GetCurrentProcessId(),L"同名",L"浏览器",L"chrome.exe"};
    w.monitor=screen;
    auto second=w;
    second.handle=after.h;
    model_.SetWindows({w,second});
    auto draw=[&](int dpi,bool right) {
        rail_.band.dpi=dpi;
        rail_.layout=model_.Rail(true,screen,580);
        rail_.layout.rightRail=right;
        const POINT at{310,45};
        rail_.strip.Sync(rail_.hwnd,rail_.layout,model_,dpi,{},palette_,at);
        rail_.strip.Place(rail_.hwnd,at,0);
    };
    draw(96,false);
    const POINT point{38,32};
    start=point;
    REQUIRE(ClientToScreen(rail_.hwnd,&start));
    target={start.x+220,start.y};
    for(int i=0;i<20;++i) {
        input=start;
        Press(rail_,point);
        DragMotion(target);
        input=target;
        Release(rail_,{230,20});
        REQUIRE(!captured);
    }
    REQUIRE(joins==20 && moves==50);
    // 无论朝哪侧停靠，向屏内拖动 70 个逻辑像素才触发合组。
    for (int dpi:{96,120,144,192}) for (bool right:{false,true}) {
        draw(dpi,right);
        const auto bounds=rail_.strip.Origin(w.handle);
        const POINT origin{(bounds.left+bounds.right)/2,(bounds.top+bounds.bottom)/2};
        auto local=origin;
        REQUIRE(!IsRectEmpty(&bounds) && ScreenToClient(rail_.hwnd,&local));
        const int sign=right?-1:1;
        const int prior=joins;
        for (int distance:{-100,69,70,96}) {
            input=origin;
            Press(rail_,local);
            REQUIRE(captured==host.h);
            input.x+=sign*MulDiv(distance,dpi,96);
            DragMotion(input);
            REQUIRE(drag_.target==(distance>=70));
            Release(rail_,local);
            REQUIRE(!captured);
        }
        REQUIRE(joins==prior+2);
    }
    draw(96,false);
    // 模拟补位动画在按下、松开之间挪走卡片。指针没动，仍应切换到按下的应用。
    input=start;
    Press(rail_,point);
    rail_.layout.buttons.front().box.y=35;
    selected=-1;
    Release(rail_,point);
    REQUIRE(selected==0 && !captured);
    // 同一进程的两扇同名窗口在按下后换序，不能按上一次的下标切换。
    draw(96,false);
    for (bool join:{false,true}) {
        selected=-1;
        input=start;
        Press(rail_,point);
        model_.SetWindows({second,w});
        if (join) DragMotion(input=target);
        Release(rail_,point);
        REQUIRE(selected==1 && !captured);
        model_.SetWindows({w,second});
    }
    for (int kind=0;kind<5;++kind) {
        selected=-1;
        input=start;
        Press(rail_,point);
        REQUIRE(captured==host.h);
        if (kind==0) model_.SetWindows({second});
        if (kind==1) ++model_.windows.front().processId;
        if (kind==2) ++model_.windows.front().snapGroup;
        if (kind==3) space_.id=GUID{42};
        if (kind==4) model_.windows.clear();
        if (kind==4) DragMotion(input=target);
        Release(rail_,point);
        REQUIRE(selected==-1 && !captured);
        model_.SetWindows({w,second});
        space_.id={};
    }
    // 点击分屏任一半，一次激活整组，但主窗口必须是指针所指的成员。
    w.snapGroup=second.snapGroup=14;
    w.snapBounds={0,0,950,900};
    second.snapBounds={950,0,1900,900};
    model_.SetWindows({w,second});
    draw(96,false);
    REQUIRE(rail_.layout.count==1);
    for (int i=0;i<2;++i) {
        auto p=POINT{40+90*i,44};
        selected=-1;
        Press(rail_,p);
        Release(rail_,p);
        REQUIRE(selected==i && !captured);
    }
    rail_.strip.Clear();
    std::printf("已验证跨分区拖放、取消、快速拖回、单击阈值各 50 轮，以及左右两侧在 4 档缩放下的合组方向与阈值。\n");
    return 0;
}
}
int main(){
    // 使用系统命中检测，但不在用户桌面创建置顶窗口。
    const auto previous=GetThreadDesktop(GetCurrentThreadId());
    const auto name=L"Lume.Test.Gestures."+std::to_wstring(GetCurrentProcessId());
    const auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) return 77;
    if (FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 2;
    ULONG_PTR token{};
    Gdiplus::GdiplusStartupInput config;
    if (Gdiplus::GdiplusStartup(&token,&config,nullptr)!=Gdiplus::Ok) return 3;
    int result{};
    {lume::App app;result=app.Run(true,false,{});}
    Gdiplus::GdiplusShutdown(token);
    CoUninitialize();
    SetThreadDesktop(previous);
    CloseDesktop(desktop);
    return result;
}
