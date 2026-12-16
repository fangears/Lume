#include "Paint.h"
#include "TopPanels.h"
#include "ZoneMaterial.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cstdio>

namespace lume {
NativeImage::NativeImage(HICON source) {
    ICONINFO info{};
    if (!GetIconInfo(source,&info)) return;
    BITMAP bm{};
    if (info.hbmColor && GetObjectW(info.hbmColor,sizeof(bm),&bm) && bm.bmBitsPixel==32 &&
        bm.bmWidth>0 && bm.bmHeight>0 && bm.bmWidth<=256 && bm.bmHeight<=256) {
        w=bm.bmWidth; h=bm.bmHeight;
        BITMAPINFO format{};
        auto& header=format.bmiHeader;
        header.biSize=sizeof(header);
        header.biWidth=w;
        header.biHeight=-h;
        header.biPlanes=1;
        header.biBitCount=32;
        header.biCompression=BI_RGB;
        pixels.resize(static_cast<size_t>(w)*h*4);
        HDC screen=GetDC(nullptr);
        const int rows=GetDIBits(screen,info.hbmColor,0,h,pixels.data(),&format,DIB_RGB_COLORS);
        ReleaseDC(nullptr,screen);
        // 只在图标进入缓存时计算一次。深色线稿需要浅底，彩色和白色图标保持原样。
        int ink=0,dark=0;
        for (size_t i=0;i<pixels.size();i+=4) {
            const int a=pixels[i+3];
            if (a<32) continue;
            const int b=pixels[i],g=pixels[i+1],r=pixels[i+2];
            ink+=a;
            if (54*r+183*g+19*b<96*a && std::max({r,g,b})*255<150*a) dark+=a;
        }
        if (rows!=h || !ink) pixels.clear();
        else darkGlyph=dark*5>ink*4;
    }
    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.hbmMask) DeleteObject(info.hbmMask);
}
HFONT FontCache::Get(int height, bool bold, bool symbol, bool digits) {
    auto& font=fonts[height*8+bold*4+symbol*2+digits];
    if (!font) font=CreateFontW(-height,0,0,0,bold?FW_SEMIBOLD:FW_NORMAL,FALSE,FALSE,FALSE,
        DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,
        symbol?L"Segoe Fluent Icons":digits?L"Segoe UI":L"Microsoft YaHei UI");
    return font;
}
FontCache::~FontCache() {
    for (const auto& entry:fonts) DeleteObject(entry.second);
}

int Radius(View view,const Layout& layout) {
    if (view==View::MenuBar) return 0;
    if (view==View::Control || view==View::Calendar) return 22;
    if (view==View::Dock) return std::min(20,layout.bounds.h/3);
    return view==View::Zone?18:16;
}

