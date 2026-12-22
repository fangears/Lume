#include "DockGlass.h"
#include "DockMotion.h"
#include "GlassMaterial.h"
#include "DockReorder.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#if defined(_M_X64)
#include <emmintrin.h>
#endif

namespace lume {
namespace {
using glass::lanes;
using glass::mix;
using glass::tone;
Pixel faded(Pixel color,unsigned weight) {
    return (((color&lanes)*weight>>8)&lanes)|((((color>>8)&lanes)*weight)&0xff00ff00);
}
Pixel over(Pixel dest,Pixel source) {
    const auto a=source>>24;
    if (a==255) return source;
    if (!a) return dest;
    return source+faded(dest,256-a);
}
bool preference(const wchar_t* field) {
    DWORD value=1,size=sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 field,RRF_RT_REG_DWORD,nullptr,&value,&size);
    return value!=0;
}

#if defined(_M_X64)
// 横向两像素共用一组插值和透明度计算。只使用 64 位系统必备的指令集。
inline __m128i unpack(const Pixel* p) {
    return _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(p)),_mm_setzero_si128());
}
inline __m128i interpolate(__m128i a,__m128i b,__m128i weight) {
    return _mm_srli_epi16(_mm_add_epi16(_mm_slli_epi16(a,8),_mm_mullo_epi16(_mm_sub_epi16(b,a),weight)),8);
}
inline void composePair(Pixel* out,__m128i pixels) {
    auto a=_mm_shufflehi_epi16(_mm_shufflelo_epi16(pixels,255),255);
    auto inverse=_mm_sub_epi16(_mm_set1_epi16(256),a);
    auto result=_mm_add_epi16(pixels,_mm_srli_epi16(_mm_mullo_epi16(unpack(out),inverse),8));
    _mm_storel_epi64(reinterpret_cast<__m128i*>(out),_mm_packus_epi16(result,result));
}
#endif

} // namespace

bool DockPalette::ReadSettings() {
    HIGHCONTRASTW hc{sizeof(hc)};
    const bool highContrast=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0) && (hc.dwFlags&HCF_HIGHCONTRASTON);
    const bool allow=!highContrast && !GetSystemMetrics(SM_REMOTESESSION) && preference(L"EnableTransparency");
    const bool useDark=highContrast?GetRValue(GetSysColor(COLOR_WINDOW))<128:!preference(L"AppsUseLightTheme");
    if (allow==transparent && useDark==dark) return false;
    transparent=allow;
    dark=useDark;
    ++revision;
    if (!allow) bands.clear();
    return true;
}

PixelSurface::~PixelSurface() { Reset(); }
void PixelSurface::Reset() {
    if (previous_) SelectObject(dc_,previous_);
    if (bitmap_) DeleteObject(bitmap_);
    if (dc_) DeleteDC(dc_);
    dc_=nullptr; previous_=nullptr; bitmap_=nullptr; canvas_=nullptr;
    stride_=capacity_=w_=h_=0;
}
size_t DockGlass::BufferBytes() const {
    return (size_t(stride_)*capacity_+plate_.capacity())*sizeof(Pixel)+ (previousGlyphs_.capacity()+glyphs_.capacity())*sizeof(Glyph)
            +weights_.capacity()*sizeof(unsigned);
}

bool PixelSurface::Buffer(int width,int height,int dpi,SIZE reserve) {
    if (width<=0 || height<=0 || width>32768 || height>4096) return false;
    const int wantedStride=(std::max(width,MulDiv(reserve.cx,dpi,96))+15)&~15;
    const int wantedCapacity=std::max(height,MulDiv(reserve.cy,dpi,96));
    if (wantedStride<=0 || wantedStride>32768 || wantedCapacity<=0 || wantedCapacity>4096) return false;
    const bool shrink=bitmap_ && (stride_>wantedStride*2 || capacity_>wantedCapacity*2);
    const int stride=shrink?wantedStride:std::max(stride_,wantedStride);
    const int capacity=shrink?wantedCapacity:std::max(capacity_,wantedCapacity);
    if (bitmap_ && stride_==stride && capacity_==capacity) {
        w_=width;
        h_=height;
        left_=0;
        right_=w_;
        return true;
    }
    if (!dc_) dc_=CreateCompatibleDC(nullptr);
    if (!dc_) return false;
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),stride,-capacity,1,32,BI_RGB};
    void* pixels{};
    auto bitmap=CreateDIBSection(dc_,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    if (!bitmap) return false;
    auto old=SelectObject(dc_,bitmap);
    if (!old || old==HGDI_ERROR) {DeleteObject(bitmap);return false;}
    if (!previous_) previous_=old;
    if (bitmap_) DeleteObject(bitmap_);
    bitmap_=bitmap;
    canvas_=static_cast<Pixel*>(pixels);
    stride_=stride;
    capacity_=capacity;
    w_=width;
    h_=height;
    left_=0;
    right_=w_;
    weights_.resize(capacity_+16);
    return true;
}

