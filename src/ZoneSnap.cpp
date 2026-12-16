#include "ZoneSnap.h"
#include <algorithm>
#include <cstdlib>
#include <utility>

namespace lume {
namespace {
constexpr int alignRange=10,releaseExtra=6,touchTolerance=5;

struct Axis {
    int value,low,high,held;
    int target{-1};
    std::pair<bool,int> score{};
    void offer(int coordinate,int reach,int across,bool facing=false) {
        const int candidate=std::clamp(coordinate,low,high);
        const bool retained=candidate==held;
        const int radius=reach+(retained?releaseExtra:0);
        const int distance=std::abs(value-coordinate);
        if (distance>radius || across>zoneGap+radius) return;
        // 正对邻居时优先留出间距，避免为了对齐另一行而压到邻居上。
        // 同类候选优先保留已吸附的边，确实拉开后再切换。
        const auto cost=std::pair{!facing,retained?-1:distance};
        if (target<0 || cost<score) {score=cost;target=candidate;}
    }
    void consider(int first,int last,int length,int across,bool resize) {
        // 相对的两边留出自动排列所用的间距。调整大小时左上角始终不动。
        const int before=first-zoneGap-(resize?0:length);
        const bool facing=across<-touchTolerance;
        offer(before,zoneGap+(value>before?touchTolerance:0),across,facing);
        if (!resize) offer(last+zoneGap,zoneGap+(value<last+zoneGap?touchTolerance:0),across,facing);
        if (across<-touchTolerance-releaseExtra) return;
        if (!resize) offer(first,alignRange,across);
        offer(last-(resize?0:length),alignRange,across);
    }
    int apply(int& hold) const {
        hold=target;
        return target<0?value:target;
    }
};
bool overlap(Box a,Box b) {
    return a.x<b.right() && b.x<a.right() && a.y<b.bottom() && b.y<a.bottom();
}
} // namespace

ZoneSnap::ZoneSnap(const Model& m,const Layout& source,bool resize)
    :initial_(m.ClampZone(source.bounds,source.collapsed)),area_(m.ClampZone({0,0,m.width,m.height})),minimum_(m.ClampZone({})),
     id_(source.zone),resize_(resize && !source.collapsed) {
    const auto& zone=m.zones.at(id_);
    offset_=zone.offset;
    browse_=zone.browse;
    if (source.collapsed) {
        expandedHeight_=zone.placement.h?zone.placement.h:minimum_.h;
        initial_.h=source.bounds.h;
    }
    current_=initial_;
    peers_.reserve(m.zones.size());
}
void ZoneSnap::Include(const Layout& other) {
    if (other.zone!=id_ && other.bounds.w>0 && other.bounds.h>0)
        peers_.push_back({other.zone,other.bounds});
}
Box ZoneSnap::Preview(int dx,int dy) {
    const auto start=initial_;
    if (!dx && !dy) {
        heldX_=heldY_=-1;
        return current_=start;
    }
    const int left=resize_?start.x+minimum_.w:area_.x;
    const int top=resize_?start.y+minimum_.h:area_.y;
    const int right=area_.right()-(resize_?0:start.w);
    const int bottom=std::max(top,area_.bottom()-(resize_?0:start.h));
    Axis x{std::clamp((resize_?start.right():start.x)+dx,left,right),left,right,heldX_};
    Axis y{std::clamp((resize_?start.bottom():start.y)+dy,top,bottom),top,bottom,heldY_};
    // 每一帧都从按下时的原始位置计算，拉脱后立即恢复正常跟手。
    const Box raw=resize_?Box{start.x,start.y,x.value-start.x,y.value-start.y}:Box{x.value,y.value,start.w,start.h};
    for (const auto& peer:peers_) {
        const auto b=peer.bounds;
        const int horizontal=std::max(raw.x-b.right(),b.x-raw.right());
        const int vertical=std::max(raw.y-b.bottom(),b.y-raw.bottom());
        x.consider(b.x,b.right(),raw.w,vertical,resize_);
        y.consider(b.y,b.bottom(),raw.h,horizontal,resize_);
    }
    // 没有相邻分区时也能贴齐顶边。单纯横移或调整大小时保持原有纵坐标。
    if (!resize_ && dy && y.target<0) y.offer(top,alignRange,0);
    const int px=x.apply(heldX_),py=y.apply(heldY_);
    current_=resize_?Box{start.x,start.y,px-start.x,py-start.y}:Box{px,py,start.w,start.h};
    return current_;
}
bool ZoneSnap::Finish(Model& m,bool cancel) {
    auto& source=m.zones.at(id_);
    if (cancel || current_==initial_) {
        source.offset=offset_;
        source.browse=browse_;
        return false;
    }
    const auto previous=source.placement;
    source.placement=current_;
    if (expandedHeight_) source.placement.h=expandedHeight_;
    if (m.overlay) {
        // 管理工具栏下的首行就是桌面顶边。只横移或缩放时保留先前的手动纵坐标，
        // 其余自动分区可能因工具栏临时换行，不能把这些临时坐标写回桌面。
        if (previous.w && current_.y==initial_.y) source.placement.y=previous.y;
        else if (current_.y==area_.y) source.placement.y=ZoneTopInset(m.width);
        return true;
    }
    // 只固定会跳位且没有被主动覆盖的邻居。预演不创建文件按钮或改变滚动状态。
    auto automatic=[&](const Peer& p) {
        const auto it=m.zones.find(p.id);
        return it!=m.zones.end() && !it->second.placement.w;
    };
    auto displaced=[&](const Layout& next)->const Peer* {
        if (m.zones.at(next.zone).placement.w) return nullptr;
        const auto it=std::ranges::find(peers_,next.zone,&Peer::id);
        if (it==peers_.end() || it->bounds==next.bounds || overlap(current_,it->bounds)) return nullptr;
        return &*it;
    };
    std::vector<Zone*> fixed;
    while (std::ranges::any_of(peers_,automatic)) {
        const auto count=fixed.size();
        for (const auto& next:m.Zones(true)) if (const auto* peer=displaced(next)) {
            auto& zone=m.zones.at(next.zone);
            zone.placement=m.ClampZone(peer->bounds,zone.folded);
            fixed.push_back(&zone);
        }
        if (fixed.size()==count) break;
    }
    // 前一行稳定后，后面的分区可能无需固定。只在松手时检查一次，
    // 每个新固定的邻居最多尝试恢复一次，已有的手动位置不参与。
    if (fixed.size()>1) {
        for (auto* zone:fixed) {
            const auto old=std::exchange(zone->placement,Box{});
            if (std::ranges::any_of(m.Zones(true),displaced)) zone->placement=old;
        }
    }
    return true;
}
} // namespace lume
