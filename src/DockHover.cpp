#include "DockPreview.h"
#include <algorithm>
#include <windowsx.h>

namespace lume {
namespace {
constexpr int previous=-2,next=-3;
bool validSource(WindowIdentity id) {
    DWORD affinity{};
    return id.Live() && IsWindowVisible(id.handle) &&
           (!GetWindowDisplayAffinity(id.handle,&affinity) || affinity==WDA_NONE);
}
RECT fitPicture(RECT area,int width,int height) {
    if (width<1 || height<1) return area;
    const int w=area.right-area.left,h=area.bottom-area.top;
    const auto scale=std::min(double(w)/width,double(h)/height);
    const int x=std::max(1,int(width*scale+.5)),y=std::max(1,int(height*scale+.5));
    area.left+=(w-x)/2;
    area.top+=(h-y)/2;
    area.right=area.left+x;
    area.bottom=area.top+y;
    return area;
}
}

bool DockPreview::Show(HWND owner,const WindowItem& item,POINT anchor,RECT work,int dpi,bool dark,FontCache& fonts) {
    Hide();
    if (!owner || dpi<=0 || !validSource(item.Identity())) return false;
    WNDCLASSW wc{};
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpfnWndProc=Procedure;
    wc.lpszClassName=L"Lume.Dock.Preview";
    wc.style=CS_DROPSHADOW;
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    owner_=owner;
    host_=CreateWindowExW(WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,
        wc.lpszClassName,L"",WS_POPUP,0,0,1,1,owner,nullptr,wc.hInstance,this);
    if (!host_) return false;
    if (++token_==0) ++token_;
    source_=item.Identity();
    dpi_=dpi;
    anchor_=anchor;
    work_=work;
    dark_=dark;
    font_=fonts.Get(Px(13),false,false,false);
    wchar_t text[512]{};
    tabs_.push_back({{},GetWindowTextW(item.handle,text,512)>0?text:
        item.title.empty()?item.appName:item.title,true});
    if (FAILED(DwmRegisterThumbnail(host_,item.handle,&thumbnail_)) || !thumbnail_ ||
        FAILED(DwmQueryThumbnailSourceSize(thumbnail_,&sourceSize_)) || sourceSize_.cx<2 || sourceSize_.cy<2 ||
        !Arrange(true) || !validSource(source_)) {Hide();return false;}
    ShowWindow(host_,SW_SHOWNOACTIVATE);
    UpdateWindow(host_);
    if (IsWindowVisible(host_)) return true;
    Hide();
    return false;
}

void DockPreview::SetTabs(UINT_PTR token,tabs::List list) {
    if (!host_ || !token || token!=token_ || list.window!=source_ || list.items.empty() ||
        pending_>=0 || pressed_!=-1 || !validSource(source_)) return;
    tabs_=std::move(list.items);
    if (!Arrange(true)) Hide();
}

bool DockPreview::Arrange(bool locate) {
    visible_.clear();
    hot_=pressed_=-1;
    const int count=int(tabs_.size());
    const int margin=Px(7),gap=Px(5),header=Px(31);
    const int room=work_.right-work_.left-4*margin;
    if (room<Px(120) || count<=0) return false;
    const int wide=std::min(room,Px(count>1?226:276));
    perPage_=std::clamp((room+gap)/(wide+gap),1,std::min(count,6));
    const bool pages=perPage_<count;
    const int footer=pages?Px(33):0;
    const int high=std::min<int>(Px(count>1?134:160),anchor_.y-work_.top-4*margin-header-footer);
    if (high<Px(48)) return false;
    if (locate) {
        const auto active=std::ranges::find(tabs_,true,&tabs::Tab::selected);
        page_=active==tabs_.end()?0:int(active-tabs_.begin())/perPage_;
    }
    const int start=page_*perPage_,shown=std::min(count-start,perPage_);
    const int w=perPage_*(wide+gap)-gap+margin*2,h=high+header+margin*3+footer;
    const int x=std::clamp<int>(anchor_.x-w/2,work_.left+margin,work_.right-w-margin);
    const int y=anchor_.y-margin-h;
    const int indent=(perPage_-shown)*(wide+gap)/2;
    RECT live{};
    for (int i=0;i<shown;++i) {
        const int left=indent+margin+i*(wide+gap),right=left+wide;
        const RECT picture{left+margin,margin+header,right-margin,margin+header+high};
        visible_.push_back({{left,margin,right,picture.bottom+margin},picture,
                            {left+margin,margin,right-margin,margin+header},start+i});
        if (tabs_[start+i].selected) live=fitPicture(picture,sourceSize_.cx,sourceSize_.cy);
    }
    back_=forward_={};
    if (pages) {
        back_={margin,h-footer-margin,w/3,h-margin};
        forward_={w-w/3,h-footer-margin,w-margin,h-margin};
    }
    bounds_={x,y,x+w,y+h};
    if (!host_) return true;
    const int radius=Px(24);
    auto region=CreateRoundRectRgn(0,0,w+1,h+1,radius,radius);
    if (region && !SetWindowRgn(host_,region,FALSE)) DeleteObject(region);
    if (!SetWindowPos(host_,HWND_TOPMOST,x,y,w,h,SWP_NOACTIVATE|SWP_NOOWNERZORDER)) return false;
    DWM_THUMBNAIL_PROPERTIES p{};
    p.dwFlags=DWM_TNP_VISIBLE;
    if (!IsRectEmpty(&live)) {
        p.dwFlags|=DWM_TNP_RECTDESTINATION;
        p.rcDestination=live;
        p.fVisible=TRUE;
    }
    InvalidateRect(host_,nullptr,FALSE);
    return SUCCEEDED(DwmUpdateThumbnailProperties(thumbnail_,&p));
}

void DockPreview::Paint(HWND window) {
    PAINTSTRUCT ps{};
    const auto target=BeginPaint(window,&ps);
    RECT all{};
    GetClientRect(window,&all);
    const auto back=CreateCompatibleDC(target);
    const auto buffer=back?CreateCompatibleBitmap(target,all.right,all.bottom):nullptr;
    const auto oldBitmap=buffer?SelectObject(back,buffer):nullptr;
    const auto dc=oldBitmap?back:target;
    Draw(dc,all);
    if (oldBitmap) {
        BitBlt(target,0,0,all.right,all.bottom,dc,0,0,SRCCOPY);
        SelectObject(back,oldBitmap);
    }
    if (buffer) DeleteObject(buffer);
    if (back) DeleteDC(back);
    EndPaint(window,&ps);
}

void DockPreview::Draw(HDC dc,RECT all) const {
    const COLORREF base=dark_?RGB(35,36,40):RGB(247,248,251);
    const COLORREF ink=dark_?RGB(246,247,249):RGB(28,32,39);
    const COLORREF focus=dark_?RGB(62,79,104):RGB(215,232,254);
    const COLORREF accent=dark_?RGB(151,203,255):RGB(16,98,198);
    const COLORREF quiet=dark_?RGB(54,56,62):RGB(231,234,240);
    const auto brush=SelectObject(dc,GetStockObject(DC_BRUSH));
    const auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
    const auto font=SelectObject(dc,font_);
    SetBkMode(dc,TRANSPARENT);
    auto fill=[&](RECT r,COLORREF c,int d) {
        SetDCBrushColor(dc,c);
        RoundRect(dc,r.left,r.top,r.right,r.bottom,Px(d),Px(d));
    };
    auto text=[&](const std::wstring& s,RECT r,COLORREF c,UINT flags=DT_CENTER|DT_VCENTER|DT_SINGLELINE) {
        SetTextColor(dc,c);
        DrawTextW(dc,s.c_str(),-1,&r,flags|DT_END_ELLIPSIS|DT_NOPREFIX);
    };
    SetDCBrushColor(dc,base);
    FillRect(dc,&all,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    for (const auto& slot:visible_) {
        const auto& tab=tabs_[slot.index];
        if (tab.selected || hot_==slot.index)
            fill(slot.area,hot_==slot.index?focus:quiet,16);
        const auto label=slot.label;
        if (tab.selected || tab.image) {
            auto r=label;
            if (tab.selected && tabs_.size()>1) {
                const auto y=(label.top+label.bottom)/2;
                fill({label.left,y-Px(3),label.left+Px(7),y+Px(4)},accent,7);
                r.left+=Px(13);
            }
            text(tab.title,r,ink,DT_VCENTER|DT_SINGLELINE|DT_LEFT);
            if ((!tab.selected || !host_) && tab.image) {
                const auto& img=*tab.image;
                const auto dest=fitPicture(slot.picture,img.width,img.height);
                BITMAPINFO info{};
                info.bmiHeader={sizeof(BITMAPINFOHEADER),img.width,-img.height,1,32,BI_RGB};
                SetStretchBltMode(dc,HALFTONE);
                SetBrushOrgEx(dc,0,0,nullptr);
                StretchDIBits(dc,dest.left,dest.top,dest.right-dest.left,dest.bottom-dest.top,
                    0,0,img.width,img.height,img.pixels.data(),&info,DIB_RGB_COLORS,SRCCOPY);
            }
        } else {
            if (hot_!=slot.index) fill(slot.area,quiet,16);
            text(L"标签页 "+std::to_wstring(slot.index+1),label,accent,DT_VCENTER|DT_SINGLELINE|DT_LEFT);
            auto r=slot.picture;
            InflateRect(&r,-Px(6),0);
            r.top+=std::max(0L,(r.bottom-r.top-Px(42))/2);
            r.bottom=std::min(r.bottom,r.top+Px(60));
            text(tab.title,r,ink,DT_WORDBREAK|DT_CENTER|DT_EDITCONTROL);
        }
    }
    if (int(tabs_.size())>perPage_) {
        const int pages=(int(tabs_.size())+perPage_-1)/perPage_;
        if (hot_==previous || hot_==next) fill(hot_==previous?back_:forward_,focus,14);
        text(L"‹  上一页",back_,page_?ink:RGB(133,138,145));
        text(L"下一页  ›",forward_,page_+1<pages?ink:RGB(133,138,145));
        text(std::to_wstring(page_+1)+L" / "+std::to_wstring(pages),
             {back_.right,back_.top,forward_.left,back_.bottom},ink);
    }
    SelectObject(dc,font);
    SelectObject(dc,pen);
    SelectObject(dc,brush);
}

int DockPreview::Hit(POINT p) const {
    if (page_>0 && PtInRect(&back_,p)) return previous;
    if ((page_+1)*perPage_<int(tabs_.size()) && PtInRect(&forward_,p)) return next;
    for (const auto& slot:visible_) if (PtInRect(&slot.area,p)) return slot.index;
    return -1;
}
bool DockPreview::Scroll(int delta) {
    if (!host_ || int(tabs_.size())<=perPage_) return false;
    wheel_+=delta;
    const int step=wheel_/WHEEL_DELTA;
    wheel_%=WHEEL_DELTA;
    if (step) {
        page_=std::clamp(page_+step,0,(int(tabs_.size())-1)/perPage_);
        if (!Arrange(false)) Hide();
    }
    return true;
}
bool DockPreview::Contains(POINT screen) const {
    RECT r{};
    return host_ && IsWindowVisible(host_) && GetWindowRect(host_,&r) && PtInRect(&r,screen);
}
bool DockPreview::Pick(UINT_PTR token,WindowIdentity& window,tabs::Key& key) {
    if (!host_ || !token || token!=token_ || size_t(pending_)>=tabs_.size()) return false;
    window=source_;
    key=tabs_[pending_].key;
    Hide();
    return validSource(window);
}
void DockPreview::Hide() {
    if (thumbnail_) DwmUnregisterThumbnail(thumbnail_);
    thumbnail_=nullptr;
    if (host_ && IsWindow(host_)) DestroyWindow(host_);
    host_=owner_=nullptr;
    source_={};
    tabs_.clear();
    visible_.clear();
    pressed_=hot_=pending_=-1;
    wheel_=page_=0;
}

LRESULT CALLBACK DockPreview::Procedure(HWND h,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_NCCREATE) {
        const auto create=reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto self=reinterpret_cast<DockPreview*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if (!self) return DefWindowProcW(h,msg,w,l);
    const POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    switch (msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: self->Paint(h);return 0;
    case WM_MOUSEMOVE: {
        const auto hot=self->Hit(point);
        if (self->hot_!=hot) {
            self->hot_=hot;
            InvalidateRect(h,nullptr,FALSE);
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,h,0};
            TrackMouseEvent(&track);
        }
        SetCursor(LoadCursorW(nullptr,hot==-1?IDC_ARROW:IDC_HAND));
        return 0;
    }
    case WM_MOUSELEAVE:
        self->hot_=self->pressed_=-1;
        InvalidateRect(h,nullptr,FALSE);
        return 0;
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
        self->Scroll((msg==WM_MOUSEWHEEL?-1:1)*GET_WHEEL_DELTA_WPARAM(w));
        return 0;
    case WM_LBUTTONDOWN: self->pressed_=self->Hit(point);return 0;
    case WM_LBUTTONUP: {
        const int target=self->Hit(point);
        const int pressed=self->pressed_;
        self->pressed_=-1;
        if (target==-1 || target!=pressed) return 0;
        if (target==previous || target==next) self->Scroll(target==previous?-WHEEL_DELTA:WHEEL_DELTA);
        else if (PostMessageW(self->owner_,previewPicked,self->token_,0)) self->pending_=target;
        return 0;
    }
    case WM_CANCELMODE: case WM_CAPTURECHANGED: self->pressed_=-1;break;
    case WM_NCDESTROY: SetWindowLongPtrW(h,GWLP_USERDATA,0);break;
    }
    return DefWindowProcW(h,msg,w,l);
}
} // namespace lume
