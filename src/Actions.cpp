#include "App.h"
#include "TopPanels.h"
#include "ContextMenu.h"
#include "ZoneNameView.h"
#include "Services/FileContextMenu.h"
#include "Services/QuickSettings.h"
#include "FileRename.h"
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdlib>

namespace lume {
namespace {

bool tryLaunch(HWND hwnd,const wchar_t* path) {
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_ASYNCOK;
    info.hwnd = hwnd;
    info.lpFile = path;
    info.nShow = SW_SHOWNORMAL;
    return path && *path && ShellExecuteExW(&info);
}
void launch(HWND hwnd, const std::wstring& path) {
    if (!tryLaunch(hwnd,path.c_str()))
        App::NotifyBalloon(hwnd,L"无法打开此项目",L"请检查文件位置或默认打开方式。");
}
void folder(HWND hwnd,REFKNOWNFOLDERID id) {
    PWSTR path{};
    if (SUCCEEDED(SHGetKnownFolderPath(id,0,nullptr,&path))) launch(hwnd,path);
    CoTaskMemFree(path);
}


void reveal(const std::wstring& path) {
    if (auto item=ILCreateFromPathW(path.c_str())) {
        SHOpenFolderAndSelectItems(item,0,nullptr,0);
        ILFree(item);
    }
}

} // namespace

INT_PTR CALLBACK App::NameDialog(HWND dialog,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_INITDIALOG) SetWindowLongPtrW(dialog,DWLP_USER,l);
    auto session=reinterpret_cast<std::pair<NameInput*,ZoneNameView*>*>(GetWindowLongPtrW(dialog,DWLP_USER));
    if (!session) return FALSE;
    auto& state=*session->first;
    auto& view=*session->second;
    if (msg==WM_INITDIALOG) {
        state.dialog=dialog;
        if (state.canceled) {EndDialog(dialog,IDCANCEL); return TRUE;}
        view.open(dialog,state.id!=0);
        auto input=GetDlgItem(dialog,view.edit);
        SendMessageW(input,EM_SETLIMITTEXT,view.limit,0);
        SetWindowTextW(input,state.id?state.text.c_str():L"新建分区");
        SendMessageW(input,EM_SETSEL,0,-1);
        // 静默启动可能把首次 ShowWindow 改为隐藏。在初始化时用掉这次显示状态，
        // 再由输入线程显式显示，避免对话框管理器在消息队列空闲后又把它隐藏。
        ShowWindow(dialog,SW_SHOW);
        PostMessageW(dialog,showNameInput,state.aboveBoard,0);
        return TRUE;
    }
    if (msg==showNameInput) {
        const auto edit=GetDlgItem(dialog,view.edit);
        const auto selection=SendMessageW(edit,EM_GETSEL,0,0);
        if (IsIconic(dialog)) ShowWindow(dialog,SW_RESTORE);
        SetWindowPos(dialog,w?HWND_TOPMOST:HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW);
        SetForegroundWindow(dialog);
        if (GetFocus()!=edit) SetFocus(edit);
        if (selection!=SendMessageW(edit,EM_GETSEL,0,0))
            SendMessageW(edit,EM_SETSEL,LOWORD(selection),HIWORD(selection));
        return TRUE;
    }
    if (msg==WM_COMMAND && (LOWORD(w)==IDOK || (LOWORD(w)==view.edit && HIWORD(w)==EN_CHANGE))) {
        wchar_t buffer[ZoneNameView::limit+1]{};
        GetDlgItemTextW(dialog,view.edit,buffer,view.limit+1);
        std::wstring_view name=buffer;
        constexpr auto spaces=L" \t\r\n\u00a0\u3000";
        const auto first=name.find_first_not_of(spaces);
        if (first!=name.npos) name=name.substr(first,name.find_last_not_of(spaces)-first+1);
        const bool valid=first!=name.npos && name.find_first_of(L"\t\r\n")==name.npos;
        EnableWindow(GetDlgItem(dialog,IDOK),valid);
        auto r=view.counter().pixels(view.dpi);
        InvalidateRect(dialog,&r,FALSE);
        if (LOWORD(w)!=IDOK || !valid) return TRUE;
        state.text=name;
        EndDialog(dialog,IDOK);
        return TRUE;
    }
    if (msg==WM_COMMAND && (LOWORD(w)==IDCANCEL || LOWORD(w)==view.close)) {
        EndDialog(dialog,IDCANCEL);
        return TRUE;
    }
    return view.handle(msg,w,l);
}

namespace {
std::wstring menuText(std::wstring_view title) {
    std::wstring result;
    for (auto c:title.substr(0,75)) {
        if (c==L'&') result+=L'&';
        result+=c;
    }
    if (title.size()>75) result+=L"…";
    return result;
}
} // namespace

void App::Control(bool show) {
    if (show) {
        TrayPanel(false);
        Calendar(false);
        StackDownloads(false);
        if (active_) Board(false);
        Position(control_,model_.Control(),true);
        SetForegroundWindow(control_.hwnd);
    } else if (IsWindowVisible(control_.hwnd)) {
        control_.appear.duration=0;
        SetHot(control_,-1);
        ShowWindow(control_.hwnd,SW_HIDE);
    }
}

void App::StackDownloads(bool show) {
    if (!show) {
        if (downloads_.hwnd && IsWindowVisible(downloads_.hwnd)) {
            SetHot(downloads_,-1);
            ShowWindow(downloads_.hwnd,SW_HIDE);
            for (const auto& entry:model_.downloads) if (entry.icon) fonts_.icons.erase(entry.icon.get());
            model_.downloads.clear();
        }
        return;
    }
    if (active_) Board(false);
    Control(false);
    Calendar(false);
    if (!downloads_.hwnd && !Create(downloads_,L"Lume.Downloads",L"Lume · 下载")) {
        folder(board_.hwnd,FOLDERID_Downloads);
        return;
    }
    stackCenter_=model_.width/2;
    for (auto& b:dock_.layout.buttons) if (b.action==Action::Downloads)
        stackCenter_=dock_.layout.bounds.x+b.box.x+b.box.w/2;
    model_.loadingDownloads=true;
    Position(downloads_,model_.Downloads(stackCenter_),true);
    SetForegroundWindow(downloads_.hwnd);
    if (downloadWorker_.joinable()) return;
    if (!StartWorker(downloadWorker_,[this] {
        const auto hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        try {pendingDownloads_=DesktopService::RecentDownloads();}
        catch (const std::exception&) {pendingDownloads_.clear();}
        if (SUCCEEDED(hr)) CoUninitialize();
        PostMessageW(board_.hwnd,downloadsReady,0,0);
    })) {
        model_.loadingDownloads=false;
        Position(downloads_,model_.Downloads(stackCenter_),true);
    }
}
void App::DownloadsReady() {
    if (!downloadWorker_.joinable()) return;
    if (menuOpen_) {downloadsWaiting_=true; return;}
    downloadWorker_.join();
    model_.loadingDownloads=false;
    if (!IsWindowVisible(downloads_.hwnd)) {pendingDownloads_.clear(); return;}
    fonts_.icons.clear();
    model_.downloads=std::move(pendingDownloads_);
    Position(downloads_,model_.Downloads(stackCenter_),true);
}

