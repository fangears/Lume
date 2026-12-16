#include "ZoneMaterial.h"
#include "DockGlass.h"
#include "GlassMaterial.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>

namespace lume {
namespace {
using namespace Gdiplus;

void outline(GraphicsPath& path,int width,int height,float radius,float inset) {
    const float w=width-inset*2,h=height-inset*2;
    const auto d=std::min({w,h,2*(radius-inset)});
    if (d<=0.f) {path.AddRectangle(Rect(0,0,width,height));return;}
    path.AddArc(inset,inset,d,d,180.f,90.f);
    path.AddArc(inset+w-d,inset,d,d,270.f,90.f);
    path.AddArc(inset+w-d,inset+h-d,d,d,0.f,90.f);
    path.AddArc(inset,inset+h-d,d,d,90.f,90.f);
    path.CloseFigure();
}

// 文件名比程序坞图标细小。仅对过亮或过暗的区域加强雾度，避免蓝黑壁纸吞掉文字。
Pixel readable(Pixel color,bool dark) {
    const int luma=(54*(color>>16&255)+183*(color>>8&255)+19*(color&255))>>8;
    if (dark && luma>80) return glass::mix(color,0xff101624,(luma-80)*216/(luma-22));
    if (!dark && luma<182) return glass::mix(color,0xfff2f7ff,(182-luma)*216/(246-luma));
    return color;
}

// 只为重绘区域计算低分辨率色样，四周各多取一格插值。采样格固定在分区内，
// 局部悬停与完整重绘在同一位置读到相同的壁纸颜色。
bool frost(Graphics& g,GraphicsPath& path,RECT clip,const GlassBand* source,POINT origin,
           int height,int dpi,bool dark) {
    const int step=std::max(1,MulDiv(7,dpi,96));
    const int left=(clip.left/step-1)*step,top=(clip.top/step-1)*step;
    const int cols=(clip.right-left+step-1)/step+1,rows=(clip.bottom-top+step-1)/step+1;
    if (cols<2 || rows<2) return false;
    std::vector<Pixel> colors(size_t(cols)*rows);
    for (int j=0;j<rows;++j) {
        const int y=top+step*j+step/2;
        const auto shine=glass::sheen(std::clamp((y+.5)/height,0.,1.),dark);
        for (int i=0;i<cols;++i) {
            const int x=origin.x+left+step*i+step/2,sy=origin.y+y;
            const auto base=glass::sample(source,x,sy);
            colors[j*cols+i]=readable(glass::tint(base,dark,shine,glass::grain(x,sy)/2),dark);
        }
    }
    Bitmap texture(cols,rows,cols*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(colors.data()));
    if (texture.GetLastStatus()!=Ok) return false;
    TextureBrush brush(&texture,WrapModeClamp);
    Matrix transform(float(step),0.f,0.f,float(step),float(left),float(top));
    if (brush.SetTransform(&transform)!=Ok) return false;
    g.SetInterpolationMode(InterpolationModeBilinear);
    return g.FillPath(&brush,&path)==Ok;
}
} // namespace

ZoneMaterial::ZoneMaterial(ZoneStyle style,const DockPalette* palette):palette_(palette) {
    frosted=style==ZoneStyle::Frosted && (!palette || palette->transparent);
    dark=style==ZoneStyle::Dark || (style==ZoneStyle::Frosted && palette && palette->dark);
}

void ZoneMaterial::Draw(HDC dc,int dpi,const Layout& l,POINT origin,bool drop) const {
    const auto bounds=l.bounds.pixels(dpi);
    const int w=bounds.right-bounds.left,h=bounds.bottom-bounds.top;
    RECT clip{},area{0,0,w,h};
    if (GetClipBox(dc,&clip)==ERROR || !IntersectRect(&clip,&area,&clip)) return;
    const float unit=dpi/96.f,radius=Radius(l.zone?View::Zone:View::Board,l)*unit;
    Graphics g(dc);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    GraphicsPath path;
    outline(path,w,h,radius,0.f);
    const auto* band=frosted && palette_?
        glass::find(palette_->bands,{origin.x+w/2,origin.y+h/2}):nullptr;
    if (!frosted || !frost(g,path,clip,band,origin,h,dpi,dark)) {
        SolidBrush fill(Color(dark?0xff272932:0xfffafbfe));
        g.FillPath(&fill,&path);
    }
    if (drop) {
        SolidBrush active(Color(dark?0x343beac1:0x3598ffda));
        g.FillPath(&active,&path);
    }
    const auto stroke=std::max(1.f,unit*(drop?2.f:1.f));
    GraphicsPath edge;
    outline(edge,w,h,radius,stroke/2);
    if (frosted && !drop) {
        LinearGradientBrush rim(Point(0,0),Point(0,h),Color(202,255,255,255),Color(79,240,247,255));
        Pen shine(&rim,stroke);
        g.DrawPath(&shine,&edge);
        GraphicsPath inner;
        outline(inner,w,h,radius,stroke*1.5f);
        Pen shadow(Color(23,20,35,60),stroke);
        g.DrawPath(&shadow,&inner);
    } else {
        Pen rim(Color(drop?(dark?0xff7bebcc:0xff007659):(dark?0xff494c56:0xffdfe5ea)),stroke);
        g.DrawPath(&rim,&edge);
    }
}
} // namespace lume
