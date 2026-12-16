#include "StageView.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>

namespace lume {
namespace {
using namespace Gdiplus;

void roundRect(GraphicsPath& p,RECT r,float margin,float radius) {
    REAL x=r.left+margin,y=r.top+margin,w=r.right-r.left-2*margin,h=r.bottom-r.top-2*margin;
    if (w<=0 || h<=0) return;
    auto d=std::min({w,h,radius*2});
    p.AddArc(x,y,d,d,180,90);
    p.AddArc(x+w-d,y,d,d,270,90);
    p.AddArc(x+w-d,y+h-d,d,d,0,90);
    p.AddArc(x,y+h-d,d,d,90,90);
    p.CloseFigure();
}
RECT scaled(RECT r,SIZE src,bool right) {
    const auto w=r.right-r.left,h=r.bottom-r.top;
    if (src.cx<=0 || src.cy<=0) return r;
    // 狭长窗口也靠对应的屏幕边缘对齐，缩略图内容本身不镜像。
    const auto a=std::clamp(MulDiv(src.cx,h,src.cy),1,int(w));
    const auto b=std::clamp(MulDiv(src.cy,w,src.cx),1,int(h));
    r.top+=(h-b)/2;
    if (right) r.left=r.right-a;
    else r.right=r.left+a;
    r.bottom=r.top+b;
    return r;
}
void assignRegion(HWND hwnd,HRGN mask) {
    if (mask && !SetWindowRgn(hwnd,mask,FALSE)) DeleteObject(mask);
}
void include(HRGN mask,RECT r,int d) {
    auto region=CreateRoundRectRgn(r.left,r.top,r.right+1,r.bottom+1,d,d);
    if (region) {
        CombineRgn(mask,mask,region,RGN_OR);
        DeleteObject(region);
    }
}
} // namespace

StageView::~StageView() { Clear(); }
void StageView::Clear() {
    for (const auto& c:cards_) if (c.thumb) DwmUnregisterThumbnail(c.thumb);
    cards_.clear();
    flow_.duration=0;
    transfer_={};
    std::vector<Pixel>().swap(rows_);
    if (overlay_ && IsWindow(overlay_)) DestroyWindow(overlay_);
    overlay_=nullptr;
    host_=nullptr;
    visible_=false;
    skip_=-1;
    overlaySkip_=0;
    Reset();
}

void StageView::Build(HWND host,const Layout& l,const Model& m,int dpi,int newY,bool animate) {
    // 细条与卡片的长宽比不同。换形时释放上个缓冲，避免留下一整列空白像素。
    if (l.collapsed!=collapsed_) Clear();
    dpi_=dpi;
    skip_=-1;
    collapsed_=l.collapsed;
    right_=l.rightRail;
    const auto bounds=l.bounds.pixels(dpi);
    if (!collapsed_ && l.buttons.empty()) {
        Clear();
        w_=bounds.right-bounds.left;
        h_=bounds.bottom-bounds.top;
        return;
    }
    auto old=std::move(cards_);
    bool motion=false;
    flow_.duration=0;
    cards_.clear();
    for (const auto& b:l.buttons) {
        if (b.action!=Action::Switch || b.index<0 || size_t(b.index)>=m.windows.size()) continue;
        const auto& item=m.windows[b.index];
        auto& c=cards_.emplace_back();
        c.source=item.handle;
        c.pid=item.processId;
        c.icon=item.icon;
        c.explorer=b.index==m.explorer;
        c.active=item.isActive;
        c.wasIconic=item.isMinimized;
        c.frame=PreviewArea(b.box,right_).pixels(dpi);
        c.badge=BadgeArea(b.box,right_).pixels(dpi);
        c.members=b.stackSize;
        if (c.members>1 && b.box.h>=48) {
            c.stack=c.frame;
            const int step=MulDiv(10,dpi_,96);
            c.frame.top+=step;
            if (right_) c.frame.left+=step;
            else c.frame.right-=step;
        }
        if (!host) continue;
        const auto slot=b.box.pixels(dpi);
        c.top=slot.top-MulDiv(3,dpi,96);
        c.bottom=std::min(bounds.bottom-bounds.top,slot.bottom+MulDiv(3,dpi,96));
        if (animate) {
            c.shift=-MulDiv(10,dpi,96);
            c.alpha=0;
        }
        for (auto& cache:old) if (cache.source==c.source && cache.pid==c.pid) {
            c.thumb=cache.thumb;
            cache.thumb=nullptr;
            if (animate) {
                const int travel=MulDiv(348,dpi,96);
                c.initialVelocity=c.velocity=cache.velocity;
                c.alpha=cache.alpha;
                // 缓存帧可能因宽高比而在槽内垂直居中。补位时以槽顶为准。
                c.shift=std::clamp<int>(cache.top+cache.shift+position_.y-c.top-newY,-travel,travel);
            }
            break;
        }
        c.firstShift=c.shift;
        c.firstAlpha=c.alpha;
        motion|=(c.shift || c.alpha!=255 || std::abs(c.initialVelocity)>.001);
        if (!c.thumb && FAILED(DwmRegisterThumbnail(host,c.source,&c.thumb))) continue;
        SIZE size{};
        RECT client{};
        if (!IsIconic(c.source) && GetClientRect(c.source,&client) && client.right>0 && client.bottom>0)
            size={client.right,client.bottom};
        else DwmQueryThumbnailSourceSize(c.thumb,&size);
        const auto frame=scaled(c.frame,size,right_);
        const auto dy=frame.bottom-c.frame.bottom;
        OffsetRect(&c.badge,0,dy);
        c.frame=frame;
        Update(c);
    }
    if (motion) flow_.Begin(0.,1.,218);
    for (const auto& c:old) if (c.thumb) DwmUnregisterThumbnail(c.thumb);
    if (!Buffer(bounds.right-bounds.left,bounds.bottom-bounds.top,dpi)) {Clear();return;}
    if (host && !overlay_) {
        overlay_=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|WS_EX_LAYERED|WS_EX_TOPMOST,
            L"STATIC",L"",WS_POPUP|WS_DISABLED,0,0,w_,h_,host,nullptr,GetModuleHandleW(nullptr),nullptr);
    }
}

