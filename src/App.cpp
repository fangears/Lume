#include "App.h"
#include "Services/Diagnostics.h"
#include "Services/Dpi.h"
#include "Services/DesktopPlan.h"
#include "Services/StartupSettings.h"
#include "TopPanels.h"
#include "ZoneMaterial.h"
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <utility>

namespace lume {
namespace {
// 首帧后的 1.2、3.6、9 秒。给系统外壳和其他桌面工具留出交接时间，不常驻轮询。
constexpr UINT startupSideDelays[]{1200,2400,5400};
constexpr UINT startupScanDelays[]{400,1200,3000};
thread_local App* owner = nullptr;

bool inside(HWND hwnd) {
    POINT p{};
    RECT r{};
    return IsWindowVisible(hwnd) && GetCursorPos(&p) && GetWindowRect(hwnd,&r) && PtInRect(&r,p);
}

TTTOOLINFOW tooltip(HWND hwnd) {
    TTTOOLINFOW t{};
    t.cbSize = sizeof(t);
    t.hwnd = hwnd;
    t.uFlags = TTF_TRACK | TTF_ABSOLUTE;
    t.uId = 1;
    return t;
}

BOOL CALLBACK monitorList(HMONITOR monitor,HDC,LPRECT,LPARAM param) {
    auto& displays=*reinterpret_cast<std::vector<HMONITOR>*>(param);
    MONITORINFO info{sizeof(info)};
    if (GetMonitorInfoW(monitor,&info) && (info.dwFlags&MONITORINFOF_PRIMARY))
        displays.insert(displays.begin(),monitor);
    else displays.push_back(monitor);
    return TRUE;
}
} // namespace

bool App::Create(Surface& s,LPCWSTR name,LPCWSTR title) {
    WNDCLASSW wc{};
    wc.hInstance=instance_;
    wc.hIcon=logo_;
    wc.lpfnWndProc=Procedure;
    wc.lpszClassName=name;
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if (s.view==View::Zone || TraySurface(s.view)) wc.style=CS_DBLCLKS;
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    // 桌面管理栏也属于工具层。只有显式打开的设置窗口使用独立应用样式。
    DWORD ex=s.view==View::Board?WS_EX_TOPMOST|WS_EX_TOOLWINDOW:WS_EX_TOOLWINDOW;
    if (s.view==View::Control || s.view==View::Calendar || s.view==View::Downloads || s.view==View::TrayPanel) ex|=WS_EX_TOPMOST;
    else if (s.view==View::DockEdge) ex|=WS_EX_NOACTIVATE;
    else if (s.view!=View::Board && s.view!=View::Zone) ex|=WS_EX_TOPMOST|WS_EX_NOACTIVATE;
    const bool glass=s.view==View::Dock || s.view==View::DockEdge || TraySurface(s.view) || s.view==View::Zone ||
                     s.view==View::Control || s.view==View::Calendar || s.view==View::Downloads;
    if (glass) ex|=WS_EX_LAYERED;
    if (s.view==View::Rail) ex|=WS_EX_NOREDIRECTIONBITMAP;
    s.hwnd=CreateWindowExW(ex,name,title,WS_POPUP,0,0,1,1,nullptr,nullptr,instance_,&s);
    if (s.hwnd && s.view==View::DockEdge) SetLayeredWindowAttributes(s.hwnd,0,1,LWA_ALPHA);
    else if (s.hwnd && glass && s.view!=View::Dock && s.view!=View::MenuBar)
        SetLayeredWindowAttributes(s.hwnd,0,245,LWA_ALPHA);
    return s.hwnd!=nullptr;
}

int App::Run(bool quiet,bool profile,Clock::time_point started,Startup startup,bool safeMode) {
    started_=started;
    profile_=profile;
    safeMode_=safeMode;
    owner=this;
    StageManager::SetDecisionLogger([](const char* event,const char* reason) {
        Diagnostics::LogDecision("stage",event?event:"decision",reason?reason:"");
    });
    logo_=LoadIconW(instance_,MAKEINTRESOURCEW(1));
    settings_=DesktopSettingsPath();
    if (!Create(board_,mainClass,L"Lume · 桌面分区") ||
        !Create(dock_,L"Lume.Dock",L"Lume · 程序坞") ||
        !Create(bar_,L"Lume.MenuBar",L"Lume · 菜单栏") ||
        !Create(control_,L"Lume.Control",L"Lume · 控制中心") ||
        !Create(rail_,L"Lume.Rail",L"Lume · 台前调度")) return 3;
    const auto preferences=LoadStartupSettings(model_,settings_,profile);
    if (safeMode_) {
        // 安全模式仅在内存中暂停外壳接管与自动调度，不改写用户原有配置文件。
        model_.Suspend(&Model::hideTaskbar);
        model_.Suspend(&Model::showZones);
        model_.Suspend(&Model::stageMode);
        if (startup==Startup::Normal) startup=Startup::Updates;
    }
    tip_=CreateWindowExW(WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,TOOLTIPS_CLASSW,nullptr,
        WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,0,0,0,0,board_.hwnd,nullptr,instance_,nullptr);
    auto t=tooltip(board_.hwnd);
    wchar_t empty[]=L" ";
    t.lpszText=empty;
    SendMessageW(tip_,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&t));
    SendMessageW(tip_,TTM_SETMAXTIPWIDTH,0,460);

    const UINT mod=MOD_CONTROL|MOD_ALT|MOD_NOREPEAT;
    model_.shortcut=!!RegisterHotKey(board_.hwnd,1,mod,'D');
    if (model_.stageMode) railKey_=!!RegisterHotKey(board_.hwnd,2,mod,'W');
    for (int i=0;i<int(missionHotkeys_.size());++i) BindMissionKey(i,model_.missionKeys[i]);
    if (model_.missionGestures) touchpad_.Start(board_.hwnd,touchpadEvent);

