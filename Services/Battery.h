#pragma once
#include <windows.h>

namespace lume {

struct BatteryState {
    int percent{-1};
    bool plugged{},charging{},saver{};
    bool operator==(const BatteryState&) const=default;
    bool Visible() const { return percent>=0 && percent<=100; }

    static BatteryState From(const SYSTEM_POWER_STATUS& status) {
        // 255 是未知标志，不表示同时处于所有状态。0% 是有效读数。
        const int flags=status.BatteryFlag==BATTERY_FLAG_UNKNOWN?0:status.BatteryFlag;
        if ((flags&BATTERY_FLAG_NO_BATTERY) || status.BatteryLifePercent>100) return {};
        const bool charging=(flags&BATTERY_FLAG_CHARGING) && status.ACLineStatus!=AC_LINE_OFFLINE &&
                            status.BatteryLifePercent<100;
        return {status.BatteryLifePercent,status.ACLineStatus==AC_LINE_ONLINE || charging,charging,
                status.SystemStatusFlag==1};
    }
    static BatteryState Read() {
        SYSTEM_POWER_STATUS status{};
        return GetSystemPowerStatus(&status)?From(status):BatteryState{};
    }
};

} // namespace lume
