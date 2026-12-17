#include "DockPreview.h"
#include "DockGlass.h"
#include <algorithm>
#include <cmath>

namespace lume {
namespace {
bool minimized(const WindowItem& item) {
    DWORD affinity{};
    return item.isMinimized && !item.stageParked && item.Identity().Live() &&
        IsIconic(item.handle) && IsWindowVisible(item.handle) &&
        (!GetWindowDisplayAffinity(item.handle,&affinity) || affinity==WDA_NONE);
}
LRESULT CALLBACK tilesProcedure(HWND h,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_NCHITTEST) return HTTRANSPARENT;
    if (msg==WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg==WM_ERASEBKGND) return 1;
    return DefWindowProcW(h,msg,w,l);
}
HWND makeTiles(HWND owner,bool overlay=false) {
    WNDCLASSW wc{};
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpfnWndProc=tilesProcedure;
    wc.lpszClassName=overlay?L"Lume.Dock.Badges":L"Lume.Dock.Thumbnails";
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    const DWORD layer=overlay?WS_EX_LAYERED:WS_EX_NOREDIRECTIONBITMAP;
    return CreateWindowExW(layer|WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW,
        wc.lpszClassName,L"",WS_POPUP,0,0,1,1,owner,nullptr,wc.hInstance,nullptr);
}
}

struct DockThumbnails::BadgeLayer:private PixelSurface {
    bool Draw(HWND overlay,POINT origin,int dpi,DockArt& art,const std::vector<Card>& cards) {
        // 仅更新角标所在的小条带。透明像素露出原预览，应用图标保持自身轮廓。
        RECT band{};
        for (const auto& c:cards) {
            auto r=c.tile.badge.pixels(96);
            UnionRect(&band,&band,&r);
        }
        InflateRect(&band,MulDiv(3,dpi,96),MulDiv(3,dpi,96));
        if (!Buffer(band.right-band.left,band.bottom-band.top,dpi,{0,40})) return false;
        std::fill_n(canvas_,size_t(stride_)*h_,0u);
        for (const auto& c:cards) {
            const auto& b=c.tile.badge;
            Stamp(art.Get(Action::Switch,c.icon,dpi),{(b.x-band.left)*64,(b.y-band.top)*64,b.w*64},false);
        }
        return Submit(overlay,{origin.x+band.left,origin.y+band.top});
    }
};
DockThumbnails::DockThumbnails()=default;
DockThumbnails::~DockThumbnails() {Clear();}

DockThumbnails::Tile DockThumbnails::Fit(Box icon,SIZE source) {
    if (icon.w<2 || icon.h<2 || source.cx<2 || source.cy<2) return {};
    const double ratio=std::min(double(icon.w)/source.cx,double(icon.h)/source.cy);
    const int w=int(std::lround(source.cx*ratio)),h=int(std::lround(source.cy*ratio));
    if (w<2 || h<2) return {};
    const Box frame{icon.x+(icon.w-w)/2,icon.y+(icon.h-h)/2,w,h};
    const int badge=std::clamp(MulDiv(icon.h,13,60),1,std::min(w,h));
    return {frame,{frame.right()-badge,frame.bottom()-badge,badge,badge},
            std::max(1,std::min({icon.h/10,w/3,h/3}))};
}
DockThumbnails::Tile DockThumbnails::Find(HWND source) const {
    const auto it=std::ranges::find_if(cards_,[&](const auto& c){return c.source.handle==source;});
    return it==cards_.end()?Tile{}:it->tile;
}

bool DockThumbnails::Mask() {
    auto mask=CreateRectRgn(0,0,0,0);
    if (!mask) return false;
    for (const auto& card:cards_) {
        const auto& t=card.tile;
        const auto& b=t.frame;
        const auto piece=CreateRoundRectRgn(b.x,b.y,b.right()+1,b.bottom()+1,t.corner*2,t.corner*2);
        const bool ok=piece && CombineRgn(mask,mask,piece,RGN_OR)!=ERROR;
        if (piece) DeleteObject(piece);
        if (!ok) {DeleteObject(mask);return false;}
    }
    if (SetWindowRgn(host_,mask,FALSE)) return true;
    DeleteObject(mask);
    return false;
}