void App::Flyout() {
    Calendar(!calendar_.hwnd || !IsWindowVisible(calendar_.hwnd));
}

void App::Calendar(bool show) {
    if (!show) {
        if (calendar_.hwnd && IsWindowVisible(calendar_.hwnd)) {
            calendar_.appear.duration=0;
            SetHot(calendar_,-1);
            ShowWindow(calendar_.hwnd,SW_HIDE);
        }
        return;
    }
    if (active_) Board(false);
    Control(false);
    StackDownloads(false);
    if (!calendar_.hwnd && !Create(calendar_,L"Lume.Calendar",L"Lume · 日历")) return;
    GetLocalTime(&model_.calendarDate);
    Position(calendar_,CalendarPanel(model_),true);
    SetForegroundWindow(calendar_.hwnd);
}

void App::MoveMonth(int step) {
    if (!calendar_.hwnd || !IsWindowVisible(calendar_.hwnd)) return;
    model_.calendarDate=CalendarShift(model_.calendarDate,step);
    Position(calendar_,CalendarPanel(model_),true);
}

void App::ZoneName(int id) {
    if (closing_) return;
    const bool aboveBoard=active_ || zonesFront_;
    if (input_.worker.joinable()) {
        if (auto dialog=input_.dialog.load()) {
            windows_.EnsureCurrentDesktop(dialog,space_);
            PostMessageW(dialog,showNameInput,aboveBoard,0);
        }
        return;
    }
    if (id && !model_.zones.contains(id)) return;
    input_.file.clear();
    input_.id=id;
    input_.aboveBoard=aboveBoard;
    input_.text=id?model_.zones.at(id).title:L"";
    input_.finished=false;
    input_.canceled=false;
    const auto screen=MonitorFromWindow(GetActiveWindow(),MONITOR_DEFAULTTOPRIMARY);
    if (!StartWorker(input_.worker,[this,screen,dark=palette_.dark] {
        auto hr=OleInitialize(nullptr);
        ZoneNameView view(screen,dark);
        std::pair session{&input_,&view};
        auto code=DialogBoxParamW(instance_,MAKEINTRESOURCEW(101),nullptr,NameDialog,reinterpret_cast<LPARAM>(&session));
        input_.dialog=nullptr;
        if (code!=IDOK) input_.text.clear();
        if (SUCCEEDED(hr)) OleUninitialize();
        input_.finished=true;
        PostMessageW(board_.hwnd,nameDone,0,0);
    })) NotifyProblem(L"暂时无法打开分区命名框，请稍后重试。");
}
void App::FileName(Surface& surface,const Button& b) {
    if (closing_ || input_.worker.joinable() || surface.view!=View::Zone ||
        b.action!=Action::File || size_t(b.index)>=model_.files.size()) return;
    const auto owner=surface.hwnd;
    const int dpi=surface.Scale(dpi_);
    const auto& r=b.box;
    const auto zm=model_.ZoneMetrics();
    auto label=Box{r.x+3,r.y+zm.labelY,r.w-6,std::max(28,r.h-zm.labelY)}.pixels(dpi);
    POINT origin{};
    if (!ClientToScreen(owner,&origin)) return;
    OffsetRect(&label,origin.x,origin.y);
    input_.id=surface.layout.zone;
    input_.file=model_.files[b.index].path;
    input_.text.clear();
    input_.finished=false;
    input_.canceled=false;
    if (!StartWorker(input_.worker,[this,owner,label,dpi] {
        const auto hr=OleInitialize(nullptr);
        input_.text=RenameZoneFile(owner,input_.file,label,dpi,input_.canceled,&input_.dialog);
        if (SUCCEEDED(hr)) OleUninitialize();
        input_.finished=true;
        PostMessageW(board_.hwnd,nameDone,0,0);
    })) {
        input_.file.clear();
        NotifyProblem(L"暂时无法编辑文件名，请稍后重试。");
    }
}

void App::AdoptRename(const std::wstring& from,const std::wstring& to) {
    // 文件系统已经改名，手动指定的分区随同迁移。未指定的文件继续按类型归类。
    if (auto entry=model_.assigned.extract(from); !entry.empty()) {
        model_.assigned.insert_or_assign(to,entry.mapped());
        Changed(false);
    }
    if (model_.selectedFile==from) model_.selectedFile=to;
    if (watchingFiles_) ScanFiles();
}

void App::AcceptZoneName() {
    if (!input_.worker.joinable() || input_.dialog) return;
    input_.worker.join();
    if (!input_.file.empty()) {
        const auto path=std::move(input_.file);
        input_.file.clear();
        if (!input_.text.empty() && !closing_) AdoptRename(path,input_.text);
        return;
    }
    if (input_.text.empty() || closing_) return;
    int id=input_.id;
    if (!id) id=model_.AddZone(input_.text);
    else if (model_.zones.contains(id)) model_.zones.at(id).title=input_.text;
    else return;
    if (id) {
        if (!model_.showZones) {model_.SetPreference(&Model::showZones,true);ApplyShell();}
        Changed(false);
        Board(true,id);
    }
}

