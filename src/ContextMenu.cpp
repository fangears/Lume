#include "ContextMenu.h"
#include <algorithm>

namespace lume::menu {
namespace {
void restoreCategories(const Model& m,std::vector<Entry>& rows) {
    if (!m.autoZones) return;
    Entry restore{Command::RestoreCategory,L"恢复自动分区"};
    for (int i=1;i<otherZone;++i) {
        const auto& zone=m.zones.at(i);
        if (zone.merged) restore.children.push_back({Command::RestoreCategory,zone.title,i});
    }
    if (!restore.children.empty()) rows.push_back(std::move(restore));
}

Entry orderMenu(const Zone& zone) {
    using enum Command;
    Entry options{SortBy,L"排序方式"};
    auto key=[&](ZoneSort type,const wchar_t* label) {
        options.children.push_back({SortBy,label,int(type),zone.order.key==type});
    };
    key(ZoneSort::Default,L"默认（类别和名称）");
    key(ZoneSort::Name,L"名称");
    key(ZoneSort::Type,L"文件类型");
    key(ZoneSort::Modified,L"修改时间");
    key(ZoneSort::Created,L"创建时间");
    key(ZoneSort::Size,L"文件大小");
    options.children.push_back({Separator});
    const bool time=zone.order.key==ZoneSort::Modified || zone.order.key==ZoneSort::Created;
    options.children.push_back({SortDirection,time?L"升序（最早在前）":L"升序",0,!zone.order.descending});
    options.children.push_back({SortDirection,time?L"降序（最新在前）":L"降序",1,zone.order.descending});
    return options;
}

std::vector<Entry> zoneMenu(const Model& m,const Zone& zone,int renaming) {
    using enum Command;
    std::vector<Entry> rows;
    rows.push_back({Add,L"新建分区…",0,false,m.zones.size()<64});
    if (zone.id!=otherZone || m.autoZones) rows.push_back({Rename,L"重命名分区…"});
    if (zone.id!=otherZone) {
        Entry remove{Remove,L"删除分区",0,false,renaming!=zone.id};
        if (zone.id<otherZone)
            remove.children.push_back({Remove,L"保留文件并归入「"+m.ZoneTitle(otherZone)+L"」"});
        else if (!zone.files.empty())
            remove.children.push_back({Remove,m.autoZones?L"保留文件并按类型归类":L"保留文件并移回「未分区」"});
        rows.push_back(std::move(remove));
    }
    restoreCategories(m,rows);
    rows.push_back({Separator});
    rows.push_back(orderMenu(zone));
    rows.push_back({Fold,zone.folded?L"展开分区":L"收起为叠放"});
    rows.push_back({Arrange,L"自动排列所有分区"});
    rows.push_back({Separator});
    Entry appearance{ZoneAppearance,L"所有分区外观"};
    auto style=[&](ZoneStyle value,const wchar_t* title) {
        appearance.children.push_back({ZoneAppearance,title,int(value),m.zoneStyle==value});
    };
    style(ZoneStyle::Frosted,L"毛玻璃");
    style(ZoneStyle::Light,L"普通浅色");
    style(ZoneStyle::Dark,L"普通深色");
    rows.push_back(std::move(appearance));
    Entry density{ZoneDensity,L"分区尺寸密度"};
    auto dense=[&](lume::ZoneDensity value,const wchar_t* title) {
        density.children.push_back({ZoneDensity,title,int(value),m.zoneDensity==value});
    };
    dense(lume::ZoneDensity::Auto,L"自动（推荐）");
    dense(lume::ZoneDensity::Standard,L"标准");
    dense(lume::ZoneDensity::Compact,L"紧凑");
    rows.push_back(std::move(density));
    rows.push_back({ZoneSettings,L"桌面分区设置…"});
    return rows;
}
}

std::vector<Entry> Build(const Model& m,const Selection& s) {
    using enum Command;
    std::vector<Entry> rows;
    auto add=[&](Command command,std::wstring label,int index=0,bool checked=false,bool enabled=true) {
        rows.push_back({command,std::move(label),index,checked,enabled});
    };
    auto line=[&]{if (!rows.empty()) rows.push_back({Separator});};
    const auto action=s.button.action;
    const auto index=s.button.index;
    if (s.view==View::Dock && action==Action::Mission) {
        add(MissionSettings,L"调度中心设置…");
        add(HideMission,L"从程序坞移除");
        return rows;
    }
    auto file=[&] {
        add(Open,L"打开");
        add(Reveal,L"在文件夹中显示");
    };
    auto reserve=[&] {
        if (s.view==View::Rail && s.screen>=0 && size_t(s.screen)<m.stageDisplays.size()) {
            const bool right=m.StageOnRight(s.screen);
            const auto preference=m.StagePosition(s.screen);
            const bool enabled=m.stageDisplays[s.screen].key!=0 && m.stageMode;
            Entry position{PositionMenu,L"本屏侧栏位置"};
            position.children={
                {PositionAuto,right?L"自动（当前在右侧）":L"自动（当前在左侧）",s.screen,preference==StageSide::Auto,enabled},
                {PositionLeft,L"左侧",s.screen,preference==StageSide::Left,enabled},
                {PositionRight,L"右侧",s.screen,preference==StageSide::Right,enabled}
            };
            rows.push_back(std::move(position));
            const auto state=m.Reservation(s.screen);
            const bool failed=state==ReservationState::Unavailable;
            add(ReserveScreen,failed?L"取消预留（未生效）":right?L"全屏时保留本屏右侧区域":L"全屏时保留本屏左侧区域",
                s.screen,!failed && m.ReserveStage(s.screen),enabled && state!=ReservationState::Checking);
            return;
        }
        Entry options{ReserveMenu,L"全屏时保留台前调度"};
        for (int i=0;i<static_cast<int>(m.stageDisplays.size());++i) {
            const auto& display=m.stageDisplays[i];
            if (!display.key || display.label.empty()) continue;
            const auto state=m.Reservation(i);
            const bool failed=state==ReservationState::Unavailable;
            options.children.push_back({ReserveScreen,failed?display.label+L" · 取消预留（未生效）":display.label,
                i,!failed && m.ReserveStage(i),m.stageMode && state!=ReservationState::Checking});
        }
        if (options.children.empty()) return;
        if (action==Action::StageDisplays) {
            add(ReserveMenu,std::move(options.label),0,false,false);
            line();
            for (auto& child:options.children) rows.push_back(std::move(child));
        } else rows.push_back(std::move(options));
    };
    auto stage=[&] {
        add(ToggleRail,s.railOpen?L"收起本屏预览":L"展开本屏预览",0,false,m.stageMode);
        add(ToggleStage,L"自动收起同屏其他应用",0,m.stageMode);
        reserve();
    };
    auto board=[&] {
        add(Add,L"新建分区…",0,false,m.zones.size()<64);
        restoreCategories(m,rows);
        Entry options{Locate,L"定位分区"};
        for (const auto& [id,z]:m.zones)
            if (id>=firstCustom || !z.files.empty()) options.children.push_back({Locate,m.ZoneTitle(id),id});
        if (!options.children.empty()) rows.push_back(std::move(options));
        add(Arrange,L"自动排列分区");
        add(FoldAll,L"全部叠放");
        add(UnfoldAll,L"全部展开");
        line();
        add(Stacks,L"在桌面常驻分区",0,m.showZones);
        add(OpenDesktop,L"打开桌面目录");
        add(ZoneSettings,L"桌面分区设置…");
    };
    // 每个入口只选择一个分支。应用、文件、分区菜单结束后不附加全局菜单。
    if (s.appMenu || (s.view==View::MenuBar && action==Action::Windows && index<0)) {
        add(Control,L"控制中心");
        add(Settings,L"设置…");
        add(Exit,L"退出微光并恢复系统桌面");
    } else if (s.view==View::MenuBar && action==Action::None) {
        if (m.StatusAtDock()) add(Control,L"控制中心");
        add(Settings,L"设置…");
        if (m.stageMode) reserve();
    } else if (s.view==View::Dock && action==Action::RestoreWindow) {
        const auto* item=m.DockItem(index);
        if (item) add(Window,L"还原 · "+(item->title.empty()?item->appName:item->title),index);
    } else if (action==Action::Switch || action==Action::Windows) {
        const bool dock=s.view==View::Dock;
        const auto* selected=m.DockItem(index);
        if (!selected || (!dock && size_t(index)>=m.windows.size())) return {};
        const auto& app=*selected;
        const int slot=s.button.dockSlot;
        if (dock && slot>=0 && m.DockWindow(slot)==index) {
            if (m.Pinned(slot)) add(Unpin,L"取消常驻",slot,true);
            else if (m.CanPin(slot)) add(Pin,L"常驻程序坞",slot);
            line();
        }
        if (dock) {
            for (int i:m.DockMembers(index)) {
                const auto& w=*m.DockItem(i);
                add(Window,w.title.empty()?w.appName:w.title,i,w.isActive);
            }
        } else for (int i=0;i<static_cast<int>(m.windows.size());++i) {
            const auto& w=m.windows[i];
            if ((s.view==View::Rail?SameStageCard(w,app):SameApp(w,app)) && m.OnScreen(w,app.monitor))
                add(Window,w.title.empty()?w.appName:w.title,i,w.isActive);
        }
        const bool minimize=!app.isMinimized && size_t(index)<m.windows.size();
        if (minimize || s.canGroup || !app.exePath.empty()) line();
        if (minimize) add(Minimize,L"最小化此窗口");
        if (s.canGroup) {
            if (s.together) add(Separate,L"从当前组合移出");
            else add(Group,L"加入当前组合");
        }
        if (!app.exePath.empty()) add(Reveal,L"在文件夹中显示");
        if (s.view==View::Rail && !m.stageDisplays.empty() && s.screen>=0) {line();reserve();}
    } else if (s.view==View::Zone) {
        const auto zone=m.zones.find(s.zone);
        if (zone==m.zones.end() || zone->second.merged) return {};
        if (action==Action::File) {
            if (index<0 || size_t(index)>=m.files.size()) return {};
            file();
            line();
            Entry options{ZoneTo,L"移入分区"};
            for (const auto& [id,z]:m.zones)
                if (!z.merged && (m.autoZones || id>=otherZone))
                    options.children.push_back({ZoneTo,m.ZoneTitle(id),id,id==s.zone,id!=s.zone});
            rows.push_back(std::move(options));
            if (m.autoZones) add(Automatic,L"按文件类型归类",0,!m.assigned.contains(m.files[index].path));
            line();
            // 内容排满时也有分区入口，保留文件自身的常用操作。
            rows.push_back({ZoneActions,L"所在分区",0,false,true,zoneMenu(m,zone->second,s.renaming)});
        } else rows=zoneMenu(m,zone->second,s.renaming);
    } else if (s.view==View::Board) {
        board();
    } else if (s.view==View::Downloads) {
        if (action==Action::RecentFile && index>=0 && size_t(index)<m.downloads.size()) file();
        else add(Downloads,L"打开下载文件夹");
    } else if (s.view==View::Calendar || action==Action::Clock) {
        if (s.view==View::Calendar) add(Today,L"回到今天");
        else add(Clock,L"打开日历");
        add(DateSettings,L"日期和时间设置");
    } else if (s.view==View::Rail) {
        stage();
    } else if (s.view==View::Control && (action==Action::Stage || action==Action::StageDisplays)) {
        reserve();
    } else if (s.view==View::Dock) {
        switch (action) {
        case Action::LaunchPin:
            if (m.Pinned(index)) {
                add(Unpin,L"取消常驻",index,true);
                line();
                add(Open,L"打开");
            }
            break;
        case Action::Directory:
            add(Personal,L"个人目录");
            add(OpenDesktop,L"桌面目录");
            add(Downloads,L"下载");
            add(Documents,L"文档");
            add(Pictures,L"图片");
            break;
        case Action::Downloads:
            add(Recent,L"最近下载");
            add(Downloads,L"打开下载文件夹");
            break;
        case Action::Trash: add(Trash,L"打开回收站");break;
        case Action::Start: add(Start,L"打开开始菜单");break;
        case Action::None:
            add(SystemBar,m.hideTaskbar?L"显示系统任务栏":L"隐藏系统任务栏");
            if (!m.showMenuBar) {
                add(Settings,L"设置…");
                add(Exit,L"退出微光并恢复系统桌面");
            }
            break;
        default: break;
        }
    } else if (s.view==View::Control && action==Action::SystemBar) {
        // 宽屏没有折叠箭头时仍可通过系统任务栏的右键菜单管理通知区。
        for (int i=0;i<static_cast<int>(m.trayItems.size());++i) {
            const auto& item=m.trayItems[i];
            if (!m.TrayIcon(i) && !item.tooltip.empty() && item.canInvoke) add(Background,item.tooltip,i);
        }
        line();
        if (s.canExpand) add(Overflow,L"显示隐藏的图标");
        add(RefreshTray,L"刷新后台图标");
        if (m.systemHidden) add(NativeTray,L"临时显示系统托盘");
        add(TaskbarSettings,L"系统托盘设置");
    } else if (TraySurface(s.view) && action==Action::Control) {
        add(Control,L"打开控制中心");
        add(QuickSettings,L"系统快速设置");
    } else if (TraySurface(s.view)) {
        if (action==Action::Battery && m.battery.Visible()) add(Open,L"电源和电池设置");
        if (action==Action::Bluetooth) add(Open,L"蓝牙和设备设置");
        if (action==Action::Network) add(Open,L"网络和互联网设置");
        if (action==Action::Volume) add(Open,L"声音设置");
    }
    return rows;
}
} // namespace lume::menu
