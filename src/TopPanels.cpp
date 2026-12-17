#include "TopPanels.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <chrono>
#include <utility>

namespace lume {
namespace {
using namespace std::chrono;
constexpr int side=352;
constexpr Box closeBox{306,12,32,32};
constexpr Box shortcuts{14,212,324,84};

Box scaled(Box r,int size) {
    if (size==side) return r;
    const auto px=[size](int v){return MulDiv(v,size,side);};
    return {px(r.x),px(r.y),px(r.right())-px(r.x),px(r.bottom())-px(r.y)};
}

Layout panel(const Model& m,size_t capacity) {
    Layout l;
    const int height=m.PanelHeight();
    const int size=std::max(1,std::min({side,m.width-20,height-16}));
    l.bounds={std::max(0,m.width-10-size),m.StatusAtDock()?std::max(0,height-8-size):8,size,size};
    l.buttons.reserve(capacity);
    return l;
}

void add(Layout& l,Box rect,Action action,const wchar_t* tip,int index=0) {
    l.buttons.push_back({scaled(rect,l.bounds.w),action,index,tip});
}

year_month_day civil(SYSTEMTIME d) {
    return {year{d.wYear},month{d.wMonth},day{d.wDay}};
}

int key(SYSTEMTIME d) {
    return d.wYear*10000+d.wMonth*100+d.wDay;
}

constexpr DWORD white=0xfff8f9fb,muted=0xffc0c4cf,blue=0xff1679eb,coral=0xffff7774;
constexpr const wchar_t* weekdays[]={L"一",L"二",L"三",L"四",L"五",L"六",L"日"};

struct Label {
    Box box;
    std::wstring text;
    int size;
    DWORD color;
    bool bold,center,digits;
};

// 图形一次性合成，随后在物理像素坐标用系统字体绘制文字，不缩放字形位图。
struct Canvas {
    Gdiplus::Graphics g;
    std::vector<Label>& labels;
    const Layout& layout;
    PointerState pointer;

