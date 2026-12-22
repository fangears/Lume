#include "DockAlertService.h"
#include "src/Messages.h"
#include "src/Model.h"
#include <appmodel.h>
#include <shlobj.h>
#include <winsqlite/winsqlite3.h>
#include <bit>
#include <cmath>
#include <mutex>
#include <utility>

namespace lume {
namespace {
using namespace std::chrono_literals;
using Source=DockAlertService::Source;
using Snapshot=DockAlertService::Snapshot;
using ViewId=std::wstring_view;
constexpr auto interval=4s;
constexpr auto pulseDuration=640ms,cooldown=2500ms;
constexpr int rounds=3;

long long Timestamp() {
    FILETIME t{};
    GetSystemTimeAsFileTime(&t);
    return std::bit_cast<long long>(t);
}

bool Equal(ViewId a,ViewId b) {
    return !a.empty() && a.size()==b.size() && CompareStringOrdinal(a.data(),int(a.size()),
        b.data(),int(b.size()),TRUE)==CSTR_EQUAL;
}

// 同一条通知可能要匹配多扇窗口和常驻应用，已知文件夹只展开一次。
struct PrimaryId {
    ViewId raw;
    std::wstring path;

    explicit PrimaryId(ViewId id):raw(id) {
        if (id.size()>=2 && id.front()==L'"' && id.back()==L'"') id=id.substr(1,id.size()-2);
        if (id.starts_with(L"\\\\?\\")) id.remove_prefix(4);
        if (id.size()>38 && id.front()==L'{' && id[37]==L'}' && (id[38]==L'\\' || id[38]==L'/')) {
            GUID guid{};
            if (FAILED(CLSIDFromString(std::wstring(id.substr(0,38)).c_str(),&guid))) return;
            PWSTR folder{};
            const auto hr=SHGetKnownFolderPath(guid,KF_FLAG_DONT_VERIFY,nullptr,&folder);
            std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> owned(folder,CoTaskMemFree);
            if (FAILED(hr) || !folder || !*folder) return;
            path=folder;
            if (path.back()==L'\\' || path.back()==L'/') path.pop_back();
            id.remove_prefix(38);
        }
        path.append(id);
        std::ranges::replace(path,L'/',L'\\');
    }