RECT StageView::Grip() const {
    const auto px=[&](int value){return MulDiv(value,dpi_,96);};
    const int height=std::min(h_,std::clamp(h_/5,px(108),px(216)));
    const int width=px(4),x=right_?w_-px(1)-width:px(1),y=(h_-height)/2;
    return {x,y,x+width,y+height};
}

void StageView::DrawGrip() {
    if (!canvas_) return;
    std::fill_n(canvas_,size_t(stride_)*h_,0u);
    Bitmap image(w_,h_,stride_*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(canvas_));
    Graphics g(&image);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    const auto r=Grip();
    const auto unit=dpi_/96.f;
    GraphicsPath rim,body;
    roundRect(rim,r,-.65f*unit,3.f*unit);
    roundRect(body,r,.3f*unit,2.f*unit);
    SolidBrush shade(Color(94,17,27,43)),light(Color(168,246,249,255));
    g.FillPath(&shade,&rim);
    g.FillPath(&light,&body);
}

void StageView::Handoff(HWND outgoing,BYTE departure,HWND incoming,BYTE arrival) {
    Transition::Blend mix{};
    mix.layers[0]={outgoing,departure};
    mix.layers[1]={incoming,arrival};
    Handoff(mix);
}
void StageView::Handoff(const Transition::Blend& next) {
    bool shape=false;
    if (Mix(next,shape)) Flush(shape);
}
bool StageView::Mix(const Transition::Blend& next,bool& shape) {
    if (next==transfer_) return false;
    const auto previous=transfer_;
    transfer_=next;
    bool changed=false;
    for (auto& c:cards_) if (previous.Opacity(c.source)!=next.Opacity(c.source)) {
        if (!c.alpha) continue;
        const auto prior=((255-previous.Opacity(c.source))*c.alpha+127)/255;
        if (prior==Opacity(c)) continue;
        shape|=!!prior!=!!Opacity(c);
        changed=true;
        Update(c);
    }
    return changed;
}
void StageView::AlignCards() {
    if (!transition.Active()) return;
    for (const auto& c:cards_) {
        auto r=c.frame;
        OffsetRect(&r,position_.x,position_.y);
        transition.SetLanding(c.source,r);
    }
    Handoff(transition.Compositing());
}
void StageView::Update(Card& c) {
    if (!c.thumb) return;
    const auto alpha=Opacity(c);
    if (c.submittedAlpha==alpha && (!alpha || c.submittedShift==c.shift)) return;
    DWM_THUMBNAIL_PROPERTIES p{};
    p.dwFlags=DWM_TNP_RECTDESTINATION|DWM_TNP_VISIBLE|DWM_TNP_OPACITY|DWM_TNP_SOURCECLIENTAREAONLY;
    p.rcDestination=c.frame;
    OffsetRect(&p.rcDestination,0,c.shift);
    p.opacity=alpha;
    p.fVisible=!!p.opacity;
    p.fSourceClientAreaOnly=TRUE;
    if (FAILED(DwmUpdateThumbnailProperties(c.thumb,&p))) {
        DwmUnregisterThumbnail(c.thumb);
        c.thumb=nullptr;
    } else {c.submittedAlpha=alpha;c.submittedShift=c.shift;}
}
void StageView::Compose(PointerState pointer,DockPalette& palette,bool sample) {
    if (!canvas_ || cards_.empty()) return;
    const float s=dpi_/96.f;
    std::fill_n(canvas_,size_t(stride_)*h_,0u);
    {
        Bitmap image(w_,h_,stride_*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(canvas_));
        Graphics g(&image);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        for (int i=0;i<static_cast<int>(cards_.size());++i) {
            const auto& c=cards_[i];
            const bool hot=pointer.hot==i;
            const auto r=c.frame;
            if (!IsRectEmpty(&c.stack)) {
                // 叠放时只注册最前一张实时缩略图，另外两层由原有的透明画布绘制。
                const auto saved=g.Save();
                g.ExcludeClip(Rect(r.left,r.top,r.right-r.left,r.bottom-r.top));
                for (int n=0;n<2;++n) {
                    auto back=c.stack;
                    const int inset=MulDiv(10-n*5,dpi_,96);
                    if (right_) back.right-=inset;
                    else back.left+=inset;
                    back.top+=MulDiv(n*5,dpi_,96);
                    back.bottom-=inset;
                    GraphicsPath outline;
                    roundRect(outline,back,.6f*s,8*s);
                    SolidBrush layer(Color(n?0xde7489a9:0xb2cbd8eb));
                    Pen rim(Color(172,246,250,255),s);
                    g.FillPath(&layer,&outline);
                    g.DrawPath(&rim,&outline);
                }
                g.Restore(saved);
            }
            // 阴影只分布在预览外缘，不覆盖内容。
            for (int n=1;n<=5;++n) {
                auto shadow=r;
                OffsetRect(&shadow,0,MulDiv(n,dpi_,192));
                GraphicsPath path;
                roundRect(path,shadow,-n*s*.74f,(9+n*.68f)*s);
                Pen shade(Color(static_cast<BYTE>(36-5*n),5,10,22),1.5f*s);
                g.DrawPath(&shade,&path);
            }
            GraphicsPath edge;
            roundRect(edge,r,.25f*s,9*s);
            if (!c.thumb && !sample) {
                // 不可预览的窗口保留应用图标和切换入口。
                LinearGradientBrush fill(Point(r.left,r.top),Point(r.left,r.bottom),Color(255,66,78,100),Color(255,29,36,53));
                g.FillPath(&fill,&edge);
            }
            Pen stroke(Color(hot?230:c.active?158:95,245,251,255),s*(hot?1.7f:1.05f));
            g.DrawPath(&stroke,&edge);
            if (!IsRectEmpty(&c.stack)) {
                const auto count=std::to_wstring(c.members);
                const int width=MulDiv(14+7*static_cast<int>(count.size()),dpi_,96);
                const int x=right_?c.stack.left:c.stack.right-width;
                RECT chip{x,c.stack.top,x+width,c.stack.top+MulDiv(20,dpi_,96)};
                GraphicsPath pill;
                roundRect(pill,chip,0,9*s);
                SolidBrush bg(Color(243,31,46,71)),fg(Color(255,252,254,255));
                g.FillPath(&bg,&pill);
                Font font(L"Segoe UI",12*s,FontStyleBold,UnitPixel);
                StringFormat format;
                format.SetAlignment(StringAlignmentCenter);
                format.SetLineAlignment(StringAlignmentCenter);
                g.DrawString(count.c_str(),-1,&font,RectF(REAL(x),REAL(chip.top),REAL(width),
                             REAL(chip.bottom-chip.top)),&format,&fg);
            }
        }
    }
    for (int i=0;i<static_cast<int>(cards_.size());++i) {
        const auto& c=cards_[i];
        const auto& tile=palette.art.Get(c.explorer?Action::Directory:Action::Switch,c.explorer?nullptr:c.icon,dpi_);
        auto badge=c.badge;
        if (!c.thumb && !sample) {
            const int x=(c.frame.right+c.frame.left)/2,y=(c.frame.bottom+c.frame.top)/2;
            const int d=MulDiv(20,dpi_,96);
            badge={x-d,y-d,x+d,y+d};
        }
        Stamp(tile,{badge.left*64,badge.top*64,(badge.right-badge.left)*64},pointer.pressed==i);
    }
}

