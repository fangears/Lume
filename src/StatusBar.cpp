#include "DockGlass.h"
#include "GlassMaterial.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>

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
    int dpi;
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
            SolidBrush plate(ink(248));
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
    void device(Box r,Action action,const SystemStatus& status) const {
        wchar_t glyph[2]{};
        bool off=false;
        if (action==Action::Bluetooth) {
            glyph[0]=L'\uE702';
            off=status.bluetooth==Bluetooth::Missing || status.bluetooth==Bluetooth::Off;
        } else if (action==Action::Volume) {
            const int level=status.volume;
            glyph[0]=status.muted?L'\uE74F':level<0?L'\uE767':level==0?L'\uE992':
                     level<=33?L'\uE993':level<=66?L'\uE994':L'\uE995';
        } else {
            const int bars=status.bars;
            glyph[0]=status.network==Connection::Wireless?
                (bars<0 || bars>=4?L'\uE701':bars<=1?L'\uE872':bars==2?L'\uE873':L'\uE874'):
                status.network==Connection::Ethernet?L'\uE839':L'\uE774';
            off=status.network==Connection::Offline || status.network==Connection::Local;
        }
        static const bool fluent=FontFamily(L"Segoe Fluent Icons").IsAvailable();
        text(r,glyph,18,fluent?L"Segoe Fluent Icons":L"Segoe MDL2 Assets");
        if (off) {
            const float x=r.x+r.w*.5f,y=r.y+r.h*.5f;
            Pen under(opposite(),3.4f),line(ink(),1.5f);
            for (auto pen:{&under,&line}) {
                pen->SetLineCap(LineCapRound,LineCapRound,DashCapRound);
                g.DrawLine(pen,x-6.5f,y-7.f,x+6.5f,y+7.f);
            }
        }
    }
    void clock(Box r,bool bottom) const {
        SYSTEMTIME t{};
        GetLocalTime(&t);
        wchar_t date[32]{},time[8]{};
        swprintf_s(time,L"%02u:%02u",t.wHour,t.wMinute);
        // 图标使用的半像素偏移会把细笔画分摊到相邻像素。时钟按屏幕实际像素
        // 量字和定位，保留灰阶抗锯齿，避免在半透明底板上产生彩色边缘。
        const auto state=g.Save();
        g.ResetTransform();
        g.SetPixelOffsetMode(PixelOffsetModeNone);
        g.SetTextContrast(2);
        const auto clip=r.pixels(dpi);
        g.SetClip(Rect(clip.left,clip.top,clip.right-clip.left,clip.bottom-clip.top),CombineModeIntersect);
        StringFormat format(StringFormat::GenericTypographic());
        format.SetFormatFlags(format.GetFormatFlags()|StringFormatFlagsNoWrap);
        SolidBrush color(Color(light?0xff091321:0xffffffff));
        const auto line=[&](Box area,const wchar_t* value,int size,const wchar_t* family=L"Segoe UI Semibold") {
            const auto box=area.pixels(dpi);
            Font font(family,REAL(MulDiv(size,dpi,96)),FontStyleRegular,UnitPixel);
            RectF bounds{};
            g.MeasureString(value,-1,&font,PointF{},&format,&bounds);
            const PointF at(std::round((box.left+box.right-bounds.Width)*.5f-bounds.X),
                            std::round((box.top+box.bottom-bounds.Height)*.5f-bounds.Y));
            if (clear) {
                SolidBrush shadow(opposite(180));
                g.DrawString(value,-1,&font,PointF(at.X,at.Y+1.f),&format,&shadow);
            }
            g.DrawString(value,-1,&font,at,&format,&color);
        };
        if (bottom) {
            const bool twoLines=r.h>=40;
            line({r.x,r.y-(twoLines?9:0),r.w,r.h},time,twoLines?16:14);
            if (twoLines) {
                if (r.w>=76) swprintf_s(date,L"%u/%u/%u",t.wYear,t.wMonth,t.wDay);
                else swprintf_s(date,L"%u/%u",t.wMonth,t.wDay);
                line({r.x,r.y+10,r.w,r.h},date,13);
            }
        } else if (r.w>100) {
            swprintf_s(date,L"%u月%u日 周%lc",t.wMonth,t.wDay,L"日一二三四五六"[t.wDayOfWeek]);
            line({r.x+1,r.y,r.w-57,r.h},date,14,L"Microsoft YaHei UI");
            line({r.right()-57,r.y,51,r.h},time,16);
        } else line(r,time,16);
        g.Restore(state);
    }
    void highlight(Box r,bool down) const {
        GraphicsPath path;
        rounded(path,r.x+1.f,r.y+1.f,r.w-2.f,r.h-2.f,14.f);
        SolidBrush fill(ink(down?49:31));
        g.FillPath(&fill,&path);
    }
    void draw(const Model& m,const Button& b,HICON logo,bool hot,bool down) const {
        const auto r=b.box;
        if (hot || down) highlight(r,down);
        switch (b.action) {
        case Action::Windows: {
            const auto image=b.index>=0 && size_t(b.index)<m.windows.size()?m.windows[b.index].icon:nullptr;
            icon(r,image?image:logo,20);
            break;
        }
        case Action::Tray: icon(r,m.TrayIcon(b.index),r.h>=34?22:18);break;
        case Action::Battery: battery(r,m.battery);break;
        case Action::TrayMore: case Action::Control: symbol(r,b.action,!m.showMenuBar);break;
        case Action::Clock: clock(r,m.StatusAtDock());break;
        case Action::Bluetooth: case Action::Network: case Action::Volume: device(r,b.action,m.status);break;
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
    StatusPainter painter{g,fonts,dpi};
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
    StatusPainter painter{g,fonts,dpi,style_==DockStyle::Transparent};
    // 顶栏横跨桌面，按按钮取色。紧邻的底部系统图标统一用同一组前景色。
    const auto band=glass::find(palette.bands,{bounds.left+w_/2,bounds.top+h_/2});
    const auto brightness=[&](int x,int y) {
        if (painter.clear && !band) return palette.dark?0u:255u;
        const Pixel color=painter.clear?glass::sample(band,bounds.left+x,bounds.top+y):plate_[y*w_+x];
        return (3*(color>>16&255)+6*(color>>8&255)+(color&255))*255/(10*std::max(1u,color>>24));
    };
    bool dockLight=false;
    if (m.StatusAtDock()) {
        unsigned total=0;
        for (int i=1;i<8;++i) total+=brightness(w_*i/8,h_/2);
        dockLight=total>7*137;
    }
    const auto lightAt=[&](RECT r) {
        if (m.StatusAtDock()) return dockLight;
        return brightness(std::clamp<int>((r.left+r.right)/2,0,w_-1),
                          std::clamp<int>((r.top+r.bottom)/2,0,h_-1))>133;
    };
    // 网络、音量和电量共用快速设置入口。单独刷新其中一项时也按完整组绘制，
    // 由上面的裁剪区限制实际写入范围，避免高亮断开或在按钮交界处叠色。
    const auto hot=layout.QuickSettingsGroup(pointer.hot);
    const auto down=layout.QuickSettingsGroup(pointer.pressed);
    if (hot.w || down.w) {
        const auto group=down.w?down:hot;
        painter.light=lightAt(group.pixels(dpi));
        painter.highlight(group,down.w!=0);
        if (hot.w) pointer.hot=-1;
        if (down.w) pointer.pressed=-1;
    }
    for (int i=0;i<int(layout.buttons.size());++i) {
        const auto& b=layout.buttons[i];
        const auto r=b.box.pixels(dpi);
        if (r.right<=left_ || r.left>=right_) continue;
        if (b.action==Action::Clock) {
            // 日期横跨较宽，程序坞时钟又分两行，按文字所在区域选色，避开单个亮点和相邻图标的底色。
            unsigned total=0;
            for (int iy:{1,2,3}) for (int ix=1;ix<8;++ix)
                total+=brightness(std::clamp<int>(r.left+(r.right-r.left)*ix/8,0,w_-1),
                                  std::clamp<int>(r.top+(r.bottom-r.top)*iy/4,0,h_-1));
            painter.light=total>21*121;
        } else painter.light=lightAt(r);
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