bool DockGlass::Prepare(RECT rect,int dpi,const DockPalette& palette,DockStyle style,bool edgeToEdge) {
    const int height=rect.bottom-rect.top,width=rect.right-rect.left;
    if (style==DockStyle::Frosted && !palette.transparent) style=DockStyle::Opaque;
    // 纯色与全透明底板不依赖壁纸，后台取色完成时不必重新合成。
    const unsigned generation=style==DockStyle::Frosted?palette.revision:unsigned(palette.dark);
    if (style_==style && generation_==generation && scale_==dpi && rect.left==plateX_ && rect.top==plateY_ &&
        width==plateW_ && height==plateH_ && edgeToEdge_==edgeToEdge) return false;
    edgeToEdge_=edgeToEdge;
    style_=style;
    generation_=generation;
    scale_=dpi;
    plateX_=rect.left;
    plateY_=rect.top;
    plateH_=height;
    plateW_=width;
    if (style==DockStyle::Transparent) {
        plate_.clear();
        bright_=true; // 无法预测底图明暗，给运行标记保留深色轮廓。
        return true;
    }
    plate_.resize(size_t(width)*height);
    const double s=dpi/96.;
    const double radius=std::min(21.5*s,height*.365);
    const bool frosted=style==DockStyle::Frosted;
    const auto* band=frosted?glass::find(palette.bands,{(rect.left+rect.right)/2,(rect.top+rect.bottom)/2}):nullptr;
    unsigned long long luminance=0;
    for (int y=0;y<height;++y) {
        const double ratio=(y+.5)/height;
        const auto light=frosted?glass::sheen(ratio,palette.dark):0.;
        const double dy=std::max(0.,radius-std::min(y+.5-s,height-2*s-y-.5));
        const double vertical=1.-ratio*2.;
        for (int x=0;x<width;++x) {
            const double dx=edgeToEdge?0.:std::max(0.,radius+2*s-std::min(x+.5,width-x-.5));
            const double distance=edgeToEdge?-std::min(y+.5,height-y-.5):std::sqrt(dx*dx+dy*dy)-radius;
            const double inward=-distance/s;
            const double rim=std::clamp(1.-std::abs(inward-.63)/1.16,0.,1.);
            const double glow=std::clamp(1.-std::abs(inward-1.92)/1.53,0.,1.);
            const auto cover=tone(255*(.50-distance));
            const auto shade=tone((32.-vertical*19.)*std::clamp(1.+inward/2.45,0.,1.));
            const auto shadow=Pixel(shade)<<24;
            auto& pixel=plate_[y*width+x];
            if (!cover) {pixel=shadow;continue;}
            // 只有背景、缩放、位置或应用数量变化才重建底板。边缘轻微折射，颗粒固定在屏幕。
            Pixel c=palette.dark?0xff20242a:0xffe6ebf2;
            if (frosted) {
                const int noise=glass::grain(plateX_+x,plateY_+y);
                const double bend=std::clamp(1.-inward/6.,0.,1.)*s*.52;
                const int sx=plateX_+x+int(bend*dx*(x*2<width?1.:-1.)/s);
                const int sy=plateY_+y+int(bend*dy*vertical/s);
                c=faded(glass::tint(glass::sample(band,sx,sy),palette.dark,light,noise),231);
            }
            if (rim>0.) c=mix(c,0xffffffff,tone(rim*(122+vertical*58)));
            if (glow>0.) c=mix(c,0xff1d2638,tone(glow*(21-vertical*12)));
            pixel=cover==255?c:mix(shadow,c,cover);
            if (y==height/2) luminance+=(c>>16&255)*3+(c>>8&255)*6+(c&255);
        }
    }
    bright_=luminance>=static_cast<unsigned long long>(width)*1070;
    return true;
}
void DockGlass::RestorePlate(RECT plate) {
    const int x0=std::max<int>(left_,plate.left),x1=std::min<int>(right_,plate.right);
    if (x0>=x1) return;
    for (int y=0;y<plateH_;++y) {
        auto dest=canvas_+(plate.top+y)*stride_+x0;
        // 分层窗口的零透明度像素会透传鼠标。与屏幕底边共用最小命中层，空隙也能点击。
        if (style_==DockStyle::Transparent) std::fill_n(dest,x1-x0,0x01000000u);
        else std::memcpy(dest,plate_.data()+y*plateW_+(x0-plate.left),size_t(x1-x0)*sizeof(Pixel));
    }
}

