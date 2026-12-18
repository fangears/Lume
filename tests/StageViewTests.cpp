#include "src/StageView.h"
#include "SampleScene.h"
#include <source_location>
#include <stdexcept>

namespace lume {
struct StageViewTest {
    static std::vector<Pixel> Label(const StageView& view,const Button& hint) {
        const auto r=hint.box.pixels(view.dpi_);
        const int x=(r.right-r.left)/4,y=(r.bottom-r.top)/4;
        std::vector<Pixel> pixels;
        for (int row=r.top+y;row<r.bottom-y;++row) {
            const auto* line=view.canvas_+row*view.stride_;
            pixels.insert(pixels.end(),line+r.left+x,line+r.right-x);
        }
        return pixels;
    }
    static bool Resize(HWND host,HWND window) {
        StageView::Pane p;
        p.source=window;
        HTHUMBNAIL thumbnail{};
        if (FAILED(DwmRegisterThumbnail(host,window,&thumbnail)) || !thumbnail) return false;
        p.thumb.reset(thumbnail);
        // 复用同一个源，先将小窗放大，再切到高度不足以分段的狭长窗格，随后恢复。
        for (int height:{512,2,192}) {
            p.frame={0,0,720,height};
            p.Round(host,std::min(height/2,18),false);
            p.Present(0,255);
            if (!p.thumb || p.whole.right!=400 || p.whole.bottom!=240 ||
                p.edges.empty()!=(height==2)) return false;
            for (const auto& strip:p.edges) {
                RECT clipped{};
                if (!IntersectRect(&clipped,&p.whole,&strip.from) || !EqualRect(&clipped,&strip.from)) return false;
            }
        }
        return true;
    }
    static bool Rounded(const StageView& view,HWND window) {
        for (const auto& card:view.cards_) for (const auto& p:card.Panes()) {
            if (p.source!=window) continue;
            const auto& r=p.frame;
            if (p.edges.empty() || p.edges.size()>14 || p.edges.size()%2 ||
                p.middle.left!=r.left || p.middle.right!=r.right || IsRectEmpty(&p.crop)) return false;
            LONG top=r.top,bottom=r.bottom,pad=r.right-r.left;
            for (size_t i=0;i<p.edges.size();i+=2) {
                const auto& a=p.edges[i];
                const auto& b=p.edges[i+1];
                if (!a.thumb || !b.thumb || IsRectEmpty(&a.from) || IsRectEmpty(&b.from) ||
                    top!=a.to.top || bottom!=b.to.bottom || a.to.left<=r.left || a.to.right>=r.right ||
                    a.to.left!=b.to.left || a.to.right!=b.to.right || a.to.left-r.left>pad ||
                    r.right-a.to.right!=a.to.left-r.left) return false;
                top=a.to.bottom;
                bottom=b.to.top;
                pad=a.to.left-r.left;
            }
            return top==p.middle.top && bottom==p.middle.bottom;
        }
        return false;
    }
    static bool BoundTo(const StageView& view,HWND window) {
        // 给每扇测试窗口不同的物理尺寸，直接询问系统实际登记的预览源。
        RECT rect{};
        if (!GetWindowRect(window,&rect)) return false;
        for (const auto& card:view.cards_) for (const auto& pane:card.Panes()) {
            if (pane.source!=window) continue;
            SIZE size{};
            return pane.thumb && SUCCEEDED(DwmQueryThumbnailSourceSize(pane.thumb.get(),&size)) &&
                   size.cx==rect.right-rect.left && size.cy==rect.bottom-rect.top;
        }
        return false;
    }
};
} // namespace lume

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

