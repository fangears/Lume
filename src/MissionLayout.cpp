#include "MissionLayout.h"
#include <algorithm>
#include <cmath>

namespace lume {

std::vector<int> MissionLayout::Members(std::span<const WindowItem> items,MissionScope scope,
                                        const WindowItem* front,HMONITOR monitor,HMONITOR primary) {
    std::vector<int> result;
    for (int i=0;i<int(items.size());++i) {
        const auto& item=items[i];
        if (!item.handle || !item.processId || item.desktopIndex || (item.monitor?item.monitor:primary)!=monitor) continue;
        if (scope==MissionScope::Current && (!front || !SameApp(*front,item))) continue;
        result.push_back(i);
    }
    return result;
}

RECT MissionLayout::Slot::Position(RECT from,int screenHeight,double progress) const {
    if (IsRectEmpty(&from)) {
        // 最小化或已经移出当前屏幕的窗口从各自卡片下方淡入。
        const int x=image.x+image.w/2,y=screenHeight-std::max(8,screenHeight/24);
        from={x-image.w/10,y-std::max(1,image.h/5),x+std::max(1,image.w/10),y};
    }
    auto mix=[progress](LONG a,LONG b){return std::lround(std::lerp(double(a),double(b),progress));};
    return {mix(from.left,image.x),mix(from.top,image.y),mix(from.right,image.right()),mix(from.bottom,image.bottom())};
}

bool MissionLayout::Slot::Contains(POINT p) const {
    return image.contains(p.x,p.y) || (p.y>=image.bottom() && p.y<label.bottom() &&
           p.x>=label.x && p.x<label.right());
}

MissionLayout MissionLayout::Arrange(int width,int height,int dpi,std::span<const SIZE> sizes,int page) {
    MissionLayout out;
    if (width<160 || height<120) return out;
    out.width=width;
    out.height=height;
    out.dpi=std::clamp(std::min({dpi,width*96/340,height*96/250}),40,480);
    const auto px=[&](int v){return MulDiv(v,out.dpi,96);};
    const int pad=std::min({px(44),width/22,height/15}),gap=std::max(px(12),std::min(px(26),pad*2/3));
    const int half=px(95),top=px(18),bar=px(36);
    out.all={width/2-half,top,half,bar};
    out.current={width/2,top,half,bar};
    out.close={width-pad-bar,top,bar,bar};
    const int yStart=top+bar+px(24),free=width-2*pad;
    const int labelH=px(30);
    // 小屏以可辨认的最小尺寸分页，避免为数百扇窗口同时保留合成器资源。
    const int columns=std::max(1,(free+gap)/(px(132)+gap));
    const int rowLimit=std::max(1,(height-yStart-px(55)+gap)/(px(109)+gap));
    out.capacity=std::min(60,columns*rowLimit);
    out.pages=std::max(1,(int(sizes.size())+out.capacity-1)/out.capacity);
    out.page=std::clamp(page,0,out.pages-1);
    out.first=out.page*out.capacity;
    if (out.pages>1) {
        const int y=height-px(49);
        out.pageNumber={width/2-px(44),y,px(88),bar};
        out.previous={out.pageNumber.x-bar,y,bar,bar};
        out.next={out.pageNumber.right(),y,bar,bar};
    }
    const int n=std::min(out.capacity,int(sizes.size())-out.first);
    if (n<=0) return out;
    sizes=sizes.subspan(out.first,n);
    const int space=height-yStart-(out.pages>1?px(62):std::max(px(22),pad));
    // 尝试可用行数。按原始宽高比分配行内宽度，兼顾窄窗、横窗与每行末尾的空白。
    // 对面积极小的预览使用较大的相对权重，避免为了放大一张而挤掉其他窗口。
    double best=-1.;
    std::vector<Slot> candidate(n);
    for (int rows=(n+columns-1)/columns;rows<=std::min(n,rowLimit);++rows) {
        const int content=(space+gap)/rows-gap-labelH;
        if (content<=0) break;
        const int itemHeight=n==1?content*81/100:content;
        double score=0.;
        int k=0;
        for (int r=0;r<rows;++r) {
            const int count=n/rows+(r<n%rows);
            const auto aspect=[](const SIZE& s){return s.cx>0 && s.cy>0?double(s.cx)/s.cy:1.6;};
            const auto share=[&](int i){return std::clamp(aspect(sizes[i]),.75,2.15);};
            double total=0.;
            for (int j=0;j<count;++j) total+=share(k+j);
            const int usable=free-(count-1)*gap;
            const int lower=std::min(px(94),usable/count);
            const double unit=(usable-lower*count)/total;
            double x=pad;
            const int y=yStart+(space+gap)*r/rows;
            for (int j=0;j<count;++j,++k) {
                const int left=int(std::lround(x));
                x+=lower+unit*share(k);
                const int span=int(std::lround(x))-left;
                x+=gap;
                const auto ratio=aspect(sizes[k]);
                const int maxWidth=n==1?span*81/100:span;
                const double h=std::min({double(itemHeight),maxWidth/ratio,
                    sizes[k].cy>0 && sizes[k].cx>0?std::max(double(px(94)),sizes[k].cy*.94):double(itemHeight)});
                const int w=std::clamp<int>(std::lround(h*ratio),1,span);
                const int drawnH=std::clamp<int>(std::lround(h),1,itemHeight);
                const int cap=std::min(span,std::max(px(132),w));
                auto& s=candidate[k];
                s.row=r;
                s.image={left+(span-w)/2,y+(content-drawnH)/2,w,drawnH};
                s.label={left+(span-cap)/2,s.image.bottom()+px(6),cap,labelH-px(6)};
                score+=std::sqrt(double(w)*drawnH);
            }
        }
        if (score>best) {best=score;out.slots=candidate;}
    }
    return out;
}

int MissionLayout::Hit(POINT p) const {
    if (all.contains(p.x,p.y)) return All;
    if (current.contains(p.x,p.y)) return Current;
    if (close.contains(p.x,p.y)) return Close;
    if (previous.contains(p.x,p.y)) return Previous;
    if (next.contains(p.x,p.y)) return Next;
    for (int i=0;i<int(slots.size());++i) if (slots[i].Contains(p)) return i;
    return Empty;
}

int MissionLayout::Neighbor(int from,UINT key) const {
    const int n=int(slots.size());
    if (!n) return Empty;
    if (from<0 || from>=n) return 0;
    if (key==VK_HOME) return 0;
    if (key==VK_END) return n-1;
    if (key==VK_LEFT || key==VK_RIGHT) return (from+(key==VK_LEFT?n-1:1))%n;
    if (key!=VK_DOWN && key!=VK_UP) return from;
    const auto center=[&](int i){return slots[i].image.x+slots[i].image.w/2;};
    const int rows=slots.back().row+1;
    const int row=(slots[from].row+(key==VK_UP?rows-1:1))%rows;
    int target=from,nearest=width+1;
    for (int i=0;i<n;++i) if (slots[i].row==row) {
        const int distance=std::abs(center(i)-center(from));
        if (distance<nearest) {nearest=distance;target=i;}
    }
    return target;
}

} // namespace lume
