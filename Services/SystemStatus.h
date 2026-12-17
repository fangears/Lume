#pragma once
#include <windows.h>
#include <memory>

namespace lume {

enum class Connection { Unknown, Offline, Local, Wireless, Ethernet, Online };
enum class Bluetooth { Unknown, Missing, Off, On };

struct SystemStatus {
    Connection network{};
    int bars{-1}; // 无线信号 0 至 5 格，-1 表示系统未提供读数。
    Bluetooth bluetooth{};
    int volume{-1};
    bool muted{};
    bool operator==(const SystemStatus&) const=default;
};

// 仅底部系统区可见时订阅设备状态。读取系统已有的连接信息，不发起网络探测。
class StatusService {
public:
    StatusService()=default;
    ~StatusService();
    StatusService(const StatusService&)=delete;
    StatusService& operator=(const StatusService&)=delete;
    bool Start(HWND host,UINT message);
    void Stop();
    void Refresh(bool devices=false);
    SystemStatus Snapshot() const;
private:
    struct Worker;
    std::shared_ptr<Worker> worker_;
};

} // namespace lume