void StageView::Sync(HWND hwnd,const Layout& l,const Model& m,int dpi,PointerState state,
                     DockPalette& palette,POINT destination,bool animate) {
    const auto pixels=l.bounds.pixels(dpi);
    if (l.collapsed) {
        if (collapsed_ && visible_ && overlay_ && hwnd==host_ && right_==l.rightRail && dpi==dpi_ &&
            w_==pixels.right-pixels.left && h_==pixels.bottom-pixels.top) return;
        Build(hwnd,l,m,dpi);
        DrawGrip();
        if (overlay_ && canvas_) Submit(overlay_,destination);
        return;
    }
    // 同一批窗口的最小化、焦点、大小通知会相继到达。另一屏未变的最小化卡片无需重建。
    if (animate && visible_ && !collapsed_ && right_==l.rightRail && dpi_==dpi && host_==hwnd &&
        w_==pixels.right-pixels.left && h_==pixels.bottom-pixels.top && position_.y==destination.y &&
        cards_.size()==l.buttons.size() && std::equal(cards_.begin(),cards_.end(),l.buttons.begin(),[&](const auto& c,const auto& b) {
            const auto& a=m.windows[b.index];
            return a.handle==c.source && a.processId==c.pid && a.icon==c.icon && c.thumb && c.members==b.stackSize &&
                   a.isActive==c.active && (b.index==m.explorer)==c.explorer && (Moving() || (c.wasIconic && a.isMinimized));
        })) {
        Repaint(state,palette);
        return;
    }
    Build(hwnd,l,m,dpi,destination.y,animate && visible_ && !collapsed_ && right_==l.rightRail && dpi==dpi_);
    lastHot_=lastPress_=-2;
    if (animate) position_=destination;
    if (Moving() && canvas_) {
        Compose(state,palette,false);
        lastHot_=state.hot;
        lastPress_=state.pressed;
        rows_.assign(canvas_,canvas_+size_t(stride_)*h_);
        Tick(hwnd,flow_.began);
    } else {
        std::vector<Pixel>().swap(rows_);
        Repaint(state,palette);
    }
}