    taskbarCreated_=RegisterWindowMessageW(L"TaskbarCreated");
    AddTrayIcon();
    // 只给主窗口订阅电源通知，首帧就为电量留好位置。
    struct PowerNotifications {
        HPOWERNOTIFY handles[3]{};
        explicit PowerNotifications(HWND hwnd) : handles{
            RegisterPowerSettingNotification(hwnd,&GUID_BATTERY_PERCENTAGE_REMAINING,DEVICE_NOTIFY_WINDOW_HANDLE),
            RegisterPowerSettingNotification(hwnd,&GUID_ACDC_POWER_SOURCE,DEVICE_NOTIFY_WINDOW_HANDLE),
            RegisterPowerSettingNotification(hwnd,&GUID_POWER_SAVING_STATUS,DEVICE_NOTIFY_WINDOW_HANDLE)
        } {}
        ~PowerNotifications() {for (auto event:handles) if (event) UnregisterPowerSettingNotification(event);}
    } powerEvents(board_.hwnd);
    model_.battery=BatteryState::Read();
    space_=windows_.CurrentDesktop();
    model_.desktopName=space_.Label();
    model_.desktopIndex=space_.index;
    model_.desktopCount=space_.count;
    windows_.WatchDesktops(board_.hwnd,spaceChanged);
    windows_.WatchIcons(board_.hwnd,windowIconsReady);
    auto sinceStart=[this]{return std::chrono::duration<double,std::milli>(Clock::now()-started_).count();};
    initMs_=sinceStart();
    // 启动只挂载桌面层，管理面板由用户显式召唤，不能覆盖已有应用或抢走焦点。
    preparing_=Preparing::Area;
    launch_=startup;
    if (preferences==StartupSettings::Created && !quiet && !profile && launch_==Startup::Normal)
        launch_=Startup::Setup;
    if (preferences==StartupSettings::AutoStartFailed)
        NotifyProblem(L"未能登记登录启动项。请在“启动与更新”中检查。");
    else if (preferences==StartupSettings::ReadFailed)
        NotifyProblem(L"无法读取桌面配置，已保护原文件。本次更改不会保存，请重启重试或手动重置设置。");
    else if (preferences==StartupSettings::SaveFailed)
        NotifyProblem(L"无法读取或创建桌面配置，未更改登录启动项。请检查配置目录。");
    SyncDesktop();
    palette_.ReadSettings();
    LoadPinIcons();
    ApplyVisibility();
    hideMs_=sinceStart();
    WorkArea();
    shellMs_=sinceStart();
    RefreshGlass();
    preparingSince_=GetTickCount();
    if (!SetTimer(board_.hwnd,StartupCheck,40,nullptr)) return 3;
    ClockTick();
    auto watch=[&](DWORD first,DWORD last) {
        auto hook=SetWinEventHook(first,last,nullptr,OnEvent,0,0,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
        if (hook) hooks_.push_back(hook);
    };
    watch(EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_FOREGROUND);
    watch(EVENT_SYSTEM_CAPTURESTART,EVENT_SYSTEM_CAPTURESTART);
    watch(EVENT_SYSTEM_MINIMIZESTART,EVENT_SYSTEM_MINIMIZEEND);
    watch(EVENT_SYSTEM_MOVESIZEEND,EVENT_SYSTEM_MOVESIZEEND);
    watch(EVENT_OBJECT_DESTROY,EVENT_OBJECT_HIDE);
    watch(EVENT_OBJECT_CLOAKED,EVENT_OBJECT_UNCLOAKED);
    watch(EVENT_OBJECT_NAMECHANGE,EVENT_OBJECT_NAMECHANGE);
    updates_.Initialize(board_.hwnd,settings_,model_.autoUpdate);
    if (startup==Startup::UpdateFailed)
        updates_.Fail(L"更新未完成，已恢复原版本。若程序文件被安全软件或残留进程占用，请稍后重试。");
    if (safeMode_)
        NotifyProblem(L"检测到连续异常退出，微光已进入安全模式并恢复系统桌面。可在“启动与更新”中导出脱敏诊断包或恢复默认设置。");
    if (model_.autoUpdate && !profile) SetTimer(board_.hwnd,FirstUpdate,30000,nullptr);
    if (!profile) SetTimer(board_.hwnd,HealthSettled,60000,nullptr);
    MSG msg{};
    while (clock_.Next(msg)) {
        if (!msg.hwnd && msg.message==FrameClock::Pulse) {Frame();continue;}
        // 录制时只需要按键消息。Alt 组合转换出的字符会在录制结束后误触系统菜单。
        if (!(msg.hwnd==settingsWindow_ && preferences_ && preferences_->recording>=0 &&
              (msg.message==WM_KEYDOWN || msg.message==WM_SYSKEYDOWN))) TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

App::~App() {
    closing_=true;
    ClearAgentLookup();
    touchpad_.Stop();
    tabs_.Stop();
    if (selectionHook_) UnhookWinEvent(selectionHook_);
    owner=nullptr;
    taskMenu_.canceled=true;
    ReleaseShell();
    alerts_.Stop();
    if (taskMenu_.worker.joinable()) taskMenu_.worker.join();
    trayService_.Stop();
    statusService_.Stop();
    updates_.Stop();
    if (drag_.source) EndDrag(true);
    if (input_.worker.joinable()) {
        input_.canceled=true;
        if (auto h=input_.dialog.load()) PostMessageW(h,WM_CLOSE,0,0);
        input_.worker.join();
    }
    for (auto hook : hooks_) UnhookWinEvent(hook);
    if (resizeHook_) UnhookWinEvent(resizeHook_);
    desktop_.Watch(nullptr,0);
    if (worker_.joinable()) worker_.join();
    if (glassWorker_.joinable()) glassWorker_.join();
    if (iconWorker_.joinable()) iconWorker_.join();
    if (downloadWorker_.joinable()) downloadWorker_.join();
    Save();
    windows_.WatchDesktops(nullptr,0);
    windows_.WatchIcons(nullptr,0);
    if (calendar_.hwnd && IsWindow(calendar_.hwnd)) DestroyWindow(calendar_.hwnd);
    for (auto& [id,s]:zones_) if (s->hwnd) DestroyWindow(s->hwnd);
    for (auto& [screen,s]:sideRails_) if (s->hwnd) DestroyWindow(s->hwnd);
    if (board_.hwnd) {
        for (int id:missionHotkeys_) if (id) UnregisterHotKey(board_.hwnd,id);
        UnregisterHotKey(board_.hwnd,1);
        UnregisterHotKey(board_.hwnd,2);
        NOTIFYICONDATAW data{sizeof(data)};
        data.hWnd=board_.hwnd;
        data.uID=1;
        Shell_NotifyIconW(NIM_DELETE,&data);
    }
    for (auto hwnd : {leftEdge_.hwnd,rightEdge_.hwnd,tip_,trayPanel_.hwnd,downloads_.hwnd,control_.hwnd,rail_.hwnd,bar_.hwnd,dock_.hwnd,board_.hwnd})
        if (hwnd) DestroyWindow(hwnd);
}

void App::AddTrayIcon() {
    NOTIFYICONDATAW data{sizeof(data)};
    data.hWnd=board_.hwnd;
    data.uID=1;
    data.uFlags=NIF_ICON|NIF_TIP|NIF_MESSAGE;
    data.hIcon=logo_;
    data.uCallbackMessage=trayCallback;
    wcscpy_s(data.szTip,model_.shortcut ? L"Lume · 桌面分区  (Ctrl + Alt + D)" : L"Lume · 桌面分区");
    Shell_NotifyIconW(NIM_ADD,&data);
}


void App::ReleaseShell() {
    zoneRetry_.Cancel(board_.hwnd);
    taskbarRetry_.Cancel(board_.hwnd);
    if (board_.hwnd) KillTimer(board_.hwnd,ShellDriftCheck);
    // 先交还桌面，再等待图标、文件、托盘等后台任务。
    mission_.Close();
    genie_.Stop();
    dockPreview_.Hide();
    dockThumbnails_.Clear();
    for (auto* s:{&board_,&leftEdge_,&rightEdge_,&dock_,&bar_,&control_,&trayPanel_,&downloads_,&calendar_})
        if (s->hwnd && IsWindowVisible(s->hwnd)) ShowWindow(s->hwnd,SW_HIDE);
    for (auto& [id,zone]:zones_) if (zone->hwnd) ShowWindow(zone->hwnd,SW_HIDE);
    StopTransition();
    ClearPreviews();
    // 设置也可能正被调度或“显示桌面”收起。退出时先销毁，避免还原应用时它也闪回前台。
    if (settingsWindow_) DestroyWindow(settingsWindow_);
    stageSpace_.Restore();
    stage_.SetEnabled(false);
    reveal_.Restore();
    bars_.Restore();
    shell_.Restore();
}

void App::SyncDesktop() {
    if (!model_.showZones) zoneRetry_.Cancel(board_.hwnd);
    const bool need=model_.showZones || active_;
    if (need==watchingFiles_) return;
    watchingFiles_=need;
    desktop_.Watch(need?board_.hwnd:nullptr,need?filesChanged:0);
    model_.desktopReady=false;
    if (need) {
        ScanFiles();
        // 全透明和纯色程序坞可跳过壁纸取色，后来打开的分区仍需自己的底图。
        if (preparing_==Preparing::Ready && palette_.bands.empty() && !glassWorker_.joinable())
            RefreshGlass();
    }
    else {
        KillTimer(board_.hwnd,FileRefresh);
        desktopDirty_=scanAgain_=false;
        fonts_.icons.clear();
        for (auto& file:model_.files) file.icon.reset();
        if (!worker_.joinable()) desktop_.ReleaseIcons();
    }
}

void App::NotifyBalloon(HWND board,const wchar_t* title,const wchar_t* message,DWORD infoFlags,UINT extraFlags) {
    if (!board || !title || !message) return;
    NOTIFYICONDATAW data{sizeof(data)};
    data.hWnd=board;
    data.uID=1;
    data.uFlags=NIF_INFO|extraFlags;
    data.dwInfoFlags=infoFlags;
    wcsncpy_s(data.szInfoTitle,title,_TRUNCATE);
    wcsncpy_s(data.szInfo,message,_TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY,&data);
}

void App::NotifyProblem(const wchar_t* message) {
    NotifyBalloon(board_.hwnd,preparing_==Preparing::Ready?L"微光桌面":L"微光 · 部分功能未启用",message);
    if (preparing_!=Preparing::Ready && launch_==Startup::Normal) launch_=Startup::Settings;
}

void App::CheckStartup() {
    if (preparing_==Preparing::Ready || closing_) return;
    auto retry=[&] {return SetTimer(board_.hwnd,StartupCheck,50,nullptr)!=0;};
    if (startupAreaChanged_) {
        // 资源管理器、屏幕或缩放改变后，旧占位已不能作为确认依据。
        startupAreaChanged_=false;
        if (preparing_==Preparing::Windows) {
            stage_.SetEnabled(false);
            startupParks_={};
        }
        preparing_=Preparing::Area;
        if (++startupResets_>2) {
            model_.Suspend(&Model::stageMode);
            DropReservations();
        }
        ApplyShell();
        preparingSince_=GetTickCount();
        if (startupResets_<=2 && retry()) return;
    }
    if (preparing_==Preparing::Area) {
        if (SyncShellState() && (model_.showDock || model_.showMenuBar)) WorkArea();
        const bool settled=bars_.Settle();
        if (!settled && !bars_.Failed() && GetTickCount()-preparingSince_<850 && retry()) return;
        if (!settled && (model_.showDock || model_.showMenuBar || !pauseSideSpace_)) {
            DropReservations();
            WorkArea();
            preparingSince_=GetTickCount();
            if (retry()) return;
        }
        if (ReadReservations(true)) SyncSurfaceBounds();
        if (model_.stageMode) {
            const auto foreground=GetForegroundWindow();
            auto items=windows_.Snapshot();
            const auto current=windows_.CurrentDesktop();
            const bool changed=current.id!=space_.id;
            // 登录时桌面、前台和外壳依次就绪。先等身份稳定，不能拿旧快照收起新桌面的窗口。
            if ((!foreground || foreground!=GetForegroundWindow() || changed || current.id==GUID{}) &&
                startupFocusChecks_<6) {
                ++startupFocusChecks_;
                if (changed) ChangeSpace();
                if (SetTimer(board_.hwnd,StartupCheck,100,nullptr)) return;
            }
            stage_.SetEnabled(true);
            model_.PreserveFront(items,nullptr,true);
            if (changed || !stage_.Prepare(items,space_.id,foreground,startupParks_))
                ++startupParks_.unconfirmed;
        }
        preparing_=Preparing::Windows;
    }
    if (startupParks_.Pending()) {
        startupParks_.Observe(900);
        if (startupParks_.Pending() && retry()) return;
    }
    if (startupParks_.Pending() || startupParks_.unconfirmed || startupParks_.superseded) {
        stage_.SetEnabled(false);
        model_.Suspend(&Model::stageMode);
        startupParks_={};
        NotifyProblem(L"台前调度未能确认所有窗口已收起，已撤回本次收窗。可在设置中手动开启。");
        // 撤下侧栏同样会改变工作区。等原有应用重新适配后才展示其余模块。
        preparing_=Preparing::Area;
        WorkArea();
        preparingSince_=GetTickCount();
        if (retry()) return;
        DropReservations();
        WorkArea();
    }
    if (!model_.stageMode && railKey_) {
        UnregisterHotKey(board_.hwnd,2);
        railKey_=false;
    }
    preparing_=Preparing::Ready;
    SyncStatus();
    // 升级重启时，前一个实例的异步还原和外壳重算可能晚于首帧。仅在交接期补查。
    const bool sideRequested=model_.stageMode &&
        std::ranges::any_of(model_.stageDisplays,[&](const auto& d){return d.key && !model_.useFullWidth.contains(d.key);});
    if (model_.showMenuBar || model_.showDock || sideRequested)
        SetTimer(board_.hwnd,StartupWindowCheck,420,nullptr);
    if (sideRequested) SetTimer(board_.hwnd,StartupSideCheck,startupSideDelays[0],nullptr);
    if (model_.stageMode) EachRail([](Surface& s){s.strip.open=true;});
    RefreshWindows();
    AutoRails();
    renderMs_=std::chrono::duration<double,std::milli>(Clock::now()-started_).count();
    if (model_.showDock) UpdateWindow(dock_.hwnd);
    firstPaint_=std::chrono::duration<double,std::milli>(Clock::now()-started_).count();
    if (launch_!=Startup::Normal)
        PostMessageW(board_.hwnd,openSettings,
                     launch_==Startup::Setup?2:(launch_!=Startup::Settings?1:0),0);
    if (model_.desktopReady || !watchingFiles_) Benchmark();
}

void App::SyncShellWatch() {
    const bool watchBars=model_.HideNativeTaskbar() && (!shell_.Peeking() || shell_.HasSecondaryBars());
    if (!closing_ && (watchBars || shell_.HasPendingRelease()))
        SetTimer(board_.hwnd,ShellDriftCheck,2000,nullptr);
    else KillTimer(board_.hwnd,ShellDriftCheck);
}

bool App::SyncShellState() {
    const bool pending=shell_.HasPendingRelease();
    const bool changed=shell_.SyncWorkArea();
    SyncShellWatch();
    const bool hidden=shell_.TaskbarHidden();
    if (hidden) taskbarRetry_.Cancel(board_.hwnd);
    if (model_.systemHidden==hidden && !(pending && changed)) return false;
    model_.systemHidden=hidden;
    SyncStatus();
    return true;
}

// 外壳晚于应用栏恢复时，用实际可见性重新申请空间，并刷新控制面板。
bool App::RecheckShell() {
    if (!SyncShellState()) return false;
    const bool reserve=model_.showDock || model_.showMenuBar;
    if (reserve) WorkArea();
    Render();
    return reserve;
}

// 两类重试独立计时。重复渲染、工作区通知不能提前耗尽次数或推迟已安排的重试。
bool App::ShellRetry::Schedule(HWND board) {
    if (pending) return true;
    constexpr UINT delays[]{200,400,700,1200};
    if (!board || attempts>=std::size(delays) || !SetTimer(board,timer,delays[attempts],nullptr)) return false;
    ++attempts;
    pending=true;
    return true;
}

void App::ShellRetry::Cancel(HWND board) {
    if (pending && board) KillTimer(board,timer);
    pending=false;
    attempts=0;
}

void App::ApplyIcons(bool hide) {
    // 桌面图标与任务栏共用一次外壳刷新，也可能在这里归还了先前超时的栏。
    const bool pending=shell_.HasPendingRelease();
    shell_.Apply(model_.HideNativeTaskbar(),hide);
    SyncShellWatch();
    if (pending) SetTimer(board_.hwnd,BarSettled,80,nullptr);
}

void App::ApplyVisibility() {
    // 新分区只能在实际创建成功之后接管桌面图标。重新协商任务栏时不提前隐藏图标。
    const bool icons=model_.showZones && model_.desktopReady && !model_.files.empty() && shell_.IconsHidden();
    const bool hide=model_.HideNativeTaskbar();
    const bool applied=shell_.Apply(hide,icons);
    model_.systemHidden=shell_.TaskbarHidden();
    if (!hide || applied || model_.systemHidden || closing_) taskbarRetry_.Cancel(board_.hwnd);
    else if (!taskbarRetry_.Schedule(board_.hwnd)) {
        taskbarRetry_.Cancel(board_.hwnd);
        model_.Suspend(&Model::hideTaskbar);
        shell_.Apply(false,icons);
        model_.systemHidden=shell_.TaskbarHidden();
        NotifyProblem(L"未能安全接管任务栏，已保留系统任务栏。可在设置中重试。");
    }
    SyncShellWatch();
    SyncStatus();
}

void App::ApplyShell(BarSpace::Update update) {
    SyncDesktop();
    ApplyVisibility();
    if (!hideMs_) hideMs_=std::chrono::duration<double,std::milli>(Clock::now()-started_).count();
    WorkArea(update);
}

void App::DropReservations() {
    // 无法判断哪一条边遮挡了已有应用时，撤下占位。侧栏仍可按需展开。
    SuspendBar(true);
    SuspendBar(false);
    pauseSideSpace_=true;
    stageSpace_.Restore();
    bars_.Restore();
    ApplyVisibility();
    NotifyProblem(L"部分窗口未能适配工作区，已撤下占位并交还系统任务栏。请在设置中重新开启需要的栏。");
}

void App::WorkArea(BarSpace::Update update) {
    ++areas_;
    const auto priorWork=work_,priorDock=dockBounds_;
    const int priorDpi=dpi_;
    dpi_=static_cast<int>(lume::dpi::Window(board_.hwnd));
    if (!dpi_) dpi_=96;
    BOOL animate=TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&animate,0);
    animations_=animate && !GetSystemMetrics(SM_REMOTESESSION);
    clock_.Refresh();
    frameScreen_=nullptr;
    if (!animations_ || !palette_.transparent) stageBackgrounds_.clear();
    if (!animations_) StopTransition();
    model_.displays.clear();
    EnumDisplayMonitors(nullptr,nullptr,monitorList,reinterpret_cast<LPARAM>(&model_.displays));
    std::vector<BarSpace::SideRequest> requests;
    model_.stageDisplays.clear();
    for (size_t i=0;i<model_.displays.size();++i)
        model_.stageDisplays.push_back(StageDisplay::Describe(model_.displays[i],static_cast<int>(i)));
    for (size_t i=0;i<model_.displays.size();++i) {
        const auto screen=model_.displays[i];
        auto* rail=i?RailFor(screen):&rail_;
        const bool pinned=rail?rail->strip.pinned:rail_.strip.pinned;
        if (model_.stageMode && !pauseSideSpace_ && pinned && model_.ReserveStage(i))
            requests.push_back({screen,StageSpace::width,shell_.Anchor(screen),model_.StageOnRight(i)});
    }
    // 若恰在申请后成功归还，按实际状态再申请一次，避免递归进入 WorkArea。
    bool reapplied=false;
    for (;;) {
        reserved_=bars_.Apply(board_.hwnd,barChanged,dpi_,model_.systemHidden,requests,
                              model_.showMenuBar,model_.showDock,update);
        const auto top=bars_.Top(),bottom=bars_.Bottom();
        const bool missingTop=model_.showMenuBar && (bars_.Failed() || IsRectEmpty(&top));
        const bool missingBottom=model_.showDock && (bars_.Failed() || IsRectEmpty(&bottom));
        if (!missingTop && !missingBottom) {
            if (reapplied || !SyncShellState() || (!model_.showDock && !model_.showMenuBar)) break;
            reapplied=true;
            update=BarSpace::Update::Request;
        } else {
            reapplied=false;
            if (missingBottom) SuspendBar(true);
            if (missingTop) SuspendBar(false);
            ApplyVisibility();
            NotifyProblem(missingBottom?L"程序坞未获得可用空间，已交还系统任务栏。可在设置中重试。":
                                        L"顶部菜单栏未获得可用空间，已暂停。可在设置中重试。");
        }
        for (auto& request:requests) request.anchor=shell_.Anchor(request.screen);
    }
    if (!reservedMs_) reservedMs_=std::chrono::duration<double,std::milli>(Clock::now()-started_).count();
    ReadReservations(false);
    SyncSurfaceBounds();
    if (!animations_ || priorDpi!=dpi_ || !EqualRect(&work_,&priorWork) || !EqualRect(&dockBounds_,&priorDock))
        genie_.Stop();
    if (preparing_==Preparing::Ready) {
        SetTimer(board_.hwnd,BarSettled,180,nullptr);
        if (model_.stageMode) SetTimer(board_.hwnd,StageLayout,180,nullptr);
    }
}

bool App::ReadReservations(bool settled) {
    using enum ReservationState;
    std::vector<ReservationState> states;
    if (model_.stageMode) {
        states.resize(model_.stageDisplays.size(),Normal);
        for (size_t i=0;i<states.size();++i) {
            if (!model_.ReserveStage(i)) continue;
            const auto screen=model_.stageDisplays[i].screen;
            const auto* rail=i?RailFor(screen):&rail_;
            const bool pinned=rail?rail->strip.pinned:rail_.strip.pinned;
            if (!pinned) states[i]=Collapsed;
            else if (pauseSideSpace_ || bars_.SideUnavailable(screen)) states[i]=Unavailable;
            else if (!bars_.SideReady(screen)) states[i]=settled?Unavailable:Checking;
            // 迟到的占位已返回成功时仍需等窗口适配，最后一次确认负责同步各屏边界。
            else if (!settled && model_.Reservation(i)!=Normal) states[i]=Checking;
        }
    }
    if (model_.reservations==states) return false;
    model_.reservations=std::move(states);
    return true;
}

void App::SyncSurfaceBounds() {
    stageSpace_.Reconcile(bars_);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&monitor);
    work_=monitor.rcWork;
    // 外部应用遵循系统工作区。预览、菜单和程序坞按未预留侧栏时的宽度定位。
    model_.stageInsetLeft=model_.stageInsetRight=0;
    const auto primary=model_.displays.empty()?nullptr:model_.displays.front();
    const auto side=bars_.Side(primary);
    if (!IsRectEmpty(&side)) {
        const int sideW=MulDiv(side.right-side.left,96,dpi_);
        if (bars_.Right(primary)) {
            work_.right=side.right;
            if (model_.stageMode && model_.ReserveStage(0)) model_.stageInsetRight=sideW;
        } else {
            work_.left=side.left;
            if (model_.stageMode && model_.ReserveStage(0)) model_.stageInsetLeft=sideW;
        }
    }
    menuBounds_=bars_.Top();
    dockBounds_=bars_.Bottom();
    // 两条栏分别采用协商结果。未就绪的栏不允许覆盖已有窗口。
    if (!IsRectEmpty(&menuBounds_)) work_.top=menuBounds_.bottom;
    if (!IsRectEmpty(&dockBounds_)) work_.bottom=dockBounds_.top;
    model_.width=MulDiv(work_.right-work_.left,96,dpi_);
    model_.height=MulDiv(work_.bottom-work_.top,96,dpi_);
    model_.dockBottom=model_.showDock?MulDiv(dockBounds_.bottom-work_.top,96,dpi_):0;
    model_.barHeight=IsRectEmpty(&menuBounds_)?0:MulDiv(menuBounds_.bottom-menuBounds_.top,96,dpi_);
    CreateRails();
    RefreshSettings();
}

void App::SetStageEnabled(bool enabled) {
    if (!model_.SetPreference(&Model::stageMode,enabled)) return;
    if (enabled!=stage_.Enabled()) SyncStageEnabled(enabled);
    Changed(false);
    UpdateStageSpace();
}
void App::SyncStageEnabled(bool enabled) {
    desktopRevealed_=false;
    pauseSideSpace_=false;
    desktopTap_={};
    StopTransition();
    ClearPreviews();
    EachRail([&](Surface& s){s.strip.open=enabled;s.strip.pinned=true;});
    if (enabled) {
        railKey_=!!RegisterHotKey(board_.hwnd,2,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,'W');
    } else {
        if (railKey_) UnregisterHotKey(board_.hwnd,2);
        railKey_=false;
        for (auto id:{DesktopSettled,StageLayout,FullscreenSettled,StartupSideCheck,TrayFocusCheck}) KillTimer(board_.hwnd,id);
        parkResults_={};
        stageSpace_.Restore();
        stageBackgrounds_.clear();
    }
    stage_.SetEnabled(enabled);
    if (enabled) RefreshGlass();
}

void App::SetBarEnabled(bool dock,bool enabled) {
    if (!model_.SetPreference(dock?&Model::showDock:&Model::showMenuBar,enabled)) return;
    SyncBarRunning(dock);
    Changed(false);
    ApplyShell();
    RefreshGlass();
    RefreshWindows();
}

void App::SuspendBar(bool dock) {
    const auto key=dock?&Model::showDock:&Model::showMenuBar;
    if (!(model_.*key)) return;
    model_.Suspend(key);
    SyncBarRunning(dock);
}
void App::SyncBarRunning(bool dock) {
    if (dock) {
        if (model_.showDock) LoadPinIcons();
        else {taskMenu_.canceled=true;StackDownloads(false);HideDock(dock_);SyncTabs({});}
    }
    SyncStatus();
    if (!model_.showDock && !model_.showMenuBar) reveal_.Restore();
}

void App::SyncStatus() {
    if (closing_ || preparing_!=Preparing::Ready || !bar_.hwnd) return;
    if (model_.showDock!=alerts_.Running()) {
        if (model_.showDock) alerts_.Start(board_.hwnd);
        else {
            KillTimer(board_.hwnd,DockAlertRefresh);
            alerts_.Stop();
        }
    }
    const auto next=model_.showMenuBar?StatusLocation::Top:
        model_.StatusAtDock()?StatusLocation::Bottom:StatusLocation::Hidden;
    if (statusLocation_==next) return;
    const auto previous=std::exchange(statusLocation_,next);
    if (previous!=StatusLocation::Hidden) {
        Calendar(false);
        Control(false);
        TrayPanel(false);
        bar_.pointer.pressed=-1;
        SetHot(bar_,-1);
        if (rightPress_.surface==&bar_ || rightPress_.surface==&trayPanel_) rightPress_={};
        ShowWindow(bar_.hwnd,SW_HIDE);
        lastTrayId_=0;
        trayDouble_=false;
        bluetoothMenu_.Cancel();
    }
    if (next==StatusLocation::Hidden) {
        statusService_.Stop();
        model_.status={};
        KillTimer(board_.hwnd,TrayStart);
        KillTimer(board_.hwnd,TrayRefresh);
        trayScheduled_=trayPending_=false;
        pendingBattery_.reset();
        trayService_.Stop();
        for (const auto& item:model_.trayItems) if (item.icon) fonts_.icons.erase(item.icon);
        model_.trayItems.clear();
        trayRead_=0;
    } else {
        // 迁移时保留已有托盘快照和订阅，避免窗口切换时图标短暂消失。
        if (previous==StatusLocation::Hidden) {
            SetTimer(board_.hwnd,TrayStart,100,nullptr);
            statusService_.Start(board_.hwnd,statusChanged);
        }
        else if (trayPending_) UpdateTray();
        UpdateBattery(BatteryState::Read());
    }
    ClockTick();
}

void App::UpdateStageSpace() {
    WorkArea();
    RefreshWindows();
    AutoRails();
}

void App::SetReserve(size_t index,bool enable) {
    if (!stage_.Enabled() || index>=model_.stageDisplays.size() || !model_.stageDisplays[index].key) return;
    const bool changed=model_.ReserveStage(index)!=enable;
    if (changed) {
        if (!model_.ToggleReserve(index)) return;
        Changed(false);
    } else if (!enable || (model_.Reservation(index)==ReservationState::Normal &&
               bars_.SideReady(model_.stageDisplays[index].screen))) return;
    if (enable) {
        pauseSideSpace_=false;
        if (auto* s=RailFor(model_.stageDisplays[index].screen)) {
            s->strip.pinned=true;
            ArmRail(*s,true);
        }
    }
    UpdateStageSpace();
}

void App::SetStageSide(size_t index,StageSide side) {
    const bool before=model_.StageOnRight(index);
    if (!model_.SetStagePosition(index,side)) return;
    Changed(false);
    if (before==model_.StageOnRight(index)) return;
    auto* rail=RailFor(model_.stageDisplays[index].screen);
    if (!rail || !rail->hwnd) return;
    if (stage_.Enabled() && rail->strip.pinned && model_.ReserveStage(index)) UpdateStageSpace();
    else {
        // 没有占位时，仅重排本屏的预览。切换位置不改变展开、常驻和全屏预留偏好。
        RenderRail(*rail,true);
        if (!index) RenderZones();
        AutoRails();
    }
}

// 系统回调在注册线程上执行，聚合同一操作引发的一组变化，不轮询。
void CALLBACK App::OnEvent(HWINEVENTHOOK,DWORD event,HWND hwnd,LONG object,LONG child,DWORD,DWORD time) {
    if (!owner || !hwnd || owner->closing_) return;
    if (event==EVENT_OBJECT_SELECTION) {
        const auto browser=owner->browser_.handle;
        if (browser && (hwnd==browser || GetAncestor(hwnd,GA_ROOT)==browser) && GetForegroundWindow()==browser)
            SetTimer(owner->board_.hwnd,RecordTab,360,nullptr);
        return;
    }
    const auto& model=owner->model_;
    if (!model.showDock && !model.showMenuBar && !model.stageMode && !model.showZones &&
        !owner->active_ && !owner->mission_.Active()) return;
    if (event==EVENT_SYSTEM_CAPTURESTART) {
        // 桌面已在前台时，另一个屏幕的桌面列表可能只发送子控件的捕获消息。
        if (owner->desktopFront_ && owner->stage_.Enabled() &&
            GetAncestor(hwnd,GA_ROOT)==GetForegroundWindow() && owner->windows_.IsDesktopForeground())
            owner->RememberDesktopTap(time);
        return;
    }
    if (object!=OBJID_WINDOW || child!=CHILDID_SELF) return;
    if (event==EVENT_OBJECT_SHOW && owner->bluetoothMenu_.Shown(hwnd,time)) ++owner->trayMenusPlaced_;
    ++owner->events_;
    if (event==EVENT_OBJECT_NAMECHANGE) {
        ++owner->names_;
        // 只在浏览器切页稳定后更新前台快照。已知窗口标题变动就地同步，不枚举全桌面。
        if (owner->browser_.handle==hwnd && GetForegroundWindow()==hwnd)
            SetTimer(owner->board_.hwnd,RecordTab,360,nullptr);
        if (std::find(owner->model_.order.begin(),owner->model_.order.end(),hwnd)!=owner->model_.order.end()) {
            wchar_t name[1024]{};
            if (GetWindowTextW(hwnd,name,1024)) {
                for (auto* list:{&owner->model_.windows,&owner->model_.otherWindows})
                    for (auto& a:*list) if (a.handle==hwnd && a.title!=name) a.title=name;
            }
            return;
        }
    }
    if (event==EVENT_OBJECT_SHOW) ++owner->shows_;
    if (event==EVENT_OBJECT_LOCATIONCHANGE) ++owner->moves_;
    if (event==EVENT_SYSTEM_FOREGROUND) {
        ++owner->focuses_;
        const bool desktop=owner->windows_.IsDesktopForeground();
        if (!desktop) {
            owner->desktopTap_={};
            // 切回普通应用时消耗主键状态残留位，避免之后短暂失焦叠加鼠标移动误判为点击桌面。
            (void)GetAsyncKeyState(VK_LBUTTON);
            (void)GetAsyncKeyState(VK_RBUTTON);
        }
        if (desktop && hwnd==GetForegroundWindow()) owner->RememberDesktopTap(time);
        if (desktop || owner->desktopFront_ || (owner->stage_.Enabled() && hwnd==GetForegroundWindow()))
            owner->QueueRefresh(true);
    }
    if (event==EVENT_OBJECT_CLOAKED || event==EVENT_OBJECT_UNCLOAKED) ++owner->cloaks_;
    if ((event==EVENT_OBJECT_SHOW && owner->shell_.Interested(hwnd)) ||
        (event==EVENT_OBJECT_HIDE && owner->shell_.InterestedBar(hwnd))) {
        // 不在系统回调中跨进程等待。工作区变化时，先让外壳线程撤回它刚显示的任务栏。
        if (!PostMessageW(owner->board_.hwnd,barShown,reinterpret_cast<WPARAM>(hwnd),0))
            SetTimer(owner->board_.hwnd,ShellRefresh,100,nullptr);
        return;
    }
    if (event==EVENT_OBJECT_DESTROY && owner->stageSpace_.Count()) owner->stageSpace_.Forget(hwnd);
    if (event==EVENT_OBJECT_DESTROY && std::ranges::any_of(owner->model_.trayItems,
        [&](const auto& item){return item.IsCallback(hwnd);})) owner->ScheduleTray();
    if (event==EVENT_OBJECT_LOCATIONCHANGE && hwnd!=GetForegroundWindow()) return;
    if (owner->stage_.Enabled() && (event==EVENT_SYSTEM_FOREGROUND || event==EVENT_SYSTEM_MOVESIZEEND ||
        event==EVENT_OBJECT_LOCATIONCHANGE)) SetTimer(owner->board_.hwnd,StageLayout,240,nullptr);
    if (event>=EVENT_OBJECT_CREATE) {
        if (event==EVENT_OBJECT_DESTROY || event==EVENT_OBJECT_HIDE || event==EVENT_OBJECT_CLOAKED) {

            const auto& order=owner->model_.order;
            if (std::find(order.begin(),order.end(),hwnd)==order.end()) return;
        } else if (!IsWindowVisible(hwnd) || (GetWindowLongPtrW(hwnd,GWL_STYLE)&WS_CHILD) ||
                   (GetWindow(hwnd,GW_OWNER) && !(GetWindowLongPtrW(hwnd,GWL_EXSTYLE)&WS_EX_APPWINDOW)) ||
                   !GetWindowTextLengthW(hwnd) ||
                   (GetWindowLongPtrW(hwnd,GWL_EXSTYLE)&(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW))) return;
    }
    owner->QueueRefresh();
}

// 浏览器在同一窗口切换全屏时，不一定发出前台切换事件。
// 只订阅前台线程的尺寸变化，避免监听其他进程的滚动与布局。
void App::WatchForeground() {
    DWORD process{};
    DWORD thread=GetWindowThreadProcessId(GetForegroundWindow(),&process);
    if (process==GetCurrentProcessId() || desktopFront_) thread=0;
    if (thread==foregroundThread_) return;
    if (resizeHook_) UnhookWinEvent(resizeHook_);
    foregroundThread_=thread;
    resizeHook_=thread ? SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE,EVENT_OBJECT_LOCATIONCHANGE,
        nullptr,OnEvent,process,thread,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS) : nullptr;
}

