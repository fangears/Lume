#pragma once
#include "Model.h"
#include <chrono>

namespace lume {
// 只在拖动时存在。按放大前的固定单元判定落点，让位动画不会改变下一次命中。
class DockReorder {
public:
    using Time=std::chrono::steady_clock::time_point;
    bool Begin(Model& model,const Layout& showing,int slot,Time now);
    bool Aim(POINT desk,bool animate,Time now);
    bool Tick(Time now);
    bool Moving() const {return moving_;}
    POINT Lift(POINT cursor,int top,int dpi) const;
    // 以程序坞窗口为原点。让位过程中，绘制用的分隔线避开滑动的图标。
    struct Boundary {int target{-1},visible{-1};};
    static Boundary Divider(const Layout&);
    const Layout& Preview() const {return frame_;}
    DockDrop Drop() const {return drop_;}
    bool WasPinned() const {return slot_<pins_;}
    int Slot() const {return slot_;}
private:
    Layout base_,frame_;
    struct Position {double x{},y{},size{},height{};};
    std::vector<Position> start_;
    std::vector<Box> goals_;
    std::vector<int> pageWindows_;
    int slot_{-1},pins_{},first_{},last_{},gap_{},cursorX_{};
    bool canPin_{},moving_{};
    Time began_{};
    DockDrop drop_;
    DockDrop Locate(POINT desk) const;
    void Arrange(int target,int boundary,bool animate,Time now);
};
} // namespace lume