void StageView::Tick(HWND host,Clock::time_point now) {
    MoveRows(host,now,false,false);
}
void StageView::Advance(HWND host,Clock::time_point now) {
    // 同一帧的透明度交接与卡片补位合并提交，避免角标和预览出现在两个不同的位置。
    bool shape=false;
    const auto changed=Mix(transition.Compositing(),shape);
    MoveRows(host,now,changed,shape);
}
void StageView::MoveRows(HWND host,Clock::time_point now,bool changed,bool shape) {
    host_=host;
    if (!Moving() || rows_.empty()) {
        if (changed) Flush(shape);
        return;
    }
    const auto t=flow_.Progress(now);
    const double r=1.-t,r2=r*r,r3=r2*r,r5=r3*r2;
    const double tail=r3*(1.+3.*t);
    const double f=std::clamp((t-.12)/.78,0.,1.);
    const auto fade=f*f*(3.-2.*f);
    const bool complete=t>=1.;
    changed|=now==flow_.began || complete;
    for (auto& c:cards_) {
        const double displacement=c.firstShift*tail+c.initialVelocity*flow_.duration*t*r5*r;
        c.velocity=-12.*t*r2*c.firstShift/flow_.duration+c.initialVelocity*(1.-7.*t)*r5;
        const auto shift=static_cast<int>(std::round(displacement));
        const auto alpha=static_cast<BYTE>(std::lround(std::lerp(double(c.firstAlpha),255.,fade)));
        if (shift==c.shift && alpha==c.alpha) continue;
        const auto prior=Opacity(c);
        const bool moved=shift!=c.shift;
        c.shift=shift;
        c.alpha=alpha;
        const auto after=Opacity(c);
        if (!after && !prior) continue;
        changed=true;
        shape|=moved || !!prior!=!!after;
        Update(c);
    }
    if (!changed) return;
    if (complete) flow_.duration=0;
    Flush(shape);
}
void StageView::Flush(bool shape) {
    if (shape && host_ && skip_>=0) {
        const int skip=skip_;
        skip_=-1;
        Mask(host_,skip);
    }
    if (canvas_ && overlay_) PaintRows();
}
void StageView::PaintRows() {
    const bool blending=Moving() || std::ranges::any_of(cards_,[&](const Card& c){
        return Opacity(c)!=255;
    });
    if (!blending) {
        if (!rows_.empty()) {
            std::copy(rows_.begin(),rows_.end(),canvas_);
            std::vector<Pixel>().swap(rows_);
        }
    } else {
        if (rows_.empty()) rows_.assign(canvas_,canvas_+size_t(stride_)*h_);
        std::fill_n(canvas_,size_t(stride_)*h_,0u);
        for (const auto& c:cards_) {
            const auto alpha=Opacity(c);
            if (!alpha) continue;
            const auto start=std::max({0,c.top,-c.shift}),end=std::min(c.bottom,h_-c.shift);
            if (end<=start) continue;
            const auto* src=rows_.data()+start*stride_;
            auto dst=canvas_+(start+c.shift)*stride_;
            const int size=(end-start)*stride_;
            if (alpha==255) std::copy_n(src,size,dst);
            else for (int i=0;i<size;++i) if (const auto color=src[i]) {
                constexpr Pixel lanes=0xff00ff;
                dst[i]=((((color&lanes)*alpha)>>8)&lanes)|((((color>>8)&lanes)*alpha)&0xff00ff00);
            }
        }
    }
    if (overlay_) Submit(overlay_,position_);
}
int StageView::Hit(POINT client) const {
    for (int i=static_cast<int>(cards_.size())-1;i>=0;--i) {
        const auto& c=cards_[i];
        const POINT p{client.x,client.y-c.shift};
        if (Opacity(c)>36 && (PtInRect(&c.frame,p) || PtInRect(&c.badge,p) || PtInRect(&c.stack,p))) return i;
    }
    return -1;
}

