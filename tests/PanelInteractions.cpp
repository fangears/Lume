// 独立进程的离屏窗口。调用程序本身的点击、滚轮和键盘处理。
// 替换前台请求及菜单弹出，测试不会控制用户应用、改变系统设置或移动鼠标。
#include "src/App.h"
#include "src/ZoneNameView.h"
#include "Services/AutoStart.h"
#include "Services/QuickSettings.h"
#include "Services/FileContextMenu.h"
#include "src/FileRename.h"
#include "IsolatedProfile.h"
#include "AgentClient.h"
#include <objidl.h>
#include <gdiplus.h>
#include <imm.h>
#include <shlobj.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <source_location>
#include <stdexcept>
#include <string_view>

namespace lume {
namespace {
std::vector<std::wstring> popupLabels;
int popupImages{};
int popupCalls{},popupRows{};
POINT popupPoint{};
bool selectSettings{};
std::wstring chooseFirst;
std::vector<std::wstring> choosePath;
UINT settingsCommand{};
FileMenuResult fileChoice=FileMenuResult::Unavailable;
std::wstring filePath;
int fileCalls{};
FileMenuResult InspectFileMenu(HWND owner,const std::wstring& path,POINT) {
    if (!IsWindow(owner)) return FileMenuResult::Failed;
    ++fileCalls;
    filePath=path;
    return fileChoice;
}
std::wstring InspectFileRename(HWND,const std::wstring& path,RECT label,int dpi,const std::atomic_bool& canceled,std::atomic<HWND>* =nullptr) {
    if (IsRectEmpty(&label) || dpi<96 || canceled) return {};
    return L"编辑后-"+path;
}
bool requestedName{};
std::wstring launched;
bool rejectFirstPanel{};
BOOL InspectLaunch(SHELLEXECUTEINFOW* info) {
    launched=info->lpFile?info->lpFile:L"";
    return !(rejectFirstPanel && launched==L"ms-actioncenter:controlcenter/true");
}
INT_PTR InspectNameDialog(HINSTANCE,LPCWSTR resource,HWND,DLGPROC,LPARAM input) {
    requestedName=resource==MAKEINTRESOURCEW(101) && input!=0;
    return IDCANCEL;
}
UINT findCommand(HMENU root,size_t level) {
    if (!root || level>=choosePath.size()) return 0;
    for (int i=0;i<GetMenuItemCount(root);++i) {
        wchar_t label[256]{};
        if (!GetMenuStringW(root,i,label,256,MF_BYPOSITION) || choosePath[level]!=label) continue;
        MENUITEMINFOW row{sizeof(row)};
        row.fMask=MIIM_ID|MIIM_SUBMENU|MIIM_STATE;
        if (!GetMenuItemInfoW(root,i,TRUE,&row) || (row.fState&MFS_DISABLED)) return 0;
        if (row.hSubMenu) return findCommand(row.hSubMenu,level+1);
        if (level+1==choosePath.size()) return row.wID;
    }
    return 0;
}
HWND testQuickPanel{},testForeground{},lastFocusRequest{};
int quickFocusCount{};
HWND InspectQuickPanel() {return testQuickPanel;}
HWND InspectForeground() {return testForeground?testForeground:GetForegroundWindow();}
BOOL IgnoreFocus(HWND hwnd){
    lastFocusRequest=hwnd;
    if (hwnd && hwnd==testQuickPanel) ++quickFocusCount;
    return TRUE;
}
UINT InspectMenu(HMENU root,UINT,int x,int y,int,HWND,const RECT*) {
    ++popupCalls;
    popupPoint={x,y};
    popupRows=GetMenuItemCount(root);
    settingsCommand=0;
    popupLabels.clear();
    popupImages=0;
    for (int i=0;i<popupRows;++i) {
        wchar_t label[256]{};
        if (GetMenuStringW(root,i,label,256,MF_BYPOSITION)) popupLabels.emplace_back(label);
        MENUITEMINFOW row{sizeof(row)};
        row.fMask=MIIM_BITMAP|MIIM_ID|MIIM_SUBMENU|MIIM_STATE;
        if (!GetMenuItemInfoW(root,i,TRUE,&row)) continue;
        // 使用本次菜单分配的真实命令编号。菜单顺序意外变化时绝不触发其他命令。
        if (i==0 && (std::wstring_view(label)==L"设置…" || (!chooseFirst.empty() && chooseFirst==label)) &&
            !row.hSubMenu && !(row.fState&MFS_DISABLED))
            settingsCommand=row.wID;
        BITMAP bits{};
        if (row.hbmpItem &&
            GetObjectW(row.hbmpItem,sizeof(bits),&bits) && bits.bmWidth>=16 && bits.bmWidth==bits.bmHeight)
            ++popupImages;
    }
    if (!choosePath.empty()) return settingsCommand=findCommand(root,0);
    return selectSettings || !chooseFirst.empty()?settingsCommand:0;
}
void expect(bool yes,std::source_location line=std::source_location::current()) {
    if (!yes) throw std::runtime_error("面板交互测试失败，第 "+std::to_string(line.line())+" 行");
}
struct SampleLayout {
    std::filesystem::path path=std::filesystem::temp_directory_path()/
        (L"LumePanelTest-"+std::to_wstring(GetCurrentProcessId())+L".layout");
    SampleLayout() { expect(!std::filesystem::exists(path)); }
    ~SampleLayout() { std::error_code ec;std::filesystem::remove(path,ec); }
};
}
}
#define SetForegroundWindow IgnoreFocus
#define GetForegroundWindow InspectForeground
#define QuickSettingsWindow InspectQuickPanel
#define TrackPopupMenu InspectMenu
#define ShowFileContextMenu InspectFileMenu
#define RenameZoneFile InspectFileRename
#define DialogBoxParamW InspectNameDialog
#define ShellExecuteExW InspectLaunch
#include "src/Actions.cpp"
#undef RenameZoneFile
#undef ShowFileContextMenu
#undef ShellExecuteExW
#undef DialogBoxParamW
#undef SetForegroundWindow
#undef GetForegroundWindow
#undef QuickSettingsWindow
#undef TrackPopupMenu