    Canvas(HDC dc,int pixels,std::vector<Label>& text,const Layout& l,PointerState state)
        :g(dc),labels(text),layout(l),pointer(state) {
        const float scale=static_cast<float>(pixels)/side;
        g.ScaleTransform(scale,scale);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    }
    Box rect(const Button& b) const {
        if (layout.bounds.w==side) return b.box;
        const auto unit=[&](int n){return MulDiv(n,side,layout.bounds.w);};
        return {unit(b.box.x),unit(b.box.y),unit(b.box.w),unit(b.box.h)};
    }
    int over(const Button& b) const {
        const auto i=&b-layout.buttons.data();
        return pointer.hot!=i?0:pointer.pressed==i?2:1;
    }
    void text(Box box,std::wstring value,int size,DWORD color=white,bool bold=false,
              bool center=false,bool digits=false) {
        labels.push_back({box,std::move(value),size,color,bold,center,digits});
    }
    static void path(Gdiplus::GraphicsPath& p,Box r,int radius) {
        const int d=std::min({2*radius,r.w,r.h});
        p.AddArc(r.x,r.y,d,d,180,90);
        p.AddArc(r.right()-d,r.y,d,d,270,90);
        p.AddArc(r.right()-d,r.bottom()-d,d,d,0,90);
        p.AddArc(r.x,r.bottom()-d,d,d,90,90);
        p.CloseFigure();
    }
    void round(Box r,int radius,DWORD color) {
        Gdiplus::GraphicsPath p;
        path(p,r,radius);
        Gdiplus::SolidBrush brush{Gdiplus::Color(color)};
        g.FillPath(&brush,&p);
    }
    void edge(Box r,int radius,DWORD color,float width=1.0f) {
        Gdiplus::GraphicsPath p;
        path(p,r,radius);
        Gdiplus::Pen pen(Gdiplus::Color(color),width);
        g.DrawPath(&pen,&p);
    }
    void dot(int x,int y,int radius,DWORD color) {
        Gdiplus::SolidBrush brush{Gdiplus::Color(color)};
        g.FillEllipse(&brush,x-radius,y-radius,2*radius,2*radius);
    }
    void line(int x,int y,int u,int v,DWORD color,float width=1.75f) {
        Gdiplus::Pen pen(Gdiplus::Color(color),width);
        pen.SetLineCap(Gdiplus::LineCapRound,Gdiplus::LineCapRound,Gdiplus::DashCapRound);
        g.DrawLine(&pen,x,y,u,v);
    }
    static void backdrop(HDC dc,int physical) {
        // 两种面板共享一张柔光底色，悬停时不再整面计算径向渐变。
        constexpr int step=4,n=side/step;
        static const auto colors=[] {
            std::array<DWORD,n*n> pixels{};
            Gdiplus::Bitmap image(n,n,n*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(pixels.data()));
            Gdiplus::Graphics bg(&image);
            bg.ScaleTransform(1.0f/step,1.0f/step);
            Gdiplus::LinearGradientBrush tint(Gdiplus::Point(-2,-2),Gdiplus::Point(side+2,side+2),
                                             Gdiplus::Color(0xff393d48),Gdiplus::Color(0xff191c23));
            bg.FillRectangle(&tint,0,0,side,side);
            auto glow=[&](Box area,DWORD color) {
                Gdiplus::GraphicsPath light;
                light.AddEllipse(area.x,area.y,area.w,area.h);
                Gdiplus::PathGradientBrush brush(&light);
                Gdiplus::Color clear(color&0xffffff);
                int count=1;
                brush.SetSurroundColors(&clear,&count);
                brush.SetCenterColor(Gdiplus::Color(color));
                brush.SetBlendBellShape(1.0f);
                bg.FillRectangle(&brush,0,0,side,side);
            };
            glow({-196,-182,484,370},0x26a4c7f9);
            glow({104,144,502,386},0x208d97cc);
            bg.Flush(Gdiplus::FlushIntentionSync);
            return pixels;
        }();
        BITMAPINFO info{};
        info.bmiHeader={sizeof(BITMAPINFOHEADER),n,-n,1,32,BI_RGB};
        const int state=SaveDC(dc);
        if (!state) return;
        const int diameter=MulDiv(44,physical,side);
        // 裁剪区域使用设备坐标，离屏合成时视口原点可能位于整张桌面的右上角。
        POINT origin{};
        LPtoDP(dc,&origin,1);
        HRGN region=CreateRoundRectRgn(origin.x,origin.y,origin.x+physical+1,origin.y+physical+1,diameter,diameter);
        if (region) {
            ExtSelectClipRgn(dc,region,RGN_AND);
            DeleteObject(region);
        }
        SetStretchBltMode(dc,COLORONCOLOR);
        StretchDIBits(dc,0,0,physical,physical,0,0,n,n,colors.data(),&info,DIB_RGB_COLORS,SRCCOPY);
        RestoreDC(dc,state);
    }
    void frame() {
        Gdiplus::GraphicsPath p;
        path(p,{0,0,side,side},22);
        Gdiplus::LinearGradientBrush rim(Gdiplus::Point(0,-2),Gdiplus::Point(0,side+2),
                                        Gdiplus::Color(0x67ffffff),Gdiplus::Color(0x22ffffff));
        Gdiplus::Pen pen(&rim,2.0f);
        g.DrawPath(&pen,&p);
    }
    void card(Box r,int over) {
        round({r.x,r.y+2,r.w,r.h},16,0x22000000);
        Gdiplus::GraphicsPath p;
        path(p,r,16);
        const Gdiplus::Point top(r.x,r.y-2),bottom(r.x,r.bottom()+2);
        const DWORD extra=over==2?0x22000000:over?0x11000000:0;
        Gdiplus::LinearGradientBrush surface(top,bottom,
            Gdiplus::Color(0x28ffffff+extra),Gdiplus::Color(0x1cffffff+extra));
        g.FillPath(&surface,&p);
        Gdiplus::LinearGradientBrush rim(top,bottom,Gdiplus::Color(0x42ffffff),Gdiplus::Color(0x14ffffff));
        Gdiplus::Pen pen(&rim,1.0f);
        g.DrawPath(&pen,&p);
    }
    void close(const Button& b) {
        const int x=closeBox.x+16,y=closeBox.y+16;
        const int hover=over(b);
        dot(x,y,12,hover==2?0x48ffffff:hover?0x36ffffff:0x19ffffff);
        line(x-4,y-4,x+4,y+4,white,1.6f);
        line(x+4,y-4,x-4,y+4,white,1.6f);
    }
};

void symbol(Canvas& c,Action action,int x,int y,DWORD color) {
    switch (action) {
    case Action::Stage:
        c.round({x-4,y-7,13,14},3,color);
        for (int i:{-6,0,6}) c.round({x-10,y+i-2,4,4},1,color);
        break;
    case Action::ZoneVisibility:
        for (int dx:{-8,1}) for (int dy:{-8,1}) c.round({x+dx,y+dy,7,7},2,color);
        break;
    case Action::SystemBar:
        c.edge({x-10,y-8,20,16},3,color,1.8f);
        c.line(x-9,y+2,x+9,y+2,color,1.4f);
        for (int i:{-4,0,4}) c.dot(x+i,y+5,1,color);
        break;
    case Action::Rail: {
        Gdiplus::Pen pen(Gdiplus::Color(color),2.0f);
        pen.SetLineCap(Gdiplus::LineCapRound,Gdiplus::LineCapRound,Gdiplus::DashCapRound);
        c.g.DrawArc(&pen,x-10,y-10,20,20,-156,308);
        c.line(x-10,y-9,x-9,y-4,color);
        c.line(x-9,y-4,x-4,y-5,color);
        c.line(x,y-5,x,y,color);
        c.line(x,y,x+4,y+3,color);
        break;
    }
    case Action::Desktop:
        c.edge({x-11,y-9,22,15},3,color,2.0f);
        c.line(x,y+6,x,y+10,color,2.0f);
        c.line(x-5,y+10,x+5,y+10,color,2.0f);
        break;
    case Action::Overview:
        c.edge({x-11,y-9,12,18},3,color,2.0f);
        c.round({x+4,y-10,8,9},2,color);
        c.round({x+4,y+1,8,9},2,color);
        break;
    case Action::Exit: {
        Gdiplus::Pen pen(Gdiplus::Color(color),1.75f);
        pen.SetLineCap(Gdiplus::LineCapRound,Gdiplus::LineCapRound,Gdiplus::DashCapRound);
        c.g.DrawArc(&pen,x-7,y-6,14,14,-53,286);
        c.line(x,y-8,x,y,color);
        break;
    }
    default: break;
    }
}

void controls(Canvas& c,const Model& m) {
    c.text({21,4,200,48},L"控制中心",18,white,true);
    c.card(shortcuts,0);
    for (int x:{122,230}) c.line(x,232,x,276,0x24ffffff,1.0f);
    for (const auto& b:c.layout.buttons) {
        const auto r=c.rect(b);
        const int hover=c.over(b),x=r.x+r.w/2,y=r.y+r.h/2;
        if (b.action==Action::Close) {
            c.close(b);
        } else if (b.action==Action::Settings) {
            c.round({r.x,r.y+2,r.w,r.h-4},14,hover==2?0x4cffffff:hover?0x35ffffff:0x1cffffff);
            const int cx=r.x+18;
            c.edge({cx-5,y-5,10,10},5,white,1.8f);
            c.dot(cx,y,2,white);
            for (int dx:{-1,0,1}) for (int dy:{-1,0,1}) if (dx || dy) {
                const int rad=dx && dy?4:6;
                c.line(cx+dx*(rad-1),y+dy*(rad-1),cx+dx*(rad+1),y+dy*(rad+1),white,2.f);
            }
            c.text({r.x+26,r.y,r.w-32,r.h},L"设置",13,white,true,true);
        } else if (b.action==Action::StageDisplays) {
            c.dot(x-2,y,11,hover==2?0x4cffffff:hover?0x34ffffff:0x18ffffff);
            c.line(x-4,y-4,x,y,white,1.5f);
            c.line(x,y,x-4,y+4,white,1.5f);
        } else if (b.action==Action::Stage || b.action==Action::ZoneVisibility || b.action==Action::SystemBar) {
            const bool stage=b.action==Action::Stage,bar=b.action==Action::SystemBar;
            const bool on=bar?!m.systemHidden:stage?m.stageMode:m.showZones;
            const bool split=stage && on && !m.stageDisplays.empty();
            c.card(split?Box{14,55,157,76}:r,hover);
            const int cx=r.x+(split?28:33);
            c.dot(cx,y,19,on?blue:0x21ffffff);
            symbol(c,b.action,cx,y,on?white:0xffe0e3eb);
            if (bar) {
                c.text({r.x+64,r.y,145,r.h},L"系统任务栏",14,white,true);
                const int left=r.right()-56;
                c.round({left,y-12,42,24},12,on?blue:0x49ffffff);
                c.dot(left+(on?30:12),y+1,10,0x44000000);
                c.dot(left+(on?30:12),y,10,white);
            } else {
                const int start=r.x+(split?56:64);
                c.text({start,y-21,split?69:88,23},stage?L"台前调度":L"桌面分区",14,white,true);
                c.text({start,y+1,split?69:88,20},on?L"已开启":L"已关闭",12,on?0xffa4d6ff:muted);
            }
        } else if (b.action==Action::Exit) {
            if (hover) c.round(r,14,hover==2?0x30fa8277:0x1dfa8277);
            const DWORD color=hover?0xffffb2aa:muted;
            symbol(c,b.action,x-76,y,color);
            c.text({x-59,r.y,155,r.h},b.tip,13,color);
        } else {
            if (hover) c.round({r.x+5,r.y+5,r.w-10,r.h-10},12,hover==2?0x34ffffff:0x1cffffff);
            symbol(c,b.action,x,y-11,white);
            c.text({r.x,y+5,r.w,24},b.tip,13,white,false,true);
        }
    }
}

void calendar(Canvas& c,const Model& m) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const auto chosen=CalendarShift(m.calendarDate,0);
    const int selected=key(chosen),today=key(now);
    c.text({21,4,144,48},std::to_wstring(chosen.wYear)+L"年"+std::to_wstring(chosen.wMonth)+L"月",
           18,white,true);
    c.round({173,13,120,30},15,0x17ffffff);
    for (int col=0;col<7;++col)
        c.text({15+46*col,56,46,28},weekdays[col],12,col<5?muted:0xffa7bcda,false,true);
    c.line(21,89,331,89,0x28ffffff,1.0f);
    for (const auto& b:c.layout.buttons) {
        const auto r=c.rect(b);
        const int hover=c.over(b),x=r.x+r.w/2,y=r.y+r.h/2;
        if (b.action==Action::Close) {
            c.close(b);
        } else if (b.action==Action::CalendarDay) {
            const bool current=b.index==today,active=b.index==selected;
            const bool sameMonth=b.index/100==selected/100;
            DWORD ink=sameMonth?white:0xff9499a6;
            if (active) {
                c.dot(x,y,17,current?0xffe54d50:blue);
                ink=0xffffffff;
            } else if (current) {
                c.edge({x-16,y-16,32,32},16,coral,1.6f);
                ink=coral;
            }
            if (hover) c.dot(x,y,17,hover==2?0x3cffffff:0x1effffff);
            c.text(r,std::to_wstring(b.index%100),16,ink,active||current,true,true);
        } else {
            if (hover) c.round({r.x+1,r.y+1,r.w-2,r.h-2},14,hover==2?0x3effffff:0x23ffffff);
            if (b.action==Action::Today) {
                c.text(r,L"今天",13,white,false,true);
            } else {
                const int dx=b.action==Action::MonthBack?-2:2;
                c.line(x-dx,y-4,x+dx,y,white);
                c.line(x+dx,y,x-dx,y+4,white);
            }
        }
    }
}
} // namespace

