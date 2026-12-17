#include "Services/SnapLayout.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <source_location>
#include <stdexcept>
#include <string>

namespace {
using namespace lume::snap;
constexpr RECT work{0,0,1800,1000};
HWND window(unsigned id) {return reinterpret_cast<HWND>(static_cast<UINT_PTR>(id));}
Pane pane(unsigned id,RECT r,bool arranged=true,bool legacy=false) {return {window(id),r,arranged,legacy};}

void check(std::initializer_list<Pane> items,unsigned lead,std::initializer_list<unsigned> expected,
           RECT area=work,int dpi=96,std::source_location where=std::source_location::current()) {
    const auto group=Group(items,window(lead),area,dpi);
    if (!std::ranges::equal(group,expected,{},&Pane::window,window))
        throw std::runtime_error("贴靠分组与预期不符，第 "+std::to_string(where.line())+" 行");
}

void layouts() {
    // 侧栏与顶部菜单已预留，左边留有三个像素的窗口边框。
    check({pane(1,{189,28,1376,1012}),pane(2,{1376,28,2560,1012})},2,{1,2},{186,28,2560,1012});
    check({pane(1,{0,0,1800,333}),pane(2,{0,333,1800,1000})},1,{1,2});
    check({pane(1,{-2386,-300,-1750,700}),pane(2,{-1750,-300,-300,700})},1,{1,2},
          {-2400,-300,-300,700},192);
    check({pane(1,{0,0,540,1000}),pane(2,{540,0,1800,725}),pane(3,{540,725,1800,1000})},2,{1,2,3});
    const auto left=pane(1,{0,0,400,1000}),mid=pane(2,{400,0,1380,1000}),right=pane(3,{1380,0,1800,1000});
    check({right,left,mid},1,{3,1,2});
    check({left,mid},2,{1,2});
    check({left,right},1,{});
    std::array corners{pane(1,{0,0,712,452}),pane(2,{712,0,1800,452}),
                       pane(3,{0,452,712,1000}),pane(4,{712,452,1800,1000})};
    check({corners[0],corners[1]},1,{1,2});
    check({corners[0],corners[3]},1,{});
    check({corners[3],corners[0],corners[2]},4,{4,1,3});
    // 所有前后顺序、任一激活窗口，都应得到同一组合并保留原顺序。
    do {
        for (const auto& lead:corners)
            if (!std::ranges::equal(Group(corners,lead.window,work,144),corners,{},
                                    &Pane::window,&Pane::window))
                throw std::runtime_error("四格贴靠顺序错误");
    } while (std::ranges::next_permutation(corners,{},&Pane::window).found);
    std::array six{pane(1,{0,0,450,540}),pane(2,{450,0,1350,540}),pane(3,{1350,0,1800,540}),
                   pane(4,{0,540,450,1000}),pane(5,{450,540,1350,1000}),pane(6,{1350,540,1800,1000})};
    do {
        for (const auto& lead:six) {
            const auto group=Group(six,lead.window,work,120);
            if (!std::ranges::equal(group,six,{},&Pane::window,&Pane::window) || !Complete(group,work,120))
                throw std::runtime_error("六格贴靠遗漏了中列窗口");
        }
    } while (std::ranges::next_permutation(six,{},&Pane::window).found);
}

void exclusions() {
    const auto a=pane(1,{0,0,750,1000}),b=pane(2,{750,0,1800,1000});
    const auto old=pane(3,b.frame),floating=pane(4,b.frame,false);
    check({a},1,{});
    check({a,b},0,{});
    check({a,b},4,{});
    check({a,b},1,{},work,0);
    check({a,b},1,{},{});
    check({a,a},1,{});
    check({a,a,b},1,{1,2});
    check({a,floating},1,{});
    check({a,b,floating},4,{});
    check({a,floating,b},1,{1,2});
    check({old,b,a},1,{3,1});
    check({old,b,a},2,{2,1});
    check({a,pane(2,{706,0,1800,1000})},1,{}); // 交叠
    check({a,pane(2,{790,0,1800,1000})},1,{}); // 留白过宽
    check({a,pane(2,{750,0,2100,1000})},1,{}); // 跨屏
    check({a,pane(2,{750,20,1300,880})},1,{}); // 工作区内部浮动窗
    check({a,pane(2,{750,0,750,1000})},1,{});
    check({a,pane(2,work)},1,{});
    check({a,pane(2,{761,0,1800,1000})},1,{});
    check({a,pane(2,{761,0,1800,1000})},1,{1,2},work,144);
    check({a,pane(2,{748,0,1800,1000})},1,{1,2});
}

void legacy() {
    const auto left=pane(1,{2,0,542,1000},false,true);
    const auto upper=pane(2,{543,0,1800,612},false,true),lower=pane(3,{543,612,1800,1000},false,true);
    check({left,upper},1,{});
    check({left,upper,lower},1,{1,2,3});
    check({left,upper,pane(3,{543,730,1800,1000},false,true)},1,{});
    check({left,pane(2,{543,0,1350,1000},false,true)},1,{});
    check({left,pane(2,{543,0,1800,1000},false,true)},1,{1,2});
}
} // namespace

int main() {
    try {layouts();exclusions();legacy();}
    catch (const std::exception& error) {std::fprintf(stderr,"%s\n",error.what());return 1;}
    std::puts("已验证贴靠布局、比例调整、部分填充、前后顺序、跨屏隔离和旧系统回退。");
    return 0;
}
