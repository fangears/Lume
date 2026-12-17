#pragma once

#include <windows.h>
#include <optional>
#include <span>
#include <vector>

namespace lume::snap {

struct Pane {
    HWND window{};
    RECT frame{}; // 屏幕物理像素，尽量不含隐形的拖拽边框。
    bool arranged{};
    bool legacy{}; // 系统缺少贴靠查询接口，不能等同于明确未贴靠。
};

// 只有核对原组窗口时才需要读取已失去系统贴靠状态的普通窗口边界。
std::optional<Pane> Read(HWND window,bool includeFloating=false);

// 调用方按前后顺序提供同一屏幕、同一桌面上的候选窗口。返回顺序保持不变。
std::vector<Pane> Group(std::span<const Pane> candidates,HWND lead,RECT work,int dpi);
// 已经能组合的前两扇窗口，仍可能只占三栏或四格的一部分。
bool Complete(std::span<const Pane> panes,RECT work,int dpi);

} // namespace lume::snap
