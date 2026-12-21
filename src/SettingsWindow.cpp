#include "App.h"
#include "Services/Diagnostics.h"
#include "Services/AutoStart.h"
#include "Services/Dpi.h"
#include <algorithm>
#include <cstring>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

namespace lume {
namespace {
constexpr DWORD style=WS_OVERLAPPEDWINDOW,exStyle=WS_EX_APPWINDOW;
constexpr UINT_PTR agentCopiedTimer=1;

#ifndef LUME_PANEL_TEST
bool writePrompt(HWND owner,const std::wstring& prompt) {
    if (!owner || prompt.empty()) return false;
    // 先准备好含终止符的完整文本，再短暂打开剪贴板。成功时内存由系统接管。
    const auto bytes=(prompt.size()+1)*sizeof(wchar_t);
    const auto memory=GlobalAlloc(GMEM_MOVEABLE,bytes);
    if (!memory) return false;
    auto* data=GlobalLock(memory);
    if (!data) {GlobalFree(memory);return false;}
    std::memcpy(data,prompt.c_str(),bytes);
    GlobalUnlock(memory);
    bool copied=false;
    if (OpenClipboard(owner)) {
        copied=EmptyClipboard() && SetClipboardData(CF_UNICODETEXT,memory)!=nullptr;
        CloseClipboard();
    }
    if (!copied) GlobalFree(memory);
    return copied;
}
#endif

SIZE outerSize(int w,int h,UINT dpi) {
    RECT r{0,0,MulDiv(w,dpi,96),MulDiv(h,dpi,96)};
    lume::dpi::Adjust(&r,style,FALSE,exStyle,dpi);
    return {r.right-r.left,r.bottom-r.top};
}
int scaleOf(HWND window) {
    const auto scale=lume::dpi::Window(window);
    return scale?static_cast<int>(scale):96;
}
void titleTheme(HWND window,bool dark) {
    const BOOL mode=dark;
    const COLORREF color=dark?RGB(31,32,36):RGB(246,246,248);
    DwmSetWindowAttribute(window,DWMWA_USE_IMMERSIVE_DARK_MODE,&mode,sizeof(mode));
    DwmSetWindowAttribute(window,DWMWA_CAPTION_COLOR,&color,sizeof(color));
}
void readAutoStart(SettingsView& view) {
    view.autoStart=AutoStart::Enabled();
    view.autoStartError=false;
}
}

void App::SettingsForeground() {
    if (closing_ || drag_.source) return;
    // 自身窗口不触发跨进程的前台通知。显示或恢复设置前，先同步撤下分区置顶状态。
    desktopTap_={};
    desktopFront_=desktopRevealed_=false;
    if (active_) Board(false);
    else if (zonesFront_) Render(false);
}

void App::OpenSettings(std::optional<SettingsView::Page> page,bool setup) {
    if (closing_ || drag_.source) return;
    mission_.Close();
    TrayPanel(false);
    Calendar(false);
    StackDownloads(false);
    Control(false);
    SettingsForeground();
    if (settingsWindow_) {
        windows_.EnsureCurrentDesktop(settingsWindow_,space_);
    } else {
        WNDCLASSW wc{};
        wc.hInstance=instance_;
        wc.hIcon=logo_;
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        wc.lpfnWndProc=SettingsProcedure;
        wc.lpszClassName=settingsClass;
        if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        const auto desired=outerSize(824,610,dpi_);
        const auto pad=MulDiv(16,dpi_,96);
        const int w=std::min<LONG>(desired.cx,std::max<LONG>(1,work_.right-work_.left-2*pad));
        const int h=std::min<LONG>(desired.cy,std::max<LONG>(1,work_.bottom-work_.top-2*pad));
        const int x=work_.left+(work_.right-work_.left-w)/2;
        const int y=work_.top+(work_.bottom-work_.top-h)/2;
        preferences_=std::make_unique<SettingsView>();
#ifndef LUME_PANEL_TEST
        preferences_->agent.writer=writePrompt;
#endif
        if (!CreateWindowExW(exStyle,settingsClass,L"微光设置",style,x,y,w,h,nullptr,nullptr,instance_,this)) {
            preferences_.reset();
            return;
        }
        titleTheme(settingsWindow_,palette_.dark);
    }
    if (setup) {
        preferences_->EnterSetup();
        preferences_->keyboard=false;
    } else if (page) {
        preferences_->Navigate(*page);
        preferences_->keyboard=false;
    } else if (preferences_->setupMode) {
        preferences_->Navigate(SettingsView::Page::Dock);
        preferences_->keyboard=false;
    }
    readAutoStart(*preferences_);
    if (IsIconic(settingsWindow_)) ShowWindow(settingsWindow_,SW_RESTORE);
    RefreshSettings();
    // 静默启动时，首次 ShowWindow 的显示状态可能受启动参数控制。
    // 用户主动打开设置时与其他面板一样明确显示窗口，保留已调整的尺寸和位置。
    SetWindowPos(settingsWindow_,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW|SWP_NOACTIVATE);
#ifndef LUME_PANEL_TEST
    SetForegroundWindow(settingsWindow_);
#endif
    QueueRefresh(true);
}

// 所有入口直接读写同一份模型。关闭设置时不保留布局或绘制缓冲。
void App::RefreshSettings() {
    if (!settingsWindow_ || !preferences_ || IsIconic(settingsWindow_)) return;
    auto& v=*preferences_;
    v.safeMode=safeMode_;
    v.update=updates_.Status();
    v.touchpad=touchpad_.State();
    for (int i=0;i<int(missionHotkeys_.size());++i)
        v.keyUnavailable[i]=model_.missionKeys[i].key && !missionHotkeys_[i];
    if (v.dark!=palette_.dark) {
        v.dark=palette_.dark;
        titleTheme(settingsWindow_,v.dark);
    }
    const int dpi=scaleOf(settingsWindow_);
    RECT client{};
    GetClientRect(settingsWindow_,&client);
    if (v.page==SettingsView::Page::Agent && v.agent.command.empty())
        v.agent.command=SettingsAgent::HelpCommand(SettingsAgent::ProgramPath());
    v.Arrange(model_,MulDiv(client.right,96,dpi),MulDiv(client.bottom,96,dpi),dpi,&fonts_);
    InvalidateRect(settingsWindow_,nullptr,FALSE);
}

void App::RefreshUpdate() {
    if (!preferences_ || !settingsWindow_ || IsIconic(settingsWindow_)) return;
    auto& view=*preferences_;
    if (view.page==SettingsView::Page::Updates) {
        RefreshSettings();
        return;
    }
    // 其他页仅在侧栏提示点变化时重绘，不打断正在按住的设置项。
    auto dot=[](UpdatePhase p){return p==UpdatePhase::Available || p==UpdatePhase::Ready;};
    const bool previous=dot(view.update.phase);
    view.update=updates_.Status();
    if (previous!=dot(view.update.phase)) InvalidateRect(settingsWindow_,nullptr,FALSE);
}

void App::UpdateChanged() {
    using Event=UpdateService::Event;
    const auto event=updates_.Accept();
    if (event==Event::None || closing_) return;
    const bool here=settingsWindow_ && preferences_ && preferences_->page==SettingsView::Page::Updates &&
                    !IsIconic(settingsWindow_) && GetForegroundWindow()==settingsWindow_;
    const bool busy=input_.worker.joinable() || drag_.source || menuOpen_ || updatePrompt_;
    if (event==Event::Notify && !here && !fullScreen_) {
        const auto title=L"微光桌面 "+updates_.Status().version+L" 已发布";
        NotifyBalloon(board_.hwnd,title.c_str(),L"点此打开「启动与更新」，查看版本说明或更新。",
                      NIIF_INFO|NIIF_NOSOUND|NIIF_RESPECT_QUIET_TIME,NIF_REALTIME);
    }
    if (event==Event::Downloaded && here && !busy) updates_.Apply();
    if (event==Event::Restart) {
        if (busy) updates_.Fail(L"请先完成当前操作，再重试更新。");
        else {
            Save();
            if (dirty_) updates_.Fail(L"设置未能保存，暂时无法重启。");
            else if (updates_.Commit()) {PostQuitMessage(0);return;}
        }
    }
    RefreshUpdate();
}

void App::ConfirmUpdate(bool requireConfirmation) {
    if (updatePrompt_ || !settingsWindow_) return;
    if (input_.worker.joinable()) {ZoneName();return;}
    const auto& status=updates_.Status();
    const bool ready=status.phase==UpdatePhase::Ready;
    if (ready && !requireConfirmation) {
        updates_.Apply();
    } else if (!status.version.empty() &&
               (ready || status.phase==UpdatePhase::Available || status.phase==UpdatePhase::Failed)) {
        const auto version=status.version;
        const auto phase=status.phase;
        const auto title=L"更新到微光桌面 "+status.version+L"？";
        const wchar_t* description=ready?
            L"智能体已请求安装下载完成的更新。确认后将安装并重启微光，个人设置和桌面文件会保留。":
            status.installed?
            L"将从项目发布页下载安装版，校验通过后自动安装并重启微光。个人设置和桌面文件会保留。":
            L"将从项目发布页下载快捷版，校验通过后原位更新并重启微光。文件名、位置和个人设置会保留。";
        TASKDIALOG_BUTTON buttons[]={{IDYES,L"更新并重启"},{IDCANCEL,L"稍后"}};
        TASKDIALOGCONFIG prompt{sizeof(prompt)};
        prompt.hwndParent=settingsWindow_;
        prompt.dwFlags=TDF_ALLOW_DIALOG_CANCELLATION|TDF_POSITION_RELATIVE_TO_WINDOW|TDF_USE_HICON_MAIN;
        prompt.hMainIcon=logo_;
        prompt.pszWindowTitle=L"软件更新";
        prompt.pszMainInstruction=title.c_str();
        prompt.pszContent=description;
        prompt.pszFooter=L"将核对文件摘要和校验清单。未签名的版本只能确认文件完整性，无法验证发布者身份。";
        prompt.cButtons=unsigned(std::size(buttons));
        prompt.pButtons=buttons;
        prompt.nDefaultButton=IDCANCEL;
        int result{};
        updatePrompt_=true;
        const auto hr=TaskDialogIndirect(&prompt,&result,nullptr,nullptr);
        updatePrompt_=false;
        FlushDeferred();
        if (FAILED(hr)) updates_.Fail(L"无法显示更新确认，请稍后重试。");
        else if (result==IDYES && !closing_ && settingsWindow_ &&
                 updates_.Status().version==version && updates_.Status().phase==phase) {
            if (ready) updates_.Apply();
            else updates_.Download();
        }
    }
    RefreshUpdate();
}

void App::ResetSettings(ResetMode mode,bool openSetup) {
    if (closing_ || drag_.source) return;
    const bool beforeDock=model_.showDock,beforeMenu=model_.showMenuBar,beforeStage=model_.stageMode;
    const auto beforeStyle=model_.zoneStyle;
    const bool beforeGestures=model_.missionGestures;
    const auto beforeKeys=model_.missionKeys;
    model_.ResetDefaults(mode);
    if (!model_.showZones) active_=false;
    if (!model_.genieEffect) genie_.Stop();
    dockPreview_.Hide();
    dock_.motion.Clear();
    desktopTap_={};
    for (int i=0;i<int(missionHotkeys_.size());++i)
        if (model_.missionKeys[i]!=beforeKeys[i] || (model_.missionKeys[i].key && !missionHotkeys_[i]))
            BindMissionKey(i,model_.missionKeys[i]);
    if (model_.missionGestures!=beforeGestures) {
        if (model_.missionGestures) touchpad_.Start(board_.hwnd,touchpadEvent);
        else touchpad_.Stop();
    }
    updates_.Automatic(model_.autoUpdate);
    if (!model_.autoUpdate) KillTimer(board_.hwnd,FirstUpdate);
    if (model_.stageMode!=beforeStage) SyncStageEnabled(model_.stageMode);
    if (model_.showDock!=beforeDock) SyncBarRunning(true);
    if (model_.showMenuBar!=beforeMenu) SyncBarRunning(false);
    if (model_.zoneStyle!=beforeStyle) SyncZoneStyle();
    if (model_.showDock) LoadPinIcons();
    SyncTabs(model_.windows);
    ApplyShell();
    RefreshGlass();
    RefreshWindows();
    AutoRails();
    dirty_=true;
    Save();
    if (openSetup) OpenSettings(std::nullopt,true);
    else RefreshSettings();
}

void App::ExportDiagnostics() {
    DiagnosticsSummary summary{};
    summary.safeMode=safeMode_;
    summary.crashCount=Diagnostics::Instance().CrashCount();
    summary.showDock=model_.showDock;
    summary.showMenuBar=model_.showMenuBar;
    summary.hideTaskbar=model_.hideTaskbar;
    summary.showZones=model_.showZones;
    summary.stageMode=model_.stageMode;
    summary.displayCount=static_cast<int>(model_.displays.size());
    const auto exported=Diagnostics::Instance().ExportBundle(summary);
    if (!exported.ok) {
        NotifyBalloon(board_.hwnd,L"导出诊断包失败",L"无法写入本地诊断目录，请检查磁盘空间和权限。");
        return;
    }
    const auto selectArg=L"/select,\""+exported.path.wstring()+L"\"";
    ShellExecuteW(settingsWindow_?settingsWindow_:board_.hwnd,L"open",L"explorer.exe",selectArg.c_str(),nullptr,SW_SHOWNORMAL);
    NotifyBalloon(board_.hwnd,L"已导出脱敏诊断包",
                  L"诊断包已保存并定位到文件夹（默认不含原始转储文件）。",NIIF_INFO);
}

void App::ConfirmReset(ResetMode mode) {
    if (updatePrompt_ || closing_) return;
    const bool full=mode==ResetMode::Full;
    const wchar_t* title=full?L"完全初始化微光桌面？":L"恢复微光默认设置？";
    const wchar_t* description=full?
        L"将清除所有个人偏好、程序坞常驻应用和自定义分区规则，并恢复为默认配置（默认启用程序坞，关闭桌面分区和台前调度）。":
        L"将恢复为默认开关与外观（默认启用程序坞，关闭桌面分区和台前调度）。程序坞常驻应用和桌面分区归类会保留。";
    TASKDIALOG_BUTTON buttons[]={{IDYES,full?L"完全初始化":L"恢复默认设置"},{IDCANCEL,L"取消"}};
    TASKDIALOGCONFIG prompt{sizeof(prompt)};
    prompt.hwndParent=settingsWindow_?settingsWindow_:board_.hwnd;
    prompt.dwFlags=TDF_ALLOW_DIALOG_CANCELLATION|TDF_POSITION_RELATIVE_TO_WINDOW|TDF_USE_HICON_MAIN;
    prompt.hMainIcon=logo_;
    prompt.pszWindowTitle=L"初始化设置";
    prompt.pszMainInstruction=title;
    prompt.pszContent=description;
    prompt.pszFooter=L"仅重置微光自身配置，不会删除或移动桌面上的任何真实文件。";
    prompt.cButtons=unsigned(std::size(buttons));
    prompt.pButtons=buttons;
    prompt.nDefaultButton=IDCANCEL;
    int result{};
    updatePrompt_=true;
    const auto hr=TaskDialogIndirect(&prompt,&result,nullptr,nullptr);
    updatePrompt_=false;
    FlushDeferred();
    if (SUCCEEDED(hr) && result==IDYES && !closing_) ResetSettings(mode,full);
}

void App::ApplySetting(SettingsView::Row row) {
    if (!row.enabled || !preferences_ || closing_ || drag_.source || menuOpen_) return;
    using Opt=SettingsView::Option;
    auto& v=*preferences_;
    auto& m=model_;
    switch (row.option) {
    case Opt::Navigate:
        v.Navigate(static_cast<SettingsView::Page>(row.index));
        if (v.page==SettingsView::Page::Updates) readAutoStart(v);
        RefreshSettings();
        return;
    case Opt::CopyAgentPrompt: {
        if (v.page!=SettingsView::Page::Agent || !settingsWindow_) return;
        if (v.keyboard) v.Focus(SettingsView::navCount);
        const auto window=settingsWindow_;
        const auto feedback=v.agent.Copy(window);
        // 剪贴板所有权变化可能触发其他窗口的同步消息。
        if (preferences_.get()!=&v || settingsWindow_!=window || v.page!=SettingsView::Page::Agent) return;
        v.agent.feedback=feedback;
        KillTimer(window,agentCopiedTimer);
        if (feedback==SettingsAgent::Feedback::Copied) SetTimer(window,agentCopiedTimer,2800,nullptr);
        InvalidateRect(window,nullptr,FALSE);
        return;
    }
    case Opt::Project:
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(settingsWindow_,L"open",L"https://github.com/fangears/Lume",
                                                     nullptr,nullptr,SW_SHOWNORMAL))<=32)
            NotifyProblem(L"无法打开项目主页，请检查默认浏览器设置。");
        return;
    case Opt::Dock: SetBarEnabled(true,!m.showDock);return;
    case Opt::TabPreviews:
        m.tabPreviews=!m.tabPreviews;
        dockPreview_.Hide();
        SyncTabs(m.windows);
        break;
    case Opt::MenuBar: SetBarEnabled(false,!m.showMenuBar);return;
    case Opt::AutoZones:
        m.autoZones=!m.autoZones;
        m.Classify();
        Changed();
        return;
    case Opt::Screens:
    case Opt::Desktops:
        if (row.option==Opt::Screens) m.dockScreens=!m.dockScreens;
        else m.dockDesktops=!m.dockDesktops;
        m.firstDock=0;
        dockDirty_=true;
        Changed(false);
        if (row.option==Opt::Desktops && (space_.count!=1 || !m.otherWindows.empty()))
            RefreshWindows();
        else if (IsWindowVisible(dock_.hwnd)) PlaceDock(dock_,m.Dock(),true);
        return;
    case Opt::DockBackground:
        if (row.checked) return;
        m.dockStyle=static_cast<DockStyle>(row.index);
        if (m.dockStyle!=DockStyle::Opaque && palette_.bands.empty() && !glassWorker_.joinable()) RefreshGlass();
        if (IsWindowVisible(dock_.hwnd)) PresentDock(dock_);
        PresentStatus();
        break;
    case Opt::DockZoom:
    case Opt::Magnify:
        if (row.option==Opt::Magnify) {
            m.dockMagnify=!m.dockMagnify;
            dock_.motion.Clear();
        } else {
            if (row.checked) return;
            m.dockZoom=row.index;
        }
        if (IsWindowVisible(dock_.hwnd)) PlaceDock(dock_,m.Dock(),true);
        break;
    case Opt::MissionKey:
        v.recording=v.recording==row.index?-1:row.index;
        v.keyError.clear();
        InvalidateRect(settingsWindow_,nullptr,FALSE);
        return;
    case Opt::MissionPinned: SetMissionPinned(!m.missionPinned);return;
    case Opt::MissionGestures:
        m.missionGestures=!m.missionGestures;
        if (m.missionGestures) touchpad_.Start(board_.hwnd,touchpadEvent);
        else touchpad_.Stop();
        break;
    case Opt::MissionMotion: m.missionMotion=!m.missionMotion;break;
    case Opt::Genie:
        m.genieEffect=!m.genieEffect;
        if (!m.genieEffect) genie_.Stop();
        break;
    case Opt::TryMission:
        v.EndRecording();
        ShowMission(MissionScope::All);
        return;
    case Opt::SystemBar: Fire(bar_,{{},Action::SystemBar});return;
    case Opt::Stage: Fire(bar_,{{},Action::Stage});return;
    case Opt::Position: SetStageSide(row.index,row.side);return;
    case Opt::Reserve: SetReserve(row.index,!m.ReserveStage(row.index));return;
    case Opt::RetryReserve: SetReserve(row.index,true);return;
    case Opt::DesktopTap:
        m.parkOnDesktop=!m.parkOnDesktop;
        desktopTap_={};
        break;
    case Opt::StageMotion:
        m.stageAnimations=!m.stageAnimations;
        if (!m.stageAnimations) {StopTransition();stageBackgrounds_.clear();}
        else RefreshGlass();
        break;
    case Opt::Zones: Fire(bar_,{{},Action::ZoneVisibility});return;
    case Opt::Appearance: SetZoneStyle(static_cast<ZoneStyle>(row.index));return;
    case Opt::ZoneDensity:
        if (m.zoneDensity==static_cast<ZoneDensity>(row.index)) return;
        m.zoneDensity=static_cast<ZoneDensity>(row.index);
        Changed();
        return;
    case Opt::Counts: m.zoneCounts=!m.zoneCounts;Changed();return;
    case Opt::Manage: DestroyWindow(settingsWindow_);Board(true);return;
    case Opt::NewZone: ZoneName();return;
    case Opt::ArrangeZones: m.Arrange();Changed();return;
    case Opt::OpenSetup: v.EnterSetup();RefreshSettings();return;
    case Opt::FinishSetup: DestroyWindow(settingsWindow_);return;
    case Opt::EnterSettings: v.Navigate(SettingsView::Page::Dock);RefreshSettings();return;
    case Opt::ResetDefaults: ConfirmReset(ResetMode::Defaults);return;
    case Opt::ResetAll: ConfirmReset(ResetMode::Full);return;
    case Opt::ExportDiagnostics: ExportDiagnostics();return;
    case Opt::AutoStart: {
        if (!v.autoStart) return;
        const bool desired=!*v.autoStart;
        const bool changed=AutoStart::Set(desired);
        v.autoStart=AutoStart::Enabled();
        v.autoStartError=!changed || v.autoStart!=desired;
        RefreshSettings();
        return;
    }
    case Opt::AutoUpdate:
        m.autoUpdate=!m.autoUpdate;
        updates_.Automatic(m.autoUpdate);
        ClockTick();
        if (!m.autoUpdate) KillTimer(board_.hwnd,FirstUpdate);
        else if (!updatePrompt_) updates_.Check(true);
        Changed(false);
        return;
    case Opt::CheckUpdate: updates_.Check();RefreshUpdate();return;
    case Opt::CancelUpdate: updates_.Cancel();RefreshUpdate();return;
    case Opt::InstallUpdate: ConfirmUpdate();return;
    case Opt::ReleaseNotes: {
        const auto url=update::Notes(updates_.Status().version);
        ShellExecuteW(settingsWindow_,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
        return;
    }
    }
    Changed(false);
}