void App::UpdateTray() {
    if (closing_ || !model_.HasStatus()) return;
    if (menuOpen_ || bar_.pointer.pressed>=0 || trayPanel_.pointer.pressed>=0 || rightPress_.trayId) {trayPending_=true;return;}
    trayPending_=false;
    if (pendingBattery_) UpdateBattery(*pendingBattery_);
    auto next=trayService_.Snapshot();
    if (model_.trayItems==next) return;
    if (lastTrayId_) {
        const auto first=std::ranges::find(model_.trayItems,lastTrayId_,&TrayItem::id);
        const auto live=std::ranges::find(next,lastTrayId_,&TrayItem::id);
        if (first==model_.trayItems.end() || live==next.end() ||
            !first->SameTarget(*live,TrayGesture::DoubleClick)) lastTrayId_=0;
    }
    for (const auto& item:model_.trayItems) if (item.icon) fonts_.icons.erase(item.icon);
    model_.trayItems=std::move(next);
    if (trayPanel_.hwnd && IsWindowVisible(trayPanel_.hwnd)) TrayPanel(true,trayPanel_.layout.offset);
    if (model_.showMenuBar && IsWindowVisible(bar_.hwnd)) Position(bar_,model_.MenuBar(),true);
}

bool App::ShowNativeTray() {
    if (!model_.hideTaskbar || closing_ || fullScreen_ || !shell_.PeekPrimary(true)) return false;
    HideDock(dock_);
    SyncShellWatch();
    SetTimer(board_.hwnd,TrayHide,8500,nullptr);
    return true;
}

bool App::OpenQuickSettings() {
    if (closing_) return false;
    TrayPanel(false);
    Calendar(false);
    Control(false);
    StackDownloads(false);
    if (active_) Board(false);
    KillTimer(board_.hwnd,QuickSettingsReady);
    quickUntil_=0;
    const auto before=GetForegroundWindow();
    // 交给系统面板管理亮度、音量和无线设备，不模拟按键，也不改变任务栏接管状态。
    if (tryLaunch(board_.hwnd,L"ms-actioncenter:controlcenter/true") ||
        tryLaunch(board_.hwnd,L"ms-controlcenter:")) {
        quickSource_=before;
        quickUntil_=GetTickCount64()+600;
        SetTimer(board_.hwnd,QuickSettingsReady,70,nullptr);
        return true;
    }
    NotifyProblem(L"无法打开系统快速设置。可右击状态图标进入相应设置。");
    return false;
}

bool App::CloseQuickSettings() {
    const auto panel=QuickSettingsWindow();
    if (!panel) return false;
    KillTimer(board_.hwnd,QuickSettingsReady);
    quickUntil_=0;
    // 通过系统任务栏的原按钮收起。执行时再次核对面板身份，防止已经收起时反向打开。
    if (trayService_.CloseQuickSettings(panel)) return true;
    // 旧版系统没有合适的按钮时，只允许已在前台的面板把焦点交回微光。
    if (GetForegroundWindow()!=panel) return false;
    for (auto owner:{bar_.hwnd,settingsWindow_,dock_.hwnd})
        if (owner && IsWindowVisible(owner) && !IsIconic(owner)) return SetForegroundWindow(owner)!=FALSE;
    return false;
}

void App::FinishQuickSettings() {
    // 外壳有时只显示面板而未激活，点回桌面也无法收起。等窗口出现后只请求一次
    // 正常焦点。若用户已切到其他窗口、换了桌面或超时，立即放弃。
    if (closing_ || switchingSpace_ || GetTickCount64()>=quickUntil_) {quickUntil_=0;return;}
    if (GetForegroundWindow()!=quickSource_) {quickUntil_=0;return;}
    const auto panel=QuickSettingsWindow();
    if (!panel) {
        SetTimer(board_.hwnd,QuickSettingsReady,80,nullptr);
        return;
    }
    quickUntil_=0;
    if (panel!=quickSource_ && GetForegroundWindow()==quickSource_) SetForegroundWindow(panel);
}

bool App::OpenDeviceSettings(Action action) {
    const wchar_t* uri{};
    switch (action) {
    case Action::Network: uri=L"ms-settings:network-status";break;
    case Action::Volume: uri=L"ms-settings:sound";break;
    case Action::Bluetooth: uri=L"ms-settings:bluetooth";break;
    case Action::Battery:
        if (!model_.battery.Visible()) return false;
        uri=L"ms-settings:powersleep";break;
    default: return false;
    }
    TrayPanel(false);
    Control(false);
    if (active_) Board(false);
    if (tryLaunch(board_.hwnd,uri)) return true;
    NotifyProblem(L"无法打开系统设备设置。");
    return false;
}

void App::TrayPanel(bool show,int offset) {
    auto& s=trayPanel_;
    const bool visible=s.hwnd && IsWindowVisible(s.hwnd);
    const auto layout=show?model_.TrayPanel(offset):Layout{};
    if (!layout.count) {
        if (visible) {
            s.pointer.pressed=-1;
            SetHot(s,-1);
            ShowWindow(s.hwnd,SW_HIDE);
        }
        return;
    }
    if (!s.hwnd && !Create(s,L"Lume.TrayPanel",L"后台应用")) return;
    Position(s,layout,true);
    if (!visible) SetForegroundWindow(s.hwnd);
}
bool App::UseTray(int index,TrayGesture gesture,const Surface* source) {
    bluetoothMenu_.Cancel();
    if (index<0 || size_t(index)>=model_.trayItems.size()) return false;
    const auto item=model_.trayItems[index];
    POINT at{};
    GetCursorPos(&at);
    RECT anchor{};
    if (source && TraySurface(source->view) && IsWindowVisible(source->hwnd)) {
        const auto icon=std::ranges::find_if(source->layout.buttons,[&](const Button& b) {
            return b.action==Action::Tray && b.index==index;
        });
        POINT origin{};
        if (icon!=source->layout.buttons.end() && ClientToScreen(source->hwnd,&origin)) {
            anchor=icon->box.pixels(source->Scale(dpi_));
            OffsetRect(&anchor,origin.x,origin.y);
        }
    }
    SetHot(bar_,-1);
    SetHot(trayPanel_,-1);
    if (gesture==TrayGesture::Context) {
        KillTimer(board_.hwnd,TrayFocusCheck);
        stage_.EndTraySwitch();
        ++trayContexts_;
        lastTrayId_=0;
        TrayPanel(false);
        Control(false);
        Calendar(false);
        StackDownloads(false);
    } else if (gesture==TrayGesture::DoubleClick) {
        ++trayDoubles_;
        lastTrayId_=0;
    } else {
        ++trayClicks_;
        lastTrayId_=item.id;
    }
    // 图标属于某个程序并不代表其主窗口就是托盘操作的目标。只发送给核实过的图标。
    if (trayService_.Invoke(item,gesture,at)) {
        if (source && gesture!=TrayGesture::DoubleClick) bluetoothMenu_.Arm(item,anchor,source->Scale(dpi_));
        if (gesture!=TrayGesture::Context && stage_.Enabled() && !switchingSpace_) {
            stage_.BeginTraySwitch(model_.windows,space_.id);
            trayFocusPass_=0;
            SetTimer(board_.hwnd,TrayFocusCheck,120,nullptr);
        }
        return true;
    }
    ++trayMisses_;
    ScheduleTray();
    return false;
}