namespace {
using Color=COLORREF;
constexpr Color night=RGB(19,24,34), raised=RGB(38,45,58), edge=RGB(71,80,96),
    hover=RGB(56,66,83), primary=RGB(243,246,253), secondary=RGB(170,184,205),
    mint=RGB(123,234,202), deepMint=RGB(30,65,64), lightInk=RGB(17,47,44), menuBase=RGB(24,29,39);
constexpr Color accents[]={mint,RGB(255,200,119),RGB(133,186,255),mint,RGB(203,170,255),
                           RGB(160,183,212),RGB(248,167,177),RGB(122,224,239),RGB(176,214,142)};
constexpr std::wstring_view marks[]={L"\uE8FD", L"\uE8B7", L"\uECA5", L"\uE8A5", L"\uEB9F",
                                     L"\uE7B8", L"\uE734", L"\uE8F1", L"\uE8FD"};
constexpr UINT center=DT_SINGLELINE|DT_CENTER|DT_VCENTER|DT_END_ELLIPSIS;
constexpr UINT left=DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS;
int accentOf(int id) { return id<firstCustom?id:firstCustom+(id-firstCustom)%3; }
Color mix(Color a,Color b,int amount) {
    const auto blend=[=](int x,int y){return (x*(100-amount)+y*amount)/100;};
    return RGB(blend(GetRValue(a),GetRValue(b)),blend(GetGValue(a),GetGValue(b)),blend(GetBValue(a),GetBValue(b)));
}
Gdiplus::Color gd(Color color,BYTE opacity=255) {
    return Gdiplus::Color(opacity,GetRValue(color),GetGValue(color),GetBValue(color));
}

struct Canvas {
    HDC dc;
    int dpi;
    FontCache& fonts;
    int p(int n) const { return MulDiv(n,dpi,96); }
    void rect(Box b,Color color,int radius=0,Color end=0,BYTE opacity=255) const {
        if (b.w<=0 || b.h<=0) return;
        RECT r=b.pixels(dpi);
        if (!RectVisible(dc,&r)) return;
        if (!radius || r.right-r.left<=2 || r.bottom-r.top<=2) {
            if (opacity!=255) {
                Gdiplus::Graphics g(dc);
                Gdiplus::SolidBrush brush(gd(color,opacity));
                g.FillRectangle(&brush,Gdiplus::Rect(r.left,r.top,r.right-r.left,r.bottom-r.top));
                return;
            }
            SetDCBrushColor(dc,color);
            FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            return;
        }
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        Gdiplus::GraphicsPath path;
        const int d=std::min({p(radius*2),static_cast<int>(r.right-r.left),static_cast<int>(r.bottom-r.top)});
        path.AddArc(r.left,r.top,d,d,180,90);
        path.AddArc(r.right-d,r.top,d,d,270,90);
        path.AddArc(r.right-d,r.bottom-d,d,d,0,90);
        path.AddArc(r.left,r.bottom-d,d,d,90,90);
        path.CloseFigure();
        if (end) {
            Gdiplus::LinearGradientBrush brush(Gdiplus::Point(r.left,r.top),Gdiplus::Point(r.left,r.bottom),
                                                gd(color),gd(end));
            g.FillPath(&brush,&path);
        } else {
            Gdiplus::SolidBrush brush(gd(color,opacity));
            g.FillPath(&brush,&path);
        }
    }
    void label(Box b,std::wstring_view text,int size,Color color=primary,bool bold=false,
               UINT align=left,bool symbol=false,bool digits=false) const {
        RECT r=b.pixels(dpi);
        if (!RectVisible(dc,&r)) return;
        SelectObject(dc,fonts.Get(p(size),bold,symbol,digits));
        SetTextColor(dc,color);
        DrawTextW(dc,text.data(),static_cast<int>(text.size()),&r,align|DT_NOPREFIX);
    }
    void glyph(Box b,std::wstring_view text,int size,Color color=secondary) const {
        label(b,text,size,color,false,center,true);
    }
    void number(Box b,std::wstring_view text,int size,Color color=secondary,bool bold=false) const {
        label(b,text,size,color,bold,center,false,true);
    }
    void fileName(Box b,std::wstring_view name,Color ink) const {
        const int fontSize=p(12);
        SelectObject(dc,fonts.Get(fontSize,false,false,false));
        SIZE total{};
        int n{};
        GetTextExtentExPointW(dc,name.data(),static_cast<int>(name.size()),p(b.w),&n,nullptr,&total);
        if (n>0 && n<static_cast<int>(name.size())) {
            if (name[n-1]>=0xd800 && name[n-1]<=0xdbff) --n;
            size_t split=name.substr(0,n).find_last_of(L" _-.");
            if (split!=name.npos && split>=static_cast<size_t>(n/2)) n=static_cast<int>(split)+1;
            else {
                for (int pos=n;pos>std::max(1,n/2);--pos) {
                    if (name[pos-1]>=L'a' && name[pos-1]<=L'z' &&
                        name[pos]>=L'A' && name[pos]<=L'Z') { n=pos; break; }
                }
                if (n>3 && name.size()==static_cast<size_t>(n+1) &&
                    name[n-1]>=0x4e00 && name[n-1]<=0x9fff) --n;
            }
            label({b.x,b.y,b.w,16},name.substr(0,n),12,ink,false,center);
            label({b.x,b.y+16,b.w,16},name.substr(n),12,ink,false,center);
        } else label({b.x,b.y,b.w,17},name,12,ink,false,center);
    }
    void icon(HICON h,int x,int y,int size) const {
        RECT r=Box{x,y,size,size}.pixels(dpi);
        if (!h || !RectVisible(dc,&r)) return;
        int pixels=p(size);
        if (pixels!=32) {
            auto& im=fonts.icons.try_emplace(h,h).first->second;
            if (!im.pixels.empty() && (im.w!=pixels || im.h!=pixels)) {
                Gdiplus::Bitmap data(im.w,im.h,im.w*4,PixelFormat32bppPARGB,im.pixels.data());
                Gdiplus::Graphics g(dc);
                g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
                if (g.DrawImage(&data,p(x),p(y),pixels,pixels)==Gdiplus::Ok) return;
            }
        }
        DrawIconEx(dc,p(x),p(y),h,pixels,pixels,0,nullptr,DI_NORMAL);
    }
};

bool hit(const Layout& l,const Button& b,int index) {
    return index>=0 && static_cast<size_t>(index)<l.buttons.size() && &b==&l.buttons[index];
}
void frame(const Canvas& c,View view,const Layout& l,PointerState pointer) {
    if (view==View::MenuBar) {
        c.rect({0,0,l.bounds.w,l.bounds.h},menuBase);
        c.rect({0,l.bounds.h-1,l.bounds.w,1},RGB(51,57,66));
        return;
    }
    int radius=Radius(view,l);
    int w=l.bounds.w,h=l.bounds.h;
    const auto color=accents[accentOf(l.zone)];
    Color tint=RGB(38,46,60);
    int stroke=pointer.drop?2:1;
    c.rect({0,0,w,h},pointer.drop?mint:mix(edge,color,16),radius,pointer.drop?mint:RGB(53,61,74));
    c.rect({stroke,stroke,w-stroke*2,h-stroke*2},pointer.drop?deepMint:tint,radius-stroke,night);
}

void drawBar(const Canvas& c,const Model& m,const Layout& l,PointerState pointer,HICON logo,bool dark) {
    const Color ink=dark?primary:RGB(14,28,46);
    const Color muted=dark?RGB(212,221,237):RGB(42,60,82);
    c.icon(logo,15,12,30);
    c.label({56,0,90,54},L"桌面分区",17,ink,true);
    if (l.bounds.w>=480)
        c.label({146,1,76,54},std::to_wstring(m.files.size())+L" 项",13,muted);
    for (const auto& b:l.buttons) {
        bool over=hit(l,b,pointer.hot);
        Box r=b.box;
        if (b.action==Action::NewZone) {
            const auto fill=dark?mint:RGB(0,113,105);
            const auto text=dark?lightInk:RGB(255,255,255);
            c.rect(r,over?mix(fill,text,12):fill,11);
            c.glyph({r.x+8,r.y,20,r.h},L"\uE710",13,text);
            c.label({r.x+30,r.y,64,r.h},L"新建分区",13,text,true);
            continue;
        }
        if (over) c.rect(r,ink,10,0,36);
        auto icon=b.action==Action::Close?L"\uE711":b.action==Action::Menu?L"\uE712":
                  b.action==Action::Directory?L"\uE8B7":L"\uECA5";
        c.glyph(r,icon,b.action==Action::Close?14:17,over?ink:muted);
    }
}

void drawZone(const Canvas& c,const Model& m,const Layout& l,PointerState pointer,const ZoneMaterial& material) {
    auto it=m.zones.find(l.zone);
    if (it==m.zones.end()) return;
    const int w=l.bounds.w,h=l.bounds.h;
    const int tone=accentOf(l.zone);
    constexpr Color day[]={RGB(0,94,80),RGB(139,77,3),RGB(9,81,172),RGB(0,97,77),RGB(98,52,162),
                           RGB(54,75,103),RGB(165,39,68),RGB(4,90,112),RGB(58,96,26)};
    const bool dark=material.dark;
    const Color ink=dark?RGB(250,251,255):RGB(14,28,46);
    const Color muted=dark?RGB(212,221,237):RGB(42,60,82);
    const Color accent=dark?accents[tone]:day[tone];
    const Color chip=dark?RGB(18,22,32):RGB(251,253,255);
    const Color highlight=dark?RGB(255,255,255):RGB(21,41,72);
    const Color color=material.frosted?ink:accent;
    const Color drop=dark?RGB(174,255,231):RGB(0,68,55);
    const auto title=m.ZoneTitle(l.zone);
    const int browse=it->second.browse;
    const bool preview=l.collapsed && browse>=0 && browse<l.count;
    if (l.collapsed && l.count) {
        if (preview) c.icon(m.files[it->second.files[browse]].icon.get(),12,9,32);
        else for (int i=std::min(2,l.count-1);i>=0;--i)
            c.icon(m.files[it->second.files[i]].icon.get(),13+i*3,13-i*2,26);
    } else {
        c.rect({14,11,28,28},mix(chip,accents[tone],dark?19:23),9,0,material.frosted?195:255);
        c.glyph({14,11,28,28},marks[tone],16,accent);
    }
    if (preview) {
        c.label({52,4,w-135,22},m.files[it->second.files[browse]].name,13,ink,true);
        c.label({52,25,w-135,20},std::to_wstring(browse+1)+L" / "+std::to_wstring(l.count)+L"  ·  "+title,11,color);
    } else {
        const int countWidth=!m.zoneCounts?0:l.count>999?48:l.count>99?38:29;
        const int length=std::min(w-139-countWidth,std::max(48,static_cast<int>(title.size())*16+4));
        c.label({52,0,length,50},title,15,ink,true);
        if (m.zoneCounts) {
            c.rect({57+length,15,countWidth,20},material.frosted?highlight:mix(chip,accents[tone],16),
                   10,0,material.frosted?34:255);
            c.number({57+length,14,countWidth,20},std::to_wstring(l.count),12,color,true);
        }
    }
    for (const auto& b:l.buttons) {
        if (b.action!=Action::Fold && b.action!=Action::Menu) continue;
        const bool over=hit(l,b,pointer.hot);
        if (over) c.rect(b.box,highlight,9,0,hit(l,b,pointer.pressed)?48:30);
        c.glyph(b.box,b.action==Action::Menu?L"\uE712":l.collapsed?L"\uE70D":L"\uE70E",
                b.action==Action::Menu?16:12,over?ink:muted);
    }
    if (l.collapsed) return;
    c.rect({16,49,w-32,1},highlight,0,0,dark?45:39);
    const auto clip=l.viewport.pixels(c.dpi);
    const int saved=SaveDC(c.dc);
    IntersectClipRect(c.dc,clip.left,clip.top,clip.right,clip.bottom);
    if (pointer.drop || !l.count) {
        const wchar_t* text=pointer.drop?L"松开以移入此分区":!m.desktopReady?L"正在读取桌面…":
                            l.zone>=firstCustom?L"将其他分区里的项目拖到这里":L"桌面暂无项目";
        c.label(l.viewport,text,14,pointer.drop?drop:muted,true,center);
    } else {
        for (const auto& b:l.buttons) if (b.action==Action::File) {
            Box r=b.box;
            const auto tile=r.pixels(c.dpi);
            if (!RectVisible(c.dc,&tile)) continue;
            const auto& file=m.files[b.index];
            const bool over=hit(l,b,pointer.hot),down=hit(l,b,pointer.pressed);
            bool selected=!m.selectedFile.empty() && file.path==m.selectedFile;
            if (over || down || selected) {
                const Color selection=dark?RGB(68,147,255):RGB(0,93,206);
                c.rect({r.x+1,r.y+3,r.w-2,r.h-3},down || selected?selection:highlight,12,0,
                       down || selected?(dark?95:49):28);
            }
            int size=down?30:32;
            c.icon(file.icon.get(),r.x+(r.w-size)/2,r.y+(down?11:9),size);
            c.fileName({r.x+4,r.y+45,r.w-8,33},file.name,ink);
        }
    }
    RestoreDC(c.dc,saved);
    if (l.maxOffset) {
        int track=l.viewport.h;
        int thumb=std::max(16,track*track/(track+l.maxOffset));
        c.rect({w-7,l.viewport.y+(track-thumb)*l.offset/l.maxOffset,3,thumb},highlight,2,0,100);
    }
    for (int i=0;i<3;++i) for (int j=0;j<=i;++j)
        c.rect({w-10-j*3,h-16+i*3,2,2},highlight,1,0,85);
}

// 用两条反向的滑块和独立的折叠箭头，避免依赖系统图标字体的字形版本。
void statusSymbol(const Canvas& c,Box r,Action action) {
    auto bounds=r.pixels(c.dpi);
    if (!RectVisible(c.dc,&bounds)) return;
    Gdiplus::Graphics g(c.dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    const auto scale=c.dpi/96.f;
    g.TranslateTransform((bounds.left+bounds.right)*.5f,(bounds.top+bounds.bottom)*.5f);
    g.ScaleTransform(scale,scale);
    Gdiplus::Pen line(gd(primary),1.75f);
    line.SetLineCap(Gdiplus::LineCapRound,Gdiplus::LineCapRound,Gdiplus::DashCapRound);
    line.SetLineJoin(Gdiplus::LineJoinRound);
    if (action==Action::TrayMore) {
        Gdiplus::PointF points[]={{-4.5f,-1.5f},{0.f,2.5f},{4.5f,-1.5f}};
        g.DrawLines(&line,points,3);
    } else {
        line.SetWidth(6.f);
        Gdiplus::SolidBrush knob(gd(night));
        for (float side:{-1.f,1.f}) {
            const auto y=side*4.f;
            g.DrawLine(&line,-6.f,y,6.f,y);
            g.FillEllipse(&knob,side*5.55f-2.f,y-2.f,4.f,4.f);
        }
    }
}

void statusBattery(const Canvas& c,const BatteryState& battery,Box r,Color background) {
    const auto bounds=r.pixels(c.dpi);
    if (!battery.Visible() || !RectVisible(c.dc,&bounds)) return;
    // 数字右对齐，三位数和短读数切换时电池及相邻图标都保持原位。
    const bool compact=r.w<batteryFullWidth;
    const int x=compact?r.x+(r.w-27)/2:r.right()-32;
    const int y=r.y+(r.h-12)/2;
    if (!compact) {
        wchar_t value[6]{};
        swprintf_s(value,L"%d%%",battery.percent);
        c.label({r.x+1,r.y-1,x-r.x-5,r.h},value,13,primary,true,
                DT_SINGLELINE|DT_VCENTER|DT_RIGHT,false,true);
    }
    // 起点取整后再缩放，边缘抗锯齿可能多覆盖一个物理像素。
    const auto icon=Box{x-1,y-4,29,20}.pixels(c.dpi);
    if (!RectVisible(c.dc,&icon)) return;
    using namespace Gdiplus;
    Graphics g(c.dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    const float scale=c.dpi/96.f;
    g.TranslateTransform(float(c.p(x)),float(c.p(y)));
    g.ScaleTransform(scale,scale);
    auto rounded=[](GraphicsPath& path,float w,float h,float offset,float d) {
        path.AddArc(offset,offset,d,d,180.f,90.f);
        path.AddArc(offset+w-d,offset,d,d,270.f,90.f);
        path.AddArc(offset+w-d,offset+h-d,d,d,0.f,90.f);
        path.AddArc(offset,offset+h-d,d,d,90.f,90.f);
        path.CloseFigure();
    };
    const auto level=battery.charging?RGB(75,224,136):battery.saver?RGB(255,212,70):
                     battery.percent<=20?RGB(255,91,91):primary;
    // 极低电量只有一两个像素宽，让外框也传达状态，图标单独显示时仍可辨认。
    const auto outline=battery.percent<=10?gd(level):gd(primary,188);
    GraphicsPath shell,tip;
    rounded(shell,23.f,11.f,.5f,5.6f);
    Pen edgePen(outline,1.f);
    g.DrawPath(&edgePen,&shell);
    tip.AddArc(23.f,3.5f,4.f,5.f,270.f,180.f);
    tip.CloseFigure();
    SolidBrush cap(outline);
    g.FillPath(&cap,&tip);
    if (battery.percent) {
        const float w=std::max(1,MulDiv(c.p(20),battery.percent,100))/scale;
        GraphicsPath charge;
        rounded(charge,w,8.f,2.f,std::min(3.2f,w));
        SolidBrush fill(gd(level));
        g.FillPath(&fill,&charge);
    }
    if (!battery.plugged && !battery.charging) return;
    // 亮色符号周围留出与按钮背景相同的细边，电量填充经过符号时依然清晰。
    GraphicsPath mark;
    if (battery.charging) {
        const PointF bolt[]={{13.9f,-1.8f},{7.5f,7.1f},{11.6f,7.1f},
                             {10.1f,13.8f},{16.5f,4.9f},{12.4f,4.9f}};
        mark.AddPolygon(bolt,6);
    } else {
        const PointF plug[]={{9.5f,1.f},{11.f,1.f},{11.f,4.f},{13.f,4.f},{13.f,1.f},{14.5f,1.f},
                             {14.5f,4.f},{15.5f,4.f},{15.5f,7.f},{13.f,9.f},{13.f,11.f},
                             {11.f,11.f},{11.f,9.f},{8.5f,7.f},{8.5f,4.f},{9.5f,4.f}};
        mark.AddPolygon(plug,16);
    }
    Pen separating(gd(background),2.2f);
    separating.SetLineJoin(LineJoinRound);
    g.DrawPath(&separating,&mark);
    SolidBrush symbol(gd(primary));
    g.FillPath(&symbol,&mark);
}

void statusIcon(const Canvas& c,HICON icon,Box r,int size) {
    if (!icon) return;
    const auto bounds=r.pixels(c.dpi);
    if (!RectVisible(c.dc,&bounds)) return;
    if (c.fonts.icons.try_emplace(icon,icon).first->second.darkGlyph) {
        const int side=size+2;
        c.rect({r.x+(r.w-side)/2,r.y+(r.h-side)/2,side,side},RGB(238,242,248),side/2);
        size-=2;
    }
    c.icon(icon,r.x+(r.w-size)/2,r.y+(r.h-size)/2,size);
}

void drawMenuBar(const Canvas& c,const Model& m,const Layout& l,PointerState pointer,HICON logo) {
    for (const auto& b:l.buttons) {
        const auto r=b.box;
        const auto background=hit(l,b,pointer.pressed)?RGB(76,84,99):hit(l,b,pointer.hot)?hover:menuBase;
        if (background!=menuBase) c.rect({r.x+1,r.y+1,r.w-2,r.h-2},background,7);
        switch (b.action) {
        case Action::Windows: {
            const auto icon=b.index>=0 && size_t(b.index)<m.windows.size()?m.windows[b.index].icon:nullptr;
            statusIcon(c,icon?icon:logo,r,20);
            break;
        }
        case Action::Tray: statusIcon(c,m.TrayIcon(b.index),r,r.h>=34?22:18);break;
        case Action::Battery: statusBattery(c,m.battery,r,background);break;
        case Action::TrayMore: case Action::Control: statusSymbol(c,r,b.action); break;
        case Action::Clock: {
            const auto bounds=r.pixels(c.dpi);
            if (!RectVisible(c.dc,&bounds)) break;
            SYSTEMTIME t{};
            GetLocalTime(&t);
            wchar_t text[32]{};
            if (r.w>100) {
                swprintf_s(text,L"%u月%u日  周%lc",t.wMonth,t.wDay,L"日一二三四五六"[t.wDayOfWeek]);
                c.label({r.x+1,r.y,r.w-57,r.h},text,13,primary,false,center);
            }
            swprintf_s(text,L"%02u:%02u",t.wHour,t.wMinute);
            const Box time=r.w<60?Box{r.x,r.y-1,r.w,r.h}:Box{r.right()-57,r.y-1,51,r.h};
            c.number(time,text,15,primary,true);
            break;
        }
        default: break;
        }
    }
}

void drawDownloads(const Canvas& c,const Model& m,const Layout& l,PointerState pointer) {
    c.glyph({16,6,23,34},L"\uE896",18,mint);
    c.label({47,4,l.bounds.w-110,39},L"最近下载",16,primary,true);
    c.rect({17,44,l.bounds.w-34,1},raised);
    if (m.downloads.empty())
        c.label({12,48,l.bounds.w-24,42},m.loadingDownloads?L"正在读取…":L"没有最近下载的项目",13,secondary,false,center);
    c.rect({17,l.bounds.h-48,l.bounds.w-34,1},raised);
    for (const auto& b:l.buttons) {
        const auto r=b.box;
        const bool over=hit(l,b,pointer.hot);
        if (over) c.rect(r,hover,9);
        if (b.action==Action::Close) c.glyph(r,L"\uE711",13);
        else if (b.action==Action::DownloadsFolder) {
            c.label(r,b.tip,13,mint,false,center);
            c.glyph({r.right()-32,r.y,24,r.h},L"\uE8A7",13,mint);
        } else if (b.action==Action::RecentFile && b.index<static_cast<int>(m.downloads.size())) {
            const auto& file=m.downloads[b.index];
            c.icon(file.icon.get(),r.x+10,r.y+6,32);
            c.label({r.x+52,r.y,r.w-62,r.h},file.name,13,primary);
        }
    }
}

} // namespace

void PaintContent(HDC dc,int dpi,View view,const Model& model,const Layout& layout,
                  PointerState pointer,HICON logo,FontCache& fonts,const DockPalette* palette,POINT origin) {
    SetBkMode(dc,TRANSPARENT);
    Canvas c{dc,dpi,fonts};
    if (view==View::Dock || view==View::Rail) return;
    if (view==View::Control || view==View::Calendar) {
        PaintTopPanel(dc,dpi,view,model,layout,pointer,fonts);
        return;
    }
    if (view==View::Zone || view==View::Board) {
        const ZoneMaterial material(model.zoneStyle,palette);
        material.Draw(dc,dpi,layout,origin,pointer.drop);
        if (view==View::Board) drawBar(c,model,layout,pointer,logo,material.dark);
        else drawZone(c,model,layout,pointer,material);
        return;
    }
    frame(c,view,layout,pointer);
    switch (view) {
    case View::Control: case View::Calendar: break;
    case View::Downloads: drawDownloads(c,model,layout,pointer); break;
    case View::TrayPanel: case View::MenuBar: drawMenuBar(c,model,layout,pointer,logo); break;
    case View::Board: case View::Zone: break;
    case View::Dock: case View::DockEdge: break;
    case View::Rail: break;
    }
}
void Paint(HWND hwnd,int dpi,View view,const Model& model,const Layout& layout,
           PointerState pointer,HICON logo,FontCache& fonts,const DockPalette* palette) {
    PAINTSTRUCT ps{};
    HDC target=BeginPaint(hwnd,&ps);
    const auto& dirty=ps.rcPaint;
    if (IsRectEmpty(&dirty)) {EndPaint(hwnd,&ps);return;}
    const bool desktop=view==View::Zone || view==View::Board;
    const bool partial=desktop || view==View::MenuBar;
    RECT bounds=dirty;
    if (!partial) GetClientRect(hwnd,&bounds);
    HDC dc=CreateCompatibleDC(target);
    HBITMAP image=CreateCompatibleBitmap(target,bounds.right-bounds.left,bounds.bottom-bounds.top);
    if (dc && image) {
        auto old=SelectObject(dc,image);
        // 顶栏状态变化、悬停文件时只为变化区域分配缓冲，绘制坐标仍相对于窗口。
        if (partial) SetViewportOrgEx(dc,-bounds.left,-bounds.top,nullptr);
        IntersectClipRect(dc,dirty.left,dirty.top,dirty.right,dirty.bottom);
        POINT origin{};
        if (desktop) ClientToScreen(hwnd,&origin);
        SetDCBrushColor(dc,desktop && !ZoneMaterial(model.zoneStyle,palette).dark?RGB(221,228,239):night);
        FillRect(dc,&dirty,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        PaintContent(dc,dpi,view,model,layout,pointer,logo,fonts,palette,origin);
        BitBlt(target,dirty.left,dirty.top,dirty.right-dirty.left,dirty.bottom-dirty.top,
               dc,dirty.left,dirty.top,SRCCOPY);
        SelectObject(dc,old);
    }
    if (image) DeleteObject(image);
    if (dc) DeleteDC(dc);
    EndPaint(hwnd,&ps);
}
} // namespace lume