void DockThumbnails::Sync(HWND owner,POINT origin,int dpi,const Model& model,const Layout& layout,
                          PointerState pointer,DockArt& art) {
    if (owner_!=owner || (host_ && !IsWindow(host_)) || (overlay_ && !IsWindow(overlay_))) Clear();
    if (!owner || dpi<=0 || !model.showDock || model.minimized.empty()) {Clear();return;}
    const auto rect=layout.bounds.pixels(dpi);
    const Box bounds{origin.x,origin.y,rect.right-rect.left,rect.bottom-rect.top};
    bool changed=false;
    for (auto& card:cards_) card.used=false;
    for (size_t i=0;i<layout.buttons.size();++i) {
        const auto& b=layout.buttons[i];
        if (b.action!=Action::RestoreWindow || size_t(b.index)>=model.windows.size()) continue;
        const auto& item=model.windows[b.index];
        if (!minimized(item)) continue;
        if (!host_) {
            host_=makeTiles(owner);
            if (!host_) return;
            owner_=owner;
        }
        auto it=std::ranges::find_if(cards_,[&](const Card& c){
            return c.source==item.Identity();
        });
        if (it==cards_.end()) {
            Card card{item.Identity()};
            if (FAILED(DwmRegisterThumbnail(host_,item.handle,&card.thumb)) || !card.thumb) continue;
            ++registrations_;
            if (FAILED(DwmQueryThumbnailSourceSize(card.thumb,&card.size)) || !minimized(item)) {
                DwmUnregisterThumbnail(card.thumb);
                continue;
            }
            cards_.push_back(card);
            it=cards_.end()-1;
        }
        // 同一帧采用和程序坞相同的细分坐标，缩放时仅改变目标矩形。
        auto px=[dpi](int at,int fine) {return MulDiv(at*64+fine,dpi,96*64);};
        const int width=px(b.icon.w,b.fine.size),height=px(b.icon.h,0);
        const int dx=int(i)==pointer.pressed?width/24:0,dy=int(i)==pointer.pressed?height/24:0;
        const Box icon{px(layout.bounds.x+b.icon.x,b.fine.x)-rect.left+dx,
                       px(layout.bounds.y+b.icon.y,b.fine.y)-rect.top+dy*3/2,width-dx*2,height-dy*2};
        const auto tile=Fit(icon,it->size);
        if (!tile.frame.w) continue;
        if (tile!=it->tile) {
            DWM_THUMBNAIL_PROPERTIES p{};
            p.dwFlags=DWM_TNP_RECTDESTINATION|DWM_TNP_VISIBLE;
            p.rcDestination=tile.frame.pixels(96);
            p.fVisible=TRUE;
            if (FAILED(DwmUpdateThumbnailProperties(it->thumb,&p))) continue;
            it->tile=tile;
            changed=true;
        }
        if (it->icon!=item.icon) {it->icon=item.icon;changed=true;}
        it->used=true;
    }
    changed|=std::erase_if(cards_,[](const Card& card){
        if (card.used) return false;
        DwmUnregisterThumbnail(card.thumb);
        return true;
    })!=0;
    if (cards_.empty() || (changed && !Mask())) {Clear();return;}
    if (bounds!=bounds_) {
        if (!SetWindowPos(host_,nullptr,bounds.x,bounds.y,bounds.w,bounds.h,
                          SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOOWNERZORDER)) {Clear();return;}
        bounds_=bounds;
        changed=true;
    }
    if (!overlay_) overlay_=makeTiles(host_,true);
    if (!badges_) badges_=std::make_unique<BadgeLayer>();
    if (!overlay_ || (changed && !badges_->Draw(overlay_,origin,dpi,art,cards_))) {Clear();return;}
}
void DockThumbnails::Show() {
    if (!host_ || !IsWindowVisible(owner_)) return;
    if (!IsWindowVisible(host_)) ShowWindow(host_,SW_SHOWNOACTIVATE);
    if (!IsWindowVisible(overlay_)) ShowWindow(overlay_,SW_SHOWNOACTIVATE);
}
void DockThumbnails::Clear() {
    for (const auto& card:cards_) DwmUnregisterThumbnail(card.thumb);
    cards_.clear();
    if (overlay_ && IsWindow(overlay_)) DestroyWindow(overlay_);
    overlay_=nullptr;
    badges_.reset();
    if (host_ && IsWindow(host_)) DestroyWindow(host_);
    owner_=host_=nullptr;
    bounds_={};
}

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
    if (!owner || !minimized(item) || dpi<=0) return false;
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
    if (FAILED(DwmUpdateThumbnailProperties(thumbnail_,&p)) || !minimized(item))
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
