#pragma once
#include "Update.h"
#include "UpdateInstall.h"

namespace lume {

// 后台只持有本次请求。设置窗口可在检查和下载中关闭或重新打开。
class UpdateService {
public:
    static constexpr UINT changed=WM_APP+22;
    enum class Event { None,Display,Notify,Downloaded,Restart };
    ~UpdateService();
    void Stop();
    void Initialize(HWND board,const std::wstring& settings,bool automatic);
    const UpdateStatus& Status() const {return status_;}
    void Automatic(bool on);
    bool Check(bool background=false);
    bool Download();
    bool Cancel();
    Event Accept();
    void Apply();
    bool Commit();
    void Fail(const wchar_t* text);
    static bool Due(std::int64_t now,std::int64_t last);
    static std::wstring FormatTime(std::int64_t checked);

private:
    struct Job;
    std::shared_ptr<Job> active_;
    std::shared_ptr<update::PendingInstall> ready_;
    HWND board_{};
    std::wstring cache_,latest_;
    UpdateStatus status_;
    std::int64_t checked_{},attempt_{};
    bool Begin(UpdatePhase phase,bool background=false);
    void Restore();
    void SaveCheck();
};

} // namespace lume
