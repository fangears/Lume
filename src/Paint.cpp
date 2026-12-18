#include "Paint.h"
#include "DockGlass.h"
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
        // 32 位图标位图常见为直通 Alpha，先统一转换为预乘 PARGB，避免抗锯齿边缘泛白和明暗误判。
        bool straight=false;
        for (size_t i=0;i<pixels.size();i+=4) {
            const int a=pixels[i+3];
            if (pixels[i]>a || pixels[i+1]>a || pixels[i+2]>a) {straight=true;break;}
        }
        if (straight) {
            for (size_t i=0;i<pixels.size();i+=4) {
                const int a=pixels[i+3];
                pixels[i]=static_cast<unsigned char>((pixels[i]*a+127)/255);
                pixels[i+1]=static_cast<unsigned char>((pixels[i+1]*a+127)/255);
                pixels[i+2]=static_cast<unsigned char>((pixels[i+2]*a+127)/255);
            }
        }
        // 只在图标进入缓存时计算一次。深色线稿需要浅底，彩色和白色图标保持原样。
        int ink=0,dark=0,light=0;
        for (size_t i=0;i<pixels.size();i+=4) {
            const int a=pixels[i+3];
            if (a<32) continue;
            const int b=pixels[i],g=pixels[i+1],r=pixels[i+2];
            ink+=a;
            if (54*r+183*g+19*b<96*a && std::max({r,g,b})*255<150*a) dark+=a;
            if (std::min({r,g,b})*255>197*a) light+=a;
        }
        if (rows!=h || !ink) pixels.clear();
        else {darkGlyph=dark*5>ink*4;lightGlyph=light*5>ink*4;}
    }
    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.hbmMask) DeleteObject(info.hbmMask);
}
HFONT FontCache::Get(int height, bool bold, bool symbol, bool digits) {
    auto& font=fonts[height*8+bold*4+symbol*2+digits];
    if (!font) font=CreateFontW(-height,0,0,0,bold?FW_SEMIBOLD:FW_NORMAL,FALSE,FALSE,FALSE,
        DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,
        symbol?L"Segoe MDL2 Assets":digits?L"Segoe UI":L"Microsoft YaHei UI");
    return font;
}
void FontCache::ClearFonts() {
    for (const auto& entry:fonts) DeleteObject(entry.second);
    fonts.clear();
}
FontCache::~FontCache() {
    ClearFonts();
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
    mint=RGB(123,234,202), deepMint=RGB(30,65,64), lightInk=RGB(17,47,44);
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
    const int fileCount=static_cast<int>(it->second.files.size());
    const int browse=it->second.browse;
    const bool preview=l.collapsed && browse>=0 && browse<fileCount &&
        size_t(it->second.files[browse])<m.files.size();
    const auto zm=m.ZoneMetrics();
    const int header=zm.header;
    const int chipSize=zm.compact?22:26,chipY=(header-chipSize)/2,textX=14+chipSize+10;
    const int buttonsSpan=2*zm.buttonSize+20;
    if (l.collapsed && fileCount) {
        const int prevSize=zm.compact?26:30;
        if (preview) c.icon(m.files[it->second.files[browse]].icon.get(),12,(header-prevSize)/2,prevSize);
        else {
            const int stackSize=zm.compact?20:24;
            for (int i=std::min(2,fileCount-1);i>=0;--i) {
                const int idx=it->second.files[i];
                if (size_t(idx)<m.files.size()) c.icon(m.files[idx].icon.get(),13+i*3,(header-stackSize)/2+2-i*2,stackSize);
            }
        }
    } else {
        c.rect({14,chipY,chipSize,chipSize},mix(chip,accents[tone],dark?19:23),zm.compact?7:8,0,material.frosted?195:255);
        c.glyph({14,chipY,chipSize,chipSize},marks[tone],zm.compact?13:15,accent);
    }
    if (preview) {
        c.label({textX,2,w-textX-buttonsSpan,header/2},m.files[it->second.files[browse]].name,zm.compact?12:13,ink,true);
        c.label({textX,header/2,w-textX-buttonsSpan,header-header/2-2},std::to_wstring(browse+1)+L" / "+std::to_wstring(fileCount)+L"  ·  "+title,11,color);
    } else {
        const int countWidth=!m.zoneCounts?0:l.count>999?44:l.count>99?35:26;
        const int maxTitle=std::max(28,w-textX-buttonsSpan-countWidth-6);
        const int length=std::min(maxTitle,std::max(36,static_cast<int>(title.size())*(zm.titleSize+1)+4));
        c.label({textX,0,length,header},title,zm.titleSize,ink,true);
        if (m.zoneCounts) {
            const int pillH=zm.compact?18:20,pillY=(header-pillH)/2;
            c.rect({textX+length+5,pillY,countWidth,pillH},material.frosted?highlight:mix(chip,accents[tone],16),
                   pillH/2,0,material.frosted?34:255);
            c.number({textX+length+5,pillY-1,countWidth,pillH},std::to_wstring(l.count),zm.compact?11:12,color,true);
        }
    }
    for (const auto& b:l.buttons) {
        if (b.action!=Action::Fold && b.action!=Action::Menu) continue;
        const bool over=hit(l,b,pointer.hot);
        if (over) c.rect(b.box,highlight,8,0,hit(l,b,pointer.pressed)?48:30);
        c.glyph(b.box,b.action==Action::Menu?L"\uE712":l.collapsed?L"\uE70D":L"\uE70E",
                b.action==Action::Menu?(zm.compact?14:15):11,over?ink:muted);
    }
    if (l.collapsed) return;
    c.rect({14,header-1,w-28,1},highlight,0,0,dark?45:39);
    const auto clip=l.viewport.pixels(c.dpi);
    const int saved=SaveDC(c.dc);
    IntersectClipRect(c.dc,clip.left,clip.top,clip.right,clip.bottom);
    if (pointer.drop || !l.count) {
        const wchar_t* text=pointer.drop?L"松开以移入此分区":!m.desktopReady?L"正在读取桌面…":
                            l.zone>=firstCustom?L"将其他分区里的项目拖到这里":L"桌面暂无项目";
        c.label(l.viewport,text,zm.compact?13:14,pointer.drop?drop:muted,true,center);
    } else {
        for (const auto& b:l.buttons) if (b.action==Action::File) {
            if (size_t(b.index)>=m.files.size()) continue;
            Box r=b.box;
            const auto tile=r.pixels(c.dpi);
            if (!RectVisible(c.dc,&tile)) continue;
            const auto& file=m.files[b.index];
            const bool over=hit(l,b,pointer.hot),down=hit(l,b,pointer.pressed);
            bool selected=!m.selectedFile.empty() && file.path==m.selectedFile;
            if (over || down || selected) {
                const Color selection=dark?RGB(68,147,255):RGB(0,93,206);
                c.rect({r.x+1,r.y+2,r.w-2,r.h-2},down || selected?selection:highlight,10,0,
                       down || selected?(dark?95:49):28);
            }
            const int size=down?std::max(16,zm.iconSize-2):zm.iconSize;
            const int iconY=zm.compact?5:7;
            c.icon(file.icon.get(),r.x+(r.w-size)/2,r.y+(down?iconY+1:iconY),size);
            c.fileName({r.x+3,r.y+zm.labelY,r.w-6,std::max(28,r.h-zm.labelY)},file.name,ink);
        }
    }
    RestoreDC(c.dc,saved);
    if (l.maxOffset) {
        int track=l.viewport.h;
        int thumb=std::max(16,track*track/(track+l.maxOffset));
        c.rect({w-7,l.viewport.y+(track-thumb)*l.offset/l.maxOffset,3,thumb},highlight,2,0,100);
    }
    for (int i=0;i<3;++i) for (int j=0;j<=i;++j)
        c.rect({w-9-j*3,h-13+i*3,2,2},highlight,1,0,85);
}

// 用两条反向的滑块和独立的折叠箭头，避免依赖系统图标字体的字形版本。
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
    if (view==View::MenuBar) {
        DockPalette fallback;
        DockGlass().DrawStatusTo(dc,origin,dpi,model,layout,pointer,logo,fonts,palette?*palette:fallback);
        return;
    }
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
    case View::TrayPanel: PaintTray(dc,dpi,model,layout,pointer,fonts);break;
    case View::MenuBar: break;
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
    const bool partial=desktop;
    RECT bounds=dirty;
    if (!partial) GetClientRect(hwnd,&bounds);
    HDC dc=CreateCompatibleDC(target);
    HBITMAP image=CreateCompatibleBitmap(target,bounds.right-bounds.left,bounds.bottom-bounds.top);
    if (dc && image) {
        auto old=SelectObject(dc,image);
        // 悬停文件时只为变化区域分配缓冲，绘制坐标仍相对于窗口。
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