    bool Matches(ViewId appId,ViewId exe) const {
        if (Equal(raw,appId)) return true;
        if (path.empty() || exe.empty()) return false;
        if (exe.starts_with(L"\\\\?\\")) exe.remove_prefix(4);
        if (path.find(L'\\')==path.npos) exe.remove_prefix(exe.find_last_of(L"\\/")+1);
        if (path.size()!=exe.size()) return false;
        if (exe.find(L'/')==exe.npos) return Equal(path,exe);
        std::wstring normalized(exe);
        std::ranges::replace(normalized,L'/',L'\\');
        return Equal(path,normalized);
    }
};

WindowItem Target(const WindowItem& w) {
    WindowItem item;
    item.handle=w.handle;
    item.processId=w.processId;
    item.threadId=w.threadId;
    item.exePath=w.exePath;
    item.appId=w.appId;
    return item;
}

WindowItem Target(const DockPin& pin) {
    WindowItem item;
    item.exePath=pin.target.path;
    item.appId=pin.target.appId;
    return item;
}

const WindowItem* Find(const Model& m,HWND handle) {
    if (handle) for (int i=0;i<m.WindowCount();++i)
        if (m.DockItem(i)->handle==handle) return m.DockItem(i);
    return nullptr;
}

std::optional<WindowItem> Match(const Model& m,const Source& source) {
    const auto& w=source.item;
    for (auto handle:{w.handle,source.root,source.owner}) {
        if (!handle) continue;
        for (int i=0;i<m.WindowCount();++i) {
            const auto& candidate=*m.DockItem(i);
            if (candidate.handle==handle && m.DockIncludes(i) &&
                (handle!=w.handle || candidate.processId==w.processId)) return Target(candidate);
        }
    }
    const WindowItem* sibling{};
    for (int i=0;i<m.WindowCount();++i) {
        const auto& candidate=*m.DockItem(i);
        if (!m.DockIncludes(i)) continue;
        // 多个包应用可以共用同一宿主进程，不用宿主进程号覆盖包身份。
        if (candidate.processId==w.processId && candidate.appId.empty() && w.appId.empty()) return Target(candidate);
        if (SameApp(w,candidate)) {
            if (candidate.processId==w.processId) return Target(candidate);
            if (!sibling) sibling=&candidate;
        }
    }
    if (sibling) return Target(*sibling);
    for (const auto& pin:m.pins) if (pin.target.Matches(w)) return Target(pin);
    return {};
}

std::optional<WindowItem> Match(const Model& m,ViewId id) {
    const PrimaryId primary(id);
    for (int i=0;i<m.WindowCount();++i) {
        const auto& w=*m.DockItem(i);
        if (m.DockIncludes(i) && primary.Matches(w.appId,w.exePath)) return Target(w);
    }
    for (const auto& pin:m.pins)
        if (primary.Matches(pin.target.appId,pin.target.path)) return Target(pin);
    return {};
}

bool Front(const WindowItem& target,const Source& foreground) {
    return (target.handle && (target.handle==foreground.item.handle || target.handle==foreground.root ||
        target.handle==foreground.owner)) || SameApp(target,foreground.item);
}

// 只读取角标内容和每个应用的最新通知时间，从不提取消息正文。
struct Database {
    HMODULE module=LoadLibraryExW(L"winsqlite3.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    template<class F> F Load(const char* name) const {
        return module?std::bit_cast<F>(GetProcAddress(module,name)):nullptr;
    }
    decltype(&sqlite3_open_v2) open=Load<decltype(open)>("sqlite3_open_v2");
    decltype(&sqlite3_close) close=Load<decltype(close)>("sqlite3_close");
    decltype(&sqlite3_busy_timeout) timeout=Load<decltype(timeout)>("sqlite3_busy_timeout");
    decltype(&sqlite3_prepare_v2) prepare=Load<decltype(prepare)>("sqlite3_prepare_v2");
    decltype(&sqlite3_step) step=Load<decltype(step)>("sqlite3_step");
    decltype(&sqlite3_finalize) finalize=Load<decltype(finalize)>("sqlite3_finalize");
    decltype(&sqlite3_column_text16) text=Load<decltype(text)>("sqlite3_column_text16");
    decltype(&sqlite3_column_int64) number=Load<decltype(number)>("sqlite3_column_int64");
    decltype(&sqlite3_column_blob) blob=Load<decltype(blob)>("sqlite3_column_blob");
    decltype(&sqlite3_column_bytes) bytes=Load<decltype(bytes)>("sqlite3_column_bytes");
    sqlite3* db{};
    sqlite3_stmt* query{};
    ~Database() {
        if (query) finalize(query);
        if (db) close(db);
        if (module) FreeLibrary(module);
    }
    std::optional<Snapshot> Read(const std::wstring& path) {
        if (!open || !close || !timeout || !prepare || !step || !finalize || !text || !number || !blob || !bytes) return {};
        const int size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,path.c_str(),-1,nullptr,0,nullptr,nullptr);
        std::string name(size,'\0');
        if (!size || !WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,path.c_str(),-1,name.data(),size,nullptr,nullptr) ||
            open(name.c_str(),&db,SQLITE_OPEN_READONLY,nullptr)!=SQLITE_OK || timeout(db,60)!=SQLITE_OK) return {};
        constexpr char sql[]=R"(
            SELECT h.PrimaryId, MAX(n.ArrivalTime), NULL, NULL, 0 FROM Notification n
              JOIN NotificationHandler h ON n.HandlerId=h.RecordId
              WHERE n.Type='toast' GROUP BY h.PrimaryId
            UNION ALL
            SELECT h.PrimaryId, n.ArrivalTime, n.Payload, n.ExpiryTime, 1 FROM Notification n
              JOIN NotificationHandler h ON n.HandlerId=h.RecordId WHERE n.Type='badge'
        )";
        if (prepare(db,sql,-1,&query,nullptr)!=SQLITE_OK) return {};
        const auto now=Timestamp();
        Snapshot result;
        std::map<std::wstring,long long,DockAlertService::IgnoreCase> latestBadge;
        int rc{};
        while ((rc=step(query))==SQLITE_ROW) {
            const auto id=static_cast<const wchar_t*>(text(query,0));
            if (!id || !*id) continue;
            auto& row=result[id];
            const auto arrival=number(query,1);
            const auto payload=static_cast<const char*>(blob(query,2));
            if (!number(query,4)) row.toast=std::max(row.toast,arrival);
            else {
                // 新的 0 / none 记录可与旧角标同时存在，按到达时间取最后一次状态。
                auto& latest=latestBadge[id];
                if (arrival<latest) continue;
                latest=arrival;
                const auto expiry=number(query,3);
                const bool active=payload && (expiry<=0 || expiry>now) &&
                    DockAlertService::Badge({payload,size_t(bytes(query,2))});
                row.badge=active?std::max(arrival,1LL):0;
                row.expiry=active && expiry>now?expiry:0;
            }
        }
        if (rc!=SQLITE_DONE) return {};
        return result;
    }
};
} // namespace

