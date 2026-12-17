#include "StageView.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <climits>
#include <cmath>

namespace lume {
namespace {
using namespace Gdiplus;
constexpr int corner=9;
int radiusOf(const RECT& r,int dpi) {
    return std::min({MulDiv(corner,dpi,96),int(r.right-r.left)/2,int(r.bottom-r.top)/2});
}
bool inside(RECT r,POINT p,int dpi) {
    if (!PtInRect(&r,p)) return false;
    const int radius=radiusOf(r,dpi);
    const double x=std::max(0.,radius-.5-std::min(p.x-r.left,r.right-1-p.x));
    const double y=std::max(0.,radius-.5-std::min(p.y-r.top,r.bottom-1-p.y));
    return x*x+y*y<=double(radius)*radius;
}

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
void drawHint(Graphics& g,const Button& b,int dpi,bool dark,bool transparent,bool hot,bool down) {
    const auto r=b.box.pixels(dpi);
    const float s=dpi/96.f;
    const BYTE alpha=transparent && !hot && !down?222:255;
    const auto fill=dark?Color(alpha,31,38,52):Color(alpha,248,251,255);
    const auto highlight=dark?Color(255,54,68,87):Color(255,228,239,255);
    const auto ink=dark?Color(255,248,251,255):Color(255,26,41,63);
    GraphicsPath path;
    roundRect(path,r,.5f*s,corner*s);
    SolidBrush base(down?highlight:fill),text(ink);
    Pen stroke(dark?Color(hot?150:70,255,255,255):Color(hot?130:56,25,46,70),s);
    g.FillPath(&base,&path);
    g.DrawPath(&stroke,&path);

    // 预乘透明层使用灰度抗锯齿，避免汉字边缘带上彩色子像素。
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    FontFamily family(L"Microsoft YaHei UI");
    Font font(family.IsAvailable()?&family:FontFamily::GenericSansSerif(),12.f*s,FontStyleRegular,UnitPixel);
    StringFormat format(StringFormat::GenericTypographic());
    format.SetAlignment(StringAlignmentCenter);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetFormatFlags(format.GetFormatFlags()|StringFormatFlagsNoWrap);
    const float x=(r.left+r.right)*.5f,y=(r.top+r.bottom)*.5f;
    RectF size;
    g.MeasureString(b.tip.c_str(),-1,&font,PointF(),&format,&size);
    g.DrawString(b.tip.c_str(),-1,&font,PointF(x+8.f*s,y),&format,&text);
    const auto cx=x-size.Width*.5f-4*s,dy=(b.action==Action::Previous?-2.f:2.f)*s;
    const PointF points[]={{cx-4*s,y-dy},{cx,y+dy},{cx+4*s,y-dy}};
    Pen arrow(ink,1.6f*s);
    arrow.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
    arrow.SetLineJoin(LineJoinRound);
    g.DrawLines(&arrow,points,3);
}
} // namespace

bool StageView::Pane::Valid() const {
    return WindowIdentity{source,pid,thread}.Live();
}

// 系统的预览层与绘制边线的透明层分别合成。直接裁剪上下两端的源画面，
// 即使合成器按矩形绘制，四角也不会露出窗口底色。补位和重排复用同一批注册。
void StageView::Pane::Round(HWND host,int radius,bool moving) {
    SIZE size{};
    if (!thumb || FAILED(DwmQueryThumbnailSourceSize(thumb.get(),&size)) ||
        size.cx<2 || size.cy<2) {
        edges.clear();
        // 查询暂时不可用时不能沿用旧的中间裁剪区域。
        if (thumb && !IsRectEmpty(&whole)) {
            HTHUMBNAIL fresh{};
            if (SUCCEEDED(DwmRegisterThumbnail(host,source,&fresh)) && fresh) {
                thumb.reset(fresh);
                whole={};
            }
        }
        return;
    }
    const int w=frame.right-frame.left,h=frame.bottom-frame.top;
    RECT src{0,0,size.cx,size.cy},window{},client{};
    if (!IsIconic(source) && GetWindowRect(source,&window) && GetClientRect(source,&client)) {
        POINT at{};
        if (ClientToScreen(source,&at)) {
            OffsetRect(&client,at.x-window.left,at.y-window.top);
            RECT visible{};
            if (IntersectRect(&visible,&src,&client)) src=visible;
        }
    }
    whole=src;
    if (radius<2 || w<2 || h<2) {edges.clear();return;}
    auto map=[&](RECT r) {
        auto x=[&](LONG v) {return src.left+MulDiv(v-frame.left,src.right-src.left,w);};
        auto y=[&](LONG v) {return src.top+MulDiv(v-frame.top,src.bottom-src.top,h);};
        // 小于预览区域的源窗口放大时，上下相邻两段可能映射到同一像素行。
        RECT part{x(r.left),y(r.top),x(r.right),y(r.bottom)};
        part.top=std::min(part.top,src.bottom-1);
        part.bottom=std::max(part.bottom,part.top+1);
        return part;
    };
    size_t n=0;
    auto add=[&](RECT dest) {
        if (n==edges.size()) {
            HTHUMBNAIL extra{};
            if (FAILED(DwmRegisterThumbnail(host,source,&extra)) || !extra) return false;
            edges.push_back({Thumbnail(extra)});
        }
        auto& part=edges[n++];
        part.to=dest;
        part.from=map(dest);
        return true;
    };
    // 补位时窗口区域和边线仍为完整圆角，源画面每端只用一段。停稳后细分边缘。
    const int step=std::max(1,moving?(radius*2+2)/3:(radius+6)/7);
    auto inset=[&](int y) {
        const double d=std::max(0.,radius-y-step*.5);
        return static_cast<int>(std::lround(radius-std::sqrt(radius*radius-d*d)));
    };
    int y=0;
    while (y<radius) {
        const auto pad=inset(y);
        if (!pad) break;
        int end=y+step;
        while (end<radius && inset(end)==pad) end+=step;
        end=std::min(end,radius);
        if (!add({frame.left+pad,frame.top+y,frame.right-pad,frame.top+end}) ||
            !add({frame.left+pad,frame.bottom-end,frame.right-pad,frame.bottom-y})) {
            edges.clear();
            return;
        }
        y=end;
    }
    edges.resize(n);
    middle={frame.left,frame.top+y,frame.right,frame.bottom-y};
    crop=map(middle);
}

void StageView::Pane::Present(int shift,BYTE alpha) {
    auto draw=[&](HTHUMBNAIL id,RECT dest,const RECT* src) {
        DWM_THUMBNAIL_PROPERTIES p{};
        p.dwFlags=DWM_TNP_RECTDESTINATION|DWM_TNP_VISIBLE|DWM_TNP_OPACITY|DWM_TNP_SOURCECLIENTAREAONLY;
        p.opacity=alpha;
        p.fVisible=!!alpha;
        p.fSourceClientAreaOnly=!src;
        if (src) {p.dwFlags|=DWM_TNP_RECTSOURCE;p.rcSource=*src;}
        p.rcDestination=dest;
        OffsetRect(&p.rcDestination,0,shift);
        return SUCCEEDED(DwmUpdateThumbnailProperties(id,&p));
    };
    for (auto& strip:edges) if (!draw(strip.thumb.get(),strip.to,&strip.from)) {
        edges.clear();
        break;
    }
    if (edges.empty()) {
        if (!draw(thumb.get(),frame,IsRectEmpty(&whole)?nullptr:&whole)) thumb.reset();
    } else if (!draw(thumb.get(),middle,&crop)) {
        edges.clear();
        thumb.reset();
    }
}

StageView::Card::Card(const Model& model,const Button& button,int buttonRow):buttonIndex(buttonRow) {
    const auto& item=model.windows[button.index];
    lead=item.handle;
    screen=item.monitor;
    desktop=item.desktopId;
    group=item.snapGroup;
    active=item.isActive;
    if (group) split.reserve(4);
    auto add=[&](int index) {
        const auto& w=model.windows[index];
        auto& p=group?split.emplace_back():single;
        p.source=w.handle;
        p.pid=w.processId;
        p.thread=w.threadId;
        p.icon=w.icon;
        p.explorer=index==model.explorer;
        p.wasIconic=w.isMinimized;
        p.bounds=w.snapBounds;
    };
    add(button.index);
    if (!group) return;
    for (int i=0;i<static_cast<int>(model.windows.size());++i) {
        const auto& w=model.windows[i];
        if (w.handle!=lead && SameStageCard(w,item) && !model.MinimizedInDock(w)) add(i);
    }
    // 切换组内焦点时，预览和下沿图标仍保持屏幕上的排列。
    std::ranges::sort(Panes(),{},&Pane::bounds);
}

bool StageView::Card::Unchanged(const Card& next,bool moving) const {
    if (lead!=next.lead || screen!=next.screen || desktop!=next.desktop ||
        group!=next.group || active!=next.active) return false;
    return std::ranges::equal(Panes(),next.Panes(),[&](const Pane& a,const Pane& b) {
        return a.thumb && a.source==b.source && a.pid==b.pid && a.thread==b.thread &&
               a.icon==b.icon && a.explorer==b.explorer &&
               a.bounds==b.bounds && (moving || split.size()>1 || (a.wasIconic && b.wasIconic));
    });
}

void StageView::Card::Arrange(Box box,int dpi,bool right) {
    const auto area=PreviewArea(box,right).pixels(dpi);
    auto badge=BadgeArea(box,right).pixels(dpi);
    frame=area;
    const int count=static_cast<int>(Panes().size());
    if (count==1) {
        auto& p=Panes().front();
        if (p.thumb) {
            SIZE size{};
            RECT client{};
            if (!IsIconic(p.source) && GetClientRect(p.source,&client) && client.right>0 && client.bottom>0)
                size={client.right,client.bottom};
            else DwmQueryThumbnailSourceSize(p.thumb.get(),&size);
            frame=scaled(area,size,right);
        }
        OffsetRect(&badge,0,std::max(box.pixels(dpi).top-badge.top,frame.bottom-area.bottom));
        p.frame=frame;
        p.badge=badge;
        return;
    }

    // 以共同的物理坐标系缩放，保留非等分比例、负坐标屏及跨行窗格。
    RECT all{};
    bool valid=true;
    for (auto& p:Panes()) {
        const auto& b=p.bounds;
        p.frame={b[0],b[1],b[2],b[3]};
        valid&=!IsRectEmpty(&p.frame);
        UnionRect(&all,&all,&p.frame);
    }
    if (!valid || static_cast<long long>(all.right)-all.left>INT_MAX ||
        static_cast<long long>(all.bottom)-all.top>INT_MAX) {
        // 收起途中若缺失边界，仍为每个窗口保留独立区域。
        all={0,0,1600,1000};
        const int cols=static_cast<int>(std::ceil(std::sqrt(count))),rows=(count+cols-1)/cols;
        for (int i=0;i<count;++i) {
            const int col=i%cols,row=i/cols,n=std::min(cols,count-row*cols);
            split[i].frame={MulDiv(col,all.right,n),MulDiv(row,all.bottom,rows),
                            MulDiv(col+1,all.right,n),MulDiv(row+1,all.bottom,rows)};
        }
    }
    const SIZE extent{all.right-all.left,all.bottom-all.top};
    frame=scaled(area,extent,right);
    const auto x=[&](LONG v){return frame.left+MulDiv(v-all.left,frame.right-frame.left,extent.cx);};
    const auto y=[&](LONG v){return frame.top+MulDiv(v-all.top,frame.bottom-frame.top,extent.cy);};
    const int gap=std::max(1,MulDiv(1,dpi,96));
    const auto slot=box.pixels(dpi);
    const int width=std::max<int>(1,slot.right-slot.left-gap*2);
    const int shown=std::clamp((width+gap)/(MulDiv(12,dpi,96)+gap),1,count);
    const int available=(width+gap)/shown-gap;
    const int size=std::max(1,std::min({int(badge.right-badge.left),MulDiv(24,dpi,96),available}));
    const int step=size+gap;
    int start=right?badge.right-step*shown+gap:badge.left;
    const int badgeBottom=std::max(slot.top+size,badge.bottom+frame.bottom-area.bottom);
    for (int i=0;i<count;++i) {
        auto& p=split[i];
        const auto src=p.frame;
        const auto l=std::min(frame.right-1,x(src.left)),t=std::min(frame.bottom-1,y(src.top));
        const auto r=x(src.right),b=y(src.bottom);
        p.frame={l,t,std::max(l+1,r-(r<frame.right?gap:0)),std::max(t+1,b-(b<frame.bottom?gap:0))};
        if (i<shown) p.badge={start,badgeBottom-size,start+size,badgeBottom};
        start+=step;
    }
}

BYTE StageView::Card::Opacity(const Transition::Blend& transfer) const {
    BYTE covered{};
    for (const auto& p:Panes()) covered=std::max(covered,transfer.Opacity(p.source));
    return static_cast<BYTE>(((255-covered)*alpha+127)/255);
}

StageView::~StageView() { Clear(); }
void StageView::Clear() {
    cards_.clear();
    hints_.clear();
    cardTop_=cardBottom_=0;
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

int StageView::LimitShift(const Card& c,int shift) const {
    // 翻页和补位进行到一半时，系统预览和透明角标都不能滑进提示区。
    return cardTop_?std::clamp(shift,cardTop_-c.top,cardBottom_-c.bottom):shift;
}

void StageView::Build(HWND host,const Layout& l,const Model& m,int dpi,int newY,bool animate) {
    // 细条与卡片的长宽比不同。换形时释放上个缓冲，避免留下一整列空白像素。
    if (l.collapsed!=collapsed_ || (host_ && host!=host_)) Clear();
    host_=host;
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
    hints_.clear();
    const auto area=l.viewport.pixels(dpi);
    const int pad=MulDiv(3,dpi,96);
    cardTop_=std::max(0L,area.top-pad);
    cardBottom_=cardTop_?std::min(bounds.bottom-bounds.top,area.bottom+pad):bounds.bottom-bounds.top;
    cards_.reserve(l.buttons.size());
    for (int row=0;row<static_cast<int>(l.buttons.size());++row) {
        const auto& b=l.buttons[row];
        if (b.action==Action::Previous || b.action==Action::Next) {
            hints_.push_back({b,row});
            continue;
        }
        if (b.action!=Action::Switch || b.index<0 || size_t(b.index)>=m.windows.size()) continue;
        auto& c=cards_.emplace_back(m,b,row);
        if (!host) {c.Arrange(b.box,dpi,right_);continue;}
        const auto slot=b.box.pixels(dpi);
        c.top=slot.top-pad;
        c.bottom=std::min(bounds.bottom-bounds.top,slot.bottom+pad);
        if (animate) {
            c.shift=-MulDiv(10,dpi,96);
            c.alpha=0;
        }
        for (auto& cache:old) {
            // 合组、拆组和更换代表时均按窗口和进程转交缩略图，剩余注册由旧卡片释放。
            if (cache.screen!=c.screen || cache.desktop!=c.desktop) continue;
            bool shared=false;
            for (auto& p:c.Panes()) for (auto& prior:cache.Panes()) {
                if (prior.source!=p.source || prior.pid!=p.pid || prior.thread!=p.thread) continue;
                p.thumb=std::move(prior.thumb);
                p.edges=std::move(prior.edges);
                p.whole=prior.whole;
                shared=true;
            }
            if (animate && shared && c.group==cache.group) {
                const int travel=MulDiv(348,dpi,96);
                c.initialVelocity=c.velocity=cache.velocity;
                c.alpha=cache.alpha;
                // 缓存帧可能因宽高比而在槽内垂直居中。补位时以槽顶为准。
                c.shift=std::clamp<int>(cache.top+cache.shift+position_.y-c.top-newY,-travel,travel);
            }
            if (shared && c.Panes().size()==1) break;
        }
        c.firstShift=c.shift=LimitShift(c,c.shift);
        c.firstAlpha=c.alpha;
        c.simplified=c.shift || c.alpha!=255 || std::abs(c.initialVelocity)>.001;
        motion|=c.simplified;
        for (auto& p:c.Panes()) if (!p.thumb && p.Valid()) {
            HTHUMBNAIL thumb{};
            if (SUCCEEDED(DwmRegisterThumbnail(host,p.source,&thumb))) p.thumb.reset(thumb);
        }
        c.Arrange(b.box,dpi,right_);
        for (auto& pane:c.Panes()) pane.Round(host,radiusOf(pane.frame,dpi),c.simplified);
        Update(c);
    }
    if (motion) flow_.Begin(0.,1.,218);
    old.clear();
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
    for (auto& c:cards_) {
        if (!c.alpha) continue;
        const auto prior=c.Opacity(previous),current=Opacity(c);
        if (prior==current) continue;
        shape|=!!prior!=!!current;
        changed=true;
        Update(c);
    }
    return changed;
}
void StageView::AlignCards() {
    if (!transition.Active()) return;
    for (const auto& c:cards_) for (const auto& p:c.Panes()) {
        auto r=p.frame;
        OffsetRect(&r,position_.x,position_.y);
        transition.SetLanding(p.source,r);
    }
    Handoff(transition.Compositing());
}
void StageView::Update(Card& c) {
    const auto alpha=Opacity(c);
    if (c.submittedAlpha==alpha && (!alpha || c.submittedShift==c.shift)) return;
    for (auto& pane:c.Panes()) if (pane.thumb) pane.Present(c.shift,alpha);
    c.submittedAlpha=alpha;
    c.submittedShift=c.shift;
}
void StageView::Compose(PointerState pointer,DockPalette& palette,bool sample) {
    if (!canvas_ || cards_.empty()) return;
    hintDark_=palette.dark;
    hintTransparent_=palette.transparent;
    const float s=dpi_/96.f;
    std::fill_n(canvas_,size_t(stride_)*h_,0u);
    {
        Bitmap image(w_,h_,stride_*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(canvas_));
        Graphics g(&image);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        for (const auto& c:cards_) {
            const bool hot=pointer.hot==c.buttonIndex;
            const auto r=c.frame;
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
            roundRect(edge,r,.25f*s,corner*s);
            if (!sample) for (const auto& pane:c.Panes()) if (!pane.thumb) {
                // 不可预览的窗口保留应用图标和切换入口。
                LinearGradientBrush fill(Point(r.left,r.top),Point(r.left,r.bottom),Color(255,66,78,100),Color(255,29,36,53));
                if (c.Panes().size()==1) g.FillPath(&fill,&edge);
                else {
                    GraphicsPath missing;
                    roundRect(missing,pane.frame,0,corner*s);
                    g.FillPath(&fill,&missing);
                }
            }
            Pen stroke(Color(hot?230:c.active?158:95,245,251,255),s*(hot?1.7f:1.05f));
            g.DrawPath(&stroke,&edge);
        }
        for (const auto& hint:hints_)
            drawHint(g,hint.button,dpi_,hintDark_,hintTransparent_,pointer.hot==hint.row,pointer.pressed==hint.row);
    }
    for (const auto& c:cards_) {
        for (const auto& pane:c.Panes()) {
            if (IsRectEmpty(&pane.badge)) continue;
            const auto& tile=palette.art.Get(pane.explorer?Action::Directory:Action::Switch,pane.explorer?nullptr:pane.icon,dpi_);
            auto badge=pane.badge;
            if (!pane.thumb && !sample && c.Panes().size()==1) {
                const int x=(c.frame.right+c.frame.left)/2,y=(c.frame.bottom+c.frame.top)/2;
                const int d=std::min<LONG>(MulDiv(20,dpi_,96),(c.frame.bottom-c.frame.top)/2);
                if (d>0) badge={x-d,y-d,x+d,y+d};
            }
            Stamp(tile,{badge.left*64,badge.top*64,(badge.right-badge.left)*64},pointer.pressed==c.buttonIndex);
        }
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
        cards_.size()+hints_.size()==l.buttons.size() && std::ranges::all_of(hints_,[&](const Hint& hint) {
            return size_t(hint.row)<l.buttons.size() && hint.button==l.buttons[hint.row];
        }) && std::ranges::all_of(cards_,[&](const Card& c) {
            if (size_t(c.buttonIndex)>=l.buttons.size()) return false;
            const auto& b=l.buttons[c.buttonIndex];
            return b.action==Action::Switch && b.index>=0 && size_t(b.index)<m.windows.size() &&
                   c.Unchanged(Card(m,b,c.buttonIndex),Moving());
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
        const auto shift=LimitShift(c,static_cast<int>(std::round(displacement)));
        const auto alpha=static_cast<BYTE>(std::lround(std::lerp(double(c.firstAlpha),255.,fade)));
        const bool refine=complete && c.simplified;
        if (!refine && shift==c.shift && alpha==c.alpha) continue;
        if (refine) {
            c.simplified=false;
            for (auto& pane:c.Panes()) pane.Round(host,radiusOf(pane.frame,dpi_),false);
            c.submittedAlpha=-1;
        }
        const auto prior=Opacity(c);
        const bool moved=shift!=c.shift;
        c.shift=shift;
        c.alpha=alpha;
        const auto after=Opacity(c);
        if (!refine && !after && !prior) continue;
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
        // 提示停在原位，只有中间的卡片随过渡移动或淡出。
        std::copy_n(rows_.data(),cardTop_*stride_,canvas_);
        std::fill(canvas_+cardTop_*stride_,canvas_+cardBottom_*stride_,0u);
        std::copy(rows_.begin()+cardBottom_*stride_,rows_.end(),canvas_+cardBottom_*stride_);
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
bool StageView::Contains(POINT client) const {
    if (client.x<0 || client.x>=w_ || client.y<0 || client.y>=h_) return false;
    return skip_<=0 || (right_?client.x<w_-skip_:client.x>=skip_);
}
const StageView::Card* StageView::Pick(POINT client) const {
    if (!Contains(client) || client.y<cardTop_ || client.y>=cardBottom_) return nullptr;
    for (auto it=cards_.rbegin();it!=cards_.rend();++it) {
        const auto& c=*it;
        const POINT p{client.x,client.y-c.shift};
        if (Opacity(c)<=36) continue;
        if (inside(c.frame,p,dpi_)) return &c;
        for (const auto& pane:c.Panes()) if (PtInRect(&pane.badge,p)) return &c;
    }
    return nullptr;
}
int StageView::Hit(POINT client) const {
    if (client.y<cardTop_ || client.y>=cardBottom_) {
        if (Contains(client)) for (const auto& hint:hints_)
            if (inside(hint.button.box.pixels(dpi_),client,dpi_)) return hint.row;
        return -1;
    }
    const auto* card=Pick(client);
    return card?card->buttonIndex:-1;
}
int StageView::Target(POINT client,const Model& model) const {
    const auto* card=Pick(client);
    if (!card) return -1;
    client.y-=card->shift;
    const auto panes=card->Panes();
    // 角标可能叠在另一成员的画面上，优先按最上方的图标定位。分割缝则交给组代表。
    auto pane=std::ranges::find_if(panes,[&](const Pane& p){return PtInRect(&p.badge,client);});
    if (pane==panes.end())
        pane=std::ranges::find_if(panes,[&](const Pane& p){return PtInRect(&p.frame,client);});
    if (pane==panes.end()) pane=std::ranges::find(panes,card->lead,&Pane::source);
    if (pane==panes.end() || !pane->Valid()) return -1;
    // 系统快照在两次鼠标消息之间可能重新排序，不能继续使用上一次的窗口下标。
    const auto item=std::ranges::find(model.windows,pane->source,&WindowItem::handle);
    if (item==model.windows.end() || item->processId!=pane->pid || item->threadId!=pane->thread ||
        item->monitor!=card->screen ||
        item->desktopId!=card->desktop || item->snapGroup!=card->group || model.MinimizedInDock(*item)) return -1;
    return static_cast<int>(item-model.windows.begin());
}

void StageView::Repaint(PointerState state,DockPalette& palette) {
    if (!overlay_ || cards_.empty()) return;
    if (state.hot==lastHot_ && state.pressed==lastPress_ &&
        (hints_.empty() || (hintDark_==palette.dark && hintTransparent_==palette.transparent))) return;
    // 卡片滑动时仍允许连续点击提示，并立即显示按下与松开的反馈。
    if (Moving() && std::ranges::none_of(hints_,[&](const Hint& hint) {
        return hint.row==state.hot || hint.row==state.pressed || hint.row==lastHot_ || hint.row==lastPress_;
    })) return;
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
        for (const auto& hint:hints_) {
            const auto rect=hint.button.box.pixels(dpi_);
            include(all,rect,2*radiusOf(rect,dpi_));
        }
        for (const auto& c:cards_) {
            if (!Opacity(c)) continue;
            auto frame=c.frame;
            OffsetRect(&frame,0,c.shift);
            include(all,frame,2*radiusOf(frame,dpi_));
            for (const auto& pane:c.Panes()) {
                auto badge=pane.badge;
                if (IsRectEmpty(&badge)) continue;
                OffsetRect(&badge,0,c.shift);
                include(all,badge,MulDiv(12,dpi_,96));
            }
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
    unsigned n{};
    for (const auto& c:cards_) for (const auto& pane:c.Panes()) n+=pane.thumb!=nullptr;
    return n;
}
RECT StageView::Origin(HWND source) const {
    for (const auto& c:cards_) for (const auto& pane:c.Panes()) if (pane.source==source) {
        auto r=pane.frame;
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
