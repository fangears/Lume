#include "src/ContextMenu.h"
#include "src/TaskMenu.h"
#include <algorithm>
#include <objidl.h>
#include <gdiplus.h>
#include <set>
#include <stdexcept>
#include <source_location>

namespace {
using namespace lume;
using C=menu::Command;
void expectMenu(bool yes,std::source_location line=std::source_location::current()) {
    if (!yes) throw std::runtime_error("上下文菜单或顶栏测试失败，第 "+std::to_string(line.line())+" 行");
}
void valid(const std::vector<menu::Entry>& popup) {
    std::set<std::pair<C,int>> seen;
    bool gap=true;
    for (auto& e:popup) {
        if (e.command==C::Separator) {expectMenu(!gap);gap=true;continue;}
        expectMenu(!e.label.empty() && seen.emplace(e.command,e.index).second);
        if (!e.children.empty()) valid(e.children);
        gap=false;
    }
    expectMenu(!gap || popup.empty());
}
}
void testTaskMenus() {
    Model m;
    WindowItem a,b;
    a.appName=L"Chrome";
    a.exePath=L"C:\\Apps\\chrome.exe";
    a.handle=reinterpret_cast<HWND>(UINT_PTR{1});
    a.processId=101;
    a.title=L"文档 & 资料";
    b=a;
    b.handle=reinterpret_cast<HWND>(UINT_PTR{2});
    b.processId=102;
    m.SetWindows({a,b});
    const auto dock=m.Dock();
    const auto button=std::ranges::find(dock.buttons,0,&Button::dockSlot);
    expectMenu(button!=dock.buttons.end());
    auto item=menu::TaskItem(m,*button);
    auto rows=menu::TaskRows(m,*button,item);
    auto has=[&](C command){return std::ranges::count(rows,command,&menu::Entry::command);};
    expectMenu(has(C::NewWindow) && has(C::PrivateWindow) && has(C::Pin) && has(C::Launch));
    expectMenu(has(C::Window)==2 && has(C::CloseWindow) && has(C::CloseAll) && has(C::EndTask));
    expectMenu(has(C::Minimize) && has(C::Reveal) && !has(C::NativeTray));
    m.systemHidden=true;
    rows=menu::TaskRows(m,*button,item);
    expectMenu(has(C::NativeTray));
    const std::vector<TaskbarDocument> documents{{L"标题（甲）.txt",L"C:\\Demo\\甲.txt",false},
        {L"常用文件.pdf",L"C:\\Demo\\乙.pdf",true},{L"旧记录",{},false}};
    rows=menu::TaskRows(m,*button,item,documents);
    expectMenu(has(C::Document)==2 && rows.front().label==L"最近使用" && rows[1].index==0);
    const auto common=std::ranges::find(rows,L"常用",&menu::Entry::label);
    expectMenu(common!=rows.end() && (common+1)->command==C::Document && (common+1)->index==1);
    expectMenu(!DockTarget::From(a).OpenDocument(nullptr,L"C:\\Demo\\无效.lnk"));
    auto target=DockTarget::From(a);
    expectMenu(!wcscmp(target.Argument(DockTask::PrivateWindow),L"--incognito"));
    target.path=L"C:\\Apps\\msedge.exe";
    expectMenu(!wcscmp(target.Argument(DockTask::PrivateWindow),L"-inprivate"));
    target.path=L"C:\\Apps\\firefox.exe";
    expectMenu(!wcscmp(target.Argument(DockTask::PrivateWindow),L"-private-window"));
    target.path=L"C:\\Apps\\Other.exe";
    expectMenu(!target.Argument(DockTask::PrivateWindow) && !target.Argument(DockTask::NewWindow));
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    expectMenu(Gdiplus::GdiplusStartup(&token,&input,nullptr)==Gdiplus::Ok);
    FontCache fonts;
    std::vector<const menu::Entry*> commands{nullptr};
    for (const auto& row:rows) {
        expectMenu(row.enabled==(row.command!=C::Separator && row.command!=C::Heading));
        commands.push_back(&row);
    }
    for (int dpi:{96,120,144,192}) for (bool dark:{false,true}) {
        menu::TaskStyle style{dpi,dark,LoadIconW(nullptr,IDI_INFORMATION),fonts,commands};
        for (UINT i=1;i<commands.size();++i) {
            MEASUREITEMSTRUCT measure{ODT_MENU,0,i};
            expectMenu(style.Measure(measure) && measure.itemWidth==unsigned(MulDiv(278,dpi,96)));
            HDC screen=GetDC(nullptr);
            HDC dc=CreateCompatibleDC(screen);
            HBITMAP image=CreateCompatibleBitmap(screen,measure.itemWidth,measure.itemHeight);
            ReleaseDC(nullptr,screen);
            const auto old=SelectObject(dc,image);
            DRAWITEMSTRUCT draw{ODT_MENU,0,i,ODA_DRAWENTIRE,ODS_SELECTED,nullptr,dc,
                                {0,0,LONG(measure.itemWidth),LONG(measure.itemHeight)}};
            expectMenu(style.Draw(draw));
            expectMenu(GetPixel(dc,0,0)==style.Background());
            if (commands[i]->enabled) expectMenu(GetPixel(dc,measure.itemWidth-20,measure.itemHeight/2)!=style.Background());
            SelectObject(dc,old);
            DeleteObject(image);
            DeleteDC(dc);
        }
    }
    Gdiplus::GdiplusShutdown(token);
    expectMenu(m.MoveDockItem(0,{0,true}));
    m.SetWindows({});
    const auto inactive=m.Dock();
    const auto pin=std::ranges::find(inactive.buttons,Action::LaunchPin,&Button::action);
    expectMenu(pin!=inactive.buttons.end());
    rows=menu::TaskRows(m,*pin,menu::TaskItem(m,*pin));
    expectMenu(has(C::Unpin) && has(C::PrivateWindow) && !has(C::EndTask) && !has(C::CloseWindow));
    item.exePath=L"C:\\Windows\\explorer.exe";
    rows=menu::TaskRows(m,*button,item);
    expectMenu(!has(C::EndTask) && !has(C::PrivateWindow));
    const Button directory{{},Action::Directory};
    rows=menu::TaskRows(m,directory,menu::TaskItem(m,directory));
    expectMenu(has(C::Personal) && has(C::OpenDesktop) && has(C::Pictures) && !has(C::Pin) && !has(C::EndTask));
    Model tiles;
    a.isMinimized=true;
    tiles.SetWindows({a});
    const auto layout=tiles.Dock();
    const auto tile=std::ranges::find(layout.buttons,Action::RestoreWindow,&Button::action);
    expectMenu(tile!=layout.buttons.end() && tile->dockSlot<0);
    rows=menu::TaskRows(tiles,*tile,menu::TaskItem(tiles,*tile));
    expectMenu(has(C::Pin) && !has(C::Minimize) && !has(C::Unpin));
    expectMenu(tiles.PinWindow(a) && tiles.PinnedCount()==1 && !tiles.PinWindow(a));
    rows=menu::TaskRows(tiles,*tile,menu::TaskItem(tiles,*tile));
    expectMenu(!has(C::Pin) && has(C::Unpin) && tiles.minimized.empty() && tiles.DockWindow(0)==0);
    a.exePath=L"C:\\Windows\\cmd.exe";
    rows=menu::TaskRows(tiles,*tile,a,documents);
    expectMenu(!has(C::Document) && !DockTarget::From(a).CanOpenDocuments());
}
void TestContextMenus() {
    testTaskMenus();
    Model model;
    model.autoZones=true;
    const auto primary=reinterpret_cast<HMONITOR>(UINT_PTR{1}),side=reinterpret_cast<HMONITOR>(UINT_PTR{2});
    model.displays={primary,side};
    auto mock=[&](UINT_PTR n,std::wstring name,HMONITOR monitor) {
        return WindowItem{reinterpret_cast<HWND>(n),static_cast<DWORD>(n),L"文档",name,name,nullptr,false,false,monitor};
    };
    auto lead=mock(1,L"甲",primary);
    lead.isActive=true;
    model.SetWindows({lead,mock(2,L"甲",primary),mock(3,L"甲",side),mock(4,L"乙",primary)});
    expectMenu(!model.ApplicationsChanged({mock(1,L"甲",side),mock(4,L"乙",primary)}));
    expectMenu(!model.ApplicationsChanged({mock(4,L"乙",primary),mock(5,L"甲",side),lead}));
    expectMenu(model.ApplicationsChanged({lead}));
    expectMenu(model.ApplicationsChanged({lead,mock(4,L"乙",primary),mock(5,L"丙",primary)}));
    model.files.push_back({L"资料",L"资料",L"文件夹",{}});
    model.downloads=model.files;
    model.Classify();
    model.systemHidden=true;
    for (int i=0;i<12;++i) {
        TrayItem item;
        item.icon=reinterpret_cast<HICON>(UINT_PTR{7});
        item.tooltip=L"后台应用";
        item.canInvoke=true;
        item.id=i+1;
        item.overflow=i==10;
        if (i==10) item.canInvoke=false;
        if (i==2) {item.canInvoke=false;item.exePath=L"甲";}
        model.trayItems.push_back(std::move(item));
    }
    int previous=0;
    for (int width=181;width<=2560;++width) {
        model.width=width;
        auto bar=model.MenuBar();
        expectMenu(bar.buttons.front().action==Action::Windows && bar.buttons.front().index==0);
        int edge=0,trays=0;
        for (auto& b:bar.buttons) {
            expectMenu(b.action==Action::TrayMore || b.action==Action::Control || b.action==Action::Clock ||
                       b.action==Action::Tray || b.action==Action::Windows ||
                       b.action==Action::Network || b.action==Action::Volume);
            expectMenu(b.box.x>=edge && b.box.right()<=width);
            edge=b.box.right();
            if (b.action==Action::Tray) {
                expectMenu(model.TrayIcon(b.index)!=nullptr);
                ++trays;
            }
        }
        const int capacity=std::max(1,(width-8-60-36-53)/24-2);
        expectMenu(trays==(capacity>=12?12:capacity-1));
        expectMenu(trays>=previous && bar.count==12 && bar.maxOffset==12-trays);
        previous=trays;
        expectMenu(std::ranges::count(bar.buttons,Action::TrayMore,&Button::action)==(capacity<12?1:0));
        const auto panel=model.TrayPanel();
        expectMenu(panel.count==bar.maxOffset && panel.bounds.right()<=width);
        std::set<int> slots;
        for (const auto& b:bar.buttons) if (b.action==Action::Tray) slots.insert(b.index);
        for (const auto& b:panel.buttons) {
            expectMenu(b.action==Action::Tray && slots.insert(b.index).second);
            expectMenu(b.box.x>=0 && b.box.right()<=panel.bounds.w && b.box.bottom()<=panel.bounds.h);
        }
        expectMenu(slots.size()==12);
    }
    // 窄屏暂时折叠，恢复宽度后自动归位。图标缺失时不为首字图占位。
    model.trayItems[1].icon=nullptr;
    model.trayItems[2].icon=nullptr;
    model.windows[0].icon=reinterpret_cast<HICON>(UINT_PTR{21});
    expectMenu(!model.TrayIcon(1) && model.TrayIcon(2)==model.windows[0].icon);
    model.windows[0].genericIcon=true;
    expectMenu(!model.TrayIcon(2));
    model.windows[0].genericIcon=false;
    expectMenu(model.MenuBar().count==11 && !model.TrayIcon(-1));
    model.trayItems[1].icon=model.trayItems[0].icon;
    {
        auto many=model;
        many.trayItems.resize(112,model.trayItems.front());
        many.width=3440;
        expectMenu(std::ranges::count(many.MenuBar().buttons,Action::Tray,&Button::action)==112);
        many.width=260;
        many.height=144;
        const auto first=many.TrayPanel(-10),last=many.TrayPanel(1000);
        expectMenu(first.offset==0 && last.offset==first.maxOffset && last.offset>0);
        expectMenu(first.buttons.size()==18 && last.buttons.back().index==10);
        many.trayItems.clear();
        expectMenu(many.MenuBar().buttons.size()==5);
    }
    expectMenu(model.TrayWindow(2)==0 && model.TrayWindow(-1)==-1 && model.TrayWindow(3)==-1);
    auto check=[&](View view,Action action,int index,int zone,std::initializer_list<C> want) {
        menu::Selection q{view,{{},action,index},zone};
        auto rows=menu::Build(model,q);
        valid(rows);
        std::vector<C> actual;
        for (const auto& e:rows) if (e.command!=C::Separator) actual.push_back(e.command);
        expectMenu(std::ranges::equal(actual,want));
    };
    check(View::Dock,Action::Switch,0,0,{C::Window,C::Window,C::Window,C::Minimize,C::Reveal});
    check(View::Rail,Action::Switch,3,0,{C::Window,C::Minimize,C::Reveal});
    check(View::Rail,Action::Switch,1,0,{C::Window,C::Minimize,C::Reveal});
    model.windows[1].snapGroup=model.windows[3].snapGroup=24;
    check(View::Rail,Action::Switch,1,0,{C::Window,C::Window,C::Minimize,C::Reveal});
    model.windows[1].snapGroup=model.windows[3].snapGroup=0;
    check(View::MenuBar,Action::Windows,0,0,{C::Window,C::Window,C::Minimize,C::Reveal});
    check(View::MenuBar,Action::Clock,0,0,{C::Clock,C::DateSettings});
    check(View::MenuBar,Action::Battery,0,0,{});
    model.battery={74,true};
    check(View::MenuBar,Action::Battery,0,0,{C::Open});
    model.battery={};
    check(View::Calendar,Action::CalendarDay,20261213,0,{C::Today,C::DateSettings});
    check(View::MenuBar,Action::None,0,0,{C::Settings});
    check(View::MenuBar,Action::Control,0,0,{C::Control,C::QuickSettings});
    check(View::TrayPanel,Action::None,0,0,{});
    check(View::MenuBar,Action::Tray,1,0,{});
    check(View::MenuBar,Action::Tray,2,0,{});
    check(View::MenuBar,Action::Tray,-1,0,{});
    {
        model.width=373;
        const auto items=menu::Build(model,{View::MenuBar,{{},Action::TrayMore},0,false,false,false,false,true});
        valid(items);
        expectMenu(items.empty());
        std::vector<int> extra;
        for (const auto& e:model.TrayPanel().buttons) extra.push_back(e.index);
        expectMenu(extra==std::vector<int>{6,7,8,9,11,10});
        model.width=2560;
    }
    check(View::Control,Action::SystemBar,0,0,{C::RefreshTray,C::NativeTray,C::TaskbarSettings});
    check(View::Rail,Action::None,0,0,{C::ToggleRail,C::ToggleStage});
    model.stageMode=false;
    model.stageDisplays={{primary,23,L"主屏"},{side,25,L"屏幕 2"}};
    check(View::MenuBar,Action::None,0,0,{C::Settings});
    model.stageMode=true;
    expectMenu(model.ToggleReserve(1));
    check(View::MenuBar,Action::None,0,0,{C::Settings,C::ReserveMenu});
    check(View::MenuBar,Action::Windows,0,0,{C::Window,C::Window,C::Minimize,C::Reveal});
    check(View::MenuBar,Action::Clock,0,0,{C::Clock,C::DateSettings});
    check(View::MenuBar,Action::Control,0,0,{C::Control,C::QuickSettings});
    check(View::MenuBar,Action::Tray,1,0,{});
    const auto direct=menu::Build(model,{View::Control,{{},Action::StageDisplays}});
    valid(direct);
    expectMenu(direct.size()==4 && direct[0].command==C::ReserveMenu && !direct[0].enabled &&
        direct[2].checked && !direct[3].checked && direct[3].index==1 && direct[3].command==C::ReserveScreen);
    for (const auto source:{View::Control,View::MenuBar}) {
        const auto action=source==View::Control?Action::Stage:Action::None;
        auto rows=menu::Build(model,{source,{{},action}});
        valid(rows);
        if (source==View::MenuBar) expectMenu(rows.front().label==L"设置…" && rows.front().enabled);
        const auto& row=rows.back();
        expectMenu(row.command==C::ReserveMenu && row.children.size()==2);
        expectMenu(row.label==L"全屏时保留台前调度" && row.children[0].label==L"主屏" && row.children[1].label==L"屏幕 2");
        expectMenu(row.children[0].checked && !row.children[1].checked);
        expectMenu(row.children[1].command==C::ReserveScreen && row.children[1].index==1);
    }
    menu::Selection local{View::Rail,{{},Action::Switch,3}};
    local.screen=1;
    auto options=menu::Build(model,local);
    valid(options);
    expectMenu(options.back().command==C::ReserveScreen && options.back().index==1 && !options.back().checked);
    const auto& placement=options.at(options.size()-2);
    expectMenu(placement.command==C::PositionMenu && placement.children.size()==3);
    expectMenu(placement.children[0].command==C::PositionAuto && placement.children[0].checked);
    expectMenu(placement.children[1].command==C::PositionLeft && !placement.children[1].checked);
    expectMenu(placement.children[2].command==C::PositionRight && !placement.children[2].checked);
    for (const auto& child:placement.children) expectMenu(child.index==1 && child.enabled);
    expectMenu(model.SetStagePosition(1,StageSide::Right));
    const auto other=menu::Build(model,local);
    expectMenu(other.at(other.size()-2).children[2].checked && other.back().label.find(L"右侧")!=std::wstring::npos);
    model.reservations={ReservationState::Unavailable};
    const auto unavailable=menu::Build(model,{View::Control,{{},Action::StageDisplays}});
    expectMenu(unavailable[2].enabled && !unavailable[2].checked && unavailable[2].label.find(L"未生效")!=std::wstring::npos);
    expectMenu(!unavailable[3].checked && unavailable[3].label==L"屏幕 2");
    local.screen=0;
    const auto failed=menu::Build(model,local);
    expectMenu(failed.back().enabled && !failed.back().checked && failed.back().label.find(L"未生效")!=std::wstring::npos);
    model.reservations.clear();
    model.stageDisplays.clear();
    check(View::MenuBar,Action::None,0,0,{C::Settings});
    check(View::Downloads,Action::RecentFile,0,0,{C::Open,C::Reveal});
    check(View::Dock,Action::Downloads,0,0,{C::Recent,C::Downloads});
    check(View::Dock,Action::Trash,0,0,{C::Trash});
    check(View::Dock,Action::Rail,0,0,{});
    for (auto hit:{Action::Move,Action::None,Action::Resize,Action::Menu,Action::Fold})
        check(View::Zone,hit,0,1,{C::Add,C::Rename,C::Remove,C::SortBy,C::Fold,C::Arrange,C::ZoneAppearance,C::ZoneDensity,C::ZoneSettings});
    for (const auto style:{ZoneStyle::Frosted,ZoneStyle::Light,ZoneStyle::Dark}) {
        model.zoneStyle=style;
        const auto rows=menu::Build(model,{View::Zone,{{},Action::Menu},1});
        valid(rows);
        const auto& choices=std::ranges::find(rows,C::ZoneAppearance,&menu::Entry::command)->children;
        expectMenu(choices.size()==3 && std::ranges::count(choices,true,&menu::Entry::checked)==1);
        for (int i=0;i<3;++i)
            expectMenu(choices[i].command==C::ZoneAppearance && choices[i].index==i &&
                       choices[i].checked==(i==static_cast<int>(style)) && choices[i].enabled);
    }
    for (const auto density:{ZoneDensity::Auto,ZoneDensity::Standard,ZoneDensity::Compact}) {
        model.zoneDensity=density;
        const auto rows=menu::Build(model,{View::Zone,{{},Action::Menu},1});
        valid(rows);
        const auto& choices=std::ranges::find(rows,C::ZoneDensity,&menu::Entry::command)->children;
        expectMenu(choices.size()==3 && std::ranges::count(choices,true,&menu::Entry::checked)==1);
        for (int i=0;i<3;++i)
            expectMenu(choices[i].command==C::ZoneDensity && choices[i].index==i &&
                       choices[i].checked==(i==static_cast<int>(density)) && choices[i].enabled);
    }
    check(View::Zone,Action::File,0,1,{C::Open,C::Reveal,C::ZoneTo,C::Automatic,C::ZoneActions});
    check(View::Board,Action::Menu,0,0,{C::Add,C::Locate,C::Arrange,C::FoldAll,C::UnfoldAll,C::Stacks,C::OpenDesktop,C::ZoneSettings});
    {
        const int id=model.AddZone(L"自定义");
        check(View::Zone,Action::None,0,id,{C::Add,C::Rename,C::Remove,C::SortBy,C::Fold,C::Arrange,C::ZoneAppearance,C::ZoneDensity,C::ZoneSettings});
        expectMenu(model.Assign(model.files[0].path,id));
        menu::Selection query{View::Zone,{{},Action::File,0},id};
        for (const auto type:{ZoneSort::Default,ZoneSort::Name,ZoneSort::Type,ZoneSort::Modified,ZoneSort::Created,ZoneSort::Size}) {
            for (bool descending:{false,true}) {
                model.SetZoneOrder(id,{type,descending});
                const auto rows=menu::Build(model,query);
                valid(rows);
                const auto& group=rows.back().children;
                expectMenu(group.front().command==C::Add && group.back().command==C::ZoneSettings);
                auto it=std::ranges::find(group,C::SortBy,&menu::Entry::command);
                expectMenu(it!=group.end() && it->children.size()==9);
                for (const auto& opt:it->children) {
                    if (opt.command==C::SortBy) expectMenu(opt.checked==(opt.index==int(type)));
                    if (opt.command==C::SortDirection) expectMenu(opt.checked==(opt.index==int(descending)));
                }
                expectMenu(std::ranges::count(it->children,true,&menu::Entry::checked)==2);
            }
        }
        query.renaming=id;
        query.button.action=Action::Menu;
        const auto whileEditing=menu::Build(model,query);
        expectMenu(!std::ranges::find(whileEditing,C::Remove,&menu::Entry::command)->enabled);
        expectMenu(menu::Build(model,{View::Zone,{},-1}).empty());
        auto full=model;
        while (full.zones.size()<64) expectMenu(full.AddZone(L"占位")!=0);
        expectMenu(!menu::Build(full,query).front().enabled && !menu::Build(full,{View::Board}).front().enabled);
    }
    menu::Selection rail{View::Rail,{{},Action::Switch,3}};
    rail.canGroup=true;
    for (auto grouped:{false,true}) {
        rail.together=grouped;
        auto rows=menu::Build(model,rail);
        valid(rows);
        expectMenu(std::ranges::count(rows,grouped?C::Separate:C::Group,&menu::Entry::command)==1);
        expectMenu(std::ranges::count(rows,grouped?C::Group:C::Separate,&menu::Entry::command)==0);
    }
    model.overlay=true;
    expectMenu(model.MenuBar().buttons.front().index==-1);
    model.SetWindows({});
    model.overlay=false;
    expectMenu(model.MenuBar().buttons.front().index==-1);
    check(View::MenuBar,Action::Windows,-1,0,{C::Control,C::Settings,C::Exit});
}
