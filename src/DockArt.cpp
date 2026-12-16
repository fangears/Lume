#include "DockArt.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>

namespace lume {
namespace {
using namespace Gdiplus;

// 图标在 100 × 100 画布内绘制，两侧留出阴影。绘制路径不依赖字体和系统字体版本。
void rounded(GraphicsPath& path,REAL x,REAL y,REAL w,REAL h,REAL radius) {
    const REAL d=std::min({w,h,2*radius});
    path.AddArc(x,y,d,d,180,90);
    path.AddArc(x+w-d,y,d,d,270,90);
    path.AddArc(x+w-d,y+h-d,d,d,0,90);
    path.AddArc(x,y+h-d,d,d,90,90);
    path.CloseFigure();
}
struct Art {
    Graphics& g;
    void panel(REAL x,REAL y,REAL w,REAL h,REAL radius,ARGB top,ARGB bottom,ARGB edge=0) {
        GraphicsPath path;
        rounded(path,x,y,w,h,radius);
        LinearGradientBrush fill(PointF(x,y-1),PointF(x,y+h+1),Color(top),Color(bottom));
        g.FillPath(&fill,&path);
        if (edge) {
            Pen pen(Color(edge),1.45f);
            g.DrawPath(&pen,&path);
        }
    }
    void dot(REAL x,REAL y,REAL radius,ARGB color) {
        SolidBrush brush{Color(color)};
        g.FillEllipse(&brush,x-radius,y-radius,radius*2,radius*2);
    }
    void lines(std::initializer_list<PointF> points,REAL weight,ARGB color) {
        Pen pen(Color(color),weight);
        pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
        pen.SetLineJoin(LineJoinRound);
        g.DrawLines(&pen,points.begin(),static_cast<int>(points.size()));
    }
    void tile(ARGB top,ARGB bottom) {
        // 外轮廓用一组连续的三次曲线，角部比普通圆角矩形过渡更缓。
        GraphicsPath p;
        p.AddBezier(50.f,1.f,87.f,1.f,99.f,1.f,99.f,36.f);
        p.AddBezier(99.f,36.f,99.f,92.f,99.f,99.f,66.f,99.f);
        p.AddBezier(66.f,99.f,8.f,99.f,1.f,99.f,1.f,66.f);
        p.AddBezier(1.f,66.f,1.f,9.f,1.f,1.f,34.f,1.f);
        p.CloseFigure();
        LinearGradientBrush fill(PointF(50,0),PointF(50,100),Color(top),Color(bottom));
        g.FillPath(&fill,&p);
        LinearGradientBrush shine(PointF(50,0),PointF(50,100),Color(0xb8ffffff),Color(0x300c1c3c));
        Pen pen(&shine,1.55f);
        g.DrawPath(&pen,&p);
    }
    void folder(bool downloads) {
        if (downloads) {
            panel(1,14,46,32,9,0xff78d9ff,0xff3296db);
            panel(1,23,98,67,10,0xff5fc2fa,0xff1684d8);
            panel(9,27,82,39,6,0xffffffff,0xffe3f1ff);
            panel(2,33,96,59,9,0xffa4e4ff,0xff51adf8,0xaff9feff);
            lines({{50,46},{50,72}},6.8f,0xff1666ac);
            lines({{37,62},{50,75},{63,62}},6.8f,0xff1666ac);
            return;
        }
        tile(0xff56ccff,0xff0a69f7);
        panel(16,25,32,26,6,0xffabecff,0xff72b0ff);
        panel(16,31,68,42,7,0xff9cdeff,0xff67b2ff);
        panel(21,36,58,28,4,0xffecfbff,0xffc8e9ff);
        panel(16,41,68,36,7,0xffffffff,0xffd8f2ff,0xbfffffff);
    }
    void draw(Action a) {
        switch (a) {
        case Action::Directory: case Action::Downloads: folder(a==Action::Downloads); break;
        case Action::Start: {
            tile(0xfffdfdff,0xffced4e0);
            constexpr ARGB colors[9]={0xff12acff,0xfffe5a54,0xffffaf0e,
                0xff18c279,0xff5458ef,0xfffa5795,0xffae59e8,0xff1399f5,0xff1fcebe};
            int i=0;
            for (int y=0;y<3;++y) for (int x=0;x<3;++x) {
                auto c=colors[i++];
                panel(18.f+x*23,18.f+y*23,18,18,5.1f,c,c,0x22093965);
            }
            break;
        }
        case Action::Mission: {
            // 同一块底板上平铺三扇不同大小的窗口，与九宫格开始菜单区分。
            tile(0xff40619c,0xff142842);
            panel(11,18,44,64,7,0xffedfdff,0xff8de0f4,0xb6ffffff);
            panel(16,31,34,46,4,0xff65cafa,0xff3073e0);
            panel(61,18,28,27,6,0xfffdfffa,0xffc4ffee,0xa6ffffff);
            panel(65,27,20,14,3,0xff62e9c4,0xff12b1ab);
            panel(61,51,28,31,6,0xfffff9ff,0xffe3d8ff,0xa6ffffff);
            panel(65,60,20,18,3,0xffc89eff,0xff8c65ea);
            for (int i=0;i<3;++i) dot(19.f+6*i,24,1.7f,0xff477fb0);
            break;
        }
        case Action::RestoreWindow:
            panel(1,12,94,72,10,0xfff8fbff,0xffb4cce9,0xfffbfdff);
            panel(6,29,84,49,5,0xff93b9ee,0xff486ab3);
            for (int i=0;i<3;++i) dot(12.f+i*9.f,21,2.8f,0xff6884a6);
            lines({{15,41},{55,41}},4,0xc8ffffff);
            lines({{15,51},{39,51}},4,0x96ffffff);
            break;
        case Action::Trash: {
            GraphicsPath path;
            path.AddLine(14,20,22,87);
            path.AddBezier(22,87,23,100,77,100,78,87);
            path.AddLine(78,87,86,20);
            path.CloseFigure();
            LinearGradientBrush glass(PointF(13,0),PointF(87,0),Color(0xffe1e6f2),Color(0xff94a5be));
            Color cs[]={Color(0xffb2bfd2),Color(0xfff4f6fd),Color(0xffdadfe8),Color(0xffa3b3ca),Color(0xffe3edf8)};
            REAL pos[]={0,.18f,.52f,.88f,1};
            glass.SetInterpolationColors(cs,pos,5);
            g.FillPath(&glass,&path);
            Pen edge(Color(0xccfaffff),1.7f);
            g.DrawPath(&edge,&path);
            for (int i=-3;i<=3;++i)
                lines({{50.f+8*i,34},{50.f+6*i,82}},2.5f,0x32627693);
            SolidBrush rim{Color(0xfff7faff)},inner{Color(0xff92a1b6)};
            g.FillEllipse(&rim,12,6,76,25);
            g.FillEllipse(&inner,17,10,66,16);
            break;
        }
        case Action::Previous: case Action::Next:
            if (a==Action::Previous) lines({{65,17},{32,50},{65,83}},16,0xf6233244);
            else lines({{35,17},{68,50},{35,83}},16,0xf6233244);
            break;
        case Action::DockGap: {
            // 深色半透明底和浅色细边让落点在深浅两种玻璃上都可辨认。
            GraphicsPath path;
            rounded(path,1.6f,1.6f,96.8f,96.8f,25.f);
            LinearGradientBrush fill(Point(0,0),Point(0,100),Color(0x5c102849),Color(0x33153257));
            g.FillPath(&fill,&path);
            Pen edge(Color(0xb6e6f6ff),3.f);
            g.DrawPath(&edge,&path);
            break;
        }
        default:
            tile(0xff85b9ef,0xff2a60ae);
            panel(17,21,66,58,6,0xfffefeff,0xffa6d7ff);
            panel(21,33,58,42,3,0xff64b4ff,0xff2766da);
        }
    }
};

bool nativeIcon(Pixel* pixels,int width,int pad,HICON icon) {
    if (!icon) return false;
    HDC dc=CreateCompatibleDC(nullptr);
    if (!dc) return false;
    BITMAPINFO fmt{};
    fmt.bmiHeader={sizeof(BITMAPINFOHEADER),width,-width,1,32,BI_RGB};
    void* bits{};
    const auto bmp=CreateDIBSection(dc,&fmt,DIB_RGB_COLORS,&bits,nullptr,0);
    if (!bmp) {DeleteDC(dc); return false;}
    const auto old=SelectObject(dc,bmp);
    const int n=width-2*pad;
    const int count=width*width;
    const auto src=static_cast<Pixel*>(bits);
    std::fill_n(src,count,0u);
    const bool ok=!!DrawIconEx(dc,pad,pad,icon,n,n,0,nullptr,DI_NORMAL);
    GdiFlush();
    std::copy_n(src,count,pixels);
    // 旧式图标只有单色遮罩。黑白底各绘制一次，重建正确的透明通道。
    if (ok && std::none_of(pixels,pixels+count,[](Pixel c){return c>>24;})) {
        std::fill_n(src,count,0xffffffffu);
        DrawIconEx(dc,pad,pad,icon,n,n,0,nullptr,DI_NORMAL);
        GdiFlush();
        for (int i=0;i<count;++i) {
            const int a=255-std::max(0,int(src[i]&255)-int(pixels[i]&255));
            pixels[i]=(pixels[i]&0xffffff)|(Pixel(a)<<24);
        }
    }
    SelectObject(dc,old);
    DeleteObject(bmp);
    DeleteDC(dc);
    return ok;
}

void shadow(std::vector<Pixel>& data,int w) {
    // 两次分离卷积只在备图时执行，运动中阴影随图标一起缩放。
    std::vector<BYTE> a(data.size()),tmp(data.size());
    for (size_t i=0;i<data.size();++i) a[i]=static_cast<BYTE>(data[i]>>24);
    const int radius=std::max(1,w/28),span=2*radius+1;
    auto blur=[&](const auto& source,auto& dest) {
        for (int y=0;y<w;++y) {
            int sum=0;
            for (int x=-radius;x<w;++x) {
                if (x+radius<w) sum+=source[y*w+x+radius];
                if (x>radius) sum-=source[y*w+x-radius-1];
                if (x>=0) dest[x*w+y]=static_cast<BYTE>(sum/span);
            }
        }
    };
    for (int i=0;i<2;++i) {blur(a,tmp);blur(tmp,a);}
    const int offset=(w/28)*w;
    for (int i=offset;i<w*w;++i) {
        auto& c=data[i];
        unsigned alpha=(255-(c>>24))*a[i-offset]*79u/65025u;
        c+=alpha<<24;
    }
}
Pixel halfPixel(Pixel a,Pixel b,Pixel c,Pixel d) {
    constexpr Pixel lanes=0x00ff00ff;
    auto sum=[](Pixel a,Pixel b,Pixel c,Pixel d) {
        return (((a&lanes)+(b&lanes)+(c&lanes)+(d&lanes)+0x20002)>>2)&lanes;
    };
    return sum(a,b,c,d)|(sum(a>>8,b>>8,c>>8,d>>8)<<8);
}
} // namespace

void DockTile::Build(Action action,HICON image,int resolution) {
    const int pad=resolution/8;
    size=resolution+2*pad;
    full.assign(size_t(size)*size,0);
    if (action!=Action::Switch || !nativeIcon(full.data(),size,pad,image)) {
        Bitmap bitmap(size,size,size*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(full.data()));
        Graphics g(&bitmap);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.TranslateTransform(static_cast<REAL>(pad),static_cast<REAL>(pad));
        g.ScaleTransform(resolution/100.f,resolution/100.f);
        Art{g}.draw(action);
    }
    if (action!=Action::Previous && action!=Action::Next && action!=Action::DockGap) shadow(full,size);
    half.resize(full.size()/4);
    for (int y=0;y<size;y+=2) for (int x=0;x<size;x+=2) {
        const auto p=full.data()+y*size+x;
        half[y/2*(size/2)+x/2]=halfPixel(p[0],p[1],p[size],p[size+1]);
    }
}
const DockTile& DockArt::Get(Action action,HICON image,int dpi) {
    auto& tile=tiles_[{action,image}];
    const int resolution=dpi>156?160:dpi>112?128:96;
    if (tile.size<resolution*5/4) tile.Build(action,image,resolution);
    return tile;
}
void DockArt::Retain(const Model& m) {
    std::erase_if(tiles_,[&](const auto& entry){
        const auto image=entry.first.second;
        return image && std::ranges::none_of(m.windows,[&](const auto& w){return w.icon==image;}) &&
            std::ranges::none_of(m.otherWindows,[&](const auto& w){return w.icon==image;}) &&
            std::ranges::none_of(m.pins,[&](const auto& p){return p.icon.get()==image;});
    });
}
} // namespace lume
