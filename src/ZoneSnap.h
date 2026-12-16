#pragma once
#include "Model.h"

namespace lume {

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
