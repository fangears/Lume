#include "src/DockReorder.h"
#include "src/ContextMenu.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <source_location>
#include <stdexcept>

namespace {
using namespace lume;
using namespace std::chrono_literals;
void expect(bool ok,std::source_location at=std::source_location::current()) {
    if (!ok) throw std::runtime_error("程序坞常驻与排序失败，第 "+std::to_string(at.line())+" 行");
}
WindowItem window(int id,const std::wstring& name) {
    WindowItem w;
    w.handle=reinterpret_cast<HWND>(static_cast<UINT_PTR>(id));
    w.processId=id;
    w.title=L"文档标题";
    w.appName=name;
    w.exePath=L"C:\\示例项目\\"+name+L".exe";
    w.monitor=reinterpret_cast<HMONITOR>(UINT_PTR{1});
    return w;
}
const Button& slot(const Layout& l,int pos) {
    const auto it=std::ranges::find(l.buttons,pos,&Button::dockSlot);
    expect(it!=l.buttons.end());
    return *it;
}
POINT center(const Layout& l,const Button& b) {
    return {l.bounds.x+b.box.x+b.box.w/2,l.bounds.y+b.box.y+b.box.h/2};
}
Box iconOnScreen(const Layout& l,const Button& b) {
    auto r=b.icon;
    r.x+=l.bounds.x;
    r.y+=l.bounds.y;
    return r;
}
void checkLanding(Model model,const DockReorder& drag) {
    const auto& view=drag.Preview();
    const auto& marker=slot(view,drag.Slot());
    expect(marker.action==Action::DockGap && drag.Drop().position>=0);
    const int source=model.DockWindow(drag.Slot());
    model.MoveDockItem(drag.Slot(),drag.Drop());
    auto after=model.Dock();
    const int target=drag.Drop().position+(drag.Drop().pin?0:model.PinnedCount());
    expect(model.DockWindow(target)==source && model.Pinned(target)==drag.Drop().pin);
    expect(view.offset==after.offset && iconOnScreen(view,marker)==iconOnScreen(after,slot(after,target)));
    expect(view.viewport.w==after.viewport.w && view.viewport.h==after.viewport.h);
    expect(view.buttons.size()==after.buttons.size());
    auto edge=std::ranges::find(after.buttons,after.offset,&Button::dockSlot);
    edge+=std::clamp(model.PinnedCount()-after.offset,0,after.count-after.maxOffset);
    const int split=after.bounds.x+(edge[-1].box.right()+edge->box.x)/2;
    const auto line=DockReorder::Divider(view);
    expect(view.bounds.x+line.target==split);
    if (!drag.Moving()) expect(line.visible==line.target);
    const auto predicted=iconOnScreen(view,marker);
    expect(drag.Drop().pin?predicted.right()<split:predicted.x>split);
    for (size_t i=0;i<view.buttons.size();++i) {
        const auto& b=view.buttons[i];
        if (b.dockSlot<0 || b.action==Action::DockGap) continue;
        const auto& actual=after.buttons[i];
        expect(b.action==actual.action && (b.action!=Action::Switch || b.index==actual.index));
        if (!drag.Moving()) expect(iconOnScreen(view,b)==iconOnScreen(after,actual));
    }
}
void sameProcess() {
    Model m;
    std::vector<WindowItem> windows;
    for (int i=0;i<6;++i) {
        auto w=window(100+i,L"chrome");
        w.processId=42;
        w.threadId=17;
        w.icon=reinterpret_cast<HICON>(UINT_PTR(100+i));
        windows.push_back(w);
    }
    m.SetWindows(windows);
    expect(m.DockCount()==6 && m.DockIcon(3)==windows[3].icon);
    // 固定中间的一扇。所有窗口标题、进程和线程都相同，枚举顺序反转。
    for (auto& w:windows) w.icon=nullptr;
    m.SetWindows(windows);
    expect(m.MoveDockItem(3,{0,true}));
    const auto bound=windows[3].Identity();
    std::ranges::reverse(windows);
    for (int i=0;i<6;++i) {
        for (int j=0;j<6;++j) windows[j].isActive=i==j;
        m.SetWindows(windows);
        expect(m.DockCount()==6 && m.DockItem(m.DockWindow(0))->Identity()==bound);
        std::vector<int> indices;
        for (int slot=0;slot<6;++slot) indices.push_back(m.DockWindow(slot));
        expect(indices==std::vector<int>{2,5,4,3,1,0});
    }
    expect(m.MoveDockItem(4,{0,false}) && m.DockWindow(1)==1 && m.DockWindow(2)==5);
    windows.erase(windows.begin()+2);
    m.SetWindows(windows);
    expect(m.DockCount()==5 && m.DockWindow(0)==1 && m.DockWindow(1)==4);
    auto a=window(20,L"explorer"),b=window(21,L"explorer");
    m.SetWindows({a,b});
    expect(m.explorer==0 && m.DockCount()==2 && m.DockWindow(1)==1);
}
void checkOrder() {
    Model m;
    auto one=window(1,L"甲"),two=window(2,L"乙"),three=window(3,L"丙"),four=window(4,L"甲");
    m.displays={one.monitor,reinterpret_cast<HMONITOR>(UINT_PTR{2})};
    m.SetWindows({one,two,three,four});
    const auto base=m.Dock();
    expect(base.buttons.size()==9 && base.count==4 && m.PinnedCount()==0);
    expect(base.buttons[0].action==Action::Directory && base.buttons[1].action==Action::Start);
    expect(base.buttons[2].action==Action::Mission && base.buttons[2].dockSlot<0);
    expect(std::ranges::find(base.buttons,Action::Downloads,&Button::action)==base.buttons.end()-2);
    expect(base.buttons.back().action==Action::Trash);
    expect(!m.MoveDockItem(-1,{0,true}) && !m.MoveDockItem(4,{0,true}) && !m.MoveDockItem(0,{}));
    auto menuFor=[&](int index) {
        const auto layout=m.Dock();
        return menu::Build(m,{View::Dock,slot(layout,index)});
    };
    using C=menu::Command;
    expect(menuFor(1).front().command==C::Pin);
    expect(m.MoveDockItem(1,{0,true}) && m.PinnedCount()==1);
    expect(m.pins[0].target.name==L"乙" && m.DockWindow(0)==1 && m.DockCount()==4);
    expect(menuFor(0).front().command==C::Unpin && menuFor(0).front().checked);
    expect(m.MoveDockItem(2,{0,true}) && m.MoveDockItem(2,{2,true}));
    expect(m.Dock().bounds==base.bounds && m.PinnedCount()==3 && m.dockApps==std::vector<int>{3});
    expect(!m.CanPin(3) && !m.MoveDockItem(3,{0,true}));
    expect(m.MoveDockItem(2,{0,true}) && !m.MoveDockItem(0,{0,true}));
    expect(m.DockWindow(0)==0 && m.DockWindow(1)==2 && m.DockWindow(2)==1);
    m.SetWindows({});
    auto stopped=m.Dock();
    expect(stopped.bounds.w<base.bounds.w && stopped.count==3);
    expect(slot(stopped,0).action==Action::LaunchPin && slot(stopped,0).tip==L"甲");
    const auto launch=menuFor(1);
    expect(launch.size()==3 && launch.front().command==C::Unpin && launch.back().command==C::Open);
    expect(m.MoveDockItem(1,{0,false}) && m.PinnedCount()==2 && m.DockCount()==2);
    expect(!m.AddPin(DockTarget::From(one)));
    expect(!m.AddPin(DockTarget::From(window(9,L"explorer"))));
    four.monitor=m.displays[1];
    four.isActive=true;
    m.SetWindows({four,two,three});
    expect(m.DockCount()==3 && m.DockWindow(0)==0);
    m.SetWindows({four,two,one,three});
    expect(m.DockCount()==4 && m.DockWindow(0)==0 && m.DockMembers(0)==std::vector<int>{0,2});
    four.isActive=false;
    m.SetWindows({four,two,one,three});
    expect(m.DockWindow(0)==0 && m.DockWindow(3)==2);
    expect(m.MoveDockItem(0,{1,false}) && m.DockWindow(0)==1 && m.DockWindow(2)==0);
    expect(m.MoveDockItem(2,{0,false}) && m.DockWindow(1)==0 && m.DockWindow(2)==3);
    expect(m.MoveDockItem(1,{1,false}) && m.DockWindow(1)==3 && m.DockWindow(2)==0);
    expect(m.DockWindow(3)==2);
    expect(!m.MoveDockItem(2,{1,false}));
    auto blocked=window(5,L"不可固定");
    blocked.exePath.clear();
    m.SetWindows({blocked});
    expect(!m.CanPin(1) && !m.MoveDockItem(1,{0,true}));
    expect(std::ranges::count(menuFor(1),C::Pin,&menu::Entry::command)==0);
}
void minimizedEntries() {
    Model m;
    m.width=1400;
    auto a=window(1,L"viewer"),b=window(2,L"viewer"),c=window(3,L"editor");
    auto folder=window(4,L"explorer"),second=window(5,L"explorer"),other=window(6,L"viewer");
    other.desktopIndex=2;
    other.isMinimized=true;
    m.SetWindows({a,b,c,folder,second},{other});
    const auto order=m.order;
    a.isMinimized=b.isMinimized=c.isMinimized=folder.isMinimized=second.isMinimized=true;
    c.stageParked=true;
    m.SetWindows({a,b,c,folder,second},{other});
    auto check=[&](std::vector<int> previews) {
        const auto layout=m.Dock();
        expect(!layout.maxOffset && m.minimized==previews);
        for (int i=0;i<m.WindowCount();++i) {
            const auto action=std::ranges::find(previews,i)==previews.end()?Action::Switch:Action::RestoreWindow;
            expect(std::ranges::count_if(layout.buttons,[&](const auto& entry) {
                return entry.index==i && (entry.action==Action::Switch || entry.action==Action::RestoreWindow);
            })==1);
            expect(std::ranges::any_of(layout.buttons,[&](const auto& entry) {
                return entry.index==i && entry.action==action && entry.icon.w>0;
            }));
        }
    };
    check({0,1,4});
    expect(m.explorer==3 && m.dockApps==std::vector<int>{2,5});
    expect(m.PinWindow(b) && m.DockWindow(0)==1);
    check({0,4});
    expect(m.order==order);
    m.width=330;
    m.firstDock=100;
    expect(m.Dock().offset>0);
    m.RevealMinimized(1);
    expect(slot(m.Dock(),0).index==1);
    expect(m.MoveDockItem(0,{0,false}));
    const auto page=m.Dock();
    expect(std::ranges::any_of(page.buttons,[](const auto& b){return b.action==Action::RestoreWindow && b.index==1;}));
    m.width=1400;
    const auto updated=m.order;
    a.isMinimized=b.isMinimized=c.isMinimized=folder.isMinimized=second.isMinimized=c.stageParked=false;
    m.SetWindows({b,c,folder,second,a},{other});
    check({});
    expect(m.order==updated && m.explorer==2);
    // 重新枚举改变快照序号，最小化窗口恢复后仍按用户之前的顺序排列。
    std::vector<HWND> visible;
    for (const int index:m.dockApps) visible.push_back(m.DockItem(index)->handle);
    auto expected=updated;
    std::erase(expected,folder.handle);
    expect(visible==expected);
}
void allDesktops() {
    using C=menu::Command;
    Model m;
    const auto primary=reinterpret_cast<HMONITOR>(UINT_PTR{1});
    const auto side=reinterpret_cast<HMONITOR>(UINT_PTR{2});
    m.displays={primary,side};
    m.stageMode=true;
    m.desktopIndex=1;
    m.desktopCount=2;
    auto a=window(1,L"甲"),b=window(2,L"乙"),c=window(3,L"丙"),a2=window(4,L"甲"),d=window(5,L"丁");
    b.monitor=d.monitor=side;
    a.isActive=true;
    c.desktopIndex=d.desktopIndex=a2.desktopIndex=2;
    c.isMinimized=true;
    m.SetWindows({a,b},{c,a2,d});
    expect(m.DockCount()==5 && m.windows.size()==2 && m.otherWindows.size()==3);
    expect(!m.DockItem(-1) && !m.DockItem(5) && m.DockItem(2)->handle==c.handle);
    expect(m.DockMembers(0)==std::vector<int>{0,3} && m.DockWindow(0)==0);
    expect(m.DockLocation(0)==L"桌面 1 · 主屏" && m.DockLocation(4)==L"桌面 2 · 屏幕 2");
    expect(m.DockWindow(1)==1 && m.DockWindow(2)==2 && m.DockWindow(3)==3 && m.DockWindow(4)==4);
    expect(m.Rail(true,primary,800).count==0 && m.Rail(true,side,800).count==1);
    auto entries=[&](int i) {return menu::Build(m,{View::Dock,slot(m.Dock(),i)});};
    expect(std::ranges::count(entries(0),C::Window,&menu::Entry::command)==2);
    expect(entries(2).front().command==C::Pin && entries(2).front().index==2);
    expect(std::ranges::count(entries(3),C::Minimize,&menu::Entry::command)==0);
    expect(m.MoveDockItem(2,{0,true}) && m.DockWindow(0)==2 && entries(0).front().command==C::Unpin);
    expect(m.MoveDockItem(4,{0,false}) && m.DockWindow(1)==4);
    m.dockScreens=false;
    expect(m.Dock().count==3 && m.DockWindow(0)==2 && m.DockWindow(1)==0 && m.DockWindow(2)==3);
    m.dockDesktops=false;
    expect(m.Dock().count==2 && m.DockWindow(0)==-1 && m.DockMembers(0).size()==1);
    m.dockScreens=true;
    expect(m.Dock().count==3 && m.DockWindow(0)==-1);
    m.dockDesktops=true;
    expect(m.Dock().count==5 && m.DockWindow(0)==2 && m.DockWindow(1)==4);
    a.isActive=false;
    c.isActive=true;
    c.isMinimized=false;
    m.SetWindows({c,a2,d},{a,b});
    expect(m.DockWindow(0)==0 && m.DockWindow(1)==2 && m.DockWindow(2)==3 && m.DockWindow(3)==4 && m.DockWindow(4)==1);
    expect(m.DockMembers(1)==std::vector<int>{1,3} && m.Rail(true,side,800).count==1);
    expect(m.MoveDockItem(0,{0,false}) && m.PinnedCount()==0 && m.DockWindow(0)==0);
}
void persist() {
    namespace fs=std::filesystem;
    auto file=fs::temp_directory_path()/(L"Lume-pin-"+std::to_wstring(GetCurrentProcessId())+L".layout");
    expect(!fs::exists(file));
    Model m;
    auto a=window(1,L"应用 甲"),b=window(2,L"应用乙"),c=window(3,L"入口丙");
    b.appId=L"Contoso.Demo_8wekyb3d8bbwe!Editor";
    c.appId=L"Contoso.Demo_8wekyb3d8bbwe!Viewer";
    c.exePath=b.exePath;
    m.SetWindows({a,b,c});
    expect(m.DockCount()==3);
    m.stageMode=true;
    m.useFullWidth.insert(123);
    expect(m.MoveDockItem(2,{0,true}) && m.MoveDockItem(1,{0,true}));
    expect(m.Save(file.wstring()));
    Model n;
    expect(n.Load(file.wstring()) && n.Load(file.wstring()));
    expect(n.PinnedCount()==2 && n.stageMode && n.useFullWidth.contains(123));
    expect(n.pins[0].target.name==a.appName && n.pins[0].target.path==a.exePath);
    expect(n.pins[1].target.appId==c.appId && n.pins[1].target.path.empty());
    c.exePath=L"C:\\新版本\\示例.exe";
    n.SetWindows({c,a,b});
    expect(n.DockCount()==3 && n.DockWindow(0)==1 && n.DockWindow(1)==0 && n.DockWindow(2)==2);
    expect(n.MoveDockItem(0,{0,false}) && n.MoveDockItem(0,{0,false}));
    expect(n.Save(file.wstring()) && m.Load(file.wstring()) && m.pins.empty());
    fs::remove(file);
}
void pointers() {
    Model m;
    m.SetWindows({window(1,L"甲"),window(2,L"乙"),window(3,L"丙")});
    auto l=m.Dock();
    auto now=DockReorder::Time{};
    DockReorder d;
    expect(d.Begin(m,m.Dock(1.,4.),2,now));
    auto first=center(l,slot(l,0));
    auto left=center(l,l.buttons[1]);
    expect(d.Aim(left,true,now) && d.Drop()==DockDrop{0,true} && d.Moving());
    expect(d.Tick(now+16ms));
    auto divider=[&]{return d.Preview().bounds.x+d.Divider(d.Preview()).visible;};
    expect(!d.Aim({divider()-4,left.y},true,now+17ms) && d.Drop().pin);
    now+=180ms;
    expect(d.Tick(now) && !d.Moving());
    auto landing=center(d.Preview(),slot(d.Preview(),2));
    expect(!d.Aim(landing,true,now+17ms) && d.Drop()==DockDrop{0,true});
    // 跨线后第一格已归常驻区。沿着新分隔线拖动，只有回到右侧时才取消常驻。
    expect(!d.Aim(first,true,now+19ms) && d.Drop()==DockDrop{0,true});
    expect(d.Aim({divider()+4,left.y},true,now+20ms) && d.Drop()==DockDrop{0,false});
    expect(d.Aim({left.x,-1},true,now+33ms) && d.Drop().position<0);
    expect(std::ranges::count(d.Preview().buttons,Action::DockGap,&Button::action)==0);
    expect(d.Aim(left,false,now+64ms) && d.Drop().pin && !d.Moving());
    expect(m.MoveDockItem(d.Slot(),d.Drop()));
    l=m.Dock();
    expect(m.PinnedCount()==1 && slot(l,0).index==2);
    expect(d.Begin(m,l,0,now));
    expect(d.Aim(center(l,slot(l,2)),true,now) && d.Drop()==DockDrop{2,false});
    expect(d.Tick(now+180ms) && !d.Moving());
    expect(m.MoveDockItem(0,d.Drop()) && m.pins.empty() && m.DockWindow(2)==2);
    auto blocked=window(4,L"不可常驻");
    blocked.exePath.clear();
    m.SetWindows({blocked});
    l=m.Dock();
    expect(d.Begin(m,l,0,now));
    d.Aim(center(l,l.buttons[1]),false,now);
    expect(d.Drop().position<0);
}
void landing() {
    Model m;
    m.SetWindows({window(1,L"甲"),window(2,L"乙"),window(3,L"丙")});
    const auto now=DockReorder::Time{};
    DockReorder d;
    auto l=m.Dock();
    expect(d.Begin(m,l,0,now));
    auto p=center(l,slot(l,0));
    expect(d.Aim(p,true,now) && !d.Moving());
    const int edge=l.bounds.x+slot(l,1).box.x;
    for (int dx:{-2,0,2,-1,1,2}) {
        d.Aim({edge+dx,p.y},true,now);
        expect(d.Drop()==DockDrop{0,false} && !d.Moving());
    }
    for (int dx:{3,-1,1,0,-3,0}) {
        d.Aim({edge+dx,p.y},true,now);
        expect(d.Drop()==DockDrop{1,false});
        checkLanding(m,d);
    }
    d.Aim({edge-4,p.y},true,now);
    expect(d.Drop()==DockDrop{0,false});

    // 两个常驻应用加一个运行中应用。旧算法指向末格中心左侧 4 像素会预告前一格。
    expect(m.MoveDockItem(0,{0,true}) && m.MoveDockItem(1,{1,true}));
    l=m.Dock();
    expect(d.Begin(m,m.Dock(1.,2.),0,now));
    p=center(l,slot(l,2));
    p.x-=4;
    expect(d.Aim(p,true,now) && d.Drop()==DockDrop{1,false});
    checkLanding(m,d);
    for (int dpi:{96,120,144,192,240}) {
        const int top=-810;
        const int plate=top+MulDiv(l.bounds.y,dpi,96);
        const int bottom=top+MulDiv(l.bounds.bottom()+5,dpi,96);
        int last=plate-MulDiv(40,dpi,96);
        for (int y=last+1;y<bottom;++y) {
            const auto lifted=d.Lift({-48,y},top,dpi);
            expect(lifted.x==-48 && lifted.y>=last && lifted.y<=last+1);
            expect(lifted.y+MulDiv(13,dpi,96)<=plate+MulDiv(5,dpi,96));
            last=lifted.y;
        }
    }
    // 最后一个应用也常驻时，下载区前只显示一条分隔线。第一次越线按可见位置判断。
    expect(m.MoveDockItem(2,{2,true}));
    l=m.Dock();
    expect(d.Begin(m,l,0,now));
    const auto downloads=std::ranges::find(l.buttons,Action::Downloads,&Button::action);
    expect(downloads!=l.buttons.end());
    const int divider=l.bounds.x+(slot(l,2).box.right()+downloads->box.x)/2;
    expect(d.Aim({divider-1,p.y},false,now) && d.Drop().pin);
    expect(d.Aim({divider+4,p.y},false,now) && d.Drop()==DockDrop{0,false});
    checkLanding(m,d);
    auto projected=center(d.Preview(),slot(d.Preview(),0));
    expect(!d.Aim(projected,false,now) && !d.Drop().pin);
    // 取消未运行应用的常驻会移除图标，不能预告一个不存在的运行中位置。
    m.SetWindows({});
    l=m.Dock();
    expect(d.Begin(m,l,0,now));
    expect(d.Aim(center(l,l.buttons.back()),false,now) && d.Drop()==DockDrop{0,false});
    expect(std::ranges::count(d.Preview().buttons,Action::DockGap,&Button::action)==0);
    expect(d.Aim(center(l,slot(l,0)),false,now) && slot(d.Preview(),0).action==Action::DockGap);
}
void reverseAtDivider() {
    Model m;
    std::vector<WindowItem> apps;
    for (int i=1;i<=14;++i) apps.push_back(window(i,std::to_wstring(i)));
    m.SetWindows(apps);
    for (int pins:{0,2,5,14}) {
        while (m.PinnedCount()<pins) expect(m.MoveDockItem(m.PinnedCount(),{m.PinnedCount(),true}));
        for (int width:{410,680,1440}) {
            m.width=width;
            m.firstDock=0;
            const auto base=m.Dock();
            const int source=base.count-base.maxOffset-2;
            const auto& b=slot(base,source);
            auto now=DockReorder::Time{};
            DockReorder d;
            expect(d.Begin(m,m.Dock(1.,double(&b-base.buttons.data())),source,now));
            for (int i=0;i<40;++i) {
                const auto& view=d.Preview();
                const auto line=d.Divider(view);
                const bool pin=i%2==0;
                const int x=i?line.visible:line.target;
                const POINT at{view.bounds.x+x+(pin?-6:6),base.bounds.y+27};
                d.Aim(at,true,now);
                expect(d.Drop().position>=0 && d.Drop().pin==pin);
                now+=i%3?4ms:16ms;
                d.Tick(now);
                // 让位动画不应盖住分隔线，也不能在同一指针位置改变落点。
                const int split=d.Divider(view).visible;
                for (const auto& icon:view.buttons) if (icon.action!=Action::DockGap)
                    expect(split<icon.icon.x || split>icon.icon.right());
                expect(!d.Aim(at,true,now) && d.Drop().pin==pin);
            }
        }
    }
}
void pages() {
    Model m;
    std::vector<WindowItem> windows;
    for (int i=1;i<=30;++i) windows.push_back(window(i,std::to_wstring(i)));
    m.SetWindows(windows);
    bool remapped=false;
    for (int pinned=0;pinned<=30;++pinned) {
        if (pinned) expect(m.MoveDockItem(pinned-1,{pinned-1,true}));
        for (int width:{280,420,480,612,912,1920}) for (int page:{0,5,29}) {
            m.width=width;
            m.firstDock=page;
            auto base=m.Dock();
            for (auto& b:base.buttons) if (b.dockSlot>=0) {
                b.alert=b.bouncing=true;
                b.bounce64=960;
            }
            expect(base.buttons[2].action==Action::Mission && base.buttons[2].icon.w>0);
            const int n=base.offset;
            DockReorder d;
            auto now=DockReorder::Time{};
            expect(d.Begin(m,base,n,now));
            for (int i:{1,int(base.buttons.size())-1,3,1}) {
                d.Aim(center(base,base.buttons.at(i)),true,now);
                expect(d.Drop().position>=0);
                now+=160ms;
                d.Tick(now);
                const auto& view=d.Preview();
                checkLanding(m,d);
                expect(view.bounds==base.bounds && view.viewport==base.viewport);
                expect(std::ranges::count(view.buttons,Action::DockGap,&Button::action)==1);
                int edge=0;
                for (const auto& b:view.buttons) {
                    if (b.dockSlot>=0 && std::ranges::find(base.buttons,b.dockSlot,&Button::dockSlot)==base.buttons.end()) {
                        remapped=true;
                        expect(!b.alert && !b.bouncing && !b.bounce64);
                    }
                    expect(b.box.x>=edge && b.box.right()<=view.bounds.w);
                    edge=b.box.right();
                    if (b.icon.w) expect(b.icon.x>=b.box.x && b.icon.right()<=edge);
                }
            }
        }
    }
    expect(remapped);
}
} // namespace
void TestDockReorder() {
    sameProcess();
    checkOrder();
    minimizedEntries();
    allDesktops();
    persist();
    pointers();
    landing();
    reverseAtDivider();
    pages();
}
