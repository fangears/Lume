#pragma once

#include <windows.h>
#include <algorithm>
#include <chrono>
#include <map>

namespace lume {

// 由同一个界面线程调用。每次 Request 只产生一帧，Pulse 不进系统消息队列。
class FrameClock {
    using Clock=std::chrono::steady_clock;
public:
    static constexpr UINT Pulse=WM_APP+50;
    // 允许轻微的唤醒误差，但不能因一次晚唤醒而紧挨着再画一帧。
    static constexpr auto Deadline(Clock::time_point planned,Clock::time_point delivered,
                                   Clock::time_point now,Clock::duration period) {
        return std::max({planned+period,delivered+period-period/5,now});
    }

    FrameClock()=default;
    ~FrameClock();
    FrameClock(const FrameClock&)=delete;
    FrameClock& operator=(const FrameClock&)=delete;

    void Refresh(HMONITOR screen=nullptr);
    void InvalidateDisplays() { rates_.clear(); }
    unsigned DisplayReads() const { return displayReads_; }
    void Request();
    bool Pending() const { return pending_; }
    int Hz() const { return hz_; }
    bool Next(MSG& msg);

private:
    Clock::time_point due_{},delivered_{};
    std::chrono::nanoseconds interval_{16666667};
    HANDLE timer_{};
    int hz_{60};
    std::map<HMONITOR,double> rates_;
    unsigned displayReads_{};
    bool initialized_{},pending_{},armed_{},afterPulse_{};

    bool Emit(MSG& msg);
};

} // namespace lume
