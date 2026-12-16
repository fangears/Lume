#pragma once
#include "DockGlass.h"
#include "Services/Dpi.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <algorithm>

namespace lume {

// 每次命名只在输入线程栈上保留一份视图。原生编辑框和按钮负责输入法、
// 焦点顺序、快捷键与辅助功能，窗口只负责排版和配色。
struct ZoneNameView final:private PixelSurface {
    static constexpr int edit=102,label=103,close=104,limit=36,height=218;
    HWND window{};
    HMONITOR monitor;
    bool dark,contrast{},customCorners{},renaming{};
    int dpi{96},width{384};
    FontCache fonts;

    ZoneNameView(HMONITOR screen,bool night):monitor(screen),dark(night) {}
    int px(int value) const {return MulDiv(value,dpi,96);}
    Box field() const {return {24,102,width-48,40};}
    Box counter() const {return {width-122,74,98,21};}
    Box dismiss() const {return {width-48,25,32,32};}
    static COLORREF rgb(DWORD c) {return RGB(c>>16,c>>8,c);}
    DWORD color(DWORD day,DWORD night,int system=COLOR_WINDOWTEXT) const {
        if (!contrast) return dark?night:day;
        const auto c=GetSysColor(system);
        return 0xff000000u|RGB(GetBValue(c),GetGValue(c),GetRValue(c));
    }
    DWORD surface() const {return color(0xfff6f6f8,0xff242529,COLOR_WINDOW);}
    DWORD paper() const {return color(0xffffffff,0xff34353a,COLOR_WINDOW);}
    DWORD ink() const {return color(0xff1b1c22,0xfff5f5f7);}
    DWORD muted() const {return color(0xff63666e,0xffb9bbc2);}
    DWORD accent() const {return color(0xff087aff,0xff409dff,COLOR_HIGHLIGHT);}

