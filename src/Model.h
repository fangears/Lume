#pragma once
#include "Services/Battery.h"
#include "Services/SystemStatus.h"
#include "MissionKey.h"
#include "Services/DesktopService.h"
#include "Services/DockTarget.h"
#include "Services/WindowService.h"
#include "Services/StageManager.h"
#include "Services/StageSpace.h"
#include "Services/TrayService.h"
#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <set>
#include <string_view>

namespace lume {

constexpr std::array<std::wstring_view, 6> categories{
    L"全部", L"文件夹", L"应用", L"文档", L"图片", L"其他"
};
inline constexpr int firstCustom=static_cast<int>(categories.size());
inline constexpr int otherZone=firstCustom-1;
inline constexpr int zoneGap=14;
inline constexpr int batteryFullWidth=76;

enum class View { Board, Zone, Dock, Rail, MenuBar, Control, Calendar, Downloads, TrayPanel, DockEdge };
constexpr bool TraySurface(View view) {return view==View::MenuBar || view==View::TrayPanel;}
enum class Action { None, File, Directory, Downloads, Rail, Close, Switch, LaunchPin, DockGap, RestoreWindow,
                    Previous, Next, Menu, NewZone, Arrange, Fold, Move, Resize,
                    Start, Clock, Desktop, Trash, Windows, Control, Settings, Stage, StageDisplays, SystemBar, ZoneVisibility,
                    Overview, Mission, ShowDesktop, Exit, RecentFile, DownloadsFolder, CalendarDay, MonthBack, MonthNext, Today,
                    Tray, TrayMore, Battery, Bluetooth, Network, Volume };

struct Box {
    int x{}, y{}, w{}, h{};
    int right() const { return x+w; }
    int bottom() const { return y+h; }
    bool contains(int px, int py) const { return px >= x && px < right() && py >= y && py < bottom(); }
    bool operator==(const Box&) const = default;
    RECT pixels(int dpi) const {
        return {MulDiv(x,dpi,96), MulDiv(y,dpi,96), MulDiv(right(),dpi,96), MulDiv(bottom(),dpi,96)};
    }
};

// 绘制与命中共用同一个圆，不将描边、阴影或相邻空白计入点击区。
struct PreviewAlert {
    double x,y,radius;
    static PreviewAlert At(Box frame,double scale=1.);
    bool Contains(int px,int py) const;
};

struct Button {
    Box box;
    Action action{};
    int index{};
    std::wstring tip;
    Box icon{}; // 程序坞实际绘制的图标，和可点击范围分开。
    // 以 1/64 逻辑像素表示相对整数矩形的误差，保证高缩放下也能连续运动。
    struct Residual {
        short x{},y{},size{};
        bool operator==(const Residual&) const=default;
    } fine;
    int dockSlot{-1}; // 只对可排序的应用有效，左侧常驻项目排在临时应用之前。
    bool alert{},bouncing{};
    short bounce64{}; // 向上位移，单位为 1/64 逻辑像素。
    int bounceExtension{}; // 命中框顶部仅由跳跃露出的部分，只有图标本身接收输入。
    bool operator==(const Button&) const = default;
};

Box PreviewArea(Box card,bool right=false);
Box BadgeArea(Box card,bool right=false);

struct Layout {
    Box bounds; // 工作区内的逻辑坐标，各控件位置相对本窗口。
    Box viewport;
    std::vector<Button> buttons;
    int offset{}, maxOffset{}, columns{}, zone{}, count{};
    bool collapsed{},rightRail{};
    // 实际显示时传入按物理像素命中的缩略图红点序号，纯布局按逻辑图标框计算。
    int Hit(int x,int y,std::optional<int> previewAlert={}) const;
    Box QuickSettingsGroup(int index) const;
    POINT RailPosition(RECT band,int dpi,double shown=1.) const;
    bool operator==(const Layout&) const = default;
};

enum class ZoneSort { Default,Name,Type,Modified,Created,Size };
struct ZoneOrder {
    ZoneSort key{};
    bool descending{};
    bool operator==(const ZoneOrder&) const=default;
    static ZoneOrder For(ZoneSort key) {
        return {key,key==ZoneSort::Modified || key==ZoneSort::Created || key==ZoneSort::Size};
    }
};

struct Zone {
    int id{};
    std::wstring title;
    Box placement; // 空矩形代表按桌面可用空间自动排列。
    bool folded{};
    int offset{};
    std::vector<int> files;
    int browse{-1};
    ZoneOrder order;
    bool merged{}; // 自动分区可暂时并入“其他”，保留原名称、位置和手动归类。
    bool Browse(int step);
};

struct DockPin {
    DockTarget target;
    std::shared_ptr<HICON__> icon;
    int window{-1};
    bool requested{};
    WindowIdentity bound{}; // 运行期只占用一扇窗口，激活兄弟窗口不会交换图标。
};

struct DockDrop {
    int position{-1}; // 在对应分组内移走源图标后的插入位置。
    bool pin{};
    bool operator==(const DockDrop&) const=default;
};

enum class StageSide { Auto,Left,Right };
enum class ReservationState { Normal,Checking,Collapsed,Unavailable };
enum class ZoneStyle { Frosted,Light,Dark };
enum class ZoneDensity { Auto,Standard,Compact };
enum class DockStyle { Transparent,Frosted,Opaque };
enum class ResetMode { Defaults,Full };
inline constexpr std::array dockZoomLevels{125,150,175,200};
inline constexpr int defaultDockZoom=175;

struct ZoneMetric {
    int header,row,foot,cellW,minW,maxW,iconSize,titleSize,buttonSize,labelY;
    bool compact;
};

struct Model {
    int width = 1280, height = 780;
    int dockBottom{};
    int barHeight{28};
    int stageInsetLeft{}, stageInsetRight{};
    bool desktopReady{}, shortcut{}, hideTaskbar{true}, showZones{false};
    bool showDock{true},showMenuBar{true},autoZones{true};
    bool HideNativeTaskbar() const {return showDock && hideTaskbar;}
    bool StatusAtDock() const {return !showMenuBar && HideNativeTaskbar();}
    bool HasStatus() const {return showMenuBar || StatusAtDock();}
    int DockWidth() const;
    int PanelHeight() const {return StatusAtDock()?std::min(height,(dockBottom?dockBottom:height)-65):height;}
    bool overlay{}, systemHidden{}, stageMode{false};
    bool dockScreens{true},dockDesktops{true},dockMagnify{true};
    DockStyle dockStyle{DockStyle::Frosted};
    int dockZoom{defaultDockZoom}; // 指针在图标中心时的目标大小，按原始尺寸的百分比保存
    bool stageAnimations{true},parkOnDesktop{true},zoneCounts{true};
    bool missionMotion{true},genieEffect{true};
    bool missionPinned{true},missionGestures{true};
    bool tabPreviews{true};
    std::array<MissionKey,2> missionKeys=defaultMissionKeys;
    bool autoUpdate{true};
    ZoneStyle zoneStyle{ZoneStyle::Frosted};
    ZoneDensity zoneDensity{ZoneDensity::Auto};
    ZoneMetric ZoneMetrics() const;
    SYSTEMTIME calendarDate{};
    BatteryState battery;
    SystemStatus status;
    std::vector<TrayItem> trayItems;
    std::wstring selectedFile;
    std::wstring desktopName{L"当前桌面"};
    int desktopIndex{}, desktopCount{};
    DesktopAction desktopAction{DesktopAction::Show};
    std::vector<HMONITOR> displays;
    std::vector<StageDisplay> stageDisplays;
    // 按本次枚举的显示器记录实际状态，不写入用户的长期预留偏好。
    std::vector<ReservationState> reservations;
    std::set<std::uint64_t> useFullWidth;
    std::map<std::uint64_t,StageSide> stageSides;
    StageSide StagePosition(size_t i) const;
    bool SetStagePosition(size_t i,StageSide side);
    bool StageOnRight(size_t i) const;
    int SharedEdge(size_t i,bool right) const;
    bool ReserveStage(size_t i) const {
        return i<stageDisplays.size() && stageDisplays[i].key && !useFullWidth.contains(stageDisplays[i].key);
    }
    ReservationState Reservation(size_t i) const {
        return stageMode && ReserveStage(i) && i<reservations.size()?reservations[i]:ReservationState::Normal;
    }
    bool ToggleReserve(size_t i) {
        if (i>=stageDisplays.size() || !stageDisplays[i].key) return false;
        const auto key=stageDisplays[i].key;
        if (!useFullWidth.erase(key)) useFullWidth.insert(key);
        return true;
    }
    std::vector<DesktopItem> files;
    std::vector<DesktopItem> downloads;
    bool loadingDownloads{};
    // 台前调度和桌面操作只访问当前桌面。程序坞按顺序索引两组快照。
    std::vector<WindowItem> windows,otherWindows;
    std::vector<HWND> order,recent;
    std::vector<DockPin> pins;
    std::vector<int> dockApps,minimized;
    int explorer{-1};
    std::map<int,Zone> zones;
    std::map<std::wstring,int> assigned;
    int firstDock{};
    Model();
    void SetWindows(std::vector<WindowItem> next,std::vector<WindowItem> others={});
    void PreserveFront(std::vector<WindowItem>& next,HMONITOR clicked,bool reset=false) const;
    const WindowItem* FrontOn(HMONITOR screen) const;
    bool OnScreen(const WindowItem& item,HMONITOR screen) const;
    bool MinimizedInDock(const WindowItem& item) const;
    bool ApplicationsChanged(const std::vector<WindowItem>& next) const;
    Box BoardBounds() const;
    Layout Board() const;
    // 切换前传入预计获得前台的窗口，只预测布局，不改变最近使用顺序。
    Layout Rail(bool expanded,HMONITOR screen,int availableHeight,int offset=0,HWND foregroundOverride=nullptr) const;
    Layout Dock(double magnify=0,double peak=-1);
    int NewlyMinimized(std::span<const WindowItem> next) const;
    void RevealMinimized(int index);
    int PinnedCount() const { return static_cast<int>(pins.size()); }
    int DockCount() const { return PinnedCount()+static_cast<int>(dockApps.size()); }
    bool Pinned(int slot) const { return slot>=0 && slot<PinnedCount(); }
    int DockWindow(int slot) const;
    int WindowCount() const { return static_cast<int>(windows.size()+otherWindows.size()); }
    const WindowItem* DockItem(int index) const;
    const WindowItem* DockItem(const Button&) const;
    bool DockIncludes(int index) const;
    std::vector<int> DockMembers(int index) const;
    std::wstring DockLocation(int index) const;
    HICON DockIcon(int slot) const;
    bool CanPin(int slot) const;
    bool MoveDockItem(int slot,DockDrop drop);
    void UpdatePrimaryDock();
    bool CanPin(const DockTarget& target) const;
    bool AddPin(DockTarget target);
    bool PinWindow(const WindowItem& item);
    std::wstring BatteryTip() const;
    std::wstring StatusTip(Action action) const;
    Layout MenuBar() const;
    Layout TrayPanel(int row=0) const;
    int TrayWindow(int item) const;
    HICON TrayIcon(int item) const;
    Layout Control() const;
    Layout Downloads(int center) const;

