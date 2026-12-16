#pragma once
#include "WindowService.h"
#include <atomic>

namespace lume {
// 仅由明确的应用右键操作触发。调用线程不拥有窗口，取消标志由调用方保持至返回。
// 只有看到新出现的系统菜单才返回成功。失败时调用方可显示本地菜单。
bool ShowTaskbarMenu(const WindowItem& item,const std::atomic_bool* canceled=nullptr) noexcept;

namespace taskbar {
// 系统按钮的身份与可访问名称分开。名称只用来区分已经核实的同一应用的多个按钮。
struct Button {
    std::wstring automationId,exePath,name;
    bool controlsTarget{};
};
// -1 表示本屏没有匹配，-2 表示匹配有歧义，不能换到其他屏幕猜测。
int Select(const WindowItem& item,std::span<const Button> buttons);

// 只提交一次。提供程序可能延迟打开菜单或忽略请求，需要独立核实弹窗。
template<class Submit,class Probe,class Wait>
bool Request(const std::atomic_bool* canceled,Submit submit,Probe opened,Wait wait) {
    auto stop=[&] {return canceled && canceled->load(std::memory_order_relaxed);};
    if (stop()) return false;
    const bool pending=submit();
    if (opened()) return true;
    if (!pending) return false;
    for (DWORD delay:{12,20,32,48,64,96}) {
        if (stop()) return false;
        wait(delay);
        if (opened()) return true;
    }
    return false;
}
}
} // namespace lume
