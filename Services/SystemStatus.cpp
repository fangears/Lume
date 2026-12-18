#include "SystemStatus.h"
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wrl.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <utility>
#include <vector>

namespace lume {
namespace {
using namespace winrt::Windows::Devices::Radios;
using namespace winrt::Windows::Networking::Connectivity;
using Microsoft::WRL::ComPtr;
enum Change : unsigned { Network=1, Radios=2, Volume=4, Devices=8, All=Network|Radios|Volume|Devices };

void readNetwork(SystemStatus& status) {
    status.bars=-1;
    status.network=Connection::Unknown;
    try {
        const auto profile=NetworkInformation::GetInternetConnectionProfile();
        if (!profile) {status.network=Connection::Offline;return;}
        const auto level=profile.GetNetworkConnectivityLevel();
        if (level!=NetworkConnectivityLevel::InternetAccess) {
            status.network=level==NetworkConnectivityLevel::None?Connection::Offline:Connection::Local;
        } else if (profile.IsWlanConnectionProfile()) {
            status.network=Connection::Wireless;
            if (const auto bars=profile.GetSignalBars()) status.bars=std::min<int>(5,bars.Value());
        } else {
            status.network=Connection::Online;
            const auto adapter=profile.NetworkAdapter();
            if (adapter && adapter.IanaInterfaceType()==6) status.network=Connection::Ethernet;
        }
    } catch (const winrt::hresult_error&) {}
}

struct Signals {
    std::mutex mutex;
    std::condition_variable ready;
    unsigned changes{All};
    bool stopped{};
    void Wake(unsigned flags) {
        std::lock_guard lock(mutex);
        if (stopped) return;
        changes|=flags;
        ready.notify_one();
    }
};

// 系统回调只唤醒后台读取，不在音频线程中调用系统接口或访问界面。
struct AudioEvents final:Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                                     IMMNotificationClient,IAudioEndpointVolumeCallback> {
    std::weak_ptr<Signals> signals;
    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA) override {
        if (auto s=signals.lock()) s->Wake(Volume);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow,ERole role,LPCWSTR) override {
        if (flow==eRender && role==eMultimedia)
            if (auto s=signals.lock()) s->Wake(Devices|Volume);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR,DWORD) override {
        if (auto s=signals.lock()) s->Wake(Devices|Volume);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override {
        if (auto s=signals.lock()) s->Wake(Devices|Volume);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override {
        if (auto s=signals.lock()) s->Wake(Devices|Volume);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR,const PROPERTYKEY) override {return S_OK;}
};

struct Audio {
    ComPtr<AudioEvents> listener=Microsoft::WRL::Make<AudioEvents>();
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IAudioEndpointVolume> endpoint;
    explicit Audio(const std::shared_ptr<Signals>& signal) {
        if (listener) listener->signals=signal;
    }
    ~Audio() {
        if (listener && endpoint) endpoint->UnregisterControlChangeNotify(listener.Get());
        if (listener && devices) devices->UnregisterEndpointNotificationCallback(listener.Get());
    }
    void Connect(bool reconnect) {
        if (listener && endpoint) endpoint->UnregisterControlChangeNotify(listener.Get());
        endpoint.Reset();
        if (reconnect && devices) {
            if (listener) devices->UnregisterEndpointNotificationCallback(listener.Get());
            devices.Reset();
        }
        if (!devices && SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,
                                                   IID_PPV_ARGS(&devices))) && listener)
            devices->RegisterEndpointNotificationCallback(listener.Get());
        ComPtr<IMMDevice> device;
        if (devices && SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender,eMultimedia,&device)) &&
            SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume),CLSCTX_ALL,nullptr,
                                       reinterpret_cast<void**>(endpoint.GetAddressOf()))) && listener)
            endpoint->RegisterControlChangeNotify(listener.Get());
    }
    bool Read(SystemStatus& status) const {
        float value{};
        BOOL mute{};
        const bool ok=endpoint && SUCCEEDED(endpoint->GetMasterVolumeLevelScalar(&value)) &&
                      SUCCEEDED(endpoint->GetMute(&mute));
        status.volume=ok?std::clamp<int>(std::lround(value*100),0,100):-1;
        status.muted=ok && mute;
        return ok;
    }
};

