#include "MissionView.h"
#include "GlassMaterial.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>

namespace lume {
namespace {
using namespace Gdiplus;

void path(GraphicsPath& p,Box b,int r) {
    const auto d=std::min({2*r,b.w,b.h});
    p.AddArc(b.x,b.y,d,d,180,90);
    p.AddArc(b.right()-d,b.y,d,d,270,90);
    p.AddArc(b.right()-d,b.bottom()-d,d,d,0,90);
    p.AddArc(b.x,b.bottom()-d,d,d,90,90);
    p.CloseFigure();
}
void pill(Graphics& g,Box box,int radius,DWORD fill,DWORD stroke=0,float thick=1.f) {
    GraphicsPath p;
    path(p,box,radius);
    if (fill) {
        SolidBrush brush{Color(fill)};
        g.FillPath(&brush,&p);
    }
    if (stroke) {
        Pen pen(Color(stroke),thick);
        g.DrawPath(&pen,&p);
    }
}
Box expand(Box b,int d) {return {b.x-d,b.y-d,b.w+2*d,b.h+2*d};}
RECT rect(Box b) {return {b.x,b.y,b.right(),b.bottom()};}
bool visible(HDC dc,Box b) {
    auto r=rect(b);
    return RectVisible(dc,&r)!=FALSE;
}
} // namespace

void MissionView::Backdrop(RECT area,const GlassBand* band,bool transparent) {
    // 每块屏幕只在打开时生成低分辨率底图。不截取其他应用，也不在动画帧间复制整屏。
    if (!transparent) {background_.clear();return;}
    stride_=std::clamp<int>((area.right-area.left)/6,64,640);
    rows_=std::clamp<int>((area.bottom-area.top)/6,48,480);
    background_.resize(size_t(stride_)*rows_);
    for (int y=0;y<rows_;++y) for (int x=0;x<stride_;++x) {
        const double u=(x+.5)/stride_,v=(y+.5)/rows_;
        auto c=glass::mix(0xff254669,0xff162236,glass::tone(v*220.));
        c=glass::mix(c,0xff147a80,glass::tone((1.-v)*u*140.));
        c=glass::mix(c,0xff745890,glass::tone(v*(1.-u)*108.));
        if (band) {
            const auto wallpaper=glass::sample(band,area.left+int(u*(area.right-area.left)),area.top+int(v*(area.bottom-area.top)));
            c=glass::mix(glass::mix(c,wallpaper,166),0xff07101d,114);
        }
        background_[y*stride_+x]=c;
    }
}

void MissionView::Paint(HDC dc,FontCache& fonts,RECT r) const {
    // 只为本次失效的区域申请绘图缓冲，静止时不占用整张桌面位图。
    if (IsRectEmpty(&r)) return;
    const auto wpx=r.right-r.left,hpx=r.bottom-r.top;
    auto buffer=CreateCompatibleDC(dc);
    BITMAPINFO format{};
    format.bmiHeader={sizeof(BITMAPINFOHEADER),wpx,-hpx,1,32,BI_RGB};
    void* data{};
    auto bmp=buffer && wpx>0 && hpx>0?CreateDIBSection(buffer,&format,DIB_RGB_COLORS,&data,nullptr,0):nullptr;
    auto old=bmp?SelectObject(buffer,bmp):nullptr;
    if (old) {
        SetViewportOrgEx(buffer,-r.left,-r.top,nullptr);
        Draw(buffer,fonts);
        BitBlt(dc,r.left,r.top,wpx,hpx,buffer,r.left,r.top,SRCCOPY);
        SelectObject(buffer,old);
    } else Draw(dc,fonts);
    if (bmp) DeleteObject(bmp);
    if (buffer) DeleteDC(buffer);
}

void MissionView::Draw(HDC dc,FontCache& fonts) const {
    const auto& l=layout;
    const auto px=[&](int v){return MulDiv(v,l.dpi,96);};
    const int saved=SaveDC(dc);
    SetBkMode(dc,TRANSPARENT);
    auto label=[&](Box b,const std::wstring& text,int size,COLORREF color,bool bold=false,UINT align=DT_CENTER) {
        auto r=rect(b);
        SelectObject(dc,fonts.Get(px(size),bold,false,false));
        SetTextColor(dc,color);
        DrawTextW(dc,text.c_str(),-1,&r,DT_NOPREFIX|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|align);
    };
    const bool header=visible(dc,{0,0,l.width,l.all.bottom()+px(8)});
    const bool showName=l.all.x>px(194);
    const bool current=scope==MissionScope::Current;
    if (!background_.empty()) {
        BITMAPINFO fmt{};
        fmt.bmiHeader={sizeof(BITMAPINFOHEADER),stride_,-rows_,1,32,BI_RGB};
        SetStretchBltMode(dc,COLORONCOLOR);
        SetBrushOrgEx(dc,0,0,nullptr);
        StretchDIBits(dc,0,0,l.width,l.height,0,0,stride_,rows_,background_.data(),&fmt,DIB_RGB_COLORS,SRCCOPY);
    } else {
        RECT r{0,0,l.width,l.height};
        SetDCBrushColor(dc,RGB(20,33,49));
        FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
    {
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        if (header) {
            auto both=expand(l.all,px(3));
            both.w+=l.current.w;
            pill(g,both,both.h/2,0x5e061426,0x48ffffff);
            for (int i:{0,1}) {
                auto b=i?l.current:l.all;
                if (bool(i)==current) pill(g,b,b.h/2,0xfff4faff,0x87ffffff);
                else if (hot==(i?l.Current:l.All)) pill(g,b,b.h/2,0x2effffff);
            }
            if (showName) {
                const int x=l.close.w,y=l.close.y+l.close.h/2;
                pill(g,{x,y-px(10),px(13),px(20)},px(3),0xff92ece0);
                pill(g,{x+px(16),y-px(10),px(12),px(8)},px(2),0xffb4dcff);
                pill(g,{x+px(16),y+px(1),px(12),px(9)},px(2),0xfff1f7ff);
            }
        }
        auto control=[&](Box b,int id,int direction) {
            if (!visible(dc,b)) return;
            pill(g,b,b.h/2,hot==id?0x62ffffff:0x4a081426,0x48ffffff);
            Pen pen(Color(0xfff1f6ff),std::max(1.5f,1.8f*l.dpi/96));
            pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
            const int cx=b.x+b.w/2,cy=b.y+b.h/2,d=px(5);
            if (!direction) {
                g.DrawLine(&pen,cx-d,cy-d,cx+d,cy+d);
                g.DrawLine(&pen,cx+d,cy-d,cx-d,cy+d);
            } else {
                const auto dx=direction*px(3);
                g.DrawLine(&pen,cx-dx,cy-d,cx+dx,cy);
                g.DrawLine(&pen,cx-dx,cy+d,cx+dx,cy);
            }
        };
        control(l.close,l.Close,0);
        if (l.pages>1) {control(l.previous,l.Previous,-1);control(l.next,l.Next,1);}
        for (int i=0;i<int(cards.size());++i) {
            const auto& s=l.slots[i];
            if (!visible(dc,expand(s.image,px(10)))) continue;
            if (moving && cards[i].live) continue;
            const auto r=expand(s.image,px(3));
            const bool focus=i==selected;
            auto shadow=r;
            shadow.y+=px(4);
            pill(g,expand(shadow,px(3)),px(10),0x28020b19);
            pill(g,shadow,px(7),0x46010a14);
            pill(g,r,px(5),0xff243348,focus?0xff71d9ff:0x80edf5ff,focus?std::max(2,px(3))*1.f:1.f);
        }
    }
    const auto white=RGB(249,252,255),ink=RGB(16,39,65);
    if (header) {
        if (showName) label({l.close.w+px(39),l.all.y,px(110),l.all.h},L"调度中心",18,white,true,DT_LEFT);
        label(l.all,L"所有应用",14,current?white:ink,!current);
        label(l.current,L"当前应用",14,current?ink:hasCurrent?white:RGB(164,181,199),current);
    }
    if (l.pages>1) label(l.pageNumber,std::to_wstring(l.page+1)+L" / "+std::to_wstring(l.pages),14,white,true);
    if (cards.empty()) {
        const auto msg=current && !hasCurrent?L"请先切换到要查看的应用":L"此屏幕上没有可展示的窗口";
        label({0,l.height/2-px(16),l.width,px(32)},msg,16,white);
    }
    for (int i=0;i<int(cards.size());++i) {
        const auto& card=cards[i];
        const auto& s=l.slots[i];
        if (!card.item || (moving && card.live)) continue;
        auto icon=card.item->icon;
        if (!icon) icon=LoadIconW(nullptr,IDI_APPLICATION);
        if (!card.live && visible(dc,s.image)) {
            const auto& r=s.image;
            const int side=std::min({px(48),r.w/2,r.h/2});
            if (side>0) DrawIconEx(dc,r.x+(r.w-side)/2,r.y+(r.h-side)/2,icon,side,side,0,nullptr,DI_NORMAL);
        }
        if (!visible(dc,s.label)) continue;
        const auto& item=*card.item;
        const auto& title=item.title.empty()?item.appName:item.title;
        const bool focus=i==selected;
        SIZE text{};
        SelectObject(dc,fonts.Get(px(13),focus,false,false));
        GetTextExtentPoint32W(dc,title.c_str(),int(title.size()),&text);
        const int size=px(18),space=px(6);
        auto b=s.label;
        const int span=std::min<int>(text.cx+size+space,b.w);
        b.x+=(b.w-span)/2;
        b.w=span;
        if (b.w>=size+space) {
            DrawIconEx(dc,b.x,b.y+(b.h-size)/2,icon,size,size,0,nullptr,DI_NORMAL);
            b.x+=size+space;
            b.w-=size+space;
        }
        label(b,title,13,focus?white:RGB(229,237,247),focus,DT_LEFT);
    }
    RestoreDC(dc,saved);
}

} // namespace lume
