#include "src/Model.h"

#include <algorithm>
#include <set>
#include <source_location>
#include <stdexcept>

namespace {
using namespace lume;

void CheckScreen(bool value,std::source_location where=std::source_location::current()) {
    if (!value) throw std::runtime_error("分屏布局测试失败，第 "+std::to_string(where.line())+" 行");
}

WindowItem Window(UINT_PTR id,HMONITOR monitor,std::wstring path={}) {
    WindowItem w;
    w.handle=reinterpret_cast<HWND>(id);
    w.processId=static_cast<DWORD>(id);
    w.monitor=monitor;
    w.exePath=std::move(path);
    w.appName=L"测试应用";
    w.title=L"标题不应进入预览";
    return w;
}

std::vector<int> Switches(const Layout& layout) {
    std::vector<int> result;
    for (const auto& b:layout.buttons) if (b.action==Action::Switch) result.push_back(b.index);
    return result;
}

void CheckPage(const Layout& page,int height) {
    CheckScreen(page.bounds.x==0 && page.viewport.x==6);
    CheckScreen(page.bounds.y>=0 && page.bounds.bottom()<=height);
    CheckScreen(page.bounds.y==(height-page.bounds.h)/2);
    CheckScreen(page.offset>=0 && page.offset<=page.maxOffset);
    int bottom=0;
    for (int i=0;i<static_cast<int>(page.buttons.size());++i) {
        const auto& button=page.buttons[i];
        CheckScreen(button.action==Action::Switch && button.tip.empty());
        const auto card=button.box,preview=PreviewArea(card),badge=BadgeArea(card);
        CheckScreen(card.x==6 && card.y>=bottom && card.bottom()<=page.bounds.h && card.right()<=page.bounds.w);
        for (auto box:{preview,badge}) {
            CheckScreen(box.w>0 && box.h>0 && box.x>=card.x && box.y>=card.y);
            CheckScreen(box.right()<=card.right() && box.bottom()<=card.bottom());
            CheckScreen(page.Hit(box.x+box.w/2,box.y+box.h/2)==i);
        }
        if (height>=110) {
            CheckScreen(preview.w==160 && preview.h==96 && badge.w==30 && badge.h==30);
            CheckScreen(badge.x<preview.x && badge.right()>preview.x);
            CheckScreen(badge.y<preview.bottom() && badge.bottom()>preview.bottom());
        }
        bottom=card.bottom();
    }
}

void CheckStacks(HMONITOR a,HMONITOR b) {
    Model m;
    m.stageMode=false;
    m.displays={a,b};
    auto one=Window(1,a,L"edit.exe"),two=Window(2,a,L"EDIT.exe"),three=Window(3,a,L"edit.exe");
    auto other=Window(4,a),remote=Window(5,b,L"Edit.exe");
    one.isMinimized=two.isMinimized=three.isMinimized=remote.isMinimized=true;
    one.stageParked=two.stageParked=true;
    m.SetWindows({one,two,three,other,remote});
    CheckScreen(!m.Rail(true,a,650).count && !m.Rail(false,a,650).bounds.w);
    m.stageMode=true;
    m.SetWindows({one,two,three,other,remote});
    const auto rail=m.Rail(true,a,650);
    CheckScreen(rail.count==2 && rail.buttons.front().stackSize==2);
    CheckScreen(m.Rail(true,b,650).count==0);
    CheckScreen(m.minimized==std::vector<int>{2,4});
    const auto dock=m.Dock();
    CheckScreen(std::ranges::count(dock.buttons,Action::RestoreWindow,&Button::action)==2);
    CheckScreen(m.dockApps==std::vector<int>{0,3});
    CheckScreen(Switches(dock)==std::vector<int>{0,3});
    const auto stack=m.Rail(true,a,650,0,nullptr,one.handle);
    CheckScreen(stack.membersOnly && Switches(stack)==std::vector<int>{0,1});
    CheckScreen(Switches(m.Rail(true,a,110,1,nullptr,one.handle))==std::vector<int>{1});
    CheckScreen(!m.Rail(true,a,650,0,nullptr,remote.handle).membersOnly);
    one.stageParked=one.isMinimized=false;
    one.isActive=true;
    m.SetWindows({one,two,three,other,remote});
    CheckScreen(Switches(m.Rail(true,a,650))==std::vector<int>{1,3});
    m.showDock=false;
    CheckScreen(m.Dock().buttons.empty() && m.Rail(true,b,650).count==1);
    m.SetWindows({one,three});
    CheckScreen(Switches(m.Rail(true,a,650))==std::vector<int>{1});
    two.stageParked=false;
    m.SetWindows({one,two,three,remote});
    const auto together=m.Rail(true,a,650);
    CheckScreen(together.count==1 && together.buttons[0].stackSize==2);
    CheckScreen(Switches(m.Rail(true,a,650,0,nullptr,two.handle))==std::vector<int>{1,2});
    m.showDock=true;
    m.SetWindows({one,two,three,remote});
    CheckScreen(!m.Rail(true,a,650).count && m.minimized.size()==3);
    m.dockScreens=false;
    CheckScreen(m.Rail(true,b,650).count==1);
}

void CheckSnapGroups(HMONITOR a,HMONITOR b) {
    Model m;
    m.displays={a,b};
    auto left=Window(1,a,L"edit.exe"),right=Window(2,a,L"chat.exe");
    auto ordinary=Window(3,a,L"EDIT.exe"),sibling=Window(4,a,L"edit.exe");
    auto remote=Window(5,b,L"chat.exe"),other=Window(6,a,L"web.exe");
    left.snapGroup=right.snapGroup=remote.snapGroup=7;
    left.stageParked=right.stageParked=left.isMinimized=right.isMinimized=true;
    other.isActive=true;
    m.SetWindows({left,right,ordinary,sibling,remote,other});
    const auto rail=m.Rail(true,a,650);
    CheckScreen(Switches(rail)==std::vector<int>{0,2});
    CheckScreen(rail.buttons[0].stackSize==1 && rail.buttons[1].stackSize==2);
    CheckScreen(m.Rail(false,a,650).count==2 && m.Rail(true,b,650).count==1);
    CheckScreen(m.Rail(true,a,650,0,nullptr,right.handle)==rail);
    CheckScreen(Switches(m.Rail(true,a,650,0,nullptr,ordinary.handle))==std::vector<int>{2,3});
    CheckScreen(m.Rail(true,a,650,0,left.handle)==m.Rail(true,a,650,0,right.handle));
    CheckScreen(Switches(m.Rail(true,a,650,0,right.handle))==std::vector<int>{5,2});
    // 未贴靠的同应用独立进出侧栏。切换到组内任一成员时，即使另一侧仍在恢复也不能重复列出。
    other.isActive=false;
    ordinary.isActive=true;
    m.SetWindows({left,right,ordinary,sibling,remote,other});
    CheckScreen(Switches(m.Rail(true,a,650))==std::vector<int>{5,0});
    ordinary.isActive=false;
    right.isActive=true;
    right.isMinimized=right.stageParked=false;
    m.SetWindows({left,right,ordinary,sibling,remote,other});
    CheckScreen(Switches(m.Rail(true,a,650))==std::vector<int>{2,5});
    right.isActive=false;
    right.stillOnStage=true;
    m.recent.insert(m.recent.begin(),left.handle);
    m.SetWindows({left,right,ordinary,sibling,remote,other});
    CheckScreen(Switches(m.Rail(true,a,650))==std::vector<int>{2,5});
    CheckScreen(Switches(m.Rail(true,b,650))==std::vector<int>{4});
    // 同屏不同组可以包含相同应用，拆组后恢复普通的应用堆叠。
    right.stillOnStage=false;
    ordinary.snapGroup=sibling.snapGroup=9;
    m.SetWindows({left,right,ordinary,sibling,remote,other});
    const auto groups=m.Rail(true,a,650);
    CheckScreen(Switches(groups)==std::vector<int>{0,2,5});
    CheckScreen(groups.buttons[0].stackSize==1 && groups.buttons[1].stackSize==1);
    left.snapGroup=right.snapGroup=ordinary.snapGroup=sibling.snapGroup=0;
    m.SetWindows({left,right,ordinary,sibling,remote,other});
    CheckScreen(m.Rail(true,a,650).buttons.front().stackSize==3);
}

void CheckMinimizedLanding(HMONITOR a,HMONITOR b) {
    for (int width:{350,480,640,800,1366,2560}) {
        Model m;
        m.width=width;
        m.displays={a,b};
        std::vector<WindowItem> apps;
        for (unsigned i=0;i<42;++i) apps.push_back(Window(i+1,i==22?b:a));
        apps[3].isMinimized=true;
        CheckScreen(m.NewlyMinimized(apps)<0);
        m.SetWindows(apps);
        auto next=apps;
        next[22].isMinimized=true;
        CheckScreen(m.NewlyMinimized(next)==22);
        next[22].stageParked=true;
        CheckScreen(m.NewlyMinimized(next)<0);
        next[22].stageParked=false;
        m.dockScreens=false;
        CheckScreen(m.NewlyMinimized(next)<0);
        m.dockScreens=true;
        next[22].processId++;
        CheckScreen(m.NewlyMinimized(next)<0);
        next[22].processId--;
        next[26].isMinimized=true;
        CheckScreen(m.NewlyMinimized(next)<0);
        next[26].isMinimized=false;
        std::swap(next[22],next[5]);
        CheckScreen(m.NewlyMinimized(next)==5);
        m.SetWindows(next);
        CheckScreen(m.NewlyMinimized(next)<0);
        m.RevealMinimized(5);
        const auto dock=m.Dock();
        CheckScreen(std::ranges::count_if(dock.buttons,[](const auto& button) {
            return button.action==Action::RestoreWindow && button.index==5 && button.icon.w>0;
        })==1);
    }
}

void CheckSides(HMONITOR a,HMONITOR b,HMONITOR c) {
    Model m;
    m.stageMode=true;
    m.displays={a,b};
    m.stageDisplays={{a,31,L"主屏",{0,0,2560,1080}},{b,32,L"屏幕 2",{2560,-990,4480,2082}}};
    m.SetWindows({Window(1,a),Window(2,b)});
    CheckScreen(!m.StageOnRight(0) && m.StageOnRight(1));
    CheckScreen(m.SharedEdge(1,false)==1080 && !m.SharedEdge(1,true));
    const auto left=m.Rail(true,a,800),right=m.Rail(true,b,800);
    CheckScreen(left.count==1 && right.count==1 && !left.rightRail && right.rightRail);
    auto l=left.buttons.front().box,r=right.buttons.front().box;
    CheckScreen(PreviewArea(l).x+PreviewArea(r,true).right()==right.bounds.w);
    CheckScreen(BadgeArea(l).x+BadgeArea(r,true).right()==right.bounds.w);
    for (const int dpi:{96,120,144,192}) {
        const auto width=MulDiv(right.bounds.w,dpi,96);
        for (const auto band:{RECT{2560,-990,4480,2082},RECT{-1920,-360,0,1080}}) {
            CheckScreen(right.RailPosition(band,dpi).x+width==band.right);
            CheckScreen(right.RailPosition(band,dpi,0).x==band.right);
            CheckScreen(left.RailPosition(band,dpi,0).x+width==band.left);
            for (int t=0;t<=100;++t) {
                const auto p=left.RailPosition(band,dpi,t/100.),q=right.RailPosition(band,dpi,t/100.);
                CheckScreen(p.y==q.y && p.x+width-band.left==band.right-q.x);
            }
        }
    }
    const auto sensor=m.Rail(false,b,800);
    CheckScreen(sensor.rightRail && sensor.bounds.h>600 && sensor.bounds.y>0 && sensor.bounds.bottom()<800);
    CheckScreen(m.SetStagePosition(1,StageSide::Left));
    auto seam=m.Rail(false,b,800);
    CheckScreen(!seam.rightRail && seam.bounds.w>sensor.bounds.w && seam.bounds.h==sensor.bounds.h);
    CheckScreen(m.SetStagePosition(1,StageSide::Auto));
    // 不得按屏幕编号或左右顺序缓存自动选择。重连、转向或三屏夹在中间时重新计算。
    m.stageDisplays[1].bounds={-1920,0,0,1080};
    CheckScreen(m.StageOnRight(0) && !m.StageOnRight(1));
    m.stageDisplays.push_back({c,33,L"屏幕 3",{2560,100,4480,700}});
    CheckScreen(m.StageOnRight(0) && m.StageOnRight(2));
    m.stageDisplays[1].bounds={-1920,-1080,0,0};
    CheckScreen(!m.StageOnRight(0) && !m.StageOnRight(1) && !m.SharedEdge(0,false));
    m.stageDisplays[2].bounds={0,1080,2560,2160};
    CheckScreen(!m.StageOnRight(0) && !m.StageOnRight(2));
    m.stageDisplays[1].key=0;
    CheckScreen(!m.SetStagePosition(1,StageSide::Right) && m.stageSides.empty());
    m.stageMode=m.autoZones=true;
    const auto before=m.Zones().front().bounds;
    CheckScreen(m.SetStagePosition(0,StageSide::Right));
    CheckScreen(m.Zones().front().bounds.x==m.width-before.right());
    m.zones.at(1).placement=before;
    CheckScreen(m.Zones().front().bounds==before);
}

void CheckLocalFront(HMONITOR a,HMONITOR b,HMONITOR c,bool automatic) {
    Model m;
    m.displays={a,b,c};
    m.stageMode=true;
    m.showDock=automatic;
    std::vector<WindowItem> items{
        Window(10,a,L"C:\\Shared.exe"),Window(11,a),Window(12,b),
        Window(13,b,L"c:\\shared.EXE"),Window(14,b),Window(15,c)
    };
    items[2].isMinimized=items[5].isMinimized=true;
    // 使用与窗口刷新相同的顺序。每个新快照都只有一个全局焦点或完全失焦。
    auto refresh=[&](int active,bool reset=false,HMONITOR clicked=nullptr) {
        auto next=items;
        for (auto& item:next) item.stageParked=item.isMinimized;
        for (int i=0;i<static_cast<int>(next.size());++i) next[i].isActive=i==active;
        m.PreserveFront(next,clicked,reset);
        for (int i=0;i<static_cast<int>(next.size());++i) {
            CheckScreen(next[i].isActive==(i==active));
            if (next[i].isActive || next[i].isMinimized) CheckScreen(!next[i].stillOnStage);
        }
        m.SetWindows(std::move(next));
    };
    auto cards=[&](HMONITOR screen) {
        auto result=Switches(m.Rail(true,screen,800));
        std::ranges::sort(result);
        CheckScreen(m.Rail(false,screen,800).count==static_cast<int>(result.size()));
        return result;
    };
    refresh(1);
    // 首次启动时跳过排在前面的已最小化窗口。第三屏没有可见前台。
    CheckScreen(m.FrontOn(a)==&m.windows[1] && m.FrontOn(b)==&m.windows[3] && !m.FrontOn(c));
    CheckScreen(cards(a)==std::vector<int>{0} && cards(b)==std::vector<int>{2,4});
    CheckScreen(cards(c)==std::vector<int>{5});
    CheckScreen(m.recent==std::vector<HWND>{items[1].handle});
    for (int repeat=0;repeat<4;++repeat) {
        refresh(4);
        CheckScreen(m.FrontOn(a)==&m.windows[1] && m.FrontOn(b)==&m.windows[4]);
        CheckScreen(cards(a)==std::vector<int>{0} && cards(b)==std::vector<int>{2,3});
        CheckScreen(m.Rail(true,a,800,0,items[2].handle)==m.Rail(true,a,800));
        CheckScreen(Switches(m.Rail(true,a,800,0,items[0].handle))==std::vector<int>{1});
        refresh(1);
        refresh(-1); // 临时焦点进入面板。
        CheckScreen(m.FrontOn(a)==&m.windows[1] && m.FrontOn(b)==&m.windows[4]);
        CheckScreen(cards(a)==std::vector<int>{0} && cards(b)==std::vector<int>{2,3});
    }
    refresh(0);
    refresh(4);
    CheckScreen(cards(a)==std::vector<int>{1} && cards(b)==std::vector<int>{2,3});
    // 同屏切换后，最小化、关闭或句柄被另一进程复用都不能吸走原有后台卡片。
    items[0].isMinimized=true;
    for (int repeat=0;repeat<3;++repeat) {
        refresh(4);
        CheckScreen(!m.FrontOn(a) && cards(a)==std::vector<int>{0,1});
    }
    refresh(1);
    items[1].processId+=100;
    refresh(4);
    CheckScreen(!m.FrontOn(a) && cards(a)==std::vector<int>{0,1});
    items.push_back(Window(16,a));
    refresh(6);
    refresh(4);
    CheckScreen(m.FrontOn(a)==&m.windows[6]);
    items.pop_back();
    refresh(4);
    refresh(-1);
    CheckScreen(!m.FrontOn(a) && cards(a)==std::vector<int>{0,1});
    // 窗口换屏，旧屏记录失效，目标屏仍只排除自己的前台。
    refresh(1);
    items[1].monitor=b;
    refresh(4);
    CheckScreen(!m.FrontOn(a) && cards(a)==std::vector<int>{0});
    CheckScreen(m.FrontOn(b)==&m.windows[4] && cards(b)==std::vector<int>{1,2,3});
    items[1].monitor=a;
    items[0].isMinimized=false;
    refresh(1);
    // 切换虚拟桌面时即便同一应用固定在所有桌面，也须从当前堆叠顺序重新选择。
    refresh(4,true);
    CheckScreen(m.FrontOn(a)==&m.windows[0] && cards(a)==std::vector<int>{1});
    refresh(-1,true);
    CheckScreen(m.FrontOn(b)==&m.windows[3] && cards(b)==std::vector<int>{2,4});
    refresh(-1,false,a);
    CheckScreen(cards(a).empty() && cards(b)==std::vector<int>{2,4});
    items[0].isMinimized=items[1].isMinimized=true;
    refresh(-1);
    CheckScreen(!m.FrontOn(a) && cards(a)==std::vector<int>{0,1} && cards(b)==std::vector<int>{2,4});
}
} // namespace

