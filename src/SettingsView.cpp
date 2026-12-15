#include "SettingsView.h"
#include <algorithm>
#include <objidl.h>
#include <gdiplus.h>

namespace lume {
namespace {
using Option=SettingsView::Option;
using Page=SettingsView::Page;
constexpr const wchar_t* names[]={L"程序坞",L"台前调度",L"桌面分区"};
constexpr int navCount=3;
}

void SettingsView::Arrange(const Model& m,int w,int h) {
    width=std::max(w,1);
    height=std::max(h,1);
    sidebar=width>=762?196:width>=610?160:62;
    const int margin=width>=762?30:18;
    const int span=std::max(1,std::min(660,width-sidebar-2*margin));
    const int left=sidebar+(width-sidebar-span)/2;
    const int top=height>=520?69:53;
    hero={left,top,span,height>=590?126:height>=540?96:0};
    rows.clear();
    groups.clear();
    for (int i=0;i<navCount;++i)
        rows.push_back({{10,92+i*45,sidebar-20,40},Option::Navigate,i,names[i],{},i==int(page)});
    int y=hero.bottom()+(hero.h?22:6);
    auto group=[&](std::wstring title) {
        if (!groups.empty()) y+=height>=420?22:14;
        y+=26;
        groups.push_back({{left,y,span,0},std::move(title)});
    };
    auto row=[&](Option kind,std::wstring name,std::wstring detail,bool on,bool enabled=true,int index=0) {
        const int size=detail.empty()?48:59;
        rows.push_back({{left,y,span,size},kind,index,std::move(name),std::move(detail),on,enabled});
        y+=size;
        groups.back().area.h+=size;
    };
    if (page==Page::Dock) {
        group(L"显示范围");
        row(Option::Screens,L"显示其他屏幕上的应用",L"程序坞只显示在主屏，同一应用合并为一个图标。",m.dockScreens);
        row(Option::Desktops,L"显示其他虚拟桌面上的应用",L"右击应用图标可按桌面选择窗口。",m.dockDesktops);
        group(L"外观与交互");
        row(Option::Magnify,L"指针悬停时放大图标",{},m.dockMagnify);
        row(Option::SystemBar,L"显示系统任务栏",L"关闭后，仍可以从顶栏使用托盘图标。",!m.hideTaskbar);
    } else if (page==Page::Stage) {
        group(L"窗口切换");
        row(Option::Stage,L"台前调度",L"切换应用时，自动收起同一屏幕上的其他应用。",m.stageMode);
        row(Option::DesktopTap,L"点按桌面空白处收起窗口",{},m.parkOnDesktop,m.stageMode);
        row(Option::StageMotion,L"切换窗口时播放动画",{},m.stageAnimations,m.stageMode);
        group(L"最大化或全屏时，为台前调度留出左侧空间");
        for (int i=0;i<static_cast<int>(m.stageDisplays.size());++i) {
            const auto& display=m.stageDisplays[i];
            std::wstring label=display.label.empty()?L"屏幕 "+std::to_wstring(i+1):display.label;
            row(Option::Reserve,std::move(label),{},m.ReserveStage(i),m.stageMode && display.key!=0,i);
        }
        if (m.stageDisplays.empty()) row(Option::Reserve,L"未检测到可配置的显示器",{},false,false);
    } else {
        group(L"桌面显示");
        row(Option::Zones,L"显示桌面分区",L"按类型整理桌面文件，保留原始文件位置。",m.showZones);
        row(Option::Counts,L"在分区标题旁显示项目数量",{},m.zoneCounts,m.showZones);
        group(L"整理文件");
        row(Option::Manage,L"管理桌面分区",L"调整位置和大小，或在分区间拖动文件。",false);
        row(Option::NewZone,L"新建分区",{},false,m.zones.size()<64);
    }
    limit=std::max(0,y+(height>=420?26:12)-height);
    scroll=std::clamp(scroll,0,limit);
    if (focus>=int(rows.size()) || (focus>=0 && !rows[focus].enabled)) focus=int(page);
    pressed=hot=-1;
    thumbOffset=-1;
}

int SettingsView::Hit(POINT client) const {
    if (client.x<0 || client.y<0 || client.x>=width || client.y>=height) return -1;
    for (int i=0;i<static_cast<int>(rows.size());++i) {
        const auto& r=rows[i];
        if (r.enabled && r.area.contains(client.x,client.y+(i<navCount?0:scroll))) return i;
    }
    return -1;
}
bool SettingsView::Scroll(int amount) {
    const int next=std::clamp(scroll+amount,0,limit);
    if (scroll==next) return false;
    scroll=next;
    hot=pressed=-1;
    return true;
}
Box SettingsView::Scrollbar() const {
    if (!limit || height<33) return {};
    const int size=std::clamp(MulDiv(height-8,height,height+limit),24,height-9);
    return {width-9,4+MulDiv(height-size-8,scroll,limit),5,size};
}
bool SettingsView::Focus(int next) {
    if (rows.empty()) return false;
    const int n=static_cast<int>(rows.size()),step=next<focus?-1:1;
    for (int i=0;i<n;++i,next+=step) {
        int k=(next%n+n)%n;
        if (!rows[k].enabled) continue;
        focus=k;
        keyboard=true;
        if (k>=navCount) {
            const auto r=rows[k].area;
            if (r.y<scroll+12) Scroll(r.y-scroll-12);
            else if (r.bottom()>scroll+height-12) Scroll(r.bottom()-scroll-height+12);
        }
        return true;
    }
    return false;
}
} // namespace lume