    void theme() {
        HIGHCONTRASTW hc{sizeof(hc)};
        contrast=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0) && (hc.dwFlags&HCF_HIGHCONTRASTON);
        const BOOL night=dark;
        DwmSetWindowAttribute(window,DWMWA_USE_IMMERSIVE_DARK_MODE,&night,sizeof(night));
        const auto border=rgb(color(0xffd2d4da,0xff51535a));
        DwmSetWindowAttribute(window,DWMWA_BORDER_COLOR,&border,sizeof(border));
        RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
    }
    void arrange(int scale,const RECT* suggested=nullptr) {
        MONITORINFO mi{sizeof(mi)};
        if (!GetMonitorInfoW(monitor,&mi)) SystemParametersInfoW(SPI_GETWORKAREA,0,&mi.rcWork,0);
        const auto& work=mi.rcWork;
        const int w=work.right-work.left,h=work.bottom-work.top;
        dpi=std::max(72,std::min({scale,MulDiv(h-12,96,height),MulDiv(w-12,96,272)}));
        width=std::clamp(MulDiv(w-12,96,dpi),272,384);
        const int cx=px(width),cy=px(height);
        const int x=suggested?suggested->left:work.left+(w-cx)/2;
        const int y=suggested?suggested->top:work.top+(h-cy)/2;
        SetWindowPos(window,nullptr,x,y,cx,cy,SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
        if (customCorners) {
            auto clip=CreateRoundRectRgn(0,0,cx+1,cy+1,px(26),px(26));
            if (clip && !SetWindowRgn(window,clip,FALSE)) DeleteObject(clip);
        }
        auto place=[&](int id,Box box,HFONT font) {
            const auto child=GetDlgItem(window,id);
            SendMessageW(child,WM_SETFONT,reinterpret_cast<WPARAM>(font),FALSE);
            const auto r=box.pixels(dpi);
            MoveWindow(child,r.left,r.top,r.right-r.left,r.bottom-r.top,FALSE);
        };
        const auto normal=fonts.Get(px(14),false,false,false);
        place(label,{24,75,120,21},fonts.Get(px(13),false,false,false));
        place(IDOK,{width-118,159,97,40},fonts.Get(px(14),true,false,false));
        place(IDCANCEL,{width-219,159,97,40},normal);
        place(close,dismiss(),normal);
        const auto input=GetDlgItem(window,edit);
        const auto font=fonts.Get(px(15),false,false,false);
        SendMessageW(input,WM_SETFONT,reinterpret_cast<WPARAM>(font),FALSE);
        SendMessageW(input,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,0);
        const auto dc=GetDC(input);
        auto old=SelectObject(dc,font);
        TEXTMETRICW tm{};
        GetTextMetricsW(dc,&tm);
        SelectObject(dc,old);
        ReleaseDC(input,dc);
        const auto r=field().pixels(dpi);
        MoveWindow(input,r.left+px(13),(r.top+r.bottom-tm.tmHeight)/2,
                   r.right-r.left-px(13)*2,tm.tmHeight+1,FALSE);
        RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);
    }
    void open(HWND dialog,bool rename) {
        window=dialog;
        renaming=rename;
        if (auto logo=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1)))
            SendMessageW(window,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(logo));
        if (rename) {
            SetWindowTextW(window,L"重命名分区");
            SetDlgItemTextW(window,IDOK,L"保存");
        }
        for (int id:{IDOK,IDCANCEL,close})
            SetWindowSubclass(GetDlgItem(dialog,id),buttonProc,0,reinterpret_cast<DWORD_PTR>(this));
        lume::dpi::Dialog(window,DDC_DISABLE_ALL,DDC_DISABLE_ALL);
        const DWM_WINDOW_CORNER_PREFERENCE round=DWMWCP_ROUND;
        customCorners=FAILED(DwmSetWindowAttribute(window,DWMWA_WINDOW_CORNER_PREFERENCE,&round,sizeof(round)));
        theme();
        UINT x=lume::dpi::Window(window),y=x;
        GetDpiForMonitor(monitor,MDT_EFFECTIVE_DPI,&x,&y);
        arrange(x);
    }
    struct Canvas {
        Gdiplus::Graphics g;
        Canvas(HDC dc,int dpi):g(dc) {
            g.ScaleTransform(dpi/96.f,dpi/96.f);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        }
        void round(Box b,int radius,DWORD start,DWORD end=0) {
            using namespace Gdiplus;
            const int d=radius*2;
            GraphicsPath path;
            path.AddArc(b.x,b.y,d,d,180,90);
            path.AddArc(b.right()-d,b.y,d,d,270,90);
            path.AddArc(b.right()-d,b.bottom()-d,d,d,0,90);
            path.AddArc(b.x,b.bottom()-d,d,d,90,90);
            path.CloseFigure();
            if (end) {
                LinearGradientBrush brush(Point(b.x,b.y-1),Point(b.x,b.bottom()+1),Color(start),Color(end));
                g.FillPath(&brush,&path);
            } else {
                SolidBrush brush{Color(start)};
                g.FillPath(&brush,&path);
            }
        }
        void stroke(int x,int y,int x2,int y2,DWORD c,float size) {
            Gdiplus::Pen pen(Gdiplus::Color(c),size);
            pen.SetLineCap(Gdiplus::LineCapRound,Gdiplus::LineCapRound,Gdiplus::DashCapRound);
            g.DrawLine(&pen,x,y,x2,y2);
        }
    };
    void text(HDC dc,Box box,LPCWSTR title,HFONT font,DWORD c,UINT align) {
        const auto old=SaveDC(dc);
        SetBkMode(dc,TRANSPARENT);
        SelectObject(dc,font);
        SetTextColor(dc,rgb(c));
        auto r=box.pixels(dpi);
        DrawTextW(dc,title,-1,&r,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|align);
        RestoreDC(dc,old);
    }
    void paint(HDC dc) {
        RECT r{};
        GetClientRect(window,&r);
        SetDCBrushColor(dc,rgb(surface()));
        FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        const bool focus=GetFocus()==GetDlgItem(window,edit);
        {
            Canvas c(dc,dpi);
            if (customCorners) {
                c.round({0,0,width,height},13,color(0xffc6c9d1,0xff55565c));
                c.round({1,1,width-2,height-2},12,surface());
            }
            c.round({24,23,40,40},11,0x19045b54);
            c.round({24,21,40,40},11,0xff27c6ab,0xff079878);
            for (const auto p:{POINT{33,30},POINT{46,30},POINT{33,43}})
                c.round({p.x,p.y,9,9},2,0xffffffff);
            if (renaming) {
                const Gdiplus::Point pen[]={{46,49},{51,44},{54,47},{49,52},{46,52}};
                Gdiplus::SolidBrush ink(Gdiplus::Color(0xffffffff));
                c.g.FillPolygon(&ink,pen,5);
                c.stroke(53,43,55,45,0xffffffff,1.8f);
            } else {
                c.stroke(46,47,54,47,0xffffffff,2.4f);
                c.stroke(50,43,50,51,0xffffffff,2.4f);
            }
            const auto b=field();
            if (focus && !contrast) c.round({b.x-3,b.y-3,b.w+6,b.h+6},13,dark?0x44419bff:0x35087aff);
            c.round(b,10,focus?accent():color(0xffcdd0d8,0xff53555c));
            c.round({b.x+1,b.y+1,b.w-2,b.h-2},9,paper());
        }
        wchar_t title[64]{},count[24]{};
        GetWindowTextW(window,title,64);
        text(dc,{77,20,width-136,40},title,fonts.Get(px(19),true,false,false),ink(),DT_LEFT);
        const auto n=GetWindowTextLengthW(GetDlgItem(window,edit));
        swprintf_s(count,L"%d / %d",n,limit);
        text(dc,counter(),count,fonts.Get(px(13),false,false,true),n==limit?accent():muted(),DT_RIGHT);
    }
    // 同一线程串行绘制，复用一份像素缓冲。每次只提交完整画面，按无效区域裁切。
    void render(HWND h,HDC target) {
        RECT r{};
        GetClientRect(h,&r);
        const auto dc=Buffer(r.right,r.bottom,dpi)?dc_:target;
        if (h==window) paint(dc);
        else button(h,dc);
        if (dc!=target) BitBlt(target,0,0,r.right,r.bottom,dc,0,0,SRCCOPY);
    }
    // 只接管按钮表面的绘制，保留原有按钮的默认命令、键盘、鼠标与辅助功能。
    static LRESULT CALLBACK buttonProc(HWND h,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
        auto& view=*reinterpret_cast<ZoneNameView*>(data);
        switch (msg) {
        case WM_ERASEBKGND:return TRUE;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            view.render(h,BeginPaint(h,&ps));
            EndPaint(h,&ps);
            return 0;
        }
        case WM_PRINTCLIENT:view.render(h,reinterpret_cast<HDC>(w));return 0;
        case WM_NCDESTROY:RemoveWindowSubclass(h,buttonProc,id);break;
        }
        return DefSubclassProc(h,msg,w,l);
    }
    void button(HWND h,HDC dc) {
        const auto id=GetDlgCtrlID(h);
        const auto state=SendMessageW(h,BM_GETSTATE,0,0);
        const bool down=state&BST_PUSHED,hot=state&BST_HOT;
        const bool focus=GetFocus()==h && !(SendMessageW(h,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS);
        const bool enabled=IsWindowEnabled(h)!=FALSE;
        RECT r{};
        GetClientRect(h,&r);
        SetDCBrushColor(dc,rgb(surface()));
        FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        DWORD fg=ink();
        {
            Canvas c(dc,dpi);
            if (id==close) {
                if (hot || down) c.round({2,2,28,28},14,color(0xffe2e4e9,0xff42434a,COLOR_BTNFACE));
                c.stroke(11,11,21,21,hot?ink():muted(),1.65f);
                c.stroke(21,11,11,21,hot?ink():muted(),1.65f);
                return;
            }
            if (focus) c.round({0,0,97,40},11,accent());
            c.round({2,2,93,36},9,surface());
            const Box b{3,3,91,34};
            if (!enabled) {
                c.round(b,8,color(0xffe4e6eb,0xff3b3c42,COLOR_BTNFACE));
                fg=color(0xff878a93,0xff999ba3,COLOR_GRAYTEXT);
            } else if (id==IDOK) {
                c.round(b,8,color(down?0xff0052b9:hot?0xff0063dc:0xff086ee5,
                                  down?0xff0356ba:hot?0xff0564d5:0xff0870e3,COLOR_HIGHLIGHT));
                fg=color(0xffffffff,0xffffffff,COLOR_HIGHLIGHTTEXT);
            } else {
                c.round(b,8,color(0xffdadce3,0xff555860,COLOR_BTNTEXT));
                c.round({4,4,89,32},7,color(down?0xffe2e5ea:hot?0xfff1f3f7:0xffffffff,
                                            down?0xff33343a:hot?0xff50525a:0xff404147,COLOR_BTNFACE));
                fg=color(ink(),ink(),COLOR_BTNTEXT);
            }
        }
        wchar_t caption[32]{};
        GetWindowTextW(h,caption,32);
        text(dc,{0,0,97,40},caption,reinterpret_cast<HFONT>(SendMessageW(h,WM_GETFONT,0,0)),fg,DT_CENTER);
    }
    INT_PTR handle(UINT msg,WPARAM w,LPARAM l) {
        auto result=[&](LRESULT value) {SetWindowLongPtrW(window,DWLP_MSGRESULT,value);return TRUE;};
        switch (msg) {
        case WM_NCCALCSIZE: return result(0);
        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            ScreenToClient(window,&pt);
            const auto x=MulDiv(pt.x,96,dpi),y=MulDiv(pt.y,96,dpi);
            return result(y<70 && !dismiss().contains(x,y)?HTCAPTION:HTCLIENT);
        }
        case WM_DPICHANGED: {
            auto rect=reinterpret_cast<RECT*>(l);
            monitor=MonitorFromRect(rect,MONITOR_DEFAULTTONEAREST);
            arrange(HIWORD(w),rect);
            return TRUE;
        }
        case WM_THEMECHANGED:case WM_SETTINGCHANGE:case WM_SYSCOLORCHANGE: {
            DockPalette p;
            p.ReadSettings();
            dark=p.dark;
            theme();
            break;
        }
        case WM_CTLCOLORSTATIC:case WM_CTLCOLOREDIT: {
            const bool input=msg==WM_CTLCOLOREDIT;
            const auto dc=reinterpret_cast<HDC>(w);
            SetTextColor(dc,rgb(input?ink():muted()));
            SetBkColor(dc,rgb(input?paper():surface()));
            SetDCBrushColor(dc,rgb(input?paper():surface()));
            return reinterpret_cast<INT_PTR>(GetStockObject(DC_BRUSH));
        }
        case WM_LBUTTONDOWN:
            if (field().contains(MulDiv(GET_X_LPARAM(l),96,dpi),MulDiv(GET_Y_LPARAM(l),96,dpi)))
                SetFocus(GetDlgItem(window,edit));
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(w)==edit && (HIWORD(w)==EN_SETFOCUS || HIWORD(w)==EN_KILLFOCUS))
                InvalidateRect(window,nullptr,FALSE);
            break;
        case WM_ERASEBKGND:return TRUE;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            render(window,BeginPaint(window,&ps));
            EndPaint(window,&ps);
            return TRUE;
        }
        case WM_PRINTCLIENT:render(window,reinterpret_cast<HDC>(w));return TRUE;
        }
        return FALSE;
    }
};
} // namespace lume