SYSTEMTIME CalendarShift(SYSTEMTIME date,int months) {
    using namespace std::chrono;
    if (!date.wYear || date.wYear>9999 || date.wMonth>12 || date.wDay>31 || !civil(date).ok())
        GetLocalTime(&date);
    const int index=static_cast<int>(std::clamp<long long>(
        (date.wYear-1)*12+date.wMonth-1+static_cast<long long>(months),0,9999*12-1));
    date.wYear=static_cast<WORD>(index/12+1);
    date.wMonth=static_cast<WORD>(index%12+1);
    const auto end=year{date.wYear}/month{date.wMonth}/last;
    date.wDay=std::min(date.wDay,static_cast<WORD>(unsigned(end.day())));
    date.wDayOfWeek=static_cast<WORD>(weekday{sys_days{civil(date)}}.c_encoding());
    return date;
}

Layout ControlPanel(const Model& m) {
    auto l=panel(m,10);
    add(l,closeBox,Action::Close,L"收起控制中心");
    add(l,{226,12,72,32},Action::Settings,L"打开微光设置");
    const bool split=m.stageMode && !m.stageDisplays.empty();
    add(l,{14,55,split?125:157,76},Action::Stage,m.stageMode?L"关闭台前调度":L"开启台前调度");
    if (split) add(l,{139,55,32,76},Action::StageDisplays,L"选择全屏时保留台前调度的显示器");
    add(l,{181,55,157,76},Action::ZoneVisibility,m.showZones?L"隐藏桌面分区":L"显示桌面分区");
    add(l,{14,141,324,61},Action::SystemBar,m.systemHidden?L"显示系统任务栏":L"隐藏系统任务栏");
    const wchar_t* desktop=m.desktopAction==DesktopAction::Restore?L"还原窗口":
        m.desktopAction==DesktopAction::RestoreAll?L"还原全部":
        m.desktopAction==DesktopAction::Zones?L"桌面分区":L"显示桌面";
    add(l,{14,shortcuts.y,108,shortcuts.h},Action::Rail,m.stageMode?L"最近应用":L"调度设置");
    add(l,{122,shortcuts.y,108,shortcuts.h},Action::Desktop,desktop);
    add(l,{230,shortcuts.y,108,shortcuts.h},Action::Overview,L"任务视图");
    add(l,{14,304,324,38},Action::Exit,L"退出微光并恢复系统桌面");
    return l;
}