void App::QueueRefresh(bool immediate) {
    if (closing_ || !board_.hwnd) return;
    // 允许焦点事件提前一次普通刷新，但连续切换不能一直推迟已经安排的刷新。
    const UINT delay=immediate?12:42;
    const auto due=GetTickCount64()+delay;
    if (refreshQueued_ && refreshDue_<=due) return;
    if (!SetTimer(board_.hwnd,WindowsRefresh,delay,nullptr)) return;
    refreshQueued_=true;
    refreshDue_=due;
}

bool App::DesktopTap::Recent(DWORD now,DWORD eventTime,SHORT primary,bool other,
                             bool inputKnown,DWORD lastInput) {
    if (other || now-eventTime>120) return false;
    if (primary&0x8000) return true;
    // 极短点击可能先松手再收到外壳通知。收紧松手后的时钟窗口，避免后续鼠标掠过误判。
    return (primary&1) && inputKnown && (lastInput-eventTime<=45 || eventTime-lastInput<=16);
}

void App::RememberDesktopTap(DWORD eventTime) {
    // 只在外壳获得前台或鼠标捕获时查询一次。菜单、键盘切换、修饰键操作和程序失焦不构成桌面点击。
    if (!stage_.Enabled() || !model_.parkOnDesktop || switchingSpace_ || menuOpen_ || drag_.source || mission_.Active() || closing_) return;
    const bool swapped=GetSystemMetrics(SM_SWAPBUTTON)!=0;
    const auto button=GetAsyncKeyState(swapped?VK_RBUTTON:VK_LBUTTON);
    const bool other=(GetAsyncKeyState(swapped?VK_LBUTTON:VK_RBUTTON)&0x8000) ||
                     (GetAsyncKeyState(VK_MBUTTON)&0x8000) ||
                     (GetAsyncKeyState(VK_LWIN)&0x8000) || (GetAsyncKeyState(VK_RWIN)&0x8000) ||
                     (GetAsyncKeyState(VK_MENU)&0x8000) || (GetAsyncKeyState(VK_CONTROL)&0x8000) ||
                     (GetAsyncKeyState(VK_ESCAPE)&0x8000);
    LASTINPUTINFO input{sizeof(input)};
    const bool known=!(button&0x8000) && (button&1) && GetLastInputInfo(&input);
    if (!DesktopTap::Recent(GetTickCount(),eventTime,button,other,known,input.dwTime)) {
        Diagnostics::LogDecision("desktop_tap","tap_reject",other?"modifier_or_other_key":"stale_or_unpressed");
        return;
    }
    POINT point{};
    if (!GetCursorPos(&point)) return;
    // 指针位于程序坞底栏或顶栏预留区时，不得当作空白桌面点击收起前台。
    if ((!IsRectEmpty(&dockBounds_) && PtInRect(&dockBounds_,point)) ||
        (!IsRectEmpty(&menuBounds_) && PtInRect(&menuBounds_,point))) {
        Diagnostics::LogDecision("desktop_tap","tap_reject","in_bar_bounds");
        return;
    }
    const auto screen=WindowService::DesktopPoint(point);
    const auto shell=GetForegroundWindow();
    if (!screen || !windows_.IsDesktopForeground(shell)) {
        Diagnostics::LogDecision("desktop_tap","tap_reject","not_blank_desktop");
        return;
    }
    desktopTap_={shell,screen,eventTime,point,true};
    QueueRefresh(true);
}


void App::ChangeSpace() {
    if (menuOpen_) {
        spacePending_=true;
        EndMenu();
        return;
    }
    spacePending_=false;
    desktopRevealed_=false;
    ++spaceReads_;
    auto next=windows_.CurrentDesktop();
    if (next==space_) return;
    if (next.id!=space_.id) {
        KillTimer(board_.hwnd,TrayFocusCheck);
        KillTimer(board_.hwnd,SnapSettled);
        KillTimer(board_.hwnd,RestoreCheck);
        restoring_={};
        dockPreview_.Hide();
        SyncTabs({});
        dockThumbnails_.Clear();
        dockDirty_=true;
        stage_.EndTraySwitch();
        mission_.Close();
        genie_.Stop();
        bluetoothMenu_.Cancel();
        desktopTap_={};
        if (drag_.source) EndDrag(true);
        if (input_.worker.joinable()) {
            input_.canceled=true;
            if (auto h=input_.dialog.load()) PostMessageW(h,WM_CLOSE,0,0);
        }
        StackDownloads(false);
        Control(false);
        Calendar(false);
        TrayPanel(false);
        ClearPreviews();
        StopTransition();
        // Windows 11 允许每个虚拟桌面设置不同壁纸；切换桌面时先清空旧转场底图，并延时刷新新桌面壁纸。
        stageBackgrounds_.clear();
        SetTimer(board_.hwnd,GlassRefresh,160,nullptr);
        active_=false;
        SyncDesktop();
        framedWindow_={};
        dock_.motion.Clear();
        model_.recent.clear();
        model_.selectedFile.clear();
        for (auto s:{&board_,&rail_,&dock_,&bar_,&control_}) windows_.EnsureCurrentDesktop(s->hwnd,next);
        for (auto* edge:{&leftEdge_,&rightEdge_})
            if (edge->hwnd) windows_.EnsureCurrentDesktop(edge->hwnd,next);
        for (auto& [id,s]:zones_) windows_.EnsureCurrentDesktop(s->hwnd,next);
        for (auto& [screen,s]:sideRails_) windows_.EnsureCurrentDesktop(s->hwnd,next);
        if (downloads_.hwnd) windows_.EnsureCurrentDesktop(downloads_.hwnd,next);
        if (calendar_.hwnd) windows_.EnsureCurrentDesktop(calendar_.hwnd,next);
        if (trayPanel_.hwnd) windows_.EnsureCurrentDesktop(trayPanel_.hwnd,next);
        switchingSpace_=true;
        SetTimer(board_.hwnd,ForegroundSettled,260,nullptr);
    }
    space_=std::move(next);
    model_.desktopName=space_.Label();
    model_.desktopIndex=space_.index;
    model_.desktopCount=space_.count;
    RefreshWindows();
}

