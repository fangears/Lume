#pragma once

#include <windows.h>
#include <string_view>
#include <vector>

namespace lume {

// 所有调用均在主线程。只接管原本可见的外壳窗口，临时工作区变更在退出时交还。
class ShellVisibility {
public:
    ShellVisibility() = default;
    ~ShellVisibility();
    ShellVisibility(const ShellVisibility&) = delete;
    ShellVisibility& operator=(const ShellVisibility&) = delete;

    bool Apply(bool hideTaskbar, bool hideIcons);
    bool Refresh();
    void Restore();
    bool TaskbarHidden() const;
    bool PeekPrimary(bool show);
    bool Peeking() const {return peeked_!=nullptr;}
    bool IconsHidden() const;
    struct DisplayBand {
        HMONITOR screen{};
        RECT bounds{};
        int dpi{};
    };
    bool HasPendingRelease() const {return !retired_.empty();}
    bool HasSecondaryBars() const {return !secondary_.empty();}
    // 仅当有窗口完成归还或任务栏的接管状态实际改变时返回 true。
    bool SyncWorkArea();
    // 只有已被本实例和保护进程共同接管的任务栏才能保存临时侧边预留。
    HWND Anchor(HMONITOR screen) const;
    static RECT InsetArea(const MONITORINFO&,LONG savedLeft,LONG savedRight,LONG pixels,bool right);
    static bool Inset(HWND bar,HMONITOR screen,LONG pixels,bool right=false);

    // 工作区重新协商时，外壳可能短暂显示任务栏。仅重新隐藏已接管的窗口。
    bool RehideBar(HWND window) const;
    bool Interested(HWND window) const;
    bool InterestedBar(HWND window) const;
    bool NeedsBarRepair() const;

    // 仅在单实例检查前处理 --shell-guard= 参数，守护进程无界面、无轮询。
    static int Guard(std::wstring_view args);
    // 只回收已退出实例的标记。0 为成功，5 为仍有进程占用，6 为未能确认恢复。
    static int Recover();

private:
    HWND taskbar_{}, icons_{}, peeked_{};
    std::vector<HWND> secondary_,retired_;
    HANDLE guard_{}, stop_{}, alive_{};
    unsigned guardGen_{};
    bool hideTaskbar_{}, hideIcons_{};

    bool EnsureGuard();
    void StopGuard();
};

} // namespace lume
