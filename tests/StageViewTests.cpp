#include "src/StageView.h"
#include "SampleScene.h"
#include <source_location>
#include <stdexcept>

namespace {
using namespace lume;
using namespace std::chrono_literals;

void CheckCard(bool ok,std::source_location line=std::source_location::current()) {
    if (!ok) throw std::runtime_error("预览补位测试失败，第 "+std::to_string(line.line())+" 行");
}
struct GdiScope {
    ULONG_PTR token{};
    GdiScope() {
        Gdiplus::GdiplusStartupInput input;
        CheckCard(Gdiplus::GdiplusStartup(&token,&input,nullptr)==Gdiplus::Ok);
    }
    ~GdiScope(){ Gdiplus::GdiplusShutdown(token); }
};
struct PrivateWindow {
    HWND window{};
    HICON icon{};
    explicit PrivateWindow(int index=-1) {
        const bool source=index>=0;
        const DWORD flags=WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|(source?WS_EX_LAYERED:WS_EX_NOREDIRECTIONBITMAP);
        const int x=GetSystemMetrics(SM_XVIRTUALSCREEN)-3000;
        window=CreateWindowExW(flags,L"STATIC",L"",WS_POPUP,x,0,400,240,nullptr,nullptr,nullptr,nullptr);
        CheckCard(window!=nullptr);
        if (source) {
            CheckCard(SetLayeredWindowAttributes(window,0,0,LWA_ALPHA)!=FALSE);
            ShowWindow(window,SW_SHOWNA);
            icon=sample::AppIcon(index);
            CheckCard(icon!=nullptr);
        }
    }
    ~PrivateWindow() {
        if (icon) DestroyIcon(icon);
        if (window) DestroyWindow(window);
    }
};

void Exercise(int dpi,bool right) {
    PrivateWindow sources[]{PrivateWindow(0),PrivateWindow(1),PrivateWindow(2),PrivateWindow(3)};
    PrivateWindow host;
    DockPalette palette;
    StageView stage;
    Model model;
    model.stageMode=true;
    const auto screen=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
    model.displays={screen};
    model.stageDisplays={{screen,37,L"测试屏幕"}};
    if (right) CheckCard(model.SetStagePosition(0,StageSide::Right));
    std::vector<WindowItem> items;
    for (auto& source:sources) {
        const auto key=std::to_wstring(items.size()+1);
        items.push_back({source.window,GetCurrentProcessId(),key,key,key,source.icon,false,false,screen});
    }
    POINT at{};
    auto update=[&](int active,bool animate=true,bool open=true) {
        for (int i=0;i<4;++i) items[i].isActive=i==active;
        model.SetWindows(items);
        const auto layout=model.Rail(open,screen,800);
        const auto bounds=layout.bounds.pixels(dpi);
        at={GetSystemMetrics(SM_XVIRTUALSCREEN)-1700,static_cast<LONG>(bounds.top)};
        stage.Sync(host.window,layout,model,dpi,{},palette,at,animate);
        stage.Place(host.window,at,0);
        CheckCard(stage.Count()==(open?(active<0?4u:3u):0u));
        if (active>=0) {
            const auto removed=stage.Origin(items[active].handle);
            CheckCard(IsRectEmpty(&removed)!=FALSE);
        }
        return layout;
    };
    auto position=[&](int i){return stage.Origin(sources[i].window);};
    auto hit=[&](RECT r){return stage.Hit({(r.left+r.right)/2-at.x,(r.top+r.bottom)/2-at.y});};
    auto interactive=[&](RECT r){
        auto shape=CreateRectRgn(0,0,0,0);
        CheckCard(shape && GetWindowRgn(host.window,shape)!=ERROR);
        bool inside=!!PtInRegion(shape,(r.left+r.right)/2-at.x,(r.top+r.bottom)/2-at.y);
        DeleteObject(shape);
        return inside;
    };
    auto validate=[&](const Layout& layout) {
        CheckCard(!stage.Moving());
        CheckCard(stage.Hit({0,0})==-1);
        for (int row=0;row<static_cast<int>(layout.buttons.size());++row) {
            const auto& b=layout.buttons[row];
            auto expected=PreviewArea(b.box,right).pixels(dpi);
            auto badge=BadgeArea(b.box,right).pixels(dpi);
            OffsetRect(&expected,at.x,at.y);
            OffsetRect(&badge,at.x,at.y);
            auto actual=position(b.index);
            CheckCard(EqualRect(&actual,&expected)!=FALSE);
            CheckCard(hit(actual)==row && hit(badge)==row);
        }
    };
    const auto initial=update(0);
    validate(initial);
    const RECT dockIcon{420,512,468,560};
    auto viaDock=stage.LaunchPoint(sources[1].window,dockIcon);
    auto viaCard=position(1);
    CheckCard(EqualRect(&viaDock,&viaCard)!=FALSE);
    stage.Handoff(sources[1].window,255,sources[2].window,0);
    CheckCard(hit(position(1))<0 && hit(position(2))==1 && stage.Count()==3);
    viaDock=stage.LaunchPoint(sources[1].window,dockIcon);
    CheckCard(EqualRect(&viaDock,&dockIcon)!=FALSE);
    CheckCard(!interactive(position(1)) && interactive(position(2)));
    stage.Repaint({0},palette);
    CheckCard(hit(position(1))<0);
    stage.Handoff(sources[1].window,128,sources[2].window,255);
    CheckCard(hit(position(1))==0 && hit(position(2))<0);
    CheckCard(interactive(position(1)) && !interactive(position(2)));
    stage.Handoff();
    validate(initial);
    const auto before=position(1);
    const auto layout=update(3);
    // 退回的卡片尚不可见，仍应命中占据同一位置的原第一张卡片。
    CheckCard(stage.Moving() && hit(position(0))==1);
    CheckCard(position(1).top==before.top);
    auto t=Clock::now();
    stage.Tick(host.window,t+76ms);
    auto middle=position(1);
    CheckCard(middle.top>before.top && hit(middle)==1);
    stage.Handoff(sources[0].window,255);
    update(3);
    CheckCard(position(1).top==middle.top);
    stage.Tick(host.window,t+230ms);
    CheckCard(!stage.Moving() && hit(position(0))<0 && hit(position(1))==1);
    stage.Handoff();
    CheckCard(position(1).top>middle.top);
    validate(layout);
    // 变更数量时重新居中，反向切换应接着当前画面移动。
    update(-1);
    stage.Tick(host.window,Clock::now()+44ms);
    CheckCard(stage.Moving());
    const auto interrupted=position(1);
    auto reversed=update(0);
    CheckCard(position(1).top==interrupted.top);
    stage.Tick(host.window,Clock::now()+230ms);
    validate(reversed);
    const auto resources=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    for (int i=0;i<16;++i) {
        auto next=update((i+1)%4);
        auto start=Clock::now();
        for (int ms=1;ms<=215;ms+=19) stage.Tick(host.window,start+std::chrono::milliseconds(ms));
        stage.Tick(host.window,start+230ms);
        validate(next);
    }
    CheckCard(GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)<=resources+2);
    const auto strip=update(1,true,false);
    CheckCard(!stage.Moving() && stage.Overlay() && stage.Hit({10,12})<0);
    const auto overlay=stage.Overlay();
    const auto pixels=strip.bounds.pixels(dpi);
    const int w=pixels.right,h=pixels.bottom-pixels.top;
    auto allowed=[&](HWND window,int x,int y) {
        const auto shape=CreateRectRgn(0,0,0,0);
        CheckCard(shape && GetWindowRgn(window,shape)!=ERROR);
        const bool result=PtInRegion(shape,x,y)!=FALSE;
        DeleteObject(shape);
        return result;
    };
    CheckCard(allowed(host.window,right?w-1:0,1) && !allowed(host.window,right?0:w-1,1));
    CheckCard(allowed(host.window,0,h/2) && allowed(host.window,w-1,h/2));
    CheckCard(!allowed(host.window,w,h/2) && !allowed(host.window,-1,h/2));
    for (int n=0;n<30;++n) {
        update(n%3,true,false);
        CheckCard(!stage.Count() && stage.Overlay()==overlay && !stage.Moving());
    }
    validate(update(1,false));
    // 横跨接缝的部分同时从缩略图和角标中裁掉。完全展开后恢复原始命中。
    const auto span=MulDiv(180,dpi,96);
    stage.Place(host.window,at,span/2);
    for (auto window:{host.window,stage.Overlay()}) {
        CheckCard(!allowed(window,right?span*3/4:span/4,MulDiv(48,dpi,96)));
        CheckCard(allowed(window,right?span/4:span*3/4,MulDiv(48,dpi,96)));
    }
    stage.Place(host.window,at,0);
    CheckCard(allowed(host.window,right?span-1:0,1) && !allowed(host.window,right?0:span-1,1));
    // 叠放不缩放、不移动原预览。无论侧栏居左还是居右，只能有至多三张右下背板。
    for (auto& item:items) item.exePath=L"editor.exe";
    RECT front{};
    std::vector<WindowItem> group;
    for (int size:{1,2,3,4,5,7}) {
        while (static_cast<int>(group.size())<size) {
            if (group.size()<items.size()) group.push_back(items[group.size()]);
            else {
                auto extra=items[0];
                extra.handle=reinterpret_cast<HWND>(UINT_PTR(50000+group.size()));
                group.push_back(extra);
            }
            group.back().isActive=false;
        }
        model.SetWindows(group);
        const auto groupLayout=model.Rail(true,screen,800);
        CheckCard(groupLayout.buttons.size()==1 && groupLayout.buttons[0].stackSize==size);
        const auto index=groupLayout.buttons[0].index;
        const auto source=group[index].handle;
        const auto bounds=groupLayout.bounds.pixels(dpi);
        at.x=GetSystemMetrics(SM_XVIRTUALSCREEN)-1700-(right?bounds.right:0);
        stage.Sync(host.window,groupLayout,model,dpi,{},palette,at);
        stage.Place(host.window,at,0);
        CheckCard(stage.Count()==1 && source==items[0].handle);
        const auto actual=stage.Origin(source);
        if (size==1) front=actual;
        CheckCard(EqualRect(&front,&actual));
        const auto offset=MulDiv(3*std::min(size-1,3),dpi,96);
        const LONG lastX=actual.right-at.x+offset-1,lastY=actual.bottom-at.y+offset-1;
        const LONG midX=(actual.left+actual.right)/2-at.x,midY=(actual.top+actual.bottom)/2-at.y;
        CheckCard(lastX<bounds.right && lastY<bounds.bottom-bounds.top);
        CheckCard(stage.Hit({lastX,midY})==0 && stage.Hit({midX,lastY})==0);
        CheckCard(allowed(host.window,lastX,midY) && allowed(host.window,midX,lastY));
        CheckCard(stage.Hit({lastX+1,midY})==-1 && stage.Hit({midX,lastY+1})==-1);
        CheckCard(stage.Hit({midX,actual.top-at.y-1})==-1);
    }
    stage.Clear();
    CheckCard(!stage.Count() && !stage.Overlay() && !stage.Moving());
}
} // namespace

void TestStageView() {
    BOOL composition{};
    if (FAILED(DwmIsCompositionEnabled(&composition)) || !composition) return;
    GdiScope gdi;
    for (const int dpi:{96,120,144,192}) for (const bool right:{false,true}) Exercise(dpi,right);
}
