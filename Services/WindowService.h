#pragma once

#include <windows.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace lume {

std::optional<RECT> RecoveryRect(const RECT& window, const RECT& work);

struct WindowItem {
    HWND handle{};
    DWORD processId{};
    std::wstring title, appName, exePath;
    HICON icon{}; // 由服务持有，借用到下一次刷新。
    bool isMinimized{}, isActive{};
    HMONITOR monitor{};
    bool stillOnStage{}; // 短暂失焦或收起未完成，屏幕上仍有这扇前台窗口。
    bool genericIcon{}; // 系统通用占位图不能作为通知区的应用标志。
    std::wstring appId; // 仅保存系统确认的包应用身份，不从窗口名称推断。
    bool operator==(const WindowItem&) const = default;
};

struct VirtualDesktopInfo {
    GUID id{};
    int index{}, count{}; // 序号从 1 开始，0 表示未知。
    std::wstring name;
    std::wstring Label() const;
    static VirtualDesktopInfo FromIds(std::span<const GUID> ids, const GUID& current);
    bool operator==(const VirtualDesktopInfo&) const = default;
};

class WindowService {
public:
    WindowService();
    ~WindowService();
    VirtualDesktopInfo CurrentDesktop() const;
    // 只通知变化，收到消息后重新读取。传空窗口停止订阅。
    bool WatchDesktops(HWND target, UINT message);
    bool EnsureCurrentDesktop(HWND ownWindow, const VirtualDesktopInfo& desktop);
    std::vector<WindowItem> Snapshot();
    bool Activate(HWND handle, bool toggle = false);
    bool Recover(HWND handle);
    void Minimize(HWND handle);
    bool IsFullScreen();
    bool IsDesktopForeground(HWND window=GetForegroundWindow());
    static HMONITOR DesktopPoint(POINT point);

private:
    struct Metadata {
        DWORD processId{};
        std::wstring appName, exePath, appId;
        HICON icon{};
        bool seen{},genericIcon{};

        Metadata() = default;
        Metadata(const Metadata&) = delete;
        Metadata& operator=(const Metadata&) = delete;
        ~Metadata() { if (icon) DestroyIcon(icon); }
    };

    struct VirtualDesktops;
    std::unique_ptr<VirtualDesktops> desktops_;
    std::unordered_map<HWND, Metadata> cache_;
    bool IsCurrent(HWND handle) const;
};

} // namespace lume