void PixelSurface::Stamp(const DockTile& tile,Face face,bool pressed) {
    if (face.side<=0) return;
    if (pressed) {
        const int press=face.side/24;
        face.x+=press;
        face.y+=3*press/2;
        face.side-=press*2;
    }
    // 只对目标像素的范围取整。主体与阴影的采样位置保持连续，不在边距变化时跳级。
    const double body=face.side/64.;
    const double startX=face.x/64.-body*.125,startY=face.y/64.-body*.125;
    const double span=body*1.25;
    const int left=static_cast<int>(std::floor(startX)),top=static_cast<int>(std::floor(startY));
    const int width=static_cast<int>(std::ceil(startX+span))-left;
    const int height=static_cast<int>(std::ceil(startY+span))-top;
    const int begin=std::max(0,left_-left),end=std::min(width,right_-left);
    if (end<=begin) return;
    const bool useHalf=span*2<=tile.size;
    const auto* src=useHalf?tile.half.data():tile.full.data();
    const int n=useHalf?tile.size/2:tile.size;
    if (weights_.size()<size_t(width)) weights_.resize(width);
    const int step=static_cast<int>(std::lround(n*65536./span));
    const int x0=static_cast<int>(std::lround((left+.5-startX)*step))-32768;
    const int y0=static_cast<int>(std::lround((top+.5-startY)*step))-32768;
    const int limit=(n-1)*256-1;
    for (int x=begin;x<end;++x) weights_[x]=std::clamp((x0+step*x)>>8,0,limit);
    for (int y=std::max(-top,0);y<std::min(height,h_-top);++y) {
        const unsigned v=std::clamp((y0+step*y)>>8,0,limit);
        auto a=src+(v>>8)*n;
        auto b=a+n;
        auto row=canvas_+(y+top)*stride_;
        int x=begin;
#if defined(_M_X64)
        if (!pressed) {
            const auto fy=_mm_set1_epi16(static_cast<short>(v&255));
            for (;x+1<end;x+=2) {
                const auto u=weights_[x],w=weights_[x+1];
                const auto i=u>>8,j=w>>8;
                const auto first=interpolate(unpack(a+i),unpack(b+i),fy);
                const auto second=interpolate(unpack(a+j),unpack(b+j),fy);
                const auto fx=_mm_set_epi64x((w&255)*0x1000100010001LL,(u&255)*0x1000100010001LL);
                composePair(row+(left+x),interpolate(_mm_unpacklo_epi64(first,second),
                                                  _mm_unpackhi_epi64(first,second),fx));
            }
        }
#endif
        for (;x<end;++x) {
            auto u=weights_[x];
            auto j=u>>8;
            auto c=mix(mix(a[j],b[j],v&255),mix(a[j+1],b[j+1],v&255),u&255);
            if (pressed) c=(c&0xff000000)|(faded(c,201)&0xffffff);
            row[left+x]=over(row[left+x],c);
        }
    }
}

void DockGlass::DrawPreview(const Glyph& g,int dpi) {
    const auto& tile=g.preview;
    // 缩略图由系统在上层合成。底层保留完整命中面，圆角外只有细边和投影。
    const int pad=std::max(1,MulDiv(1,dpi,96));
    auto well=[&](Box box,int radius,Pixel fill) {
        const int extent=pad*3;
        const int left=std::max(left_,box.x-extent),right=std::min(right_,box.right()+extent);
        const int top=std::max(0,box.y-extent),bottom=std::min(h_,box.bottom()+extent);
        for (int y=top;y<bottom;++y) {
            const auto dy=std::max(0.,radius+.5-std::min(y+1-box.y,box.bottom()-y));
            for (int x=left;x<right;++x) {
                const auto dx=std::max(0.,radius+.5-std::min(x+1-box.x,box.right()-x));
                auto& pixel=canvas_[y*stride_+x];
                const auto distance=std::sqrt(dx*dx+dy*dy)-radius;
                const auto rim=tone(200.*(.5+(pad*.78-distance)));
                const auto shade=tone(95.*(1.-distance/extent));
                pixel=mix(over(pixel,shade<<24),0xffffffff,rim);
                pixel=mix(pixel,fill,tone(255.*(.5-distance)));
            }
        }
    };
    well(tile.frame,tile.corner,0xff363c47);
}

