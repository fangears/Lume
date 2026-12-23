#pragma once
#include "Messages.h"
#include "Paint.h"
#include "TaskMenu.h"
#include "Motion.h"
#include "Genie.h"
#include "MissionControl.h"
#include "DockMotion.h"
#include "DockPreview.h"
#include "DockReorder.h"
#include "DockGlass.h"
#include "SettingsView.h"
#include "FrameClock.h"
#include "StageView.h"
#include "ZoneSnap.h"
#include "Services/StageManager.h"
#include "Services/DockAlertService.h"
#include "Services/DesktopPlan.h"
#include "Services/TouchpadGesture.h"
#include "Services/ShellVisibility.h"
#include "Services/BarSpace.h"
#include "Services/UpdateService.h"
#include <thread>
#include <system_error>
#include <utility>
#include <atomic>
#include <optional>
#include <commctrl.h>
#include <shellapi.h>

namespace lume {
inline constexpr wchar_t mainClass[]=L"Lume.Desktop.Board.1";
static_assert(UpdateService::changed==updateChanged);
static_assert(missionDone==WM_APP+24);
static_assert(previewPicked==WM_APP+27);
static_assert(FrameClock::Pulse==WM_APP+50);

class App;
struct Surface {
    App* app{};
    View view{};
    HWND hwnd{};
    Layout layout;
    DockMotion motion;
    DockGlass glass;
    StageView strip;
    Motion appear;
    POINT resting{};
    PointerState pointer;
    bool tracking{},neighborEdge{};
    bool edgeLatched{};
    POINT edgeAt{};
    int wheel{};
    ShellVisibility::DisplayBand band{};
    int Scale(int primary) const { return band.dpi?band.dpi:primary; }
    void Clip(int w,int h,int dpi) const {
        const int d=MulDiv(2*Radius(view,layout),dpi,96);
        auto clip=CreateRoundRectRgn(0,0,w+1,h+1,d,d);
        if (clip && !SetWindowRgn(hwnd,clip,FALSE)) DeleteObject(clip);
    }
    explicit Surface(App* owner,View type):app(owner),view(type) {}
};

class App {
    friend struct AgentRuntime;
#ifdef LUME_PANEL_TEST
    friend struct PanelTest;
#endif
public:
    enum class Startup { Normal,Settings,Updates,UpdateFailed,Setup };
    int Run(bool quiet,bool profile,Clock::time_point started,Startup startup=Startup::Normal,bool safeMode=false);
    ~App();
    static void NotifyBalloon(HWND board,const wchar_t* title,const wchar_t* message,
                              DWORD infoFlags=NIIF_WARNING,UINT extraFlags=0);

private:
    // 登录时多个模块几乎同时读取系统资源。线程不足只影响这次请求，保留桌面交互。
    static bool StartWorker(std::thread& worker,auto task) {
        if (worker.joinable()) return false;
        try {worker=std::thread(std::move(task));}
        catch (const std::system_error&) {return false;}
        catch (const std::bad_alloc&) {return false;}
        return true;
    }
    enum TimerId: UINT_PTR {
        WindowsRefresh=1,FileRefresh,RailLeave,TipDelay,DisplayRefresh,RestoreCheck,
        GlassRefresh,TimeChanged,DesktopChanged,ShellRefresh,SaveLayout,RailHover,ForegroundSettled,StageLayout,
        TrayStart,TrayHide,TrayRefresh,DesktopSettled,FullscreenSettled,BarSettled,FirstUpdate,StartupCheck,TaskMenuTimeout,
        StartupWindowCheck,StartupSideCheck,TrayFocusCheck,SnapSettled,RecordTab,PreviewLeave,ForgetAgentLookup,
        QuickSettingsReady,HealthSettled,DockAlertRefresh,DockAlertWake,ShellDriftCheck,
        ZoneIconsRetry,TaskbarRetry
    };
    struct ShellRetry {
        TimerId timer;
        unsigned attempts{};
        bool pending{};
        bool Schedule(HWND board);
        void Cancel(HWND board);
    };
    ShellRetry zoneRetry_{ZoneIconsRetry},taskbarRetry_{TaskbarRetry};
    HINSTANCE instance_{GetModuleHandleW(nullptr)};
    HICON logo_{};
    Surface board_{this,View::Board},dock_{this,View::Dock},rail_{this,View::Rail},bar_{this,View::MenuBar};
    Surface control_{this,View::Control},calendar_{this,View::Calendar},downloads_{this,View::Downloads};
    Surface trayPanel_{this,View::TrayPanel};
    Surface leftEdge_{this,View::DockEdge},rightEdge_{this,View::DockEdge};
    std::map<int,std::unique_ptr<Surface>> zones_;
    std::map<HMONITOR,std::unique_ptr<Surface>> sideRails_;
    HMONITOR fullScreenMonitor_{};
    bool fullScreenFitted_{};
    struct DesktopTap {
        HWND shell{};
        HMONITOR screen{};
        DWORD time{};
        POINT point{};
        bool hasPoint{};
        static bool Recent(DWORD now,DWORD eventTime,SHORT primary,bool other,
                           bool inputKnown,DWORD lastInput);
        static bool Steady(POINT pressed,POINT current,int maxDrift=12) {
            return std::abs(current.x-pressed.x)<=maxDrift && std::abs(current.y-pressed.y)<=maxDrift;
        }
        HMONITOR Match(HWND foreground,DWORD now) const {
            return shell && foreground==shell && now-time<=250?screen:nullptr;
        }
    } desktopTap_;
    POINT dockEdgePress_{};
    bool dockEdgePressed_{};
    unsigned desktopTaps_{},desktopParks_{};
    StageManager::DesktopResults parkResults_;
    HWND tip_{};
    HWND settingsWindow_{};
    std::unique_ptr<SettingsView> preferences_;
    UpdateService updates_;
    bool updatePrompt_{};
    std::wstring tipText_,settings_;
    UINT taskbarCreated_{};
    std::vector<HWINEVENTHOOK> hooks_;
    HWINEVENTHOOK resizeHook_{};
    DWORD foregroundThread_{};
    WindowIdentity restoring_{};
    Model model_;
    DesktopService desktop_;
    WindowService windows_;
    StageManager stage_;
    DesktopReveal reveal_;
    VirtualDesktopInfo space_;
    ShellVisibility shell_;
    TrayService trayService_;
    StatusService statusService_;
    enum class StatusLocation { Hidden, Top, Bottom };
    StatusLocation statusLocation_{StatusLocation::Hidden};
    BluetoothMenu bluetoothMenu_;
    bool trayPending_{},trayScheduled_{};
    std::optional<BatteryState> pendingBattery_;
    ULONGLONG trayRead_{};
    unsigned trayReloads_{};
    unsigned trayFocusPass_{};
    std::uint64_t lastTrayId_{};
    // 鼠标按下后卡片可能移动、换行或被另一扇窗口顶替，不能把行号带到松手时。
    struct CardTarget {
        HWND window{};
        DWORD pid{},thread{};
        HMONITOR screen{};
        GUID desktop{};
        ULONGLONG group{};
        bool operator==(const CardTarget&) const=default;
    };
    CardTarget PickCard(const Surface&,POINT) const;
    int CardIndex(const CardTarget&) const;
    struct BarPress {
        const Surface* surface{};
        Action action{};
        std::uint64_t trayId{};
        CardTarget card;
        std::wstring path;
    } rightPress_;
    bool trayDouble_{};
    unsigned trayClicks_{},trayDoubles_{},trayContexts_{},trayMisses_{},trayMenusPlaced_{};
    BarSpace bars_;
    StageSpace stageSpace_;
    FontCache fonts_;
    DockPreview dockPreview_;
    tabs::Service tabs_;
    WindowIdentity browser_;
    HWINEVENTHOOK selectionHook_{};
    ULONGLONG previewLeaveAt_{};
    void SyncTabs(std::span<const WindowItem> windows);
    void CheckPreview();
    void PickPreview(UINT_PTR token);
    DockThumbnails dockThumbnails_;
    DockAlertService alerts_;
    DockAlertService::Frame alertFrame_;
    HWND lastForeground_{};
    Genie genie_;
    MissionControl mission_;
    TouchpadGesture touchpad_;
    void SetMissionPinned(bool pinned);
    void OnTouchpad(TouchpadGesture::Event event);
    // 预览返回的窗口可能异步恢复。只合并这一个窗口的首次前台通知。
    struct MissionReturn {
        HWND handle{};
        DWORD pid{},at{};
        bool Consume(const WindowItem* foreground,DWORD now) {
            if (!handle) return false;
            if (now-at>800) {handle=nullptr;return false;}
            if (!foreground || foreground->handle!=handle || foreground->processId!=pid) return false;
            handle=nullptr;
            return true;
        }
    } missionReturn_;
    bool refreshAfterMission_{};
    std::array<int,2> missionHotkeys_{};
    bool BindMissionKey(int index,MissionKey key);
    void RecordMissionKey(MissionKey key);
    bool dockBackgroundPressed_{};
    DockPalette palette_;
    std::thread glassWorker_;
    std::thread iconWorker_;
    std::vector<DockPin> pendingPins_;
    std::vector<GlassBand> pendingBands_,pendingStage_,stageBackgrounds_;
    bool refreshGlass_{},dockDirty_{true};
    std::thread worker_;
    std::vector<DesktopItem> pendingFiles_;
    std::vector<DesktopItem> pendingDownloads_;
    std::thread downloadWorker_;
    int stackCenter_{};
    int dpi_{96};
    RECT work_{},menuBounds_{},dockBounds_{};
    bool active_{},desktopFront_{},zonesFront_{},fullScreen_{},menuOpen_{},reserved_{},dirty_{},safeMode_{};
    bool watchingFiles_{},scanAgain_{},inLayout_{},closing_{},switchingSpace_{};
    bool agentBusy_{};
    bool agentInstall_{};
    std::optional<ResetMode> agentReset_;
    std::optional<WindowItem> agentEndTask_;
    struct AgentLookup {
        std::atomic_bool canceled{},ready{};
        bool tabs{},delivered{},failed{};
        ULONGLONG expires{};
        std::wstring token;
        WindowIdentity window{};
        DockTarget target;
        std::vector<TaskbarDocument> documents;
        tabs::List labels;
    };
    std::shared_ptr<AgentLookup> agentLookup_;
    std::thread agentReader_;
    void ClearAgentLookup();
    desktop::Result RunAgent(desktop::Operation,std::string_view);
    void SyncStageEnabled(bool enabled);
    void SyncBarRunning(bool dock);
    void SyncZoneStyle();
    void AdoptRename(const std::wstring& from,const std::wstring& to);
    bool scanningIcons_{},scanComplete_{},scanFailed_{},desktopDirty_{};
    bool previewsDirty_{};
    bool refreshQueued_{},railKey_{},profile_{},animations_{true},filesWaiting_{};
    bool spacePending_{},downloadsWaiting_{},agentConfirmPending_{};
    Surface* FindSurface(HWND hwnd) {
        if (!hwnd) return nullptr;
        for (Surface* s:{&board_,&dock_,&rail_,&bar_,&control_,&calendar_,&downloads_,&trayPanel_,&leftEdge_,&rightEdge_})
            if (s->hwnd==hwnd) return s;
        for (auto& [id,s]:zones_) if (s->hwnd==hwnd) return s.get();
        for (auto& [screen,s]:sideRails_) if (s->hwnd==hwnd) return s.get();
        return nullptr;
    }
    void FlushDeferred() {
        if (closing_ || menuOpen_ || drag_.source) return;
        if (filesWaiting_ && !mission_.Active()) {
            filesWaiting_=false;
            PostMessageW(board_.hwnd,filesReady,0,0);
        }
        if (downloadsWaiting_) {
            downloadsWaiting_=false;
            PostMessageW(board_.hwnd,downloadsReady,0,0);
        }
        if (trayPending_) PostMessageW(board_.hwnd,trayChanged,0,0);
        if (spacePending_) {
            spacePending_=false;
            PostMessageW(board_.hwnd,spaceChanged,0,0);
        }
        if (agentConfirmPending_ && !mission_.Active() && !updatePrompt_) {
            agentConfirmPending_=false;
            PostMessageW(board_.hwnd,agentConfirm,0,0);
        }
    }
    struct ModalScope {
        App& app;
        bool active{};
        explicit ModalScope(App& owner):app(owner),active(!owner.menuOpen_) {
            if (active) app.menuOpen_=true;
        }
        ~ModalScope() { End(); }
        void End() {
            if (!active) return;
            active=false;
            app.menuOpen_=false;
            app.FlushDeferred();
        }
        ModalScope(const ModalScope&)=delete;
        ModalScope& operator=(const ModalScope&)=delete;
    };
    ULONGLONG refreshDue_{};
    Clock::time_point started_;
    double firstPaint_{},initMs_{},shellMs_{},renderMs_{},readyMs_{};
    unsigned events_{},snapshots_{},paints_{},renders_{},areas_{},scans_{},spaceReads_{},barSignals_{};
    unsigned names_{},shows_{},moves_{},focuses_{},cloaks_{};
    double hideMs_{},reservedMs_{};
    struct NameInput {
        std::wstring text,file;
        std::atomic<HWND> dialog{};
        std::atomic_bool finished{};
        std::atomic<bool> canceled{};
        std::thread worker;
        int id{};
        bool aboveBoard{};
    } input_;
    FrameClock clock_;
    WindowIdentity framedWindow_{};
    RECT lastFrame_{};
    HMONITOR frameScreen_{};
    int presents_{},presentFailures_{},pairs_{};
    double frameTimeMs_{},frameWorstMs_{};
    int slides_{},switches_{},backed_{},frameCount_{},redirected_{};
    struct Drag {
        Surface* source{};
        Button button;
        CardTarget card;
        POINT point{};
        bool moved{};
        int target{};
        std::wstring path;
        HIMAGELIST icon{};
        std::unique_ptr<DockReorder> dock;
        std::unique_ptr<DockGhost> ghost;
        std::unique_ptr<ZoneSnap> snap;
        HWND previous{};
    } drag_;

