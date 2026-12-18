#include "UpdateService.h"
#include <roapi.h>
#include <cstdio>
#include <ctime>
#include <utility>

namespace lume {
using enum UpdatePhase;
namespace {
const wchar_t* const restartError=L"无法准备重启，当前版本仍可使用。";
const wchar_t* const requestError=L"无法完成更新，请稍后重试。";
}

struct UpdateService::Job {
    UpdatePhase task{};
    bool background{},installed{};
    HWND board{};
    std::wstring expected;
    update::Transfer transfer;
    update::Release release;
    std::shared_ptr<update::PendingInstall> prepared;
    const wchar_t* error{};
    std::atomic<bool> done{};
    PTP_WORK work{};

    ~Job() {
        if (work) CloseThreadpoolWork(work);
    }

    void Work() {
        if (task==Applying) {
            prepared->Start();
            const auto end=GetTickCount64()+12000;
            for (;;) {
                const auto status=prepared->Poll();
                if (status==update::PendingInstall::Result::Ready || transfer.canceled) return;
                if (status==update::PendingInstall::Result::Failed || GetTickCount64()>end)
                    throw update::Failure{restartError};
                Sleep(30);
            }
        }
        // 安装前重新获取正式版本。用户确认过的版本撤回或发生变化时不自动安装。
        release=update::Check(transfer,LUME_VERSION_TEXT,installed);
        if (task!=Downloading || !release.newer || release.version!=expected || transfer.canceled) return;
        const auto data=update::Download(transfer,release);
        if (transfer.canceled) return;
        prepared=std::make_shared<update::PendingInstall>();
        prepared->Prepare(release,installed,data);
    }
    static void CALLBACK Run(PTP_CALLBACK_INSTANCE,void* data,PTP_WORK) noexcept {
        std::unique_ptr<std::shared_ptr<Job>> owner(static_cast<std::shared_ptr<Job>*>(data));
        auto& job=**owner;
        const auto hr=RoInitialize(RO_INIT_MULTITHREADED);
        const bool comOk=SUCCEEDED(hr) || hr==RPC_E_CHANGED_MODE;
        try {
            if (!comOk) throw update::Failure{requestError};
            job.Work();
        } catch (const update::Failure& e) { job.error=e.message; }
          catch (...) { job.error=requestError; }
        if (SUCCEEDED(hr)) RoUninitialize();
        job.done=true;
        if (!job.transfer.canceled) PostMessageW(job.board,changed,0,0);
    }
};

void UpdateService::Stop() {
    if (auto job=std::move(active_)) {
        job->transfer.canceled=true;
        if (job->work) WaitForThreadpoolWorkCallbacks(job->work,TRUE);
    }
    ready_.reset();
    board_=nullptr;
}

UpdateService::~UpdateService() {
    Stop();
}

bool UpdateService::Due(std::int64_t now,std::int64_t last) {
    return last<=0 || now<last || now-last>=24*60*60;
}

std::wstring UpdateService::FormatTime(std::int64_t checked) {
    std::tm time{};
    if (checked<=0 || _localtime64_s(&time,&checked)) return {};
    wchar_t date[22]{};
    wcsftime(date,std::size(date),L"%Y-%m-%d %H:%M",&time);
    return date;
}

void UpdateService::Initialize(HWND board,const std::wstring& settings,bool automatic) {
    board_=board;
    status_.automatic=automatic;
    status_.installed=update::Installed(update::ImagePath());
    if (settings.empty()) return;
    cache_=settings+L".update";
    FILE* file{};
    if (_wfopen_s(&file,cache_.c_str(),L"rt") || !file) return;
    wchar_t version[18]{};
    long long checked{};
    const auto fields=fwscanf_s(file,L"Lume-1 %lld %17ls",&checked,version,unsigned(std::size(version)));
    fclose(file);
    if (fields==2 && checked>0 && checked<=std::time(nullptr) && update::ParseVersion(version)) {
        checked_=checked;
        latest_=version;
        Restore();
    }
}

void UpdateService::SaveCheck() {
    if (cache_.empty()) return;
    FILE* file{};
    if (!_wfopen_s(&file,cache_.c_str(),L"wt") && file) {
        fwprintf(file,L"Lume-1 %lld %ls\n",checked_,latest_.c_str());
        fclose(file);
    }
}

void UpdateService::Restore() {
    status_.progress=0;
    status_.checked=FormatTime(checked_);
    status_.detail.clear();
    status_.version.clear();
    const auto from=update::ParseVersion(LUME_VERSION_TEXT),to=update::ParseVersion(latest_);
    status_.ahead=to && to<from;
    if (!to) status_.phase=Idle;
    else if (to>from) {
        status_.phase=Available;
        status_.version=latest_;
    } else {
        status_.phase=Current;
        if (status_.ahead) status_.detail=L"公开正式版为 "+latest_+L"，无需降级。";
    }
}

void UpdateService::Automatic(bool on) {
    status_.automatic=on;
    if (!on && active_ && active_->background) Cancel();
}

bool UpdateService::Begin(UpdatePhase phase,bool background) {
    if (active_ || !board_) return false;
    auto job=std::make_shared<Job>();
    job->task=phase;
    job->installed=status_.installed;
    job->background=background;
    job->board=board_;
    job->expected=status_.version;
    if (phase==Applying) job->prepared=ready_;
    if (phase==Downloading) {
        job->transfer.context=board_;
        job->transfer.notify=[](void* board) { PostMessageW(static_cast<HWND>(board),changed,0,0); };
    }
    status_.phase=phase;
    status_.detail.clear();
    status_.progress=0;
    if (phase==Checking) status_.version.clear();
    active_=job;
    auto* input=new(std::nothrow) std::shared_ptr<Job>(job);
    job->work=input?CreateThreadpoolWork(Job::Run,input,nullptr):nullptr;
    if (!job->work) {
        delete input;
        active_.reset();
        Fail(requestError);
        return false;
    }
    SubmitThreadpoolWork(job->work);
    return true;
}

bool UpdateService::Check(bool background) {
    if (ready_ || active_) return false;
    if (background) {
        const auto now=std::time(nullptr);
        // 成功后跨重启复用一天。断网时一小时最多尝试一次，手动检查无此限制。
        if (!status_.automatic || !Due(now,checked_) || (now>=attempt_ && now-attempt_<3600)) return false;
        attempt_=now;
    }
    return Begin(Checking,background);
}

bool UpdateService::Download() {
    if (ready_ || (status_.phase!=Available && status_.phase!=Failed) ||
        !update::ParseVersion(status_.version)) return false;
    return Begin(Downloading);
}
bool UpdateService::Cancel() {
    if (status_.phase==Ready && ready_ && !active_) {
        ready_.reset();
        Restore();
        return true;
    }
    if (!active_ || (status_.phase!=Checking && status_.phase!=Downloading)) return false;
    active_->transfer.canceled=true;
    active_.reset();
    attempt_=std::time(nullptr);
    Restore();
    return true;
}

void UpdateService::Apply() {
    if (ready_ && status_.phase==Ready) Begin(Applying);
}

bool UpdateService::Commit() {
    if (status_.phase!=Applying || active_ || !ready_ || !ready_->Commit()) {
        Fail(restartError);
        return false;
    }
    return true;
}

void UpdateService::Fail(const wchar_t* text) {
    ready_.reset();
    status_.phase=Failed;
    status_.progress=0;
    status_.detail=text;
}

UpdateService::Event UpdateService::Accept() {
    if (!active_) return Event::None;
    if (!active_->done) {
        const int value=active_->transfer.progress;
        if (status_.phase!=Downloading || status_.progress==value) return Event::None;
        status_.progress=value;
        return Event::Display;
    }
    auto job=std::exchange(active_,{});
    if (job->error) {
        if (job->background && !latest_.empty()) {
            Restore();
            status_.detail=L"暂时无法连接，显示上次检查结果。";
        } else Fail(job->error);
        return Event::Display;
    }
    if (job->task==Applying) return Event::Restart;
    const bool notify=job->background && job->release.newer && latest_!=job->release.version;
    checked_=std::time(nullptr);
    latest_=std::move(job->release.version);
    SaveCheck();
    Restore();
    if (job->prepared) {
        ready_=std::move(job->prepared);
        status_.phase=Ready;
        status_.detail=L"点“立即重启”完成更新，退出微光将取消本次更新。";
        return Event::Downloaded;
    }
    if (job->task==Downloading) status_.detail=L"发布版本已变化，请重新确认。";
    return notify?Event::Notify:Event::Display;
}

} // namespace lume
