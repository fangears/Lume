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
void checkOrder() {
    Model m;
    auto one=window(1,L"甲"),two=window(2,L"乙"),three=window(3,L"丙"),four=window(4,L"甲");
    m.displays={one.monitor,reinterpret_cast<HMONITOR>(UINT_PTR{2})};
    m.SetWindows({one,two,three,four});
    const auto base=m.Dock();
    expect(base.buttons.size()==7 && base.count==3 && m.PinnedCount()==0);
    expect(base.buttons[0].action==Action::Directory && base.buttons[1].action==Action::Start);
    expect(base.buttons[5].action==Action::Downloads && base.buttons[6].action==Action::Trash);
    expect(!m.MoveDockItem(-1,{0,true}) && !m.MoveDockItem(3,{0,true}) && !m.MoveDockItem(0,{}));
    auto menuFor=[&](int index) {
        const auto layout=m.Dock();
        return menu::Build(m,{View::Dock,slot(layout,index)});
    };
    using C=menu::Command;
    expect(menuFor(1).front().command==C::Pin);
    expect(m.MoveDockItem(1,{0,true}) && m.PinnedCount()==1);
    expect(m.pins[0].target.name==L"乙" && m.DockWindow(0)==1 && m.DockCount()==3);
    expect(menuFor(0).front().command==C::Unpin && menuFor(0).front().checked);
    expect(m.MoveDockItem(2,{0,true}) && m.MoveDockItem(2,{2,true}));
    expect(m.Dock().bounds==base.bounds && m.PinnedCount()==3 && m.dockApps.empty());
    expect(m.MoveDockItem(2,{0,true}) && !m.MoveDockItem(0,{0,true}));
    expect(m.DockWindow(0)==0 && m.DockWindow(1)==2 && m.DockWindow(2)==1);
    m.SetWindows({});
    auto stopped=m.Dock();
    expect(stopped.bounds==base.bounds && stopped.count==3);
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
    expect(m.DockCount()==3 && m.DockWindow(0)==0 && m.DockMembers(0)==std::vector<int>{0,2});
    four.isActive=false;
    m.SetWindows({four,two,one,three});
    expect(m.DockWindow(0)==2);
    expect(m.MoveDockItem(0,{1,false}) && m.DockWindow(0)==1 && m.DockWindow(2)==2);
    expect(m.MoveDockItem(2,{0,false}) && m.DockWindow(1)==2 && m.DockWindow(2)==3);
    expect(m.MoveDockItem(1,{1,false}) && m.DockWindow(1)==3 && m.DockWindow(2)==2);
    expect(!m.MoveDockItem(2,{1,false}));
    auto blocked=window(5,L"不可固定");
    blocked.exePath.clear();
    m.SetWindows({blocked});
    expect(!m.CanPin(1) && !m.MoveDockItem(1,{0,true}));
    expect(std::ranges::count(menuFor(1),C::Pin,&menu::Entry::command)==0);
}
void allDesktops() {
    using C=menu::Command;
    Model m;
    const auto primary=reinterpret_cast<HMONITOR>(UINT_PTR{1});
    const auto side=reinterpret_cast<HMONITOR>(UINT_PTR{2});
    m.displays={primary,side};
    m.desktopIndex=1;
    m.desktopCount=2;
    auto a=window(1,L"甲"),b=window(2,L"乙"),c=window(3,L"丙"),a2=window(4,L"甲"),d=window(5,L"丁");
    b.monitor=d.monitor=side;
    a.isActive=true;
    c.desktopIndex=d.desktopIndex=a2.desktopIndex=2;
    c.isMinimized=true;
    m.SetWindows({a,b},{c,a2,d});
    expect(m.DockCount()==4 && m.windows.size()==2 && m.otherWindows.size()==3);
    expect(!m.DockItem(-1) && !m.DockItem(5) && m.DockItem(2)->handle==c.handle);
    expect(m.DockMembers(0)==std::vector<int>{0,3} && m.DockWindow(0)==0);
    expect(m.DockLocation(0)==L"桌面 1 · 主屏" && m.DockLocation(4)==L"桌面 2 · 屏幕 2");
    expect(m.DockWindow(1)==1 && m.DockWindow(2)==2 && m.DockWindow(3)==4);
    expect(m.Rail(true,primary,800).count==0 && m.Rail(true,side,800).count==1);
    auto entries=[&](int i) {return menu::Build(m,{View::Dock,slot(m.Dock(),i)});};
    expect(std::ranges::count(entries(0),C::Window,&menu::Entry::command)==2);
    expect(entries(2).front().command==C::Pin && entries(2).front().index==2);
    expect(std::ranges::count(entries(3),C::Minimize,&menu::Entry::command)==0);
    expect(m.MoveDockItem(2,{0,true}) && m.DockWindow(0)==2 && entries(0).front().command==C::Unpin);
    expect(m.MoveDockItem(3,{0,false}) && m.DockWindow(1)==4);
    m.dockScreens=false;
    expect(m.Dock().count==2 && m.DockWindow(0)==2 && m.DockWindow(1)==0);
    m.dockDesktops=false;
    expect(m.Dock().count==2 && m.DockWindow(0)==-1 && m.DockMembers(0).size()==1);
    m.dockScreens=true;
    expect(m.Dock().count==3 && m.DockWindow(0)==-1);
    m.dockDesktops=true;
    expect(m.Dock().count==4 && m.DockWindow(0)==2 && m.DockWindow(1)==4);
    a.isActive=false;
    c.isActive=true;
    c.isMinimized=false;
    m.SetWindows({c,a2,d},{a,b});
    expect(m.DockWindow(0)==0 && m.DockWindow(1)==2 && m.DockWindow(2)==1 && m.DockWindow(3)==4);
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
    expect(d.Begin(l,m.Dock(1.,4.),2,0,true,now));
    auto first=center(l,slot(l,0));
    auto left=center(l,l.buttons[1]);
    expect(d.Aim(left,true,now) && d.Drop()==DockDrop{0,true} && d.Moving());
    expect(d.Tick(now+16ms));
    auto landing=center(d.Preview(),slot(d.Preview(),2));
    expect(!d.Aim(landing,true,now+17ms) && d.Drop()==DockDrop{0,true});
    expect(d.Aim(first,true,now+19ms) && d.Drop()==DockDrop{0,false});
    expect(d.Aim({left.x,-1},true,now+33ms) && d.Drop().position<0);
    expect(d.Aim(left,false,now+64ms) && d.Drop().pin && !d.Moving());
    expect(m.MoveDockItem(d.Slot(),d.Drop()));
    l=m.Dock();
    expect(m.PinnedCount()==1 && slot(l,0).index==2);
    expect(d.Begin(l,l,0,1,true,now));
    expect(d.Aim(center(l,slot(l,2)),true,now) && d.Drop()==DockDrop{2,false});
    expect(d.Tick(now+180ms) && !d.Moving());
    expect(m.MoveDockItem(0,d.Drop()) && m.pins.empty() && m.DockWindow(2)==2);
    expect(d.Begin(l,l,1,1,false,now));
    d.Aim(left,false,now);
    expect(d.Drop().position<0);
}
void pages() {
    Model m;
    std::vector<WindowItem> windows;
    for (int i=1;i<=30;++i) windows.push_back(window(i,std::to_wstring(i)));
    m.SetWindows(windows);
    for (int pinned=0;pinned<=30;++pinned) {
        if (pinned) expect(m.MoveDockItem(pinned-1,{pinned-1,true}));
        for (int width:{280,420,480,612,912,1920}) for (int page:{0,5,29}) {
            m.width=width;
            m.firstDock=page;
            const auto base=m.Dock();
            const int n=base.offset;
            DockReorder d;
            auto now=DockReorder::Time{};
            expect(d.Begin(base,base,n,pinned,true,now));
            for (int i:{1,int(base.buttons.size())-1,3,1}) {
                d.Aim(center(base,base.buttons.at(i)),true,now);
                expect(d.Drop().position>=0);
                now+=160ms;
                d.Tick(now);
                const auto& view=d.Preview();
                expect(view.bounds==base.bounds && view.viewport==base.viewport);
                expect(std::ranges::count(view.buttons,Action::DockGap,&Button::action)==1);
                int edge=0;
                for (const auto& b:view.buttons) {
                    expect(b.box.x>=edge && b.box.right()<=view.bounds.w);
                    edge=b.box.right();
                    if (b.icon.w) expect(b.icon.x>=b.box.x && b.icon.right()<=edge);
                }
            }
        }
    }
}
} // namespace
void TestDockReorder() {
    checkOrder();
    allDesktops();
    persist();
    pointers();
    pages();
}
