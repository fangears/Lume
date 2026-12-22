#pragma once

#include "Model.h"
#include <chrono>

namespace lume {

// 两个应用分组之间的固定间距。普通布局和拖动预览共用这一宽度。
inline constexpr int dockDivider=12;

// 全部坐标均为相对主屏工作区的逻辑像素。
class DockMotion {
public:
    using Time = std::chrono::steady_clock::time_point;

    // 仅在业务布局变化时传入未放大的程序坞。随后 Tick 原地更新帧布局。
    void SetBase(Layout& dock, int availableWidth, int zoom = defaultDockZoom);
    void Aim(double x, bool animate = true, Time now = std::chrono::steady_clock::now());
    void Leave(bool animate = true, Time now = std::chrono::steady_clock::now());
    bool Tick(Layout& dock, Time now, bool reshape=false);
    bool Active() const { return active_; }
    void Clear();

    // 设置静态几何，同时兼容按序号预览放大效果。
    static void Prepare(Layout& dock, int availableWidth, double amount = 0, double peak = -1, int zoom = defaultDockZoom);
    static SIZE BufferSize(const Layout& dock, int zoom);

private:
    struct Cell {
        Box hit, icon;
        double growth{}, trim{}, extra{}, left{}, right{};
    };
    std::vector<Cell> cells_;
    Box base_{};
    int pitch_{}, wing_{}, rise_{};
    double first_{}, last_{}, target_{}, focus_{}, strength_{}, velocity_{}, capacity_{1.};
    Time previous_{};
    bool hovered_{}, active_{}, instant_{};

    bool Shape(Layout& dock);
};

} // namespace lume