void App::RefreshWindows(bool force,bool verifyFocus) {
    if (parkResults_.Pending()) {
        parkResults_.Observe();
        if (!parkResults_.Pending()) KillTimer(board_.hwnd,DesktopSettled);
    }
    KillTimer(board_.hwnd,WindowsRefresh);
    refreshQueued_=false;
    if (preparing_!=Preparing::Ready || drag_.source || menuOpen_) return;
    if (mission_.Active()) {mission_.CheckSources();return;}
    // 预览层在前台时推迟了分区、程序坞和状态栏的重绘，取消预览时也要补一次。
    if (refreshAfterMission_) {force=true;refreshAfterMission_=false;}
    const auto fg=GetForegroundWindow();
    if (fg!=lastForeground_) {
        lastForeground_=fg;
        if (shell_.NeedsBarRepair() && SyncShellState()) {
            if (model_.showDock || model_.showMenuBar) WorkArea();
            force=true;
        }
        if (alerts_.Running() &&
            alerts_.Shell(model_,HSHELL_WINDOWACTIVATED,DockAlertService::Inspect(model_,fg),{},Clock::now()))
            dockDirty_=true;
    }
    const bool keepDesktop=desktopFront_ && (fg==control_.hwnd || fg==calendar_.hwnd || fg==downloads_.hwnd ||
        fg==bar_.hwnd || fg==trayPanel_.hwnd || fg==dock_.hwnd ||
        std::ranges::any_of(zones_,[&](auto& pair){return fg==pair.second->hwnd;}));
    const bool shellFocused=windows_.IsDesktopForeground(fg);
    const bool nowDesktop=keepDesktop || shellFocused;
    const auto click=desktopTap_;
    desktopTap_={};
    auto clicked=shellFocused && stage_.Enabled() && model_.parkOnDesktop && !switchingSpace_ && !active_
        ? click.Match(fg,GetTickCount()) : nullptr;
    if (clicked && click.hasPoint) {
        POINT nowPoint{};
        if (!GetCursorPos(&nowPoint) || !DesktopTap::Steady(click.point,nowPoint) ||
            WindowService::DesktopPoint(nowPoint)!=clicked) {
            Diagnostics::LogDecision("desktop_tap","tap_reject","cursor_drift_or_covered");
            clicked=nullptr;
        }
    }
    const bool nativeFull=windows_.IsFullScreen();
    const auto current=fg?MonitorFromWindow(fg,MONITOR_DEFAULTTONULL):nullptr;
    const auto side=bars_.Side(current);
    auto result=StageSpace::Result::Native;
    if (stage_.Enabled() && current && !IsRectEmpty(&side) && !shellFocused && !switchingSpace_ && !active_ &&
        (nativeFull || stageSpace_.Count())) {
        DWORD pid{};
        if (GetWindowThreadProcessId(fg,&pid) && pid!=GetCurrentProcessId() && fg==GetForegroundWindow())
            result=stageSpace_.Fit(fg,pid,current,side,nativeFull,bars_.Right(current));
    }
    if (result==StageSpace::Result::Pending) SetTimer(board_.hwnd,FullscreenSettled,stageSpace_.RecheckDelay(fg),nullptr);
    else KillTimer(board_.hwnd,FullscreenSettled);
    const bool fitted=result==StageSpace::Result::Fitted;
    const auto screen=nativeFull || fitted ? current : nullptr;
    const bool fullscreen=screen==MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
    const bool surfaceChange=nowDesktop!=desktopFront_ || screen!=fullScreenMonitor_ || fitted!=fullScreenFitted_;
    if (screen && !fitted && (screen!=fullScreenMonitor_ || fullScreenFitted_) && !active_) {
        StopTransition(screen);
        // 允许覆盖侧栏的全屏窗口只保留感应条，悬停仍可临时查看应用。
        if (auto* s=RailFor(screen)) {
            ArmRail(*s,false);
            s->strip.slide.duration=0;
        }
    }
    fullScreenFitted_=fitted;
    fullScreenMonitor_=screen;
    if (nowDesktop && !desktopFront_) model_.selectedFile.clear();
    desktopFront_=nowDesktop;
    fullScreen_=fullscreen;
    WatchForeground();
    ++snapshots_;
    std::vector<WindowItem> others;
    auto next=windows_.Snapshot(model_.showDock && model_.dockDesktops && space_.count!=1?&others:nullptr);
    if (stage_.Enabled() && fg!=GetForegroundWindow()) QueueRefresh(true);
    stage_.MarkParked(next,space_.id);
    // 自己的日历等临时面板获得焦点时，保留其下方的应用身份和侧栏筛选。
    if (fg && (fg==control_.hwnd || fg==calendar_.hwnd || fg==downloads_.hwnd || fg==trayPanel_.hwnd) && !active_) {
        for (const auto& old:model_.windows) if (old.isActive && !old.isMinimized) {
            for (auto& w:next) if (w.Identity()==old.Identity() && !w.isMinimized)
                w.isActive=true;
            break;
        }
    }
    const auto focus=std::ranges::find_if(next,[](const auto& item){return item.isActive && !item.isMinimized;});
    model_.PreserveFront(next,clicked,switchingSpace_);
    if (desktopRevealed_ && (active_ || (!parkResults_.Pending() && focus!=next.end())))
        desktopRevealed_=false;
    const auto priorWindow=framedWindow_;
    const auto priorRect=lastFrame_;
    const bool transient=focus!=next.end() && !focus->stageEligible;
    if (focus!=next.end() && !transient && !IsIconic(focus->handle)) {
        RECT bounds{};
        if ((SUCCEEDED(DwmGetWindowAttribute(focus->handle,DWMWA_EXTENDED_FRAME_BOUNDS,&bounds,sizeof(bounds))) ||
             GetWindowRect(focus->handle,&bounds)) && !IsRectEmpty(&bounds)) {
            framedWindow_=focus->Identity();
            lastFrame_=bounds;
        }
    }
    const bool returning=missionReturn_.Consume(focus!=next.end()?&*focus:nullptr,GetTickCount());
    const bool localChanged=model_.windows!=next;
    const bool watchingBrowser=model_.showDock && model_.tabPreviews && focus!=next.end() &&
        focus->handle==fg && tabs::Supported(*focus);
    if (localChanged || force || browser_.handle!=(watchingBrowser?fg:nullptr)) SyncTabs(next);
    const bool remoteChanged=model_.otherWindows!=others;
    const bool canFocus=stage_.Enabled() && !switchingSpace_ && (!screen || fitted) && !active_ &&
                        !nowDesktop && !parkResults_.Pending() && focus!=next.end() && focus->handle==fg;
    auto applyFocus=[&](const std::vector<WindowItem>& items) {
        stage_.Focus(items,fg,space_.id);
        if (const auto delay=stage_.SnapDelay()) SetTimer(board_.hwnd,SnapSettled,delay,nullptr);
        else KillTimer(board_.hwnd,SnapSettled);
    };
    if (!force && !dockDirty_ && !surfaceChange && !clicked && !localChanged && !remoteChanged) {
        // 可调度状态（如暂时置顶、禁用或弹窗关闭）不一定会改变窗口列表。
        if (verifyFocus && canFocus) applyFocus(next);
        return;
    }
    if (remoteChanged) dockDirty_=true;
    if (localChanged) {
        if (trayRead_ && !switchingSpace_ && model_.ApplicationsChanged(next)) ScheduleTray();
        previewsDirty_=dockDirty_=true;
        for (const auto& old:model_.windows) {
            if (!old.icon) continue;
            const bool kept=std::ranges::any_of(next,[&](const auto& w){
                return w.icon==old.icon && w.iconOwner==old.iconOwner;
            });
            if (!kept) fonts_.icons.erase(old.icon);
        }
    }
    WindowIdentity previous{};
    RECT previousFrame{},arrival{};
    bool wasMinimized=false;
    const auto target=focus==next.end()?nullptr:focus->handle;
    if (!transient && !returning && stage_.Enabled() && animations_ && model_.stageAnimations &&
        !switchingSpace_ && (!screen || fitted) && !active_) {
        const auto local=clicked?clicked:target?focus->monitor:nullptr;
        for (const auto& item:model_.windows) {
            if (item.stageEligible && (item.isActive || (clicked && item.stillOnStage && item.Identity()==priorWindow)) &&
                (!local || item.monitor==local) && !item.isMinimized && item.handle!=target) {
                previous=item.Identity();
                if (priorWindow==previous) previousFrame=priorRect;
            }
            if (target && item.Identity()==focus->Identity() && !item.isActive) {
                wasMinimized=item.isMinimized;
                arrival=item.isMinimized && !item.stageParked?MinimizedIcon(item.handle):CardFor(item);
            }
        }
        if (local && stage_.Enabled()) {
            if (const auto* top=model_.FrontOn(local);top && top->handle!=target && top->Identity()!=previous) {
                previous=top->Identity();
                previousFrame={};
                if (priorWindow==previous) previousFrame=priorRect;
            }
        }
    }
    // 以系统确认的最小化为准，涵盖标题栏按钮、快捷键、程序坞菜单和微光设置。
    int shrinking=localChanged && !active_ && !switchingSpace_ && !fullscreen && !clicked &&
                  !parkResults_.Pending()?model_.NewlyMinimized(next):-1;
    RECT shrinkFrame{};
    if (shrinking>=0) {
        const auto& app=next[shrinking];
        if (reveal_.Holds(app,space_.id)) shrinking=-1;
        else if (app.Identity()==priorWindow) shrinkFrame=priorRect;
    }
    model_.SetWindows(std::move(next),std::move(others));
    alerts_.Reconcile(model_);
    if (localChanged) dockPreview_.Refresh(model_);
    if (shrinking>=0) model_.RevealMinimized(shrinking);
    if (dockDirty_) palette_.art.Retain(model_);
    model_.desktopAction=reveal_.Next(model_.windows,space_.id,stage_.Enabled());
    if (IsWindowVisible(control_.hwnd)) Position(control_,model_.Control());
    if (!switchingSpace_ && (!screen || fitted) && !active_) {
        if (clicked && !target && space_.id!=GUID{} && space_.id==windows_.CurrentDesktop().id) {
            ++desktopTaps_;
            if (stage_.ParkDesktop(model_.windows,clicked,space_.id,fg,GetForegroundWindow,&parkResults_)) {
                ++desktopParks_;
                SetTimer(board_.hwnd,DesktopSettled,380,nullptr);
                QueueRefresh();
                SetTimer(board_.hwnd,StageLayout,240,nullptr);
            }
        }
        if (canFocus) applyFocus(model_.windows);
        if (shrinking<0 && (previous.handle || wasMinimized)) AnimateStageChange(previous,previousFrame,arrival,wasMinimized);
    }
    Render(force || surfaceChange);
    if (shrinking>=0) AnimateMinimize(shrinking,shrinkFrame);
}

void App::DesktopScanFailed() {
    const bool initial=!model_.desktopReady;
    model_.desktopReady=false;
    scanAgain_=false;
    if (!watchingFiles_) {scanFailed_=true;return;}
    // 登录初期，重定向的桌面目录可能稍后才就绪。只补读首份快照，期间保留系统图标。
    if (initial && model_.showZones && !active_ && !closing_ && board_.hwnd &&
        startupScanRetries_<std::size(startupScanDelays) && Clock::now()-started_<std::chrono::seconds(12) &&
        SetTimer(board_.hwnd,FileRefresh,startupScanDelays[startupScanRetries_],nullptr)) {
        ++startupScanRetries_;
        desktopDirty_=true;
        return;
    }
    model_.Suspend(&Model::showZones);
    active_=false;
    SyncDesktop();
    ApplyVisibility();
    for (auto& [id,zone]:zones_) ShowWindow(zone->hwnd,SW_HIDE);
    ShowWindow(board_.hwnd,SW_HIDE);
    NotifyProblem(L"无法完整读取个人或公共桌面，已保留系统图标和原布局。可在设置中重试。");
    RefreshSettings();
}

void App::ScanFiles() {
    if (closing_) return;
    if (worker_.joinable()) { scanAgain_=true; return; }
    zoneRetry_.Cancel(board_.hwnd);
    ++scans_;
    KillTimer(board_.hwnd,FileRefresh);
    desktopDirty_=scanFailed_=scanComplete_=false;
    scanningIcons_=watchingFiles_;
    if (!StartWorker(worker_,[this,icons=scanningIcons_] {
        auto hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        try {pendingFiles_=desktop_.Snapshot(icons,&scanComplete_);}
        catch (...) {scanComplete_=false;pendingFiles_.clear();}
        if (SUCCEEDED(hr)) CoUninitialize();
        PostMessageW(board_.hwnd,filesReady,0,0);
    })) DesktopScanFailed();
}

int App::IndexAt(const Surface& s,POINT p) const {
    if (s.view==View::Rail && !s.layout.collapsed) return s.strip.Hit(p);
    if (s.view==View::DockEdge) {
        RECT rect{};
        return GetClientRect(s.hwnd,&rect) && PtInRect(&rect,p) && !s.layout.buttons.empty()?0:-1;
    }
    int dpi=s.Scale(dpi_);
    int y=MulDiv(p.y,96,dpi);
    if (s.view==View::Dock) y=std::min(y,s.layout.viewport.bottom()-3);
    int x=MulDiv(p.x,96,dpi);
    // 分数缩放下，客户区内最后一个物理像素可能被舍入到逻辑边界外。
    if (s.view==View::Zone) {
        RECT client{};
        if (!GetClientRect(s.hwnd,&client) || !PtInRect(&client,p)) return -1;
        x=std::min(x,s.layout.bounds.w-1);
        y=std::min(y,s.layout.bounds.h-1);
    }
    if (s.view==View::Dock && !model_.minimized.empty())
        return s.layout.Hit(x,y,s.glass.PreviewAlertAt(p));
    return s.layout.Hit(x,y);
}
void App::SetHot(Surface& s,int index) {
    if (s.pointer.hot==index) return;
    bool keepPreview=false;
    if (&s==&dock_ && size_t(index)<s.layout.buttons.size() && dockPreview_.Window()) {
        const auto& b=s.layout.buttons[index];
        if (b.action==Action::Switch || b.action==Action::RestoreWindow) {
            const auto* item=model_.DockItem(b.index);
            keepPreview=item && item->Identity()==dockPreview_.Source();
        }
        if (!keepPreview) dockPreview_.Hide();
        else previewLeaveAt_=0;
    }
    auto t=tooltip(board_.hwnd);
    SendMessageW(tip_,TTM_TRACKACTIVATE,FALSE,reinterpret_cast<LPARAM>(&t));
    KillTimer(board_.hwnd,TipDelay);
    const int previous=s.pointer.hot;
    s.pointer.hot=index;
    if (s.view==View::DockEdge) return;
    if (!keepPreview && index>=0 && s.view!=View::Rail && s.view!=View::Calendar && s.view!=View::Control)
        SetTimer(board_.hwnd,TipDelay,s.view==View::Zone?630:320,nullptr);
    if (s.view==View::Dock) {
        auto arrow=[&](int i){return i>=0 && size_t(i)<s.layout.buttons.size() && s.layout.buttons[i].icon.w==0;};
        if (!arrow(index) && !arrow(previous)) return;
    }
    if (TraySurface(s.view) || s.view==View::Zone || s.view==View::Board) {
        for (auto n:{previous,index}) if (n>=0 && size_t(n)<s.layout.buttons.size()) {
            const auto& button=s.layout.buttons[n];
            if (button.action==Action::Move || button.action==Action::Resize) continue;
            RedrawButton(s,n);
        }
        return;
    }
    InvalidateRect(s.hwnd,nullptr,FALSE);
}

