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
        RECT Proposal(const MONITORINFO&, RECT available, const RECT& previous, int dpi) const;
    };
    // 返回值表示主屏顶底栏是否就绪。各屏侧边占位独立，以 Side 的结果为准。
    bool Apply(HWND target, UINT message, int dpi, bool systemHidden,
               std::span<const SideRequest> sides={});
    void Restore();
    // 屏幕物理坐标。底部包含可复用的隐藏系统任务栏空间。
    RECT Top() const { return top_; }
    RECT Bottom() const { return bottom_; }
    RECT Side(HMONITOR screen) const;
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
    RECT top_{}, bottom_{};
    HWND target_{};
    UINT message_{};
    bool busy_{}, pending_{};

    static LRESULT CALLBACK Procedure(HWND, UINT, WPARAM, LPARAM);
    bool Register(Slot&, HMONITOR screen, const RECT& display);
    static void Unregister(Slot&);
    static void Release(Slot&);
    bool Position(Slot&, UINT edge, const RECT&);
    void ApplySide(const SideRequest&, HMONITOR primary, int dpi);
};

} // namespace lume