int DockGlass::PreviewAlertAt(POINT client) const {
    // 使用这一帧实际绘制的缩略图，涵盖等比留白、按下缩放和分数缩放的取整。
    for (int i=0;i<int(previousGlyphs_.size());++i) {
        const auto& g=previousGlyphs_[i];
        if (g.alert && g.preview.frame.w && PreviewAlert::At(g.preview.frame,scale_/96.).Contains(client.x,client.y))
            return i;
    }
    return -1;
}

void DockGlass::DrawAlert(const Glyph& g,int dpi) {
    const double scale=dpi/96.;
    const auto& frame=g.preview.frame;
    // 系统缩略图在独立的上层窗口。将圆心放在外框右侧，避免被缩略图遮挡。
    const double r=std::clamp(g.icon.side/64.*.108,3.6*scale,6.5*scale);
    const auto [cx,cy,radius]=frame.w ? PreviewAlert::At(frame,scale) :
        PreviewAlert{(g.icon.x+g.icon.side)/64.-r*.68,g.icon.y/64.+r*.68,r};
    const double extent=radius+4.*scale+1.;
    const int left=std::max(left_,int(std::floor(cx-extent))),right=std::min(right_,int(std::ceil(cx+extent)));
    if (left>=right) return;
    const int top=std::max(0,int(std::floor(cy-extent))),bottom=std::min(h_,int(std::ceil(cy+extent)));
    const Pixel rim=bright_?0xfffff8f6:0xff38272c;
    for (int y=top;y<bottom;++y) for (int x=left;x<right;++x) {
        const double dx=x+.5-cx,dy=y+.5-cy;
        const double distance=std::sqrt(dx*dx+dy*dy)-radius;
        const double shadow=std::sqrt(dx*dx+(dy-scale)*(dy-scale))-radius;
        auto& p=canvas_[y*stride_+x];
        p=over(p,Pixel(tone(88.*(1.-shadow/(3.*scale))))<<24);
        p=mix(p,rim,tone(255*(.5+1.14*scale-distance)));
        p=distance<=-.5?0xffff3b30u:mix(p,0xffff3b30u,tone(255*(.5-distance)));
    }
}