struct DockAlertService::Watcher {
    HWND board{};
    HANDLE directory=INVALID_HANDLE_VALUE;
    PTP_WAIT wait{};
    PTP_WORK work{};
    PTP_TIMER timer{};
    std::wstring path;
    std::mutex mutex;
    std::optional<Snapshot> result;
    bool busy{},ready{},again{},posted{};

    explicit Watcher(HWND window):board(window) {
        const DWORD size=GetEnvironmentVariableW(L"LOCALAPPDATA",nullptr,0);
        if (!size) return;
        path.resize(size);
        if (GetEnvironmentVariableW(L"LOCALAPPDATA",path.data(),size)!=size-1) return;
        path.resize(size-1);
        path+=L"\\Microsoft\\Windows\\Notifications";
        const auto folder=path;
        path+=L"\\wpndatabase.db";
        directory=FindFirstChangeNotificationW(folder.c_str(),FALSE,
            FILE_NOTIFY_CHANGE_FILE_NAME|FILE_NOTIFY_CHANGE_LAST_WRITE|FILE_NOTIFY_CHANGE_SIZE);
        if (directory==INVALID_HANDLE_VALUE) return;
        wait=CreateThreadpoolWait(Changed,this,nullptr);
        work=CreateThreadpoolWork(Scan,this,nullptr);
        timer=CreateThreadpoolTimer(Rescan,this,nullptr);
        if (wait && work) {
            SetThreadpoolWait(wait,directory,nullptr);
            Refresh();
        }
    }
    ~Watcher() {
        {
            std::lock_guard lock(mutex);
            board=nullptr;
            if (wait) SetThreadpoolWait(wait,nullptr,nullptr);
        }
        if (wait) {
            WaitForThreadpoolWaitCallbacks(wait,TRUE);
            CloseThreadpoolWait(wait);
        }
        if (timer) {
            SetThreadpoolTimer(timer,nullptr,0,0);
            WaitForThreadpoolTimerCallbacks(timer,TRUE);
            CloseThreadpoolTimer(timer);
        }
        if (work) {
            WaitForThreadpoolWorkCallbacks(work,TRUE);
            CloseThreadpoolWork(work);
        }
        if (directory!=INVALID_HANDLE_VALUE) FindCloseChangeNotification(directory);
    }

    // 主线程消费快照后才安排一次复核。正数为角标绝对到期时间，负数为重试间隔。
    void Schedule(long long due) {
        if (!timer) return;
        auto time=std::bit_cast<FILETIME>(due);
        SetThreadpoolTimer(timer,due?&time:nullptr,0,0);
    }
    static void CALLBACK Rescan(PTP_CALLBACK_INSTANCE,void* context,PTP_TIMER) {
        static_cast<Watcher*>(context)->Refresh();
    }
    static void CALLBACK Changed(PTP_CALLBACK_INSTANCE,void* context,PTP_WAIT wait,TP_WAIT_RESULT) {
        auto& self=*static_cast<Watcher*>(context);
        std::lock_guard lock(self.mutex);
        if (!self.board) return;
        if (FindNextChangeNotification(self.directory)) SetThreadpoolWait(wait,self.directory,nullptr);
        if (!self.posted) self.posted=!!PostMessageW(self.board,dockAlertChanged,0,0);
    }
    static void CALLBACK Scan(PTP_CALLBACK_INSTANCE,void* context,PTP_WORK) {
        auto& self=*static_cast<Watcher*>(context);
        std::optional<Snapshot> rows;
        try {rows=Database{}.Read(self.path);} catch (...) {}
        std::lock_guard lock(self.mutex);
        if (!self.board) return;
        self.result=std::move(rows);
        self.ready=!!PostMessageW(self.board,dockAlertChanged,1,0);
        if (!self.ready) self.busy=false;
    }
    void Refresh() {
        std::lock_guard lock(mutex);
        posted=false;
        if (!board || !work) return;
        if (busy) {again=true;return;}
        busy=true;
        SubmitThreadpoolWork(work);
    }
    std::optional<Snapshot> Take() {
        std::lock_guard lock(mutex);
        if (!std::exchange(ready,false)) return {};
        if (again) {
            again=false;
            SubmitThreadpoolWork(work);
        } else busy=false;
        return std::exchange(result,{});
    }
};