bool App::FileMenu(Surface& s,const Button& b,POINT at) {
    if (size_t(b.index)>=model_.files.size()) return true;
    const auto path=model_.files[b.index].path;
    const HWND host=s.hwnd;
    const int zone=s.layout.zone;
    const auto before=GetForegroundWindow();
    FileMenuResult result=FileMenuResult::Unavailable;
    {
        ModalScope modal{*this};
        SetHot(s,-1);
        model_.selectedFile=path;
        InvalidateRect(host,nullptr,FALSE);
        SetForegroundWindow(host);
        result=ShowFileContextMenu(host,path,at);
    }
    if (closing_) return true;
    const auto current=zones_.find(zone);
    if (current==zones_.end() || current->second->hwnd!=host || !IsWindow(host)) return true;
    PostMessageW(host,WM_NULL,0,0);
    if (result==FileMenuResult::Canceled && before && before!=host && GetForegroundWindow()==host &&
        IsWindowVisible(before) && !IsIconic(before)) SetForegroundWindow(before);
    if (result==FileMenuResult::Failed) NotifyProblem(L"无法对这个项目执行操作，请检查文件是否仍在原位置。");
    if (result==FileMenuResult::Rename && size_t(b.index)<model_.files.size() &&
        model_.files[b.index].path==path) FileName(*current->second,b);
    QueueRefresh();
    return result!=FileMenuResult::Unavailable;
}

