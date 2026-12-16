#include "src/Genie.h"
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <source_location>
#include <string>
#include <thread>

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
            expectGenie(part.opacity<=pose.opacity && (step!=0 || part.opacity==255));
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

// 只在新建的私有桌面中创建自己的源窗口。线程切换或身份校验失败时绝不退回用户桌面。
void privateWindows() {
    using namespace std::chrono_literals;
    using lume::Clock;
    const auto desktopName=L"Lume.Test.Genie."+std::to_wstring(GetCurrentProcessId());
    auto desk=CreateDesktopW(desktopName.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if (!desk) {std::puts("无法创建私有桌面，跳过动效实窗检查。");return;}
    std::thread worker([&] {
        if (!SetThreadDesktop(desk)) {std::puts("无法切换测试线程，跳过动效实窗检查。");return;}
        wchar_t actual[128]{};
        DWORD length{};
        expectGenie(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,
                                               actual,sizeof(actual),&length) && desktopName==actual);
        MONITORINFO screen{sizeof(screen)};
        expectGenie(GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&screen)!=FALSE);
        const auto display=screen.rcMonitor;
        const LONG w=std::min<LONG>(820,display.right-display.left-40);
        const LONG h=std::min<LONG>(460,display.bottom-display.top-100);
        if (w<160 || h<120) return;
        auto create=[&] {
            const auto window=CreateWindowExW(WS_EX_APPWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"微光 · 设置测试",
                WS_OVERLAPPEDWINDOW,display.left+10,display.top+10,w,h,nullptr,nullptr,nullptr,nullptr);
            expectGenie(window!=nullptr);
            ShowWindow(window,SW_SHOWNOACTIVATE);
            UpdateWindow(window);
            return window;
        };
        const auto pid=GetCurrentProcessId();
        const auto one=create();
        const RECT target{display.right-70,display.bottom-60,display.right-22,display.bottom-12};
        RECT origin{};
        expectGenie(GetWindowRect(one,&origin)!=FALSE);
        Genie effect;
        expectGenie(!effect.Start(one,pid,origin,target,true));
        ShowWindow(one,SW_SHOWMINNOACTIVE);
        expectGenie(IsIconic(one) && !effect.Start(one,pid,origin,target,false));
        expectGenie(!effect.Start(one,pid+1,origin,target,true));
        expectGenie(!effect.Start(one,pid,origin,{},true));
        BOOL composition{},client{};
        ANIMATIONINFO animation{sizeof(animation)};
        if (FAILED(DwmIsCompositionEnabled(&composition)) || !composition || GetSystemMetrics(SM_REMOTESESSION) ||
            !SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&client,0) || !client ||
            !SystemParametersInfoW(SPI_GETANIMATION,sizeof(animation),&animation,0) || !animation.iMinAnimate) {
            expectGenie(!effect.Start(one,pid,origin,target,true));
            DestroyWindow(one);
            std::puts("系统不使用动画，已核验跳过转场。");
            return;
        }
        const auto two=create();
        ShowWindow(two,SW_SHOWMINNOACTIVE);
        const auto host=[] {return FindWindowW(L"Lume.Genie",nullptr);};
        const auto before=GetForegroundWindow();
        WINDOWPLACEMENT saved{sizeof(saved)};
        expectGenie(GetWindowPlacement(one,&saved)!=FALSE);
        for (int i=0;i<6;++i) {
            expectGenie(effect.Start(one,pid,i%2?origin:RECT{},target,true));
            auto overlay=host();
            expectGenie(overlay && effect.Active() && effect.Source()==one && IsWindowVisible(overlay));
            constexpr DWORD styles=WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TRANSPARENT;
            expectGenie((GetWindowLongPtrW(overlay,GWL_EXSTYLE)&styles)==styles);
            expectGenie(GetForegroundWindow()==before && !IsWindowEnabled(overlay));
            const auto start=Clock::now();
            expectGenie(effect.Start(one,pid,origin,target,true) && host()==overlay);
            expectGenie(effect.Tick(start+95ms) && effect.Tick(start+157ms));
            RECT moved=target;
            OffsetRect(&moved,-85,0);
            expectGenie(effect.SetLanding(moved) && effect.Tick(start+272ms));
            RECT shape{};
            expectGenie(GetWindowRgnBox(overlay,&shape)>NULLREGION && !IsRectEmpty(&shape));
            expectGenie(IsIconic(one) && GetForegroundWindow()==before);
            if (i%3==0) {
                expectGenie(!effect.Start(one,pid,origin,moved,false));
            } else if (i%3==1) {
                expectGenie(effect.Start(two,pid,origin,target,true) && effect.Source()==two && IsIconic(one));
                effect.Stop();
            } else {
                expectGenie(!effect.Tick(start+400ms));
            }
            expectGenie(!effect.Active() && !effect.Source() && !host());
            WINDOWPLACEMENT after{sizeof(after)};
            expectGenie(GetWindowPlacement(one,&after) && EqualRect(&saved.rcNormalPosition,&after.rcNormalPosition));
        }
        expectGenie(effect.Start(one,pid,origin,target,true));
        ShowWindow(one,SW_SHOWNOACTIVATE);
        expectGenie(!effect.Tick(Clock::now()) && !host());
        expectGenie(effect.Start(two,pid,origin,target,true));
        DestroyWindow(two);
        expectGenie(!effect.Tick(Clock::now()) && !host());
        DestroyWindow(one);
        std::puts("已验证私有桌面窗口收起、连续触发、移动落点、提前还原、销毁和中断回收。");
    });
    worker.join();
    expectGenie(CloseDesktop(desk)!=FALSE);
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
    expectGenie(half.strips[0].opacity>half.strips[half.count-1].opacity);
    const auto neck=Genie::Sample(full,target,src,.61);
    const auto& end=neck.strips[neck.count-1].destination;
    expectGenie(end.left==target.left && end.right==target.right && end.bottom<=target.bottom);
    expectGenie(!Genie::Sample({},target,src,.2).count && !Genie::Sample(full,{},src,.2).count);
    expectGenie(!Genie::Sample(full,target,src,std::numeric_limits<double>::quiet_NaN()).count);
    expectGenie(!Genie::Sample({LONG_MIN,LONG_MIN,LONG_MAX,LONG_MAX},target,src,.5).count);
    Genie effect;
    expectGenie(!effect.Active() && !effect.Source() && !effect.Tick(Clock::now()));
    expectGenie(!effect.Start(nullptr,0,full,target,true) && !effect.SetLanding(target));
    effect.Stop();
    effect.Stop();
    privateWindows();
}
