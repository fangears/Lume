#include "src/Genie.h"
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <source_location>

namespace {
using lume::Genie;

void expectGenie(bool ok,const std::source_location line=std::source_location::current()) {
    if (ok) return;
    std::fprintf(stderr,"最小化动效测试失败，第 %u 行。\n",line.line());
    std::abort();
}

void checkShape(RECT from,RECT to,RECT source,int bands) {
    RECT bounds{};
    UnionRect(&bounds,&from,&to);
    BYTE prior=255;
    for (int step=0;step<=100;++step) {
        const auto pose=Genie::Sample(from,to,source,step*.01,bands);
        expectGenie(pose.count>0 && pose.count<=Genie::maxStrips && pose.count<=bands);
        expectGenie(pose.points==pose.count*4+2 && pose.opacity<=prior);
        if (step<86) expectGenie(pose.opacity==255);
        prior=pose.opacity;
        LONG sy=source.top,dy=pose.outline.front().y;
        for (int i=0;i<pose.count;++i) {
            const auto& part=pose.strips[i];
            const auto& s=part.source;
            const auto& d=part.destination;
            expectGenie(s.left==source.left && s.right==source.right && s.top==sy && s.bottom>sy);
            expectGenie(!IsRectEmpty(&d) && d.top==dy && d.left>=bounds.left && d.top>=bounds.top &&
                        d.right<=bounds.right && d.bottom<=bounds.bottom);
            for (int j=2*i;j<=2*i+2;++j) {
                const auto left=pose.outline[j],right=pose.outline[pose.points-1-j];
                expectGenie(left.y==right.y && left.x<right.x && d.left<=left.x && right.x<=d.right);
                expectGenie(d.top<=left.y && left.y<=d.bottom);
            }
            if (!step || step==100) {
                const auto exact=step?to:from;
                expectGenie(d.left==exact.left && d.right==exact.right);
            }
            sy=s.bottom;
            dy=d.bottom;
        }
        expectGenie(sy==source.bottom);
        if (!step) expectGenie(pose.outline.front().y==from.top && dy==from.bottom);
        if (step==100) expectGenie(pose.outline.front().y==to.top && dy==to.bottom && !pose.opacity);
    }
}
}

void GenieTests() {
    using namespace lume;
    constexpr RECT src{3,13,2490,1054},full{109,42,2460,1012},target{2122,1024,2166,1068};
    for (int bands:{12,17,32,63,64,1000}) for (const RECT r:{full,RECT{-1900,-320,-120,660},
        RECT{200,1270,1732,1974},RECT{654,580,763,697},RECT{20,18,7830,4270}}) {
        checkShape(r,target,src,bands);
        checkShape(r,{2,984,30,1012},{0,0,101,27},bands);
    }
    const auto half=Genie::Sample(full,target,src,.5);
    const auto& top=half.strips[0].destination;
    const auto& tail=half.strips[half.count-1].destination;
    const auto& middle=half.strips[half.count/2].destination;
    expectGenie(top.right-top.left>4*(tail.right-tail.left));
    expectGenie(top.left<middle.left && middle.left<tail.left);
    expectGenie(middle.top>(top.top+tail.bottom)/2);
    expectGenie(!Genie::Sample({},target,src,.2).count && !Genie::Sample(full,{},src,.2).count);
    expectGenie(!Genie::Sample(full,target,src,std::numeric_limits<double>::quiet_NaN()).count);
    expectGenie(!Genie::Sample({LONG_MIN,LONG_MIN,LONG_MAX,LONG_MAX},target,src,.5).count);
    Genie effect;
    expectGenie(!effect.Active() && !effect.Source() && !effect.Tick(Clock::now()));
    expectGenie(!effect.Start(nullptr,0,full,target,true) && !effect.SetLanding(target));
    effect.Stop();
    effect.Stop();
}