bool DockGlass::Compose(POINT origin,int dpi,const Model& m,const Layout& l,PointerState state,DockPalette& palette,bool full,
                        int footer,const DockThumbnails* previews) {
    const auto rect=l.bounds.pixels(dpi);
    full|=w_!=rect.right-rect.left || h_!=rect.bottom-rect.top+footer;
    const auto reserve=DockMotion::BufferSize(l,m.dockMagnify?m.dockZoom:0);
    if (dpi<48 || !l.viewport.h || !Buffer(rect.right-rect.left,rect.bottom-rect.top+footer,dpi,reserve)) return false;
    auto px=[&](Box b) {
        b.x+=l.bounds.x;
        b.y+=l.bounds.y;
        auto r=b.pixels(dpi);
        OffsetRect(&r,-rect.left,-rect.top);
        return r;
    };
    const auto plate=px(l.viewport);
    if (plate.top<0 || plate.left<0 || plate.right>w_ || plate.bottom>h_ ||
        plate.right<=plate.left || plate.bottom<=plate.top) return false;
    RECT absolute=plate;
    OffsetRect(&absolute,origin.x,origin.y);
    full|=Prepare(absolute,dpi,palette,m.dockStyle);
    full|=previousGlyphs_.size()!=l.buttons.size();
    // 上一帧和本帧变化区域的并集包括图标外的阴影、指示点及分隔线。
    left_=full?0:w_;
    right_=full?w_:0;
    // 覆盖缩略图右上角外伸的通知点、描边和阴影，旧帧和新帧使用相同边距。
    const int margin=MulDiv(16,dpi,96)+1;
    auto dirty=[&](const Glyph& g) {
        left_=std::min(left_,std::max(0,std::min(g.hit.x,g.icon.x/64)-margin));
        right_=std::max(right_,std::min(w_,std::max(g.hit.right(),(g.icon.x+g.icon.side)/64)+margin));
    };
    if (glyphs_.capacity()<l.buttons.size()) glyphs_.reserve(l.buttons.size());
    glyphs_.clear();
    // 拖动时只强调常驻与运行区域的分隔线，收起下载区的次要线条。
    const auto gap=[](Action a){return a==Action::DockGap || a==Action::None;};
    const bool placing=std::ranges::any_of(l.buttons,gap,&Button::action);
    int previous=-1;
    for (int i=0;i<static_cast<int>(l.buttons.size());++i) {
        const auto& b=l.buttons[i];
        // 只有放大产生的上伸区域需要连续命中，跳跃部分由实际绘制像素接收鼠标。
        auto continuous=b.box;
        continuous.y+=b.bounceExtension;
        continuous.h-=b.bounceExtension;
        const auto hit=px(continuous);
        auto& g=glyphs_.emplace_back();
        g.hit={hit.left,hit.top,hit.right-hit.left,hit.bottom-hit.top};
        if (!placing && previous>=0 && hit.left-previous>=MulDiv(9,dpi,96)) g.divider=(hit.left+previous)/2;
        previous=hit.right;
        g.action=b.action;
        g.alert=b.alert;
        g.down=i==state.pressed;
        if (g.action==Action::RestoreWindow) {
            const auto* item=m.DockItem(b.index);
            if (!item) return false;
            g.image=item->icon;
            if (previews) g.preview=previews->Find(item->handle);
            // 受保护或无法注册预览的窗口仍可用原生图标准确还原。
            if (!g.preview.frame.w) g.action=Action::Switch;
        } else if (g.action==Action::Switch) {
            const auto* item=m.DockItem(b.index);
            if (!item) return false;
            g.active=item->isActive;
            if (b.index==m.explorer) g.action=Action::Directory;
            else g.image=b.dockSlot>=0?m.DockIcon(b.dockSlot):item->icon;
        } else if (g.action==Action::LaunchPin) {
            g.action=Action::Switch;
            g.image=m.DockIcon(b.index);
        }
        g.mark=b.action==Action::Switch;
        auto glyph=b.icon;
        if (b.action==Action::RestoreWindow && g.action==Action::Switch) {
            const int side=std::min(glyph.w,glyph.h*7/10);
            glyph={glyph.x+(glyph.w-side)/2,glyph.y+(glyph.h-side)/2,side,side};
        }
        if (glyph.w<=0) {
            int size=i==state.hot?17:14;
            glyph={b.box.x+(b.box.w-size)/2,b.box.y+(b.box.h-size)/2,size,size};
        }
        g.icon={MulDiv((glyph.x+l.bounds.x)*64+b.fine.x,dpi,96)-rect.left*64,
                MulDiv((glyph.y+l.bounds.y)*64+b.fine.y,dpi,96)-rect.top*64,
                MulDiv(glyph.w*64+b.fine.size,dpi,96)};
        if (!full && previousGlyphs_[i]!=g) {dirty(g);dirty(previousGlyphs_[i]);}
    }
    previousGlyphs_.swap(glyphs_);
    const auto split=placing?DockReorder::Divider(l):DockReorder::Boundary{};
    const int lineX=split.visible<0?-1:MulDiv(l.bounds.x+split.visible,dpi,96)-rect.left;
    if (lineX!=dragLine_) {
        for (int x:{lineX,dragLine_}) if (x>=0) {
            left_=std::min(left_,std::max(0,x-margin));
            right_=std::max(right_,std::min(w_,x+margin));
        }
        dragLine_=lineX;
    }
    if (left_>=right_) return true;
    for (int y=0;y<h_;++y) {
        auto row=canvas_+y*stride_;
        std::fill(row+left_,row+right_,0u);
        // 延伸到屏幕最下沿。微小的垂直抖动不会触发收放，也不用精确瞄准最后一行。
        if (y>=plate.bottom) {
            const auto a=std::max<int>(left_,plate.left),b=std::min<int>(right_,plate.right);
            if (a<b) std::fill(row+a,row+b,0x01000000u);
        }
    }
    RestorePlate(plate);
    auto line=[&](int x) {
        auto color=bright_?0xff151a27:0xffffffff;
        const int d=std::max(1,MulDiv(1,dpi,96));
        const int margin=std::max(3L,(plate.bottom-plate.top)/5);
        for (int y=plate.top+margin;y<plate.bottom-margin;++y) {
            auto row=canvas_+y*stride_;
            for (int j=0;j<d && x+j>=left_ && x+j<right_;++j) row[x+j]=mix(row[x+j],color,71);
            if (x+d>=left_ && x+d<right_) row[x+d]=mix(row[x+d],0xffffffff,38);
        }
    };
    auto indicator=[&](int cx,bool active) {
        const double radius=(active?2.30:2.02)*dpi/96.;
        const int distance=static_cast<int>(std::ceil(radius+1.5*dpi/96.));
        const int cy=plate.bottom-MulDiv(l.viewport.h<60?5:6,dpi,96);
        // 始终用白点表示运行状态，浅色底板增加一圈柔和的暗边。
        for (int y=std::max(0,cy-distance);y<std::min(h_,cy+distance);++y)
            for (int x=std::max(left_,cx-distance);x<std::min(right_,cx+distance);++x) {
                const double a=x+.5-cx,b=y+.5-cy;
                const double cover=radius+.5-std::sqrt(a*a+b*b);
                auto& p=canvas_[y*stride_+x];
                if (bright_) p=mix(p,0xff132437,tone(108*std::clamp(cover+.95*dpi/96.,0.,1.)));
                p=cover>=1.?0xffffffff:mix(p,0xffffffff,tone(255*cover));
            }
    };
    // 先铺连续的透明命中区，再绘制图标，避免在间隙处反复触发鼠标离开。
    int prev=-1,top=plate.top;
    for (const auto& g:previousGlyphs_) {
        const auto& hit=g.hit;
        const int x0=std::max(left_,prev>=0?std::min(prev,hit.x):hit.x);
        const int x1=std::min(right_,hit.right());
        if (x1>x0) for (int y=std::max(0,hit.y);y<plate.top;++y) {
            auto row=canvas_+y*stride_;
            const int start=y<top?std::max(x0,hit.x):x0;
            if (x1>start) std::fill(row+start,row+x1,0x01000000u);
        }
        prev=hit.right();
        top=hit.y;
        // 先画落点，保证快速反向时相邻图标从上方滑过。
        if (g.divider>=0) line(g.divider);
        if (g.action==Action::DockGap) {
            // 动画中只揭示对应分区内的落点，不让分隔线穿过圆角空位。
            const int left=left_,right=right_;
            if (split.target!=split.visible) {
                const int target=MulDiv(l.bounds.x+split.target,dpi,96)-rect.left;
                const int pad=MulDiv(4,dpi,96);
                if (g.hit.x+g.hit.w/2<target) right_=std::min(right_,dragLine_-pad);
                else left_=std::max(left_,dragLine_+pad);
            }
            Stamp(palette.art.Get(g.action,nullptr,dpi),g.icon,false);
            left_=left;
            right_=right;
        }
    }
    if (dragLine_>=0) {
        const auto ink=bright_?0xff183052:0xffeff8ff;
        const int thickness=std::max(1,MulDiv(2,dpi,96));
        const int x0=dragLine_-thickness/2;
        const int inset=MulDiv(10,dpi,96);
        for (int y=plate.top+inset;y<plate.bottom-inset;++y) {
            auto row=canvas_+y*stride_;
            for (int x=std::max(left_,x0);x<std::min(right_,x0+thickness);++x)
                row[x]=mix(row[x],ink,bright_?152:186);
        }
    }
    for (const auto& g:previousGlyphs_) {
        if (gap(g.action)) continue;
        const auto& icon=g.icon;
        if (icon.x>=(right_+margin)*64 || icon.x+icon.side<=(left_-margin)*64) continue;
        if (g.action==Action::RestoreWindow) DrawPreview(g,dpi);
        else Stamp(palette.art.Get(g.action,g.image,dpi),icon,g.down);
        if (g.mark) indicator((icon.x+icon.side/2+32)/64,g.active);
    }
    for (const auto& g:previousGlyphs_) if (g.alert && !gap(g.action)) DrawAlert(g,dpi);
    return true;
}

