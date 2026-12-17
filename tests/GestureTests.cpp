// 单独构建测试替身。只把坐标和捕获操作替换为内存状态，保留真实的跨窗口命中检测。
#include "src/App.h"
#include <cstdio>
#include <objbase.h>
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
void App::RenderZones(const Surface*){}
void App::Changed(bool) {++moves;}
void App::Position(Surface& s,Layout l,bool){s.layout=std::move(l);}
void App::SwitchTo(Surface&,int,Box,bool join,bool,bool){if (join) ++joins;}
void App::QueueRefresh(bool){}
void App::Fire(Surface&,Button b){if (b.action==Action::Switch) selected=b.index;}
void App::ToggleRail(Surface&){}
void App::Move(Surface&,POINT){}
void App::PresentDock(Surface&){}
void App::PlaceDock(Surface& s,Layout layout,bool){s.layout=std::move(layout);}
void App::MoveDockItem(int slot,DockDrop drop){model_.MoveDockItem(slot,drop);}
int App::IndexAt(const Surface& s,POINT p)const{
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
int App::Run(bool,bool,Clock::time_point,Startup) {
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
    model_.windows.push_back({});
    rail_.hwnd=before.h;
    rail_.layout.buttons.push_back({{0,0,170,120},Action::Switch,0});
    for(int i=0;i<20;++i) {
        input=start;
        Press(rail_,{22,20});
        DragMotion(target);
        input=target;
        Release(rail_,{230,20});
        REQUIRE(!captured);
    }
    REQUIRE(joins==20 && moves==50);
    // 无论朝哪侧停靠，向屏内拖动 70 个逻辑像素才触发合组。
    for (int dpi:{96,120,144,192}) for (bool right:{false,true}) {
        rail_.band.dpi=dpi;
        rail_.layout.rightRail=right;
        const int sign=right?-1:1;
        const int prior=joins;
        for (int distance:{-100,69,70,96}) {
            input=start;
            Press(rail_,{22,20});
            input.x+=sign*MulDiv(distance,dpi,96);
            DragMotion(input);
            REQUIRE(drag_.target==(distance>=70));
            Release(rail_,{22,20});
            REQUIRE(!captured);
        }
        REQUIRE(joins==prior+2);
    }
    rail_.band.dpi=96;
    rail_.layout.rightRail=false;
    // 模拟补位动画在按下、松开之间挪走卡片。指针没动，仍应切换到按下的应用。
    input=start;
    Press(rail_,{4,4});
    rail_.layout.buttons.front().box.y=35;
    rail_.layout.buttons.push_back({{0,0,170,34},Action::Switch,1});
    Release(rail_,{4,4});
    REQUIRE(selected==0 && !captured);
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
    int result{};
    {lume::App app;result=app.Run(true,false,{});}
    CoUninitialize();
    SetThreadDesktop(previous);
    CloseDesktop(desktop);
    return result;
}