void StageView::Repaint(PointerState state,DockPalette& palette) {
    if (!overlay_ || cards_.empty() || Moving() || (state.hot==lastHot_ && state.pressed==lastPress_)) return;
    lastHot_=state.hot;
    lastPress_=state.pressed;
    Compose(state,palette,false);
    rows_.clear();
    PaintRows();
}
void StageView::Mask(HWND host,int skip) {
    if (skip==skip_) return;
    skip_=skip;
    const int begin=right_?0:skip,end=right_?w_-skip:w_;
    HRGN mask=CreateRectRgn(begin,0,end,h_);
    if (!mask) return;
    if (collapsed_) {
        // 中段易于瞄准。其余位置只保留最靠外的几列像素，给应用滚动条留出空间。
        const auto grip=Grip();
        const auto pad=MulDiv(16,dpi_,96);
        const int edge=MulDiv(w_>MulDiv(6,dpi_,96)?4:2,dpi_,96);
        auto middle=CreateRectRgn(0,std::max(0L,grip.top-pad),w_,std::min<LONG>(h_,grip.bottom+pad));
        if (middle) {
            SetRectRgn(mask,right_?w_-edge:0,0,right_?w_:edge,h_);
            CombineRgn(mask,mask,middle,RGN_OR);
            DeleteObject(middle);
        }
    } else {
        // 展开后保留对应的边缘热区，光标停在屏幕边界时不会循环开合。
        const int edge=MulDiv(4,dpi_,96);
        auto all=CreateRectRgn(right_?w_-edge:0,0,right_?w_:edge,h_);
        for (const auto& c:cards_) {
            if (!Opacity(c)) continue;
            auto frame=IsRectEmpty(&c.stack)?c.frame:c.stack,badge=c.badge;
            OffsetRect(&frame,0,c.shift);
            OffsetRect(&badge,0,c.shift);
            include(all,frame,MulDiv(18,dpi_,96));
            include(all,badge,MulDiv(12,dpi_,96));
        }
        CombineRgn(mask,mask,all,RGN_AND);
        DeleteObject(all);
    }
    assignRegion(host,mask);
    // 角标层只在横向滑过相邻屏幕时才需要裁剪。上下补位不重复设置整层区域。
    if (overlay_ && (skip || overlaySkip_)) {
        if (skip) assignRegion(overlay_,CreateRectRgn(begin,0,end,h_));
        else SetWindowRgn(overlay_,nullptr,FALSE);
        overlaySkip_=skip;
    }
}

