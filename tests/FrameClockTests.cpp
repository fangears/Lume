#include "src/FrameClock.h"

#include <cstdio>
#include <cstdlib>
#include <source_location>

namespace {
void CheckClock(bool condition,std::source_location where=std::source_location::current()) {
    if (condition) return;
    std::fprintf(stderr,"帧时钟测试失败，第 %u 行。\n",where.line());
    std::abort();
}
} // namespace

void TestFrameClock() {
    using lume::FrameClock;
    using namespace std::chrono_literals;
    constexpr auto start=std::chrono::steady_clock::time_point{};
    static_assert(FrameClock::Deadline(start,start+1ms,start+3ms,15ms)==start+15ms);
    static_assert(FrameClock::Deadline(start,start,start+16ms,15ms)==start+16ms);
    static_assert(FrameClock::Deadline(start,start+14ms,start+16ms,15ms)==start+26ms);
    static_assert(FrameClock::Deadline(start,start+83ms,start+85ms,15ms)==start+95ms);
    static_assert(FrameClock::Deadline(start,start,start+96ms,15ms)==start+96ms);
    static_assert(FrameClock::Pulse==WM_APP+50);
    constexpr UINT event=WM_APP+51;
    MSG msg{};
    PeekMessageW(&msg,nullptr,0,0,PM_NOREMOVE);
    FrameClock clock;
    clock.Refresh();
    CheckClock(!clock.Pending() && clock.Hz()>=48 && clock.Hz()<=144);
    const auto primary=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
    for (int i=0;i<64;++i) clock.Refresh(i%2?primary:nullptr);
    CheckClock(clock.DisplayReads()==1);
    clock.InvalidateDisplays();
    clock.Refresh(primary);
    CheckClock(clock.DisplayReads()==2);
    auto post=[](WPARAM value) {
        CheckClock(PostThreadMessageW(GetCurrentThreadId(),event,value,79)!=FALSE);
    };
    auto next=[&] {
        while (clock.Next(msg)) {
            if (msg.message==event || msg.message==FrameClock::Pulse) return true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return false;
    };
    auto pulse=[&] {
        CheckClock(next() && msg.message==FrameClock::Pulse && !msg.hwnd && !msg.wParam && !msg.lParam);
        CheckClock(!clock.Pending());
    };
    post(1);
    CheckClock(next() && msg.message==event && msg.wParam==1 && msg.lParam==79);
    clock.Request();
    CheckClock(clock.Pending());
    post(2);
    // 模拟单次耗时绘制。连续输入重复请求时不能推迟已到期帧。
    Sleep(32);
    for (int i=0;i<64;++i) clock.Request();
    pulse();
    // 即使下帧也已到期，仍会先让上一次延后的普通消息出队。
    clock.Request();
    Sleep(32);
    CheckClock(next() && msg.message==event && msg.wParam==2 && clock.Pending());
    pulse();

    for (int i=0;i<4;++i) {
        clock.Request();
        clock.Request();
        pulse();
    }
    CheckClock(!PeekMessageW(&msg,nullptr,FrameClock::Pulse,FrameClock::Pulse,PM_NOREMOVE));
    post(3);
    CheckClock(next() && msg.message==event && msg.wParam==3 && !clock.Pending());
    for (int code:{17,23}) {
        if (code==23) clock.Request();
        PostQuitMessage(code);
        CheckClock(!next() && msg.message==WM_QUIT && msg.wParam==static_cast<WPARAM>(code));
        CheckClock(!clock.Pending());
    }
}
