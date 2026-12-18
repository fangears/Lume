#include "src/TopPanels.h"
#include "src/SettingsView.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <limits>
#include <source_location>
#include <stdexcept>

namespace {
using namespace lume;
void verify(bool ok,std::source_location at=std::source_location::current()) {
    if (!ok) throw std::runtime_error("顶部面板测试失败，第 "+std::to_string(at.line())+" 行");
}
const Button& button(const Layout& l,Action action) {
    const auto it=std::ranges::find(l.buttons,action,&Button::action);
    verify(it!=l.buttons.end());
    return *it;
}
void validate(const Model& m,const Layout& l) {
    verify(l.bounds.x>=0 && l.bounds.y>=0 && l.bounds.right()<=m.width && l.bounds.bottom()<=m.height);
    for (const auto& b:l.buttons) {
        const auto r=b.box;
        verify(r.x>=0 && r.y>=0 && r.w>0 && r.h>0);
        verify(r.right()<=l.bounds.w && r.bottom()<=l.bounds.h);
        verify(l.Hit(r.x+r.w/2,r.y+r.h/2)==&b-l.buttons.data());
        for (const auto& other:l.buttons) {
            if (&b==&other) continue;
            const auto o=other.box;
            verify(r.right()<=o.x || o.right()<=r.x || r.bottom()<=o.y || o.bottom()<=r.y);
        }
    }
}

void batteryStatus() {
    auto read=[](BYTE percent,BYTE flags=0,BYTE source=AC_LINE_OFFLINE,BYTE saver=0) {
        SYSTEM_POWER_STATUS status{};
        status.BatteryLifePercent=percent;
        status.BatteryFlag=flags;
        status.ACLineStatus=source;
        status.SystemStatusFlag=saver;
        return BatteryState::From(status);
    };
    verify(!read(100,BATTERY_FLAG_NO_BATTERY,AC_LINE_ONLINE).Visible());
    verify(!read(255).Visible() && !read(101).Visible());
    verify(read(0,BATTERY_FLAG_CRITICAL)==BatteryState{0});
    verify(read(74,BATTERY_FLAG_UNKNOWN,AC_LINE_UNKNOWN)==BatteryState{74});
    verify(read(74,BATTERY_FLAG_HIGH,AC_LINE_ONLINE)==BatteryState{74,true});
    verify(read(7,BATTERY_FLAG_LOW|BATTERY_FLAG_CHARGING,AC_LINE_ONLINE)==BatteryState{7,true,true});
    verify(read(100,BATTERY_FLAG_CHARGING,AC_LINE_ONLINE)==BatteryState{100,true});
    verify(read(19,BATTERY_FLAG_CHARGING,AC_LINE_OFFLINE,1)==BatteryState{19,false,false,true});
    Model m;
    verify(m.BatteryTip().empty() && m.MenuBar().buttons.size()==5);
    m.battery=read(74,BATTERY_FLAG_HIGH,AC_LINE_ONLINE);
    verify(m.BatteryTip().find(L"未充电")!=std::wstring::npos);
    m.battery=read(100,0,AC_LINE_ONLINE);
    verify(m.BatteryTip().find(L"已充满")!=std::wstring::npos);
    m.battery=read(12,0,AC_LINE_OFFLINE,1);
    verify(m.BatteryTip().find(L"节能模式")!=std::wstring::npos);
    const auto bar=m.MenuBar();
    for (BYTE i=0;i<=100;++i) {
        m.battery=read(i,BATTERY_FLAG_CHARGING,AC_LINE_ONLINE);
        const auto next=m.MenuBar();
        const auto& power=button(next,Action::Battery);
        verify(power.tip.find(std::to_wstring(i)+L"%")!=std::wstring::npos);
        if (i<100) verify(power.tip.find(L"正在充电")!=std::wstring::npos);
        verify(std::ranges::equal(bar.buttons,next.buttons,{},&Button::box,&Button::box));
    }
    // 空间紧张时仍可访问所有托盘应用，增加宽度不会减少直接显示的图标。
    TrayItem item;
    item.icon=LoadIconW(nullptr,IDI_INFORMATION);
    for (int total:{0,1,2,12,40}) {
        m.trayItems.assign(total,item);
        int previous=0,lastPowerWidth=0;
        for (int w=181;w<=1350;++w) {
            m.width=w;
            auto l=m.MenuBar();
            l.bounds.y=0;
            validate(m,l);
            const auto power=button(l,Action::Battery).box;
            verify(power.w==76 || (power.w==36 && w<305));
            verify(power.w>=lastPowerWidth);
            lastPowerWidth=power.w;
            verify(power.right()==button(l,Action::Control).box.x);
            verify(button(l,Action::Clock).box.right()<=w);
            const int visible=l.count-l.maxOffset;
            verify(visible>=previous && visible==std::ranges::count(l.buttons,Action::Tray,&Button::action));
            previous=visible;
            verify(std::ranges::count(l.buttons,Action::TrayMore,&Button::action)==(visible<total));
            const auto more=m.TrayPanel();
            verify(visible+more.count==total);
            if (w>=281+24*total) verify(visible==total && power.w==76);
            const auto group=l.QuickSettingsGroup(int(&button(l,Action::Battery)-l.buttons.data()));
            if (w>=265) verify(group.x==button(l,Action::Network).box.x && group.right()==power.right());
            verify(!l.QuickSettingsGroup(-1).w && !l.QuickSettingsGroup(int(l.buttons.size())).w);
        }
    }
}
void bottomStatus() {
    Model m;
    m.showMenuBar=false;
    m.height=490;
    m.barHeight=0;
    verify(m.StatusAtDock() && m.HasStatus());
    std::vector<WindowItem> windows(17);
    for (int i=0;i<int(windows.size());++i) {
        auto& item=windows[i];
        item.handle=reinterpret_cast<HWND>(UINT_PTR(i+1));
        item.processId=1+i;
        item.appName=L"应用"+std::to_wstring(i);
        item.isMinimized=i%2==0;
        item.previewSize={1920,1080};
    }
    m.SetWindows(windows);
    auto& tray=m.trayItems.emplace_back();
    tray.icon=LoadIconW(nullptr,IDI_INFORMATION);
    tray.tooltip=L"托盘";
    m.status={Connection::Wireless,4,Bluetooth::On,71,false};
    for (bool battery:{false,true}) {
        m.battery=battery?BatteryState{73,true,true}:BatteryState{};
        for (int width=181;width<1800;++width) {
            m.width=width;
            const auto bar=m.MenuBar(),extra=m.TrayPanel();
            validate(m,bar);
            validate(m,extra);
            verify(extra.bounds.bottom()<bar.bounds.y);
            verify(button(extra,Action::Tray).tip==L"托盘");
            verify(button(extra,Action::Control).tip==L"控制中心");
            verify(bar.bounds.right()<=m.width && bar.bounds.x>m.DockWidth());
            verify(button(bar,Action::Clock).box.right()>=bar.bounds.w-10);
            for (int i=0;i<int(bar.buttons.size());++i) {
                const auto action=bar.buttons[i].action;
                const bool joined=action==Action::Network || action==Action::Volume || action==Action::Battery;
                const auto group=bar.QuickSettingsGroup(i);
                verify(bool(group.w)==(width>=720 && joined));
                if (group.w) verify(group.x==button(bar,Action::Network).box.x &&
                    group.right()==button(bar,battery?Action::Battery:Action::Volume).box.right());
            }
            for (int i=0;i<int(extra.buttons.size());++i) verify(!extra.QuickSettingsGroup(i).w);
            for (auto action:{Action::Bluetooth,Action::Volume,Action::Network,Action::Battery}) {
                const auto visible=std::ranges::count(bar.buttons,action,&Button::action);
                const auto hidden=std::ranges::count(extra.buttons,action,&Button::action);
                const bool needed=action!=Action::Battery || battery;
                verify(visible+hidden==int(needed));
                if (width>=452) verify(visible==int(needed));
                if (needed) verify(!button(visible?bar:extra,action).tip.empty());
            }
            verify(m.Control().bounds.bottom()<bar.bounds.y && CalendarPanel(m).bounds.bottom()<bar.bounds.y);
            const auto dock=m.Dock();
            verify(dock.bounds.x>=0 && dock.bounds.right()<=m.DockWidth() && dock.bounds.y==bar.bounds.y);
            for (const auto& b:dock.buttons)
                verify(b.box.w>0 && b.box.x>=0 && b.box.right()<=dock.bounds.w);
            m.dockZoom=200;
            const auto zoom=m.Dock(1.,double(dock.buttons.size()-1));
            verify(zoom.bounds.x>=0 && zoom.bounds.right()<=m.DockWidth());
        }
    }
    const auto right=m.MenuBar();
    m.trayItems.resize(60,m.trayItems.front());
    const auto more=m.TrayPanel(100);
    verify(m.MenuBar()==right && more.offset==more.maxOffset && more.count==61);
    m.status={Connection::Offline,-1,Bluetooth::Off,0,true};
    const auto offline=m.MenuBar();
    verify(button(offline,Action::Network).tip==L"未连接网络");
    verify(button(offline,Action::Bluetooth).tip==L"蓝牙已关闭");
    verify(button(offline,Action::Volume).tip.find(L"已静音")!=std::wstring::npos);
    verify(offline.bounds==right.bounds);
    m.hideTaskbar=false;
    verify(!m.StatusAtDock() && !m.HasStatus() && !m.MenuBar().bounds.w && m.DockWidth()==m.width);
    m.hideTaskbar=true;
    m.showDock=false;
    m.SetWindows(windows);
    verify(!m.HasStatus() && !m.MenuBar().bounds.w && m.minimized.empty());
    m.showDock=true;
    verify(m.Dock().count==17 && m.minimized.size()==9);
}

void preferences() {
    using Page=SettingsView::Page;
    using Opt=SettingsView::Option;
    Model m;
    SettingsView v;
    v.agent.command=SettingsAgent::HelpCommand(LR"(D:\我的应用\微光桌面\Lume.exe)");
    m.stageDisplays={{nullptr,4,L"主屏"},{nullptr,5,L"屏幕 2"}};
    verify(m.ToggleReserve(1));
    for (const bool enabled:{false,true}) {
        m.stageMode=m.showZones=m.hideTaskbar=enabled;
        for (auto page:{Page::Dock,Page::Stage,Page::Zones,Page::Mission,Page::Agent}) {
            v.page=page;
            for (int width:{480,609,610,761,762,824,1280}) for (int height:{370,480,540,589,610,900}) {
                v.Arrange(m,width,height);
                verify(v.groups.size()==2 && v.groups[0].area.bottom()<v.groups[1].area.y);
                verify(v.rows[static_cast<int>(page)].checked);
                if (page==Page::Agent) {
                    const auto& copy=v.rows[SettingsView::navCount];
                    verify(copy.enabled && copy.option==Opt::CopyAgentPrompt);
                    std::wstring command;
                    for (const auto& line:v.agentLines) command+=line;
                    verify(command==v.agent.command);
                }
                const auto& project=v.rows[SettingsView::pageCount];
                verify(project.option==Opt::Project && project.enabled && !project.checked);
                verify(project.area.y>v.rows[int(Page::Updates)].area.bottom() && project.area.bottom()==height-12);
                const POINT star{project.area.x+21,project.area.y+20};
                verify(v.Hit(star)==SettingsView::pageCount);
                verify(v.Hit({-1,0})==-1 && v.Hit({width,0})==-1 && v.Hit({width/2,height})==-1);
                if (height>=590 || (page==Page::Zones && height>=540)) verify(!v.limit && v.Scrollbar()==Box{});
                if (page==Page::Mission) {
                    verify(std::ranges::count(v.rows,Opt::MissionKey,&SettingsView::Row::option)==2);
                    verify(std::ranges::count(v.rows,Opt::MissionPinned,&SettingsView::Row::option)==1);
                    verify(std::ranges::count(v.rows,Opt::MissionGestures,&SettingsView::Row::option)==1);
                }
                if (page==Page::Dock) {
                    verify(std::ranges::count(v.rows,Opt::TabPreviews,&SettingsView::Row::option)==1);
                    verify(std::ranges::count(v.rows,Opt::DockBackground,&SettingsView::Row::option)==3);
                    verify(std::ranges::count(v.rows,Opt::DockZoom,&SettingsView::Row::option)==int(dockZoomLevels.size()));
                }
                if (page==Page::Zones) {
                    verify(v.hero.h>0 && v.hero.bottom()<v.groups.front().area.y);
                    verify(std::ranges::count(v.rows,Opt::Appearance,&SettingsView::Row::option)==3);
                    verify(std::ranges::count(v.rows,Opt::ZoneDensity,&SettingsView::Row::option)==3);
                }
                for (int i=0;i<static_cast<int>(v.rows.size());++i) {
                    const auto& row=v.rows[i];
                    const auto& area=row.area;
                    verify(area.x>=0 && area.right()<=width && area.w>0 && area.h>0);
                    if (row.option==Opt::Reserve) verify(row.checked==(row.index==0));
                    if (row.option==Opt::SystemBar) verify(row.enabled && row.checked==enabled && row.name==L"隐藏系统任务栏");
                    if (row.option==Opt::Position) verify(row.checked==(row.side==StageSide::Auto));
                    if (row.option==Opt::DockBackground || row.option==Opt::DockZoom) {
                        verify(row.checked==(row.index==(row.option==Opt::DockZoom?m.dockZoom:int(m.dockStyle))));
                        verify(area.x>=v.groups[1].area.x+80 && area.w>=50 && area.right()<=v.groups[1].area.right()-16);
                        if (v.rows[i-1].option==row.option) verify(v.rows[i-1].area.right()==area.x);
                    }
                    if (row.option==Opt::Appearance) {
                        verify(row.enabled && row.checked==(row.index==int(m.zoneStyle)) && area.w>=88);
                        verify(area.x-v.groups[0].area.x>=86 && area.right()<=v.groups[0].area.right()-16);
                        verify(row.index==0?area.y>v.rows[i-1].area.bottom():area.x==v.rows[i-1].area.right());
                    }
                    if (row.option==Opt::Reserve || row.option==Opt::StageMotion || row.option==Opt::Position ||
                        row.option==Opt::DesktopTap || row.option==Opt::Counts) verify(row.enabled==enabled);
                    if (!row.enabled) continue;
                    verify(v.Focus(i) && v.focus==i);
                    const int y=area.y-(i<SettingsView::navCount?0:v.scroll);
                    verify(y>=0 && y+area.h<=height);
                    verify(v.Hit({area.x+area.w/2,y+area.h/2})==i);
                    verify(v.Hit({area.right()-18,y+area.h/2})==i);
                    verify(v.Hit(star)==SettingsView::pageCount);
                }
            }
        }
    }
    // 关闭程序坞必须交还任务栏，保留之前的接管偏好并停用依赖程序坞的选项。
    m.showDock=false;
    v.Navigate(Page::Dock);
    v.Arrange(m,824,610);
    for (const auto& r:v.rows) {
        if (r.option==Opt::SystemBar) verify(!r.checked && !r.enabled && m.hideTaskbar);
        if (r.option==Opt::DockBackground) verify(r.enabled==m.showMenuBar);
        if (r.option==Opt::Magnify || r.option==Opt::DockZoom || r.option==Opt::TabPreviews)
            verify(!r.enabled && v.Hit({r.area.x+r.area.w/2,r.area.y+r.area.h/2})==-1);
    }
    m.showMenuBar=false;
    v.Arrange(m,824,610);
    for (const auto& r:v.rows) if (r.option==Opt::DockBackground) verify(!r.enabled);
    m.showMenuBar=true;
    m.showDock=true;
    // 系统未兑现已保存的预留时，分别提供重试和关闭，不能把失败画成成功的开关。
    v.page=Page::Stage;
    for (int width:{480,610,824}) for (auto state:{ReservationState::Checking,
             ReservationState::Unavailable,ReservationState::Collapsed}) {
        m.reservations={state,ReservationState::Unavailable};
        v.Arrange(m,width,370);
        v.Scroll(v.limit);
        const auto reserve=std::ranges::find(v.rows,Opt::Reserve,&SettingsView::Row::option);
        const auto retry=std::ranges::find(v.rows,Opt::RetryReserve,&SettingsView::Row::option);
        verify(reserve!=v.rows.end() && !reserve->index && m.ReserveStage(0) && !m.ReserveStage(1));
        verify(reserve->checked==(state==ReservationState::Collapsed));
        verify(reserve->enabled==(state!=ReservationState::Checking));
        const auto r=reserve->area;
        const int y=r.y+r.h/2-v.scroll;
        verify(v.Hit({r.x,y})==(reserve->enabled?reserve-v.rows.begin():-1));
        if (state==ReservationState::Unavailable) {
            verify(retry!=v.rows.end() && !retry->index && retry->area.right()==r.x);
            verify(v.Hit({r.x-1,y})==retry-v.rows.begin());
            verify(reserve->detail==L"系统未预留空间" && v.rows.back().enabled && !v.rows.back().checked);
        } else verify(retry==v.rows.end());
    }
    m.reservations.clear();
    // 选中样式不随缩放、滚动或外层配色改变。三段按钮共用边界，边缘点击只命中一项。
    v.page=Page::Zones;
    for (const auto style:{ZoneStyle::Light,ZoneStyle::Dark,ZoneStyle::Frosted}) {
        m.zoneStyle=style;
        for (const bool dark:{false,true}) {
            v.dark=dark;
            v.Arrange(m,480,370);
            v.Scroll(v.limit);
            int selected=0;
            for (int i=0;i<static_cast<int>(v.rows.size());++i) {
                const auto& row=v.rows[i];
                if (row.option!=Opt::Appearance) continue;
                if (row.checked) {++selected;verify(int(style)==row.index);}
                const auto r=row.area;
                const int y=r.y+r.h/2-v.scroll;
                verify(v.Hit({r.x,y})==i && v.Hit({r.right()-1,y})==i);
                verify(v.Hit({r.right(),y})!=i);
            }
            verify(selected==1);
        }
    }
    // 多屏列表可滚动；换屏或缩放时收紧偏移，禁用项目不响应输入。
    v.page=Page::Stage;
    for (int i=0;i<20;++i) m.stageDisplays.push_back({nullptr,static_cast<uint64_t>(i+6),L"显示器"});
    v.Arrange(m,480,370);
    verify(v.limit>0 && v.Scroll(5000) && v.scroll==v.limit);
    verify(v.Scrollbar().bottom()==v.height-4);
    verify(v.Hit({34,111})==0);
    for (int i=0;i<SettingsView::pageCount;++i) {
        const auto area=v.rows[i].area;
        verify(area.h>=30 && v.Hit({34,area.y+area.h/2})==i);
        verify(area.bottom()<v.rows[i+1].area.y && v.Hit({34,area.bottom()})==-1);
    }
    verify(v.Focus(static_cast<int>(v.rows.size())-1));
    m.stageDisplays.resize(2);
    m.stageMode=false;
    v.Arrange(m,824,610);
    verify(v.scroll==0 && v.focus==1);
    for (const auto& r:v.rows) if (!r.enabled)
        verify(v.Hit({r.area.x+18,r.area.y+14})==-1);
    verify(v.Focus(SettingsView::navCount+1) && v.focus==0);
}
void month(Model& m,WORD y,WORD mon,int firstMonday) {
    using namespace std::chrono;
    m.calendarDate={y,mon,0,1};
    const auto l=CalendarPanel(m);
    validate(m,l);
    verify(l.columns==7 && l.buttons.size()==46);
    for (auto a:{Action::MonthBack,Action::MonthNext,Action::Close,Action::Today}) button(l,a);
    const auto& first=button(l,Action::CalendarDay);
    verify(first.index==firstMonday);
    int n=0;
    sys_days previous{};
    for (const auto& b:l.buttons) {
        if (b.action!=Action::CalendarDay) continue;
        const auto d=year{b.index/10000}/(b.index/100%100)/(b.index%100);
        verify(d.ok() && weekday{sys_days{d}}.iso_encoding()==static_cast<unsigned>(n%7+1));
        if (n) verify(sys_days{d}-previous==days{1});
        verify(b.box.x==first.box.x+n%7*first.box.w && b.box.y==first.box.y+n/7*first.box.h);
        previous=sys_days{d};
        ++n;
    }
    verify(n==42);
}

// 仅在内存位图上绘制。检查边缘是否有渐变首尾回绕造成的硬切线。
void render(Model& m) {
    ULONG_PTR token{};
    Gdiplus::GdiplusStartupInput input;
    verify(Gdiplus::GdiplusStartup(&token,&input,nullptr)==Gdiplus::Ok);
    HDC dc=CreateCompatibleDC(nullptr);
    BITMAPINFO format{};
    m.calendarDate={2024,2,0,29};
    const auto l=CalendarPanel(m);
    const int size=l.bounds.w;
    constexpr int inset=13;
    const int width=2*size+inset;
    format.bmiHeader={sizeof(BITMAPINFOHEADER),width,-(size+inset),1,32,BI_RGB};
    void* bits{};
    HBITMAP bitmap=CreateDIBSection(dc,&format,DIB_RGB_COLORS,&bits,nullptr,0);
    verify(dc && bitmap && bits);
    auto old=SelectObject(dc,bitmap);
    bool smooth=true;
    {
        FontCache fonts;
        PaintTopPanel(dc,96,View::Calendar,m,l,{},fonts);
        SetViewportOrgEx(dc,size+inset,inset,nullptr);
        PaintTopPanel(dc,96,View::Calendar,m,l,{},fonts);
        GdiFlush();
        const auto pixels=static_cast<const DWORD*>(bits);
        for (int y:{8,size-9}) {
            for (int x=31;x<size-30;++x) {
                const int i=y*width+x;
                if (pixels[i]!=pixels[i+inset*width+size+inset]) smooth=false;
                for (int shift:{0,8,16}) {
                    const int a=(pixels[i-1]>>shift)&255,b=(pixels[i]>>shift)&255;
                    if (std::abs(a-b)>6 || b<12) smooth=false;
                }
            }
        }
    }
    SelectObject(dc,old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    Gdiplus::GdiplusShutdown(token);
    verify(smooth);
}
} // namespace

void TestTopPanels() {
    using namespace lume;
    batteryStatus();
    bottomStatus();
    preferences();
    Model m;
    m.stageMode=m.showZones=false;
    const auto l=ControlPanel(m);
    verify(l.buttons.size()==9);
    for (auto a:{Action::Close,Action::Settings,Action::Stage,Action::ZoneVisibility,Action::SystemBar,
                 Action::Rail,Action::Desktop,Action::Overview,Action::Exit}) button(l,a);
    verify(button(l,Action::Desktop).tip==L"显示桌面");
    m.desktopAction=DesktopAction::Restore;
    m.stageMode=true;
    m.systemHidden=true;
    m.showZones=true;
    const auto changed=ControlPanel(m);
    verify(button(changed,Action::Desktop).tip==L"还原窗口");
    for (auto a:{Action::Stage,Action::ZoneVisibility,Action::SystemBar}) {
        verify(button(l,a).tip!=button(changed,a).tip);
        verify(button(l,a).box==button(changed,a).box);
    }
    m.stageDisplays={{nullptr,23,L"主屏"},{nullptr,26,L"屏幕 2"}};
    const auto split=ControlPanel(m);
    verify(split.buttons.size()==10 && button(split,Action::Stage).box.right()==button(split,Action::StageDisplays).box.x);
    verify(button(split,Action::StageDisplays).box.right()==button(changed,Action::Stage).box.right());
    month(m,2024,1,20240101); // 月初恰好是周一
    month(m,2024,2,20240129);
    month(m,2026,12,20261130);
    month(m,2027,1,20261228);
    month(m,2021,8,20210726); // 需要第六行
    const auto leap=CalendarShift({2024,1,0,31},1);
    verify(leap.wYear==2024 && leap.wMonth==2 && leap.wDay==29 && leap.wDayOfWeek==4);
    verify(CalendarShift({1900,3,0,31},-1).wDay==28);
    verify(CalendarShift({2000,3,0,31},-1).wDay==29);
    const auto previous=CalendarShift({2024,1,0,1},-1);
    verify(previous.wYear==2023 && previous.wMonth==12 && previous.wDay==1);
    verify(CalendarShift({},0).wDay!=0);
    verify(CalendarShift(leap,std::numeric_limits<int>::min()).wYear==1);
    verify(CalendarShift(leap,std::numeric_limits<int>::max()).wYear==9999);
    render(m);
    for (int size:{256,317,352,400,1024}) {
        m.width=size;
        m.height=size-18;
        validate(m,ControlPanel(m));
        validate(m,CalendarPanel(m));
    }
}