void ExerciseScroll(StageView& stage,HWND host,DockPalette& palette,Model model,POINT at,int dpi) {
    const auto screen=model.displays.front();
    model.recent.clear();
    auto show=[&](int offset,bool expanded=true) {
        const auto page=model.Rail(expanded,screen,286,offset);
        stage.Sync(host,page,model,dpi,{},palette,at,true);
        stage.Place(host,at,0);
        return page;
    };
    auto verify=[&](const Button& b,int index) {
        const auto r=b.box.pixels(dpi);
        const POINT center{(r.left+r.right)/2,(r.top+r.bottom)/2};
        CheckCard(stage.Hit(center)==index && stage.Target(center,model)==-1);
        const auto region=CreateRectRgn(0,0,0,0);
        CheckCard(region && GetWindowRgn(host,region)!=ERROR);
        const bool hit=PtInRegion(region,center.x,center.y)!=FALSE;
        DeleteObject(region);
        CheckCard(hit);
        // 提示中央必须同时有前景文字和底色，即使先收起所有卡片也要保持可读。
        const auto pixels=StageViewTest::Label(stage,b);
        CheckCard(std::ranges::count_if(pixels,[](Pixel p) {return (p>>24)>=200 && (p&255)<127;})>16);
        CheckCard(std::ranges::count_if(pixels,[](Pixel p) {return (p>>24)>=200 && (p&255)>178;})>16);
        return pixels;
    };
    for (int offset:{0,1,2,1,0}) {
        auto page=show(offset);
        CheckCard(stage.Count()==2 && page.buttons.size()==(offset==1?4u:3u));
        const auto now=Clock::now();
        for (int index=2;index<int(page.buttons.size());++index) {
            const auto& b=page.buttons[index];
            const auto before=verify(b,index);
            stage.Repaint({index,index},palette);
            CheckCard(before!=verify(b,index));
            stage.Repaint({},palette);
            stage.Tick(host,now+75ms);
            const auto first=model.windows[page.buttons.front().index].handle;
            stage.Handoff(first,255);
            CheckCard(before==verify(b,index));
            stage.Handoff();
            stage.Tick(host,now+250ms);
            CheckCard(before==verify(b,index));
            palette.dark=!palette.dark;
            stage.Repaint({},palette);
            CheckCard(before!=verify(b,index));
        }
        for (int row=0;row<2;++row) {
            const auto& b=page.buttons[row];
            const auto r=stage.Origin(model.windows[b.index].handle);
            const POINT p{(r.left+r.right)/2-at.x,(r.top+r.bottom)/2-at.y};
            CheckCard(stage.Hit(p)==row && stage.Target(p,model)==b.index);
        }
    }
    // 只有屏外数量变化时也要更新文字，折叠时释放所有缩略图并关闭翻页命中。
    const auto before=show(0);
    const auto pixels=StageViewTest::Label(stage,before.buttons.back());
    model.windows.pop_back();
    const auto after=show(0);
    CheckCard(after.buttons.back().tip==L"已隐藏 1 个窗口" && pixels!=verify(after.buttons.back(),2));
    const auto r=after.buttons.back().box.pixels(dpi);
    const POINT p{(r.left+r.right)/2,(r.top+r.bottom)/2};
    stage.Place(host,at,MulDiv(180,dpi,96));
    CheckCard(stage.Hit(p)<0);
    CheckCard(show(0,false).buttons.empty() && !stage.Count() && stage.Hit(p)<0);
}

void CycleGroups(StageView& stage,HWND host,DockPalette& palette,Model model,
                 std::vector<WindowItem> items,POINT at,int dpi) {
    // 同一进程的六扇浏览器窗口，两个相同的左右分屏组合与两个普通窗口。
    const auto screen=items.front().monitor;
    for (int i=0;i<6;++i) {
        items[i].snapGroup=i<4?10+i/2:0;
        items[i].snapBounds={i%2*800,0,(i%2+1)*800,1000};
    }
    auto refresh=[&](int active,bool interrupt) {
        auto next=items;
        for (int i=0;i<static_cast<int>(next.size());++i) {
            next[i].isActive=i==active;
            next[i].isMinimized=next[i].stageParked=active<0 || !SameStageCard(next[i],items[active]);
        }
        // 模拟刚收起的窗口沉到系统顺序底部，枚举下标与最近使用顺序分离。
        if (active>=0) std::rotate(next.begin(),next.begin()+active,next.end());
        model.SetWindows(std::move(next));
        const auto layout=model.Rail(true,screen,800);
        CheckCard(layout.buttons.size()==(active<0?4u:3u));
        stage.Sync(host,layout,model,dpi,{},palette,at,true);
        stage.Place(host,at,0);
        stage.Tick(host,Clock::now()+(interrupt?57ms:240ms));
        unsigned registered=0;
        for (const auto& w:items) {
            const auto r=stage.Origin(w.handle);
            if (active>=0 && SameStageCard(w,items[active])) {
                CheckCard(IsRectEmpty(&r) && !stage.Visibility(w.handle));
                continue;
            }
            ++registered;
            CheckCard(!IsRectEmpty(&r) && StageViewTest::BoundTo(stage,w.handle));
            CheckCard(StageViewTest::Rounded(stage,w.handle));
            if (interrupt) continue;
            const POINT center{(r.left+r.right)/2-at.x,(r.top+r.bottom)/2-at.y};
            const int row=stage.Hit(center),index=stage.Target(center,model);
            CheckCard(row>=0 && size_t(row)<layout.buttons.size() && SameStageCard(w,model.windows[layout.buttons[row].index]));
            CheckCard(index>=0 && size_t(index)<model.windows.size() && model.windows[index].handle==w.handle);
        }
        CheckCard(stage.Count()==registered);
    };
    refresh(-1,false);
    for (int i=0;i<12;++i) {
        refresh(i%6,true);
        refresh((i+3)%6,false);
    }
    // 组代表关闭后原来的同伴成为独立窗口，另一个同应用分屏组不能被拆掉或抢占其位置。
    const auto closed=items[1].handle;
    items.erase(items.begin()+1);
    items.front().snapGroup=0;
    refresh(-1,false);
    CheckCard(!stage.Visibility(closed));
}

