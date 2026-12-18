#pragma once
#include <windows.h>
#include <atomic>

namespace lume {
// 共享的只读系统设置订阅。连续模式用于桌面变更，单次模式在读取托盘前续订，
// 一批图标更新只投递一次通知。无轮询，也不为每个模块创建常驻线程。
class SettingsWatch {
public:
    SettingsWatch()=default;
    SettingsWatch(const SettingsWatch&)=delete;
    SettingsWatch& operator=(const SettingsWatch&)=delete;
    ~SettingsWatch() {
        if (wait_) UnregisterWaitEx(wait_,INVALID_HANDLE_VALUE);
        if (key_) RegCloseKey(key_);
        if (signal_) CloseHandle(signal_);
    }

    bool Start(const wchar_t* path,HWND target,UINT message,bool continuous=true) {
        DWORD pid{};
        if (key_ || !path || !*path || !message || !GetWindowThreadProcessId(target,&pid) ||
            pid!=GetCurrentProcessId()) return false;
        target_=target;
        message_=message;
        continuous_=continuous;
        if (RegOpenKeyExW(HKEY_CURRENT_USER,path,0,KEY_NOTIFY,&key_)!=ERROR_SUCCESS) return false;
        signal_=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        return signal_ && Arm() && RegisterWaitForSingleObject(
            &wait_,signal_,Changed,this,INFINITE,WT_EXECUTEDEFAULT);
    }

    bool Alive() const { return key_ && wait_ && !dead_.load(); }

    bool Arm() {
        if (!signal_ || dead_.load()) return false;
        if (armed_.exchange(true)) return true;
        constexpr DWORD flags=REG_NOTIFY_CHANGE_LAST_SET|REG_NOTIFY_CHANGE_NAME|REG_NOTIFY_THREAD_AGNOSTIC;
        const auto status=RegNotifyChangeKeyValue(key_,TRUE,flags,signal_,TRUE);
        if (status==ERROR_SUCCESS) return true;
        armed_=false;
        if (status==ERROR_KEY_DELETED) dead_=true;
        return false;
    }

private:
    HKEY key_{};
    HANDLE signal_{},wait_{};
    HWND target_{};
    UINT message_{};
    bool continuous_{};
    std::atomic_bool armed_{},dead_{};

    static void CALLBACK Changed(void* context,BOOLEAN) {
        auto& watch=*static_cast<SettingsWatch*>(context);
        watch.armed_=false;
        if (watch.continuous_) watch.Arm();
        if (!PostMessageW(watch.target_,watch.message_,0,0) && !watch.continuous_) watch.Arm();
    }
};
} // namespace lume
