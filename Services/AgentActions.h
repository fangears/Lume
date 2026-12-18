#pragma once
#include <string_view>

namespace lume::agent {
// 命令行帮助与实际执行共用白名单。每个操作只接受声明的字段。
enum class Verb {
    Settings, Setup, ResetSettings, CloseSettings, Board, Locate, CloseBoard, ZonePage,
    Rail, RailPage, Retry, Mission, EndMission, Desktop, RevealDesktop,
    Activate, Minimize, Recover, Group, Separate, Close, CloseAll, EndTask,
    Launch, NewWindow, PrivateWindow, RevealApp, DockMove, LaunchPin, OpenPin, NewPin, PrivatePin, RevealPin, DockPage,
    WindowDocuments, WindowDocument, PinDocuments, PinDocument, Tabs, Tab,
    FileOpen, FileReveal, FileRename, Downloads, DownloadOpen, DownloadReveal,
    Tray, TrayPage, TrayExpand, TrayClick, TrayDouble, TrayContext, TrayRefresh, NativeTray,
    Calendar, CalendarDate, Control, HidePanels, System, CloseQuick,
    CheckUpdate, CancelUpdate, InstallUpdate, ReleaseNotes, Exit
};

struct Spec {
    Verb verb;
    const wchar_t* action;
    const wchar_t* description;
    const wchar_t* first=nullptr;
    const wchar_t* second=nullptr;
};
inline constexpr Spec actions[]{
    {Verb::Settings,L"settings.open",L"打开设置。页面为 dock、stage、zones、mission、agent 或 updates。",L"page"},
    {Verb::Setup,L"settings.setup",L"打开初始化向导。"},
    {Verb::ResetSettings,L"settings.reset",L"打开重置微光设置的本机确认框，scope 为 defaults（恢复默认开关与外观）或 all（完全初始化）。",L"scope"},
    {Verb::CloseSettings,L"settings.close",L"关闭设置窗口。"},
    {Verb::Board,L"zones.open",L"打开桌面分区管理。"},
    {Verb::Locate,L"zones.locate",L"展开并定位指定分区。",L"zone"},
    {Verb::CloseBoard,L"zones.close",L"收起分区管理。"},
    {Verb::ZonePage,L"zones.page",L"滚动可见分区。展开时 offset 是逻辑像素，折叠时为从 0 开始的文件序号，未选中时读到 null。",L"zone",L"offset"},
    {Verb::Rail,L"stage.rail",L"常驻或收起指定屏幕侧栏，index 从 1 开始，visible 为布尔值。",L"index",L"visible"},
    {Verb::RailPage,L"stage.page",L"滚动指定屏幕的侧栏，offset 从零开始。",L"index",L"offset"},
    {Verb::Retry,L"stage.retry",L"重试该屏幕的空间预留。",L"index"},
    {Verb::Mission,L"mission.show",L"打开调度中心，scope 为 all 或 current。",L"scope"},
    {Verb::EndMission,L"mission.close",L"退出调度中心。"},
    {Verb::Desktop,L"desktop.toggle",L"台前调度开启时收起窗口并显示侧栏。关闭时切换显示桌面或还原本次收起的窗口。"},
    {Verb::RevealDesktop,L"desktop.reveal",L"按控制中心当前动作执行。expected 必须与运行清单 desktopAction 一致，show 收起、restore 恢复本次收起、restoreAll 恢复全部、zones 打开分区管理。",L"expected"},
    {Verb::Activate,L"window.activate",L"激活或还原指定窗口。",L"window"},
    {Verb::Minimize,L"window.minimize",L"最小化当前桌面的指定窗口。",L"window"},
    {Verb::Recover,L"window.recover",L"将离屏窗口找回当前工作区。",L"window"},
    {Verb::Group,L"window.group",L"与同屏当前前台窗口一起显示。",L"window"},
    {Verb::Separate,L"window.separate",L"从台前调度的组合中分离。",L"window"},
    {Verb::Close,L"window.close",L"请求关闭指定窗口，保留应用自身的保存提示。",L"window"},
    {Verb::CloseAll,L"window.closeAll",L"请求关闭与所选窗口属于同一应用的窗口。",L"window"},
    {Verb::EndTask,L"window.endTask",L"打开结束任务确认框，仍需用户在本机确认。",L"window"},
    {Verb::Launch,L"window.launch",L"再次启动该窗口所属的应用。",L"window"},
    {Verb::NewWindow,L"window.new",L"用当前应用打开新窗口。",L"window"},
    {Verb::PrivateWindow,L"window.private",L"用受支持的浏览器打开隐私窗口。",L"window"},
    {Verb::RevealApp,L"window.reveal",L"显示应用所在文件夹。",L"window"},
    {Verb::WindowDocuments,L"window.documents",L"按需读取该应用的最近或常用文档。pending 为 true 时稍后重复本查询。",L"window"},
    {Verb::WindowDocument,L"window.document",L"用该应用打开最近一次 window.documents 返回的文档路径。",L"window",L"path"},
    {Verb::Tabs,L"window.tabs",L"按需读取该窗口的标签标题和标识。需要已开启程序坞和标签预览，pending 为 true 时稍后重复本查询。",L"window"},
    {Verb::Tab,L"window.tab",L"激活该窗口并切换到最近一次 window.tabs 返回的标签标识。",L"window",L"tab"},
    {Verb::DockMove,L"dock.move",L"调整临时应用的组内顺序，position 从零开始。常驻列表使用 pins 修改。",L"window",L"position"},
    {Verb::LaunchPin,L"dock.launch",L"激活或启动一个常驻应用，name 必须唯一。",L"name"},
    {Verb::OpenPin,L"dock.open",L"启动常驻应用，即使它已经打开。",L"name"},
    {Verb::NewPin,L"dock.new",L"使用支持新窗口的常驻应用打开新窗口。",L"name"},
    {Verb::PrivatePin,L"dock.private",L"使用常驻浏览器打开隐私窗口。",L"name"},
    {Verb::RevealPin,L"dock.reveal",L"显示常驻应用所在的文件夹。",L"name"},
    {Verb::PinDocuments,L"dock.documents",L"按需读取常驻应用的最近或常用文档。pending 为 true 时稍后重复本查询。",L"name"},
    {Verb::PinDocument,L"dock.document",L"用常驻应用打开最近一次 dock.documents 返回的文档路径。",L"name",L"path"},
    {Verb::DockPage,L"dock.page",L"滚动程序坞，offset 从零开始。",L"offset"},
    {Verb::FileOpen,L"file.open",L"打开桌面清单中的项目。",L"path"},
    {Verb::FileReveal,L"file.reveal",L"在文件夹中选中指定桌面项目。",L"path"},
    {Verb::FileRename,L"file.rename",L"真实改名，同目录且不覆盖。name 为完整新文件名，含扩展名。",L"path",L"name"},
    {Verb::Downloads,L"downloads.open",L"打开最近下载面板，然后读取运行状态。"},
    {Verb::DownloadOpen,L"downloads.launch",L"打开下载面板中的项目。",L"path"},
    {Verb::DownloadReveal,L"downloads.reveal",L"在文件夹中选中下载面板中的项目。",L"path"},
    {Verb::Tray,L"tray.open",L"打开托盘面板。"},
    {Verb::TrayPage,L"tray.page",L"按行滚动已打开的托盘，offset 为 0 至 trayMaxOffset 的整数。",L"offset"},
    {Verb::TrayExpand,L"tray.expand",L"展开系统隐藏的托盘图标，需要 trayCanExpand 为 true。"},
    {Verb::TrayClick,L"tray.click",L"单击托盘项目，tray 为托盘标识。",L"tray"},
    {Verb::TrayDouble,L"tray.doubleClick",L"双击托盘项目。",L"tray"},
    {Verb::TrayContext,L"tray.menu",L"请求应用的托盘菜单。",L"tray"},
    {Verb::TrayRefresh,L"tray.refresh",L"重新读取托盘。"},
    {Verb::NativeTray,L"tray.native",L"临时显示系统通知区域，需要微光已接管系统任务栏且不在全屏模式。"},
    {Verb::Calendar,L"calendar.open",L"打开日历并定位今天。"},
    {Verb::CalendarDate,L"calendar.select",L"选择日历日期，date 为八位整数，例如 20261217。",L"date"},
    {Verb::Control,L"control.open",L"打开控制中心。"},
    {Verb::HidePanels,L"panels.close",L"收起托盘、日历、下载和控制中心。"},
    {Verb::CloseQuick,L"quickSettings.close",L"收起系统快速设置。仅在运行清单 quickSettingsOpen 为 true 时使用。"},
    {Verb::System,L"system.open",L"打开系统入口。target 为 quickSettings（系统快速设置）、start、overview、trash、home、desktop、downloads、pictures、documents、network、bluetooth、volume、battery、date、taskbar 或 project。",L"target"},
    {Verb::CheckUpdate,L"update.check",L"检查新版本，会连接项目发布服务。"},
    {Verb::CancelUpdate,L"update.cancel",L"取消更新。"},
    {Verb::InstallUpdate,L"update.install",L"打开应用原有的更新确认流程，可能重启微光。"},
    {Verb::ReleaseNotes,L"update.notes",L"打开版本说明。"},
    {Verb::Exit,L"app.quit",L"正常退出并恢复系统桌面。"}
};
} // namespace lume::agent