void ExerciseSplit(int dpi,bool right) {
    PrivateWindow sources[]{PrivateWindow(0),PrivateWindow(1),PrivateWindow(2),
                            PrivateWindow(3),PrivateWindow(4),PrivateWindow(5)};
    PrivateWindow host;
    DockPalette palette;
    StageView stage;
    Model model;
    model.stageMode=true;
    const auto screen=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
    model.displays={screen};
    model.stageDisplays={{screen,37,L"测试屏幕"}};
    if (right) CheckCard(model.SetStagePosition(0,StageSide::Right));
    std::vector<WindowItem> group;
    for (auto& source:sources) {
        const int index=static_cast<int>(group.size());
        CheckCard(SetWindowPos(source.window,nullptr,0,0,400+index*32,240+index*8,
                               SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOZORDER));
        auto& item=group.emplace_back();
        item.handle=source.window;
        item.processId=GetCurrentProcessId();
        item.exePath=L"chrome.exe";
        item.title=item.appName=L"浏览器";
        item.icon=source.icon;
        item.monitor=screen;
        item.snapGroup=27;
        item.isMinimized=item.stageParked=true;
    }
    const POINT at{GetSystemMetrics(SM_XVIRTUALSCREEN)-1700,0};
    auto update=[&](int n,bool open=true,int height=600) {
        model.SetWindows({group.begin(),group.begin()+n});
        const auto layout=model.Rail(open,screen,height);
        stage.Sync(host.window,layout,model,dpi,{},palette,at,true);
        stage.Place(host.window,at,0);
        stage.Tick(host.window,Clock::now()+240ms);
        return layout;
    };
    auto rect=[&](int i) {
        auto r=stage.Origin(sources[i].window);
        OffsetRect(&r,-at.x,-at.y);
        return r;
    };
    auto center=[](RECT r){return POINT{(r.left+r.right)/2,(r.top+r.bottom)/2};};
    auto hit=[&](RECT r){return stage.Hit(center(r));};
    auto check=[&](int n) {
        const auto layout=update(n);
        CheckCard(layout.buttons.size()==1);
        CheckCard(stage.Count()==static_cast<unsigned>(n) && !stage.Moving());
        const auto box=layout.buttons[0].box;
        const auto area=PreviewArea(box,right).pixels(dpi);
        for (int i=0;i<n;++i) {
            const auto r=rect(i);
            CheckCard(!IsRectEmpty(&r) && hit(r)==0 && stage.Visibility(sources[i].window)==255);
            CheckCard(StageViewTest::BoundTo(stage,sources[i].window));
            CheckCard(StageViewTest::Rounded(stage,sources[i].window));
            CheckCard(stage.Target(center(r),model)==i);
            CheckCard(r.left>=area.left && r.top>=area.top && r.right<=area.right && r.bottom<=area.bottom);
            for (int j=0;j<i;++j) {
                RECT overlap{},other=rect(j);
                CheckCard(!IntersectRect(&overlap,&other,&r));
            }
        }
        // 角标下沿在预览主体之外，各成员都要有能点击的区域。
        const auto badge=BadgeArea(box,right).pixels(dpi);
        const int size=MulDiv(24,dpi,96),step=size+MulDiv(1,dpi,96);
        const LONG y=rect(0).top-area.top;
        const auto canvas=CreateCompatibleDC(nullptr);
        const auto image=CreateBitmap(area.right+size,box.pixels(dpi).bottom,1,32,nullptr);
        const auto old=SelectObject(canvas,image);
        SetViewportOrgEx(canvas,-at.x,-at.y,nullptr);
        bool painted=stage.CopyOverlay(canvas);
        SetViewportOrgEx(canvas,0,0,nullptr);
        for (int i=0;i<n;++i) {
            const LONG x=right?badge.right-i*step-size/2:badge.left+i*step+size/2;
            const POINT point{x,badge.bottom-y-MulDiv(5,dpi,96)};
            const auto color=GetPixel(canvas,point.x,point.y);
            painted&=stage.Hit(point)==0 && color!=CLR_INVALID &&
                      std::max({GetRValue(color),GetGValue(color),GetBValue(color)})>96;
        }
        SelectObject(canvas,old);
        DeleteObject(image);
        DeleteDC(canvas);
        CheckCard(painted);
    };
    // 负坐标屏的不等宽左右分屏。新窗口成为组内代表不应颠倒图像。
    group[0].snapBounds={-1920,-1080,-1280,0};
    group[1].snapBounds={-1280,-1080,0,0};
    check(2);
    const auto left=rect(0),wide=rect(1);
    CheckCard(left.right<wide.left && left.top==wide.top && left.bottom==wide.bottom);
    CheckCard(std::abs(2*(left.right-left.left)-(wide.right-wide.left))<=5);
    const POINT gap{left.right,center(left).y};
    CheckCard(stage.Target(gap,model)==0);
    model.recent={group[1].handle};
    check(2);
    CheckCard(stage.Target(gap,model)==1);
    // 两个角标都可能位于同一成员的画面上，点图标仍切到图标所属的成员。
    const auto badge=BadgeArea(model.Rail(true,screen,600).buttons[0].box,right).pixels(dpi);
    const int icon=MulDiv(24,dpi,96),step=icon+MulDiv(1,dpi,96);
    const LONG firstIcon=right?badge.right-icon-step:badge.left;
    CheckCard(stage.Target({firstIcon+icon/2,left.bottom-MulDiv(6,dpi,96)},model)==0);
    CheckCard(stage.Target({firstIcon+icon/2+step,left.bottom-MulDiv(6,dpi,96)},model)==1);
    // 界面还在显示旧快照时，新快照中的位置、身份和所属组都可能变动。
    auto changed=model;
    std::swap(changed.windows[0],changed.windows[1]);
    CheckCard(stage.Target(center(left),changed)==1 && stage.Target(center(wide),changed)==0);
    changed.windows[1].processId++;
    CheckCard(stage.Target(center(left),changed)<0);
    changed.windows[1]=group[0];
    changed.windows[1].threadId++;
    CheckCard(stage.Target(center(left),changed)<0);
    changed.windows[1]=group[0];
    changed.windows[1].desktopId.Data1++;
    CheckCard(stage.Target(center(left),changed)<0);
    changed.windows[1]=group[0];
    changed.windows[1].snapGroup++;
    CheckCard(stage.Target(center(left),changed)<0);
    changed.windows.pop_back();
    CheckCard(stage.Target(center(left),changed)<0 && stage.Target(center(wide),changed)==0);
    auto same=rect(0);
    CheckCard(EqualRect(&left,&same));
    stage.Handoff(group[1].handle,255);
    CheckCard(!stage.Visibility(group[0].handle) && hit(left)==-1 && hit(wide)==-1 && stage.Count()==2);
    CheckCard(stage.Target(center(left),model)<0);
    stage.Handoff();
    // 面积和代表不变时也要重新读取其余窗格的新位置。
    group[1].snapBounds[3]=-540;
    group[2].snapBounds={-1280,-540,0,0};
    check(3);
    CheckCard(rect(1).bottom<rect(2).top && rect(2).bottom==rect(0).bottom);
    group[0].snapBounds[3]=-540;
    group[3].snapBounds={-1920,-540,-1280,0};
    check(4);
    CheckCard(rect(0).bottom<rect(3).top && rect(0).top==rect(1).top);
    std::swap(group[2].snapBounds,group[3].snapBounds);
    check(4);
    CheckCard(rect(2).right<rect(3).left);
    // 三列两行和边界缺失的回退布局，均应保留六个独立来源。
    for (int i=0;i<6;++i) {
        const int x=-1920+i%3*640,y=-1080+i/3*540;
        group[i].snapBounds={x,y,x+640,y+540};
    }
    check(6);
    CheckCard(rect(0).right<rect(1).left && rect(1).right<rect(2).left && rect(0).bottom<rect(3).top);
    group[1].snapBounds={};
    check(6);
    update(6,true,1);
    for (int i=0;i<6;++i) {
        const auto r=rect(i);
        CheckCard(!IsRectEmpty(&r) && r.top>=0 && r.bottom<=MulDiv(1,dpi,96));
    }
    // 关闭、手动最小化、激活和折叠均不能留下旧注册或命中区域。
    update(4);
    CheckCard(stage.Count()==4 && !stage.Visibility(group[5].handle));
    group[3].stageParked=false;
    update(4);
    CheckCard(stage.Count()==3 && !stage.Visibility(group[3].handle));
    group[2].isMinimized=group[2].stageParked=false;
    group[2].isActive=true;
    CheckCard(update(4).buttons.empty() && !stage.Count() && !stage.Overlay());
    group[2].isActive=false;
    group[2].isMinimized=group[2].stageParked=true;
    update(3);
    CheckCard(stage.Count()==3);
    update(3,false);
    CheckCard(!stage.Count() && stage.Overlay() && !stage.Visibility(group[0].handle));
    CycleGroups(stage,host.window,palette,model,group,at,dpi);
    stage.Clear();
    // 从采样到注册之间窗口已销毁时，另外两扇仍有各自的实时预览。
    CheckCard(DestroyWindow(sources[2].window));
    sources[2].window=nullptr;
    update(3);
    CheckCard(stage.Count()==2 && hit(rect(0))==0 && hit(rect(1))==0);
    CheckCard(stage.Target(center(rect(2)),model)<0);
}