void TestScreenLayout() {
    using namespace lume;
    const auto first=reinterpret_cast<HMONITOR>(UINT_PTR{1});
    const auto second=reinterpret_cast<HMONITOR>(UINT_PTR{2});
    const auto third=reinterpret_cast<HMONITOR>(UINT_PTR{3});
    CheckSides(first,second,third);
    CheckMinimizedLanding(first,second);
    CheckStacks(first,second);
    CheckSnapGroups(first,second);
    for (bool automatic:{false,true}) CheckLocalFront(first,second,third,automatic);
    Model m;
    m.stageMode=true;
    m.dockScreens=false;
    m.displays={first,second,third};
    std::vector<WindowItem> apps{
        Window(1,second,L"C:\\A.exe"),Window(2,first,L"C:\\A.exe"),
        Window(3,first,L"c:\\a.EXE"),Window(4,second,L"C:\\B.exe"),
        Window(5,second,L"c:\\A.exe"),Window(6,first),Window(7,nullptr),
        Window(8,second,L"C:\\Windows\\explorer.exe")
    };
    apps[2].isActive=true;
    m.SetWindows(apps);
    {
        // 点击壁纸后先失焦，稍后才最小化。同一应用的其他同屏窗口也不能抢占空位。
        Model test=m;
        auto initial=apps;
        test.PreserveFront(initial,nullptr,true);
        test.SetWindows(initial);
        CheckScreen(test.FrontOn(first)==&test.windows[2] && test.FrontOn(second)==&test.windows[0] &&
                    !test.FrontOn(third));
        auto lost=apps;
        lost[2].isActive=false;
        test.PreserveFront(lost,nullptr);
        test.SetWindows(lost);
        CheckScreen(test.FrontOn(first)==&test.windows[2]);
        CheckScreen(Switches(test.Rail(true,first,800))==std::vector<int>{5,6});
        CheckScreen(Switches(test.Rail(true,second,800))==std::vector<int>{3,7});
        auto pending=apps;
        pending[2].isActive=false;
        test.PreserveFront(pending,first);
        test.SetWindows(pending);
        CheckScreen(Switches(test.Rail(true,first,800))==std::vector<int>{6});
        CheckScreen(Switches(test.Rail(true,second,800))==std::vector<int>{3,7});
        auto done=apps;
        done[2].isActive=false;
        for (auto& item:done) if (item.monitor==first) item.stageParked=item.isMinimized=true;
        test.PreserveFront(done,nullptr);
        test.SetWindows(done);
        CheckScreen(!test.FrontOn(first) && test.FrontOn(second)==&test.windows[0]);
        CheckScreen(Switches(test.Rail(true,first,800))==std::vector<int>{2,5,6});
    }
    CheckScreen(m.OnScreen(apps[6],nullptr) && !m.OnScreen(apps[6],second));
    CheckScreen(m.explorer==-1 && Switches(m.Dock())==std::vector<int>{2,5,6});
    for (bool automatic:{false,true}) {
        m.showDock=automatic;
        // 同应用的另一扇窗口不能代替前台出现在预览中。副屏同应用仍可见。
        CheckScreen(Switches(m.Rail(true,first,800))==std::vector<int>{5,6});
        CheckScreen(Switches(m.Rail(true,second,800))==std::vector<int>{0,3,7});
    }
    apps[2].stageParked=apps[2].isMinimized=true;
    m.SetWindows(apps);
    for (bool automatic:{false,true}) {
        m.showDock=automatic;
        // 系统可能先报告最小化、再撤掉活动标志，期间就应重新列出该应用。
        CheckScreen(Switches(m.Rail(true,first,800))==std::vector<int>{2,5,6});
    }
    apps[2].isActive=false;
    apps[3].stageParked=apps[3].isMinimized=true;
    apps[4].isActive=true;
    m.SetWindows(apps);
    const auto mainDock=m.Dock();
    // 程序坞优先切到本屏未最小化的窗口，侧栏仍以最近使用的窗口为代表。
    CheckScreen(Switches(mainDock)==std::vector<int>{1,5,6});
    for (const auto& b:mainDock.buttons)
        if (b.action==Action::Switch && b.index==1) CheckScreen(b.tip.find(L"2 个窗口")!=b.tip.npos);
    const auto order=m.order,recent=m.recent;
    for (bool automatic:{false,true}) {
        m.showDock=automatic;
        CheckScreen(Switches(m.Rail(true,nullptr,800))==std::vector<int>{2,5,6});
        CheckScreen(Switches(m.Rail(true,second,800))==std::vector<int>{3,7});
        // 预测恢复已最小化的应用，原前台按最近记录排在第一位。
        const auto predicted=m.Rail(true,second,800,0,apps[3].handle);
        CheckScreen(Switches(predicted)==std::vector<int>{4,7});
        CheckScreen(Switches(m.Rail(true,second,800,0,reinterpret_cast<HWND>(UINT_PTR{99})))==
                    std::vector<int>{3,7});
        // 跨屏预测指向同应用的另一成员时，原前台所在屏依旧排除自己的前台。
        CheckScreen(Switches(m.Rail(true,first,800,0,apps[1].handle))==std::vector<int>{5,6});
        CheckScreen(Switches(m.Rail(true,second,800,0,apps[1].handle))==std::vector<int>{3,7});
        CheckScreen(m.windows==apps && m.recent==recent && m.order==order);
        Model committed=m;
        auto restored=apps;
        restored[4].isActive=false;
        restored[3].stageParked=restored[3].isMinimized=false;
        restored[3].isActive=true;
        committed.SetWindows(std::move(restored));
        CheckScreen(predicted==committed.Rail(true,second,800));
    }
    for (bool expanded:{false,true}) {
        const auto empty=m.Rail(expanded,third,900);
        CheckScreen(empty.bounds==Box{} && empty.buttons.empty() && !empty.count);
    }
    m.displays={second,first,third};
    CheckScreen(Switches(m.Dock())==std::vector<int>{7,4,3,6} && m.explorer==7);
    m.SetWindows({apps[0],apps[4]});
    for (bool automatic:{false,true}) {
        m.showDock=automatic;
        for (bool expanded:{false,true}) {
            CheckScreen(m.Rail(expanded,second,800).bounds==Box{});
            CheckScreen(m.Rail(expanded,second,800,0,apps[0].handle).bounds==Box{});
        }
    }

    m.displays={first,second,third};
    m.stageMode=true;
    apps.clear();
    for (UINT_PTR i=0;i<39;++i) apps.push_back(Window(100+i,i<32?first:second));
    m.SetWindows(apps);
    CheckScreen(m.Rail(true,first,0).bounds==Box{});
    for (int h:{1,88,109,110,225,226,390,780,1000,2160}) {
        const auto hot=m.Rail(false,first,h);
        CheckScreen(hot.collapsed && hot.bounds.x==0 && hot.bounds.w==6 && hot.buttons.empty());
        CheckScreen(hot.bounds.h>0 && hot.bounds.bottom()<=h && hot.bounds==m.Rail(false,second,h).bounds);
        std::set<int> seen;
        for (int offset=-1;offset<=34;++offset) {
            const auto page=m.Rail(true,first,h,offset);
            CheckPage(page,h);
            CheckScreen(page.count==32);
            CheckScreen(page.offset==std::clamp(offset,0,page.maxOffset));
            for (int index:Switches(page)) {
                CheckScreen(index>=0 && index<32);
                seen.insert(index);
            }
        }
        CheckScreen(seen.size()==32);
        CheckScreen(m.Rail(true,second,h).offset==0 && m.Rail(true,second,h).count==7);
    }
    m.displays.clear();
    CheckScreen(m.Rail(true,nullptr,800).count==39);
    m.Dock();
    CheckScreen(m.dockApps.size()==39);
    m.SetWindows({});
    CheckScreen(m.Rail(false,nullptr,800).bounds==Box{} && m.dockApps.empty());
}
