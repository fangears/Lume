#pragma once
#include "TrayRegistration.h"

#include <windows.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lume {
class SettingsWatch;
enum class TrayGesture : unsigned { Click, DoubleClick, Context };

struct TrayItem {
    std::uint64_t id{};
    std::wstring tooltip;
    HICON icon{}; // 由快照共享持有，调用方不释放；系统未提供时为空。
    bool canInvoke{}; // 仅表示存在可调用的系统按钮。
    bool overflow{};  // 系统折叠区的项目也包含在快照中。
    std::wstring exePath; // 仅返回已核实的本机应用路径。
    bool canDoubleClick{},canContext{};
    bool operator==(const TrayItem&) const = default;
    bool IsCallback(HWND handle) const { return handle && registration_.window==handle; }
    bool CanRequest(TrayGesture gesture) const {
        return Supports(gesture) || (registration_.Available() && gesture<=TrayGesture::Context);
    }
    bool Supports(TrayGesture gesture) const {
        switch (gesture) {
            case TrayGesture::Click: return canInvoke;
            case TrayGesture::DoubleClick: return canDoubleClick;
            case TrayGesture::Context: return canContext;
        }
        return false;
    }
    bool SameTarget(const TrayItem& live,TrayGesture gesture=TrayGesture::Click) const {
        return id && id==live.id && source_==live.source_ && CanRequest(gesture) && live.CanRequest(gesture) && !tooltip.empty() &&
               tooltip==live.tooltip && overflow==live.overflow && exePath==live.exePath &&
               registration_==live.registration_;
    }
private:
    std::shared_ptr<void> owner_;
    std::uint64_t source_{},stamp_{};
    TrayRegistration registration_{};
    friend struct TrayIcons;
    friend class BluetoothMenu;
    friend class TrayService;
};

// 系统蓝牙菜单会沿用原生任务栏的位置。只在一次明确的图标操作之后校正它的位置。
class BluetoothMenu {
public:
    void Arm(const TrayItem& item,RECT icon,int dpi);
    void Cancel() { shell_=0; }
    bool Shown(HWND popup,DWORD time);
    static RECT Placement(RECT icon,RECT menu,RECT monitor,int dpi);
private:
    RECT icon_{};
    int dpi_{};
    DWORD shell_{},started_{};
};

class TrayService {
public:
    TrayService();
    TrayService(const TrayService&) = delete;
    TrayService& operator=(const TrayService&) = delete;
    ~TrayService();
    // 仅向本进程窗口发送消息。首次和内容更新时参数为 0，操作失效时为 1。
    // invalidated 为可选的合并通知。调用方收到后稍候再调用 Refresh。
    bool Start(HWND target,UINT changed,UINT invalidated=0);
    void Refresh();
    std::vector<TrayItem> Snapshot() const;
    // 仅供显式点击使用，返回值表示请求已受理。失败通知的第二个参数为原手势。
    bool Invoke(std::uint64_t id,TrayGesture gesture=TrayGesture::Click,POINT screen={});
    bool Invoke(const TrayItem& pressed,TrayGesture gesture,POINT screen);
    bool CanExpand() const;
    bool CanQuickSettings() const;
    // 只收起发起请求时已确认的系统面板，不能当作任意托盘手势调用。
    bool CloseQuickSettings(HWND expected);
    bool Expand();
    void Stop();
private:
    struct Worker;
    std::shared_ptr<Worker> worker_;
    std::unique_ptr<SettingsWatch> changes_;
};

} // namespace lume
