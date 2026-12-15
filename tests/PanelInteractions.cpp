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

namespace lume {
namespace {
std::vector<std::wstring> popupLabels;
int popupImages{};
BOOL IgnoreFocus(HWND){return TRUE;}
UINT InspectMenu(HMENU root,UINT,int,int,int,HWND,const RECT*) {
    popupLabels.clear();
    popupImages=0;
    for (int i=0;i<GetMenuItemCount(root);++i) {
        wchar_t label[256]{};
        if (GetMenuStringW(root,i,label,256,MF_BYPOSITION)) popupLabels.emplace_back(label);
        MENUITEMINFOW row{sizeof(row)};
        row.fMask=MIIM_BITMAP;
        BITMAP bits{};
        if (GetMenuItemInfoW(root,i,TRUE,&row) && row.hbmpItem &&
            GetObjectW(row.hbmpItem,sizeof(bits),&bits) && bits.bmWidth>=16 && bits.bmWidth==bits.bmHeight)
            ++popupImages;
    }
    return 0;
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
            expect(!app.Animating());
        }
        app.Menu({0,0},&bar,static_cast<int>(bar.layout.buttons.size()-1));
        expect(popupLabels==std::vector<std::wstring>{L"打开日历",L"日期和时间设置"});
        popupLabels.clear();
        app.Menu({0,0},&bar,-1);
        expect(popupLabels.empty());
        app.Menu({0,0},&app.control_,0);
        expect(popupLabels.empty());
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
        app.control_.layout=app.model_.Control();
        click(app.control_,Action::StageDisplays);
        expect(popupLabels==std::vector<std::wstring>{L"全屏时保留台前调度",L"主屏",L"屏幕 2"});
        expect(app.model_.stageMode);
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
        std::puts("已核验 4 档缩放下的顶栏、控制中心、日期导航、菜单内容、过渡及面板互斥。");
    } catch (const std::exception& err) {std::fprintf(stderr,"%s\n",err.what());code=1;}
    Gdiplus::GdiplusShutdown(token);
    OleUninitialize();
    return code;
}
