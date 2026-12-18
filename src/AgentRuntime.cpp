#include "AgentRuntime.h"
#include "App.h"
#include "Services/AutoStart.h"
#include "Services/QuickSettings.h"

namespace lume {
using namespace agent;
namespace {
constexpr const wchar_t* pages[]{L"dock",L"stage",L"zones",L"mission",L"agent",L"updates"};
static_assert(std::size(pages)==SettingsView::pageCount);
constexpr const wchar_t* phases[]{L"idle",L"checking",L"current",L"available",L"downloading",L"ready",L"applying",L"failed"};
static_assert(std::size(phases)==size_t(UpdatePhase::Failed)+1);
static_assert(std::size(AgentRuntime::desktopActions)==size_t(DesktopAction::Zones)+1);
bool visible(HWND h) {return h && IsWindowVisible(h)!=FALSE;}
bool used(const std::array<int,2>& ids,int id) {return std::ranges::find(ids,id)!=ids.end();}
}

desktop::Result App::RunAgent(desktop::Operation op,std::string_view bytes) {
    if (switchingSpace_ && (op==desktop::Operation::AgentApply || op==desktop::Operation::AgentAction))
        return desktop::Failure(5,L"正在切换桌面，请稍后再试。");
    if (mission_.Active() && op==desktop::Operation::AgentApply)
        return desktop::Failure(5,L"请先关闭调度中心，再修改布局。");
    agentBusy_=true;
    struct Reset {bool& busy;~Reset(){busy=false;}} reset{agentBusy_};
    AgentRuntime bridge(*this);
    auto env=agent::Local(&bridge);
    return agent::Evaluate(model_,settings_,op,bytes,env);
}

AgentRuntime::~AgentRuntime() {
    // 计划未能保存时，只归还本次新申请的键。交换两个现有快捷键不需重新注册。
    for (int id:prepared)
        if (id && !used(app.missionHotkeys_,id)) UnregisterHotKey(app.board_.hwnd,id);
}

bool AgentRuntime::PrepareKeys(const std::array<MissionKey,2>& keys,const std::array<bool,2>& requested) {
    const auto& original=app.model_.missionKeys;
    const auto& ids=app.missionHotkeys_;
    for (int i=0;i<2;++i) {
        const auto key=keys[i];
        if (!key.key) continue;
        if (key==original[i] && (ids[i] || !requested[i])) {prepared[i]=ids[i];continue;}
        if (key==original[1-i] && ids[1-i]) {prepared[i]=ids[1-i];continue;}
        int id=3;
        while (used(ids,id) || used(prepared,id)) ++id;
        if (!RegisterHotKey(app.board_.hwnd,id,key.modifiers|MOD_NOREPEAT,key.key)) return false;
        prepared[i]=id;
    }
    return true;
}

void AgentRuntime::CommitKeys() {
    for (const int id:app.missionHotkeys_) if (id && !used(prepared,id)) UnregisterHotKey(app.board_.hwnd,id);
    app.missionHotkeys_=prepared;
    if (app.preferences_) app.preferences_->keyError.clear();
    app.RefreshSettings();
}

bool AgentRuntime::Committed(const Model& before) {
    auto& m=app.model_;
    KillTimer(app.board_.hwnd,App::SaveLayout);
    app.dirty_=false;
    const bool stage=m.stageMode!=before.stageMode;
    const bool sides=m.stageSides!=before.stageSides || m.useFullWidth!=before.useFullWidth;
    const bool bars=m.showDock!=before.showDock || m.showMenuBar!=before.showMenuBar || m.hideTaskbar!=before.hideTaskbar;
    const bool zones=m.showZones!=before.showZones;
    const bool across=m.dockDesktops!=before.dockDesktops || m.dockScreens!=before.dockScreens;
    const auto dock=m.showDock,menu=m.showMenuBar,hide=m.hideTaskbar,show=m.showZones;
    if (m.parkOnDesktop!=before.parkOnDesktop) app.desktopTap_={};
    if (!m.genieEffect && before.genieEffect) app.genie_.Stop();
    if (!m.stageAnimations && before.stageAnimations) {app.StopTransition();app.stageBackgrounds_.clear();}
    if (stage) app.SyncStageEnabled(m.stageMode);
    if (sides && m.stageMode) for (size_t i=0;i<m.stageDisplays.size();++i) {
        if (m.ReserveStage(i) && !before.ReserveStage(i)) {
            app.pauseSideSpace_=false;
            if (auto* rail=app.RailFor(m.stageDisplays[i].screen)) {
                rail->strip.pinned=true;
                app.ArmRail(*rail,true);
            }
        }
    }
    if (m.missionGestures!=before.missionGestures) {
        if (m.missionGestures) app.touchpad_.Start(app.board_.hwnd,touchpadEvent);
        else app.touchpad_.Stop();
    }
    if (m.autoUpdate!=before.autoUpdate) {
        app.updates_.Automatic(m.autoUpdate);
        if (!m.autoUpdate) KillTimer(app.board_.hwnd,App::FirstUpdate);
        else app.updates_.Check(true);
        app.ClockTick();
    }
    if (m.zoneStyle!=before.zoneStyle) app.SyncZoneStyle();
    if (zones && !m.showZones) app.active_=false;
    if (m.showDock!=before.showDock) app.SyncBarRunning(true);
    if (m.showMenuBar!=before.showMenuBar) app.SyncBarRunning(false);
    if (bars || zones) app.ApplyShell();
    else if (stage || sides) app.WorkArea();
    if (bars || zones || m.dockStyle!=before.dockStyle || m.stageAnimations!=before.stageAnimations)
        app.RefreshGlass();
    if (across) m.firstDock=0;
    app.dockPreview_.Hide();
    app.dock_.motion.Clear();
    app.dockDirty_=true;
    if (m.showDock) {
        app.LoadPinIcons();
        if (m.tabPreviews!=before.tabPreviews || m.showDock!=before.showDock) app.SyncTabs(m.windows);
    }
    app.palette_.art.Retain(m);
    if (stage || sides || bars || across) {
        app.RefreshWindows();
        app.AutoRails();
    } else app.Render();
    if (app.preferences_) {
        app.preferences_->autoStart=AutoStart::Enabled();
        app.preferences_->autoStartError=false;
    }
    app.RefreshSettings();
    if (zones) app.agentZonesPending_=m.showZones && app.watchingFiles_ && !m.desktopReady;
    if (dock!=m.showDock || menu!=m.showMenuBar || hide!=m.hideTaskbar || show!=m.showZones) {
        // 系统拒绝占位后，避免下次载入时再次尝试已回退的设置。
        app.Changed(false);
        app.Save();
    }
    return !app.dirty_;
}

void App::FinishAgentZones() {
    // 启用分区会异步补读图标。仅需处理刚由命令开启、但在首次呈现前回退的配置。
    if (!std::exchange(agentZonesPending_,false) || model_.showZones) return;
    Changed(false);
    Save();
}

JsonObject AgentRuntime::Inspect() const {
    const auto& m=app.model_;
    JsonObject state;
    state.SetNamedValue(L"settingsPage",Text(app.preferences_?pages[int(app.preferences_->page)]:L""));
    state.SetNamedValue(L"zonesOpen",Boolean(app.active_));
    const bool loading=!m.desktopReady || app.worker_.joinable() || app.desktopDirty_;
    state.SetNamedValue(L"zoneDisplay",Text(!app.active_ && !m.showZones?L"hidden":loading?L"loading":L"ready"));
    state.SetNamedValue(L"controlOpen",Boolean(visible(app.control_.hwnd)));
    const auto quick=QuickSettingsWindow();
    state.SetNamedValue(L"quickSettingsOpen",Boolean(quick!=nullptr));
    state.SetNamedValue(L"quickSettingsFocused",Boolean(quick && quick==GetForegroundWindow()));
    state.SetNamedValue(L"mission",Text(!app.mission_.Active()?L"":app.mission_.Scope()==MissionScope::All?L"all":L"current"));
    state.SetNamedValue(L"trayOpen",Boolean(visible(app.trayPanel_.hwnd)));
    state.SetNamedValue(L"trayCanExpand",Boolean(app.trayService_.CanExpand()));
    if (visible(app.trayPanel_.hwnd)) {
        state.SetNamedValue(L"trayOffset",Number(app.trayPanel_.layout.offset));
        state.SetNamedValue(L"trayMaxOffset",Number(app.trayPanel_.layout.maxOffset));
    }
    state.SetNamedValue(L"downloadsOpen",Boolean(visible(app.downloads_.hwnd)));
    state.SetNamedValue(L"loadingDownloads",Boolean(m.loadingDownloads));
    state.SetNamedValue(L"calendarOpen",Boolean(visible(app.calendar_.hwnd)));
    const auto& date=m.calendarDate;
    if (visible(app.calendar_.hwnd)) state.SetNamedValue(L"date",Number(date.wYear*10000+date.wMonth*100+date.wDay));
    state.SetNamedValue(L"systemTaskbarHidden",Boolean(m.systemHidden));
    state.SetNamedValue(L"statusArea",Text(m.showMenuBar?L"top":m.StatusAtDock()?L"bottom":L"hidden"));
    JsonObject devices;
    if (m.battery.Visible()) {
        devices.SetNamedValue(L"battery",Number(m.battery.percent));
        devices.SetNamedValue(L"plugged",Boolean(m.battery.plugged));
        devices.SetNamedValue(L"charging",Boolean(m.battery.charging));
    }
    if (m.HasStatus()) {
        devices.SetNamedValue(L"network",Text(m.StatusTip(Action::Network)));
        devices.SetNamedValue(L"bluetooth",Text(m.StatusTip(Action::Bluetooth)));
        if (m.status.volume>=0) {
            devices.SetNamedValue(L"volume",Number(m.status.volume));
            devices.SetNamedValue(L"muted",Boolean(m.status.muted));
        }
    }
    state.SetNamedValue(L"devices",devices);
    state.SetNamedValue(L"stageEnabled",Boolean(app.stage_.Enabled()));
    state.SetNamedValue(L"desktopAction",Text(desktopActions[int(m.desktopAction)]));
    state.SetNamedValue(L"desktopName",Text(m.desktopName));
    state.SetNamedValue(L"desktopIndex",Number(m.desktopIndex));
    state.SetNamedValue(L"desktopCount",Number(m.desktopCount));
    state.SetNamedValue(L"dockOffset",Number(m.firstDock));
    state.SetNamedValue(L"dockMaxOffset",Number(app.dock_.layout.maxOffset));
    JsonArray hotkeys;
    for (const int key:app.missionHotkeys_) hotkeys.Append(Boolean(key!=0));
    state.SetNamedValue(L"registeredMissionKeys",hotkeys);
    JsonObject update;
    const auto& status=app.updates_.Status();
    update.SetNamedValue(L"phase",Text(phases[int(status.phase)]));
    update.SetNamedValue(L"version",Text(status.version));
    update.SetNamedValue(L"installed",Boolean(status.installed));
    update.SetNamedValue(L"progress",Number(status.progress));
    update.SetNamedValue(L"detail",Text(status.detail));
    state.SetNamedValue(L"update",update);

    JsonArray windows;
    for (int i=0;i<m.WindowCount();++i) {
        const auto& w=*m.DockItem(i);
        if (!w.Identity().Live()) continue;
        JsonObject item;
        item.SetNamedValue(L"id",Text(WindowId(w)));
        item.SetNamedValue(L"name",Text(w.appName));
        item.SetNamedValue(L"title",Text(w.title));
        item.SetNamedValue(L"active",Boolean(w.isActive));
        item.SetNamedValue(L"minimized",Boolean(w.isMinimized));
        item.SetNamedValue(L"stageParked",Boolean(w.stageParked));
        item.SetNamedValue(L"onStage",Boolean(size_t(i)<m.windows.size() && app.stage_.Enabled() && !m.MinimizedInDock(w)));
        item.SetNamedValue(L"otherDesktop",Boolean(size_t(i)>=m.windows.size()));
        item.SetNamedValue(L"desktop",Number(w.desktopIndex));
        item.SetNamedValue(L"canPin",Boolean(m.CanPin(DockTarget::From(w))));
        const auto screen=std::ranges::find(m.displays,w.monitor);
        if (screen!=m.displays.end()) item.SetNamedValue(L"display",Number(double(screen-m.displays.begin()+1)));
        const auto temporary=std::ranges::find(m.dockApps,i);
        if (temporary!=m.dockApps.end()) item.SetNamedValue(L"position",Number(double(temporary-m.dockApps.begin())));
        const auto pin=std::ranges::find(m.pins,i,&DockPin::window);
        if (pin!=m.pins.end()) item.SetNamedValue(L"pin",Text(pin->target.name));
        if (const auto group=app.stage_.ManualGroup(w,app.space_.id))
            item.SetNamedValue(L"manualGroup",Number(double(group)));
        if (w.snapGroup) item.SetNamedValue(L"snapGroup",Text(std::to_wstring(w.snapGroup)));
        windows.Append(item);
    }
    state.SetNamedValue(L"windows",windows);
    JsonArray rails;
    for (size_t i=0;i<m.stageDisplays.size();++i) {
        auto* rail=app.RailFor(m.stageDisplays[i].screen);
        if (!rail) continue;
        JsonObject item;
        item.SetNamedValue(L"index",Number(double(i+1)));
        item.SetNamedValue(L"open",Boolean(rail->strip.open && m.stageMode));
        item.SetNamedValue(L"visible",Boolean(visible(rail->hwnd)));
        item.SetNamedValue(L"pinned",Boolean(rail->strip.pinned && m.stageMode));
        item.SetNamedValue(L"offset",Number(rail->layout.offset));
        item.SetNamedValue(L"maxOffset",Number(rail->layout.maxOffset));
        rails.Append(item);
    }
    state.SetNamedValue(L"rails",rails);
    JsonArray zones;
    for (const auto& [id,z]:app.zones_) if (visible(z->hwnd)) {
        const auto zone=m.zones.find(id);
        if (zone==m.zones.end()) continue;
        const auto& data=zone->second;
        JsonObject item;
        item.SetNamedValue(L"zone",Number(id));
        item.SetNamedValue(L"folded",Boolean(data.folded));
        item.SetNamedValue(L"count",Number(double(data.files.size())));
        const auto box=z->layout.bounds;
        JsonArray bounds;
        for (const auto n:{box.x,box.y,box.w,box.h}) bounds.Append(Number(n));
        item.SetNamedValue(L"bounds",bounds);
        if (data.folded) {
            item.SetNamedValue(L"offset",data.browse>=0?Number(data.browse):JsonValue::CreateNullValue());
            item.SetNamedValue(L"maxOffset",data.files.empty()?JsonValue::CreateNullValue():Number(int(data.files.size())-1));
        } else {
            item.SetNamedValue(L"offset",Number(z->layout.offset));
            item.SetNamedValue(L"maxOffset",Number(z->layout.maxOffset));
        }
        zones.Append(item);
    }
    state.SetNamedValue(L"visibleZones",zones);
    JsonArray tray;
    for (size_t i=0;i<m.trayItems.size();++i) {
        const auto& icon=m.trayItems[i];
        if (!icon.id) continue;
        JsonObject item;
        item.SetNamedValue(L"id",Text(std::to_wstring(icon.id)));
        item.SetNamedValue(L"name",Text(icon.tooltip));
        item.SetNamedValue(L"overflow",Boolean(icon.overflow));
        item.SetNamedValue(L"click",Boolean(icon.CanRequest(TrayGesture::Click)));
        item.SetNamedValue(L"doubleClick",Boolean(icon.CanRequest(TrayGesture::DoubleClick)));
        item.SetNamedValue(L"menu",Boolean(icon.CanRequest(TrayGesture::Context)));
        tray.Append(item);
    }
    state.SetNamedValue(L"tray",tray);
    JsonArray downloads;
    if (visible(app.downloads_.hwnd)) for (const auto& entry:m.downloads) downloads.Append(Text(entry.path));
    state.SetNamedValue(L"downloads",downloads);
    return state;
}
} // namespace lume
