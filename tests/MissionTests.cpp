#include "src/MissionLayout.h"
#include <algorithm>
#include <cmath>
#include <source_location>
#include <stdexcept>

namespace {
using namespace lume;
void check(bool pass,std::source_location at=std::source_location::current()) {
    if (!pass) throw std::runtime_error("调度中心布局错误，第 "+std::to_string(at.line())+" 行");
}
POINT center(Box b) {return {b.x+b.w/2,b.y+b.h/2};}
void scopes() {
    const auto a=reinterpret_cast<HMONITOR>(1),b=reinterpret_cast<HMONITOR>(2);
    std::vector<WindowItem> items(8);
    for (int i=0;i<int(items.size());++i) {
        auto& w=items[i];
        w.handle=reinterpret_cast<HWND>(UINT_PTR(i+1));
        w.processId=DWORD(i+1);
        w.monitor=i==4?b:i==7?nullptr:a;
        w.exePath=i==3?L"other.exe":i==2?L"APP.exe":L"app.exe";
        w.isActive=i==0;
        w.isMinimized=i==1 || i==2;
        w.stageParked=i==2;
    }
    items[5].desktopIndex=2;
    items[6].handle=nullptr;
    using enum MissionScope;
    auto members=[&](MissionScope scope,HMONITOR screen,bool focused=true){
        return MissionLayout::Members(items,scope,focused?&items[0]:nullptr,screen,a);
    };
    check(members(All,a)==std::vector<int>{0,1,2,3,7});
    check(members(Current,a)==std::vector<int>{0,1,2,7});
    check(members(Current,b)==std::vector<int>{4});
    check(members(Current,a,false).empty() && members(All,a,false)==members(All,a,true));
    items[2].appId=L"Other!App";
    items[0].appId=L"App!App";
    check(std::ranges::count(members(Current,a),2)==0);
}

void layout(SIZE screen,int dpi,int count) {
    std::vector<SIZE> sizes;
    constexpr SIZE sample[]={{1720,1024},{650,1120},{3840,1024},{800,540},{0,0},{188,512},{1260,860}};
    for (int i=0;i<count;++i) sizes.push_back(sample[i%std::size(sample)]);
    int shown=0;
    for (int page=0;;++page) {
        const auto l=MissionLayout::Arrange(screen.cx,screen.cy,dpi,sizes,page);
        check(l.page==page && l.pages>=1 && l.first==shown && l.capacity>=1 && l.capacity<=60);
        check(l.Hit(center(l.all))==l.All && l.Hit(center(l.current))==l.Current && l.Hit(center(l.close))==l.Close);
        check(l.all.right()<=l.current.x && l.current.right()<=l.close.x && l.close.right()<=screen.cx);
        check(l.Hit({0,0})==l.Empty);
        if (l.pages>1) check(l.Hit(center(l.previous))==l.Previous && l.Hit(center(l.next))==l.Next);
        std::vector<Box> occupied;
        auto add=[&](Box b) {
            check(b.w>0 && b.h>0 && b.x>=0 && b.y>=l.all.bottom() && b.right()<=screen.cx &&
                  b.bottom()<=(l.pages>1?l.previous.y:screen.cy));
            for (Box other:occupied)
                check(b.x>=other.right() || b.right()<=other.x || b.y>=other.bottom() || b.bottom()<=other.y);
            occupied.push_back(b);
        };
        for (int i=0;i<int(l.slots.size());++i) {
            const auto& s=l.slots[i];
            add(s.image);
            add(s.label);
            const RECT frame{15,30,820,521};
            const auto initial=s.Position(frame,l.height,0.);
            const auto below=s.Position({},l.height,0.);
            const auto end=s.Position({},l.height,1.);
            const auto image=s.image.pixels(96);
            check(EqualRect(&frame,&initial) && !IsRectEmpty(&below) && below.bottom<=l.height && EqualRect(&image,&end));
            check(l.Hit(center(s.image))==i && l.Hit(center(s.label))==i);
            for (auto key:{VK_LEFT,VK_RIGHT,VK_UP,VK_DOWN,VK_HOME,VK_END})
                check(size_t(l.Neighbor(i,key))<l.slots.size());
            const auto src=sizes.at(shown++);
            if (src.cx && src.cy)
                check(std::abs(double(s.image.w)*src.cy-double(s.image.h)*src.cx)<=src.cx+src.cy);
        }
        if (page+1>=l.pages) break;
        check(!l.slots.empty());
    }
    check(shown==count);
}

} // namespace

void MissionTests() {
    scopes();
    for (SIZE screen: {SIZE{320,180},SIZE{640,480},SIZE{1280,720},SIZE{1080,1920},SIZE{1920,1080},SIZE{3440,1440}})
        for (int dpi:{96,120,144,192,288})
            for (int count:{0,1,2,3,4,5,7,11,17,30,60,61,128})
                layout(screen,dpi,count);
}