void Exercise(int dpi,bool right) {
    PrivateWindow sources[]{PrivateWindow(0),PrivateWindow(1),PrivateWindow(2),PrivateWindow(3)};
    PrivateWindow host;
    CheckCard(StageViewTest::Resize(host.window,sources[0].window));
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
    const auto returning=position(0);
    CheckCard(stage.Target({(returning.left+returning.right)/2-at.x,(returning.top+returning.bottom)/2-at.y},model)==1);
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
    CheckCard(stage.Target({right?span*3/4:span/4,MulDiv(48,dpi,96)},model)<0);
    stage.Place(host.window,at,0);
    CheckCard(allowed(host.window,right?span-1:0,1) && !allowed(host.window,right?0:span-1,1));
    // 同一进程、相同标题和同一路径的普通窗口也必须有各自的预览和入口。
    for (auto& item:items) {
        item.exePath=L"chrome.exe";
        item.title=item.appName=L"浏览器";
        item.isActive=false;
        item.isMinimized=item.stageParked=true;
    }
    model.SetWindows(items);
    const auto singles=model.Rail(true,screen,800);
    CheckCard(singles.buttons.size()==items.size());
    stage.Sync(host.window,singles,model,dpi,{},palette,at);
    stage.Place(host.window,at,0);
    CheckCard(stage.Count()==items.size());
    validate(singles);
    ExerciseScroll(stage,host.window,palette,model,at,dpi);
    // 一行对应的窗口已失效时，其余有效卡片仍应返回原布局中的按钮下标。
    auto partial=singles;
    partial.buttons[0].index=-1;
    stage.Sync(host.window,partial,model,dpi,{},palette,at);
    stage.Place(host.window,at,0);
    CheckCard(stage.Count()+1==items.size());
    for (int row=1;row<static_cast<int>(partial.buttons.size());++row)
        CheckCard(hit(position(partial.buttons[row].index))==row);
    // 即便快照本身仍含旧进程号，也不能把已被其他进程取得的句柄登记为有效来源。
    const int stale=singles.buttons[0].index;
    model.windows[stale].processId++;
    stage.Sync(host.window,singles,model,dpi,{},palette,at);
    stage.Place(host.window,at,0);
    const auto old=position(stale);
    CheckCard(stage.Count()+1==items.size());
    CheckCard(stage.Target({(old.left+old.right)/2-at.x,(old.top+old.bottom)/2-at.y},model)<0);
    stage.Clear();
    CheckCard(!stage.Count() && !stage.Overlay() && !stage.Moving());
}
} // namespace

void TestStageView() {
    BOOL composition{};
    if (FAILED(DwmIsCompositionEnabled(&composition)) || !composition) return;
    GdiScope gdi;
    for (const int dpi:{96,120,144,192}) for (const bool right:{false,true}) {
        Exercise(dpi,right);
        ExerciseSplit(dpi,right);
    }
}