void StageView::Place(HWND host,POINT at,int skip) {
    host_=host;
    if (w_<=0 || h_<=0) return;
    position_=at;
    Mask(host,skip);
    // 卡片换序会改变轮廓，容器的实际位置通常不变。无需再次提交两个同尺寸窗口。
    const RECT next{at.x,at.y,at.x+w_,at.y+h_};
    if (visible_ && EqualRect(&placed_,&next)) return;
    // 两层一起提交位置，不用每一帧重新注册缩略图或重画角标。
    const UINT flags=SWP_NOACTIVATE|SWP_SHOWWINDOW|SWP_NOOWNERZORDER|SWP_NOZORDER;
    auto batch=BeginDeferWindowPos(overlay_?2:1);
    if (batch) batch=DeferWindowPos(batch,host,nullptr,at.x,at.y,w_,h_,flags);
    if (batch && overlay_) batch=DeferWindowPos(batch,overlay_,nullptr,at.x,at.y,w_,h_,flags);
    if (!batch || !EndDeferWindowPos(batch)) {
        SetWindowPos(host,nullptr,at.x,at.y,w_,h_,flags);
        if (overlay_) SetWindowPos(overlay_,nullptr,at.x,at.y,w_,h_,flags);
    }
    placed_=next;
    visible_=true;
}
unsigned StageView::Count() const {
    return static_cast<unsigned>(std::ranges::count_if(cards_,[](const Card& c){return c.thumb!=nullptr;}));
}
RECT StageView::Origin(HWND source) const {
    for (const auto& c:cards_) if (c.source==source) {
        auto r=c.frame;
        OffsetRect(&r,position_.x,position_.y+c.shift);
        return r;
    }
    return {};
}
void StageView::DrawTo(HDC target,POINT at,const Layout& layout,const Model& model,int dpi,PointerState pointer,DockPalette& palette) {
    Build(nullptr,layout,model,dpi);
    if (!canvas_) return;
    if (layout.collapsed) DrawGrip();
    else Compose(pointer,palette,true);
    CopyTo(target,at);
}
} // namespace lume