Layout CalendarPanel(const Model& m) {
    using namespace std::chrono;
    auto l=panel(m,46);
    add(l,closeBox,Action::Close,L"收起日历");
    add(l,{173,13,34,30},Action::MonthBack,L"上个月");
    add(l,{207,13,52,30},Action::Today,L"回到今天");
    add(l,{259,13,34,30},Action::MonthNext,L"下个月");
    l.columns=7;
    const auto chosen=CalendarShift(m.calendarDate,0);
    const sys_days first{year{chosen.wYear}/month{chosen.wMonth}/1};
    const auto monday=first-days{weekday{first}.iso_encoding()-1};
    // 固定六行，跨月时面板、日期和导航的点击位置始终不变。
    for (int i=0;i<42;++i) {
        const year_month_day d{monday+days{i}};
        if (int(d.year())<1 || int(d.year())>9999) continue;
        const int index=int(d.year())*10000+int(unsigned(d.month()))*100+int(unsigned(d.day()));
        add(l,{15+i%7*46,96+i/7*40,46,40},Action::CalendarDay,L"",index);
    }
    return l;
}

void PaintTopPanel(HDC dc,int dpi,View view,const Model& model,const Layout& layout,
                   PointerState pointer,FontCache& fonts) {
    const int pixels=MulDiv(layout.bounds.w,dpi,96);
    if (!dc || pixels<=0) return;
    std::vector<Label> labels;
    labels.reserve(view==View::Calendar?51:10);
    Canvas::backdrop(dc,pixels);
    {
        Canvas c(dc,pixels,labels,layout,pointer);
        c.frame();
        if (view==View::Calendar) calendar(c,model);
        else controls(c,model);
    }
    const int saved=SaveDC(dc);
    SetBkMode(dc,TRANSPARENT);
    for (const auto& label:labels) {
        const auto r=scaled(label.box,pixels);
        RECT rect{r.x,r.y,r.right(),r.bottom()};
        const auto color=label.color;
        SelectObject(dc,fonts.Get(MulDiv(label.size,pixels,side),label.bold,false,label.digits));
        SetTextColor(dc,RGB((color>>16)&255,(color>>8)&255,color&255));
        DrawTextW(dc,label.text.c_str(),static_cast<int>(label.text.size()),&rect,
                  DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|(label.center?DT_CENTER:DT_LEFT));
    }
    if (saved) RestoreDC(dc,saved);
}
} // namespace lume
