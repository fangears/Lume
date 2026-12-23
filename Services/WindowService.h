#pragma once

#include <windows.h>
#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace lume {
namespace window_icon { class Queue; }

std::optional<RECT> RecoveryRect(const RECT& window, const RECT& work, int dpi = 96);

inline constexpr wchar_t settingsClass[]=L"Lume.Settings";
// 同一进程中的工具层、命名框和消息窗口始终排除，只允许独立的设置主窗口。
inline bool IsSettingsWindow(HWND h) {
    DWORD pid{};
    wchar_t name[64]{};
    const auto style=GetWindowLongPtrW(h,GWL_EXSTYLE);
    return (style&WS_EX_APPWINDOW) && !(style&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE)) &&
           GetWindowThreadProcessId(h,&pid) && pid==GetCurrentProcessId() &&
           GetClassNameW(h,name,64) && !lstrcmpW(name,settingsClass);
}

// 跨刷新保存轻量身份。窗口切换动效和延迟还原均只使用同一扇窗口的记录。
struct WindowIdentity {
    HWND handle{};
    DWORD process{},thread{};
    bool operator==(const WindowIdentity&) const=default;
    bool Live() const {
        DWORD pid{};
        const auto owner=GetWindowThreadProcessId(handle,&pid);
        return owner && process && pid==process && (!thread || thread==owner);
    }
};

struct WindowItem {
    HWND handle{};
    DWORD processId{};
    std::wstring title, appName, exePath;
    HICON icon{}; // 快照保留图标所有权，供视图直接使用。
    bool isMinimized{}, isActive{};
    HMONITOR monitor{};
    bool stillOnStage{}; // 短暂失焦或收起未完成，屏幕上仍有这扇前台窗口。
    bool genericIcon{}; // 系统通用占位图不能作为通知区的应用标志。
    std::wstring appId; // 仅保存系统确认的包应用身份，不从窗口名称推断。
    GUID desktopId{};
    int desktopIndex{}; // 其他虚拟桌面的实际序号从 1 开始，当前桌面为 0。
    bool stageParked{}; // 由台前调度收起或在启动时接入，运行期间手动最小化仍留给程序坞。
    bool isSettings{};
    std::shared_ptr<HICON__> iconOwner;
    // 台前调度只在本次运行内维护分屏。边界按物理像素记录左、上、右、下。
    unsigned long long snapGroup{};
    std::array<int,4> snapBounds{};
    DWORD threadId{};
    // 只在最小化时提供。程序坞按原始比例预留缩略图的宽度。
    std::array<int,2> previewSize{};
    bool stageEligible{true};
    bool dialog{}; // #32770。程序坞仅排除资源管理器的系统对话框。
    WindowIdentity Identity() const {return {handle,processId,threadId};}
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
    // 按窗口读取任务栏图标。完成时只发刷新消息，界面上使用的旧图标保持有效。
    bool WatchIcons(HWND target,UINT message);
    bool EnsureCurrentDesktop(HWND ownWindow, const VirtualDesktopInfo& desktop);
    // 返回当前桌面。可选输出只收录已确认属于其他虚拟桌面的窗口，各快照持有其图标。
    std::vector<WindowItem> Snapshot(std::vector<WindowItem>* others=nullptr);
    bool Activate(HWND handle, bool toggle = false);
    // 仅由用户明确选中异桌面窗口时调用。成功表示系统已接受前台请求，切换可能异步完成。
    bool ActivateOther(const WindowItem& item);
    bool Recover(HWND handle);
    bool Minimize(HWND handle);
    bool IsFullScreen();
    bool IsDesktopForeground(HWND window=GetForegroundWindow());
    static HMONITOR DesktopPoint(POINT point);

private:
    struct Metadata {
        DWORD processId{},threadId{};
        std::wstring appName, exePath, appId, lastTitle;
        GUID desktopId{};
        std::shared_ptr<HICON__> icon;
        bool seen{},genericIcon{},awaitHosted{};
        bool wasActive{},wasMinimized{},customIcon{};
        std::array<int,2> lastSize{};
        ULONGLONG iconTicket{},lastIconCheck{};

        Metadata() = default;
        Metadata(const Metadata&) = delete;
        Metadata& operator=(const Metadata&) = delete;
    };

    struct VirtualDesktops;
    struct Enumeration;
    std::unique_ptr<VirtualDesktops> desktops_;
    std::unique_ptr<window_icon::Queue> icons_;
    ULONGLONG nextIconTicket_{};
    std::unordered_map<HWND, Metadata> cache_;
    std::optional<WindowIdentity> CurrentWindow(HWND handle) const;
};

} // namespace lume
