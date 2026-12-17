#pragma once
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>

// 示例工程中的原创矢量背景和模拟应用内容。只用于离屏示例和独立的窗口测试。
namespace sample {
using namespace Gdiplus;
inline void Background(HDC dc,int w,int h) {
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeHighQuality);
    g.ScaleTransform(w/1440.f,h/900.f);
    LinearGradientBrush sky(Rect(0,0,1440,900),Color(20,52,100),Color(255,188,136),63.f);
    g.FillRectangle(&sky,0,0,1440,900);
    auto wave=[&](Point a,Point b,Point c,Point d,ARGB top,ARGB bottom,float angle) {
        GraphicsPath path;
        path.AddBezier(a,b,c,d);
        path.AddLine(1442,902,-2,902);
        path.CloseFigure();
        LinearGradientBrush brush(Rect(0,0,1440,900),Color(top),Color(bottom),angle);
        g.FillPath(&brush,&path);
    };
    wave({-2,640},{420,480},{700,692},{1442,60},0xffffc9a2,0xff6272bc,15);
    wave({-2,560},{510,148},{795,1150},{1442,262},0xffa2efde,0xff0868a1,49);
    wave({-2,302},{530,116},{680,1110},{1442,494},0xff2a8eae,0xff16386b,72);
    wave({-2,679},{431,888},{1090,232},{1442,360},0xff77dbce,0xff176c9a,15);
    wave({-2,538},{485,851},{820,385},{1442,595},0xff295ba0,0xff133461,45);
    wave({-2,752},{533,1055},{805,531},{1442,723},0xff44c4be,0xff073464,15);
    wave({-2,786},{845,1135},{825,451},{1442,771},0xff1d829a,0xff0b254a,36);
    wave({-2,937},{550,1160},{953,665},{1442,794},0xff3d7b9e,0xff5f73ca,16);
    wave({-2,977},{710,1305},{1160,747},{1442,832},0xff33366a,0xff14245d,7);
}
inline void Miniature(HDC dc,RECT rect,int which,bool clipped=true,int diameter=0) {
    auto saved=SaveDC(dc);
    int w=rect.right-rect.left,h=rect.bottom-rect.top;
    if (clipped) {
        int d=diameter>0?std::min({diameter,w,h}):MulDiv(18,w,160);
        auto region=CreateRoundRectRgn(rect.left,rect.top,rect.right+1,rect.bottom+1,d,d);
        ExtSelectClipRgn(dc,region,RGN_AND);
        DeleteObject(region);
    }
    {
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.TranslateTransform(static_cast<float>(rect.left),static_cast<float>(rect.top));
        g.ScaleTransform(w/160.f,h/96.f);
        auto fill=[&](int x,int y,int width,int height,ARGB color) {
            SolidBrush brush{Color(color)};
            g.FillRectangle(&brush,x,y,width,height);
        };
        auto orb=[&](int x,int y,int d,ARGB color) {
            SolidBrush brush{Color(color)};
            g.FillEllipse(&brush,x,y,d,d);
        };
        if (which%3==0) {
            fill(0,0,160,96,0xfff5f6fb);
            fill(0,0,30,96,0xffdae0eb);
            for (int i=0;i<7;++i) {
                if (i==1) fill(3,17,24,9,0xffbdcce4);
                orb(6,10+i*10,4,i==1?0xff2872de:0xffa0aec4);
                fill(13,11+i*10,11,2,0xff8c9db3);
            }
            fill(38,10,26,3,0xff394c6d);
            fill(38,19,113,45,0xffe4eafa);
            PointF area[]={{38,53},{48,44},{62,48},{75,31},{88,40},{109,25},{131,37},{151,21}};
            Pen pen(Color(0xff5079fb),2.f);
            if (which==3) {
                constexpr int values[]{18,21,12,26,20,29,24,36,32};
                for (int i=0;i<9;++i) fill(43+i*12,61-values[i],8,values[i],i<7?0xff81cabe:0xff19938b);
            } else g.DrawCurve(&pen,area,8);
            for(int i=0;i<3;++i) {
                fill(38+39*i,70,34,17,0xffe1e7ef);
                fill(42+39*i,74,12,2,0xff52648b);
            }
        } else if (which%3==1) {
            fill(0,0,160,96,0xfffffcf8);
            fill(0,0,45,96,0xffe9e7e1);
            for(int i=0;i<5;++i) {
                if (i==1) fill(3,20,39,17,0xffffce55);
                fill(7,7+i*16,21,3,0xff716d68);
                fill(7,13+i*16,30,2,0xffa69e90);
            }
            fill(53,12,43,4,0xff313342);
            for(int i=0;i<4;++i) fill(53,22+i*5,i==3?46:81+i*5,2,0xff999998);
            fill(53,47,97,36,0xffe8efed);
            fill(53,47,4,36,0xff63bfac);
            for(int i=0;i<3;++i){orb(62,53+i*9,4,0xff7eb7ac);fill(70,54+i*9,45+9*i,2,0xff819696);}
        } else {
            LinearGradientBrush sky(Point(0,0),Point(0,90),Color(94,137,210),Color(255,206,173));
            g.FillRectangle(&sky,0,0,160,96);
            orb(101,17,21,0xffffdf9c);
            for(int i=0;i<3;++i) {
                auto y=i*14;
                Point peaks[]={{0,56+y},{27,29+y},{47,48+y},{68,36+y},{111,58+y},{152,39+y},{160,42+y},{160,96},{0,96}};
                SolidBrush mountain(Color(i==0?0xff816ea0:i==1?0xff484d82:0xff232c59));
                g.FillPolygon(&mountain,peaks,9);
            }
        }
    }
    RestoreDC(dc,saved);
}
// 仅为示例窗口准备的高分辨率应用图标，实际程序使用来源应用自身的图标。
inline HICON AppIcon(int i) {
    constexpr int n=128;
    BITMAPINFO format{};
    format.bmiHeader={sizeof(BITMAPINFOHEADER),n,-n,1,32,BI_RGB};
    void* bits{};
    auto image=CreateDIBSection(nullptr,&format,DIB_RGB_COLORS,&bits,nullptr,0);
    if (!image || !bits) return nullptr;
    {
        Bitmap data(n,n,n*4,PixelFormat32bppPARGB,static_cast<BYTE*>(bits));
        Graphics g(&data);
        g.Clear(Color(0,0,0,0));
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        GraphicsPath face;
        for (auto p:{Point(1,1),Point(67,1),Point(67,67),Point(1,67)}) {
            int angle=p.Y<50?(p.X<50?180:270):(p.X<50?90:0);
            face.AddArc(p.X,p.Y,60,60,static_cast<float>(angle),90.f);
        }
        face.CloseFigure();
        constexpr ARGB colors[]={0xff607afd,0xffffd756,0xfffb5a60};
        constexpr ARGB low[]={0xff2638b3,0xffff9c11,0xff7d44de};
        LinearGradientBrush bg(Point(0,0),Point(0,n),Color(colors[i%3]),Color(low[i%3]));
        g.FillPath(&bg,&face);
        g.SetClip(&face);
        SolidBrush snow(Color(0xfffbfeff));
        if (i%3==0) {
            Pen pen(Color(0xfff5f7ff),9.f);
            pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
            pen.SetLineJoin(LineJoinRound);
            Point path[]={{22,81},{48,53},{71,74},{104,35}};
            g.DrawLines(&pen,path,4);
            g.FillEllipse(&snow,90,24,23,23);
        } else if (i%3==1) {
            g.FillRectangle(&snow,0,38,n,90);
            SolidBrush line(Color(0xffaeb8c6));
            for (int y=55;y<=100;y+=19) g.FillRectangle(&line,23,y,y>90?56:79,5);
        } else {
            SolidBrush sun(Color(0xffffdd77));
            g.FillEllipse(&sun,70,25,32,32);
            SolidBrush hill(Color(0xff743ed3));
            Point p[]={{0,87},{40,45},{80,90},{128,57},{128,128},{0,128}};
            g.FillPolygon(&hill,p,6);
            Point q[]={{0,113},{45,75},{70,93},{98,66},{128,91},{128,128},{0,128}};
            g.FillPolygon(&snow,q,7);
        }
    }
    auto mask=CreateBitmap(n,n,1,1,nullptr);
    ICONINFO info{TRUE,0,0,mask,image};
    auto icon=CreateIconIndirect(&info);
    DeleteObject(mask);
    DeleteObject(image);
    return icon;
}
} // namespace sample