DockAlertService::DockAlertService()=default;
DockAlertService::~DockAlertService() {Stop();}

void DockAlertService::Start(HWND board) {
    Stop();
    if (!board) return;
    startTime_=Timestamp();
    board_=board;
    shellMessage_=RegisterWindowMessageW(L"SHELLHOOK");
    if (shellMessage_) RegisterShellHookWindow(board);
    try {watcher_=std::make_unique<Watcher>(board);} catch (...) {}
}

void DockAlertService::Stop() {
    if (board_ && shellMessage_) DeregisterShellHookWindow(board_);
    board_=nullptr;
    shellMessage_=0;
    watcher_.reset();
    entries_.clear();
    seen_.clear();
    initialized_=false;
    pendingBadges_.clear();
    startTime_=0;
    retries_=0;
}

void DockAlertService::Refresh() {
    if (watcher_) watcher_->Refresh();
}

bool DockAlertService::Receive(const Model& m,Time now) {
    if (!watcher_) return false;
    auto snapshot=watcher_->Take();
    if (!snapshot && !initialized_) {
        constexpr long long delays[]{-500LL*10000,-1500LL*10000};
        if (retries_<std::size(delays)) watcher_->Schedule(delays[retries_++]);
        return false;
    }
    // 到期时即便数据库暂时忙，也只清除已知到期项，其他项目仍以最近成功快照为准。
    const auto wall=Timestamp();
    if (!snapshot) snapshot=seen_;
    long long next{};
    for (auto& [id,row]:*snapshot) {
        if (!row.expiry) continue;
        if (row.expiry<=wall) row.badge=row.expiry=0;
        else if (!next || row.expiry<next) next=row.expiry;
    }
    watcher_->Schedule(next);
    return Observe(m,*snapshot,Inspect(m,GetForegroundWindow()),now);
}

bool DockAlertService::IgnoreCase::operator()(const std::wstring& a,const std::wstring& b) const {
    return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_LESS_THAN;
}

bool DockAlertService::Badge(std::string_view xml) {
    // 系统版本不同，负载可为 UTF-8 或 UTF-16。角标标签及其值均为 ASCII。
    std::string narrow;
    if (xml.find('\0')!=xml.npos) {
        for (char c:xml) if (c) narrow+=c;
        xml=narrow;
    }
    constexpr std::string_view space=" \t\r\n";
    auto at=xml.find("<badge");
    if (at==xml.npos) return false;
    xml.remove_prefix(at+6);
    if (xml.empty() || space.find(xml.front())==space.npos) return false;
    auto end=xml.find('>');
    if (end==xml.npos) return false;
    xml=xml.substr(0,end);
    auto trim=[&] {xml.remove_prefix(std::min(xml.size(),xml.find_first_not_of(space)));};
    while (!xml.empty()) {
        trim();
        at=xml.find_first_of(" \t\r\n=");
        if (at==xml.npos || !at) return false;
        auto key=xml.substr(0,at);
        xml.remove_prefix(at);
        trim();
        if (!xml.starts_with('=')) return false;
        xml.remove_prefix(1);
        trim();
        if (xml.empty() || (xml.front()!='"' && xml.front()!='\'')) return false;
        const char quote=xml.front();
        xml.remove_prefix(1);
        end=xml.find(quote);
        if (end==xml.npos) return false;
        if (key=="value") {
            auto value=xml.substr(0,end);
            const auto first=value.find_first_not_of(space);
            if (first==value.npos) return false;
            value=value.substr(first,value.find_last_not_of(space)-first+1);
            return value!="0" && (value.size()!=4 || _strnicmp(value.data(),"none",4)!=0);
        }
        xml.remove_prefix(end+1);
    }
    return false;
}

bool DockAlertService::Matches(ViewId id,ViewId appId,ViewId path) {
    return PrimaryId(id).Matches(appId,path);
}