void App::Move(Surface& s,POINT p) {
    if (drag_.source==&s) {
        GetCursorPos(&p);
        DragMotion(p);
        return;
    }
    const bool entering=!s.tracking;
    if (entering) {
        TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,s.hwnd,0};
        s.tracking=!!TrackMouseEvent(&tracking);
    }
    if (s.view==View::Rail && s.layout.collapsed && (entering || s.edgeLatched)) {
        // 窗口在静止的光标下重新收起也会产生移动消息。只有真正移入才再次触发。
        POINT at=p;
        ClientToScreen(s.hwnd,&at);
        if (!s.edgeLatched || at.x!=s.edgeAt.x || at.y!=s.edgeAt.y) {
            s.edgeLatched=false;
            SetTimer(s.hwnd,RailHover,36,nullptr);
        }
    }
    if (s.view==View::Rail) KillTimer(s.hwnd,RailLeave);
    int i=IndexAt(s,p);
    if (s.view==View::Dock && s.pointer.pressed<0) AimDock(s,&p);
    if (TraySurface(s.view) && i>=0 && i!=s.pointer.hot && GetTickCount64()-trayRead_>8000) {
        auto action=s.layout.buttons[i].action;
        if (action==Action::Tray || action==Action::TrayMore) {
            trayRead_=GetTickCount64();
            trayService_.Refresh();
        }
    }
    SetHot(s,i);
    LPCWSTR cursor=IDC_ARROW;
    if (i>=0) {
        auto a=s.layout.buttons[i].action;
        cursor=a==Action::Resize?ZoneResizeCursor(s.layout.buttons[i].index):a==Action::Move?IDC_SIZEALL:IDC_HAND;
    }
    SetCursor(LoadCursorW(nullptr,cursor));
}

void App::Scroll(Surface& s,int step) {
    if (!step || drag_.source) return;
    if (s.view==View::Calendar) {MoveMonth(step);return;}
    if (s.view==View::Zone && s.layout.collapsed) {
        const auto it=model_.zones.find(s.layout.zone);
        if (it==model_.zones.end()) return;
        auto& z=it->second;
        if (z.Browse(step)) {
            KillTimer(board_.hwnd,TipDelay);
            auto t=tooltip(board_.hwnd);
            SendMessageW(tip_,TTM_TRACKACTIVATE,FALSE,reinterpret_cast<LPARAM>(&t));
            InvalidateRect(s.hwnd,nullptr,FALSE);
        }
        return;
    }
    if (!s.layout.maxOffset) return;
    if (s.view==View::TrayPanel) {
        TrayPanel(true,s.layout.offset+step);
    } else if (s.view==View::Zone) {
        const auto it=model_.zones.find(s.layout.zone);
        if (it==model_.zones.end()) return;
        Zone& z=it->second;
        z.offset+=step*model_.ZoneMetrics().row;
        Position(s,model_.ZoneView(z,s.layout.bounds));
    } else if (s.view==View::Rail) {
        s.strip.offset=std::clamp(s.strip.offset+step,0,s.layout.maxOffset);
        RenderRail(s,false);
    } else if (s.view==View::Dock) {
        model_.firstDock+=step;
        PlaceDock(s,model_.Dock());
    }
}

void App::Changed(bool layout) {
    dirty_=true;
    SetTimer(board_.hwnd,SaveLayout,250,nullptr);
    RefreshSettings();
    if (layout) {
        if (active_) Position(board_,model_.Board());
        RenderZones();
    }
}
void App::Save() {
    if (!dirty_) return;
    if (model_.SettingsReadFailed()) return;
    if (model_.Save(settings_)) dirty_=false;
    else if (!closing_) NotifyBalloon(board_.hwnd,L"未能保存桌面设置",L"请检查本地应用数据目录是否可写。");
}

void App::ScheduleTray() {
    // 同一次应用启动会连续创建窗口和图标，稍候等外壳排好位置再读取，最多每 2.5 秒一次。
    if (closing_ || !model_.HasStatus() || trayScheduled_) return;
    const auto age=GetTickCount64()-trayRead_;
    trayScheduled_=SetTimer(board_.hwnd,TrayRefresh,age<2200?static_cast<UINT>(2500-age):300,nullptr)!=0;
}

void App::RefreshIndicator(Action action) {
    for (Surface* surface:{&bar_,&trayPanel_}) {
        if (!IsWindowVisible(surface->hwnd)) continue;
        auto& buttons=surface->layout.buttons;
        const auto item=std::ranges::find(buttons,action,&Button::action);
        if (item==buttons.end()) continue;
        const int index=int(item-buttons.begin());
        item->tip=model_.StatusTip(action);
        RedrawButton(*surface,index);
        if (surface->pointer.hot==index && IsWindowVisible(tip_)) Timer(TipDelay);
    }
}

void App::UpdateStatus(SystemStatus next) {
    if (closing_ || !model_.HasStatus() || model_.status==next) return;
    const auto before=std::exchange(model_.status,next);
    if (before.network!=next.network || before.bars!=next.bars) RefreshIndicator(Action::Network);
    if (before.bluetooth!=next.bluetooth) RefreshIndicator(Action::Bluetooth);
    if (before.volume!=next.volume || before.muted!=next.muted) RefreshIndicator(Action::Volume);
}

void App::UpdateBattery(BatteryState next) {
    pendingBattery_.reset();
    if (model_.battery==next) return;
    if (model_.battery.Visible()!=next.Visible()) {
        // 接入或移除电池会改变托盘容量。按住图标时，先让本次点击完成。
        if (menuOpen_ || bar_.pointer.pressed>=0 || trayPanel_.pointer.pressed>=0 ||
            rightPress_.surface==&bar_ || rightPress_.surface==&trayPanel_) {
            pendingBattery_=next;
            trayPending_=true;
            return;
        }
        const auto width=model_.DockWidth();
        model_.battery=next;
        if (IsWindowVisible(bar_.hwnd)) Position(bar_,model_.MenuBar());
        if (width!=model_.DockWidth() && IsWindowVisible(dock_.hwnd)) PlaceDock(dock_,model_.Dock(),true);
        if (IsWindowVisible(trayPanel_.hwnd)) TrayPanel(true,trayPanel_.layout.offset);
        return;
    }
    // 百分比和充电状态不会改变宽度，无需重算托盘或中断按下状态。
    model_.battery=next;
    RefreshIndicator(Action::Battery);
}

void App::ClockTick() {
    SYSTEMTIME time{};
    GetLocalTime(&time);
    const auto& buttons=bar_.layout.buttons;
    const auto clock=std::ranges::find(buttons,Action::Clock,&Button::action);
    if (model_.HasStatus() && clock!=buttons.end()) {
        RedrawButton(bar_,int(clock-buttons.begin()));
    }
    if (calendar_.hwnd && IsWindowVisible(calendar_.hwnd)) InvalidateRect(calendar_.hwnd,nullptr,FALSE);
    if (model_.HasStatus() || model_.autoUpdate)
        SetTimer(board_.hwnd,TimeChanged,(60-time.wSecond)*1000-time.wMilliseconds+40,nullptr);
    else KillTimer(board_.hwnd,TimeChanged);
}

bool App::RequestTaskMenu(POINT at,int index) {
    if (index<0 || size_t(index)>=dock_.layout.buttons.size() || drag_.source || menuOpen_) return false;
    const auto& b=dock_.layout.buttons[index];
    if (b.action!=Action::Switch && b.action!=Action::RestoreWindow && b.action!=Action::LaunchPin &&
        b.action!=Action::Directory) return false;
    auto item=menu::TaskItem(model_,b);
    if (item.isSettings && item.handle==settingsWindow_ && IsSettingsWindow(item.handle)) {
        Menu(at,&dock_,index,true);
        return true;
    }
    if ((!item.handle && item.appName.empty()) || item.processId==GetCurrentProcessId()) return false;
    const bool localOnly=(GetKeyState(VK_SHIFT)&0x8000)!=0;
    if (taskMenu_.worker.joinable()) {
        Menu(at,&dock_,index,true);
        return true;
    }
    // 不在界面线程遍历系统任务栏。仅本次点击可以收到结果，输入变更时作废。
    auto& pending=taskMenu_;
    pending.item=std::move(item);
    pending.at=at;
    pending.index=index;
    pending.foreground=GetForegroundWindow();
    pending.canceled=false;
    if (StartWorker(pending.worker,[this,host=board_.hwnd,localOnly] {
        auto result=RequestTaskbarMenu(taskMenu_.item,&taskMenu_.canceled,localOnly);
        taskMenu_.documents=std::move(result.documents);
        PostMessageW(host,taskMenuReady,result.shown,0);
    })) {
        SetTimer(board_.hwnd,TaskMenuTimeout,850,nullptr);
    } else {
        Menu(at,&dock_,index,true);
    }
    return true;
}

void App::CompleteTaskMenu(bool shown,bool timeout) {
    auto& pending=taskMenu_;
    if (!pending.worker.joinable()) return;
    KillTimer(board_.hwnd,TaskMenuTimeout);
    std::vector<TaskbarDocument> documents;
    if (!timeout) {
        pending.worker.join();
        documents.swap(pending.documents);
    }
    if (pending.canceled.exchange(true) || shown || closing_ || drag_.source || menuOpen_ ||
        !IsWindowVisible(dock_.hwnd) || pending.foreground!=GetForegroundWindow()) return;
    // 调用期间窗口可能退出、换桌面或重新排序。不可将菜单交给同一位置上的新应用。
    const auto& old=pending.item;
    const int i=pending.index;
    if (i<0 || size_t(i)>=dock_.layout.buttons.size()) return;
    const auto item=menu::TaskItem(model_,dock_.layout.buttons[i]);
    if (old.handle==item.handle && old.processId==item.processId && old.exePath==item.exePath &&
        old.appId==item.appId && old.appName==item.appName)
        Menu(pending.at,&dock_,i,true,documents);
}

void App::Timer(UINT_PTR timer) {
    KillTimer(board_.hwnd,timer);
    switch (timer) {
    case ShellDriftCheck:
        if (shell_.NeedsBarRepair()) RecheckShell();
        else SyncShellWatch();
        break;
    case DockAlertRefresh: alerts_.Refresh();break;
    case DockAlertWake: alertFrame_.wake={};AlertChanged();break;
    case ForgetAgentLookup:
        if (agentLookup_) {
            const auto now=GetTickCount64();
            if (now>=agentLookup_->expires) ClearAgentLookup();
            else SetTimer(board_.hwnd,ForgetAgentLookup,UINT(agentLookup_->expires-now),nullptr);
        }
        break;
    case PreviewLeave: CheckPreview();break;
    case QuickSettingsReady: FinishQuickSettings();break;
    case RecordTab:
        if (browser_.handle && browser_.handle==GetForegroundWindow() && browser_.Live() &&
            !closing_ && !switchingSpace_ && !mission_.Active()) tabs_.Observe(browser_);
        break;
    case FullscreenSettled: RefreshWindows(false);break;
    case SnapSettled:
        if (stage_.Enabled() && !switchingSpace_) RefreshWindows(false,true);
        break;
    case DesktopSettled:
        // 极慢应用可能延后最小化。缺少窗口事件时再核对一次，不重发收窗命令。
        if (parkResults_.Pending()) RefreshWindows(false);
        break;
    case WindowsRefresh:
        if (active_ && !menuOpen_ && !drag_.source) {
            DWORD pid{};
            GetWindowThreadProcessId(GetForegroundWindow(),&pid);
            if (pid && (pid!=GetCurrentProcessId() || GetForegroundWindow()==settingsWindow_)) {
                active_=false;
                SyncDesktop();
                Render();
            }
        }
        RefreshWindows(false);
        break;
    case TrayStart:
        if (!model_.HasStatus()) break;
        trayRead_=GetTickCount64();
        trayService_.Start(board_.hwnd,trayChanged,trayInvalidated);
        break;
    case TrayRefresh:
        trayScheduled_=false;
        if (!model_.HasStatus()) break;
        ++trayReloads_;
        trayRead_=GetTickCount64();
        trayService_.Refresh();
        break;
    case TrayFocusCheck:
        // 托盘回调与应用的还原、激活可能分属不同消息队列。只读当前前台，不替应用抢焦点。
        if (!stage_.Enabled() || switchingSpace_ || closing_ || mission_.Active()) {stage_.EndTraySwitch();break;}
        if (trayFocusPass_>=3) break;
        if (++trayFocusPass_<3) SetTimer(board_.hwnd,timer,trayFocusPass_==1?320:600,nullptr);
        RefreshWindows(false,true);
        if (trayFocusPass_==3) stage_.EndTraySwitch();
        break;
    case TrayHide: {
        POINT pt{};
        RECT rect{};
        auto bar=FindWindowW(L"Shell_TrayWnd",nullptr);
        auto flyout=FindWindowW(L"TopLevelWindowForOverflowXamlIsland",nullptr);
        if (shell_.Peeking() && (IsWindowVisible(flyout) || IsWindowVisible(FindWindowW(L"NotifyIconOverflowWindow",nullptr)) ||
            (GetCursorPos(&pt) && GetWindowRect(bar,&rect) && PtInRect(&rect,pt)))) {
            SetTimer(board_.hwnd,TrayHide,1200,nullptr);
        } else {
            if (!shell_.PeekPrimary(false) && shell_.Peeking()) SetTimer(board_.hwnd,TrayHide,1600,nullptr);
            SyncShellWatch();
            Render(false);
            trayService_.Refresh();
        }
        break;
    }
    case GlassRefresh: RefreshGlass();break;
    case TimeChanged:
        // 和分钟变化共用一次唤醒，兼容不发电量通知的驱动。
        if (model_.HasStatus()) UpdateBattery(BatteryState::Read());
        if (model_.HasStatus()) statusService_.Refresh();
        ClockTick();
        if (Clock::now()-started_<std::chrono::seconds(30)) break;
        [[fallthrough]];
    case FirstUpdate:
        if (model_.autoUpdate && !updatePrompt_ && updates_.Check(true)) RefreshUpdate();
        break;
    case HealthSettled:
        KillTimer(board_.hwnd,HealthSettled);
        if (!closing_ && !profile_) Diagnostics::Instance().MarkHealthy();
        break;
    case SaveLayout: Save(); break;
    case DesktopChanged: ChangeSpace(); break;
    case ForegroundSettled:
        switchingSpace_=false;
        RefreshWindows();
        SetTimer(board_.hwnd,StageLayout,60,nullptr);
        break;
    case RestoreCheck: {
        const auto target=restoring_;
        restoring_={};
        if (!switchingSpace_ && target.handle && target.Live()) {
            if (!IsIconic(target.handle)) windows_.Recover(target.handle);
            // 部分窗口只处理了系统菜单命令，没有发出完整的还原通知。按实况刷新，
            // 未成功时保留入口供再次选择，不在用户已经切走后重复激活。
            RefreshWindows(false,true);
        }
        break;
    }
    case TaskMenuTimeout: CompleteTaskMenu(false,true);break;
    case StartupCheck: CheckStartup();break;
    case ZoneIconsRetry:
    case TaskbarRetry: {
        auto& retry=timer==ZoneIconsRetry?zoneRetry_:taskbarRetry_;
        if (!retry.pending || closing_) break;
        if ((drag_.source || menuOpen_ || mission_.Active() || preparing_!=Preparing::Ready) &&
            SetTimer(board_.hwnd,timer,180,nullptr)) break;
        retry.pending=false;
        if (timer==ZoneIconsRetry) RenderZones();
        else {
            const bool hidden=model_.systemHidden;
            ApplyVisibility();
            if (hidden!=model_.systemHidden) {
                WorkArea();
                RefreshWindows();
            } else if (!model_.hideTaskbar) {
                RefreshSettings();
                Render();
            }
        }
        break;
    }
    case ShellRefresh:
    case DisplayRefresh:
        if (preparing_!=Preparing::Ready) {SetTimer(board_.hwnd,timer,180,nullptr);break;}
        if (drag_.source || menuOpen_) SetTimer(board_.hwnd,timer,180,nullptr);
        else {
            if (timer==ShellRefresh) KillTimer(board_.hwnd,DisplayRefresh);
            ApplyShell(timer==ShellRefresh?BarSpace::Update::Request:BarSpace::Update::Notification);
            RefreshWindows();
            if (!watchingFiles_) Benchmark();
        }
        break;
    case FileRefresh: if (watchingFiles_) ScanFiles(); break;
    case StageLayout: if (!mission_.Active()) AutoRails(); break;
    case StartupWindowCheck:
    case StartupSideCheck:
    case BarSettled:
        if (preparing_!=Preparing::Ready || closing_) break;
        if (drag_.source || menuOpen_) {SetTimer(board_.hwnd,timer,100,nullptr);break;}
        if (timer==StartupSideCheck) {
            if (!model_.stageMode || startupSidePass_>=std::size(startupSideDelays)) break;
            if (++startupSidePass_<std::size(startupSideDelays))
                SetTimer(board_.hwnd,timer,startupSideDelays[startupSidePass_],nullptr);
            if (pauseSideSpace_) {
                // 首轮因上下栏适配超时而整体撤回时，仍可按最新偏好单独恢复侧栏。
                pauseSideSpace_=false;
                UpdateStageSpace();
                break;
            }
        }
        if (RecheckShell()) break;
        if (timer==StartupSideCheck?bars_.SettleStartupSides():bars_.Settle(timer==StartupWindowCheck)) {
            if (ReadReservations(true)) {
                SyncSurfaceBounds();
                RefreshWindows();
                AutoRails();
            }
        } else {
            if (ReadReservations(false)) RefreshSettings();
            if (!bars_.Failed() && SetTimer(board_.hwnd,BarSettled,80,nullptr)) break;
            if (model_.showDock || model_.showMenuBar || !pauseSideSpace_) {
                DropReservations();
                WorkArea();
                RefreshWindows();
            }
        }
        break;
    case TipDelay: {
        if (menuOpen_ || drag_.source || mission_.Active()) break;
        auto show=[&](Surface& s) {
            auto i=s.pointer.hot;
            if (i<0 || i>=static_cast<int>(s.layout.buttons.size()) || !inside(s.hwnd)) return false;
            const auto& b=s.layout.buttons[i];
            if (b.tip.empty() || (b.action==Action::File && b.tip.size()<9)) return false;
            auto t=tooltip(board_.hwnd);
            tipText_=b.tip;
            if (TraySurface(s.view) && (b.action==Action::Network || b.action==Action::Volume || b.action==Action::Battery))
                tipText_+=L"  ·  单击打开快速设置，右键查看详细设置";
            if (b.action==Action::Mission && missionHotkeys_[0])
                tipText_=L"调度中心  ·  "+model_.missionKeys[0].Label()+L"  ·  右键查看更多选项";
            t.lpszText=tipText_.data();
            auto pos=(b.icon.w?b.icon:b.box).pixels(s.Scale(dpi_));
            POINT pt{pos.left,pos.top};
            ClientToScreen(s.hwnd,&pt);
            if (&s==&dock_ && (b.action==Action::RestoreWindow || b.action==Action::Switch) &&
                size_t(b.index)<model_.windows.size() && s.pointer.pressed<0) {
                const auto* item=model_.DockItem(b.index);
                POINT anchor{pt.x+(pos.right-pos.left)/2,std::min(pt.y,dockBounds_.top)};
                if (item && dockPreview_.Show(s.hwnd,model_,b.index,anchor,work_,s.Scale(dpi_),palette_.dark,fonts_)) {
                    if (model_.tabPreviews && tabs::Supported(*item))
                        tabs_.Inspect(item->Identity(),dockPreview_.Token());
                    previewLeaveAt_=0;
                    SetTimer(board_.hwnd,PreviewLeave,80,nullptr);
                    return true;
                }
            }
            if ((TraySurface(s.view) && !model_.StatusAtDock()) || s.view==View::Board) pt.y+=pos.bottom-pos.top+6;
            else pt.y-=MulDiv(36,s.Scale(dpi_),96);
            SendMessageW(tip_,TTM_UPDATETIPTEXTW,0,reinterpret_cast<LPARAM>(&t));
            SendMessageW(tip_,TTM_TRACKPOSITION,0,MAKELPARAM(pt.x,pt.y));
            SendMessageW(tip_,TTM_TRACKACTIVATE,TRUE,reinterpret_cast<LPARAM>(&t));
            return true;
        };
        for (auto& [screen,rail]:sideRails_) if (show(*rail)) return;
        if (!show(dock_) && !show(rail_) && !show(bar_) && !show(trayPanel_) && !show(board_)) {
            for (auto& [id,s]:zones_) if (show(*s)) return;
        }
        break;
    }
    }
}

