#include "Services/SnapLayout.h"
#include "Services/Dpi.h"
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

void layeredLayouts() {
    const auto left=pane(1,{0,0,900,1000}),offset=pane(2,{970,0,1800,1000}),right=pane(3,{900,0,1800,1000});
    // 上层右窗留有大段空白，不能抢占真正与当前左窗共边的位置。
    check({left,offset,right},1,{1,3});
    check({offset,left,right},1,{1,3});
    check({right,offset,left},1,{3,1});
    check({offset,left,right},2,{});
    const auto first=pane(4,{0,0,600,1000}),third=pane(5,{1200,0,1800,1000});
    const auto second=pane(6,{600,0,1200,1000}),wide=pane(7,{600,0,1800,1000});
    check({first,offset,third,second},4,{4,5,6});
    check({first,third,wide,second},4,{4,5,6});
    check({first,wide,third,second},4,{4,7});
    // 两层相同的分屏。任意重排或激活下面的窗口，也只能从各位置选一扇；
    // 本轮未选中的窗口应仍可组成另一组，不能被同位置的窗口吞掉。
    std::array stacked{left,right,pane(8,left.frame),pane(9,right.frame)};
    do {
        for (const auto& active:stacked) {
            const auto group=Group(stacked,active.window,work,96);
            const auto peer=std::ranges::find_if(stacked,[&](const Pane& p){return p.frame.left!=active.frame.left;});
            if (group.size()!=2 || !Complete(group,work,96) ||
                std::ranges::find(group,active.window,&Pane::window)==group.end() ||
                std::ranges::find(group,peer->window,&Pane::window)==group.end())
                throw std::runtime_error("同位置的分屏未保留主窗与对侧前排");
            std::vector<Pane> rest;
            for (const auto& p:stacked)
                if (p.window!=active.window && p.window!=peer->window) rest.push_back(p);
            if (Group(rest,rest.front().window,work,96).size()!=2)
                throw std::runtime_error("另一层的窗口丢失");
        }
    } while (std::ranges::next_permutation(stacked,{},&Pane::window).found);
}

void gaps() {
    // 下排的中线不能把上排十像素的空缺拆成两个可忽略的五像素空缺。
    for (const int dpi:{96,120,144,192}) {
        const int tolerance=MulDiv(8,dpi,96);
        for (const int gap:{tolerance-1,tolerance,tolerance+1,tolerance+2}) {
            const int split=900-gap/2;
            std::array panes{pane(1,{0,0,split,500}),pane(2,{split+gap,0,1800,500}),
                             pane(3,{0,500,900,1000}),pane(4,{900,500,1800,1000})};
            const auto group=Group(panes,window(1),work,dpi);
            const bool filled=gap<=tolerance;
            if (group.size()!=4 || Complete(group,work,dpi)!=filled)
                throw std::runtime_error("接缝被重复计算容差");
            for (auto& p:panes) {p.arranged=false;p.legacy=true;}
            if (Group(panes,window(1),work,dpi).size()!=(filled?4u:0u))
                throw std::runtime_error("旧系统误合并未填满的分屏");
        }
    }
}

void restoreFrames() {
    // 只在未激活的私有桌面模拟系统最小化占位尺寸。不能创建时仍运行几何测试。
    const auto original=GetThreadDesktop(GetCurrentThreadId());
    const auto name=L"Lume.Snap.Read."+std::to_wstring(GetCurrentProcessId());
    const auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) {
        if (desktop) CloseDesktop(desktop);
        std::puts("无法创建隔离桌面，跳过还原边界实窗测试。");
        return;
    }
    const auto previousDpi=lume::dpi::Thread(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto h=CreateWindowExW(0,L"STATIC",L"",WS_POPUP|WS_MINIMIZEBOX,100,100,600,400,
                                  nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    bool valid=false;
    if (h) {
        ShowWindow(h,SW_SHOWNOACTIVATE);
        const auto ordinary=Read(h,true);
        const auto resize=[&](int w,int height) {
            return SetWindowPos(h,nullptr,0,0,w,height,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOMOVE);
        };
        const int width=GetSystemMetrics(SM_CXMINIMIZED),height=GetSystemMetrics(SM_CYMINIMIZED);
        valid=ordinary && resize(width,height) && !IsIconic(h) && !Read(h,true) &&
              resize(width*3,height) && Read(h,true) && resize(600,400) && Read(h,true);
        DestroyWindow(h);
    }
    if (previousDpi) lume::dpi::Thread(previousDpi);
    SetThreadDesktop(original);
    CloseDesktop(desktop);
    if (!valid) throw std::runtime_error("还原过程中的最小化占位被当成真实边界");
}
} // namespace

int main() {
    int failures=0;
    for (auto test:{layouts,exclusions,legacy,layeredLayouts,gaps,restoreFrames}) {
        try {test();}
        catch (const std::exception& error) {std::fprintf(stderr,"%s\n",error.what());++failures;}
    }
    if (failures) return 1;
    std::puts("已验证贴靠布局、比例调整、部分填充、分层顺序、跨屏隔离和旧系统回退。");
    return 0;
}
