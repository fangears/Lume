#pragma once

#include <windows.h>
#include <memory>

namespace lume {

class TouchpadGesture {
public:
    enum class Event : WPARAM { Changed, Spread, Pinch };
    // 可监听表示报告格式兼容。实际能否同时上报四指取决于设备。
    enum class Status { Off, NoDevice, Unsupported, Ready, Error };

    TouchpadGesture() noexcept;
    ~TouchpadGesture();
    TouchpadGesture(const TouchpadGesture&)=delete;
    TouchpadGesture& operator=(const TouchpadGesture&)=delete;

    // 在目标窗口所属线程启停。暂无设备时保持注册，接入或移除后通知状态变化。
    // 通知的第一个参数是事件，第二个参数用于校验当前会话。
    bool Start(HWND target,UINT message) noexcept;
    void Stop() noexcept;
    Status State() const noexcept;
    bool Current(LPARAM token) const noexcept;

private:
    struct Listener;
    std::unique_ptr<Listener> listener_;
    Status state_{Status::Off};
};

} // namespace lume
