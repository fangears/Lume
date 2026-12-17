#pragma once
#include <windows.h>
#include <span>
#include <vector>

namespace lume {

// 主屏预留菜单栏和程序坞，每块屏幕独立选择预览列所在的边缘。
class BarSpace {
public:
    BarSpace() = default;
    ~BarSpace();
    BarSpace(const BarSpace&) = delete;
    BarSpace& operator=(const BarSpace&) = delete;

    struct SideRequest {
        HMONITOR screen{};
        int width{}; // 逻辑像素，零或从请求列表中删除即释放。
        HWND anchor{}; // 由外壳服务提供的、已接管的本屏任务栏。
        bool right{};
        bool operator==(const SideRequest&) const=default;
        RECT Proposal(const MONITORINFO&, RECT available, const RECT& previous, int dpi) const;
    };
    enum class Update { Request, Notification };
    // 返回值表示主屏顶底栏是否就绪。各屏侧边占位独立，以 Side 的结果为准。
    bool Apply(HWND target, UINT message, int dpi, bool systemHidden,
               std::span<const SideRequest> sides={},bool showMenu=true,bool showDock=true,
               Update update=Update::Request);
    // 在工作区变化后复核已有窗口。启动后可额外核对一次慢应用迟到的尺寸还原。
    bool Settle(bool verifyWindows=false);
    // 仅由有限次的启动计时器调用。普通工作区通知不重新开启已失败的申请。
    bool SettleStartupSides();
    bool Failed() const {return failed_;}
    // 返回仍贴合旧工作区的最大化窗口所需外框。空矩形表示已适配或不应接管。
    static RECT MaximizedFrame(RECT before,RECT after,RECT bounds,RECT visible,int dpi,bool zoomed);
    void Restore();
    // 屏幕物理坐标。底部包含可复用的隐藏系统任务栏空间。
    RECT Top() const { return top_; }
    RECT Bottom() const { return bottom_; }
    RECT Side(HMONITOR screen) const;
    // 同时核对本次申请和系统实际工作区。申请应答本身不代表已生效。
    bool SideReady(HMONITOR screen) const;
    bool SideUnavailable(HMONITOR screen) const;
    bool Right(HMONITOR screen) const;

private:
    struct Slot {
        HWND window{};
        HWND anchor{};
        HMONITOR screen{};
        RECT display{}, requested{}, accepted{};
        bool registered{},right{};
    };
    Slot menu_, dock_;
    std::vector<Slot> sides_;
    // 保留未成功登记的请求，外壳刚重建时仍有机会补做。只由现有确认流程驱动。
    struct SideCheck {
        SideRequest request;
        ULONGLONG retryAt{};
        unsigned retries{};
        bool unavailable{};
    };
    std::vector<SideCheck> sideChecks_;
    RECT top_{}, bottom_{};
    HWND target_{};
    UINT message_{};
    bool busy_{}, pending_{}, failed_{};

    struct Change {
        HMONITOR screen{};
        RECT display{},before{},after{};
        int dpi{};
        ULONGLONG started{};
        bool scanned{};
    } change_;
    struct Adjusted {
        HWND window{};
        DWORD pid{},thread{};
        RECT original{},previous{},target{};
        bool zoomed{},waiting{},optional{};
        bool Current(HMONITOR screen,RECT& bounds) const;
    };
    std::vector<Adjusted> adjusted_;
    std::vector<Adjusted> startupWindows_;
    bool initialScan_{true},verifyPending_{};

    static LRESULT CALLBACK Procedure(HWND, UINT, WPARAM, LPARAM);
    bool Register(Slot&, HMONITOR screen, const RECT& display);
    static void Unregister(Slot&);
    static void Release(Slot&);
    bool Position(Slot&, UINT edge, const RECT&);
    bool ApplyBand(Slot&,UINT edge,HMONITOR primary,const MONITORINFO&,int dpi,bool systemHidden,RECT& bounds);
    void ApplySide(const SideRequest&, HMONITOR primary, int dpi);
    bool CheckSides();
    void FitMaximized(HWND,bool reviewing=false);
    void RestoreMaximized();
};

} // namespace lume
