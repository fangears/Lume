#include "DockMotion.h"
#include <algorithm>
#include <cmath>

namespace lume {
namespace {
double Center(Box r) { return r.x + r.w * 0.5; }
int Round(double n) { return static_cast<int>(std::round(n)); }
int Lift(int extra) { return Round(extra * .28); }
constexpr int wingPadding=4, iconInset=14, bounceHeadroom=18;
bool Bouncing(const Layout& dock) {
    return std::ranges::any_of(dock.buttons,[](const Button& b){return b.bouncing || b.bounce64>0;});
}
double Magnification(int zoom) {
    return (std::clamp(zoom, dockZoomLevels.front(), dockZoomLevels.back()) - 100) * .01;
}
}

SIZE DockMotion::BufferSize(const Layout& dock, int zoom) {
    // 从静止底板计算，第一次移入前即可预留两翼、上移、底边和缩放取整的余量。
    const int peak=zoom?Round((56-iconInset)*Magnification(zoom)):0;
    return {dock.viewport.w+2*(peak+wingPadding)+2,dock.viewport.h+peak+Lift(peak)+bounceHeadroom+6+2};
}

void DockMotion::Prepare(Layout& dock, int width, double amount, double peak, int zoom) {
    const int h = dock.bounds.h;
    const bool compact = h < 60;
    dock.viewport = {0, 0, dock.bounds.w, h};
    for (auto& b : dock.buttons) {
        if (b.action == Action::Next || b.action == Action::Previous) continue;
        const auto& r = b.box;
        if (b.action==Action::RestoreWindow) {
            const int span=std::max(1,r.w-8);
            b.icon={r.x+(r.w-span)/2,r.y,span,r.h};
            continue;
        }
        const int size = std::max(1, std::min(r.w - 8, r.h - (compact ? 10 : iconInset)));
        b.icon = {r.x + (r.w - size) / 2, h - size - (compact ? 8 : 11), size, size};
    }
    if (!(amount > 0) || !(peak >= 0) || dock.buttons.empty()) return;
    DockMotion motion;
    motion.SetBase(dock, width, zoom);
    const auto last = dock.buttons.size() - 1;
    peak = std::min(peak, static_cast<double>(last));
    const auto i = static_cast<size_t>(peak);
    const auto a = Center(dock.buttons[i].box);
    const auto b = Center(dock.buttons[std::min(i + 1, last)].box);
    motion.target_ = motion.focus_ = a + (b - a) * (peak - static_cast<double>(i));
    motion.strength_ = std::min(amount, 1.);
    motion.Shape(dock);
}

void DockMotion::Clear() {
    cells_.clear();
    hovered_ = active_ = instant_ = false;
    strength_ = velocity_ = 0.;
}

void DockMotion::SetBase(Layout& dock, int availableWidth, int zoom) {
    if (dock.buttons.empty() || availableWidth <= 0) { Clear(); return; }
    if (!dock.viewport.h) Prepare(dock, availableWidth);
    // 应用数量变化可能让程序坞重新居中，保留指针的屏幕坐标。
    target_ += base_.x - dock.bounds.x;
    focus_ += base_.x - dock.bounds.x;
    base_ = dock.bounds;
    pitch_ = 1;
    int size = 1;
    cells_.resize(dock.buttons.size());
    for (size_t i = 0; i < cells_.size(); ++i) {
        const auto& b = dock.buttons[i];
        cells_[i] = {b.box, b.icon};
        if (b.icon.w) pitch_ = std::max(pitch_, std::min(54,b.box.w));
        size = std::max(size, std::min(42,std::max(b.icon.w,b.icon.h)));
    }
    // 整段动画只在进入时扩展一次透明边缘。玻璃底板始终保持初始屏幕矩形。
    const double magnification = Magnification(zoom);
    const int room = std::max(0, std::min(base_.x, availableWidth - base_.right()) - 2);
    capacity_ = std::min(1., room / (magnification * size));
    const int peak = Round(magnification * size * capacity_);
    wing_ = std::min(room, peak + wingPadding);
    rise_ = peak + Lift(peak);
    first_ = Center(cells_.front().hit);
    last_ = Center(cells_.back().hit);
    // 末端若为窄箭头，提前收紧附近的增长量，让箭头留在底板上。
    // 上限只依赖初始布局，不随波峰变化，避免移动中突然改变缩放比例。
    for (size_t i = 0; i < cells_.size(); ++i) {
        auto& cell = cells_[i];
        const double start = first_ + 2. * static_cast<double>(i);
        const double end = base_.w - last_ + 2. * static_cast<double>(cells_.size() - i - 1);
        const double spare = std::max(0, cell.hit.w - cell.icon.w - 4);
        // 竖屏和横屏预览沿原始比例放大，最大伸展量与图标相同。
        const double growth=cell.icon.w * std::min(1.,42./std::max({1,cell.icon.w,cell.icon.h}));
        cell.growth = std::min(growth * magnification, std::max(0., std::min(start, end) - 9. + spare));
        cell.trim = std::min(spare, cell.growth * .28);
    }
    target_ = std::clamp(target_, first_, last_);
    focus_ = std::clamp(focus_, first_, last_);
    if (strength_ > 0. || Bouncing(dock)) Shape(dock);
}

void DockMotion::Aim(double x, bool animate, Time now) {
    if (cells_.empty() || !std::isfinite(x)) return;
    const double next = std::clamp(x - base_.x, first_, last_);
    if (hovered_ && next == target_ && (animate || !active_)) return;
    if (!active_) previous_ = now;
    if (strength_ == 0.) focus_ = next;
    target_ = next;
    hovered_ = active_ = true;
    instant_ = !animate;
}

void DockMotion::Leave(bool animate, Time now) {
    if (!hovered_ && (animate || !active_)) return;
    if (!active_) previous_ = now;
    hovered_ = false;
    active_ = true;
    instant_ = !animate;
}

bool DockMotion::Tick(Layout& dock, Time now, bool reshape) {
    if (cells_.empty()) return false;
    if (cells_.size() != dock.buttons.size()) { Clear(); return false; }
    if (!active_) return reshape && Shape(dock);
    const double dt = std::chrono::duration<double>(now - previous_).count();
    if (dt <= 0 && !instant_) return reshape && Shape(dock);
    previous_ = now;
    const double goal = hovered_ ? 1. : 0.;
    if (instant_ || dt >= .25) {
        focus_ = target_;
        strength_ = goal;
        velocity_ = 0.;
    } else {
        // 临界阻尼的解析解。快速移入移出时继承上一帧速度，避免重启动画。
        const double rate = hovered_ ? 49. : 47.;
        const double decay = std::exp(-rate * dt);
        const double gap = strength_ - goal;
        const double slope = velocity_ + rate * gap;
        strength_ = std::clamp(goal + (gap + slope * dt) * decay, 0., 1.);
        velocity_ = (velocity_ - slope * rate * dt) * decay;
        if (std::abs(strength_ - goal) < .002 && std::abs(velocity_) < .15) {
            strength_ = goal;
            velocity_ = 0.;
        }
        // 波峰跟随指针，快速反向时限制拖尾距离。
        const double tail = (focus_ - target_) * std::exp(-dt * 90.);
        focus_ = target_ + std::clamp(tail, -.10 * pitch_, .10 * pitch_);
        if (std::abs(tail) < .05 || !strength_) focus_ = target_;
    }
    instant_ = false;
    active_ = strength_ != goal || focus_ != target_;
    return Shape(dock);
}

bool DockMotion::Shape(Layout& dock) {
    // 放大只作用于指针附近。相邻单元利用原有图标间隙，让位移逐渐衰减到零。
    const double radius = pitch_ * 2.45;
    const double strength = strength_ * capacity_;
    size_t anchor = 0;
    for (auto& cell : cells_) {
        const double d = (Center(cell.hit) - focus_) / radius;
        const double t = std::max(0., 1. - d * d);
        cell.extra = strength * cell.growth * t * t * t;
        if (cell.hit.right() <= target_) ++anchor;
    }
    // 按指针对原始单元的分割比例固定锚点，再向两边传递实际需要的间隔。
    // 箭头没有图标，不放大、不缩窄。远离波峰的按钮保持原位。
    auto expansion = [strength](const Cell& cell) { return cell.extra - strength * cell.trim; };
    auto& center = cells_[anchor];
    const double ratio = std::clamp((target_ - center.hit.x) / center.hit.w, 0., 1.);
    center.right = std::max(0., expansion(center));
    center.left = -ratio * center.right;
    center.right += center.left;
    for (size_t i = anchor; i > 0; --i) {
        auto& cell = cells_[i - 1];
        cell.left = std::min(0., cells_[i].left - expansion(cell));
        cell.right = cells_[i].left;
    }
    for (size_t i = anchor + 1; i < cells_.size(); ++i) {
        auto& cell = cells_[i];
        cell.left = cells_[i - 1].right;
        cell.right = std::max(0., cell.left + expansion(cell));
    }
    const int wing = strength > 0. ? wing_ : 0;
    // 两跳之间保留同一个透明外框，仅跳起的图标向上扩展命中区。
    const int rise = (strength > 0. ? rise_ : 0) + (Bouncing(dock)?bounceHeadroom:0);
    const Box frame{base_.x - wing, base_.y - rise, base_.w + 2 * wing, base_.h + rise};
    const auto& first = cells_.front();
    const auto& last = cells_.back();
    double scale = 1.;
    if (-first.left > wing + first.hit.x) scale = (wing + first.hit.x) / -first.left;
    if (last.right > wing + base_.w - last.hit.right())
        scale = std::min(scale, (wing + base_.w - last.hit.right()) / last.right);
    // 狭屏同时存在宽预览和窄按钮时，两端图标的中心仍须留在可点击的底板上。
    const auto leftTravel=-(first.left+first.right)*.5,rightTravel=(last.left+last.right)*.5;
    if (leftTravel>first_-2) scale=std::min(scale,(first_-2)/leftTravel);
    if (rightTravel>base_.w-last_-2) scale=std::min(scale,(base_.w-last_-2)/rightTravel);
    bool changed = frame != dock.bounds;
    dock.bounds = frame;
    dock.viewport = {wing, rise, base_.w, base_.h};
    for (size_t i = 0; i < cells_.size(); ++i) {
        const auto& cell = cells_[i];
        auto& b = dock.buttons[i];
        // 命中区按共享边界取整，图标尺寸单独取整。否则两个边界的取整
        // 误差会令同一个图标在指针靠近时反复缩小、放大一个像素。
        const int left = Round(cell.left * scale), right = Round(cell.right * scale);
        const int extra = Round(cell.extra * scale);
        const double growY=cell.icon.w?cell.extra*scale*cell.icon.h/cell.icon.w:0.;
        const int taller=Round(growY);
        const int magJump=taller+Lift(taller);
        const int bouncePx=Round(b.bounce64/64.);
        const int jump=magJump+bouncePx;
        Box icon{};
        Button::Residual fine{};
        if (cell.icon.w) {
            const int size = cell.icon.w + extra;
            const int x = cell.icon.x + wing + Round((cell.left + cell.right - cell.extra) * scale * .5);
            icon = {x, cell.icon.y + rise - jump, size, cell.icon.h+taller};
            const auto preciseX=(cell.left+cell.right-cell.extra)*scale*.5;
            const auto preciseSize=cell.extra*scale;
            fine.x=static_cast<short>(Round((preciseX-Round(preciseX))*64));
            fine.y=static_cast<short>(Round((jump-1.28*growY)*64)-b.bounce64);
            fine.size=static_cast<short>(Round((preciseSize-extra)*64));
        }
        const int top=cell.hit.y+rise-magJump;
        const int hitTop=cell.icon.w?std::min(top,icon.y):top;
        const Box hit{cell.hit.x+wing+left,hitTop,cell.hit.w+right-left,cell.hit.bottom()+rise-hitTop};
        changed |= b.box != hit || b.icon != icon || b.fine != fine || b.bounceExtension!=top-hitTop;
        b.bounceExtension=top-hitTop;
        b.fine=fine;
        b.box = hit;
        b.icon = icon;
    }
    return changed;
}

} // namespace lume
