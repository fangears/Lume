#include "FrameClock.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace lume {
namespace {

// 只在显示配置或目标屏幕变化时查询。分数刷新率不取整，以免长时间交互积累误差。
double refreshRate(HMONITOR screen) {
    MONITORINFOEXW monitor{};
    monitor.cbSize=sizeof(monitor);
    if (!GetMonitorInfoW(screen,&monitor)) return 60.;
    constexpr UINT flags=QDC_ONLY_ACTIVE_PATHS;
    for (int retry=0;retry<2;++retry) {
        UINT32 paths{},modes{};
        if (GetDisplayConfigBufferSizes(flags,&paths,&modes)!=ERROR_SUCCESS || !paths || !modes) break;
        std::vector<DISPLAYCONFIG_PATH_INFO> list(paths);
        std::vector<DISPLAYCONFIG_MODE_INFO> details(modes);
        const auto result=QueryDisplayConfig(flags,&paths,list.data(),&modes,details.data(),nullptr);
        if (result==ERROR_INSUFFICIENT_BUFFER) continue;
        if (result!=ERROR_SUCCESS) break;
        for (UINT32 i=0;i<paths;++i) {
            const auto& source=list[i].sourceInfo;
            const auto rate=list[i].targetInfo.refreshRate;
            if (!rate.Numerator || !rate.Denominator) continue;
            DISPLAYCONFIG_SOURCE_DEVICE_NAME device{};
            device.header={DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,sizeof(device),source.adapterId,source.id};
            if (DisplayConfigGetDeviceInfo(&device.header)==ERROR_SUCCESS &&
                lstrcmpiW(device.viewGdiDeviceName,monitor.szDevice)==0)
                return double(rate.Numerator)/rate.Denominator;
        }
        break;
    }
    DEVMODEW mode{};
    mode.dmSize=sizeof(mode);
    if (EnumDisplaySettingsW(monitor.szDevice,ENUM_CURRENT_SETTINGS,&mode) && mode.dmDisplayFrequency>1)
        return double(mode.dmDisplayFrequency);
    return 60.;
}

} // namespace

FrameClock::~FrameClock() {
    if (timer_) CloseHandle(timer_);
}

void FrameClock::Refresh(HMONITOR screen) {
    if (!screen) screen=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
    // 桌面边界变化和跨屏动效都可能频繁切换目标屏。只在显示配置失效后重新查询。
    auto [it,first]=rates_.try_emplace(screen);
    if (first) {
        ++displayReads_;
        it->second=std::clamp(refreshRate(screen),48.,144.);
    }
    const auto rate=it->second;
    hz_=static_cast<int>(std::lround(rate));
    interval_=std::chrono::nanoseconds(std::llround(1e9/rate));
}

void FrameClock::Request() {
    if (pending_) return;
    if (!initialized_) {
        initialized_=true;
        constexpr DWORD rights=TIMER_MODIFY_STATE|SYNCHRONIZE;
        timer_=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,rights);
        if (!timer_) timer_=CreateWaitableTimerExW(nullptr,nullptr,0,rights);
    }
    const auto now=Clock::now();
    // 轻微超时立即按当前时间继续，不把一次 17 毫秒的提交放大到 33 毫秒。
    // 丢失的历史帧不补发。渲染与下次唤醒均以单调时钟为准。
    due_=due_==Clock::time_point{} ? now+interval_ : Deadline(due_,delivered_,now,interval_);
    pending_=true;
    armed_=false;
}

bool FrameClock::Emit(MSG& msg) {
    delivered_=Clock::now();
    pending_=false;
    afterPulse_=true;
    msg={};
    msg.message=Pulse;
    return true;
}

bool FrameClock::Next(MSG& msg) {
    using namespace std::chrono;
    if (!pending_) due_={};
    for (;;) {
        // 到期帧不排在连续输入之后。每次出帧后，至少让出一次取普通消息的机会。
        const bool ready=pending_ && !afterPulse_ && Clock::now()>=due_;
        const UINT filter=ready?WM_QUIT:0;
        if (PeekMessageW(&msg,nullptr,filter,filter,PM_REMOVE)) {
            afterPulse_=false;
            if (msg.message!=WM_QUIT) return true;
            pending_=false;
            return false;
        }
        if (ready) return Emit(msg);

        // PeekMessage 也可同步派发消息，过程中可能刚刚启动了动画。
        DWORD timeout=INFINITE;
        if (pending_) {
            const auto left=duration_cast<nanoseconds>(due_-Clock::now());
            if (left.count()<=0) return Emit(msg);
            if (timer_ && !armed_) {
                LARGE_INTEGER delay{};
                delay.QuadPart=-((left.count()+99)/100);
                armed_=SetWaitableTimer(timer_,&delay,0,nullptr,nullptr,FALSE)!=FALSE;
                if (!armed_) { CloseHandle(timer_); timer_=nullptr; }
            }
            if (!timer_) timeout=static_cast<DWORD>(ceil<milliseconds>(left).count());
        }
        const DWORD count=pending_ && timer_ ? 1 : 0;
        const DWORD status=MsgWaitForMultipleObjectsEx(count,count?&timer_:nullptr,timeout,
                                                       QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if (count && status==WAIT_OBJECT_0) return Emit(msg);
        if (status!=WAIT_FAILED) continue;
        if (count) {
            CloseHandle(timer_);
            timer_=nullptr;
        } else if (pending_) {
            // 连消息等待也不可用时只休眠到本帧截止时间，不空转。
            Sleep(timeout);
            return Emit(msg);
        } else return GetMessageW(&msg,nullptr,0,0)>0;
    }
}

} // namespace lume