DockAlertService::Source DockAlertService::Inspect(const Model& m,HWND window) {
    Source result;
    auto& w=result.item;
    if (!window || !(w.threadId=GetWindowThreadProcessId(window,&w.processId)) ||
        w.processId==GetCurrentProcessId()) return {};
    w.handle=window;
    result.root=GetAncestor(window,GA_ROOTOWNER);
    result.owner=GetWindow(window,GW_OWNER);
    for (auto h:{window,result.root,result.owner}) {
        const auto* known=Find(m,h);
        if (!known || (h==window && known->processId!=w.processId)) continue;
        w.exePath=known->exePath;
        w.appId=known->appId;
        return result;
    }
    // 闪烁源可能是未列入程序坞的工具窗口或后台进程。
    if (auto process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,w.processId)) {
        wchar_t path[2049]{},id[APPLICATION_USER_MODEL_ID_MAX_LENGTH+1]{};
        DWORD size=DWORD(std::size(path));
        UINT32 length=UINT32(std::size(id));
        const BOOL ok=QueryFullProcessImageNameW(process,0,path,&size);
        const bool identified=GetApplicationUserModelId(process,&length,id)==ERROR_SUCCESS;
        CloseHandle(process);
        if (ok) w.exePath.assign(path,size);
        if (identified) w.appId=id;
    }
    return result;
}

bool DockAlertService::Raise(const WindowItem& target,Time now,Arrival event,ViewId id,bool silent) {
    auto it=std::ranges::find_if(entries_,[&](const Entry& e){return SameApp(target,e.target);});
    if (it==entries_.end()) it=entries_.emplace(entries_.end());
    const bool flash=id.empty();
    const bool toast=event.toast>it->confirmed,badge=event.badge>it->confirmed;
    if (!flash && !toast && !badge) return false;
    const bool active=it->Active();
    // 防抖只控制动效。角标在外部消失时，仍应保留同一时间收到的闪烁和新通知。
    if (badge) it->badges.emplace(id);
    if (flash || toast) it->unread=true;
    if (silent) {
        if (!active) it->target=Target(target);
        return !active;
    }
    // 连续闪烁共用一轮提醒。每次闪烁延长防抖窗口，不延长动画本身。
    if (active && it->start) {
        const auto previous=flash?std::exchange(it->lastFlash,now):*it->start;
        const auto elapsed=now-*it->start;
        if (now-previous<cooldown || elapsed<cooldown ||
            (it->animate && elapsed<rounds*interval && elapsed%interval<pulseDuration)) return false;
    }
    it->target=Target(target);
    it->start=now;
    it->lastFlash=now;
    it->animate=true;
    return true;
}

bool DockAlertService::Clear(const WindowItem& target) {
    auto it=std::ranges::find_if(entries_,[&](const Entry& e){return SameApp(target,e.target);});
    if (it==entries_.end()) it=entries_.emplace(entries_.end());
    it->target=Target(target);
    // 用户可能先点开应用，后台读取稍后才完成。已确认时刻之前的记录不能再点亮。
    it->confirmed=Timestamp();
    const bool active=it->Active();
    it->badges.clear();
    it->unread=false;
    it->start.reset();
    it->animate=false;
    return active;
}

bool DockAlertService::Shell(const Model& m,WPARAM code,const Source& source,const Source& foreground,Time now) {
    if (!source.item.handle || !source.item.processId || source.item.processId==GetCurrentProcessId()) return false;
    const auto target=Match(m,source);
    if (!target) return false;
    if (code==HSHELL_WINDOWACTIVATED || code==HSHELL_RUDEAPPACTIVATED) return Clear(*target);
    if (code!=HSHELL_FLASH || Front(*target,foreground) || Front(source.item,foreground) ||
        (source.root && (source.root==foreground.root || source.root==foreground.item.handle))) return false;
    return Raise(*target,now,{});
}

bool DockAlertService::Click(const Model& m,const Button& button) {
    if (const auto* w=m.DockItem(button)) return Clear(*w);
    if (button.action==Action::LaunchPin && m.Pinned(button.index)) return Clear(Target(m.pins[button.index]));
    return false;
}

