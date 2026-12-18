#include "DockArt.h"
#include <shellapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <string>

namespace lume {
namespace {
using namespace Gdiplus;

// 只有翻页箭头和拖动落点属于程序坞自身的交互提示。
void drawControl(Graphics& g,Action action) {
    if (action==Action::DockGap) {
        GraphicsPath path;
        constexpr REAL side=50.f,nearEdge=1.6f,farEdge=100.f-nearEdge-side;
        path.AddArc(nearEdge,nearEdge,side,side,180,90);
        path.AddArc(farEdge,nearEdge,side,side,270,90);
        path.AddArc(farEdge,farEdge,side,side,0,90);
        path.AddArc(nearEdge,farEdge,side,side,90,90);
        path.CloseFigure();
        LinearGradientBrush fill(Point(0,0),Point(0,100),Color(0x5c102849),Color(0x33153257));
        g.FillPath(&fill,&path);
        Pen edge(Color(0xb6e6f6ff),3.f);
        g.DrawPath(&edge,&path);
        return;
    }
    Pen pen(Color(0xf6233244),16.f);
    pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
    pen.SetLineJoin(LineJoinRound);
    const bool back=action==Action::Previous;
    const Point points[]={{back?65:35,17},{back?32:68,50},{back?65:35,83}};
    g.DrawLines(&pen,points,3);
}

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
    return ok && std::any_of(pixels,pixels+count,[](Pixel c){return c>>24;});
}

// 仅在首次建立图集或换到高缩放屏幕时读取本机资源。无需访问用户的下载目录和回收站内容。
std::wstring systemFile(const wchar_t* name,bool windows=false) {
    wchar_t path[MAX_PATH]{};
    const auto length=windows?GetSystemWindowsDirectoryW(path,MAX_PATH):GetSystemDirectoryW(path,MAX_PATH);
    if (!length || length>=MAX_PATH) return {};
    return std::wstring(path,length)+L"\\"+name;
}

// 系统的单色四格徽标与任务栏使用相同的轮廓。沿用原图遮罩，按任务栏的
// 48 像素图标还原 1 像素外边距、2 像素分隔、四个外圆角和各格的明暗。
bool taskbarLogo(Bitmap& logo,Pixel* pixels,int width,int pad) {
    if (logo.GetWidth()!=96 || logo.GetHeight()!=96) return false;
    BitmapData source{};
    Rect bounds(0,0,96,96);
    if (logo.LockBits(&bounds,ImageLockModeRead,PixelFormat32bppARGB,&source)!=Ok) return false;
    auto sample=[&](int x,int y) {
        return reinterpret_cast<const Pixel*>(static_cast<const BYTE*>(source.Scan0)+y*source.Stride)[x];
    };
    // 其他系统版本如已有彩色资源或使用不同徽标，保留原图。
    const bool flat=sample(8,8)==0xff0078d4 && sample(87,87)==0xff0078d4 &&
        !(sample(48,24)>>24) && !(sample(24,48)>>24);
    if (flat) {
        struct Gradient { Pixel light,dark; double length; };
        constexpr Gradient colors[]={{0x4fd4ff,0x23a2e8,1.},{0x2fafee,0x0b84da,1.},
                                     {0x27a6e9,0x0078d3,.92},{0x0f89dd,0x0078d3,1.}};
        const int side=width-2*pad,margin=std::max(1,MulDiv(side,1,48));
        const int pane=side/2-2*margin;
        const double radius=side/16.;
        for (int i=0;i<4;++i) {
            const int col=i%2,row=i/2;
            const auto& gradient=colors[i];
            // 系统图中每格 38 像素，相邻两格的起点相距 42 像素。按格采样避免缝隙被插值填灰。
            for (int y=0;y<pane;++y) for (int x=0;x<pane;++x) {
                const int u=8+col*42+(2*x+1)*19/pane,v=8+row*42+(2*y+1)*19/pane;
                const double dx=std::max(0.,radius-.5-(col?pane-1-x:x));
                const double dy=std::max(0.,radius-.5-(row?pane-1-y:y));
                const auto a=Pixel((sample(u,v)>>24)*std::clamp(radius+.5-std::sqrt(dx*dx+dy*dy),0.,1.)+.5);
                const double t=std::min(1.,(x+y+1)/(2*pane*gradient.length));
                auto channel=[&](int shift) {
                    const auto light=(gradient.light>>shift)&255,dark=(gradient.dark>>shift)&255;
                    return Pixel((light*(1-t)+dark*t)*a/255+.5)<<shift;
                };
                const int left=pad+margin+col*(side/2),top=pad+margin+row*(side/2);
                pixels[(top+y)*width+left+x]=(a<<24)|channel(16)|channel(8)|channel(0);
            }
        }
    }
    logo.UnlockBits(&source);
    return flat;
}

bool startLogo(Pixel* pixels,int width,int pad) {
    const auto path=systemFile(L"@WLOGO_96x96.png");
    if (path.empty()) return false;
    Bitmap logo(path.c_str());
    if (logo.GetLastStatus()!=Ok || !logo.GetWidth() || !logo.GetHeight()) return false;
    if (taskbarLogo(logo,pixels,width,pad)) return true;
    Bitmap target(width,width,width*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(pixels));
    Graphics g(&target);
    const int side=width-2*pad;
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    return g.DrawImage(&logo,pad,pad,side,side)==Ok;
}

void systemIcon(Pixel* pixels,int width,int pad,Action action,HICON image) {
    auto draw=[&](HICON icon) {return nativeIcon(pixels,width,pad,icon);};
    auto extract=[&](const std::wstring& path,int index) {
        const int side=width-2*pad;
        HICON icon{};
        if (path.empty() || PrivateExtractIconsW(path.c_str(),index,side,side,&icon,nullptr,1,0)!=1 || !icon)
            return false;
        const bool ok=draw(icon);
        DestroyIcon(icon);
        return ok;
    };
    auto stock=[&](SHSTOCKICONID type) {
        SHSTOCKICONINFO info{sizeof(info)};
        // 优先从系统报告的资源位置读取大图，避免放大任务栏尺寸的图标。
        if (SUCCEEDED(SHGetStockIconInfo(type,SHGSI_ICONLOCATION,&info)) && extract(info.szPath,info.iIcon))
            return true;
        if (FAILED(SHGetStockIconInfo(type,SHGSI_ICON|SHGSI_LARGEICON,&info))) return false;
        const bool ok=draw(info.hIcon);
        if (info.hIcon) DestroyIcon(info.hIcon);
        return ok;
    };
    switch (action) {
    case Action::Directory:
        if (extract(systemFile(L"explorer.exe",true),0) || stock(SIID_FOLDER)) return;
        break;
    case Action::Start:
        // 旧系统没有独立徽标时使用系统自带的四格图标。
        if (startLogo(pixels,width,pad) || extract(systemFile(L"imageres.dll"),-5308)) return;
        break;
    case Action::Mission:
        // 系统双窗口图标，旧版本回退到资源管理器的窗口切换器。
        if (extract(systemFile(L"imageres.dll"),-1021) || extract(systemFile(L"explorer.exe",true),-258)) return;
        break;
    case Action::Downloads:
        if (extract(systemFile(L"imageres.dll"),-184) || stock(SIID_FOLDER)) return;
        break;
    case Action::Trash:
        if (stock(SIID_RECYCLER)) return;
        break;
    default:
        if (draw(image)) return;
        break;
    }
    if (!stock(SIID_APPLICATION)) draw(LoadIconW(nullptr,IDI_APPLICATION));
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
    if (action==Action::Previous || action==Action::Next || action==Action::DockGap) {
        Bitmap bitmap(size,size,size*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(full.data()));
        Graphics g(&bitmap);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.TranslateTransform(static_cast<REAL>(pad),static_cast<REAL>(pad));
        g.ScaleTransform(resolution/100.f,resolution/100.f);
        drawControl(g,action);
    } else {
        systemIcon(full.data(),size,pad,action,image);
        if (action!=Action::Start) shadow(full,size);
    }
    half.resize(full.size()/4);
    for (int y=0;y<size;y+=2) for (int x=0;x<size;x+=2) {
        const auto p=full.data()+y*size+x;
        half[y/2*(size/2)+x/2]=halfPixel(p[0],p[1],p[size],p[size+1]);
    }
}
const DockTile& DockArt::Get(Action action,HICON image,int dpi) {
    auto& tile=tiles_[{action,image}];
    // 开始图标的每格和缝隙在半尺寸图集中仍须占整数像素。
    const int resolution=dpi<=112?96:action==Action::Start?192:dpi>156?160:128;
    if (tile.size<resolution*5/4) tile.Build(action,image,resolution);
    return tile;
}
void DockArt::Retain(const Model& m) {
    auto findOwner=[&](HICON image) -> std::shared_ptr<HICON__> {
        for (const auto& w:m.windows) if (w.icon==image) return w.iconOwner;
        for (const auto& w:m.otherWindows) if (w.icon==image) return w.iconOwner;
        for (const auto& p:m.pins) if (p.icon.get()==image) return p.icon;
        return {};
    };
    auto inUse=[&](HICON image) {
        return std::ranges::any_of(m.windows,[&](const auto& w){return w.icon==image;}) ||
               std::ranges::any_of(m.otherWindows,[&](const auto& w){return w.icon==image;}) ||
               std::ranges::any_of(m.pins,[&](const auto& p){return p.icon.get()==image;});
    };
    std::erase_if(tiles_,[&](auto& entry){
        const auto image=entry.first.second;
        if (!image) return false;
        if (!inUse(image)) return true;
        auto& tile=entry.second;
        const auto current=findOwner(image);
        if (tile.tracked) {
            const auto locked=tile.owner.lock();
            if (!locked || (current && locked!=current)) return true;
        } else if (current) {
            tile.owner=current;
            tile.tracked=true;
        }
        return false;
    });
}
} // namespace lume