void App::Benchmark(bool status) {
    if (!profile_ && !status) return;
    profile_=false;
    UpdateWindow(board_.hwnd);
    for (auto& [id,s]:zones_) UpdateWindow(s->hwnd);
    if (!readyMs_) readyMs_=std::chrono::duration<double,std::milli>(Clock::now()-started_).count();
    const DWORD needed=GetTempPathW(0,nullptr);
    if (!needed) return;
    std::wstring tempDir(needed,L'\0');
    const DWORD written=GetTempPathW(needed,tempDir.data());
    if (!written || written>=needed) return;
    tempDir.resize(written);
    if (!tempDir.empty() && tempDir.back()!=L'\\' && tempDir.back()!=L'/') tempDir.push_back(L'\\');
    std::wstring file=tempDir+(status?L"Lume-status-":L"Lume-profile-")+std::to_wstring(GetCurrentProcessId())+L".json";
    HANDLE handle=CreateFileW(file.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (handle==INVALID_HANDLE_VALUE) return;
    BY_HANDLE_FILE_INFORMATION fileInfo{};
    LARGE_INTEGER zero{};
    if (!GetFileInformationByHandle(handle,&fileInfo) ||
        (fileInfo.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) ||
        !SetFilePointerEx(handle,zero,nullptr,FILE_BEGIN) || !SetEndOfFile(handle)) {
        CloseHandle(handle);
        return;
    }
    const int fd=_open_osfhandle(reinterpret_cast<intptr_t>(handle),_O_WRONLY|_O_BINARY);
    if (fd==-1) {CloseHandle(handle); return;}
    FILE* output=_fdopen(fd,"wb");
    if (!output) {_close(fd); return;}
    if (output) {
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&monitor);
        RECT dock{};
        GetWindowRect(dock_.hwnd,&dock);
        int visible{},folded{};
        size_t thumbnails{},rails{},cards{},buffer=dock_.glass.BufferBytes();
        unsigned mask{},activeCards{},populatedMask{},reserveMask{},preferenceMask{},sideMask{},edgeMask{};
        EachRail([&](Surface& s) {
            const auto pos=std::ranges::find(model_.displays,s.band.screen)-model_.displays.begin();
            if (pos>=0 && pos<32) {
                if (bars_.SideReady(s.band.screen)) reserveMask|=1u<<pos;
                if (model_.ReserveStage(pos)) preferenceMask|=1u<<pos;
                if (model_.StageOnRight(pos)) sideMask|=1u<<pos;
                if (s.layout.collapsed && s.layout.count && IsWindowVisible(s.hwnd)) edgeMask|=1u<<pos;
            }
            if (s.layout.count && pos<32) populatedMask|=1u<<pos;
            thumbnails+=s.strip.Count();
            if (!s.layout.collapsed && IsWindowVisible(s.hwnd)) {
                ++rails;
                for (const auto& b:s.layout.buttons) {
                    if (b.action!=Action::Switch || b.index<0 || size_t(b.index)>=model_.windows.size()) continue;
                    ++cards;
                    if (std::ranges::any_of(model_.windows,[&](const auto& app){
                        return (app.isActive || app.stillOnStage) && !app.isMinimized && app.monitor==s.band.screen &&
                               SameStageCard(app,model_.windows[b.index]);
                    })) ++activeCards;
                }
                if (pos<32) mask|=1u<<pos;
            }
        });
        for (auto& [id,s]:zones_) if (IsWindowVisible(s->hwnd)) {
            ++visible;
            if (s->layout.collapsed) ++folded;
        }
        fprintf(output,R"({"version":"%s","reserveMs":%.3f,"hideMs":%.3f,"name":%u,"show":%u,"move":%u,"focus":%u,"cloak":%u,)",LUME_VERSION,reservedMs_,hideMs_,names_,shows_,moves_,focuses_,cloaks_);
        fprintf(output,R"("initMs":%.3f,"shellMs":%.3f,"renderMs":%.3f,"events":%u,"samples":%u,"paints":%u,"renders":%u,"areas":%u,"scans":%u,"spaceReads":%u,"barSignals":%u,)",
                initMs_,shellMs_,renderMs_,events_,snapshots_,paints_,renders_,areas_,scans_,spaceReads_,barSignals_);
        fprintf(output,R"("firstPaintMs":%.3f,"itemsPaintedMs":%.3f,"items":%zu,"windows":%zu,"apps":%zu,"thumbnails":%zu,"dpi":%d,"boardKey":%d,"railKey":%d,)",
                firstPaint_,readyMs_,model_.files.size(),model_.windows.size(),model_.dockApps.size()+(model_.explorer>=0?1:0)+
                std::ranges::count_if(model_.pins,[](const auto& p){return p.window>=0;}),thumbnails,dpi_,model_.shortcut,railKey_);
        fprintf(output,R"("dockPins":%zu,"dockSlots":%d,"dockItems":%zu,)",model_.pins.size(),model_.DockCount(),dock_.layout.buttons.size());
        fprintf(output,R"("dockThumbnails":%zu,)",dockThumbnails_.Count());
        const char* background=model_.dockStyle==DockStyle::Transparent?"transparent":
                               model_.dockStyle==DockStyle::Opaque?"opaque":"frosted";
        fprintf(output,R"("dockStyle":"%s","dockZoom":%d,"displayReads":%u,"startupSideChecks":%u,"startupFocusChecks":%u,"startupScanRetries":%u,)",
                background,model_.dockZoom,clock_.DisplayReads(),startupSidePass_,startupFocusChecks_,startupScanRetries_);
        const auto& update=updates_.Status();
        fprintf(output,R"("autoUpdate":%d,"updatePhase":%d,"updateInstalled":%d,"updateProgress":%d,"updatePage":%d,)",
            model_.autoUpdate,int(update.phase),update.installed,update.progress,
            preferences_ && preferences_->page==SettingsView::Page::Updates);
        const auto power=std::ranges::find(bar_.layout.buttons,Action::Battery,&Button::action);
        fprintf(output,R"("battery":%d,"plugged":%d,"charging":%d,"saver":%d,"batteryWidth":%d,)",
            model_.battery.percent,model_.battery.plugged,model_.battery.charging,model_.battery.saver,
            power==bar_.layout.buttons.end()?0:power->box.w);
        const char* style=model_.zoneStyle==ZoneStyle::Light?"light":model_.zoneStyle==ZoneStyle::Dark?"dark":"frosted";
        size_t glassBytes{};
        for (const auto& b:palette_.bands) glassBytes+=b.pixels.size()*sizeof(Pixel);
        const auto input=input_.dialog.load();
        fprintf(output,R"("zoneStyle":"%s","zoneGlass":%d,"glassBytes":%zu,"zoneNameOpen":%d,)",
                style,ZoneMaterial(model_.zoneStyle,&palette_).frosted,glassBytes,
                input && IsWindowVisible(input) && !IsIconic(input));
        fprintf(output,R"("otherDesktopWindows":%zu,"dockScreens":%d,"dockDesktops":%d,"dockMagnify":%d,"settingsOpen":%d,)",
                model_.otherWindows.size(),model_.dockScreens,model_.dockDesktops,model_.dockMagnify,settingsWindow_!=nullptr);
        fprintf(output,R"("space":%d,"desktops":%d,"displays":%zu,"zones":%d,"folded":%d,"taskbarHidden":%d,"iconsHidden":%d,"reserved":%d,"work":[%ld,%ld,%ld,%ld],"dock":[%ld,%ld,%ld,%ld],)",
                space_.index,space_.count,model_.displays.size(),visible,folded,shell_.TaskbarHidden(),shell_.IconsHidden(),reserved_,
                monitor.rcWork.left,monitor.rcWork.top,monitor.rcWork.right,monitor.rcWork.bottom,dock.left,dock.top,dock.right,dock.bottom);
        const auto trayIcons=std::ranges::count(bar_.layout.buttons,Action::Tray,&Button::action);
        auto supports=[&](TrayGesture g) {
            return static_cast<int>(std::ranges::count_if(model_.trayItems,[&](const auto& i){return i.Supports(g);}));
        };
        fprintf(output,R"("clickableTray":%d,"trayContext":%d,"trayDouble":%d,)",
                supports(TrayGesture::Click),supports(TrayGesture::Context),supports(TrayGesture::DoubleClick));
        auto candidates=[&](TrayGesture g) {
            return static_cast<int>(std::ranges::count_if(model_.trayItems,[&](const auto& i){return i.CanRequest(g);}));
        };
        fprintf(output,R"("trayClickRoutes":%d,"trayContextRoutes":%d,"trayDoubleRoutes":%d,)",
                candidates(TrayGesture::Click),candidates(TrayGesture::Context),candidates(TrayGesture::DoubleClick));
        fprintf(output,R"("trayClicks":%u,"trayDoubles":%u,"trayContexts":%u,"trayMisses":%u,)",
                trayClicks_,trayDoubles_,trayContexts_,trayMisses_);
        const auto originals=std::ranges::count_if(bar_.layout.buttons,[&](const Button& b){
            return b.action==Action::Tray && b.index>=0 && size_t(b.index)<model_.trayItems.size() &&
                   model_.trayItems[b.index].icon;
        });
        size_t stageBytes{};
        for (const auto& b:stageBackgrounds_) stageBytes+=b.pixels.size()*sizeof(Pixel);
        fprintf(output,R"("redirected":%d,)",redirected_);
        fprintf(output,R"("backed":%d,"stageBytes":%zu,"trayReloads":%u,)",backed_,stageBytes,trayReloads_);
        fprintf(output,R"("desktopTaps":%u,"desktopParks":%u,"trayFolded":%d,"trayChevron":%d,)",
                desktopTaps_,desktopParks_,bar_.layout.maxOffset,
                static_cast<int>(std::ranges::count(bar_.layout.buttons,Action::TrayMore,&Button::action)));
        fprintf(output,R"("desktopEmpty":%u,"desktopSkipped":%u,"parkSent":%u,"parkConfirmed":%u,"parkSuperseded":%u,"parkUnconfirmed":%u,)",
                parkResults_.empty,parkResults_.skipped,parkResults_.submitted,parkResults_.confirmed,
                parkResults_.superseded,parkResults_.unconfirmed);
        fprintf(output,R"("desktopAction":%d,"trayItems":%zu,"trayIcons":%d,"trayOriginals":%d,"trayArrow":%d,"peeking":%d,)",
                static_cast<int>(model_.desktopAction),model_.trayItems.size(),static_cast<int>(trayIcons),
                static_cast<int>(originals),trayService_.CanExpand(),shell_.Peeking());
        fprintf(output,R"("railMask":%u,"populatedMask":%u,"activeCards":%u,)",mask,populatedMask,activeCards);
        fprintf(output,R"("sideMask":%u,"edgeMask":%u,)",sideMask,edgeMask);
        fprintf(output,R"("trayMenusPlaced":%u,)",trayMenusPlaced_);
        fprintf(output,R"("reserveMask":%u,"preferredMask":%u,"fullscreenFitted":%d,"fits":%u,"refused":%u,)",
                reserveMask,preferenceMask,fullScreenFitted_,stageSpace_.Changes(),stageSpace_.Rejections());
        fprintf(output,R"("stageScreens":%zu,"rails":%zu,"cards":%zu,)",sideRails_.size()+1,rails,cards);
        fprintf(output,R"("bands":%zu,"hz":%d,"buffers":%zu,"presents":%d,"presentFailures":%d,"pairs":%d,"frameMs":%.4f,"longestMs":%.3f,)",
                palette_.bands.size(),clock_.Hz(),buffer,presents_,presentFailures_,pairs_,frameCount_?frameTimeMs_/frameCount_:0.,frameWorstMs_);
        fprintf(output,R"("anim":%d,"stage":%d,"slides":%d,"switches":%d,"frames":%d,"inMotion":%d,"rail":%d,"bar":%d,"board":%d})",
                animations_,stage_.Enabled(),slides_,switches_,frameCount_,Animating(),
                AnyRail(),!!IsWindowVisible(bar_.hwnd),active_);
        fclose(output);
    }
}