void App::Menu(POINT at,Surface* source,int index,bool taskMenu,std::span<const TaskbarDocument> documents) {
    if (menuOpen_ || drag_.source) return;
    using C=menu::Command;
    menu::Selection query{};
    query.appMenu=!source;
    if (input_.worker.joinable()) query.renaming=input_.id;
    if (source) {
        query.view=source->view;
        query.zone=source->layout.zone;
        if (index>=0 && size_t(index)<source->layout.buttons.size()) query.button=source->layout.buttons[index];
        if (source->view==View::Rail && query.button.action==Action::Switch) {
            auto client=at;
            if (!ScreenToClient(source->hwnd,&client)) return;
            query.button.index=CardIndex(PickCard(*source,client));
            if (query.button.index<0) return;
        }
    }
    const auto& b=query.button;
    if (source && source->view==View::Zone && b.action==Action::File && FileMenu(*source,b,at)) return;
    const auto& apps=model_.windows;
    const int zone=query.zone;
    const bool task=b.action==Action::Switch || b.action==Action::RestoreWindow || b.action==Action::Windows;
    if (source && source->view==View::Rail && task && stage_.Enabled() &&
        b.index>=0 && size_t(b.index)<apps.size() && space_.id!=GUID{}) {
        const auto& candidate=apps[b.index];
        const auto active=std::ranges::find_if(apps,[&](const auto& w) {
            return w.isActive && !w.isMinimized && w.monitor==candidate.monitor && w.handle!=candidate.handle;
        });
        if (active!=apps.end() && !active->snapGroup && !candidate.snapGroup) {
            query.canGroup=true;
            query.together=stage_.Together(*active,candidate,space_.id);
        }
    }
    if (source) if (auto* rail=RailFor(source->band.screen)) {
        query.railOpen=rail->strip.open;
        const auto screen=std::ranges::find(model_.displays,rail->band.screen);
        if (screen!=model_.displays.end()) query.screen=static_cast<int>(screen-model_.displays.begin());
    }
    query.canExpand=trayService_.CanExpand();
    const auto app=taskMenu?menu::TaskItem(model_,b):WindowItem{};
    auto entries=taskMenu?menu::TaskRows(model_,b,app,documents):menu::Build(model_,query);
    if (entries.empty()) return;
    HMENU root=CreatePopupMenu();
    if (!root) return;
    std::vector<const menu::Entry*> commands{nullptr};
    // 菜单为本次点击生成编号。弹出期间保持窗口与托盘快照不变。
    auto populate=[&](auto& self,HMENU parent,const std::vector<menu::Entry>& list)->void {
        for (const auto& e:list) {
            if (e.command==C::Separator) {AppendMenuW(parent,MF_SEPARATOR,0,nullptr);continue;}
            if (!e.children.empty()) {
                HMENU sub=CreatePopupMenu();
                if (!sub) continue;
                self(self,sub,e.children);
                if (!AppendMenuW(parent,MF_POPUP|(e.enabled?0:MF_GRAYED),reinterpret_cast<UINT_PTR>(sub),menuText(e.label).c_str()))
                    DestroyMenu(sub);
                continue;
            }
            UINT flags=MF_STRING|(e.checked?MF_CHECKED:0)|(e.enabled?0:MF_GRAYED);
            wchar_t title[1024]{};
            auto text=e.label;
            if (e.command==C::Window) {
                const auto* item=model_.DockItem(e.index);
                if (!item) continue;
                if (GetWindowTextW(item->handle,title,1024)) text=title;
                if (item->isMinimized) text=L"－ "+text;
                if (source==&dock_) {
                    const auto location=model_.DockLocation(e.index);
                    if (!location.empty()) text=location+L"　"+text;
                }
            }
            if (!AppendMenuW(parent,flags,commands.size(),menuText(text).c_str())) continue;
            commands.push_back(&e);
        }
    };
    menu::TaskStyle style{dpi_,palette_.dark,app.icon,fonts_,commands};
    HBRUSH background{};
    if (taskMenu) {
        MENUINFO info{sizeof(info)};
        info.fMask=MIM_STYLE|MIM_BACKGROUND;
        info.dwStyle=MNS_NOCHECK;
        info.hbrBack=background=CreateSolidBrush(style.Background());
        SetMenuInfo(root,&info);
        for (auto& e:entries) {
            if (e.command==C::Window) {
                const auto* w=model_.DockItem(e.index);
                wchar_t title[1024]{};
                if (w && GetWindowTextW(w->handle,title,1024)) {
                    const auto where=model_.DockLocation(e.index);
                    e.label=(where.empty()?L"":where+L"  ·  ")+title;
                }
            }
            // 保留菜单项文字供系统辅助功能和键盘导航读取。
            MENUITEMINFOW item{sizeof(item)};
            item.fMask=MIIM_FTYPE|MIIM_ID|MIIM_STATE|MIIM_STRING;
            item.fType=MFT_OWNERDRAW;
            item.wID=static_cast<UINT>(commands.size());
            item.fState=e.enabled?MFS_ENABLED:MFS_DISABLED;
            item.dwTypeData=e.label.data();
            if (InsertMenuItemW(root,UINT(-1),TRUE,&item)) commands.push_back(&e);
        }
        taskStyle_=&style;
        at.y=std::min<LONG>(at.y,dockBounds_.top-MulDiv(5,dpi_,96));
    } else populate(populate,root,entries);
    const HWND sourceHwnd=source?source->hwnd:nullptr;
    HWND host=active_?board_.hwnd:sourceHwnd?sourceHwnd:dock_.hwnd;
    const auto before=GetForegroundWindow();
    const bool barSettings=source==&bar_ && b.action==Action::None;
    // 已打开的面板可直接承载菜单，取消时仍能使用键盘或点外部关闭。
    if (barSettings && before && (before==control_.hwnd || before==calendar_.hwnd ||
        before==trayPanel_.hwnd || before==downloads_.hwnd)) host=before;
    UINT choice{};
    {
        ModalScope modal{*this};
        if (source) SetHot(*source,-1);
        SetForegroundWindow(host);
        const UINT alignment=taskMenu?TPM_CENTERALIGN|TPM_BOTTOMALIGN:TPM_LEFTALIGN;
        choice=TrackPopupMenu(root,TPM_RETURNCMD|TPM_RIGHTBUTTON|alignment,at.x,at.y,0,host,nullptr);
        taskStyle_=nullptr;
        DestroyMenu(root);
        if (background) DeleteObject(background);
        PostMessageW(host,WM_NULL,0,0);
    }
    if (closing_) return;
    source=FindSurface(sourceHwnd);
    EachRail([&](Surface& s){if (s.strip.open) SetTimer(s.hwnd,RailLeave,850,nullptr);});
    if (source && source->view==View::Dock) AimDock(*source);
    const bool canceled=!choice || choice>=commands.size();
    const auto command=canceled?C::Separator:commands[choice]->command;
    if (canceled || command==C::ReserveScreen || command==C::PositionAuto || command==C::PositionLeft ||
        command==C::PositionRight || command==C::ZoneAppearance || command==C::SortBy ||
        command==C::SortDirection || command==C::Pin || command==C::Unpin || command==C::HideMission) {
        if (host==GetForegroundWindow() && before!=host &&
            std::ranges::any_of(apps,[&](const auto& w){
                DWORD pid{};
                return w.isActive && w.handle==before && GetWindowThreadProcessId(before,&pid) &&
                       w.processId==pid && !IsIconic(before) && IsWindowVisible(before);
            })) SetForegroundWindow(before);
    }
    if (canceled) {QueueRefresh();return;}
    const auto& entry=*commands[choice];
    const int arg=entry.index;
    switch (entry.command) {
    case C::Document:
        if (size_t(arg)>=documents.size() || !DockTarget::From(app).OpenDocument(host,documents[arg].path))
            NotifyProblem(L"无法使用此应用打开所选文档。请检查文件是否仍在原位置。");
        break;
    case C::Launch: case C::NewWindow: case C::PrivateWindow: {
        const auto mode=command==C::NewWindow?DockTask::NewWindow:
                       command==C::PrivateWindow?DockTask::PrivateWindow:DockTask::Open;
        if (!DockTarget::From(app).Launch(host,mode)) NotifyProblem(L"应用未接受本次启动请求。");
        break;
    }
    case C::EndTask: {
        bool ok=false;
        {
            ModalScope modal{*this};
            ok=menu::EndTask(host,app);
        }
        if (!closing_ && !ok) NotifyProblem(L"无法安全结束此任务。请通过系统任务管理器检查。");
        break;
    }
    case C::CloseAll:
        for (const auto member:model_.DockMembers(b.index)) menu::CloseTask(*model_.DockItem(member));
        break;
    case C::CloseWindow:
        if (!menu::CloseTask(app)) NotifyProblem(L"窗口已关闭或无法响应关闭请求。");
        break;
    case C::Window:
        if (source && model_.DockItem(arg)) SwitchTo(*source,arg,b.box,false,true);
        break;
    case C::Locate:
        if (model_.zones.contains(arg)) {
            model_.zones.at(arg).folded=false;
            Board(true,arg);
            Changed(false);
        }
        break;
    case C::ZoneTo:
        if (model_.zones.contains(arg) && b.action==Action::File && size_t(b.index)<model_.files.size()) {
            model_.Assign(model_.files[b.index].path,arg);
            Changed();
        }
        break;
    case C::Exit: PostQuitMessage(0);break;
    case C::ToggleRail:
        if (source) if (auto* rail=RailFor(source->band.screen)) ToggleRail(*rail);
        break;
    case C::ToggleStage: Fire(bar_,{{},Action::Stage});break;
    case C::ReserveScreen: if (arg>=0) SetReserve(arg,!model_.ReserveStage(arg));break;
    case C::PositionAuto: SetStageSide(arg,StageSide::Auto);break;
    case C::PositionLeft: SetStageSide(arg,StageSide::Left);break;
    case C::PositionRight: SetStageSide(arg,StageSide::Right);break;
    case C::ZoneAppearance: SetZoneStyle(static_cast<ZoneStyle>(arg));break;
    case C::ZoneDensity:
        if (model_.zoneDensity!=static_cast<ZoneDensity>(arg)) {
            model_.zoneDensity=static_cast<ZoneDensity>(arg);
            Changed();
        }
        break;
    case C::ZoneSettings: OpenSettings(SettingsView::Page::Zones);break;
    case C::SortBy:case C::SortDirection: {
        const auto target=model_.zones.find(zone);
        if (!source || target==model_.zones.end()) break;
        auto& z=target->second;
        auto next=z.order;
        if (entry.command==C::SortDirection) next.descending=arg!=0;
        else if (ZoneSort(arg)!=next.key) next=ZoneOrder::For(ZoneSort(arg));
        if (model_.SetZoneOrder(zone,next)) {
            Changed(false);
            Position(*source,model_.ZoneView(z,source->layout.bounds));
            // 折叠状态只有封面图标变化，按钮几何可能完全不变。
            InvalidateRect(source->hwnd,nullptr,FALSE);
        }
        break;
    }
    case C::Pin:case C::Unpin:
        if (taskMenu && arg<0 && entry.command==C::Pin) {
            if (model_.PinWindow(app)) {
                Changed(false);
                LoadPinIcons();
                palette_.art.Retain(model_);
            }
        } else MoveDockItem(arg,entry.command==C::Pin?DockDrop{model_.PinnedCount(),true}:DockDrop{0,false});
        if (IsWindowVisible(dock_.hwnd)) PlaceDock(dock_,model_.Dock(),true);
        break;
    case C::SystemBar: Fire(bar_,{{},Action::SystemBar});break;
    case C::Stacks:
        if (model_.showZones) active_=false;
        Fire(bar_,{{},Action::ZoneVisibility});break;
    case C::Add: ZoneName();break;
    case C::Rename: ZoneName(zone);break;
    case C::Remove:
        if (zone!=query.renaming && (zone<firstCustom?model_.MergeCategory(zone,true):model_.RemoveZone(zone)))
            Changed();
        break;
    case C::RestoreCategory:
        if (model_.MergeCategory(arg,false)) Changed();
        break;
    case C::Fold: if (source) Fire(*source,{{},Action::Fold,zone});break;
    case C::FoldAll:case C::UnfoldAll:
        for (auto& [id,z]:model_.zones) z.folded=entry.command==C::FoldAll;
        Changed();break;
    case C::Arrange: model_.Arrange();Changed();break;
    case C::Reveal: {
        if (taskMenu) {
            if (!app.exePath.empty()) reveal(app.exePath);
            break;
        }
        if (task && !model_.DockItem(b.index)) break;
        if (!task && b.action==Action::RecentFile && size_t(b.index)>=model_.downloads.size()) break;
        if (!task && b.action!=Action::RecentFile && size_t(b.index)>=model_.files.size()) break;
        const auto selected=task?model_.DockItem(b.index)->exePath:
            b.action==Action::RecentFile?model_.downloads[b.index].path:model_.files[b.index].path;
        StackDownloads(false);
        Board(false);
        reveal(selected);break;
    }
    case C::Open:
        if (source && TraySurface(source->view) && (b.action==Action::Network || b.action==Action::Volume ||
            b.action==Action::Bluetooth || b.action==Action::Battery)) OpenDeviceSettings(b.action);
        else if (source) Fire(*source,b);
        break;
    case C::QuickSettings: OpenQuickSettings();break;
    case C::Automatic:
        if (size_t(b.index)<model_.files.size()) {model_.Assign(model_.files[b.index].path,0);Changed();}
        break;
    case C::Group: if (source) SwitchTo(*source,b.index,b.box,true);break;
    case C::Separate:
        if (size_t(b.index)<apps.size()) {stage_.Separate(apps[b.index],space_.id);RefreshWindows();}
        break;
    case C::Minimize:
        if (size_t(b.index)<apps.size()) {
            const auto& item=apps[b.index];
            StopTransition(item.monitor);
            windows_.Minimize(item.handle);
        }
        break;
    case C::Personal: Board(false);folder(board_.hwnd,FOLDERID_Profile);break;
    case C::Downloads: Fire(dock_,{{},Action::DownloadsFolder});break;
    case C::OpenDesktop: Board(false);folder(board_.hwnd,FOLDERID_Desktop);break;
    case C::Pictures: Board(false);folder(board_.hwnd,FOLDERID_Pictures);break;
    case C::Documents: Board(false);folder(board_.hwnd,FOLDERID_Documents);break;
    case C::Trash: Fire(dock_,{{},Action::Trash});break;
    case C::Start: Fire(dock_,{{},Action::Start});break;
    case C::Recent: StackDownloads(true);break;
    case C::Control: Control(true);break;
    case C::Settings: OpenSettings();break;
    case C::MissionSettings: OpenSettings(SettingsView::Page::Mission);break;
    case C::HideMission: SetMissionPinned(false);break;
    case C::Clock: Calendar(true);break;
    case C::Today: Fire(calendar_,{{},Action::Today});break;
    case C::DateSettings: Calendar(false);launch(board_.hwnd,L"ms-settings:dateandtime");break;
    case C::TaskbarSettings: launch(board_.hwnd,L"ms-settings:taskbar");break;
    case C::Background: UseTray(arg);break;
    case C::Overflow: trayService_.Expand();break;
    case C::RefreshTray: trayService_.Refresh();break;
    case C::NativeTray: ShowNativeTray();break;
    default:break;
    }
    QueueRefresh();
}

