#include "DockGlass.h"
#include "GlassMaterial.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>

namespace lume {
namespace {
using namespace Gdiplus;

void rounded(GraphicsPath& path,REAL x,REAL y,REAL w,REAL h,REAL d) {
    d=std::min({w,h,d});
    path.AddArc(x,y,d,d,180,90);
    path.AddArc(x+w-d,y,d,d,270,90);
    path.AddArc(x+w-d,y+h-d,d,d,0,90);
    path.AddArc(x,y+h-d,d,d,90,90);
    path.CloseFigure();
}

// 图标和文字直接画到预乘透明层。全透明背景仍有一层极淡的命中区。
struct StatusPainter {
    Graphics& g;
    FontCache& cache;
    bool clear{},light{};
    Color ink(BYTE alpha=255) const {return Color((ARGB(alpha)<<24)|(light?0x101a28:0xf9fbff));}
    Color opposite(BYTE alpha=255) const {return Color((ARGB(alpha)<<24)|(light?0xf6f9ff:0x131a24));}
    void text(Box r,const wchar_t* value,REAL size,const wchar_t* family=L"Segoe UI",bool right=false) const {
        Font font(family,size,FontStyleRegular,UnitPixel);
        StringFormat format(StringFormat::GenericTypographic());
        format.SetAlignment(right?StringAlignmentFar:StringAlignmentCenter);
        format.SetLineAlignment(StringAlignmentCenter);
        format.SetFormatFlags(format.GetFormatFlags()|StringFormatFlagsNoWrap);
        const PointF at(right?REAL(r.right()):r.x+r.w*.5f,r.y+r.h*.5f);
        if (clear) {
            SolidBrush shadow(opposite(172));
            g.DrawString(value,-1,&font,PointF(at.X,at.Y+1.f),&format,&shadow);
            g.DrawString(value,-1,&font,PointF(at.X,at.Y-.65f),&format,&shadow);
        }
        SolidBrush color(ink());
        g.DrawString(value,-1,&font,at,&format,&color);
    }
    void icon(Box r,HICON handle,int size) const {
        if (!handle) return;
        auto& image=cache.icons.try_emplace(handle,handle).first->second;
        const float x=r.x+r.w*.5f,y=r.y+r.h*.5f;
        if (light?image.lightGlyph:image.darkGlyph) {
            SolidBrush plate(opposite(248));
            const float d=size+2.f;
            g.FillEllipse(&plate,x-d/2,y-d/2,d,d);
            size-=2;
        }
        const RectF dst(x-size*.5f,y-size*.5f,REAL(size),REAL(size));
        if (!image.pixels.empty()) {
            Bitmap bitmap(image.w,image.h,image.w*4,PixelFormat32bppPARGB,image.pixels.data());
            g.DrawImage(&bitmap,dst);
        } else {
            Bitmap bitmap(handle);
            g.DrawImage(&bitmap,dst);
        }
    }
    void symbol(Box r,Action action,bool bottom) const {
        const auto state=g.Save();
        g.TranslateTransform(r.x+r.w*.5f,r.y+r.h*.5f);
        Pen line(ink(),1.75f);
        line.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
        line.SetLineJoin(LineJoinRound);
        if (action==Action::TrayMore) {
            const float d=bottom?-2.f:2.f;
            const PointF points[]={{-4.5f,-d},{0.f,d},{4.5f,-d}};
            g.DrawLines(&line,points,3);
        } else {
            line.SetWidth(6.f);
            SolidBrush knob(opposite());
            for (float side:{-1.f,1.f}) {
                const auto y=side*4.f;
                g.DrawLine(&line,-6.f,y,6.f,y);
                g.FillEllipse(&knob,side*5.55f-2.f,y-2.f,4.f,4.f);
            }
        }
        g.Restore(state);
    }
    void battery(Box r,BatteryState power) const {
        if (!power.Visible()) return;
        const bool compact=r.w<batteryFullWidth;
        const int x=compact?r.x+(r.w-27)/2:r.right()-32;
        if (!compact) {
            wchar_t value[6]{};
            swprintf_s(value,L"%d%%",power.percent);
            text({r.x,r.y-1,x-r.x-5,r.h},value,13,L"Segoe UI Semibold",true);
        }
        const auto state=g.Save();
        g.TranslateTransform(float(x),r.y+(r.h-12)*.5f);
        const Color level=power.charging?Color(light?0xff05783d:0xff4be088):
            power.saver?Color(light?0xff906000:0xffffd446):
            power.percent<=20?Color(light?0xffb71423:0xffff5b5b):ink();
        const auto outline=power.percent<=10?level:ink(200);
        GraphicsPath shell,tip;
        rounded(shell,.5f,.5f,23.f,11.f,5.6f);
        Pen edge(outline,1.f);
        g.DrawPath(&edge,&shell);
        tip.AddArc(23.f,3.5f,4.f,5.f,270.f,180.f);
        tip.CloseFigure();
        SolidBrush cap(outline);
        g.FillPath(&cap,&tip);
        if (power.percent) {
            GraphicsPath charge;
            rounded(charge,2.f,2.f,std::max(1.f,power.percent*.2f),8.f,3.2f);
            SolidBrush fill(level);
            g.FillPath(&fill,&charge);
        }
        if (power.plugged || power.charging) {
            GraphicsPath mark;
            if (power.charging) {
                const PointF bolt[]={{13.9f,-1.8f},{7.5f,7.1f},{11.6f,7.1f},
                                    {10.1f,13.8f},{16.5f,4.9f},{12.4f,4.9f}};
                mark.AddPolygon(bolt,6);
            } else {
                const PointF plug[]={{9.5f,1.f},{11.f,1.f},{11.f,4.f},{13.f,4.f},{13.f,1.f},{14.5f,1.f},
                                    {14.5f,4.f},{15.5f,4.f},{15.5f,7.f},{13.f,9.f},{13.f,11.f},
                                    {11.f,11.f},{11.f,9.f},{8.5f,7.f},{8.5f,4.f},{9.5f,4.f}};
                mark.AddPolygon(plug,16);
            }
            Pen separating(opposite(),2.2f);
            separating.SetLineJoin(LineJoinRound);
            g.DrawPath(&separating,&mark);
            SolidBrush symbol(ink());
            g.FillPath(&symbol,&mark);
        }
        g.Restore(state);
    }
    void clock(Box r) const {
        SYSTEMTIME t{};
        GetLocalTime(&t);
        wchar_t date[32]{},time[8]{};
        swprintf_s(time,L"%02u:%02u",t.wHour,t.wMinute);
        if (r.w>100) {
            swprintf_s(date,L"%u月%u日  周%lc",t.wMonth,t.wDay,L"日一二三四五六"[t.wDayOfWeek]);
            text({r.x+1,r.y,r.w-57,r.h},date,13,L"Microsoft YaHei UI");
        }
        text(r.w<60?r:Box{r.right()-57,r.y,51,r.h},time,15,L"Segoe UI Semibold");
    }
    void draw(const Model& m,const Button& b,HICON logo,bool hot,bool down) const {
        const auto r=b.box;
        if (hot || down) {
            GraphicsPath path;
            rounded(path,r.x+1.f,r.y+1.f,r.w-2.f,r.h-2.f,14.f);
            SolidBrush fill(ink(down?49:31));
            g.FillPath(&fill,&path);
        }
        switch (b.action) {
        case Action::Windows: {
            const auto image=b.index>=0 && size_t(b.index)<m.windows.size()?m.windows[b.index].icon:nullptr;
            icon(r,image?image:logo,20);
            break;
        }
        case Action::Tray: icon(r,m.TrayIcon(b.index),r.h>=34?22:18);break;
        case Action::Battery: battery(r,m.battery);break;
        case Action::TrayMore: case Action::Control: symbol(r,b.action,!m.showMenuBar);break;
        case Action::Clock: clock(r);break;
        default: break;
        }
    }
};

void configure(Graphics& g,int dpi) {
    g.ScaleTransform(dpi/96.f,dpi/96.f);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
}
} // namespace

void PaintTray(HDC dc,int dpi,const Model& m,const Layout& layout,PointerState pointer,FontCache& fonts) {
    Graphics g(dc);
    configure(g,dpi);
    StatusPainter painter{g,fonts};
    for (int i=0;i<int(layout.buttons.size());++i)
        painter.draw(m,layout.buttons[i],nullptr,i==pointer.hot,i==pointer.pressed);
}

bool DockGlass::ComposeStatus(RECT bounds,int dpi,const Model& m,const Layout& layout,PointerState pointer,
                              HICON logo,FontCache& fonts,const DockPalette& palette,const RECT* dirty) {
    if (!Buffer(bounds.right-bounds.left,bounds.bottom-bounds.top,dpi,{})) return false;
    const bool changed=Prepare(bounds,dpi,palette,m.dockStyle,m.showMenuBar);
    if (!changed && submitted_ && dirty) {
        left_=std::clamp<int>(dirty->left,0,w_);
        right_=std::clamp<int>(dirty->right,left_,w_);
    }
    RestorePlate({0,0,w_,h_});
    Bitmap bitmap(w_,h_,stride_*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(canvas_));
    Graphics g(&bitmap);
    g.SetClip(Rect(left_,0,right_-left_,h_));
    configure(g,dpi);
    StatusPainter painter{g,fonts,style_==DockStyle::Transparent};
    // 横跨亮暗不同的壁纸时，以各按钮下方的取样决定文字和托盘图标衬底。
    const auto band=glass::find(palette.bands,{bounds.left+w_/2,bounds.top+h_/2});
    for (int i=0;i<int(layout.buttons.size());++i) {
        const auto& b=layout.buttons[i];
        const auto r=b.box.pixels(dpi);
        if (r.right<=left_ || r.left>=right_) continue;
        const int x=std::clamp<int>((r.left+r.right)/2,0,w_-1),y=std::clamp<int>((r.top+r.bottom)/2,0,h_-1);
        const Pixel color=painter.clear?glass::sample(band,bounds.left+x,bounds.top+y):plate_[y*w_+x];
        painter.light=painter.clear && !band?!palette.dark:
            3*(color>>16&255)+6*(color>>8&255)+(color&255)>((color>>24)*1210/255);
        painter.draw(m,b,logo,pointer.hot==i,pointer.pressed==i);
    }
    return true;
}
bool DockGlass::PresentStatus(HWND window,RECT bounds,int dpi,const Model& m,const Layout& layout,
                              PointerState pointer,HICON logo,FontCache& fonts,const DockPalette& palette,const RECT* dirty) {
    if (!ComposeStatus(bounds,dpi,m,layout,pointer,logo,fonts,palette,dirty)) return false;
    const RECT clip{left_,0,right_,h_};
    submitted_=Submit(window,{bounds.left,bounds.top},left_==0 && right_==w_?nullptr:&clip);
    return submitted_;
}
bool DockGlass::DrawStatusTo(HDC target,POINT screen,int dpi,const Model& m,const Layout& layout,
                             PointerState pointer,HICON logo,FontCache& fonts,const DockPalette& palette) {
    const auto r=layout.bounds.pixels(dpi);
    RECT bounds{screen.x,screen.y,screen.x+r.right-r.left,screen.y+r.bottom-r.top};
    return ComposeStatus(bounds,dpi,m,layout,pointer,logo,fonts,palette,nullptr) && CopyTo(target,{});
}
} // namespace lume