LRESULT CALLBACK App::Procedure(HWND hwnd,UINT message,WPARAM w,LPARAM l) {
    auto s=reinterpret_cast<Surface*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (message==WM_NCCREATE) {
        s=static_cast<Surface*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        s->hwnd=hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(s));
    }
    const LRESULT result=(s && !s->app->closing_)
        ? s->app->Dispatch(*s,message,w,l)
        : DefWindowProcW(hwnd,message,w,l);
    if (message==WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
        if (s && s->hwnd==hwnd) s->hwnd=nullptr;
    }
    return result;
}

LRESULT App::Dispatch(Surface& s,UINT message,WPARAM w,LPARAM l) {
    if (&s==&board_ && message && message==alerts_.ShellMessage()) {
        if (w==HSHELL_FLASH || w==HSHELL_WINDOWACTIVATED || w==HSHELL_RUDEAPPACTIVATED) {
            const auto source=DockAlertService::Inspect(model_,reinterpret_cast<HWND>(l));
            const auto front=w==HSHELL_FLASH?DockAlertService::Inspect(model_,GetForegroundWindow()):DockAlertService::Source{};
            if (alerts_.Shell(model_,w,source,front,Clock::now())) AlertChanged();
        }
        return 0;
    }
    if (taskbarCreated_ && message==taskbarCreated_ && s.view==View::Board) {
        if (alerts_.ShellMessage()) RegisterShellHookWindow(board_.hwnd);
        bars_.Restore();
        if (preparing_!=Preparing::Ready) startupAreaChanged_=true;
        AddTrayIcon();
        trayService_.Refresh();
        windows_.WatchDesktops(board_.hwnd,spaceChanged);
        SetTimer(board_.hwnd,ShellRefresh,250,nullptr);
        return 0;
    }
    switch (message) {
    case WM_MEASUREITEM:
        if (taskStyle_ && !w && l && taskStyle_->Measure(*reinterpret_cast<MEASUREITEMSTRUCT*>(l))) return TRUE;
        break;
    case WM_DRAWITEM:
        if (taskStyle_ && !w && l && taskStyle_->Draw(*reinterpret_cast<DRAWITEMSTRUCT*>(l))) return TRUE;
        break;
    case WM_MENUCHAR:
        if (taskStyle_) {
            const auto key=towupper(static_cast<wchar_t>(LOWORD(w)));
            for (size_t i=1;i<taskStyle_->commands.size();++i) {
                const auto command=taskStyle_->commands[i]->command;
                if ((key==L'N' && command==menu::Command::NewWindow) ||
                    (key==L'I' && command==menu::Command::PrivateWindow)) return MAKELRESULT(i-1,MNC_EXECUTE);
            }
        }
        break;
    case taskMenuReady:
        if (&s==&board_ && taskMenu_.worker.joinable()) CompleteTaskMenu(w!=0);
        return 0;
    case WM_ERASEBKGND:return 1;
    case WM_PAINT:
        ++paints_;
        if (s.view==View::DockEdge) {
            PAINTSTRUCT ps{};
            auto dc=BeginPaint(s.hwnd,&ps);
            FillRect(dc,&ps.rcPaint,static_cast<HBRUSH>(GetStockObject(palette_.dark?WHITE_BRUSH:BLACK_BRUSH)));
            EndPaint(s.hwnd,&ps);
            return 0;
        }
        if (s.view==View::MenuBar) {
            PAINTSTRUCT ps{};
            BeginPaint(s.hwnd,&ps);
            EndPaint(s.hwnd,&ps);
            return 0;
        }
        if (s.view==View::Dock || s.view==View::Rail) {
            PAINTSTRUCT ps{};
            BeginPaint(s.hwnd,&ps);
            EndPaint(s.hwnd,&ps);
            if (!inLayout_ && IsWindowVisible(s.hwnd)) {
                if (s.view==View::Dock) PresentDock(s);
                else s.strip.Repaint(s.pointer,palette_);
            }
        } else Paint(s.hwnd,s.Scale(dpi_),s.view,model_,s.layout,s.pointer,logo_,fonts_,&palette_);
        return 0;
    case WM_MOUSEACTIVATE:
        if (s.view==View::Control || s.view==View::Calendar || s.view==View::Downloads || s.view==View::TrayPanel) return MA_ACTIVATE;
        return s.view==View::Board || (s.view==View::Zone && !active_)?MA_ACTIVATE:MA_NOACTIVATE;
    case WM_SHOWWINDOW:
    case WM_NCDESTROY:
        if ((message==WM_NCDESTROY || !w) && rightPress_.surface==&s) rightPress_={};
        break;
    case WM_MOUSEMOVE: Move(s,{GET_X_LPARAM(l),GET_Y_LPARAM(l)}); return 0;
    case WM_MOUSELEAVE:
        s.tracking=false;
        s.wheel=0;
        if (drag_.source==&s) return 0;
        if (s.view==View::Zone && s.layout.collapsed && model_.zones.contains(s.layout.zone)) {
            model_.zones.at(s.layout.zone).browse=-1;
            InvalidateRect(s.hwnd,nullptr,FALSE);
        }
        s.pointer.pressed=-1;
        SetHot(s,-1);
        if (rightPress_.surface==&s) rightPress_={};
        if (TraySurface(s.view)) {
            trayDouble_=false;
            if (trayPending_) UpdateTray();
        }
        if (s.view==View::Dock) {
            dockBackgroundPressed_=false;
            AimDock(s);
        }
        if (s.view==View::Rail) {
            if (s.layout.collapsed) s.edgeLatched=false;
            else KillTimer(s.hwnd,RailHover);
            if (s.strip.open) SetTimer(s.hwnd,RailLeave,480,nullptr);
        }
        return 0;
    case WM_SETCURSOR:
        if (s.pointer.hot>=0 || drag_.source==&s) return TRUE;
        break;
    case WM_LBUTTONDOWN:
        taskMenu_.canceled=true;
        dockPreview_.Hide();
        if (TraySurface(s.view)) {trayDouble_=false;lastTrayId_=0;}
        Press(s,{GET_X_LPARAM(l),GET_Y_LPARAM(l)});
        if (s.view==View::Dock) {
            const int dpi=s.Scale(dpi_);
            dockBackgroundPressed_=s.pointer.pressed<0 &&
                s.layout.viewport.contains(MulDiv(GET_X_LPARAM(l),96,dpi),MulDiv(GET_Y_LPARAM(l),96,dpi));
        }
        if (s.view==View::DockEdge) {
            dockEdgePressed_=s.pointer.pressed>=0;
            dockEdgePress_={GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        }
        return 0;
    case WM_LBUTTONUP: {
        if (s.view==View::DockEdge) {
            const bool pressed=dockEdgePressed_;
            const POINT down=dockEdgePress_;
            dockEdgePressed_=false;
            const POINT up{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            const int dx=std::max(4,GetSystemMetrics(SM_CXDRAG));
            const int dy=std::max(4,GetSystemMetrics(SM_CYDRAG));
            if (!pressed || std::abs(up.x-down.x)>dx || std::abs(up.y-down.y)>dy) {
                s.pointer.pressed=-1;
                if (GetCapture()==s.hwnd) ReleaseCapture();
                return 0;
            }
        }
        if (s.view==View::Dock && dockBackgroundPressed_) {
            dockBackgroundPressed_=false;
            const POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            const int dpi=s.Scale(dpi_);
            if (!drag_.source && IndexAt(s,p)<0 && s.layout.viewport.contains(MulDiv(p.x,96,dpi),MulDiv(p.y,96,dpi)))
                ShowDesktop();
            return 0;
        }
        // 点击“更多”后可能删除本分区，Release 返回时原来的分区窗口已销毁。
        const bool wasTray=TraySurface(s.view);
        Release(s,{GET_X_LPARAM(l),GET_Y_LPARAM(l)});
        if (wasTray) {
            trayDouble_=false;
            if (trayPending_) UpdateTray();
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        int index=IndexAt(s,{GET_X_LPARAM(l),GET_Y_LPARAM(l)});
        if (index<0) return 0;
        auto b=s.layout.buttons[index];
        if (TraySurface(s.view)) {
            trayDouble_=b.action==Action::Tray && b.index>=0 && size_t(b.index)<model_.trayItems.size() &&
                        lastTrayId_ && lastTrayId_==model_.trayItems[b.index].id;
            // 两次按下之间图标可能退出或被替换。第二下不能成为另一个图标的单击。
            if (b.action==Action::Tray && !trayDouble_) {
                s.pointer.pressed=-1;
                lastTrayId_=0;
                return 0;
            }
            Press(s,{GET_X_LPARAM(l),GET_Y_LPARAM(l)});
            return 0;
        }
        if (b.action==Action::Move) b.action=Action::Fold;
        if (b.action==Action::Fold || b.action==Action::File) Fire(s,b);
        return 0;
    }
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
        // 跨过拖动阈值时转为前台捕获，系统也会给同一个窗口发捕获变更。
        if (message==WM_CAPTURECHANGED && reinterpret_cast<HWND>(l)==s.hwnd) return 0;
        if (rightPress_.surface==&s) rightPress_={};
        if (s.view==View::Dock) dockBackgroundPressed_=false;
        if (s.view==View::DockEdge) {dockEdgePressed_=false;s.pointer.pressed=-1;}
        if (drag_.source==&s) EndDrag(true);
        if (TraySurface(s.view)) {
            lastTrayId_=0;
            trayDouble_=false;
            const auto pressed=std::exchange(s.pointer.pressed,-1);
            RedrawButton(s,pressed);
            if (trayPending_) UpdateTray();
        }
        break;
    case WM_RBUTTONDOWN:case WM_RBUTTONDBLCLK: {
        taskMenu_.canceled=true;
        dockPreview_.Hide();
        if (!TraySurface(s.view) && s.view!=View::Dock && s.view!=View::Rail && s.view!=View::Zone) break;
        lastTrayId_=0;
        rightPress_={&s};
        const POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        const int i=IndexAt(s,p);
        if (i>=0 && size_t(i)<s.layout.buttons.size()) {
            const auto& b=s.layout.buttons[i];
            rightPress_.action=b.action;
            if (s.view==View::Rail) rightPress_.card=PickCard(s,p);
            if (s.view==View::Zone && b.action==Action::File && size_t(b.index)<model_.files.size())
                rightPress_.path=model_.files[b.index].path;
            if (b.action==Action::Tray && b.index>=0 && size_t(b.index)<model_.trayItems.size())
                rightPress_.trayId=model_.trayItems[b.index].id;
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        const int index=IndexAt(s,p);
        if (s.view==View::Zone) {
            const auto pressed=std::move(rightPress_);
            rightPress_={};
            const bool file=index>=0 && s.layout.buttons[index].action==Action::File;
            if (file || pressed.action==Action::File) {
                if (!file || pressed.surface!=&s || pressed.path.empty()) return 0;
                const int target=s.layout.buttons[index].index;
                if (size_t(target)>=model_.files.size() || model_.files[target].path!=pressed.path) return 0;
            }
        }
        if (s.view==View::Rail) {
            const auto pressed=rightPress_;
            rightPress_={};
            if (pressed.surface!=&s || (index>=0 && size_t(index)>=s.layout.buttons.size())) return 0;
            if (pressed.action!=(index<0?Action::None:s.layout.buttons[index].action)) return 0;
            if (index>=0 && (!pressed.card.window || pressed.card!=PickCard(s,p))) return 0;
        }
        if (TraySurface(s.view)) {
            const auto pressed=rightPress_;
            rightPress_={};
            // 仅在同一区域按下和松开才弹出菜单，避免图标移位或拖出时误开设置。
            const auto action=index<0?Action::None:s.layout.buttons[index].action;
            if (pressed.surface!=&s || pressed.action!=action) {
                if (trayPending_) UpdateTray();
                return 0;
            }
            if (action==Action::Tray) {
                const auto item=s.layout.buttons[index].index;
                if (item>=0 && size_t(item)<model_.trayItems.size() && pressed.trayId &&
                    pressed.trayId==model_.trayItems[item].id) UseTray(item,TrayGesture::Context,&s);
                if (trayPending_) UpdateTray();
                return 0;
            }
            if (action==Action::TrayMore) {Fire(s,s.layout.buttons[index]);return 0;}
        }
        if (s.view==View::Dock) {
            const bool down=rightPress_.surface==&s && rightPress_.action==Action::Mission;
            const bool up=index>=0 && s.layout.buttons[index].action==Action::Mission;
            rightPress_={};
            if (down!=up) return 0;
            if (up) {
                if (ClientToScreen(s.hwnd,&p)) Menu(p,&s,index);
                return 0;
            }
        }
        if (s.view==View::DockEdge) {
            if (ClientToScreen(s.hwnd,&p)) Menu(p,&dock_,-1);
            return 0;
        }
        if (ClientToScreen(s.hwnd,&p) && (&s!=&dock_ || !RequestTaskMenu(p,index))) Menu(p,&s,index);
        return 0;
    }
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        s.wheel+=(message==WM_MOUSEHWHEEL?1:-1)*GET_WHEEL_DELTA_WPARAM(w);
        Scroll(s,s.wheel/WHEEL_DELTA);
        s.wheel%=WHEEL_DELTA;
        return 0;
    case WM_KEYDOWN:
        if (s.view==View::Calendar) {
            if (w==VK_ESCAPE) Calendar(false);
            else if (w==VK_PRIOR || w==VK_LEFT) MoveMonth(-1);
            else if (w==VK_NEXT || w==VK_RIGHT) MoveMonth(1);
            else if (w==VK_HOME) Fire(s,{{},Action::Today});
            return 0;
        }
        if (w==VK_ESCAPE) {
            if (s.view==View::TrayPanel) TrayPanel(false);
            else if (s.view==View::Control) Control(false);
            else if (s.view==View::Downloads) StackDownloads(false);
            else if (drag_.source) EndDrag(true);
            else if (AnyRail()) Rail(false);
            else Board(false);
        }
        if (w==VK_F2 && (s.view==View::Board || s.view==View::Zone) && !model_.selectedFile.empty()) {
            for (const auto& [id,zone]:zones_) if (IsWindowVisible(zone->hwnd)) {
                for (const auto& b:zone->layout.buttons)
                    if (b.action==Action::File && size_t(b.index)<model_.files.size() &&
                        model_.files[b.index].path==model_.selectedFile) {FileName(*zone,b);return 0;}
            }
        }
        if (w==VK_RETURN && (s.view==View::Board || s.view==View::Zone) && !model_.selectedFile.empty()) {
            for (int i=0;i<static_cast<int>(model_.files.size());++i)
                if (model_.files[i].path==model_.selectedFile) {Fire(s,Button{{},Action::File,i});break;}
        }
        if (w==VK_DOWN || w==VK_NEXT) Scroll(s,1);
        if (w==VK_UP || w==VK_PRIOR) Scroll(s,-1);
        return 0;
    case WM_ACTIVATE:
        if (s.view==View::TrayPanel && LOWORD(w)==WA_INACTIVE && !menuOpen_) {
            if (rightPress_.surface==&s) rightPress_={};
            lastTrayId_=0;
            trayDouble_=false;
            TrayPanel(false);
            if (trayPending_) UpdateTray();
        }
        if (s.view==View::Calendar && LOWORD(w)==WA_INACTIVE && !menuOpen_) Calendar(false);
        if (s.view==View::Control && LOWORD(w)==WA_INACTIVE && !menuOpen_) Control(false);
        if (s.view==View::Downloads && LOWORD(w)==WA_INACTIVE && !menuOpen_) StackDownloads(false);
        if (!inLayout_ && !menuOpen_ && active_ && LOWORD(w)==WA_INACTIVE) QueueRefresh();
        break;
    case WM_CLOSE:
        if (s.view==View::Calendar) Calendar(false);
        else if (s.view==View::Control) Control(false);
        else if (s.view==View::Downloads) StackDownloads(false);
        else if (s.view==View::Zone && !active_) {
            const auto it=model_.zones.find(s.layout.zone);
            if (it!=model_.zones.end()) {
                it->second.folded=true;
                Changed();
            }
        } else Board(false);
        return 0;
    case WM_ENDSESSION:
        if (w) {closing_=true;ReleaseShell();Save();PostQuitMessage(0);}
        return 0;
    case tabsReady: {
        tabs::List result;
        if (&s==&board_ && tabs_.Take(w,result)) dockPreview_.SetTabs(w,std::move(result));
        return 0;
    }
    case previewPicked:
        if (&s==&dock_) PickPreview(w);
        return 0;
    case touchpadEvent:
        if (&s==&board_ && touchpad_.Current(l)) OnTouchpad(TouchpadGesture::Event(w));
        return 0;
    case missionDone:
        if (mission_.Pending(w)) FinishMission();
        return 0;
    case WM_HOTKEY:
        if (preparing_!=Preparing::Ready) return 0;
        if (preferences_ && preferences_->recording>=0 && settingsWindow_==GetForegroundWindow()) {
            // 当前进程的全局热键会绕过设置窗口的按键消息，录制时也必须进行冲突检查。
            RecordMissionKey({UINT(LOWORD(l)&~MOD_NOREPEAT),HIWORD(l)});
            return 0;
        }
        for (int i=0;i<int(missionHotkeys_.size());++i) {
            if (missionHotkeys_[i] && w==WPARAM(missionHotkeys_[i])) {
                const auto key=model_.missionKeys[i];
                if (key.key==HIWORD(l) && key.modifiers==UINT(LOWORD(l)&~MOD_NOREPEAT))
                    ShowMission(MissionScope(i));
                return 0;
            }
        }
        if (menuOpen_ || drag_.source) return 0;
        if (mission_.Active() && (w==1 || w==2)) FinishMission(true);
        if (w==1) Board(!active_);
        else if (w==2) Rail(!AnyRail());
        return 0;
    case WM_TIMECHANGE: if (s.view==View::Board) ClockTick(); break;
    case WM_DEVICECHANGE:
        if (s.view==View::Board && !closing_) statusService_.Refresh(true);
        break;
    case WM_POWERBROADCAST:
        if (s.view==View::Board && !closing_ && (w==PBT_APMRESUMEAUTOMATIC || w==PBT_APMRESUMESUSPEND)) {
            clock_.InvalidateDisplays();
            mission_.Close();
            genie_.Stop();
            StopTransition();
            dockPreview_.Hide();
            statusService_.Refresh(true);
            trayService_.Refresh();
            ClockTick();
            SetTimer(board_.hwnd,GlassRefresh,300,nullptr);
            SetTimer(board_.hwnd,ShellRefresh,500,nullptr);
        }
        if (s.view==View::Board && model_.HasStatus() && !closing_ &&
            (w==PBT_POWERSETTINGCHANGE || w==PBT_APMPOWERSTATUSCHANGE ||
             w==PBT_APMRESUMEAUTOMATIC || w==PBT_APMRESUMESUSPEND))
            UpdateBattery(BatteryState::Read());
        return TRUE;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
    case WM_SETTINGCHANGE:
    case barChanged:
        if (message==WM_DISPLAYCHANGE || message==WM_DPICHANGED) {
            mission_.Close();
            genie_.Stop();
            StopTransition();
            dockPreview_.Hide();
            bluetoothMenu_.Cancel();
        }
        if (message==barChanged) ++barSignals_;
        if ((s.view==View::Board || (message==WM_DPICHANGED && s.view==View::Rail)) && board_.hwnd) {
            const bool settingArea=message!=WM_SETTINGCHANGE || w==SPI_SETWORKAREA || w==SPI_SETNONCLIENTMETRICS ||
                w==SPI_SETCLIENTAREAANIMATION || w==SPI_SETDESKWALLPAPER ||
                (l && (!wcscmp(reinterpret_cast<LPCWSTR>(l),L"ImmersiveColorSet") ||
                       !wcscmp(reinterpret_cast<LPCWSTR>(l),L"TraySettings") ||
                       !wcscmp(reinterpret_cast<LPCWSTR>(l),L"Policy")));
            const bool change=message==WM_DISPLAYCHANGE || message==WM_DPICHANGED ||
                (message==WM_SETTINGCHANGE && (w==SPI_SETDESKWALLPAPER || palette_.ReadSettings()));
            const bool displays=message==WM_DISPLAYCHANGE || message==WM_DPICHANGED;
            if (displays) {
                clock_.InvalidateDisplays();
                fonts_.ClearFonts();
            }
            if (preparing_!=Preparing::Ready && displays) startupAreaChanged_=true;
            if (change) SetTimer(board_.hwnd,GlassRefresh,200,nullptr);
            if (displays || change || settingArea)
                SetTimer(board_.hwnd,displays?ShellRefresh:DisplayRefresh,160,nullptr);
        }
        break;
    case WM_TIMER:
        if (s.view==View::Rail) RailTimer(s,w);
        else Timer(w);
        return 0;
    case WM_WINDOWPOSCHANGING:
        if (s.view==View::DockEdge && l) {
            auto* pos=reinterpret_cast<WINDOWPOS*>(l);
            if (!(pos->flags&SWP_NOZORDER)) pos->hwndInsertAfter=HWND_BOTTOM;
        }
        break;
    case WM_WINDOWPOSCHANGED:
        if (&s==&dock_ && l && (reinterpret_cast<WINDOWPOS*>(l)->flags&SWP_HIDEWINDOW)) {
            dockThumbnails_.Clear();
            dockPreview_.Hide();
        }
        break;
    case WM_DWMCOMPOSITIONCHANGED:
        if ((&s==&dock_ || &s==&board_) && !closing_) {
            mission_.Close();
            genie_.Stop();
            StopTransition();
            dockThumbnails_.Clear();
            dockPreview_.Hide();
            ClearPreviews();
            if (IsWindowVisible(dock_.hwnd)) PresentDock(dock_);
            if (stage_.Enabled()) EachRail([&](Surface& rail){if (IsWindowVisible(rail.hwnd)) RenderRail(rail,true);});
        }
        break;
    case pinIconsReady: PinIconsReady();return 0;
    case windowIconsReady: QueueRefresh();return 0;
    case glassReady:
        if (!glassWorker_.joinable()) return 0;
        glassWorker_.join();
        if (palette_.transparent) {
            palette_.Replace(std::move(pendingBands_));
            PresentStatus();
            if (model_.zoneStyle==ZoneStyle::Frosted) {
                if (IsWindowVisible(board_.hwnd)) InvalidateRect(board_.hwnd,nullptr,FALSE);
                for (const auto& [id,zone]:zones_)
                    if (IsWindowVisible(zone->hwnd)) InvalidateRect(zone->hwnd,nullptr,FALSE);
            }
        }
        else pendingBands_.clear();
        if (palette_.transparent && animations_ && model_.stageMode && model_.stageAnimations) stageBackgrounds_=std::move(pendingStage_);
        else {pendingStage_.clear();stageBackgrounds_.clear();}
        if (IsWindowVisible(dock_.hwnd)) PresentDock(dock_);
        if (refreshGlass_) {refreshGlass_=false;RefreshGlass();}
        return 0;
    case trayInvalidated: ScheduleTray();return 0;
    case statusChanged: if (&s==&board_) UpdateStatus(statusService_.Snapshot());return 0;
    case trayChanged:
        if (w==1) {++trayMisses_;ScheduleTray();}
        else UpdateTray();
        return 0;
    case agentConfirm: {
        // 不把用户等待确认的时间算进同步命令的响应超时。所有目标均来自已核对的本机快照。
        if (&s!=&board_ || closing_ || agentBusy_) return 0;
        if (menuOpen_ || drag_.source || mission_.Active() || updatePrompt_) {
            agentConfirmPending_=true;
            return 0;
        }
        agentConfirmPending_=false;
        agentBusy_=true;
        struct Reset {bool& busy;~Reset(){busy=false;}} reset{agentBusy_};
        if (auto task=std::exchange(agentEndTask_,{})) {
            if (task->Identity().Live()) {
                ModalScope modal{*this};
                menu::EndTask(board_.hwnd,*task);
            }
        } else if (std::exchange(agentInstall_,false)) {
            OpenSettings(SettingsView::Page::Updates);
            ConfirmUpdate(true);
        } else if (auto resetMode=std::exchange(agentReset_,{})) {
            ConfirmReset(*resetMode);
        }
        return 0;
    }
    case WM_COPYDATA: {
        if (&s!=&board_ || !IsDesktopPlan(l)) break;
        const bool busy=closing_ || preparing_!=Preparing::Ready || drag_.source || menuOpen_ ||
                        input_.worker.joinable() || updatePrompt_ || inLayout_ || agentBusy_ ||
                        agentEndTask_ || agentInstall_ || agentReset_ || (preferences_ && preferences_->recording>=0) ||
                        (mission_.Active() && PlanMutatesDesktop(l));
        const bool files=!busy && PlanNeedsDesktop(l);
        if (files && !scanFailed_ && (!model_.desktopReady || desktopDirty_) && !worker_.joinable()) ScanFiles();
        bool changed=false;
        const bool waiting=busy || (files && (worker_.joinable() || (!model_.desktopReady && !scanFailed_) || desktopDirty_));
        const auto style=model_.zoneStyle;
        const auto result=HandleDesktopPlan(model_,settings_,l,waiting,changed,files && scanFailed_,
            [this](auto op,auto bytes){return RunAgent(op,bytes);});
        if (files && !waiting) scanFailed_=false;
        if (files && !watchingFiles_) model_.desktopReady=false;
        if (changed) {
            dirty_=false;
            KillTimer(board_.hwnd,SaveLayout);
            if (!model_.showZones) active_=false;
            SyncDesktop();
            if (!model_.showZones) ApplyIcons(false);
            if (model_.zoneStyle!=style) SyncZoneStyle();
            RefreshGlass();
            Render();
            RefreshSettings();
        }
        return result;
    }
    case openBoard: if (preparing_!=Preparing::Ready) {launch_=Startup::Settings;return 0;}
        if (model_.showZones) Board(true); else OpenSettings(); return 0;
    case UpdateService::changed: if (s.view==View::Board) UpdateChanged(); return 0;
    case openSettings:
        if (preparing_!=Preparing::Ready) {
            launch_=w==2?Startup::Setup:w?Startup::Updates:Startup::Settings;
            return 0;
        }
        if (!menuOpen_ && !drag_.source) {
            if (w==2) OpenSettings(std::nullopt,true);
            else if (w) OpenSettings(SettingsView::Page::Updates);
            else OpenSettings();
        }
        return 0;
    case resetDefaults:
        if (preparing_==Preparing::Ready && !menuOpen_ && !drag_.source && !updatePrompt_)
            ResetSettings(ResetMode::Defaults);
        return 0;
    case setReserve:
        if (w && w<=model_.stageDisplays.size() && (l==0 || l==1) &&
            !menuOpen_ && !drag_.source) SetReserve(w-1,l!=0);
        return 0;
    case openRail:
        if (preparing_!=Preparing::Ready || menuOpen_ || drag_.source) return 0;
        if (!w) Rail(!AnyRail());
        else if (w<=model_.displays.size()) {
            if (auto* target=RailFor(model_.displays[w-1])) ToggleRail(*target);
        }
        return 0;
    case quit:
        closing_=true;
        if (menuOpen_) EndMenu();
        if (auto h=input_.dialog.load()) {
            input_.canceled=true;
            PostMessageW(h,WM_CLOSE,0,0);
        }
        if (updatePrompt_) {
            const auto ownerWnd=settingsWindow_?settingsWindow_:board_.hwnd;
            const auto modal=GetLastActivePopup(ownerWnd);
            if (modal && modal!=ownerWnd) PostMessageW(modal,WM_CLOSE,0,0);
        }
        PostQuitMessage(0);
        return 0;
    case diagnose: Benchmark(true); return 0;
    case barShown:
        if (s.view==View::Board) {
            if (shell_.RehideBar(reinterpret_cast<HWND>(w))) SetTimer(board_.hwnd,BarSettled,80,nullptr);
            else SetTimer(board_.hwnd,ShellRefresh,100,nullptr);
        }
        return 0;
    case nameDone: if (input_.finished) AcceptZoneName(); return 0;
    case downloadsReady: DownloadsReady(); return 0;
    case dockAlertChanged:
        if (&s==&board_ && alerts_.Running()) {
            if (!w) {
                if (!SetTimer(board_.hwnd,DockAlertRefresh,160,nullptr)) alerts_.Refresh();
            } else if (alerts_.Receive(model_,Clock::now())) AlertChanged();
        }
        return 0;
    case spaceChanged: SetTimer(board_.hwnd,DesktopChanged,24,nullptr); return 0;
    case filesChanged:
        // 持续复制文件时以第一条通知为准，后续变化合并到同一批，不无限推迟。
        if (watchingFiles_ && !desktopDirty_) {
            desktopDirty_=true;
            if (!SetTimer(board_.hwnd,FileRefresh,140,nullptr)) ScanFiles();
        }
        return 0;
    case filesReady: {
        if (!worker_.joinable()) return 0;
        if (drag_.source || menuOpen_ || mission_.Active()) {filesWaiting_=true; return 0;}
        worker_.join();
        // 关闭分区后迟到的图标读取不得重新启用分区。命令用的无图标快照也不能接管桌面。
        if (scanningIcons_!=watchingFiles_) {
            pendingFiles_.clear();
            scanAgain_=false;
            if (watchingFiles_) ScanFiles();
            else desktop_.ReleaseIcons();
            return 0;
        }
        if (!scanComplete_) {DesktopScanFailed();return 0;}
        const bool initial=!model_.desktopReady;
        fonts_.icons.clear();
        model_.files=std::move(pendingFiles_);
        model_.desktopReady=true;
        model_.Classify();
        if (preparing_!=Preparing::Ready) {
            if (scanAgain_) {scanAgain_=false;ScanFiles();}
            return 0;
        }
        if (initial) {
            RenderZones();
            for (auto& [id,zone]:zones_) UpdateWindow(zone->hwnd);
            if (active_) {
                InvalidateRect(board_.hwnd,nullptr,FALSE);
                UpdateWindow(board_.hwnd);
            }
            readyMs_=std::chrono::duration<double,std::milli>(Clock::now()-started_).count();

        } else Render();
        Benchmark();
        if (scanAgain_) {scanAgain_=false;ScanFiles();}
        return 0;
    }
    case trayCallback:
        if (preparing_!=Preparing::Ready) {launch_=Startup::Settings;return 0;}
        if (l==NIN_BALLOONUSERCLICK && updates_.Status().phase==UpdatePhase::Available)
            OpenSettings(SettingsView::Page::Updates);
        if (l==WM_LBUTTONUP) {if (model_.showZones || active_) Board(!active_);else OpenSettings();}
        if (l==WM_RBUTTONUP) {
            POINT p{};
            GetCursorPos(&p);
            Menu(p);
        }
        return 0;
    }
    return DefWindowProcW(s.hwnd,message,w,l);
}
} // namespace lume