bool App::SwitchTo(Surface& s,int index,Box source,bool join,bool exact,bool fromMission,
                   std::optional<HWND> dockForeground) {
    const auto* selected=model_.DockItem(index);
    if (!selected) return false;
    if (size_t(index)>=model_.windows.size()) {
        if (s.view!=View::Dock || switchingSpace_) return false;
        const auto other=*selected;
        if (active_) Board(false);
        const bool accepted=windows_.ActivateOther(other);
        if (accepted) {
            // 外壳异步切换桌面，目标窗口始终留在所属桌面。等待新桌面快照后再调度。
            switchingSpace_=true;
            genie_.Stop();
            desktopTap_={};
            StopTransition();
            SetTimer(board_.hwnd,DesktopChanged,65,nullptr);
            SetTimer(board_.hwnd,ForegroundSettled,420,nullptr);
        }
        QueueRefresh(true);
        return accepted;
    }
    const auto& apps=model_.windows;
    auto item=apps[index];
    const auto active=std::find_if(apps.begin(),apps.end(),[](auto& a){return a.isActive;});
    // 分屏会取消手动组合，但按住 Shift 的点击始终不能变成收起。
    const bool toggle=!exact && !join;
    if (item.snapGroup || (active!=apps.end() && active->snapGroup)) join=false;
    if (join && stage_.Enabled() && active!=apps.end()) {
        if (active->monitor!=item.monitor || switchingSpace_ || space_.id==GUID{}) return false;
        stage_.Join(*active,item,space_.id);
    }
    auto* local=RailFor(item.monitor);
    bool transitioning=local && local->strip.transition.Active();
    auto intended=transitioning?local->strip.transition.Arriving():nullptr;
    // 连点时，系统的前台事件可能仍在队列里。最近一次明确点击优先于过期的快照。
    if (transitioning) item.isActive=item.handle==intended;
    const bool dock=s.view==View::Dock;
    const bool foreground=dockForeground && ((transitioning && item.handle==intended) ||
        item.handle==*dockForeground || (*dockForeground && GetAncestor(*dockForeground,GA_ROOTOWNER)==item.handle));
    const bool requestMinimize=toggle && (dock ? foreground : item.isActive && (GetKeyState(VK_MENU)&0x8000));
    if (!exact && !requestMinimize && item.isActive && s.view!=View::Rail && !dock) {
        auto next=std::find_if(apps.begin(),apps.end(),[&](auto& a){
            return a.handle!=item.handle && !a.isMinimized && SameApp(a,item) && a.monitor==item.monitor;
        });
        if (next!=apps.end()) {
            item=*next;
            item.isActive=false;
        }
        else if (transitioning) return false;
    }
    const bool minimized=IsIconic(item.handle)!=FALSE;
    const bool minimize=requestMinimize && !minimized &&
        (GetWindowLongPtrW(item.handle,GWL_STYLE)&WS_MINIMIZEBOX) && IsWindowEnabled(item.handle);
    if (genie_.Active()) genie_.Stop();
    if (!fromMission && !minimize && item.stageEligible && !item.isActive &&
        stage_.Enabled() && animations_ && model_.stageAnimations && !switchingSpace_) {
        const bool rail=s.view==View::Rail;
        const bool fromDock=s.view==View::Dock && model_.OnScreen(item,nullptr);
        auto to=rail?CardFor(item):fromDock?DockOrigin(s,item,source):CardFor(item);
        if (fromDock && local && local->strip.open)
            to=local->strip.LaunchPoint(item.handle,to);
        if (minimized && !item.stageParked && s.view==View::Dock) {
            const auto icon=MinimizedIcon(item.handle);
            if (!IsRectEmpty(&icon)) to=icon;
        }
        const WindowItem* leaving=nullptr;
        RECT from{};
        const auto planned=std::ranges::find(apps,intended,&WindowItem::handle);
        const auto* front=planned!=apps.end()?&*planned:transitioning?nullptr:model_.FrontOn(item.monitor);
        if (!join && front && front->handle!=item.handle && !stage_.Together(*front,item,space_.id)) {
            leaving=front;
            from=CardFor(*leaving,item.handle);
        }
        if (minimized || leaving || transitioning) TransitionTo(leaving,from,&item,to);
    }
    // 从程序坞点击单张缩略图或菜单里指定的窗口，也只还原所选窗口。
    if ((s.view==View::Rail || s.view==View::Dock) && !join && !minimize &&
        stage_.Enabled() && !switchingSpace_) {
        stage_.Select(item,apps,space_.id);
    }
    bool accepted=true;
    if (minimize) {StopTransition(item.monitor);accepted=windows_.Minimize(item.handle);}
    else {
        if (!minimized && !switchingSpace_) stage_.CancelPendingMinimize(item,space_.id);
        if (item.isSettings && item.handle==settingsWindow_ && IsSettingsWindow(item.handle)) {
            if (!minimized) windows_.Recover(item.handle);
            OpenSettings();
        } else if (!windows_.Activate(item.handle)) {StopTransition(item.monitor);accepted=false;}
        else if (minimized && !switchingSpace_) stage_.RestoreSubmitted(item,space_.id);
    }
    if (minimized) {
        restoring_=item.Identity();
        SetTimer(board_.hwnd,RestoreCheck,300,nullptr);
    }
    if (active_) Board(false);
    SetTimer(board_.hwnd,StageLayout,240,nullptr);
    QueueRefresh(true);
    return accepted;
}