namespace lume {
struct PanelTest {
    void agentInteraction();
    SampleLayout sample;
    App app;
    explicit PanelTest(int dpi) {
        app.settings_=sample.path.wstring();
        app.space_.count=1;
        auto& m=app.model_;
        m.stageMode=m.showZones=m.autoZones=false; // 离屏场景按顺序启用各模块。
        m.width=960;m.height=650;
        const int x=GetSystemMetrics(SM_XVIRTUALSCREEN)-5000;
        app.work_={x,80,x+MulDiv(m.width,dpi,96),80+MulDiv(m.height,dpi,96)};
        app.dpi_=dpi;
        expect(app.Create(app.board_,L"Lume.PanelTest.Board",L""));
        expect(app.Create(app.bar_,L"Lume.PanelTest.Bar",L""));
        expect(app.Create(app.control_,L"Lume.PanelTest.Panel",L""));
        app.Position(app.bar_,m.MenuBar(),true);
        app.animations_=true;
    }
    void click(Surface& surface,Action action,int value=0) {
        auto& buttons=surface.layout.buttons;
        auto found=std::ranges::find_if(buttons,[&](const auto& b){
            return b.action==action && (!value || value==b.index);
        });
        expect(found!=buttons.end());
        auto p=found->box.pixels(app.dpi_);
        const auto at=MAKELPARAM((p.left+p.right)/2,(p.top+p.bottom)/2);
        app.Dispatch(surface,WM_LBUTTONDOWN,MK_LBUTTON,at);
        expect(surface.pointer.pressed==found-buttons.begin());
        app.Dispatch(surface,WM_LBUTTONUP,0,at);
        expect(surface.pointer.pressed==-1);
    }
    void settled(Surface& surface) {
        using namespace std::chrono_literals;
        expect(IsWindowVisible(surface.hwnd)!=FALSE);
        RECT r{};
        GetWindowRect(surface.hwnd,&r);
        if (app.animations_) {
            const bool bottom=app.model_.StatusAtDock();
            expect(surface.appear.duration && (bottom?r.top>=surface.resting.y:r.top<=surface.resting.y));
            app.AdvancePanel(surface,surface.appear.began+65ms);
            RECT during{};
            GetWindowRect(surface.hwnd,&during);
            expect(during.top>=std::min(r.top,surface.resting.y) && during.top<=std::max(r.top,surface.resting.y));
            app.AdvancePanel(surface,surface.appear.began+170ms);
        }
        BYTE alpha{};
        DWORD flags{};
        expect(GetLayeredWindowAttributes(surface.hwnd,nullptr,&alpha,&flags)!=FALSE && alpha==245);
        UpdateWindow(surface.hwnd);
        GetWindowRect(surface.hwnd,&r);
        expect(!surface.appear.duration && r.left==surface.resting.x && r.top==surface.resting.y);
        expect(r.right<GetSystemMetrics(SM_XVIRTUALSCREEN));
    }
    LPARAM blankPoint() {
        const auto& bar=app.bar_;
        const auto scale=bar.Scale(app.dpi_);
        const auto y=MulDiv(bar.layout.bounds.h/2,scale,96);
        // 折叠托盘出现后，顶栏中央可能已有按钮。始终使用实际布局中的空白像素。
        for (int x=bar.layout.bounds.w/2;x>4;--x) {
            POINT p{MulDiv(x,scale,96),y};
            if (app.IndexAt(bar,p)<0) return MAKELPARAM(p.x,p.y);
        }
        throw std::runtime_error("测试顶栏中没有可用的空白位置");
    }
    void settingsMenu(bool choose) {
        auto& bar=app.bar_;
        auto& panel=app.control_;
        const auto at=blankPoint();
        POINT screen{LOWORD(at),HIWORD(at)};
        expect(ClientToScreen(bar.hwnd,&screen)!=FALSE);
        const int before=popupCalls;
        const bool wasOpen=IsWindowVisible(panel.hwnd)!=FALSE;
        const HWND old=app.settingsWindow_;
        app.Dispatch(bar,WM_RBUTTONDOWN,MK_RBUTTON,at);
        expect(popupCalls==before && !app.menuOpen_);
        selectSettings=choose;
        app.Dispatch(bar,WM_RBUTTONUP,0,at);
        selectSettings=false;
        expect(popupCalls==before+1 && !app.menuOpen_ && settingsCommand!=0);
        expect(popupPoint.x==screen.x && popupPoint.y==screen.y);
        expect(!popupLabels.empty() && popupLabels.front()==L"设置…");
        if (!app.model_.stageMode || app.model_.stageDisplays.empty())
            expect(popupRows==1 && popupLabels.size()==1);
        if (choose) {
            expect(IsWindowVisible(app.settingsWindow_) && !IsWindowVisible(panel.hwnd) && !IsWindowVisible(app.calendar_.hwnd) &&
                   !IsWindowVisible(app.downloads_.hwnd) && !IsWindowVisible(app.trayPanel_.hwnd));
            expect((!old || old==app.settingsWindow_) && app.preferences_ && !app.preferences_->rows.empty());
            RECT bounds{};
            GetWindowRect(app.settingsWindow_,&bounds);
            expect(bounds.right<GetSystemMetrics(SM_XVIRTUALSCREEN));
            UpdateWindow(app.settingsWindow_);
        } else expect((IsWindowVisible(panel.hwnd)!=FALSE)==wasOpen && app.settingsWindow_==old);
        popupLabels.clear();
    }
    void closeSettings() {
        const auto h=app.settingsWindow_;
        expect(h && IsWindowVisible(h));
        SendMessageW(h,WM_KEYDOWN,VK_ESCAPE,0);
        expect(!app.settingsWindow_ && !app.preferences_ && !IsWindow(h));
    }
    void settingsInteraction() {
        test::Profile profile;
        profile.open();
        auto& m=app.model_;
        auto& panel=app.control_;
        click(app.bar_,Action::Control);
        settled(panel);
        click(panel,Action::Settings);
        const HWND h=app.settingsWindow_;
        expect(IsWindowVisible(h) && !IsWindowVisible(panel.hwnd));
        SendMessageW(h,WM_ACTIVATE,WA_INACTIVE,0);
        expect(IsWindowVisible(h));
        app.Dispatch(app.board_,openSettings,0,0);
        expect(h==app.settingsWindow_);
        auto& v=*app.preferences_;
        using Opt=SettingsView::Option;
        auto press=[&](Opt option,int index=0,bool cancel=false,StageSide side=StageSide::Auto) {
            const auto it=std::ranges::find_if(v.rows,[&](const auto& r){
                return r.option==option && r.index==index && r.side==side;
            });
            expect(it!=v.rows.end());
            if (option==Opt::Position || option==Opt::Appearance || option==Opt::DockBackground || option==Opt::DockZoom ||
                option==Opt::AutoStart || option==Opt::AutoUpdate)
                expect(v.Focus(static_cast<int>(it-v.rows.begin())));
            auto rect=it->area;
            if (option!=Opt::Navigate && option!=Opt::Project) rect.y-=v.scroll;
            auto p=rect.pixels(GetDpiForWindow(h));
            const auto at=MAKELPARAM((p.left+p.right)/2,(p.top+p.bottom)/2);
            SendMessageW(h,WM_MOUSEMOVE,0,at);
            SendMessageW(h,WM_LBUTTONDOWN,MK_LBUTTON,at);
            SendMessageW(h,WM_LBUTTONUP,0,cancel?0:at);
            UpdateWindow(h);
        };
        press(Opt::Project,0,true);
        expect(v.rows[v.focus].option==Opt::Project && !app.dirty_);
        press(Opt::Magnify,0,true);
        expect(m.dockMagnify && !app.dirty_);
        press(Opt::Magnify);
        expect(!m.dockMagnify && app.dirty_);
        for (const auto& row:v.rows) if (row.option==Opt::DockZoom)
            expect(!row.enabled && row.checked==(row.index==defaultDockZoom));
        SendMessageW(h,WM_KEYDOWN,VK_SPACE,0);
        expect(m.dockMagnify);
        press(Opt::DockBackground,int(DockStyle::Opaque),true);
        expect(m.dockStyle==DockStyle::Frosted);
        press(Opt::DockBackground,int(DockStyle::Transparent));
        expect(m.dockStyle==DockStyle::Transparent && v.rows[v.focus].checked);
        const auto allow=app.palette_.transparent;
        app.palette_.transparent=false; // 离屏测试不读取桌面壁纸。
        SendMessageW(h,WM_KEYDOWN,VK_RIGHT,0);
        expect(m.dockStyle==DockStyle::Frosted && v.rows[v.focus].checked);
        app.palette_.transparent=allow;
        SendMessageW(h,WM_KEYDOWN,VK_RIGHT,0);
        expect(m.dockStyle==DockStyle::Opaque && v.rows[v.focus].checked);
        press(Opt::DockZoom,125,true);
        expect(m.dockZoom==defaultDockZoom);
        press(Opt::DockZoom,125);
        SendMessageW(h,WM_KEYDOWN,VK_LEFT,0);
        expect(m.dockZoom==125 && v.rows[v.focus].checked);
        SendMessageW(h,WM_KEYDOWN,VK_RIGHT,0);
        expect(m.dockZoom==150 && v.rows[v.focus].checked);
        press(Opt::DockZoom,200);
        press(Opt::Magnify);
        press(Opt::Magnify);
        expect(m.dockZoom==200 && m.dockMagnify);
        press(Opt::Screens);
        expect(!m.dockScreens);
        press(Opt::Desktops);
        expect(!m.dockDesktops);
        app.Save();
        Model restored;
        expect(!app.dirty_ && restored.Load(app.settings_) && !restored.dockScreens && !restored.dockDesktops &&
               restored.dockMagnify && restored.dockZoom==200 && restored.dockStyle==DockStyle::Opaque);
        press(Opt::DockZoom,200);
        press(Opt::DockBackground,int(DockStyle::Opaque));
        expect(!app.dirty_);
        press(Opt::Screens);
        press(Opt::Desktops);
        expect(m.dockScreens && m.dockDesktops);
        press(Opt::Navigate,1);
        expect(v.page==SettingsView::Page::Stage);
        press(Opt::Position,1,true,StageSide::Right);
        expect(m.stageSides.empty());
        press(Opt::Position,1,false,StageSide::Right);
        expect(m.StagePosition(1)==StageSide::Right && m.StagePosition(0)==StageSide::Auto);
        expect(v.rows[v.focus].checked && v.rows[v.focus].side==StageSide::Right && m.ReserveStage(1));
        app.Save();
        Model saved;
        saved.stageDisplays=m.stageDisplays;
        expect(saved.Load(app.settings_) && saved.StagePosition(1)==StageSide::Right && saved.ReserveStage(1));
        SendMessageW(h,WM_KEYDOWN,VK_LEFT,0);
        expect(m.StagePosition(1)==StageSide::Left);
        SendMessageW(h,WM_KEYDOWN,VK_RIGHT,0);
        expect(m.StagePosition(1)==StageSide::Right);
        press(Opt::Position,1);
        expect(m.stageSides.empty());
        SendMessageW(h,WM_KEYDOWN,VK_HOME,0);
        press(Opt::DesktopTap);
        expect(!m.parkOnDesktop);
        press(Opt::DesktopTap);
        press(Opt::Navigate,2);
        expect(v.page==SettingsView::Page::Zones && m.parkOnDesktop);
        SendMessageW(h,WM_KEYDOWN,VK_RIGHT,0);
        expect(v.rows[v.focus].option==Opt::Zones);
        SendMessageW(h,WM_KEYDOWN,VK_LEFT,0);
        expect(v.focus==2);
        expect(m.zoneStyle==ZoneStyle::Frosted);
        press(Opt::Appearance,int(ZoneStyle::Dark),true);
        expect(m.zoneStyle==ZoneStyle::Frosted);
        press(Opt::Appearance,int(ZoneStyle::Light));
        expect(m.zoneStyle==ZoneStyle::Light && v.rows[v.focus].checked && app.dirty_);
        app.Save();
        expect(restored.Load(app.settings_) && restored.zoneStyle==ZoneStyle::Light);
        SendMessageW(h,WM_KEYDOWN,VK_RIGHT,0);
        expect(m.zoneStyle==ZoneStyle::Dark && v.rows[v.focus].checked);
        app.Save();
        expect(restored.Load(app.settings_) && restored.zoneStyle==ZoneStyle::Dark);
        SendMessageW(h,WM_KEYDOWN,VK_RIGHT,0);
        SendMessageW(h,WM_KEYDOWN,VK_SPACE,0);
        expect(m.zoneStyle==ZoneStyle::Dark && !app.dirty_);
        SendMessageW(h,WM_KEYDOWN,VK_LEFT,0);
        expect(m.zoneStyle==ZoneStyle::Light);
        // 隐藏分区时仍能预选外观，不调用系统任务栏和桌面图标开关。
        const bool shown=m.showZones;
        m.showZones=false;
        app.RefreshSettings();
        press(Opt::Appearance,int(ZoneStyle::Frosted));
        expect(m.zoneStyle==ZoneStyle::Frosted && !m.showZones && v.rows[v.focus].checked);
        m.showZones=shown;
        app.RefreshSettings();
        press(Opt::Navigate,int(SettingsView::Page::Agent));
        expect(v.page==SettingsView::Page::Agent && !v.agent.command.empty());
        const bool dirtyBefore=app.dirty_;
        static std::wstring copied;
        copied.clear();
        v.agent.writer=[](HWND window,const std::wstring& prompt) {
            if (!IsWindow(window)) return false;
            copied=prompt;
            return true;
        };
        press(Opt::CopyAgentPrompt,0,true);
        expect(copied.empty());
        press(Opt::CopyAgentPrompt);
        expect(copied==v.agent.Prompt() && copied.find(SettingsAgent::HelpCommand(SettingsAgent::ProgramPath()))!=copied.npos);
        expect(v.agent.feedback==SettingsAgent::Feedback::Copied && v.rows[v.focus].option==Opt::CopyAgentPrompt);
        v.agent.writer=[](HWND,const std::wstring&){return false;};
        SendMessageW(h,WM_KEYDOWN,VK_RETURN,0);
        expect(v.agent.feedback==SettingsAgent::Feedback::Failed && dirtyBefore==app.dirty_);
        v.agent.writer=nullptr;
        press(Opt::Navigate,int(SettingsView::Page::Updates));
        expect(v.page==SettingsView::Page::Updates && v.update.automatic && m.autoUpdate);
        SendMessageW(h,WM_KEYDOWN,VK_RIGHT,0);
        expect(v.rows[v.focus].option==Opt::CheckUpdate);
        expect(v.autoStart==false && AutoStart::Enabled()==false);
        app.Save();
        press(Opt::AutoStart,0,true);
        expect(v.autoStart==false && AutoStart::Enabled()==false);
        press(Opt::AutoStart);
        expect(v.autoStart==true && v.rows[v.focus].checked && AutoStart::Enabled()==true);
        expect(!app.dirty_ && !v.autoStartError && m.autoUpdate);
        SendMessageW(h,WM_KEYDOWN,VK_SPACE,0);
        expect(v.autoStart==false && !v.rows[v.focus].checked && AutoStart::Enabled()==false);
        expect(!app.dirty_ && !v.autoStartError && m.autoUpdate);
        // 页面打开后才出现的同名项也不能覆盖。模拟冲突解除，重新激活时应自动恢复开关。
        expect(RegOpenKeyExW(profile.root,L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",0,
                             KEY_QUERY_VALUE|KEY_SET_VALUE,&profile.key)==ERROR_SUCCESS);
        const DWORD unrelated=42;
        expect(RegSetValueExW(profile.key,L"fangears.Lume",0,REG_DWORD,
                              reinterpret_cast<const BYTE*>(&unrelated),sizeof(unrelated))==ERROR_SUCCESS);
        press(Opt::AutoStart);
        expect(!v.autoStart && v.autoStartError && !AutoStart::Enabled());
        const auto startup=std::ranges::find(v.rows,Opt::AutoStart,&SettingsView::Row::option);
        expect(startup!=v.rows.end() && !startup->enabled);
        DWORD value{},bytes=sizeof(value);
        expect(RegGetValueW(profile.key,nullptr,L"fangears.Lume",RRF_RT_REG_DWORD,nullptr,&value,&bytes)==ERROR_SUCCESS &&
               value==unrelated);
        expect(RegDeleteValueW(profile.key,L"fangears.Lume")==ERROR_SUCCESS);
        SendMessageW(h,WM_ACTIVATE,WA_ACTIVE,0);
        expect(v.autoStart==false && !v.autoStartError && !app.dirty_);
        press(Opt::AutoUpdate,0,true);
        expect(v.update.automatic && m.autoUpdate);
        press(Opt::AutoUpdate);
        expect(!v.update.automatic && !m.autoUpdate && app.dirty_);
        app.Save();
        expect(restored.Load(app.settings_) && !restored.autoUpdate);
        press(Opt::AutoUpdate);
        expect(m.autoUpdate && v.update.automatic);
        SendMessageW(h,WM_CLOSE,0,0);
        expect(!app.settingsWindow_ && !app.preferences_);
        app.Dispatch(app.board_,openSettings,1,0);
        expect(app.settingsWindow_ && app.preferences_->page==SettingsView::Page::Updates);
        closeSettings();
        KillTimer(app.board_.hwnd,App::SaveLayout);
        app.Save();
        expect(!app.dirty_ && restored.Load(app.settings_) && restored.dockScreens && restored.dockDesktops &&
               restored.zoneStyle==ZoneStyle::Frosted && restored.showZones==shown && restored.autoUpdate);
        const auto handles=[](DWORD kind) {return GetGuiResources(GetCurrentProcess(),kind);};
        const auto graphics=handles(GR_GDIOBJECTS),windows=handles(GR_USEROBJECTS);
        for (int i=0;i<12;++i) {
            app.OpenSettings();
            UpdateWindow(app.settingsWindow_);
            closeSettings();
            expect(handles(GR_GDIOBJECTS)<=graphics);
        }
        // 窗口句柄已失效，但外壳有时会在下一个消息周期释放最后的引用。
        // 有界等待后仍要求计数回到初始值，不能随开关次数增加。
        for (int n=0;n<50 && handles(GR_USEROBJECTS)>windows;++n) Sleep(4);
        expect(handles(GR_GDIOBJECTS)<=graphics && handles(GR_USEROBJECTS)<=windows);
    }
    // 只替换菜单选择和系统对话框，命令分发与输入线程均使用正式代码。
    void zoneMenu() {
        auto& board=app.board_;
        board.layout=app.model_.Board();
        const auto count=app.model_.zones.size();
        for (bool rightClick:{true,false}) {
            requestedName=false;
            chooseFirst=L"新建分区…";
            if (rightClick) app.Dispatch(board,WM_RBUTTONUP,0,MAKELPARAM(16,16));
            else click(board,Action::Menu);
            chooseFirst.clear();
            expect(settingsCommand && !popupLabels.empty() && popupLabels.front()==L"新建分区…");
            expect(app.input_.worker.joinable() && !app.input_.id);
            app.AcceptZoneName();
            expect(requestedName && app.model_.zones.size()==count);
        }
        auto& m=app.model_;
        m.autoZones=m.showZones=true;
        m.files={{L"Doc2.md",L"Doc2.md",L"文档",{},4,1,10},{L"Doc10.txt",L"Doc10.txt",L"文档",{},5,3,5}};
        auto id=m.AddZone(L"临时分区");
        for (const auto& item:m.files) expect(m.Assign(item.path,id));
        m.desktopReady=true;
        app.RenderZones();
        auto select=[&](Action action,std::vector<std::wstring> path,bool more=false) {
            auto& s=*app.zones_.at(id);
            const auto h=s.hwnd;
            POINT at{6,60};
            if (action!=Action::None) {
                const auto it=std::ranges::find(s.layout.buttons,action,&Button::action);
                expect(it!=s.layout.buttons.end());
                at={it->box.x+it->box.w/2,it->box.y+it->box.h/2};
            }
            const auto point=MAKELPARAM(MulDiv(at.x,app.dpi_,96),MulDiv(at.y,app.dpi_,96));
            const auto before=popupCalls;
            choosePath=std::move(path);
            SendMessageW(h,more?WM_LBUTTONDOWN:WM_RBUTTONDOWN,more?MK_LBUTTON:MK_RBUTTON,point);
            SendMessageW(h,more?WM_LBUTTONUP:WM_RBUTTONUP,0,point);
            choosePath.clear();
            expect(popupCalls==before+1 && settingsCommand && !app.menuOpen_);
        };
        for (bool rename:{false,true}) {
            requestedName=false;
            if (rename) select(Action::Menu,{L"重命名分区…"},true);
            else select(Action::None,{L"新建分区…"});
            expect(app.input_.worker.joinable() && app.input_.id==(rename?id:0));
            app.AcceptZoneName();
            expect(requestedName && m.zones.contains(id) && m.zones.at(id).title==L"临时分区");
        }
        select(Action::Move,{L"桌面分区设置…"});
        const auto window=app.settingsWindow_;
        using Page=SettingsView::Page;
        expect(window && IsWindowVisible(window) && app.preferences_->page==Page::Zones);
        app.OpenSettings(Page::Stage);
        auto& view=*app.preferences_;
        expect(view.page==Page::Stage);
        view.Scroll(1000);
        view.wheel=20;
        select(Action::None,{L"桌面分区设置…"});
        expect(app.settingsWindow_==window && view.page==Page::Zones && !view.scroll && !view.wheel &&
               view.focus==int(Page::Zones) && view.rows[view.focus].checked);
        app.OpenSettings();
        expect(view.page==Page::Zones);
        closeSettings();
        const auto& z=m.zones.at(id);
        auto first=[&] {
            const auto& buttons=app.zones_.at(id)->layout.buttons;
            auto it=std::ranges::find(buttons,Action::File,&Button::action);
            expect(it!=buttons.end());
            return it->index;
        };
        {
            auto& surface=*app.zones_.at(id);
            const auto item=first();
            const auto path=m.files[item].path;
            const auto r=std::ranges::find(surface.layout.buttons,Action::File,&Button::action)->box.pixels(app.dpi_);
            const auto point=MAKELPARAM((r.left+r.right)/2,(r.top+r.bottom)/2);
            const int before=fileCalls,custom=popupCalls;
            for (auto result:{FileMenuResult::Canceled,FileMenuResult::Invoked,FileMenuResult::Rename}) {
                fileChoice=result;
                SendMessageW(surface.hwnd,WM_RBUTTONDOWN,MK_RBUTTON,point);
                SendMessageW(surface.hwnd,WM_RBUTTONUP,0,point);
                expect(filePath==path && m.selectedFile==path && !app.menuOpen_ && popupCalls==custom);
            }
            expect(app.input_.worker.joinable());
            app.AcceptZoneName();
            const auto renamed=L"编辑后-"+path;
            expect(m.selectedFile==renamed && !m.assigned.contains(path) && m.assigned.at(renamed)==id);
            m.assigned.erase(renamed);
            m.assigned[path]=id;
            SendMessageW(surface.hwnd,WM_RBUTTONDOWN,MK_RBUTTON,point);
            std::swap(m.files[0],m.files[1]);
            SendMessageW(surface.hwnd,WM_RBUTTONUP,0,point);
            std::swap(m.files[0],m.files[1]);
            expect(fileCalls==before+3 && popupCalls==custom);
            fileChoice=FileMenuResult::Unavailable;
        }
        select(Action::Move,{L"排序方式",L"修改时间"});
        expect(z.order==ZoneOrder{ZoneSort::Modified,true} && first()==1 && app.dirty_);
        select(Action::File,{L"所在分区",L"排序方式",L"升序（最早在前）"});
        expect(z.order==ZoneOrder{ZoneSort::Modified,false} && first()==0);
        select(Action::None,{L"排序方式",L"修改时间"});
        expect(!z.order.descending && first()==0);
        select(Action::Menu,{L"排序方式",L"文件大小"},true);
        expect(z.order==ZoneOrder{ZoneSort::Size,true} && first()==0);
        select(Action::Move,{L"收起为叠放"});
        select(Action::Move,{L"排序方式",L"升序"});
        expect(z.folded && z.files.front()==1 && !z.order.descending);
        select(Action::Menu,{L"展开分区"},true);
        expect(!z.folded && first()==1);
        app.Save();
        Model restored;
        restored.files=m.files;
        expect(restored.Load(app.settings_) && restored.zones.at(id).order==z.order &&
               restored.zones.at(id).files==z.files);
        const auto custom=app.zones_.at(id)->hwnd;
        select(Action::Menu,{L"删除分区",L"保留文件并按类型归类"},true);
        expect(!IsWindow(custom) && !app.zones_.contains(id) && !m.zones.contains(id) && m.assigned.empty());
        expect(m.files.size()==2 && m.zones.at(3).files==std::vector<int>{0,1});
        expect(IsWindowVisible(app.zones_.at(3)->hwnd)!=FALSE);
        app.Save();
        expect(restored.Load(app.settings_) && !restored.zones.contains(id) && restored.zones.at(3).files.size()==2);
        id=3;
        select(Action::Move,{L"删除分区",L"保留文件并归入「其他」"});
        expect(!IsWindowVisible(app.zones_.at(id)->hwnd) && m.zones.at(id).merged);
        id=otherZone;
        expect(IsWindowVisible(app.zones_.at(id)->hwnd) && m.zones.at(id).files.size()==2);
        app.Save();
        expect(restored.Load(app.settings_) && restored.zones.at(3).merged &&
               restored.zones.at(id).files==m.zones.at(id).files);
        select(Action::None,{L"恢复自动分区",L"文档"});
        expect(IsWindowVisible(app.zones_.at(3)->hwnd) && !m.zones.at(3).merged &&
               m.zones.at(3).files.size()==2 && !IsWindowVisible(app.zones_.at(id)->hwnd));
        app.Save();
    }
    void dockMenu() {
        auto& m=app.model_;
        auto& dock=app.dock_;
        expect(app.Create(dock,L"Lume.PanelTest.Dock",L""));
        auto missionMenu=[&](const wchar_t* command) {
            app.PlaceDock(dock,m.Dock(),true);
            const auto& list=dock.layout.buttons;
            const auto it=std::ranges::find(list,Action::Mission,&Button::action);
            expect(it!=list.end());
            const auto r=it->box.pixels(dock.Scale(app.dpi_));
            const auto cursor=MAKELPARAM((r.left+r.right)/2,(r.top+r.bottom)/2);
            choosePath={command};
            app.Dispatch(dock,WM_RBUTTONDOWN,MK_RBUTTON,cursor);
            app.Dispatch(dock,WM_RBUTTONUP,0,cursor);
            choosePath.clear();
            expect(settingsCommand && popupRows==2 && !app.mission_.Active());
        };
        missionMenu(L"调度中心设置…");
        expect(app.settingsWindow_ && app.preferences_->page==SettingsView::Page::Mission);
        missionMenu(L"从程序坞移除");
        expect(!m.missionPinned && std::ranges::find(dock.layout.buttons,Action::Mission,&Button::action)==dock.layout.buttons.end());
        app.ApplySetting({{},SettingsView::Option::MissionPinned});
        expect(m.missionPinned);
        DestroyWindow(app.settingsWindow_);
        WindowItem w;
        w.handle=app.board_.hwnd;
        w.processId=GetCurrentProcessId();
        w.appName=L"测试程序";
        w.exePath=L"C:\\Demo\\Sample.exe";
        w.title=L"示例窗口";
        w.icon=LoadIconW(nullptr,IDI_APPLICATION);
        w.desktopIndex=2;
        m.desktopCount=2;
        m.desktopIndex=1;
        m.SetWindows({},{w});
        auto choose=[&](const wchar_t* name) {
            app.PlaceDock(dock,m.Dock(),true);
            const auto& bs=dock.layout.buttons;
            auto it=std::ranges::find(bs,0,&Button::dockSlot);
            expect(it!=bs.end());
            auto r=it->box.pixels(dock.Scale(app.dpi_));
            const auto at=MAKELPARAM((r.left+r.right)/2,(r.top+r.bottom)/2);
            chooseFirst=name;
            if (it->action==Action::LaunchPin) app.Menu({0,0},&dock,static_cast<int>(it-bs.begin()));
            else {
                app.Dispatch(dock,WM_RBUTTONDOWN,MK_RBUTTON,at);
                app.Dispatch(dock,WM_RBUTTONUP,0,at);
            }
            chooseFirst.clear();
            expect(settingsCommand && !popupLabels.empty() && popupLabels.front()==name);
        };
        choose(L"常驻程序坞");
        expect(m.PinnedCount()==1 && m.DockWindow(0)==0 && app.dirty_);
        expect(popupLabels.size()>=2 && popupLabels[1].starts_with(L"桌面 2"));
        app.Save();
        Model restored;
        expect(!app.dirty_ && restored.Load(app.settings_) && restored.PinnedCount()==1);
        choose(L"取消常驻");
        expect(m.PinnedCount()==0 && m.DockCount()==1);
        choose(L"常驻程序坞");
        m.SetWindows({});
        auto taskMenu=[&](const wchar_t* command) {
            app.PlaceDock(dock,m.Dock(),true);
            const auto& list=dock.layout.buttons;
            const auto it=std::ranges::find(list,0,&Button::dockSlot);
            expect(it!=list.end());
            choosePath={command};
            app.Menu({0,0},&dock,static_cast<int>(it-list.begin()),true);
            choosePath.clear();
            expect(!app.taskStyle_ && settingsCommand && popupRows>1);
        };
        taskMenu(L"从程序坞取消固定");
        expect(!m.PinnedCount() && !m.DockCount());
        w.exePath=L"C:\\Demo\\chrome.exe";
        m.SetWindows({w});
        taskMenu(L"固定到程序坞");
        expect(m.PinnedCount()==1 && popupLabels.front()==L"任务");
        expect(std::ranges::find(popupLabels,L"打开新的无痕窗口(I)")!=popupLabels.end());
        expect(std::ranges::find(popupLabels,L"关闭窗口")!=popupLabels.end());
        taskMenu(L"从程序坞取消固定");
        m.SetWindows({});
        expect(!m.PinnedCount() && !m.DockCount());
        KillTimer(app.board_.hwnd,App::SaveLayout);
        app.Save();
        expect(!app.dirty_ && restored.Load(app.settings_) && !restored.PinnedCount());
    }
    void battery() {
        auto& bar=app.bar_;
        auto& m=app.model_;
        auto power=[&] {
            const auto it=std::ranges::find(bar.layout.buttons,Action::Battery,&Button::action);
            expect(it!=bar.layout.buttons.end());
            return static_cast<int>(it-bar.layout.buttons.begin());
        };
        auto point=[&](const Button& button) {
            const auto r=button.box.pixels(app.dpi_);
            return MAKELPARAM((r.left+r.right)/2,(r.top+r.bottom)/2);
        };
        // 透明窗口直接提交，检查实际提交的横向范围，不依赖普通窗口的更新区域。
        auto partial=[&](RECT dirty) {
            expect(bar.glass.submitted_ && bar.glass.left_==dirty.left && bar.glass.right_==dirty.right);
        };
        const auto normal=bar.layout;
        app.UpdateBattery({74,true});
        const int index=power();
        const auto& b=bar.layout.buttons[index];
        expect(b.tip.find(L"未充电")!=std::wstring::npos);
        const auto at=point(b);
        app.Dispatch(bar,WM_LBUTTONDOWN,MK_LBUTTON,at);
        expect(bar.glass.submitted_);
        app.UpdateBattery({75,true,true});
        const auto group=bar.layout.QuickSettingsGroup(index);
        expect(group.w>b.box.w && group.right()==b.box.right());
        const auto dirty=group.pixels(app.dpi_);
        partial(dirty);
        expect(bar.pointer.pressed==index && b.tip.find(L"75%")!=std::wstring::npos);
        const auto paints=app.paints_;
        app.UpdateBattery(m.battery);
        expect(app.paints_==paints);
        launched.clear();
        testForeground=bar.hwnd;
        quickFocusCount=0;
        app.Dispatch(bar,WM_LBUTTONUP,0,at);
        expect(launched==L"ms-actioncenter:controlcenter/true");
        // 面板晚到时等待，交给外壳一次焦点。其他窗口已接管前台时绝不再请求。
        app.Timer(App::QuickSettingsReady);
        expect(app.quickUntil_ && !quickFocusCount);
        testQuickPanel=app.control_.hwnd;
        app.Timer(App::QuickSettingsReady);
        app.Timer(App::QuickSettingsReady);
        expect(!app.quickUntil_ && quickFocusCount==1);
        expect(app.OpenQuickSettings());
        testForeground=app.board_.hwnd;
        app.Timer(App::QuickSettingsReady);
        expect(!app.quickUntil_ && quickFocusCount==1);
        expect(app.OpenQuickSettings());
        app.quickUntil_=GetTickCount64();
        app.Timer(App::QuickSettingsReady);
        expect(!app.quickUntil_ && quickFocusCount==1);
        // 再点该组收起，不能重发打开命令。没有系统托盘服务时也不强行切换其他前台窗口。
        launched.clear();
        testForeground=testQuickPanel;
        click(bar,Action::Network);
        expect(launched.empty() && lastFocusRequest==bar.hwnd && !app.quickUntil_);
        testForeground=bar.hwnd;
        lastFocusRequest=nullptr;
        click(bar,Action::Volume);
        expect(launched.empty() && !lastFocusRequest && !app.quickUntil_);
        testQuickPanel=testForeground=nullptr;
        launched.clear();
        choosePath={L"电源和电池设置"};
        app.Dispatch(bar,WM_RBUTTONDOWN,MK_RBUTTON,at);
        app.Dispatch(bar,WM_RBUTTONUP,0,at);
        expect(launched==L"ms-settings:powersleep" && popupLabels==choosePath);
        choosePath.clear();
        for (const auto action:{Action::Network,Action::Volume}) {
            const auto item=std::ranges::find(bar.layout.buttons,action,&Button::action);
            expect(item!=bar.layout.buttons.end());
            const auto pos=point(*item);
            launched.clear();
            click(bar,action);
            expect(launched==L"ms-actioncenter:controlcenter/true");
            choosePath={action==Action::Network?L"网络和互联网设置":L"声音设置"};
            app.Dispatch(bar,WM_RBUTTONDOWN,MK_RBUTTON,pos);
            app.Dispatch(bar,WM_RBUTTONUP,0,pos);
            expect(launched==(action==Action::Network?L"ms-settings:network-status":L"ms-settings:sound"));
            choosePath.clear();
        }
        rejectFirstPanel=true;
        click(bar,Action::Volume);
        expect(launched==L"ms-controlcenter:");
        rejectFirstPanel=false;
        const auto volume=std::ranges::find(bar.layout.buttons,Action::Volume,&Button::action);
        expect(volume!=bar.layout.buttons.end());
        app.Dispatch(bar,WM_LBUTTONDOWN,MK_LBUTTON,point(*volume));
        app.Dispatch(bar,WM_LBUTTONUP,0,at);
        expect(launched==L"ms-actioncenter:controlcenter/true");
        launched.clear();
        const auto more=std::ranges::find(bar.layout.buttons,Action::Control,&Button::action);
        expect(more!=bar.layout.buttons.end());
        choosePath={L"系统快速设置"};
        const auto control=point(*more);
        app.Dispatch(bar,WM_LBUTTONDOWN,MK_LBUTTON,at);
        app.Dispatch(bar,WM_LBUTTONUP,0,control);
        expect(launched.empty() && !IsWindowVisible(app.control_.hwnd));
        app.Dispatch(bar,WM_RBUTTONDOWN,MK_RBUTTON,control);
        app.Dispatch(bar,WM_RBUTTONUP,0,control);
        expect(launched==L"ms-actioncenter:controlcenter/true");
        choosePath.clear();
        app.ClockTick();
        const auto clock=std::ranges::find(bar.layout.buttons,Action::Clock,&Button::action);
        expect(clock!=bar.layout.buttons.end());
        const auto clockBox=clock->box.pixels(app.dpi_);
        partial(clockBox);
        KillTimer(app.board_.hwnd,App::TimeChanged);
        // 右键尚未松开时移除电池，不能让托盘项目滑入原位置。
        app.Dispatch(bar,WM_RBUTTONDOWN,MK_RBUTTON,at);
        app.UpdateBattery({});
        expect(app.pendingBattery_ && m.battery.Visible() && index==power());
        app.Dispatch(bar,WM_CANCELMODE,0,0);
        expect(!app.pendingBattery_ && !m.battery.Visible() && bar.layout==normal);
        for (auto event:{PBT_POWERSETTINGCHANGE,PBT_APMPOWERSTATUSCHANGE,PBT_APMRESUMEAUTOMATIC}) {
            const auto before=BatteryState::Read();
            expect(app.Dispatch(app.board_,WM_POWERBROADCAST,event,0));
            expect(m.battery==before || m.battery==BatteryState::Read());
        }
        app.UpdateBattery({});
        expect(!app.dirty_ && !app.Animating());
    }
    void systemButtons() {
        auto& m=app.model_;
        auto& bar=app.bar_;
        auto& tray=app.trayPanel_;
        m.showMenuBar=false;
        m.battery={82};
        m.status={Connection::Wireless,3,Bluetooth::On,41,false};
        for (int width:{960,540,324}) {
            m.width=width;
            app.Position(bar,m.MenuBar(),true);
            click(bar,Action::Clock);
            settled(app.calendar_);
            expect(app.calendar_.layout.bounds.bottom()<bar.layout.bounds.y);
            app.Calendar(false);
            click(bar,Action::TrayMore);
            expect(IsWindowVisible(tray.hwnd) && tray.layout.bounds.bottom()<bar.layout.bounds.y);
            click(tray,Action::Control);
            settled(app.control_);
            expect(!IsWindowVisible(tray.hwnd) && app.control_.layout.bounds.bottom()<bar.layout.bounds.y);
            app.Control(false);
            for (auto [action,path]:{std::pair{Action::Bluetooth,L"ms-settings:bluetooth"},
                std::pair{Action::Network,L"ms-settings:network-status"},std::pair{Action::Volume,L"ms-settings:sound"},
                std::pair{Action::Battery,L"ms-settings:powersleep"}}) {
                const bool folded=width==324;
                if (folded) click(bar,Action::TrayMore);
                auto& target=folded?tray:bar;
                auto& buttons=target.layout.buttons;
                const auto button=std::ranges::find(buttons,action,&Button::action);
                expect(button!=buttons.end());
                const auto r=button->box.pixels(app.dpi_);
                const auto pos=MAKELPARAM((r.left+r.right)/2,(r.top+r.bottom)/2);
                launched.clear();
                app.Dispatch(target,WM_LBUTTONDOWN,MK_LBUTTON,pos);
                const auto oldTip=button->tip;
                app.UpdateStatus(m.status.muted?SystemStatus{Connection::Wireless,4,Bluetooth::On,34,false}:
                    SystemStatus{Connection::Offline,-1,Bluetooth::Off,34,true});
                app.UpdateBattery({m.battery.percent==20?82:20});
                expect(button->tip!=oldTip && target.pointer.pressed==button-buttons.begin());
                app.Dispatch(target,WM_LBUTTONUP,0,pos);
                expect(launched==(action==Action::Bluetooth?path:L"ms-actioncenter:controlcenter/true") &&
                       !IsWindowVisible(tray.hwnd));
                if (folded) click(bar,Action::TrayMore);
                choosePath={action==Action::Bluetooth?L"蓝牙和设备设置":action==Action::Network?
                    L"网络和互联网设置":action==Action::Volume?L"声音设置":L"电源和电池设置"};
                launched.clear();
                app.Dispatch(target,WM_RBUTTONDOWN,MK_RBUTTON,pos);
                app.Dispatch(target,WM_RBUTTONUP,0,pos);
                expect(launched==path && !IsWindowVisible(tray.hwnd));
                choosePath.clear();
            }
        }
        m.width=960;
        m.battery={};
        m.status={};
        m.showMenuBar=true;
        app.Position(bar,m.MenuBar(),true);
        launched.clear();
    }
    void rejectedSettingsGestures() {
        auto& bar=app.bar_;
        const auto at=blankPoint();
        const auto before=popupCalls;
        const auto contexts=app.trayContexts_;
        const auto untouched=[&] {
            expect(popupCalls==before && app.trayContexts_==contexts &&
                   !IsWindowVisible(app.control_.hwnd) && !app.menuOpen_);
        };
        app.Dispatch(bar,WM_LBUTTONDOWN,MK_LBUTTON,at);
        app.Dispatch(bar,WM_LBUTTONUP,0,at);
        untouched();
        app.Dispatch(bar,WM_RBUTTONUP,0,at);
        untouched();
        for (UINT cancel:{WM_CANCELMODE,WM_CAPTURECHANGED,WM_MOUSELEAVE}) {
            app.Dispatch(bar,WM_RBUTTONDOWN,MK_RBUTTON,at);
            app.Dispatch(bar,cancel,0,0);
            app.Dispatch(bar,WM_RBUTTONUP,0,at);
            untouched();
        }
        // 按下与抬起之间没有移动消息也应安全，系统可能合并快速拖动的中间消息。
        for (auto action:{Action::Tray,Action::Windows,Action::Control,Action::Clock}) {
            const auto& buttons=bar.layout.buttons;
            const auto it=std::ranges::find(buttons,action,&Button::action);
            expect(it!=buttons.end());
            const auto box=it->box.pixels(bar.Scale(app.dpi_));
            const auto down=MAKELPARAM((box.left+box.right)/2,(box.top+box.bottom)/2);
            app.Dispatch(bar,WM_RBUTTONDOWN,MK_RBUTTON,down);
            app.Dispatch(bar,WM_RBUTTONUP,0,at);
            untouched();
        }
    }
    void run() {
        auto& bar=app.bar_;auto& calendar=app.calendar_;auto& panel=app.control_;
        battery();
        systemButtons();
        using Tap=App::DesktopTap;
        constexpr auto held=static_cast<SHORT>(0x8000);
        expect(Tap::Recent(245,230,held,false,false,0));
        expect(Tap::Recent(245,230,1,false,true,227));
        expect(Tap::Recent(245,230,1,false,true,242));
        expect(Tap::Recent(9,0xfffffffc,1,false,true,2));
        expect(!Tap::Recent(245,230,0,false,true,240));
        expect(!Tap::Recent(245,230,held,true,true,240));
        expect(!Tap::Recent(245,230,1,false,false,240));
        expect(!Tap::Recent(245,230,1,false,true,113));
        expect(!Tap::Recent(245,230,1,false,true,290));
        expect(!Tap::Recent(380,230,held,false,false,0));
        expect(!Tap::Recent(445,230,held,false,false,0));
        expect(Tap::Steady({100,200},{108,206}));
        expect(!Tap::Steady({100,200},{130,200}));
        expect(!Tap::Steady({100,200},{100,220}));
        const Tap pending{app.board_.hwnd,MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),230};
        expect(pending.screen && pending.Match(app.board_.hwnd,246)==pending.screen);
        expect(!pending.Match(app.board_.hwnd,498) && !pending.Match(bar.hwnd,246));
        auto& selected=app.model_.calendarDate;
        for (bool animations:{true,false}) {
            app.animations_=animations;
            click(bar,Action::Clock);
            settled(calendar);
            selected={2024,1,0,31};
            app.MoveMonth(0);
            click(calendar,Action::MonthNext);
            expect(selected.wMonth==2 && selected.wDay==29);
            click(calendar,Action::CalendarDay,20240301);
            expect(selected.wMonth==3 && selected.wDay==1);
            app.Dispatch(calendar,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),0);
            expect(selected.wMonth==2);
            app.Dispatch(calendar,WM_KEYDOWN,VK_PRIOR,0);
            expect(selected.wMonth==1);
            app.Dispatch(calendar,WM_KEYDOWN,VK_LEFT,0);
            expect(selected.wMonth==12 && selected.wYear==2023);
            click(calendar,Action::Today);
            SYSTEMTIME now{};
            GetLocalTime(&now);
            expect(selected.wYear==now.wYear && selected.wMonth==now.wMonth && selected.wDay==now.wDay);
            click(bar,Action::Control);
            expect(!IsWindowVisible(calendar.hwnd));
            settled(panel);
            click(panel,Action::Close);
            expect(!IsWindowVisible(panel.hwnd));
            click(bar,Action::Control);
            click(bar,Action::Clock);
            expect(!IsWindowVisible(panel.hwnd));
            app.Dispatch(calendar,WM_KEYDOWN,VK_ESCAPE,0);
            expect(!IsWindowVisible(calendar.hwnd));
            click(bar,Action::Clock);
            app.Dispatch(calendar,WM_ACTIVATE,WA_INACTIVE,0);
            expect(!IsWindowVisible(calendar.hwnd));
            click(bar,Action::Control);
            app.Dispatch(panel,WM_ACTIVATE,WA_INACTIVE,0);
            expect(!IsWindowVisible(panel.hwnd));
            settingsMenu(false);
            click(bar,Action::Clock);
            settled(calendar);
            settingsMenu(true);
            settingsMenu(true); // 重复打开时复用同一个独立窗口。
            closeSettings();
            expect(!app.Animating());
        }
        app.Menu({0,0},&bar,static_cast<int>(bar.layout.buttons.size()-1));
        expect(popupLabels==std::vector<std::wstring>{L"打开日历",L"日期和时间设置"});
        popupLabels.clear();
        app.Menu({0,0},&app.control_,0);
        expect(popupLabels.empty());
        // 直接安放空的离屏下载面板，避免触发真实下载目录扫描。
        expect(app.Create(app.downloads_,L"Lume.PanelTest.Downloads",L""));
        app.Position(app.downloads_,app.model_.Downloads(app.model_.width/2),true);
        expect(IsWindowVisible(app.downloads_.hwnd));
        settingsMenu(true);
        closeSettings();
        popupLabels.clear();
        click(bar,Action::Windows);
        expect(popupLabels.empty() && app.settingsWindow_ && IsWindowVisible(app.settingsWindow_));
        const auto sameSettings=app.settingsWindow_;
        click(bar,Action::Windows);
        expect(app.settingsWindow_==sameSettings);
        closeSettings();
        app.Menu({0,0},&bar,0);
        expect(popupLabels==std::vector<std::wstring>{L"控制中心",L"设置…",L"退出微光并恢复系统桌面"});
        TrayItem item;
        item.id=42;
        item.icon=LoadIconW(nullptr,IDI_INFORMATION);
        item.tooltip=L"测试通知";
        item.canInvoke=true;
        item.exePath=L"模拟路径";
        app.model_.trayItems={item};
        app.model_.systemHidden=true;
        app.Position(bar,app.model_.MenuBar(),true);
        rejectedSettingsGestures();
        settingsMenu(false);
        auto menu=[&](Action action) {
            const auto& list=bar.layout.buttons;
            const auto it=std::ranges::find(list,action,&Button::action);
            expect(it!=list.end());
            popupLabels.clear();
            app.Menu({0,0},&bar,static_cast<int>(it-list.begin()));
        };
        menu(Action::Tray);
        expect(popupLabels.empty());
        auto gestures=[&](Surface& surface) {
            expect((GetClassLongPtrW(surface.hwnd,GCL_STYLE)&CS_DBLCLKS)!=0);
            auto it=std::ranges::find(surface.layout.buttons,Action::Tray,&Button::action);
            expect(it!=surface.layout.buttons.end());
            auto r=it->box.pixels(app.dpi_);
            auto at=MAKELPARAM((r.left+r.right)/2,(r.top+r.bottom)/2);
            auto left=app.trayClicks_,twice=app.trayDoubles_,right=app.trayContexts_;
            click(surface,Action::Tray);
            app.Dispatch(surface,WM_LBUTTONDBLCLK,MK_LBUTTON,at);
            app.Dispatch(surface,WM_LBUTTONUP,0,at);
            expect(app.trayClicks_==left+1 && app.trayDoubles_==twice+1);
            click(surface,Action::Tray);
            auto& id=app.model_.trayItems[it->index].id;
            const auto saved=id;
            ++id;
            app.Dispatch(surface,WM_LBUTTONDBLCLK,MK_LBUTTON,at);
            app.Dispatch(surface,WM_LBUTTONUP,0,at);
            expect(app.trayClicks_==left+2 && app.trayDoubles_==twice+1);
            id=saved;
            app.Dispatch(surface,WM_RBUTTONDOWN,MK_RBUTTON,at);
            app.Dispatch(surface,WM_CANCELMODE,0,0);
            app.Dispatch(surface,WM_RBUTTONUP,0,at);
            expect(app.trayContexts_==right && !app.shell_.Peeking());
            app.Dispatch(surface,WM_RBUTTONDOWN,MK_RBUTTON,at);
            ++id;
            app.Dispatch(surface,WM_RBUTTONUP,0,at);
            id=saved;
            expect(app.trayContexts_==right && popupLabels.empty() && !app.shell_.Peeking());
            app.Dispatch(surface,WM_RBUTTONDOWN,MK_RBUTTON,at);
            app.Dispatch(surface,WM_RBUTTONUP,0,at);
            expect(app.trayContexts_==right+1 && popupLabels.empty() && !app.shell_.Peeking());
            app.Dispatch(app.board_,trayChanged,1,static_cast<LPARAM>(TrayGesture::Context));
            expect(!app.shell_.Peeking());
        };
        gestures(bar);
        expect(std::ranges::none_of(bar.layout.buttons,[](const Button& b){return b.action==Action::TrayMore;}));
        app.model_.trayItems.assign(12,item);
        app.model_.width=421;
        app.Position(bar,app.model_.MenuBar(),true);
        click(bar,Action::TrayMore);
        auto& extra=app.trayPanel_;
        expect(IsWindowVisible(extra.hwnd) && extra.layout.buttons.size()==4);
        app.UpdateBattery({58});
        expect(extra.layout.count==bar.layout.maxOffset && extra.layout.count==8 && IsWindowVisible(extra.hwnd));
        app.UpdateBattery({});
        expect(extra.layout.count==4 && IsWindowVisible(extra.hwnd));
        settingsMenu(true);
        closeSettings();
        click(bar,Action::TrayMore);
        expect(IsWindowVisible(extra.hwnd));
        gestures(extra);
        expect(!IsWindowVisible(extra.hwnd));
        click(bar,Action::TrayMore);
        UpdateWindow(extra.hwnd);
        const auto resources=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
        for (int i=0;i<9;++i) {
            app.Dispatch(extra,WM_KEYDOWN,VK_ESCAPE,0);
            expect(!IsWindowVisible(extra.hwnd));
            click(bar,Action::TrayMore);
            expect(extra.layout.buttons.size()==4 && IsWindowVisible(extra.hwnd));
            UpdateWindow(extra.hwnd);
        }
        app.TrayPanel(false);
        expect(GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)<=resources+1);
        app.model_.width=960;
        app.Position(bar,app.model_.MenuBar(),true);
        expect(std::ranges::count(bar.layout.buttons,Action::Tray,&Button::action)==12 && !bar.layout.maxOffset);
        popupLabels.clear();
        app.control_.layout=app.model_.Control();
        const auto& controls=app.control_.layout.buttons;
        const auto system=std::ranges::find(controls,Action::SystemBar,&Button::action);
        expect(system!=controls.end());
        app.Menu({0,0},&app.control_,static_cast<int>(system-controls.begin()));
        expect(popupLabels==std::vector<std::wstring>{
            L"刷新后台图标",L"临时显示系统托盘",L"系统托盘设置"});
        app.model_.stageDisplays={{nullptr,31,L"主屏"},{nullptr,42,L"屏幕 2"}};
        app.model_.stageMode=true;
        settingsMenu(true);
        closeSettings();
        app.control_.layout=app.model_.Control();
        click(app.control_,Action::StageDisplays);
        expect(popupLabels==std::vector<std::wstring>{L"全屏时保留台前调度",L"主屏",L"屏幕 2"});
        expect(app.model_.stageMode && !app.dirty_);
        settingsInteraction();
        zoneMenu();
        dockMenu();
    }
};
}

#include "AgentInteraction.h"

int wmain(int argc,wchar_t** argv) {
    if (argc>=2 && std::wstring_view(argv[1]).starts_with(L"--agent-"))
        return lume::test::AgentClient::child();
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ImmDisableIME(GetCurrentThreadId());
    if (FAILED(OleInitialize(nullptr))) return 2;
    ULONG_PTR token{};
    Gdiplus::GdiplusStartupInput gdi;
    if (Gdiplus::GdiplusStartup(&token,&gdi,nullptr)!=Gdiplus::Ok) return 3;
    int code=0;
    try {
        if (argc==2 && std::wstring_view(argv[1])==L"--test-agent") lume::PanelTest(96).agentInteraction();
        else {
            for (int dpi:{96,120,144,192}) lume::PanelTest(dpi).run();
            std::puts("已核验 4 档缩放下的电池与时间局部更新、独立设置、程序坞右键常驻与取消、托盘手势、日期导航、过渡及面板互斥。");
        }
    } catch (const std::exception& err) {std::fprintf(stderr,"%s\n",err.what());code=1;}
    Gdiplus::GdiplusShutdown(token);
    OleUninitialize();
    return code;
}
