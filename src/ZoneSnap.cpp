#include "ZoneSnap.h"
#include <algorithm>
#include <cstdlib>
#include <utility>

namespace lume {
namespace {
constexpr int alignRange=10,releaseExtra=6,touchTolerance=5;

enum class Grip { Move,Fixed,First,Last };
struct Direction {Grip x,y;LPCWSTR cursor;};
Direction direction(int hit) noexcept {
    using enum Grip;
    switch (hit) {
    case HTLEFT:        return {First,Fixed,IDC_SIZEWE};
    case HTRIGHT:       return {Last,Fixed,IDC_SIZEWE};
    case HTTOP:         return {Fixed,First,IDC_SIZENS};
    case HTBOTTOM:      return {Fixed,Last,IDC_SIZENS};
    case HTTOPLEFT:     return {First,First,IDC_SIZENWSE};
    case HTTOPRIGHT:    return {Last,First,IDC_SIZENESW};
    case HTBOTTOMLEFT:  return {First,Last,IDC_SIZENESW};
    case HTBOTTOMRIGHT: return {Last,Last,IDC_SIZENWSE};
    default:            return {Move,Move,IDC_SIZEALL};
    }
}

struct Axis {
    Grip grip;
    int start,end,value,low,high,held;
    int target{-1};
    std::pair<bool,int> score{};
    Axis(Grip mode,int first,int last,int delta,int minimum,int begin,int limit,int hold)
        :grip(mode),start(first),end(last),held(hold) {
        // 左、上沿移动时把右、下沿钉住。仅拖一条边时另一轴不跟手、不参与吸附。
        low=grip==Grip::Last?start+minimum:begin;
        high=grip==Grip::First?end-minimum:grip==Grip::Move?limit-(end-start):limit;
        high=std::max(low,high);
        value=grip==Grip::Fixed?start:std::clamp((grip==Grip::Last?end:start)+delta,low,high);
    }
    int origin(int coordinate) const {return grip==Grip::Last?start:coordinate;}
    int size(int coordinate) const {
        if (grip==Grip::First) return end-coordinate;
        if (grip==Grip::Last) return coordinate-start;
        return end-start;
    }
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
    void consider(int first,int last,int across) {
        if (grip==Grip::Fixed) return;
        // 整体移动时以起边为基准；缩放时只把活动边与邻居对齐或留出间距。
        const int length=grip==Grip::Move?end-start:0;
        const int before=first-zoneGap-length;
        const bool facing=across<-touchTolerance;
        if (grip!=Grip::First) offer(before,zoneGap+(value>before?touchTolerance:0),across,facing);
        if (grip!=Grip::Last) offer(last+zoneGap,zoneGap+(value<last+zoneGap?touchTolerance:0),across,facing);
        if (across<-touchTolerance-releaseExtra) return;
        if (grip!=Grip::Last) offer(first,alignRange,across);
        if (grip!=Grip::First) offer(last-length,alignRange,across);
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

LPCWSTR ZoneResizeCursor(int hit) noexcept {return direction(hit).cursor;}

ZoneSnap::ZoneSnap(const Model& m,const Layout& source,int hit)
    :initial_(m.ClampZone(source.bounds,source.collapsed)),area_(m.ClampZone({0,0,m.width,m.height})),minimum_(m.ClampZone({})),
     id_(source.zone),hit_(source.collapsed?HTCAPTION:hit) {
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
    const auto grip=direction(hit_);
    if (grip.x==Grip::Fixed) dx=0;
    if (grip.y==Grip::Fixed) dy=0;
    if (!dx && !dy) {
        heldX_=heldY_=-1;
        return current_=start;
    }
    Axis x{grip.x,start.x,start.right(),dx,minimum_.w,area_.x,area_.right(),heldX_};
    Axis y{grip.y,start.y,start.bottom(),dy,minimum_.h,area_.y,area_.bottom(),heldY_};
    // 每一帧都从按下时的原始位置计算，拉脱后立即恢复正常跟手。
    auto bounds=[&](int px,int py) {
        return Box{x.origin(px),y.origin(py),x.size(px),y.size(py)};
    };
    const Box raw=bounds(x.value,y.value);
    for (const auto& peer:peers_) {
        const auto b=peer.bounds;
        const int horizontal=std::max(raw.x-b.right(),b.x-raw.right());
        const int vertical=std::max(raw.y-b.bottom(),b.y-raw.bottom());
        x.consider(b.x,b.right(),vertical);
        y.consider(b.y,b.bottom(),horizontal);
    }
    if ((grip.y==Grip::Move || grip.y==Grip::First) && dy && y.target<0)
        y.offer(area_.y,alignRange,0);
    return current_=bounds(x.apply(heldX_),y.apply(heldY_));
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
