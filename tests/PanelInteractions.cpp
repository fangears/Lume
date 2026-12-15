// 独立进程的离屏窗口。调用程序本身的点击、滚轮和键盘处理。
// 替换前台请求及菜单弹出，测试不会控制用户应用、改变系统设置或移动鼠标。
#include "src/App.h"
#include <objidl.h>
#include <gdiplus.h>
#include <shlobj.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>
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
UINT settingsCommand{};
BOOL IgnoreFocus(HWND){return TRUE;}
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
        if (i==0 && std::wstring_view(label)==L"设置…" && !row.hSubMenu && !(row.fState&MFS_DISABLED))
            settingsCommand=row.wID;
        BITMAP bits{};
        if (row.hbmpItem &&
            GetObjectW(row.hbmpItem,sizeof(bits),&bits) && bits.bmWidth>=16 && bits.bmWidth==bits.bmHeight)
            ++popupImages;
    }
    return selectSettings?settingsCommand:0;
}
void expect(bool yes,std::source_location line=std::source_location::current()) {
    if (!yes) throw std::runtime_error("面板交互测试失败，第 "+std::to_string(line.line())+" 行");
}
}
}
#define SetForegroundWindow IgnoreFocus
#define TrackPopupMenu InspectMenu
#include "src/Actions.cpp"
#undef SetForegroundWindow
#undef TrackPopupMenu

namespace lume {
struct PanelTest {
    App app;
    explicit PanelTest(int dpi) {
        auto& m=app.model_;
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
            expect(surface.appear.duration && r.top<=surface.resting.y);
            app.AdvancePanel(surface,surface.appear.began+65ms);
            RECT during{};
            GetWindowRect(surface.hwnd,&during);
            expect(during.top>=r.top && during.top<=surface.resting.y);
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
            expect(IsWindowVisible(panel.hwnd) && !IsWindowVisible(app.calendar_.hwnd) &&
                   !IsWindowVisible(app.downloads_.hwnd) && !IsWindowVisible(app.trayPanel_.hwnd));
            if (!wasOpen) settled(panel);
        } else expect((IsWindowVisible(panel.hwnd)!=FALSE)==wasOpen);
        popupLabels.clear();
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
        expect(!Tap::Recent(445,230,held,false,false,0));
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
            settingsMenu(true); // 再次选择设置，已打开的控制中心保持显示。
            click(panel,Action::Close);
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
        click(panel,Action::Close);
        click(bar,Action::Windows);
        expect(popupLabels==std::vector<std::wstring>{L"控制中心",L"退出微光并恢复系统桌面"});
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
        app.model_.width=373;
        app.Position(bar,app.model_.MenuBar(),true);
        click(bar,Action::TrayMore);
        auto& extra=app.trayPanel_;
        expect(IsWindowVisible(extra.hwnd) && extra.layout.buttons.size()==4);
        settingsMenu(true);
        click(panel,Action::Close);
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
        click(panel,Action::Close);
        app.control_.layout=app.model_.Control();
        click(app.control_,Action::StageDisplays);
        expect(popupLabels==std::vector<std::wstring>{L"全屏时保留台前调度",L"主屏",L"屏幕 2"});
        expect(app.model_.stageMode && !app.dirty_);
    }
};
}

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(OleInitialize(nullptr))) return 2;
    ULONG_PTR token{};
    Gdiplus::GdiplusStartupInput gdi;
    if (Gdiplus::GdiplusStartup(&token,&gdi,nullptr)!=Gdiplus::Ok) return 3;
    int code=0;
    try {
        for (int dpi:{96,120,144,192}) lume::PanelTest(dpi).run();
        std::puts("已核验 4 档缩放下的顶栏右键设置、托盘手势、日期导航、过渡及面板互斥。");
    } catch (const std::exception& err) {std::fprintf(stderr,"%s\n",err.what());code=1;}
    Gdiplus::GdiplusShutdown(token);
    OleUninitialize();
    return code;
}