bool DockGlass::Present(HWND hwnd,POINT origin,int dpi,const Model& m,const Layout& l,PointerState pointer,DockPalette& palette,
                        int footer,const DockThumbnails* previews) {
    const bool full=!submitted_ || lastWindow_!=hwnd || lastAt_.x!=origin.x || lastAt_.y!=origin.y;
    if (!Compose(origin,dpi,m,l,pointer,palette,full,footer,previews)) {submitted_=false;return false;}
    if (left_>=right_) return true;
    lastAt_=origin;
    lastWindow_=hwnd;
    RECT clip{left_,0,right_,h_};
    submitted_=Submit(hwnd,origin,left_==0 && right_==w_?nullptr:&clip);
    return submitted_;
}
bool PixelSurface::Submit(HWND hwnd,POINT origin,const RECT* dirty) {
    SIZE size{w_,h_};
    POINT source{};
    BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
    if (dirty) {
        UPDATELAYEREDWINDOWINFO info{sizeof(info),nullptr,&origin,&size,dc_,&source,0,&blend,ULW_ALPHA,dirty};
        if (UpdateLayeredWindowIndirect(hwnd,&info)) return true;
    }
    return !!UpdateLayeredWindow(hwnd,nullptr,&origin,&size,dc_,&source,0,&blend,ULW_ALPHA);
}
bool DockGlass::DrawTo(HDC target,POINT origin,int dpi,const Model& m,const Layout& l,PointerState pointer,DockPalette& palette) {
    const bool full=!submitted_ || lastWindow_ || lastAt_.x!=origin.x || lastAt_.y!=origin.y;
    submitted_=Compose(origin,dpi,m,l,pointer,palette,full);
    lastWindow_=nullptr;
    lastAt_=origin;
    return submitted_ && CopyTo(target,origin);
}
bool PixelSurface::CopyTo(HDC target,POINT origin) {
    const BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
    return !!AlphaBlend(target,origin.x,origin.y,w_,h_,dc_,0,0,w_,h_,blend);
}
DockGhost::~DockGhost() {
    if (window_) DestroyWindow(window_);
}

