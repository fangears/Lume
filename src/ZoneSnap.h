#pragma once
#include "Model.h"

namespace lume {

// 坐标原点已在状态栏下方。普通桌面的顶边与分区间距一致，窄屏沿用较小的侧边距。
constexpr int ZoneSideInset(int width) {return width>840?30:12;}
constexpr int ZoneTopInset(int width) {
    const int side=ZoneSideInset(width);
    return side<zoneGap?side:zoneGap;
}

// 一次分区拖动只读取一次邻居的可见矩形。预览用逻辑坐标，松手前不改变布局设置。
class ZoneSnap final {
public:
    ZoneSnap(const Model&,const Layout& source,bool resize);
    void Include(const Layout& other);
    Box Preview(int dx,int dy);
    bool Finish(Model&,bool cancel);
private:
    struct Peer {int id;Box bounds;};
    std::vector<Peer> peers_;
    Box initial_,current_,area_,minimum_;
    int id_,offset_,browse_,expandedHeight_{};
    bool resize_{};
    int heldX_{-1},heldY_{-1};
};
} // namespace lume