namespace lume {
namespace {
using namespace Gdiplus;
constexpr DWORD accents[]={0xff087aff,0xff8261ee,0xff0da585};
struct Caption {
    Box box;
    std::wstring text;
    int size;
    DWORD color;
    bool bold{},symbol{},center{};
};

struct Pencil {
    Graphics g;
    std::vector<Caption>& captions;
    explicit Pencil(HDC dc,int dpi,std::vector<Caption>& labels):g(dc),captions(labels) {
        g.ScaleTransform(dpi/96.f,dpi/96.f);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    }
    void text(Box b,std::wstring str,int size,DWORD ink,bool bold=false,bool symbol=false,bool center=false) {
        if (b.w>0 && !str.empty()) captions.push_back({b,std::move(str),size,ink,bold,symbol,center});
    }
    static void shape(GraphicsPath& path,Box r,int radius) {
        const int d=std::min({radius*2,r.w,r.h});
        if (d<=0) {path.AddRectangle(Rect(r.x,r.y,r.w,r.h));return;}
        path.AddArc(r.x,r.y,d,d,180,90);
        path.AddArc(r.right()-d,r.y,d,d,270,90);
        path.AddArc(r.right()-d,r.bottom()-d,d,d,0,90);
        path.AddArc(r.x,r.bottom()-d,d,d,90,90);
        path.CloseFigure();
    }
    void fill(Box r,int radius,DWORD color,DWORD end=0) {
        if (r.w<=0 || r.h<=0) return;
        GraphicsPath path;
        shape(path,r,radius);
        if (end) {
            LinearGradientBrush brush(Point(r.x,r.y-1),Point(r.x,r.bottom()+1),Color(color),Color(end));
            g.FillPath(&brush,&path);
        } else {
            SolidBrush brush{Color(color)};
            g.FillPath(&brush,&path);
        }
    }
    void edge(Box r,int radius,DWORD color,float thickness=1.f) {
        GraphicsPath path;
        shape(path,r,radius);
        Pen pen{Color(color),thickness};
        g.DrawPath(&pen,&path);
    }
    void line(int x,int y,int tx,int ty,DWORD ink,float thickness=1.f) {
        Pen pen{Color(ink),thickness};
        pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
        g.DrawLine(&pen,x,y,tx,ty);
    }
    void dot(int x,int y,int r,DWORD ink) {
        SolidBrush brush{Color(ink)};
        g.FillEllipse(&brush,x-r,y-r,2*r,2*r);
    }
    void symbol(int index,int x,int y) {
        const DWORD ink=0xffffffff;
        switch (index) {
        case 0:
            edge({x-8,y-5,16,10},3,ink,1.6f);
            for (int dx:{-5,0,5}) fill({x+dx-1,y-2,3,5},1,ink);
            break;
        case 1:
            fill({x-3,y-6,10,12},2,ink);
            for (int dy:{-5,0,5}) fill({x-8,y+dy-1,3,3},1,ink);
            break;
        case 2:
            for (int dx:{-7,1}) for (int dy:{-7,1}) fill({x+dx,y+dy,6,6},2,ink);
            break;
        }
    }
    void art(DockArt& cache,Action action,int cx,int baseline,int size,int dpi) {
        const auto& tile=cache.Get(action,nullptr,dpi);
        Bitmap bmp(tile.size,tile.size,4*tile.size,PixelFormat32bppPARGB,
                   reinterpret_cast<BYTE*>(const_cast<Pixel*>(tile.full.data())));
        const float pad=size*.125f;
        const RectF r(cx-size*.5f-pad,baseline-size-pad,size+2*pad,size+2*pad);
        g.DrawImage(&bmp,r);
    }
    void demoWindow(int x,int y,int w,int h,DWORD ink) {
        fill({x,y+4,w,h},8,0x15072751);
        fill({x,y+2,w,h},8,0x19072751);
        fill({x,y,w,h},8,0xfffbfcff);
        for(int i=0;i<3;++i) dot(x+10+i*7,y+9,2,std::array<DWORD,3>{0xfff6766c,0xfff6be4d,0xff54cc86}[i]);
        fill({x+8,y+18,w/5,h-26},4,0xffe2eafb);
        const auto plot=x+15+w/5;
        fill({plot,y+18,w*2/5,4},2,ink);
        fill({plot,y+27,w/4,3},1,0xffd6def1);
        for (int i=0;i<6;++i) {
            int len=(h-42)*std::array<int,6>{3,5,4,8,6,10}[i]/10;
            fill({plot+i*(w*4/5-21)/6,y+h-9-len,(w*4/5-30)/6,len},2,ink);
        }
    }
    void banner(Box area,const SettingsView& view,const Model& m,DockArt& artCache,int dpi) {
        if (area.h<=0 || area.w<160) return;
        const auto page=view.page;
        const int x=area.x+area.w/2,y=area.y+area.h/2;
        const int s=int(page);
        const auto state=g.Save();
        GraphicsPath path;
        shape(path,area,15);
        g.SetClip(&path,CombineModeIntersect);
        constexpr DWORD start[]={0xff286ac9,0xff6656bf,0xff087980},end[]={0xff54daca,0xffd3a2eb,0xff78dab0};
        LinearGradientBrush sky(Point(area.x-1,area.y-1),Point(area.right()+1,area.bottom()+1),Color(start[s]),Color(end[s]));
        g.FillPath(&sky,&path);
        auto wave=[&](int offset,DWORD color) {
            GraphicsPath p;
            p.AddBezier(area.x-1,y+offset,x-50,y+offset-116,x+10,y+offset+76,area.right()+1,y+offset-55);
            p.AddLine(area.right()+1,area.bottom()+1,area.x-1,area.bottom()+1);
            p.CloseFigure();
            SolidBrush b{Color(color)};
            g.FillPath(&b,&p);
        };
        wave(13,0x26ffffff);
        wave(30,0x400a2f68);
        wave(60,0x2910275c);
        if (page==Page::Dock) {
            const int b=y+29;
            fill({x-119,b-47,238,55},16,0x2207224c);
            fill({x-119,b-50,238,55},16,0xa5ffffff,0x4de6f5ff);
            edge({x-119,b-50,238,55},16,0xbde7f7ff);
            line(x+24,b-42,x+24,b-4,0x550d395b);
            const int extra=m.dockMagnify?15:0;
            art(artCache,Action::Directory,x-93,b-5,36,dpi);
            art(artCache,Action::Start,x-46,b-5,36+extra/4,dpi);
            art(artCache,Action::Switch,x+1,b-5-extra/3,36+extra,dpi);
            art(artCache,Action::Downloads,x+51,b-5,36,dpi);
            art(artCache,Action::Trash,x+94,b-5,36,dpi);
            dot(x+1,b,2,0xff274c72);
            const Point arrow[]={{x+5,b-21},{x+5,b-1},{x+10,b-6},{x+14,b+2},{x+18,b},{x+14,b-8},{x+21,b-8}};
            SolidBrush cursor(Color(0xff162437));
            Pen rim(Color(0xffffffff),1.5f);
            rim.SetLineJoin(LineJoinRound);
            g.FillPolygon(&cursor,arrow,7);
            g.DrawPolygon(&rim,arrow,7);
        } else if (page==Page::Stage) {
            const int h=std::min(86,area.h-16);
            if (m.stageMode) {
                for (int i=0;i<3;++i) {
                    const int t=y-h/2+i*h/3;
                    fill({x-120,t,38,h/3-4},4,0xeef5f7ff);
                    fill({x-117,t+4,10,h/3-12},2,0xffcbd8fa);
                    for (int j=0;j<2;++j) fill({x-104,t+5+j*5,18-j*6,2},1,0xff90a0d5);
                    fill({x-123,t+h/3-12,10,10},3,accents[i]);
                }
            } else fill({x-89,y-h/2-4,141,h},7,0x96e7e5ff);
            demoWindow(x-(m.stageMode?49:64),y-h/2+1,147,h,0xff8264de);
        } else {
            const int r=x-102,t=y-34;
            if (m.showZones) {
                fill({r,t+3,204,70},11,0x25122c37);
                fill({r,t,204,70},11,0xd12d4755,0xd816293c);
                edge({r,t,204,70},11,0x60e7fbff);
                fill({r+13,t+11,35,5},2,0xe4f9fbff);
                if (m.zoneCounts) fill({r+54,t+8,16,11},5,0x63ffdc94);
                for (int i=0;i<3;++i) dot(r+178+i*5,t+14,1,0xffe5f5ff);
                line(r+12,t+25,r+192,t+25,0x27ffffff);
            }
            for (int i=0;i<5;++i) {
                const int cx=r+13+i*38,cy=t+(m.showZones?36:25);
                fill({cx,cy-2,12,8},2,0xffffdd70);
                fill({cx,cy+1,26,18},3,0xfff6b549);
                fill({cx+2,cy+3,22,4},1,0xfffeffff);
                fill({cx,cy+5,26,15},3,0xffffe587,0xffffbf4e);
            }
        }
        g.Restore(state);
    }
};
} // namespace

void SettingsView::Draw(HDC dc,int dpi,const Model& m,HICON logo,FontCache& fonts,DockPalette& palette,bool railKey) {
    const auto px=[dpi](int n){return MulDiv(n,dpi,96);};
    const DWORD ink=dark?0xfff5f5f7:0xff1b1c22,muted=dark?0xffb1b2b7:0xff63666e;
    const DWORD faint=dark?0xff848589:0xff898c95,separator=dark?0xff44454a:0xffe6e7ea;
    const DWORD blue=dark?0xff1484ff:0xff007aff;
    const bool compact=sidebar<100;
    auto shifted=[this](Box r) {r.y-=scroll;return r;};
    std::vector<Caption> labels;
    labels.reserve(12+rows.size()*2);
    {
        Pencil p(dc,dpi,labels);
        p.g.Clear(Gdiplus::Color(dark?0xff1f2024:0xfff6f6f8));
        p.fill({-1,-1,sidebar+1,height+2},0,dark?0xff2a2c32:0xffe9edf5,dark?0xff26272c:0xffeff0f3);
        p.line(sidebar,0,sidebar,height,separator);
        if (!compact) {
            p.text({66,24,sidebar-70,23},L"微光桌面",16,ink,true);
            p.text({66,46,sidebar-70,17},LUME_VERSION_TEXT,12,muted);
            if ((m.shortcut || railKey) && height>=392) {
                int y=height-(m.shortcut && railKey?99:70);
                p.line(20,y-12,sidebar-20,y-12,separator);
                p.text({20,y,sidebar-36,18},L"快捷键",12,muted,true);
                auto shortcut=[&](const wchar_t* label,const wchar_t* keys) {
                    y+=27;
                    p.text({20,y,53,20},label,12,muted);
                    p.text({73,y,sidebar-81,20},keys,12,muted,false,false,true);
                };
                if (m.shortcut) shortcut(L"桌面分区",L"Ctrl+Alt+D");
                if (railKey) shortcut(L"最近应用",L"Ctrl+Alt+W");
            }
        }
        const auto nav=static_cast<int>(page);
        p.text({hero.x,hero.y-56-scroll,hero.w,44},names[nav],23,ink,true);
        if (hero.bottom()>scroll) p.banner(shifted(hero),*this,m,palette.art,dpi);
        for (const auto& group:groups) {
            const Box r=shifted(group.area);
            if (r.bottom()<0 || r.y>height+28) continue;
            p.text({r.x+2,r.y-28,r.w-6,25},group.title,13,muted,true);
            p.fill({r.x,r.y+1,r.w,r.h},13,0x09000000);
            p.fill(r,13,dark?0xff2b2c30:0xffffffff);
            p.edge(r,13,dark?0xff38393d:0xffe1e2e6);
        }
        for (int i=0;i<static_cast<int>(rows.size());++i) {
            const auto& row=rows[i];
            const bool side=i<navCount,over=hot==i && row.enabled,down=over && i==pressed;
            const auto r=side?row.area:shifted(row.area);
            if (r.y>=height || r.bottom()<=0) continue;
            const int y=r.y+r.h/2;
            if (side) {
                const int x=compact?sidebar/2:r.x+22;
                if (row.checked) p.fill(r,9,blue);
                if (over) p.fill(r,9,down?0x21000000:dark?0x19ffffff:0x0e0c1529);
                p.fill({x-13,y-12,26,25},7,row.checked?0x36ffffff:accents[i]);
                p.symbol(i,x,y);
                if (!compact) p.text({x+23,r.y,r.w-51,r.h},row.name,14,row.checked?0xffffffff:ink,row.checked);
            } else {
                if (i>navCount && rows[i-1].area.bottom()==row.area.y)
                    p.line(r.x+16,r.y,r.right()-16,r.y,separator);
                if (over) p.fill({r.x+3,r.y+3,r.w-6,r.h-6},10,down?0x221181ff:0x0f1181ff);
                const bool action=row.option==Option::Manage || row.option==Option::NewZone;
                const int span=r.w-(action?55:86);
                p.text({r.x+17,y-(row.detail.empty()?12:22),span,24},row.name,14,row.enabled?ink:faint);
                p.text({r.x+17,y+1,span,19},row.detail,12,row.enabled?muted:faint);
                if (action) {
                    const int x=r.right()-23;
                    p.line(x,y-4,x+4,y,row.enabled?muted:faint,1.8f);
                    p.line(x,y+4,x+4,y,row.enabled?muted:faint,1.8f);
                } else {
                    const int x=r.right()-55;
                    const DWORD track=row.checked?(row.enabled?blue:(dark?0xff365077:0xffa9cefa)):
                        (dark?0xff5f6065:0xffc8cad0);
                    p.fill({x,y-11,38,22},11,track);
                    const int center=x+(row.checked?27:11);
                    p.dot(center,y+1,9,0x36000000);
                    p.dot(center,y,9,row.enabled?0xffffffff:dark?0xffa9abb3:0xffeaecef);
                }
            }
            if (i==focus && keyboard)
                p.edge({r.x+2,r.y+2,r.w-4,r.h-4},9,side && row.checked?0xffcdeaff:blue,2.f);
        }
        if (limit) p.fill(Scrollbar(),2,dark?0x59ffffff:0x49000000);
    }
    const int state=SaveDC(dc);
    SetBkMode(dc,TRANSPARENT);
    for (const auto& label:labels) {
        const auto b=label.box;
        RECT bounds{px(b.x),px(b.y),px(b.right()),px(b.bottom())};
        SelectObject(dc,fonts.Get(px(label.size),label.bold,label.symbol,false));
        const auto c=label.color;
        SetTextColor(dc,RGB(c>>16,c>>8,c));
        DrawTextW(dc,label.text.c_str(),-1,&bounds,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS|
                  (label.center?DT_CENTER:DT_LEFT));
    }
    if (logo && logoSize_!=px(40)) {
        logoSize_=px(40);
        logo_.reset(static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1),
                                                   IMAGE_ICON,logoSize_,logoSize_,LR_DEFAULTCOLOR)));
    }
    if (logo) DrawIconEx(dc,px(compact?11:17),px(23),logo_?logo_.get():logo,px(40),px(40),0,nullptr,DI_NORMAL);
    RestoreDC(dc,state);
}
} // namespace lume