struct RadioList {
    bool known{};
    ULONGLONG lastFail{};
    std::vector<Radio> devices;
    std::vector<Radio::StateChanged_revoker> subscriptions;
    void Clear() {
        subscriptions.clear();
        devices.clear();
        known=false;
    }
    void Load(const std::weak_ptr<Signals>& signal) {
        const auto now=GetTickCount64();
        if (!known && lastFail && now-lastFail<60000) return;
        Clear();
        try {
            auto operation=Radio::GetRadiosAsync();
            if (operation.wait_for(std::chrono::seconds(2))!=winrt::Windows::Foundation::AsyncStatus::Completed) {
                operation.Cancel();
                lastFail=GetTickCount64();
                return;
            }
            const auto all=operation.GetResults();
            for (const auto& radio:all) {
                if (radio.Kind()!=RadioKind::Bluetooth) continue;
                devices.push_back(radio);
                try {
                    subscriptions.push_back(radio.StateChanged(winrt::auto_revoke,[signal](auto&&,auto&&) {
                        if (auto s=signal.lock()) s->Wake(Radios);
                    }));
                } catch (const winrt::hresult_error&) {} // 仍可在时钟更新时读取开关状态。
            }
            known=true;
            lastFail=0;
        } catch (const winrt::hresult_error&) {
            lastFail=GetTickCount64();
        }
    }
    Bluetooth Read() {
        if (!known) return Bluetooth::Unknown;
        bool hasOff=false,hasUnknown=false;
        try {
            for (const auto& device:devices) {
                const auto state=device.State();
                if (state==RadioState::On) return Bluetooth::On;
                if (state==RadioState::Unknown) hasUnknown=true;
                else hasOff=true;
            }
        } catch (const winrt::hresult_error&) {Clear();return Bluetooth::Unknown;}
        if (hasOff) return Bluetooth::Off;
        if (hasUnknown) return Bluetooth::Unknown;
        return Bluetooth::Missing;
    }
};
} // namespace

struct StatusService::Worker:Signals {
    HWND host{};
    UINT message{};
    SystemStatus snapshot;
    bool first{true};
    void Publish(const SystemStatus& next) {
        std::lock_guard lock(mutex);
        if (stopped || (!first && next==snapshot)) return;
        snapshot=next;
        first=false;
        PostMessageW(host,message,0,0);
    }
    void Watch(const std::shared_ptr<Signals>& self) {
        SystemStatus next;
        const std::weak_ptr<Signals> signal=self;
        NetworkInformation::NetworkStatusChanged_revoker subscription;
        try {
            subscription=NetworkInformation::NetworkStatusChanged(winrt::auto_revoke,[signal](auto&&) {
                if (auto s=signal.lock()) s->Wake(Network);
            });
        } catch (const winrt::hresult_error&) {}
        Audio audio(self);
        RadioList radios;
        for (;;) {
            std::unique_lock lock(mutex);
            ready.wait(lock,[&]{return stopped || changes;});
            if (stopped) return;
            const auto flags=std::exchange(changes,0);
            lock.unlock();
            if (flags&Network) readNetwork(next);
            // 音频服务重启或设备拔出后，旧端点可能失效；读取失败时立即重连并复读一次。
            if ((flags&Devices) || ((flags&Volume) && next.volume<0)) audio.Connect(next.volume<0);
            if (flags&Volume) {
                if (!audio.Read(next) && audio.devices) {
                    audio.Connect(true);
                    audio.Read(next);
                }
            }
            if (flags&Radios) {
                // 无线设备枚举可能较慢。音量和网络先显示，不阻塞其他按钮。
                if ((flags&Devices) || !radios.known) {
                    Publish(next);
                    radios.Load(signal);
                }
                next.bluetooth=radios.Read();
                if (!radios.known && !radios.lastFail) {
                    radios.Load(signal);
                    next.bluetooth=radios.Read();
                }
            }
            Publish(next);
        }
    }
    static void Run(std::shared_ptr<Worker> owner) noexcept {
        // 保持进程级 MTA 存活，避免独立工作线程退出时反复拆建 MTA 触发
        // Windows.Networking.Connectivity / WinRT 回调或工厂缓存竞争崩溃。
        static std::once_flag mtaOnce;
        std::call_once(mtaOnce,[] {
            CO_MTA_USAGE_COOKIE cookie{};
            CoIncrementMTAUsage(&cookie);
        });
        const auto hr=RoInitialize(RO_INIT_MULTITHREADED);
        if (FAILED(hr) && hr!=RPC_E_CHANGED_MODE) return;
        try {owner->Watch(owner);} catch (...) {}
        if (SUCCEEDED(hr)) RoUninitialize();
    }
};

StatusService::~StatusService() {Stop();}
bool StatusService::Start(HWND host,UINT message) {
    DWORD process{};
    if (message<WM_APP || message>0xffff || !GetWindowThreadProcessId(host,&process) ||
        process!=GetCurrentProcessId()) return false;
    if (worker_ && worker_->host==host && worker_->message==message) return true;
    Stop();
    auto next=std::make_shared<Worker>();
    next->host=host;
    next->message=message;
    try {
        thread_=std::thread(Worker::Run,next);
    } catch (...) {
        return false;
    }
    worker_=std::move(next);
    return true;
}
void StatusService::Stop() {
    if (auto old=std::move(worker_)) {
        std::lock_guard lock(old->mutex);
        old->stopped=true;
        old->ready.notify_one();
    }
    if (thread_.joinable()) thread_.join();
}
void StatusService::Refresh(bool devices) {
    if (worker_) worker_->Wake(devices?All:Network|Radios|Volume);
}
SystemStatus StatusService::Snapshot() const {
    if (!worker_) return {};
    std::lock_guard lock(worker_->mutex);
    return worker_->snapshot;
}
} // namespace lume
