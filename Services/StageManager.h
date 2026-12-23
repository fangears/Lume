#pragma once

#include "WindowService.h"
#include <string_view>

namespace lume {

// 快照与实际调度共用窗口类型规则。主窗口暂时被模态框禁用时仍保留台前身份。
// 仅托盘明确唤起的主窗口允许置顶，普通快照和被收起的窗口都不享有该例外。
inline const char* StageExclusion(LONG_PTR style,LONG_PTR extra,bool owned,std::wstring_view name,
                                  bool allowTopmostLead=false) {
    if (!(style & WS_MINIMIZEBOX)) return "no_minimizebox";
    if (style & WS_CHILD) return "child_or_disabled";
    if (extra & WS_EX_TRANSPARENT) return "transparent_overlay";
    if (extra & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_DLGMODALFRAME)) return "tool_or_nonactive";
    if ((extra & WS_EX_TOPMOST) && (!allowTopmostLead || !(style & (WS_THICKFRAME | WS_CAPTION)))) return "topmost";
    if (owned) return "owned_window";
    // 无标题栏且无缩放边框的纯弹出条（如录屏工具栏、轻浮窗）未声明应用窗时不参与台前调度。
    if ((style & WS_POPUP) && !(style & (WS_CAPTION | WS_THICKFRAME)) && !(extra & WS_EX_APPWINDOW))
        return "popup_floating";
    if (name.empty() || name==L"#32770") return "dialog";
    return nullptr;
}

bool SameApp(const WindowItem& a, const WindowItem& b);
// 程序坞按应用归类。侧栏只有系统分屏共用卡片，标题、程序路径和枚举顺序都不是窗口身份。
inline bool SameStageCard(const WindowItem& a,const WindowItem& b) {
    if (a.monitor!=b.monitor || a.desktopId!=b.desktopId) return false;
    if (a.snapGroup || b.snapGroup) return a.snapGroup==b.snapGroup;
    return a.handle && a.Identity()==b.Identity();
}

// 每个桌面单独保存本次收起的普通窗口。仅记录身份，绝不复制应用内容。
enum class DesktopAction { Show, Restore, RestoreAll, Zones };
class DesktopReveal {
public:
    DesktopAction Next(std::span<const WindowItem> current, const GUID& desktop, bool stage);
    bool Run(DesktopAction action, std::span<const WindowItem> current, const GUID& desktop);
    bool Toggle(std::span<const WindowItem> current,const GUID& desktop);
    bool Holds(const WindowItem& item,const GUID& desktop) const;
    void Restore();
    ~DesktopReveal();
private:
    struct Entry {
        HWND handle{};
        DWORD pid{}, thread{};
        GUID desktop{};
        ULONGLONG sent{};
    };
    std::vector<Entry> held_;
};

// 只在用户开启功能后运行。界面在焦点或组合变化时提供当前桌面的窗口快照。
class StageManager {
public:
    // 区分空白桌面、提交请求和系统确认。只在请求尚未完成时短暂保存窗口身份。
    struct DesktopResults {
        unsigned empty{},skipped{},submitted{},confirmed{},superseded{},unconfirmed{};
        bool Pending() const {return !waiting.empty();}
        void Observe(ULONGLONG timeoutMs=350);
    private:
        struct Ticket { HWND hwnd; DWORD pid,thread; ULONGLONG sent; };
        std::vector<Ticket> waiting;
        friend class StageManager;
    };
    StageManager();
    ~StageManager();
    void SetEnabled(bool enabled);
    // 首次接管保留每屏前台，已最小化的普通窗口优先由侧栏展示，退出时不自动展开。
    bool Prepare(std::span<WindowItem> items,const GUID& desktop,HWND foreground,DesktopResults& results);
    bool Enabled() const;
    // 托盘操作可能先显示临时窗口，再异步激活主窗口。只记住操作前各屏的前台。
    void BeginTraySwitch(std::span<const WindowItem> current,const GUID& desktop);
    void EndTraySwitch();
    UINT SnapDelay() const;
    using ReadFocus = HWND (WINAPI*)();
    using DecisionLogger = void (*)(const char* event, const char* reason);
    static void SetDecisionLogger(DecisionLogger logger);
    void Focus(const std::vector<WindowItem>& current, HWND target, const GUID& desktop,
               ReadFocus foreground=GetForegroundWindow);
    // 仅由已经确认的桌面空白点击触发。前台改变后立即停止，返回是否提交了收起请求。
    bool ParkDesktop(std::span<const WindowItem> current, HMONITOR monitor, const GUID& desktop,
                     HWND desktopWindow, ReadFocus foreground=GetForegroundWindow,DesktopResults* results=nullptr);
    bool ShowDesktop(std::span<const WindowItem> items,const GUID& desktop,DesktopResults& results);
    void Join(const WindowItem& lead, const WindowItem& other, const GUID& desktop);
    void Separate(const WindowItem& item, const GUID& desktop);
    size_t ManualGroup(const WindowItem& item,const GUID& desktop) const;
    bool Together(const WindowItem& a, const WindowItem& b, const GUID& desktop) const;
    bool CancelPendingMinimize(const WindowItem& item,const GUID& desktop);
    // 主窗口的还原由窗口服务发起，和分屏其他成员一样允许后续选择撤销。
    void RestoreSubmitted(const WindowItem& item,const GUID& desktop);
    void MarkParked(std::span<WindowItem> items,const GUID& desktop);
    void Select(const WindowItem& target,std::span<const WindowItem> items,const GUID& desktop);
    bool JustParked(const WindowItem& item, const GUID& desktop) const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace lume
