#include "ContextMenu.h"
#include <algorithm>

namespace lume::menu {
std::vector<Entry> Build(const Model& m,const Selection& s) {
    using enum Command;
    std::vector<Entry> rows;
    auto add=[&](Command command,std::wstring label,int index=0,bool checked=false,bool enabled=true) {
        rows.push_back({command,std::move(label),index,checked,enabled});
    };
    auto line=[&]{if (!rows.empty()) rows.push_back({Separator});};
    const auto action=s.button.action;
    const auto index=s.button.index;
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
            add(ReserveScreen,right?L"全屏时保留本屏右侧区域":L"全屏时保留本屏左侧区域",
                s.screen,m.ReserveStage(s.screen),enabled);
            return;
        }
        Entry options{ReserveMenu,L"全屏时保留台前调度"};
        for (int i=0;i<static_cast<int>(m.stageDisplays.size());++i) {
            const auto& display=m.stageDisplays[i];
            if (display.key && !display.label.empty())
                options.children.push_back({ReserveScreen,display.label,i,m.ReserveStage(i),m.stageMode});
        }
        if (options.children.empty()) return;
        if (action==Action::StageDisplays) {
            add(ReserveMenu,std::move(options.label),0,false,false);
            line();
            for (auto& child:options.children) rows.push_back(std::move(child));
        } else rows.push_back(std::move(options));
    };
    auto stage=[&] {
        add(ToggleRail,s.railOpen?L"收起本屏预览":L"展开本屏预览");
        add(ToggleStage,L"自动收起同屏其他应用",0,m.stageMode);
        reserve();
    };
    auto board=[&] {
        add(Add,L"新建分区…",0,false,m.zones.size()<64);
        Entry options{Locate,L"定位分区"};
        for (const auto& [id,z]:m.zones)
            if (id>=firstCustom || !z.files.empty()) options.children.push_back({Locate,z.title,id});
        if (!options.children.empty()) rows.push_back(std::move(options));
        add(Arrange,L"自动排列分区");
        add(FoldAll,L"全部叠放");
        add(UnfoldAll,L"全部展开");
        line();
        add(Stacks,L"在桌面常驻分区",0,m.showZones);
        add(OpenDesktop,L"打开桌面目录");
    };
    // 每个入口只选择一个分支。应用、文件、分区菜单结束后不附加全局菜单。
    if (s.appMenu || (s.view==View::MenuBar && action==Action::Windows && index<0)) {
        add(Control,L"控制中心");
        add(Settings,L"设置…");
        add(Exit,L"退出微光并恢复系统桌面");
    } else if (s.view==View::MenuBar && action==Action::None) {
        add(Settings,L"设置…");
        if (m.stageMode) reserve();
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
            if (SameApp(w,app) && m.OnScreen(w,app.monitor))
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
        if (zone==m.zones.end()) return {};
        if (action==Action::File) {
            if (index<0 || size_t(index)>=m.files.size()) return {};
            file();
            line();
            Entry options{ZoneTo,L"移入分区"};
            for (const auto& [id,z]:m.zones) options.children.push_back({ZoneTo,z.title,id,id==s.zone,id!=s.zone});
            rows.push_back(std::move(options));
            add(Automatic,L"按文件类型归类",0,!m.assigned.contains(m.files[index].path));
        } else {
            add(Fold,zone->second.folded?L"展开分区":L"收起为叠放");
            add(Rename,L"重命名分区");
            if (s.zone>=firstCustom) add(Remove,L"移除分区并按类型归类");
            line();
            Entry appearance{ZoneAppearance,L"所有分区外观"};
            auto style=[&](ZoneStyle value,const wchar_t* title) {
                appearance.children.push_back({ZoneAppearance,title,static_cast<int>(value),m.zoneStyle==value});
            };
            style(ZoneStyle::Frosted,L"毛玻璃");
            style(ZoneStyle::Light,L"普通浅色");
            style(ZoneStyle::Dark,L"普通深色");
            rows.push_back(std::move(appearance));
        }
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
    } else if (s.view==View::MenuBar && action==Action::Control) {
        add(Control,L"打开控制中心");
    }
    return rows;
}
} // namespace lume::menu
