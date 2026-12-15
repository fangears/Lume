#pragma once
#include "BarSpace.h"
#include <cstdint>
#include <string>
#include <vector>

namespace lume {

// 将系统给出的显示器接口名称压缩成配置键。显示器序号仅用于本次菜单。
struct StageDisplay {
    HMONITOR screen{};
    std::uint64_t key{};
    std::wstring label;
    static StageDisplay Describe(HMONITOR screen,int index);
};

// 最大化由外壳工作区处理。这里只跟踪主动越过工作区的单屏无边框全屏。
class StageSpace final {
public:
    static constexpr int width=186; // 预览列 180 加上与窗口之间的 6 个逻辑像素
    static RECT Frame(RECT screen,RECT reserved,RECT bounds,RECT visible);
    enum class Result { Native, Pending, Fitted, Rejected };
    Result Fit(HWND window,DWORD pid,HMONITOR screen,RECT reserved,bool fullscreen);
    UINT RecheckDelay(HWND window) const;
    void Forget(HWND window);
    void Reconcile(const BarSpace& bars);
    void Restore();
    unsigned Changes() const {return changes_;}
    unsigned Rejections() const {return rejections_;}
    size_t Count() const {return managed_.size();}
    ~StageSpace() { Restore(); }
private:
    struct Record {
        HWND window{};
        DWORD pid{},thread{};
        HMONITOR screen{};
        RECT monitor{},reserved{},original{},fitted{};
        LONG_PTR style{};
        ULONGLONG sent{};
        Result result{Result::Pending};
        bool Matches() const;
        void Release() const;
    };
    std::vector<Record> managed_;
    unsigned changes_{},rejections_{};
};
} // namespace lume