LRESULT CALLBACK App::SettingsProcedure(HWND h,UINT msg,WPARAM w,LPARAM l) {
    auto* app=reinterpret_cast<App*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        app=static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        app->settingsWindow_=h;
        SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(app));
    }
    if (msg==WM_NCDESTROY && app) {
        SetWindowLongPtrW(h,GWLP_USERDATA,0);
        app->settingsWindow_=nullptr;
        app->preferences_.reset();
        app->QueueRefresh(true);
        app=nullptr;
    }
    if (app && app->preferences_) return app->SettingsMessage(h,msg,w,l);
    return DefWindowProcW(h,msg,w,l);
}

LRESULT App::SettingsMessage(HWND h,UINT msg,WPARAM w,LPARAM l) {
    auto& v=*preferences_;
    auto logical=[h](LPARAM at) {
        const int dpi=scaleOf(h);
        return POINT{MulDiv(GET_X_LPARAM(at),96,dpi),MulDiv(GET_Y_LPARAM(at),96,dpi)};
    };
    auto redraw=[h]{InvalidateRect(h,nullptr,FALSE);};
    switch (msg) {
    case WM_TIMER:
        if (w==agentCopiedTimer) {
            KillTimer(h,agentCopiedTimer);
            if (v.agent.feedback==SettingsAgent::Feedback::Copied) {
                v.agent.feedback=SettingsAgent::Feedback::Idle;
                redraw();
            }
            return 0;
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(w)==WA_INACTIVE && v.recording>=0) {v.EndRecording();redraw();}
        if (LOWORD(w)!=WA_INACTIVE && !HIWORD(w)) {
            SettingsForeground();
            if (v.page==SettingsView::Page::Updates) {
                if (const auto current=AutoStart::Enabled();current!=v.autoStart) {
                    v.autoStart=current;
                    v.autoStartError=false;
                    RefreshSettings();
                }
            }
        }
        QueueRefresh(true);
        break;
    case WM_EXITSIZEMOVE:
    case WM_SHOWWINDOW:
        QueueRefresh(true);
        break;
    case WM_CLOSE: DestroyWindow(h);return 0;
    case WM_GETMINMAXINFO: {
        const auto size=outerSize(480,370,scaleOf(h));
        reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize={size.cx,size.cy};
        return 0;
    }
    case WM_SIZE:
        if (w!=SIZE_MINIMIZED) RefreshSettings();
        QueueRefresh(true);
        return 0;
    case WM_DPICHANGED: {
        const auto& r=*reinterpret_cast<RECT*>(l);
        SetWindowPos(h,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOACTIVATE|SWP_NOZORDER);
        RefreshSettings();
        return 0;
    }
    case WM_ERASEBKGND:return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc=BeginPaint(h,&ps);
        RECT r{};
        GetClientRect(h,&r);
        if (r.right && r.bottom) {
            const int dpi=scaleOf(h);
            HDC buffer=CreateCompatibleDC(dc);
            HBITMAP bitmap=buffer?CreateCompatibleBitmap(dc,r.right,r.bottom):nullptr;
            auto old=bitmap?SelectObject(buffer,bitmap):nullptr;
            v.Draw(old?buffer:dc,dpi,model_,logo_,fonts_,palette_);
            if (old) {
                BitBlt(dc,0,0,r.right,r.bottom,buffer,0,0,SRCCOPY);
                SelectObject(buffer,old);
            }
            if (bitmap) DeleteObject(bitmap);
            if (buffer) DeleteDC(buffer);
        }
        EndPaint(h,&ps);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(l)==HTCLIENT && v.hot>=0) {SetCursor(LoadCursorW(nullptr,IDC_HAND));return TRUE;}
        break;
    case WM_MOUSEMOVE: {
        const auto at=logical(l);
        if (v.thumbOffset>=0) {
            const int travel=v.height-v.Scrollbar().h-8;
            if (travel>0 && v.Scroll(MulDiv(at.y-4-v.thumbOffset,v.limit,travel)-v.scroll)) redraw();
            return 0;
        }
        if (!v.tracking) {
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,h,0};
            v.tracking=TrackMouseEvent(&track)!=FALSE;
        }
        const auto hit=v.Hit(at);
        if (v.hot!=hit) {
            v.hot=hit;
            SetCursor(LoadCursorW(nullptr,hit>=0?IDC_HAND:IDC_ARROW));
            redraw();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        v.tracking=false;
        if (v.hot>=0) {v.hot=-1;redraw();}
        return 0;
    case WM_LBUTTONDOWN: {
        v.keyboard=false;
        const auto at=logical(l);
        const int target=v.Hit(at);
        if (v.recording>=0 && (target<0 || v.rows[target].option!=SettingsView::Option::MissionKey)) {
            v.EndRecording();
            redraw();
        }
        const auto thumb=v.Scrollbar();
        if (thumb.h && at.x>=v.width-14) {
            if (at.y>=thumb.y && at.y<thumb.bottom()) {
                v.thumbOffset=at.y-thumb.y;
                SetCapture(h);
            } else if (v.Scroll((at.y<thumb.y?-1:1)*(v.height-48))) redraw();
            return 0;
        }
        v.hot=v.pressed=v.Hit(at);
        if (v.pressed>=0) {v.focus=v.pressed;SetCapture(h);}
        redraw();
        return 0;
    }
    case WM_LBUTTONUP: {
        const int selected=v.pressed;
        const int hit=v.Hit(logical(l));
        v.pressed=v.thumbOffset=-1;
        if (GetCapture()==h) ReleaseCapture();
        redraw();
        if (selected>=0 && selected==hit) ApplySetting(v.rows[hit]);
        return 0;
    }
    case WM_CAPTURECHANGED:
        v.pressed=v.thumbOffset=-1;
        redraw();
        return 0;
    case WM_MOUSEWHEEL:
        v.wheel+=GET_WHEEL_DELTA_WPARAM(w);
        if (v.Scroll(-48*(v.wheel/WHEEL_DELTA))) redraw();
        v.wheel%=WHEEL_DELTA;
        return 0;
    case WM_SYSKEYDOWN:
    case WM_KEYDOWN:
        if (v.recording>=0) {
            if ((l&(1LL<<30)) || w==VK_CONTROL || w==VK_MENU || w==VK_SHIFT || w==VK_LWIN || w==VK_RWIN)
                return 0;
            const auto held=[](int key){return (GetKeyState(key)&0x8000)!=0;};
            UINT modifiers=(held(VK_CONTROL)?MOD_CONTROL:0) | (held(VK_MENU)?MOD_ALT:0) |
                           (held(VK_SHIFT)?MOD_SHIFT:0) | (held(VK_LWIN)||held(VK_RWIN)?MOD_WIN:0);
            RecordMissionKey({modifiers,UINT(w)});
            return 0;
        }
        if (msg==WM_SYSKEYDOWN) break;
        if (w=='C' && !v.setupMode && v.page==SettingsView::Page::Agent && (GetKeyState(VK_CONTROL)&0x8000) &&
            !(GetKeyState(VK_MENU)&0x8000)) {
            constexpr int copy=SettingsView::navCount;
            if (!(l&(1LL<<30)) && int(v.rows.size())>copy && v.rows[copy].option==SettingsView::Option::CopyAgentPrompt) {
                v.keyboard=true;
                ApplySetting(v.rows[copy]);
            }
            return 0;
        }
        switch (w) {
        case VK_ESCAPE: DestroyWindow(h);return 0;
        case VK_TAB: v.Focus(v.focus+((GetKeyState(VK_SHIFT)&0x8000)?-1:1));break;
        case VK_UP: v.Focus(v.focus-1);break;
        case VK_DOWN: v.Focus(v.focus+1);break;
        case VK_LEFT:case VK_RIGHT: {
            using Opt=SettingsView::Option;
            const auto option=v.focus>=0?v.rows[v.focus].option:Opt::Navigate;
            if (option==Opt::Position || option==Opt::Appearance || option==Opt::ZoneDensity ||
                option==Opt::DockZoom || option==Opt::DockBackground) {
                const auto next=v.focus+(w==VK_RIGHT?1:-1);
                if (next>=0 && next<int(v.rows.size()) && v.rows[next].option==option &&
                    (option!=Opt::Position || v.rows[next].index==v.rows[v.focus].index) && v.Focus(next))
                    ApplySetting(v.rows[next]);
            } else if (!v.setupMode) v.Focus(w==VK_LEFT?static_cast<int>(v.page):SettingsView::navCount);
            else v.Focus(v.focus+(w==VK_RIGHT?1:-1));
            break;
        }
        case VK_HOME: v.Scroll(-v.limit);break;
        case VK_END: v.Scroll(v.limit);break;
        case VK_PRIOR: v.Scroll(48-v.height);break;
        case VK_NEXT: v.Scroll(v.height-48);break;
        case VK_RETURN:case VK_SPACE:
            if (v.focus>=0 && !(l&(1LL<<30))) ApplySetting(v.rows[v.focus]);
            return 0;
        default:return DefWindowProcW(h,msg,w,l);
        }
        redraw();
        return 0;
    }
    return DefWindowProcW(h,msg,w,l);
}
} // namespace lume
