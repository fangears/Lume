#include "DockReorder.h"
#include "DockMotion.h"
#include <algorithm>
#include <cmath>

namespace lume {
bool DockReorder::Begin(Model& model,const Layout& showing,int slot,Time now) {
    slot_=-1;
    moving_=false;
    drop_={};
    auto base=model.Dock();
    if (slot<0 || slot>=base.count || base.buttons.size()!=showing.buttons.size()) return false;
    first_=last_=gap_=-1;
    for (int i=0;i<static_cast<int>(base.buttons.size());++i) {
        auto& b=base.buttons[i];
        if (b.dockSlot!=showing.buttons[i].dockSlot) return false;
        if (b.dockSlot<0) continue;
        if (first_<0) first_=i;
        if (b.dockSlot!=base.offset+i-first_ || b.box.w<=0 || b.box.w!=base.buttons[first_].box.w) return false;
        last_=i;
        if (b.dockSlot==slot) gap_=i;
    }
    if (gap_<0 || first_<1 || size_t(last_+1)>=base.buttons.size()) return false;
    slot_=slot;
    pins_=model.PinnedCount();
    canPin_=model.CanPin(slot);
    base_=std::move(base);
    frame_=showing;
    const auto& buttons=base_.buttons;
    const int edge=std::clamp(first_+pins_-base_.offset,first_,last_+1);
    line_=(buttons[edge-1].box.right()+buttons[edge].box.x)/2;
    // 全部应用常驻时两道间距合并，初次跨线仍按实际可见的分隔线处理。
    const auto& nearEdge=buttons[WasPinned()?edge-1:edge].box;
    crossed_=nearEdge.x+nearEdge.w/2+(WasPinned()?dockDivider:-dockDivider);
    start_.resize(buttons.size());
    goals_.resize(buttons.size());
    // 分组边界在当前页以外时，跨线会翻到另一页。只在此时记录页外应用的窗口序号。
    pageWindows_.clear();
    if (pins_<base_.offset || pins_>base_.offset+last_-first_+1) {
        pageWindows_.reserve(base_.count);
        for (int n=0;n<base_.count;++n) pageWindows_.push_back(model.DockWindow(n));
    }
    Arrange(gap_,edge,true,now);
    return true;
}

DockDrop DockReorder::Locate(POINT desk) const {
    const int x=desk.x-base_.bounds.x,y=desk.y-base_.bounds.y;
    if (y < -82 || y>base_.bounds.h+22 || x < -40 || x>base_.bounds.w+40) return {};
    // 以原分隔线判定跨区。让位后允许移回新插槽的中心再松手，防止分隔线来回跳。
    int line=line_;
    if (drop_.position>=0) {
        if (drop_.pin!=WasPinned()) line=drop_.pin?std::max(line,crossed_):std::min(line,crossed_);
        line+=drop_.pin?3:-3;
    }
    const bool pin=x<=line;
    if (pin && !canPin_) return {};
    // 跨线后分隔线也会移动。直接使用松手后的格子边界，不能用旧图标的中心逐个计数。
    const int boundary=pins_+int(pin)-int(WasPinned());
    const int start=pin?0:boundary,end=pin?boundary:base_.count;
    const int low=std::clamp(base_.offset,start,end-1);
    const int high=std::clamp(base_.offset+last_-first_,start,end-1);
    const auto& first=base_.buttons[first_].box;
    const int origin=first.x+dockDivider*(int(!pin)-int(base_.offset>=pins_));
    int slot=std::clamp(base_.offset+std::max(0,x-origin)/first.w,low,high);
    if (drop_.position>=0 && drop_.pin==pin) {
        // 同一格边缘留出小幅回差，避免手抖让相邻应用来回让位。
        const int before=start+drop_.position;
        const int left=origin+(before-base_.offset)*first.w;
        if (x>=left-3 && x<left+first.w+3) slot=before;
    }
    return {slot-start,pin};
}

bool DockReorder::Aim(POINT desk,bool animate,Time now) {
    if (slot_<0) return false;
    auto next=Locate(desk);
    if (next==drop_ && (animate || !moving_)) return false;
    Tick(now);
    drop_=next;
    const auto source=base_.buttons[first_+slot_-base_.offset].action;
    // 拖出范围时还原原图标，取消已关闭应用的常驻时也没有新的落脚点。
    const bool remove=next.position>=0 && !next.pin && source==Action::LaunchPin;
    const bool landing=next.position>=0 && !remove;
    frame_.buttons[gap_].action=landing?Action::DockGap:remove?Action::None:source;
    const int boundary=pins_+(landing?int(next.pin)-int(WasPinned()):0);
    const int target=landing?(next.pin?0:boundary)+next.position:slot_;
    const int previous=frame_.offset;
    frame_.offset=std::clamp(base_.offset,target-(last_-first_),target);
    Arrange(first_+target-frame_.offset,
            std::clamp(first_+boundary-frame_.offset,first_,last_+1),animate && previous==frame_.offset,now);
    return true;
}
POINT DockReorder::Lift(POINT cursor,int top,int dpi) const {
    // 水平方向始终跟手。靠近底板时压缩下移距离，露出落点并避免浮标被屏幕底边裁去。
    const int start=top+MulDiv(base_.bounds.y-26,dpi,96);
    const int travel=std::clamp<int>(cursor.y-start,0,MulDiv(base_.bounds.h+32,dpi,96));
    cursor.y-=travel-travel/6;
    return cursor;
}
void DockReorder::Arrange(int target,int boundary,bool animate,Time now) {
    auto& list=frame_.buttons;
    if (gap_<target) std::rotate(list.begin()+gap_,list.begin()+gap_+1,list.begin()+target+1);
    if (gap_>target) std::rotate(list.begin()+target,list.begin()+gap_,list.begin()+gap_+1);
    gap_=target;
    const auto plate=frame_.viewport;
    const int oldBoundary=std::clamp(first_+pins_-base_.offset,first_,last_+1);
    moving_=false;
    for (int i=0;i<static_cast<int>(list.size());++i) {
        auto& b=list[i];
        const auto& cell=base_.buttons[i];
        if (!pageWindows_.empty() && i>=first_ && i<=last_ && i!=gap_) {
            // 排除落点，再映射回拖动前的序号。松手时邻居也应与预览一致。
            int source=frame_.offset+i-first_-int(i>gap_);
            if (source>=slot_) ++source;
            if (b.dockSlot!=source) {
                b.dockSlot=source;
                const int window=pageWindows_[source];
                b.action=window<0?Action::LaunchPin:Action::Switch;
                b.index=window<0?source:window;
                b.tip.clear();
            }
        }
        start_[i]={b.icon.x+b.fine.x/64.,b.icon.y+b.fine.y/64.,b.icon.w+b.fine.size/64.};
        int shift=plate.x;
        if (i>=first_ && i<=last_) shift+=dockDivider*(int(i>=boundary)-int(i>=oldBoundary));
        b.box=cell.box;
        b.box.x+=shift;
        b.box.y+=plate.y;
        auto& goal=goals_[i];
        goal=cell.icon;
        if (goal.w) {goal.x+=shift;goal.y+=plate.y;}
        if (i==gap_ || !animate) {b.icon=goal;b.fine={};}
        else if (goal.w && (goal!=b.icon || b.fine!=Button::Residual{})) moving_=true;
    }
    began_=now;
}

bool DockReorder::Tick(Time now) {
    if (!moving_) return false;
    const double t=std::clamp(std::chrono::duration<double>(now-began_).count()/.145,0.,1.);
    const double tail=(1.-t)*(1.-t)*(1.-t);
    auto sample=[&](double from,int to,int& out,short& fraction) {
        const double value=to+(from-to)*tail;
        out=static_cast<int>(std::round(value));
        fraction=static_cast<short>(std::round((value-out)*64.));
    };
    for (int i=0;i<static_cast<int>(frame_.buttons.size());++i) {
        auto& b=frame_.buttons[i];
        const auto& goal=goals_[i];
        if (i==gap_ || !goal.w) continue;
        const auto& start=start_[i];
        sample(start.x,goal.x,b.icon.x,b.fine.x);
        sample(start.y,goal.y,b.icon.y,b.fine.y);
        sample(start.size,goal.w,b.icon.w,b.fine.size);
        b.icon.h=b.icon.w;
    }
    moving_=t<1.;
    return true;
}
} // namespace lume