    static LRESULT CALLBACK Procedure(HWND,UINT,WPARAM,LPARAM);
    static void CALLBACK OnEvent(HWINEVENTHOOK,DWORD,HWND,LONG,LONG,DWORD,DWORD);
    LRESULT Dispatch(Surface&,UINT,WPARAM,LPARAM);
    bool Create(Surface&,LPCWSTR,LPCWSTR);
    void AddTrayIcon();
    void UpdateBattery(BatteryState);
    void SyncStatus();
    void UpdateStatus(SystemStatus);
    void RefreshIndicator(Action);
    void UpdateTray();
    void ScheduleTray();
    bool UseTray(int index,TrayGesture gesture=TrayGesture::Click,const Surface* source=nullptr);
    void TrayPanel(bool show,int offset=0);
    bool ShowNativeTray();
    bool OpenQuickSettings();
    bool CloseQuickSettings();
    void FinishQuickSettings();
    HWND quickSource_{};
    ULONGLONG quickUntil_{};
    bool OpenDeviceSettings(Action);
    void Menu(POINT at,Surface* source=nullptr,int index=-1,bool taskMenu=false,
              std::span<const TaskbarDocument> documents={});
    menu::TaskStyle* taskStyle_{};
    struct PendingMenu {
        std::atomic_bool canceled{};
        std::thread worker;
        WindowItem item;
        std::vector<TaskbarDocument> documents;
        HWND foreground{};
        POINT at{};
        int index{};
    } taskMenu_;
    bool RequestTaskMenu(POINT at,int index);
    void CompleteTaskMenu(bool shown,bool timeout=false);
    enum class Preparing { Ready,Area,Windows };
    Preparing preparing_{Preparing::Ready};
    Startup launch_{Startup::Normal};
    DWORD preparingSince_{};
    bool startupAreaChanged_{},pauseSideSpace_{},desktopRevealed_{};
    unsigned startupResets_{},startupSidePass_{},startupFocusChecks_{},startupScanRetries_{};
    StageManager::DesktopResults startupParks_;
    void CheckStartup();
    void NotifyProblem(const wchar_t* message);
    void WorkArea(BarSpace::Update update=BarSpace::Update::Request);
    bool ReadReservations(bool settled);
    void SyncSurfaceBounds();
    void UpdateStageSpace();
    void SetReserve(size_t index,bool enable);
    void SetStageSide(size_t index,StageSide side);
    void SetZoneStyle(ZoneStyle style);
    void ApplyShell(BarSpace::Update update=BarSpace::Update::Request);
    void ApplyVisibility();
    void ApplyIcons(bool hide);
    void SyncShellWatch();
    bool SyncShellState();
    bool RecheckShell();
    void DropReservations();
    void SuspendBar(bool dock);
    void FailDock();
    void ReleaseShell();
    void SetStageEnabled(bool enabled);
    void SyncDesktop();
    void SetBarEnabled(bool dock,bool enabled);
    void Position(Surface&,Layout,bool force=false);
    bool PresentStatus(const RECT* dirty=nullptr);
    void RedrawButton(Surface&,int index);
    void Render(bool layoutBoard=true);
    void RenderZones(const Surface* adjusted=nullptr);
    void RefreshWindows(bool force=true,bool verifyFocus=false);
    void QueueRefresh(bool immediate=false);
    void RememberDesktopTap(DWORD eventTime);
    void WatchForeground();
    void ChangeSpace();
    void ScanFiles();
    void DesktopScanFailed();
    void Board(bool show,int frontZone=0);
    void Rail(bool show,bool hover=false);
    void ToggleRail(Surface&);
    bool AnyRail() const;
    void ArmRail(Surface&,bool show,bool hover=false);
    void AutoRails();
    void CreateRails();
    void RenderRail(Surface&,bool force);
    void MoveRail(Surface&,Clock::time_point);
    void RevealEdge(Surface&,POINT cursor);
    void RailTimer(Surface&,UINT_PTR);
    bool OverlapsStage(const Surface&,HWND foreground=GetForegroundWindow()) const;
    Surface* RailFor(HMONITOR screen);
    template<class F> void EachRail(F f) {
        f(rail_);
        for (auto& [screen,s]:sideRails_) f(*s);
    }
    void Timer(UINT_PTR timer);
    void Fire(Surface&,Button button,HWND foreground=GetForegroundWindow());
    bool SwitchTo(Surface&,int index,Box source,bool join=false,bool exact=false,bool fromMission=false,
                  std::optional<HWND> dockForeground=std::nullopt);
    void AnimateStageChange(WindowIdentity previous,RECT previousFrame,RECT arrival,bool wasMinimized);
    RECT CardFor(const WindowItem&,HWND target=nullptr);
    RECT DockOrigin(const Surface&,const WindowItem&,Box fallback={}) const;
    void TransitionTo(const WindowItem* old,RECT from,const WindowItem* next,RECT to,RECT previousFrame={});
    void StopTransition(HMONITOR screen=nullptr);
    void SetHot(Surface&,int index);
    void Move(Surface&,POINT);
    void Scroll(Surface&,int step);
    void Press(Surface&,POINT);
    void Release(Surface&,POINT);
    void DragMotion(POINT);
    void EndDrag(bool cancel=false);
    int IndexAt(const Surface&,POINT) const;
    void ClearPreviews();
    void Frame();
    void RefreshGlass();
    void PresentDock(Surface&);
    void AdvancePanel(Surface&,Clock::time_point);
    void PlaceDock(Surface&,Layout,bool force=false);
    void MoveDockItem(int slot,DockDrop drop);
    void DragDock(POINT cursor);
    void LoadPinIcons();
    void PinIconsReady();
    void HideDock(Surface&);
    void DockEdges(bool show);
    bool ShowDesktop();
    void ShowMission(MissionScope scope);
    void FinishMission(bool restore=false);
    RECT MinimizedIcon(HWND source) const;
    void AnimateMinimize(int index,RECT frame);
    void AimDock(Surface&,const POINT* client=nullptr);
    void AdvanceDock(Surface&,Clock::time_point,bool alertChanged=false);
    bool UpdateAlerts(Layout&,Clock::time_point);
    void AlertChanged();
    bool Animating() const;
    void Flyout();
    void Calendar(bool show);
    void MoveMonth(int step);
    void Control(bool show);
    void OpenSettings(std::optional<SettingsView::Page> page=std::nullopt,bool setup=false);
    void SettingsForeground();
    void RefreshSettings();
    void ResetSettings(ResetMode mode,bool openSetup=false);
    void ConfirmReset(ResetMode mode);
    void ExportDiagnostics();
    void RefreshUpdate();
    void UpdateChanged();
    void ConfirmUpdate(bool requireConfirmation=false);
    void ApplySetting(SettingsView::Row row);
    static LRESULT CALLBACK SettingsProcedure(HWND,UINT,WPARAM,LPARAM);
    LRESULT SettingsMessage(HWND,UINT,WPARAM,LPARAM);
    void StackDownloads(bool show);
    void DownloadsReady();
    void ZoneName(int id=0);
    void FileName(Surface&,const Button&);
    bool FileMenu(Surface&,const Button&,POINT);
    void AcceptZoneName();
    static INT_PTR CALLBACK NameDialog(HWND,UINT,WPARAM,LPARAM);
    void Changed(bool layout=true);
    void Save();
    void ClockTick();
    void Benchmark(bool status=false);
};
} // namespace lume
