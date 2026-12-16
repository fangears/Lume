#pragma once
#include "Services/GlassSource.h"
#include <algorithm>
#include <cmath>

namespace lume::glass {
using Pixel=std::uint32_t;
constexpr Pixel lanes=0x00ff00ff;
inline Pixel mix(Pixel a,Pixel b,unsigned fraction) {
    const auto t=256u-fraction;
    const auto rb=(((a&lanes)*t+(b&lanes)*fraction)>>8)&lanes;
    const auto ag=(((a>>8)&lanes)*t+((b>>8)&lanes)*fraction)&0xff00ff00;
    return rb|ag;
}
inline BYTE tone(double v) {return static_cast<BYTE>(std::clamp(v+.5,0.,255.));}
inline Pixel rgb(double r,double g,double b) {
    return 0xff000000u|(Pixel(tone(r))<<16)|(Pixel(tone(g))<<8)|tone(b);
}
inline const GlassBand* find(const std::vector<GlassBand>& bands,POINT pt) {
    for (const auto& b:bands)
        if (PtInRect(&b.monitor,pt) && b.step>0 && b.rows>0 && b.columns>0 &&
            b.pixels.size()==size_t(b.rows)*b.columns) return &b;
    return nullptr;
}
inline Pixel sample(const GlassBand* b,int x,int y) {
    if (!b) return 0xff6685a0;
    const int xx=std::clamp<int>((x-b->monitor.left)*256/b->step-128,0,(b->columns-1)*256);
    const int yy=std::clamp<int>((y-b->monitor.bottom+b->rows*b->step)*256/b->step-128,0,(b->rows-1)*256);
    const int i=xx>>8,j=yy>>8;
    auto a=b->pixels.data()+j*b->columns;
    auto d=a+(j+1<b->rows?b->columns:0);
    const int k=std::min(b->columns-1,i+1);
    return mix(mix(a[i],a[k],xx&255),mix(d[i],d[k],xx&255),yy&255);
}
inline int grain(int x,int y) {
    unsigned hash=unsigned(x)*0x6c8e9cf5u+unsigned(y)*0x9e3779b9u;
    hash=(hash^(hash>>15))*0x85ebca6bu;
    return int((hash>>29)&3)-int((hash>>25)&3);
}
inline double sheen(double y,bool dark) {
    const auto lift=.105*std::exp(-y*12.)+.052*std::exp((y-1.)*16.);
    return (dark?-1.:1.)*(lift-.038*std::sin(y*3.14159265));
}
// 统一雾度、饱和度和高光。返回不透明颜色，窗口按各自的合成方式应用透明度。
inline Pixel tint(Pixel base,bool dark,double gleam,int noise) {
    double r=base>>16&255,g=base>>8&255,b=base&255;
    const double avg=(r+2*g+b)*.25;
    const double frost=(dark?.30:.34)+gleam;
    const double contrast=(1.-frost)*1.19;
    const double toneBase=avg*(1.-frost-contrast)+noise;
    return rgb(r*contrast+toneBase+(dark?22:239)*frost,
               g*contrast+toneBase+(dark?28:245)*frost,
               b*contrast+toneBase+(dark?42:252)*frost);
}
} // namespace lume::glass