bool App::ShowDesktop() {
    genie_.Stop();
    if (switchingSpace_ || drag_.source || menuOpen_) return false;
    if (active_) Board(false);
    if (space_.id==GUID{} || space_.id!=windows_.CurrentDesktop().id) {
        NotifyProblem(L"暂时无法确认当前桌面，请稍后再试。");
        return false;
    }
    RefreshWindows(false);
    bool sent{};
    if (stage_.Enabled()) {
        StopTransition();
        desktopRevealed_=true;
        sent=stage_.ShowDesktop(model_.windows,space_.id,parkResults_);
        if (sent)
            SetTimer(board_.hwnd,DesktopSettled,380,nullptr);
        EachRail([&](Surface& rail) {
            rail.strip.offset=0;
            ArmRail(rail,true);
        });
        Render(false);
    } else {
        // 不启用台前调度，也不还原用户原先自行最小化的应用。
        sent=reveal_.Toggle(model_.windows,space_.id);
    }
    QueueRefresh(true);
    return sent;
}

void App::Fire(Surface& s,Button button,HWND foreground) {
    int i=button.index;
    // 隐藏面板可能立即把焦点交回底下的应用。只允许点击前已在前台的窗口切换收起。
    // 没有点击资格与转场中系统暂时没有前台窗口是两种情况。
    std::optional<HWND> dockForeground;
    if (s.view==View::Dock && (button.action==Action::Switch || button.action==Action::RestoreWindow ||
                               button.action==Action::LaunchPin)) {
        if (!active_ && !IsWindowVisible(control_.hwnd) && !IsWindowVisible(calendar_.hwnd) &&
            !IsWindowVisible(downloads_.hwnd) && !IsWindowVisible(trayPanel_.hwnd))
            dockForeground=foreground;
        KillTimer(board_.hwnd,PreviewLeave);
        KillTimer(board_.hwnd,TipDelay);
        dockPreview_.Hide();
    }
    auto switchWindow=[&](int index) {
        SwitchTo(s,index,button.box,!!(GetKeyState(VK_SHIFT)&0x8000),false,false,dockForeground);
    };
    if (&s==&dock_ && alerts_.Click(model_,button)) {
        const int top=s.layout.bounds.y;
        AlertChanged();
        button.box.y+=top-s.layout.bounds.y;
    }
    if (&s!=&trayPanel_ && button.action!=Action::TrayMore) TrayPanel(false);
    if (&s!=&downloads_ && button.action!=Action::Downloads) StackDownloads(false);
    if (&s==&downloads_ && button.action==Action::Close) {StackDownloads(false); return;}
    if (&s!=&calendar_ && button.action!=Action::Clock) Calendar(false);
    if (&s==&calendar_ && button.action==Action::Close) {Calendar(false);return;}
    if (&s==&control_ && button.action==Action::Close) {Control(false);return;}
    if (&s==&control_ && button.action!=Action::SystemBar && button.action!=Action::Stage &&
        button.action!=Action::StageDisplays && button.action!=Action::ZoneVisibility) Control(false);
    switch (button.action) {
    case Action::Control: Control(!IsWindowVisible(control_.hwnd));break;
    case Action::Settings: OpenSettings();break;
    case Action::SystemBar:
        if (!model_.showDock) break;
        model_.SetPreference(&Model::hideTaskbar,!model_.hideTaskbar);
        ApplyShell();Render();Changed(false);InvalidateRect(control_.hwnd,nullptr,FALSE);break;
    case Action::ZoneVisibility:
        model_.SetPreference(&Model::showZones,!model_.showZones);
        if (!model_.showZones) active_=false;
        ApplyShell();Render();Changed(false);InvalidateRect(control_.hwnd,nullptr,FALSE);break;
    case Action::ShowDesktop: ShowDesktop();break;
    case Action::Mission: ShowMission(MissionScope::All);break;
    case Action::Overview:
        if (active_) Board(false);
        launch(board_.hwnd,L"shell:::{3080F90E-D7AD-11D9-BD98-0000947B0257}");
        break;
    case Action::Exit:PostQuitMessage(0);break;
    case Action::LaunchPin:
        if (model_.Pinned(i)) {
            if (active_) Board(false);
            if (const int window=model_.DockWindow(i);window>=0) switchWindow(window);
            else if (auto target=model_.pins[i].target;!target.Launch(s.hwnd))
                NotifyBalloon(board_.hwnd,L"未能打开常驻应用",L"请检查应用是否仍已安装。可以右击图标取消常驻，再重新拖入。");
        }
        break;
    case Action::Rail:
        if (stage_.Enabled()) Rail(!AnyRail());
        else OpenSettings(SettingsView::Page::Stage);
        break;
    case Action::Stage: SetStageEnabled(!stage_.Enabled());break;
    case Action::Desktop: {
        if (switchingSpace_ || space_.id!=windows_.CurrentDesktop().id) break;
        if (active_) Board(false);
        if (!reveal_.Run(model_.desktopAction,model_.windows,space_.id)) Board(true);
        else {
            model_.desktopAction=reveal_.Next(model_.windows,space_.id,stage_.Enabled());
            QueueRefresh();
        }
        break;
    }
    case Action::Start:
        if (active_) Board(false);
        DefWindowProcW(s.hwnd,WM_SYSCOMMAND,SC_TASKLIST,0);
        break;
    case Action::Trash: {
        if (active_) Board(false);
        PIDLIST_ABSOLUTE bin{};
        if (SUCCEEDED(SHGetSpecialFolderLocation(nullptr,CSIDL_BITBUCKET,&bin))) {
            SHELLEXECUTEINFOW open{sizeof(open)};
            open.fMask=SEE_MASK_IDLIST|SEE_MASK_ASYNCOK;
            open.lpIDList=bin;
            open.nShow=SW_SHOWNORMAL;
            ShellExecuteExW(&open);
            CoTaskMemFree(bin);
        }
        break;
    }
    case Action::Tray: UseTray(button.index,trayDouble_?TrayGesture::DoubleClick:TrayGesture::Click,&s);break;
    case Action::TrayMore:
        trayService_.Refresh();
        TrayPanel(!trayPanel_.hwnd || !IsWindowVisible(trayPanel_.hwnd));
        break;
    case Action::Clock: Flyout();break;
    case Action::Bluetooth: OpenDeviceSettings(button.action);break;
    case Action::Network: case Action::Volume: case Action::Battery:
        if (button.action!=Action::Battery || model_.battery.Visible()) {
            if (QuickSettingsWindow()) CloseQuickSettings();
            else OpenQuickSettings();
        }
        break;
    case Action::Today:
        GetLocalTime(&model_.calendarDate);
        MoveMonth(0);
        break;
    case Action::MonthBack: MoveMonth(-1);break;
    case Action::MonthNext: MoveMonth(1);break;
    case Action::CalendarDay:
        model_.calendarDate.wYear=static_cast<WORD>(i/10000);
        model_.calendarDate.wMonth=static_cast<WORD>((i/100)%100);
        model_.calendarDate.wDay=static_cast<WORD>(i%100);
        MoveMonth(0);
        break;
    case Action::Close: Board(false);break;
    case Action::File: {
        auto path=model_.files[i].path;
        if (active_) Board(false);
        launch(board_.hwnd,path);
        break;
    }
    case Action::Directory:
        if (active_) Board(false);
        folder(board_.hwnd,s.view==View::Dock?FOLDERID_Profile:FOLDERID_Desktop);
        break;
    case Action::RecentFile:
        if (i>=0 && i<static_cast<int>(model_.downloads.size())) {
            auto path=model_.downloads[i].path;
            StackDownloads(false);
            launch(board_.hwnd,path);
        }
        break;
    case Action::Downloads: StackDownloads(!IsWindowVisible(downloads_.hwnd));break;
    case Action::DownloadsFolder:
        StackDownloads(false);
        if (active_) Board(false);
        folder(board_.hwnd,FOLDERID_Downloads);
        break;
    case Action::RestoreWindow: SwitchTo(s,i,button.box,false,true);break;
    case Action::Switch: switchWindow(i);break;
    case Action::Next: Scroll(s,1);break;
    case Action::Previous: Scroll(s,-1);break;
    case Action::Arrange: model_.Arrange();Changed();break;
    case Action::NewZone: ZoneName();break;
    case Action::Fold: {
        auto& z=model_.zones.at(i);
        if (z.folded && z.browse>=0 && z.browse<static_cast<int>(z.files.size()))
            model_.selectedFile=model_.files[z.files[z.browse]].path;
        z.folded=!z.folded;
        Changed();break;
    }
    case Action::Menu: case Action::Windows: case Action::StageDisplays: {
        if (button.action==Action::Windows && s.view==View::MenuBar &&
            (i<0 || (size_t(i)<model_.windows.size() && model_.windows[i].isSettings))) {
            OpenSettings();
            break;
        }
        auto r=button.box.pixels(dpi_);
        POINT p{r.left,r.bottom+2};
        ClientToScreen(s.hwnd,&p);
        Menu(p,&s,s.layout.Hit(button.box.x+button.box.w/2,button.box.y+button.box.h/2));
        break;
    }
    default:break;
    }
}
} // namespace lume
