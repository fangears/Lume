#include "AgentRuntime.h"
#include "App.h"
#include "FileRename.h"
#include "Services/ZonePlan.h"
#include <shellapi.h>
#include <shlobj.h>

namespace lume {
using namespace agent;
using desktop::Invalid;
namespace {
bool reveal(const std::wstring& path) {
    if (path.empty()) return false;
    auto* item=ILCreateFromPathW(path.c_str());
    if (!item) return false;
    const auto hr=SHOpenFolderAndSelectItems(item,0,nullptr,0);
    ILFree(item);
    return SUCCEEDED(hr);
}

bool open(HWND owner,const wchar_t* path) {
    if (!path || !*path) return false;
    SHELLEXECUTEINFOW info{sizeof(info)};
    info.hwnd=owner;
    info.fMask=SEE_MASK_FLAG_NO_UI|SEE_MASK_ASYNCOK;
    info.lpFile=path;
    info.nShow=SW_SHOWNORMAL;
    return ShellExecuteExW(&info)!=FALSE;
}

const Spec& actionSpec(const JsonObject& plan) {
    const auto name=String(plan,L"action");
    const auto entry=std::ranges::find_if(actions,[&](const auto& e) {return e.action==name;});
    if (entry==std::end(actions)) throw Invalid{L"未知即时操作，请先查看帮助。"};
    for (const auto& pair:plan) {
        auto key=pair.Key();
        if (key!=L"version" && key!=L"action" && !(entry->first && key==entry->first) &&
            !(entry->second && key==entry->second)) throw Invalid{L"该即时操作不接受此参数。"};
    }
    if ((entry->first && !plan.HasKey(entry->first)) || (entry->second && !plan.HasKey(entry->second)))
        throw Invalid{L"该即时操作缺少必填参数。"};
    return *entry;
}
}

bool AgentRuntime::OpenSystem(const std::wstring& target) {
    const auto host=app.board_.hwnd;
    struct Folder {const wchar_t* name;const KNOWNFOLDERID* id;};
    constexpr Folder folders[]={{L"home",&FOLDERID_Profile},{L"desktop",&FOLDERID_Desktop},
        {L"downloads",&FOLDERID_Downloads},{L"pictures",&FOLDERID_Pictures},{L"documents",&FOLDERID_Documents}};
    for (const auto& f:folders) if (target==f.name) {
        PWSTR path{};
        if (FAILED(SHGetKnownFolderPath(*f.id,0,nullptr,&path))) return false;
        const bool ok=open(host,path);
        CoTaskMemFree(path);
        return ok;
    }
    if (target==L"date") return open(host,L"ms-settings:dateandtime");
    if (target==L"taskbar") return open(host,L"ms-settings:taskbar");
    if (target==L"project") return open(host,L"https://github.com/fangears/Lume");
    if (target==L"quickSettings") return app.OpenQuickSettings();
    if (target==L"network") return app.OpenDeviceSettings(Action::Network);
    if (target==L"bluetooth") return app.OpenDeviceSettings(Action::Bluetooth);
    if (target==L"volume") return app.OpenDeviceSettings(Action::Volume);
    if (target==L"battery") return app.OpenDeviceSettings(Action::Battery);
    struct Link {const wchar_t* name;Action action;};
    constexpr Link links[]={{L"start",Action::Start},{L"overview",Action::Overview},{L"trash",Action::Trash}};
    for (const auto& link:links) if (target==link.name) {
        app.Fire(app.dock_,{{},link.action});
        return true;
    }
    throw Invalid{L"系统入口必须来自帮助中列出的目标。"};
}

bool AgentRuntime::FileAction(Verb verb,const JsonObject& plan,JsonObject& response) {
    const auto path=String(plan,L"path");
    const bool download=verb==Verb::DownloadOpen || verb==Verb::DownloadReveal;
    if (download && (!IsWindowVisible(app.downloads_.hwnd) || app.model_.loadingDownloads))
        throw Invalid{L"请先打开下载面板并等待读取完成。"};
    const auto& items=download?app.model_.downloads:app.model_.files;
    const auto it=std::ranges::find(items,path,&DesktopItem::path);
    if (it==items.end()) throw Invalid{L"指定路径不在当前清单中。"};
    if (verb==Verb::FileRename) {
        std::wstring renamed;
        if (const auto error=RenameListedFile(*it,String(plan,L"name"),renamed)) throw Invalid{error};
        if (renamed!=path) {
            app.AdoptRename(path,renamed);
            app.Save();
        }
        response.SetNamedValue(L"path",Text(renamed));
        response.SetNamedValue(L"layoutSaved",Boolean(!app.dirty_));
        return true;
    }
    if (download) app.StackDownloads(false);
    if (app.active_) app.Board(false);
    if (verb==Verb::FileReveal || verb==Verb::DownloadReveal) return reveal(path);
    return open(app.board_.hwnd,path.c_str());
}

bool AgentRuntime::WindowAction(Verb verb,const JsonObject& plan) {
    auto& m=app.model_;
    const int i=FindWindowItem(m,String(plan,L"window"));
    const auto w=*m.DockItem(i);
    const bool here=size_t(i)<m.windows.size();
    switch (verb) {
    case Verb::Activate: {
        const bool mission=app.mission_.Active();
        if (mission) {app.mission_.Close();app.refreshAfterMission_=true;}
        return app.SwitchTo(app.dock_,i,{},false,true,mission);
    }
    case Verb::Minimize:
        if (!here) return false;
        app.StopTransition(w.monitor);
        if (!app.windows_.Minimize(w.handle)) return false;
        break;
    case Verb::Recover: return here && app.windows_.Recover(w.handle);
    case Verb::Group: {
        const auto front=std::ranges::find(m.windows,true,&WindowItem::isActive);
        if (!here || !app.stage_.Enabled() || front==m.windows.end() || front->handle==w.handle ||
            front->snapGroup || w.snapGroup || front->monitor!=w.monitor || app.space_.id==GUID{}) return false;
        if (!app.SwitchTo(app.dock_,i,{},true,true)) return false;
        break;
    }
    case Verb::Separate:
        if (!here || !app.stage_.ManualGroup(w,app.space_.id)) return false;
        app.stage_.Separate(w,app.space_.id);
        break;
    case Verb::Close: return menu::CloseTask(w);
    case Verb::CloseAll: {
        auto members=m.DockMembers(i);
        if (members.empty() || std::ranges::find(members,i)==members.end()) return false;
        bool closed=true;
        for (int member:members) closed=menu::CloseTask(*m.DockItem(member)) && closed;
        return closed;
    }
    case Verb::EndTask:
        if (!menu::CanEndTask(w)) return false;
        app.agentEndTask_=w;
        if (PostMessageW(app.board_.hwnd,agentConfirm,0,0)) return true;
        app.agentEndTask_.reset();
        return false;
    case Verb::Launch:return DockTarget::From(w).Launch(app.board_.hwnd);
    case Verb::NewWindow: case Verb::PrivateWindow:
        return DockTarget::From(w).Launch(app.board_.hwnd,verb==Verb::NewWindow?DockTask::NewWindow:DockTask::PrivateWindow);
    case Verb::RevealApp:return reveal(w.exePath);
    case Verb::DockMove: {
        const auto it=std::ranges::find(m.dockApps,i);
        if (it==m.dockApps.end()) return false;
        const int from=int(it-m.dockApps.begin());
        const int to=Integer(plan.GetNamedNumber(L"position"),0,int(m.dockApps.size())-1);
        if (from!=to) {
            if (!m.MoveDockItem(m.PinnedCount()+from,{to,false})) return false;
            if (IsWindowVisible(app.dock_.hwnd)) app.PlaceDock(app.dock_,m.Dock(),true);
        }
        return true;
    }
    default:return false;
    }
    app.QueueRefresh(true);
    return true;
}

desktop::Result AgentRuntime::Execute(const JsonObject& plan) {
    const auto& spec=actionSpec(plan);
    const auto verb=spec.verb;
    auto& m=app.model_;
    if (app.mission_.Active() && verb!=Verb::Mission && verb!=Verb::EndMission && verb!=Verb::Exit &&
        verb!=Verb::Settings && verb!=Verb::Activate)
        return desktop::Failure(5,L"请先关闭调度中心，再执行该操作。");
    JsonObject output;
    bool accepted=true;
    switch (verb) {
    case Verb::Settings: {
        using Page=SettingsView::Page;
        const auto page=String(plan,L"page");
        if (page==L"dock") app.OpenSettings(Page::Dock);
        else if (page==L"stage") app.OpenSettings(Page::Stage);
        else if (page==L"zones") app.OpenSettings(Page::Zones);
        else if (page==L"mission") app.OpenSettings(Page::Mission);
        else if (page==L"agent") app.OpenSettings(Page::Agent);
        else if (page==L"updates") app.OpenSettings(Page::Updates);
        else throw Invalid{L"未识别的设置页面。"};
        accepted=IsWindowVisible(app.settingsWindow_)!=FALSE;
        break;
    }
    case Verb::Setup:
        app.OpenSettings(std::nullopt,true);
        accepted=IsWindowVisible(app.settingsWindow_)!=FALSE;
        break;
    case Verb::ResetSettings: {
        const auto scope=String(plan,L"scope");
        if (scope!=L"defaults" && scope!=L"all") throw Invalid{L"重置范围只支持 defaults 或 all。"};
        app.agentReset_=scope==L"all"?ResetMode::Full:ResetMode::Defaults;
        accepted=PostMessageW(app.board_.hwnd,agentConfirm,0,0)!=FALSE;
        if (!accepted) app.agentReset_.reset();
        break;
    }
    case Verb::CloseSettings:if (app.settingsWindow_) accepted=DestroyWindow(app.settingsWindow_)!=FALSE;break;
    case Verb::Board:app.Board(true);break;
    case Verb::CloseBoard:app.Board(false);break;
    case Verb::Locate: case Verb::ZonePage: {
        const int zone=Integer(plan.GetNamedNumber(L"zone"),1,64);
        const auto it=m.zones.find(zone);
        if (it==m.zones.end() || it->second.merged || (!m.autoZones && zone<otherZone))
            throw Invalid{L"分区不可用，请读取分区清单。"};
        if (verb==Verb::Locate) {
            it->second.folded=false;
            app.Board(true,zone);
            app.Changed(false);
        } else {
            const auto current=app.zones_.find(zone);
            if (current==app.zones_.end() || !IsWindowVisible(current->second->hwnd))
                throw Invalid{L"请先显示该分区。"};
            auto& z=it->second;
            if (z.folded) {
                z.browse=Integer(plan.GetNamedNumber(L"offset"),0,int(z.files.size())-1);
                InvalidateRect(current->second->hwnd,nullptr,FALSE);
            } else {
                z.offset=Integer(plan.GetNamedNumber(L"offset"),0,current->second->layout.maxOffset);
                app.RenderZones();
            }
        }
        break;
    }
    case Verb::Rail: case Verb::RailPage: case Verb::Retry: {
        const auto index=FindDisplay(m,plan);
        auto* rail=app.RailFor(m.stageDisplays[index].screen);
        if (!rail || !app.stage_.Enabled()) throw Invalid{L"请先开启该屏幕的台前调度。"};
        if (verb==Verb::Retry) {
            if (!m.ReserveStage(index)) throw Invalid{L"请先开启该屏幕的预留空间。"};
            app.SetReserve(index,true);
        } else if (verb==Verb::Rail) {
            const auto show=plan.GetNamedBoolean(L"visible");
            app.desktopRevealed_=false;
            rail->strip.pinned=show;
            app.ArmRail(*rail,show);
            app.UpdateStageSpace();
        } else {
            if (!rail->strip.open) throw Invalid{L"请先展开该侧栏。"};
            rail->strip.offset=Integer(plan.GetNamedNumber(L"offset"),0,rail->layout.maxOffset);
            app.RenderRail(*rail,false);
        }
        break;
    }
    case Verb::Mission: {
        const auto value=String(plan,L"scope");
        if (value!=L"all" && value!=L"current") throw Invalid{L"调度中心范围无效。"};
        const auto scope=value==L"all"?MissionScope::All:MissionScope::Current;
        if (!app.mission_.Active() || app.mission_.Scope()!=scope) app.ShowMission(scope);
        accepted=app.mission_.Active();
        break;
    }
    case Verb::EndMission:if (app.mission_.Active()) app.FinishMission(true);break;
    case Verb::Desktop:accepted=app.ShowDesktop();break;
    case Verb::RevealDesktop: {
        const auto next=app.reveal_.Next(m.windows,app.space_.id,app.stage_.Enabled());
        if (String(plan,L"expected")!=desktopActions[int(next)] || app.space_.id!=app.windows_.CurrentDesktop().id) {
            m.desktopAction=next;
            return desktop::Failure(6,L"控制中心的动作与请求不一致，请重新核对运行清单。");
        }
        app.Control(false);
        if (next==DesktopAction::Zones) app.Board(true);
        else {
            if (app.active_) app.Board(false);
            accepted=app.reveal_.Run(next,m.windows,app.space_.id);
            m.desktopAction=app.reveal_.Next(m.windows,app.space_.id,app.stage_.Enabled());
            app.QueueRefresh();
        }
        break;
    }
    case Verb::Activate: case Verb::Minimize: case Verb::Recover: case Verb::Group: case Verb::Separate:
    case Verb::Close: case Verb::CloseAll: case Verb::EndTask: case Verb::NewWindow: case Verb::PrivateWindow:
    case Verb::Launch: case Verb::RevealApp: case Verb::DockMove:
        accepted=WindowAction(verb,plan);break;
    case Verb::WindowDocuments: case Verb::WindowDocument: case Verb::Tabs: case Verb::Tab: {
        const auto i=FindWindowItem(m,String(plan,L"window"));
        if ((verb==Verb::Tabs || verb==Verb::Tab) && size_t(i)>=m.windows.size())
            throw Invalid{L"请先切换到该浏览器所在桌面。"};
        const auto window=*m.DockItem(i);
        accepted=LookupAction(verb,plan,window,output);
        break;
    }
    case Verb::LaunchPin: case Verb::OpenPin: case Verb::NewPin: case Verb::PrivatePin:
    case Verb::RevealPin: case Verb::PinDocuments: case Verb::PinDocument: {
        const auto name=String(plan,L"name");
        int slot=-1;
        for (int i=0;i<m.PinnedCount();++i) if (m.pins[i].target.name==name) {
            if (slot!=-1) throw Invalid{L"有多个同名常驻应用，请先为常驻列表设置不同名称。"};
            slot=i;
        }
        if (slot==-1) throw Invalid{L"请使用当前常驻应用名称。"};
        const auto target=m.pins[slot].target;
        const auto i=m.DockWindow(slot);
        if (verb==Verb::LaunchPin && i>=0) accepted=app.SwitchTo(app.dock_,i,{},false,true);
        else if (verb==Verb::RevealPin) accepted=reveal(target.path);
        else if (verb==Verb::PinDocuments || verb==Verb::PinDocument) {
            Button pin{{},Action::LaunchPin};
            pin.dockSlot=slot;
            accepted=LookupAction(verb,plan,menu::TaskItem(m,pin),output);
        } else accepted=target.Launch(app.board_.hwnd,verb==Verb::NewPin?DockTask::NewWindow:
            verb==Verb::PrivatePin?DockTask::PrivateWindow:DockTask::Open);
        break;
    }
    case Verb::DockPage:
        if (!IsWindowVisible(app.dock_.hwnd)) throw Invalid{L"请先显示程序坞。"};
        m.firstDock=Integer(plan.GetNamedNumber(L"offset"),0,app.dock_.layout.maxOffset);
        app.PlaceDock(app.dock_,m.Dock(),true);
        break;
    case Verb::FileOpen: case Verb::FileReveal: case Verb::FileRename: case Verb::DownloadOpen: case Verb::DownloadReveal:
        accepted=FileAction(verb,plan,output);break;
    case Verb::Downloads:app.StackDownloads(true);accepted=IsWindowVisible(app.downloads_.hwnd)!=FALSE;break;
    case Verb::Tray:
        app.TrayPanel(true);
        accepted=IsWindowVisible(app.trayPanel_.hwnd)!=FALSE;
        break;
    case Verb::TrayPage:
        if (!IsWindowVisible(app.trayPanel_.hwnd)) throw Invalid{L"请先打开托盘面板。"};
        app.TrayPanel(true,Integer(plan.GetNamedNumber(L"offset"),0,app.trayPanel_.layout.maxOffset));
        accepted=IsWindowVisible(app.trayPanel_.hwnd)!=FALSE;
        break;
    case Verb::TrayExpand:accepted=app.trayService_.CanExpand() && app.trayService_.Expand();break;
    case Verb::TrayClick: case Verb::TrayDouble: case Verb::TrayContext: {
        const auto id=String(plan,L"tray");
        const auto found=std::ranges::find_if(m.trayItems,[&](const auto& item){return item.id && id==std::to_wstring(item.id);});
        if (found==m.trayItems.end()) throw Invalid{L"未找到该托盘项目，请刷新状态。"};
        const auto gesture=verb==Verb::TrayClick?TrayGesture::Click:verb==Verb::TrayDouble?TrayGesture::DoubleClick:TrayGesture::Context;
        accepted=found->CanRequest(gesture) && app.UseTray(int(found-m.trayItems.begin()),gesture);
        break;
    }
    case Verb::TrayRefresh:app.trayService_.Refresh();break;
    case Verb::NativeTray:accepted=app.ShowNativeTray();break;
    case Verb::Calendar:app.Calendar(true);accepted=IsWindowVisible(app.calendar_.hwnd)!=FALSE;break;
    case Verb::CalendarDate: {
        const auto value=Integer(plan.GetNamedNumber(L"date"),16010101,99991231);
        SYSTEMTIME date{};
        date.wYear=WORD(value/10000);date.wMonth=WORD(value/100%100);date.wDay=WORD(value%100);
        FILETIME checked{};
        if (!SystemTimeToFileTime(&date,&checked)) throw Invalid{L"日期无效。"};
        if (!IsWindowVisible(app.calendar_.hwnd)) app.Calendar(true);
        if (!IsWindowVisible(app.calendar_.hwnd)) {accepted=false;break;}
        app.Fire(app.calendar_,{{},Action::CalendarDay,value});
        break;
    }
    case Verb::Control:app.Control(true);accepted=IsWindowVisible(app.control_.hwnd)!=FALSE;break;
    case Verb::HidePanels:
        app.Control(false);app.TrayPanel(false);app.StackDownloads(false);app.Calendar(false);break;
    case Verb::System:accepted=OpenSystem(String(plan,L"target"));break;
    case Verb::CloseQuick:accepted=app.CloseQuickSettings();break;
    case Verb::CheckUpdate:accepted=app.updates_.Check();app.RefreshUpdate();break;
    case Verb::CancelUpdate:accepted=app.updates_.Cancel();app.RefreshUpdate();break;
    case Verb::InstallUpdate: {
        const auto& status=app.updates_.Status();
        if (status.version.empty() || (status.phase!=UpdatePhase::Available && status.phase!=UpdatePhase::Ready &&
            status.phase!=UpdatePhase::Failed)) return desktop::Failure(5,L"没有可安装的新版本，请先检查更新。");
        accepted=PostMessageW(app.board_.hwnd,agentConfirm,0,0)!=FALSE;
        app.agentInstall_=accepted;
        break;
    }
    case Verb::ReleaseNotes:accepted=open(app.board_.hwnd,update::Notes(app.updates_.Status().version).c_str());break;
    case Verb::Exit:accepted=PostMessageW(app.board_.hwnd,quit,0,0)!=FALSE;break;
    }
    if (!accepted) return desktop::Failure(4,L"未能完成请求。请检查目标是否可用，并重新读取状态。");
    output.SetNamedValue(L"ok",Boolean(true));
    output.SetNamedValue(L"version",Number(1));
    output.SetNamedValue(L"operation",Text(L"action"));
    output.SetNamedValue(L"action",Text(spec.action));
    output.SetNamedValue(L"accepted",Boolean(true));
    if (verb==Verb::EndTask || verb==Verb::InstallUpdate || verb==Verb::ResetSettings) output.SetNamedValue(L"pending",Boolean(true));
    return {0,winrt::to_string(output.Stringify())};
}
} // namespace lume
