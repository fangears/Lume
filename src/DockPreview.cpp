#include "DockPreview.h"
#include <algorithm>
#include <cmath>

namespace lume {
LRESULT CALLBACK DockPreview::Procedure(HWND h,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_NCCREATE) {
        const auto create=reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto self=reinterpret_cast<DockPreview*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if (msg==WM_NCHITTEST) return HTTRANSPARENT;
    if (msg==WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg==WM_ERASEBKGND) return 1;
    if (msg==WM_PAINT && self) {
        PAINTSTRUCT paint{};
        const auto dc=BeginPaint(h,&paint);
        SetDCBrushColor(dc,self->dark_?RGB(37,38,42):RGB(250,250,252));
        FillRect(dc,&paint.rcPaint,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,self->dark_?RGB(249,249,250):RGB(32,34,39));
        auto old=SelectObject(dc,self->font_);
        auto text=self->caption_;
        DrawTextW(dc,self->title_.c_str(),-1,&text,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
        SelectObject(dc,old);
        EndPaint(h,&paint);
        return 0;
    }
    return DefWindowProcW(h,msg,w,l);
}

bool DockPreview::Show(HWND owner,const WindowItem& item,POINT anchor,RECT work,int dpi,bool dark,FontCache& fonts) {
    Hide();
    DWORD pid{};
    if (!owner || !item.handle || !item.isMinimized || item.stageParked || !item.processId ||
        !GetWindowThreadProcessId(item.handle,&pid) || item.processId!=pid ||
        !IsIconic(item.handle) || !IsWindowVisible(item.handle) || dpi<=0) return false;
    const auto px=[dpi](int n){return MulDiv(n,dpi,96);};
    const int gap=px(8),head=px(32);
    const int maxW=std::min<int>(px(254),work.right-work.left-gap*4);
    const int maxH=std::min<int>(px(156),anchor.y-work.top-head-gap*3);
    if (maxW<px(144) || maxH<px(72)) return false;
    WNDCLASSW wc{};
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpfnWndProc=Procedure;
    wc.lpszClassName=L"Lume.Dock.Preview";
    wc.style=CS_DROPSHADOW;
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    host_=CreateWindowExW(WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TRANSPARENT,
        wc.lpszClassName,L"",WS_POPUP,0,0,1,1,owner,nullptr,wc.hInstance,this);
    if (!host_) return false;
    auto fallback=[&] {Hide();return false;};
    SIZE size{};
    if (FAILED(DwmRegisterThumbnail(host_,item.handle,&thumbnail_)) || !thumbnail_ ||
        FAILED(DwmQueryThumbnailSourceSize(thumbnail_,&size)) || size.cx<=0 || size.cy<=0)
        return fallback();
    const double ratio=std::min({1.,double(maxW)/size.cx,double(maxH)/size.cy});
    const int width=int(std::lround(size.cx*ratio)),height=int(std::lround(size.cy*ratio));
    if (width<1 || height<1) return fallback();
    const int w=std::max(width,px(144))+2*gap,h=height+head+gap;
    const int x=std::clamp<int>(anchor.x-w/2,work.left+gap,work.right-w-gap);
    const int y=anchor.y-gap-h;
    const int radius=px(22);
    auto region=CreateRoundRectRgn(0,0,w+1,h+1,radius,radius);
    if (region && !SetWindowRgn(host_,region,FALSE)) DeleteObject(region);
    dark_=dark;
    caption_={gap,0,w-gap,head};
    title_=item.title.empty()?item.appName:item.title;
    font_=fonts.Get(px(13),false,false,false);
    if (!SetWindowPos(host_,HWND_TOPMOST,x,y,w,h,SWP_NOACTIVATE|SWP_NOOWNERZORDER)) return fallback();
    DWM_THUMBNAIL_PROPERTIES p{};
    p.dwFlags=DWM_TNP_VISIBLE|DWM_TNP_RECTDESTINATION;
    p.rcDestination={(w-width)/2,head,(w-width)/2+width,head+height};
    p.fVisible=TRUE;
    if (FAILED(DwmUpdateThumbnailProperties(thumbnail_,&p)) ||
        !GetWindowThreadProcessId(item.handle,&pid) || item.processId!=pid || !IsIconic(item.handle))
        return fallback();
    ShowWindow(host_,SW_SHOWNOACTIVATE);
    if (!IsWindowVisible(host_)) return fallback();
    UpdateWindow(host_);
    return true;
}

void DockPreview::Hide() {
    if (thumbnail_) DwmUnregisterThumbnail(thumbnail_);
    thumbnail_=nullptr;
    if (host_) DestroyWindow(host_);
    host_=nullptr;
    title_.clear();
}
} // namespace lume
