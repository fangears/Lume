#include "App.h"
#include <algorithm>
#include <dwmapi.h>
#include <windowsx.h>

namespace lume {
namespace {
constexpr wchar_t className[]=L"Lume.Settings";
constexpr DWORD style=WS_OVERLAPPEDWINDOW,exStyle=WS_EX_APPWINDOW;

SIZE outerSize(int w,int h,UINT dpi) {
    RECT r{0,0,MulDiv(w,dpi,96),MulDiv(h,dpi,96)};
    AdjustWindowRectExForDpi(&r,style,FALSE,exStyle,dpi);
    return {r.right-r.left,r.bottom-r.top};
}
int scaleOf(HWND window) {
    const auto scale=GetDpiForWindow(window);
    return scale?static_cast<int>(scale):96;
}
void titleTheme(HWND window,bool dark) {
    const BOOL mode=dark;
    const COLORREF color=dark?RGB(31,32,36):RGB(246,246,248);
    DwmSetWindowAttribute(window,DWMWA_USE_IMMERSIVE_DARK_MODE,&mode,sizeof(mode));
    DwmSetWindowAttribute(window,DWMWA_CAPTION_COLOR,&color,sizeof(color));
}
}

void App::OpenSettings(std::optional<SettingsView::Page> page) {
    if (closing_ || drag_.source) return;
    TrayPanel(false);
    Calendar(false);
    StackDownloads(false);
    Control(false);
    if (active_) Board(false);
    if (settingsWindow_) {
        windows_.EnsureCurrentDesktop(settingsWindow_,space_);
    } else {
        WNDCLASSW wc{};
        wc.hInstance=instance_;
        wc.hIcon=logo_;
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        wc.lpfnWndProc=SettingsProcedure;
        wc.lpszClassName=className;
        if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        const auto desired=outerSize(824,610,dpi_);
        const auto pad=MulDiv(16,dpi_,96);
        const int w=std::min<LONG>(desired.cx,std::max<LONG>(1,work_.right-work_.left-2*pad));
        const int h=std::min<LONG>(desired.cy,std::max<LONG>(1,work_.bottom-work_.top-2*pad));
        const int x=work_.left+(work_.right-work_.left-w)/2;
        const int y=work_.top+(work_.bottom-work_.top-h)/2;
        preferences_=std::make_unique<SettingsView>();
        if (!CreateWindowExW(exStyle,className,L"微光设置",style,x,y,w,h,nullptr,nullptr,instance_,this)) {
            preferences_.reset();
            return;
        }
        titleTheme(settingsWindow_,palette_.dark);
    }
    if (page) {
        preferences_->Navigate(*page);
        preferences_->keyboard=false;
    }
    if (IsIconic(settingsWindow_)) ShowWindow(settingsWindow_,SW_RESTORE);
    RefreshSettings();
    // 静默启动时，首次 ShowWindow 的显示状态可能受启动参数控制。
    // 用户主动打开设置时与其他面板一样明确显示窗口，保留已调整的尺寸和位置。
    SetWindowPos(settingsWindow_,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW|SWP_NOACTIVATE);
#ifndef LUME_PANEL_TEST
    SetForegroundWindow(settingsWindow_);
#endif
}

// 所有入口直接读写同一份模型。关闭设置时不保留布局或绘制缓冲。
void App::RefreshSettings() {
    if (!settingsWindow_ || !preferences_ || IsIconic(settingsWindow_)) return;
    auto& v=*preferences_;
    if (v.dark!=palette_.dark) {
        v.dark=palette_.dark;
        titleTheme(settingsWindow_,v.dark);
    }
    const int dpi=scaleOf(settingsWindow_);
    RECT client{};
    GetClientRect(settingsWindow_,&client);
    v.Arrange(model_,MulDiv(client.right,96,dpi),MulDiv(client.bottom,96,dpi));
    InvalidateRect(settingsWindow_,nullptr,FALSE);
}

void App::ApplySetting(SettingsView::Row row) {
    if (!row.enabled || !preferences_ || closing_ || drag_.source || menuOpen_) return;
    using Opt=SettingsView::Option;
    auto& v=*preferences_;
    auto& m=model_;
    switch (row.option) {
    case Opt::Navigate:
        v.Navigate(static_cast<SettingsView::Page>(row.index));
        RefreshSettings();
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
    case Opt::Magnify:
        m.dockMagnify=!m.dockMagnify;
        dock_.motion.Clear();
        if (IsWindowVisible(dock_.hwnd)) PlaceDock(dock_,m.Dock(),true);
        break;
    case Opt::SystemBar: Fire(bar_,{{},Action::SystemBar});return;
    case Opt::Stage: Fire(bar_,{{},Action::Stage});return;
    case Opt::Position: SetStageSide(row.index,row.side);return;
    case Opt::Reserve: ToggleReserve(row.index);return;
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
    case Opt::Counts: m.zoneCounts=!m.zoneCounts;Changed();return;
    case Opt::Manage: DestroyWindow(settingsWindow_);Board(true);return;
    case Opt::NewZone: ZoneName();return;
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
    case WM_CLOSE: DestroyWindow(h);return 0;
    case WM_GETMINMAXINFO: {
        const auto size=outerSize(480,370,scaleOf(h));
        reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize={size.cx,size.cy};
        return 0;
    }
    case WM_SIZE:
        if (w!=SIZE_MINIMIZED) RefreshSettings();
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
            v.Draw(old?buffer:dc,dpi,model_,logo_,fonts_,palette_,railKey_);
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
    case WM_KEYDOWN:
        switch (w) {
        case VK_ESCAPE: DestroyWindow(h);return 0;
        case VK_TAB: v.Focus(v.focus+((GetKeyState(VK_SHIFT)&0x8000)?-1:1));break;
        case VK_UP: v.Focus(v.focus-1);break;
        case VK_DOWN: v.Focus(v.focus+1);break;
        case VK_LEFT:case VK_RIGHT: {
            using Opt=SettingsView::Option;
            const auto option=v.focus>=0?v.rows[v.focus].option:Opt::Navigate;
            if (option==Opt::Position || option==Opt::Appearance) {
                const auto next=v.focus+(w==VK_RIGHT?1:-1);
                if (next>=0 && next<int(v.rows.size()) && v.rows[next].option==option &&
                    (option==Opt::Appearance || v.rows[next].index==v.rows[v.focus].index) && v.Focus(next))
                    ApplySetting(v.rows[next]);
            } else v.Focus(w==VK_LEFT?static_cast<int>(v.page):3);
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
