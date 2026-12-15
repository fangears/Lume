#include "DockReorder.h"
#include <algorithm>
#include <cmath>

namespace lume {
bool DockReorder::Begin(Layout base,const Layout& showing,int slot,int pins,bool canPin,Time now) {
    if (slot<0 || slot>=base.count || pins<0 || pins>base.count ||
        base.buttons.size()!=showing.buttons.size()) return false;
    first_=last_=gap_=-1;
    for (int i=0;i<static_cast<int>(base.buttons.size());++i) {
        auto& b=base.buttons[i];
        if (b.dockSlot!=showing.buttons[i].dockSlot) return false;
        if (b.dockSlot<0) continue;
        if (first_<0) first_=i;
        last_=i;
        if (b.dockSlot==slot) gap_=i;
    }
    if (gap_<0 || first_<1 || size_t(last_+1)>=base.buttons.size()) return false;
    slot_=slot;
    pins_=pins;
    canPin_=canPin;
    base_=std::move(base);
    frame_=showing;
    const auto& buttons=base_.buttons;
    const int edge=std::clamp(first_+pins-base_.offset,first_,last_+1);
    line_=(buttons[edge-1].box.right()+buttons[edge].box.x)/2;
    if (edge>last_) line_=buttons[last_].box.right()+6;
    start_.resize(buttons.size());
    goals_.resize(buttons.size());
    frame_.buttons[gap_].action=Action::DockGap;
    drop_={};
    Arrange(gap_,edge,true,now);
    return true;
}

DockDrop DockReorder::Locate(POINT desk) const {
    const int x=desk.x-base_.bounds.x,y=desk.y-base_.bounds.y;
    if (y < -82 || y>base_.bounds.h+22 || x < -40 || x>base_.bounds.w+40) return {};
    // 以原分隔线判定跨区。让位后允许移回新插槽的中心再松手，防止分隔线来回跳。
    const int inset=drop_.pin==WasPinned()?3:std::max(3,base_.buttons[first_].box.w/2-3);
    const int slack=drop_.position<0?0:drop_.pin?inset:-inset;
    const bool pin=x<=line_+slack;
    if (pin && !canPin_) return {};
    int pos=pin?std::min(base_.offset,pins_):std::max(0,base_.offset-pins_);
    for (int i=first_;i<=last_;++i) {
        const auto& b=base_.buttons[i];
        if (b.dockSlot==slot_ || (b.dockSlot<pins_)!=pin) continue;
        if (x>b.box.x+b.box.w/2 || (x==b.box.x+b.box.w/2 && b.dockSlot>slot_)) ++pos;
    }
    return {pos,pin};
}

bool DockReorder::Aim(POINT desk,bool animate,Time now) {
    if (slot_<0) return false;
    auto next=Locate(desk);
    if (next==drop_ && (animate || !moving_)) return false;
    Tick(now);
    drop_=next;
    const bool valid=next.position>=0;
    const int boundary=pins_+(valid?int(next.pin)-int(WasPinned()):0);
    const int target=valid?(next.pin?0:boundary)+next.position:slot_;
    Arrange(std::clamp(first_+target-base_.offset,first_,last_),
            std::clamp(first_+boundary-base_.offset,first_,last_+1),animate,now);
    return true;
}
void DockReorder::Arrange(int target,int boundary,bool animate,Time now) {
    auto& list=frame_.buttons;
    if (gap_<target) std::rotate(list.begin()+gap_,list.begin()+gap_+1,list.begin()+target+1);
    if (gap_>target) std::rotate(list.begin()+target,list.begin()+gap_,list.begin()+gap_+1);
    gap_=target;
    const auto plate=frame_.viewport;
    const int oldBoundary=std::clamp(first_+pins_-base_.offset,first_,last_+1);
    for (int i=0;i<static_cast<int>(list.size());++i) {
        auto& b=list[i];
        const auto& cell=base_.buttons[i];
        start_[i]={b.icon.x+b.fine.x/64.,b.icon.y+b.fine.y/64.,b.icon.w+b.fine.size/64.};
        int shift=plate.x;
        if (i>=first_ && i<=last_) {
            if (i>=oldBoundary) shift-=12;
            if (i>=boundary) shift+=12;
        }
        b.box=cell.box;
        b.box.x+=shift;
        b.box.y+=plate.y;
        auto& goal=goals_[i];
        goal=cell.icon;
        if (goal.w) {goal.x+=shift;goal.y+=plate.y;}
        if (i==gap_ || !animate) {b.icon=goal;b.fine={};}
    }
    began_=now;
    moving_=animate;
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