bool DockAlertService::Observe(const Model& m,const Snapshot& snapshot,const Source& foreground,Time now) {
    bool changed=false;
    // 只有完整读取成功才会进入这里。角标可以撤回后重发，通知时间则始终单调递增。
    for (auto& [id,prior]:seen_) if (prior.badge && !snapshot.contains(id)) {
        pendingBadges_.erase(id);
        prior.badge=prior.expiry=0;
    }
    for (const auto& [id,row]:snapshot) {
        if (id.empty()) continue;
        auto& prior=seen_[id];
        // 首读可能在忙锁重试后才成功。只把启动前的通知归入历史，之后按应用独立去重。
        const bool toast=row.toast>prior.toast && (initialized_ || (startTime_ && row.toast>startTime_));
        const bool badge=row.badge>prior.badge;
        // 通知中心删除或回滚记录不能使旧消息再次成为新消息。前台消息也推进时间。
        prior.toast=std::max(prior.toast,row.toast);
        prior.badge=row.badge;
        prior.expiry=row.expiry;
        if (!row.badge || badge) pendingBadges_.erase(id);
        if (!toast && !badge) continue;
        const auto target=Match(m,id);
        if (!target) {
            if (badge) pendingBadges_.insert(id);
            continue;
        }
        if (Front(*target,foreground)) continue;
        const bool historical=!initialized_ && !toast && (!startTime_ || row.badge<=startTime_);
        changed|=Raise(*target,now,{toast?row.toast:0,badge?row.badge:0},id,historical);
    }
    for (auto& entry:entries_) {
        if (entry.badges.empty()) continue;
        std::erase_if(entry.badges,[&](const auto& id){
            const auto it=snapshot.find(id);
            return it==snapshot.end() || !it->second.badge;
        });
        if (!entry.Active()) {
            entry.start.reset();
            entry.animate=false;
            changed=true;
        }
    }
    initialized_=true;
    return changed;
}

void DockAlertService::Reconcile(const Model& m) {
    std::erase_if(entries_,[&](Entry& e){
        if (e.target.handle) {
            const auto* w=Find(m,e.target.handle);
            if (!w || w->Identity()!=e.target.Identity()) {
                pendingBadges_.insert(e.badges.begin(),e.badges.end());
                return true;
            }
            if (w->appId!=e.target.appId || w->exePath!=e.target.exePath) e.target=Target(*w);
            return false;
        }
        for (const auto& pin:m.pins) if (pin.target.Matches(e.target)) {
            if (const auto* w=m.DockItem(pin.window)) e.target=Target(*w);
            return false;
        }
        pendingBadges_.insert(e.badges.begin(),e.badges.end());
        return true;
    });
    if (pendingBadges_.empty()) return;
    const auto wall=Timestamp();
    const auto foreground=Inspect(m,GetForegroundWindow());
    std::erase_if(pendingBadges_,[&](const auto& id) {
        const auto& row=seen_.at(id);
        if (!row.badge || (row.expiry && row.expiry<=wall)) return true;
        const auto target=Match(m,id);
        if (!target) return false;
        // 只重试之前未匹配的角标。前台、点击或确认过的角标不再重放。
        if (!Front(*target,foreground) && !std::ranges::any_of(m.windows,[&](const auto& w) {
            return w.isActive && SameApp(*target,w);
        })) Raise(*target,{}, {0,row.badge},id,true);
        return true;
    });
}

double DockAlertService::Bounce(double elapsedSeconds) {
    const auto arc=[](double t,double height) {return t>0 && t<1?4.*height*t*(1.-t):0.;};
    return arc(elapsedSeconds/.34,15.)+arc((elapsedSeconds-.40)/.24,8.5);
}

DockAlertService::Frame DockAlertService::Apply(const Model& m,Layout& layout,Time now,bool animations) {
    Frame frame;
    if (!animations) for (auto& entry:entries_) entry.animate=false;
    for (auto& b:layout.buttons) {
        const auto* w=m.DockItem(b);
        const bool pin=b.action==Action::LaunchPin && m.Pinned(b.index);
        if (!w && !pin) continue;
        bool alert=false,moving=false;
        short offset{};
        for (auto& e:entries_) {
            if (!e.Active() || (w?e.target.Identity()!=w->Identity():
                e.target.handle || !m.pins[b.index].target.Matches(e.target))) continue;
            alert=true;
            if (!e.animate || !e.start) break;
            // 以首次提醒为锚点，卡顿或从休眠恢复后不补播错过的轮次。
            const auto elapsed=now-*e.start;
            const auto round=elapsed/interval;
            const auto phase=elapsed-round*interval;
            if (round<rounds && phase<pulseDuration) {
                moving=frame.moving=true;
                offset=short(std::lround(Bounce(std::chrono::duration<double>(phase).count())*64));
            } else if (round<rounds-1) {
                const auto next=*e.start+(round+1)*interval;
                if (frame.wake==Time{} || next<frame.wake) frame.wake=next;
            } else e.animate=false;
            break;
        }
        frame.changed|=b.alert!=alert || b.bouncing!=moving || b.bounce64!=offset;
        b.alert=alert;
        b.bouncing=moving;
        b.bounce64=offset;
    }
    return frame;
}
} // namespace lume