POINT DockGhost::Origin(POINT cursor,int dpi) {
    return {cursor.x-MulDiv(80,dpi,96)/2,cursor.y-MulDiv(56,dpi,96)};
}
void DockGhost::Move(POINT cursor,int dpi,HICON icon,int badge,DockPalette& palette) {
    const auto at=Origin(cursor,dpi);
    if (!window_) {
        window_=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TOPMOST|WS_EX_LAYERED|WS_EX_TRANSPARENT,
            L"STATIC",L"",WS_POPUP,at.x,at.y,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if (!window_) return;
    }
    if (badge_==badge && MulDiv(80,dpi,96)==w_) {
        SetWindowPos(window_,nullptr,at.x,at.y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
        return;
    }
    if (Compose(dpi,icon,badge,palette) && Submit(window_,at)) {
        badge_=badge;
        ShowWindow(window_,SW_SHOWNOACTIVATE);
    }
}
bool DockGhost::DrawTo(HDC target,POINT cursor,int dpi,HICON icon,int badge,DockPalette& palette) {
    return Compose(dpi,icon,badge,palette) && CopyTo(target,Origin(cursor,dpi));
}
bool DockGhost::Compose(int dpi,HICON icon,int badge,DockPalette& palette) {
    const int side=MulDiv(80,dpi,96);
    if (!Buffer(side,side,dpi)) return false;
    std::fill_n(canvas_,stride_*h_,0u);
    const auto size=MulDiv(58,dpi,96);
    const auto pad=(side-size)/2;
    Stamp(palette.art.Get(Action::Switch,icon,dpi),{pad*64,pad*64,size*64},false);
    if (badge) {
        const double unit=dpi/96.;
        const Pixel color=badge>0?0xff1aa958:0xff687084;
        for (int y=0;y<side;++y) for (int x=0;x<side;++x) {
            const double dx=std::abs((x+.5)/unit-65.),dy=std::abs((y+.5)/unit-14.);
            const double dist=std::sqrt(dx*dx+dy*dy);
            if (dist>12.) continue;
            const double sign=std::min(std::max(dx-5.,dy-1.1),badge>0?std::max(dy-5.,dx-1.1):12.);
            const double border=std::min(9.-dist,sign);
            const Pixel pixel=mix(0xffffffff,color,tone(255.*(.5+border*unit)));
            auto& bg=canvas_[y*stride_+x];
            bg=over(bg,faded(pixel,tone(255.*(.5+(10.5-dist)*unit))));
        }
    }
    return true;
}
} // namespace lume