    void Classify();
    std::wstring ZoneTitle(int id) const;
    int AddZone(std::wstring name);
    bool RemoveZone(int id);
    bool MergeCategory(int id,bool merge);
    bool Assign(const std::wstring& path, int target);
    bool SetZoneOrder(int id,ZoneOrder next);
    void Arrange();
    Box ClampZone(Box rect,bool folded=false) const;
    Layout ZoneView(Zone& zone, Box rect) const;
    std::vector<Layout> Zones(bool boundsOnly=false);

    // 临时停用只会把开关从开变为关。保存和外部计划读取用户偏好，界面使用实际状态。
    using Switch=bool Model::*;
    void Suspend(Switch key);
    bool SetPreference(Switch key,bool enabled);
    bool Preferred(Switch key) const;
    bool SameSuspensions(const Model& other) const {return suspended_==other.suspended_;}
    bool SettingsReadFailed() const {return settingsReadFailed_;}
    void ResetDefaults(ResetMode mode=ResetMode::Defaults);
    bool Load(const std::wstring& path);
    bool Save(const std::wstring& path) const;

private:
    std::vector<Switch> suspended_;
    std::vector<std::wstring> extensions_;
    bool settingsReadFailed_{};
    void ResetZones();
    HMONITOR primaryDock_{};
    bool dockScreensApplied_{true},dockDesktopsApplied_{true},dockVisibleApplied_{true};
    struct StageCard {
        int index{},members{1};
        bool singleApp{true};
    };
    std::vector<StageCard> StageCards(HMONITOR screen) const;
    std::wstring AppTip(int index) const;
};

} // namespace lume
