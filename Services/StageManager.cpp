#include "StageManager.h"

#include <shobjidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <string_view>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "user32.lib")

namespace lume {
namespace {

bool Matches(DWORD pid, const std::wstring& path,const std::wstring& appId,const WindowItem& item) {
    if (!appId.empty() || !item.appId.empty())
        return !appId.empty() && CompareStringOrdinal(appId.c_str(),-1,item.appId.c_str(),-1,TRUE)==CSTR_EQUAL;
    if (!path.empty() && !item.exePath.empty())
        return CompareStringOrdinal(path.c_str(), -1, item.exePath.c_str(), -1, TRUE) == CSTR_EQUAL;
    return pid && pid == item.processId;
}

struct AppKey {
    DWORD pid;
    std::wstring path,appId;
    explicit AppKey(const WindowItem& item) : pid(item.processId), path(item.exePath),appId(item.appId) {}
    bool Is(const WindowItem& item) const { return Matches(pid,path,appId,item); }
};

struct Scope {
    HMONITOR monitor{};
    GUID desktop{};
    bool operator==(const Scope&) const = default;
};

struct Group {
    Scope scope;
    std::vector<AppKey> members;
    bool Contains(const WindowItem& item) const {
        return std::ranges::any_of(members, [&](const auto& app) { return app.Is(item); });
    }
};

struct Parked {
    enum Phase { Minimizing, Minimized, Restoring };
    DWORD pid, thread;
    Scope scope;
    ULONGLONG sent;
    Phase phase{Minimizing};
    unsigned outstanding{phase==Minimized?0u:1u};
    bool lastIconic{phase!=Minimizing};
    bool inherited{}; // 启动前已经最小化，只代管入口，不能在退出时替用户展开。

    // 还原与主程序的还原检查保留同样的时间，允许抵消忙碌窗口尚未执行的命令。
    // 收起仍只在最初的 100 毫秒用于动画，确认最小化后不再重复提交。
    bool Pending() const {
        return phase != Minimized && GetTickCount64()-sent < (phase==Restoring ? 300u : 380u);
    }

    void Reverse(Phase next) {
        ++outstanding;
        phase=next;
        sent=GetTickCount64();
    }

    bool Released(bool iconic) {
        if (phase==Minimized) return !iconic;
        // 快速来回切换会在同一窗口队列中交替排入还原和收起。旧的最小化状态
        // 不能确认新命令，每次实际变化只确认一步。快照合并时到期以实况为准。
        if (lastIconic!=iconic) {
            lastIconic=iconic;
            --outstanding;
        }
        if (outstanding && Pending()) return false;
        if (!iconic) return true;
        // 还原超时但仍最小化时，保留本次收起的归属，下次选择仍能整组还原。
        phase=Minimized;
        outstanding=0;
        return false;
    }
};

DWORD ThreadOf(HWND window, DWORD expectedPid) {
    DWORD pid{};
    const DWORD thread = GetWindowThreadProcessId(window, &pid);
    return pid && pid==expectedPid && (pid!=GetCurrentProcessId() || IsSettingsWindow(window)) ? thread : 0;
}

bool Ordinary(HWND window,bool allowTopmostLead=false) {
    const auto style = GetWindowLongPtrW(window, GWL_STYLE);
    const auto extra = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (!(style & WS_MINIMIZEBOX) || (style & (WS_CHILD | WS_DISABLED)) ||
        (extra & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_DLGMODALFRAME)) ||
        ((extra & WS_EX_TOPMOST) && (!allowTopmostLead || !(style & (WS_THICKFRAME | WS_CAPTION)))) ||
        GetWindow(window, GW_OWNER) || !IsWindowVisible(window) || IsHungAppWindow(window))
        return false;
    HWND popup = GetLastActivePopup(window);
    if (popup && popup != window && IsWindowVisible(popup)) return false;
    wchar_t name[128];
    return GetClassNameW(window, name, static_cast<int>(std::size(name))) &&
           std::wstring_view(name) != L"#32770";
}

} // namespace

bool SameApp(const WindowItem& a, const WindowItem& b) {
    if (!a.processId && !b.processId && a.handle && a.handle == b.handle) return true;
    return Matches(a.processId,a.exePath,a.appId,b);
}

namespace {
bool OnSpace(IVirtualDesktopManager* manager, HWND window, const GUID& expected, bool active=true) {
    GUID id{};
    BOOL here{};
    return manager && expected!=GUID{} && Ordinary(window) &&
        SUCCEEDED(manager->GetWindowDesktopId(window,&id)) && id==expected &&
        (!active || (SUCCEEDED(manager->IsWindowOnCurrentVirtualDesktop(window,&here)) && here));
}
} // namespace

DesktopAction DesktopReveal::Next(std::span<const WindowItem> items, const GUID& desktop, bool stage) {
    if (desktop==GUID{}) return DesktopAction::Zones;
    std::erase_if(held_,[&](const Entry& e) {
        return ThreadOf(e.handle,e.pid)!=e.thread ||
            (e.desktop==desktop && GetTickCount64()-e.sent>250 &&
             (!IsIconic(e.handle) || !IsWindowVisible(e.handle)));
    });
    if (std::ranges::any_of(held_,[&](const Entry& e){return e.desktop==desktop;}))
        return DesktopAction::Restore;
    if (items.empty()) return DesktopAction::Zones;
    if (std::ranges::all_of(items,&WindowItem::isMinimized))
        return stage?DesktopAction::Zones:DesktopAction::RestoreAll;
    return DesktopAction::Show;
}

bool DesktopReveal::Run(DesktopAction action, std::span<const WindowItem> items, const GUID& desktop) {
    if (action==DesktopAction::Zones || desktop==GUID{}) return false;
    Microsoft::WRL::ComPtr<IVirtualDesktopManager> manager;
    if (FAILED(CoCreateInstance(CLSID_VirtualDesktopManager,nullptr,CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(manager.GetAddressOf())))) return false;
    HWND foreground=GetForegroundWindow(),first{};
    DWORD pid{};
    GetWindowThreadProcessId(foreground,&pid);
    const bool canFocus=pid==GetCurrentProcessId() ||
        std::ranges::find(items,foreground,&WindowItem::handle)!=items.end();
    if (action==DesktopAction::Restore) {
        // 逆序归还，最后让原来的前台窗口获得焦点。忽略已被关闭、移动或重新打开的窗口。
        for (auto it=held_.rbegin();it!=held_.rend();++it) {
            if (it->desktop!=desktop || ThreadOf(it->handle,it->pid)!=it->thread ||
                !OnSpace(manager.Get(),it->handle,desktop)) continue;
            if ((IsIconic(it->handle) || GetTickCount64()-it->sent<=250) &&
                 ShowWindowAsync(it->handle,SW_SHOWNOACTIVATE)) first=it->handle;
        }
        std::erase_if(held_,[&](const Entry& e){return e.desktop==desktop;});
    } else if (action==DesktopAction::RestoreAll) {
        // 仅在所有应用已经最小化且用户明确选择了“还原全部”时才走这里。
        if (!std::ranges::all_of(items,&WindowItem::isMinimized)) return false;
        for (auto it=items.rbegin();it!=items.rend();++it) {
            if (ThreadOf(it->handle,it->processId) && IsIconic(it->handle) &&
                OnSpace(manager.Get(),it->handle,desktop) && ShowWindowAsync(it->handle,SW_SHOWNOACTIVATE))
                first=it->handle;
        }
    } else {
        for (const auto& item:items) {
            auto h=item.handle;
            if (item.isMinimized || IsIconic(h)) continue;
            auto thread=ThreadOf(h,item.processId);
            if (thread && OnSpace(manager.Get(),h,desktop) && !IsIconic(h) &&
                ShowWindowAsync(h,SW_SHOWMINNOACTIVE)) {
                held_.push_back({h,item.processId,thread,desktop,GetTickCount64()});
                first=h;
            }
        }
        if (first && canFocus) SetForegroundWindow(GetShellWindow());
        return first!=nullptr;
    }
    if (first && canFocus) SetForegroundWindow(first);
    return first!=nullptr;
}

bool DesktopReveal::Toggle(std::span<const WindowItem> items,const GUID& desktop) {
    // 置顶窗口或模态对话框可以留在屏幕上。再次点击时仍按本次收起记录归还，
    // 绝不能把“没有可收起的窗口”解释成用户选择了控制中心的“还原全部”。
    const auto action=Next(items,desktop,false);
    return (action==DesktopAction::Show || action==DesktopAction::Restore) && Run(action,items,desktop);
}

bool DesktopReveal::Holds(const WindowItem& item,const GUID& desktop) const {
    return std::ranges::any_of(held_,[&](const Entry& e) {
        return e.handle==item.handle && e.pid==item.processId && e.desktop==desktop &&
               ThreadOf(e.handle,e.pid)==e.thread;
    });
}

DesktopReveal::~DesktopReveal() { Restore(); }

void DesktopReveal::Restore() {
    if (held_.empty()) return;
    Microsoft::WRL::ComPtr<IVirtualDesktopManager> manager;
    if (FAILED(CoCreateInstance(CLSID_VirtualDesktopManager,nullptr,CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(manager.GetAddressOf())))) return;
    std::erase_if(held_,[&](const Entry& e) {
        if (ThreadOf(e.handle,e.pid)!=e.thread || !OnSpace(manager.Get(),e.handle,e.desktop,false) ||
            (!IsIconic(e.handle) && GetTickCount64()-e.sent>250)) return true;
        return ShowWindowAsync(e.handle,SW_SHOWNOACTIVATE)!=FALSE;
    });
}

struct StageManager::State {
    Microsoft::WRL::ComPtr<IVirtualDesktopManager> manager;
    std::vector<Group> groups;
    std::unordered_map<HWND, Parked> parked;
    HWND last{},single{};
    DWORD singlePid{};
    Scope scope{};
    struct TrayOrigin { HWND window; DWORD pid,thread; Scope scope; };
    std::vector<TrayOrigin> trayOrigins;
    ULONGLONG trayUntil{};

    State() {
        CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(manager.GetAddressOf()));
    }

    auto Find(const WindowItem& item, const GUID& desktop) {
        return std::ranges::find_if(groups, [&](const Group& group) {
            return group.scope == Scope{item.monitor, desktop} && group.Contains(item);
        });
    }

    // 固定在全部桌面上的窗口不属于某个独立桌面，不应被一个桌面的调度收起。
    bool InScope(HWND window, const Scope& expected, bool requireCurrent=false) const {
        GUID actual{};
        BOOL here{};
        return manager && expected.desktop != GUID{} &&
               MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST) == expected.monitor &&
               SUCCEEDED(manager->GetWindowDesktopId(window, &actual)) && actual == expected.desktop &&
               (!requireCurrent || (SUCCEEDED(manager->IsWindowOnCurrentVirtualDesktop(window,&here)) && here));
    }

    void Prune() {
        std::erase_if(parked, [](auto& pair) {
            auto& [window, record] = pair;
            return ThreadOf(window, record.pid) != record.thread || !IsWindowVisible(window) ||
                   record.Released(IsIconic(window) != FALSE);
        });
    }

    bool Park(const WindowItem& item, const Scope& expected, HWND target,
              ReadFocus foreground, bool desktopClick) {
        const auto window=item.handle;
        if (window==target || item.monitor!=expected.monitor) return false;
        const auto thread=ThreadOf(window,item.processId);
        if (!thread) return false;
        const auto held=parked.find(window);
        const bool ours=held!=parked.end() && held->second.scope==expected &&
                        held->second.pid==item.processId && held->second.thread==thread;
        // 还原组合后立刻点击桌面时，前一条还原命令可能还在队列里。
        // 仅抵消自己的还原，已经收起或由用户最小化的窗口不再发消息。
        const bool returning=ours && held->second.phase==Parked::Restoring && held->second.Pending();
        if (ours && held->second.phase==Parked::Minimizing && held->second.Pending()) return false;
        if (!returning && ((!desktopClick && item.isMinimized) || IsIconic(window))) return false;
        if (!Ordinary(window) || !InScope(window,expected,desktopClick)) return false;
        if ((foreground && foreground()!=target) || ThreadOf(window,item.processId)!=thread ||
            (!returning && IsIconic(window))) return false;
        if (!ShowWindowAsync(window,SW_SHOWMINNOACTIVE)) return false;
        if (returning) held->second.Reverse(Parked::Minimizing);
        else parked[window]={item.processId,thread,expected,GetTickCount64()};
        return true;
    }

    bool CanRestore(HWND window, const Parked& record,bool current=false) const {
        return ThreadOf(window, record.pid) == record.thread && Ordinary(window) &&
               InScope(window, record.scope,current);
    }

    static bool Restore(HWND window, const Parked& record) {
        // 连续启用和关闭时，按同一消息队列的顺序抵消尚未完成的收起。
        // 确认收起后，用户自己展开过的窗口不再由本模块恢复。
        // 原前台也可能还没处理“显示桌面”的收起消息，归还时同样需要排队抵消。
        return (IsIconic(window) || record.Pending()) && ShowWindowAsync(window, SW_SHOWNOACTIVATE);
    }

    ~State() {
        Prune();
        for (const auto& [window, record] : parked) {
            if (!record.inherited && record.phase!=Parked::Restoring && CanRestore(window,record))
                Restore(window,record);
        }
    }
};

StageManager::StageManager() = default;
StageManager::~StageManager() = default;

void StageManager::SetEnabled(bool enabled) {
    if (enabled == Enabled()) return;
    if (enabled) state_ = std::make_unique<State>();
    else state_.reset();
}

bool StageManager::Prepare(std::span<const WindowItem> items,const GUID& desktop,HWND foreground,
                           DesktopResults& results) {
    if (!state_ || !state_->manager || desktop==GUID{} || !foreground ||
        foreground!=GetForegroundWindow()) return false;
    auto& state=*state_;
    std::unordered_map<HMONITOR,const WindowItem*> leads;
    for (const auto& item:items) {
        if (item.isMinimized && item.monitor && item.handle!=foreground) {
            // 仅启动时接入本桌面的普通窗口。无需投递最小化消息，也不算作待确认的收窗。
            const Scope scope{item.monitor,desktop};
            const auto thread=ThreadOf(item.handle,item.processId);
            if (thread && Ordinary(item.handle) && state.InScope(item.handle,scope,true) &&
                IsIconic(item.handle) && ThreadOf(item.handle,item.processId)==thread) {
                Parked existing{item.processId,thread,scope,0,Parked::Minimized};
                existing.inherited=true;
                state.parked.try_emplace(item.handle,existing);
            }
            continue;
        }
        if (!item.isMinimized && item.monitor && (item.isActive || item.stillOnStage))
            leads.try_emplace(item.monitor,&item);
    }
    for (const auto& item:items) {
        const auto lead=leads.find(item.monitor);
        if (lead==leads.end() || item.isMinimized || item.handle==foreground ||
            Together(item,*lead->second,desktop) || !Ordinary(item.handle)) continue;
        // 跳过固定到全部桌面的窗口，绝不跨虚拟桌面收起。
        const Scope scope{item.monitor,desktop};
        if (!state.InScope(item.handle,scope,true)) continue;
        if (!state.Park(item,scope,foreground,GetForegroundWindow,false)) {
            if (IsWindowVisible(item.handle) && !IsIconic(item.handle)) return false;
            continue;
        }
        const auto& record=state.parked.at(item.handle);
        results.waiting.push_back({item.handle,record.pid,record.thread,record.sent});
        ++results.submitted;
    }
    return true;
}

bool StageManager::Enabled() const { return state_ != nullptr; }

void StageManager::MarkParked(std::span<WindowItem> items,const GUID& desktop) {
    if (!state_) return;
    state_->Prune();
    for (auto& item:items) {
        const auto held=state_->parked.find(item.handle);
        item.stageParked=held!=state_->parked.end() && held->second.pid==item.processId &&
            held->second.scope==Scope{item.monitor,desktop} &&
            (item.isMinimized || held->second.phase==Parked::Minimizing);
    }
}

void StageManager::Select(const WindowItem& target,std::span<const WindowItem> items,
                          const GUID& desktop,bool single,bool includeMinimized) {
    if (!state_ || !target.monitor || !ThreadOf(target.handle,target.processId)) return;
    auto& state=*state_;
    const Scope scope{target.monitor,desktop};
    if (!state.InScope(target.handle,scope,true)) return;
    state.single=single?target.handle:nullptr;
    state.singlePid=single?target.processId:0;
    state.last=nullptr;
    if (single) return;
    // 没有新窗口事件时，用户也可能再次点击上次未能还原的同一组。
    state.Prune();
    // 后排窗口先还原，主窗口由调用方最后激活。已列在程序坞的最小化窗口不跟随。
    for (const auto& item:items) {
        if (item.handle==target.handle || item.monitor!=target.monitor || !SameApp(target,item) ||
            !ThreadOf(item.handle,item.processId)) continue;
        const auto held=state.parked.find(item.handle);
        if (held!=state.parked.end() && held->second.pid==item.processId && held->second.scope==scope) {
            auto& record=held->second;
            if (record.phase!=Parked::Restoring && state.CanRestore(item.handle,record,true) &&
                State::Restore(item.handle,record)) {
                record.Reverse(Parked::Restoring);
            }
        } else if (includeMinimized && item.isMinimized && IsIconic(item.handle) &&
                   Ordinary(item.handle) && state.InScope(item.handle,scope,true)) {
            ShowWindowAsync(item.handle,SW_SHOWNOACTIVATE);
        } else if (!item.isMinimized && !IsIconic(item.handle) && Ordinary(item.handle) &&
                   state.InScope(item.handle,scope,true)) {
            SetWindowPos(item.handle,HWND_TOP,0,0,0,0,SWP_NOACTIVATE|SWP_NOOWNERZORDER|
                         SWP_NOMOVE|SWP_NOSIZE|SWP_ASYNCWINDOWPOS);
        }
    }
}

bool StageManager::JustParked(const WindowItem& item,const GUID& desktop) const {
    if (!state_) return false;
    const auto it=state_->parked.find(item.handle);
    return it!=state_->parked.end() && it->second.phase==Parked::Minimizing &&
        it->second.pid==item.processId && it->second.scope==Scope{item.monitor,desktop} &&
        GetTickCount64()-it->second.sent<100 && ThreadOf(item.handle,item.processId)==it->second.thread;
}

bool StageManager::CancelPendingMinimize(const WindowItem& item,const GUID& desktop) {
    if (!state_ || !item.handle || desktop==GUID{} || !item.monitor) return false;
    const auto it=state_->parked.find(item.handle);
    if (it==state_->parked.end()) return false;
    auto& record=it->second;
    if (record.phase!=Parked::Minimizing || !record.Pending() || record.pid!=item.processId ||
        record.scope!=Scope{item.monitor,desktop} || IsIconic(item.handle) ||
        !state_->CanRestore(item.handle,record,true)) return false;
    // 最小化已投递但对方的消息队列还未处理。按同一队列的顺序抵消，
    // 不能晚些再夺回焦点，也不能碰用户手动最小化的其他窗口。
    if (!ShowWindowAsync(item.handle,SW_SHOWNOACTIVATE)) return false;
    record.Reverse(Parked::Restoring);
    return true;
}

bool StageManager::Together(const WindowItem& a, const WindowItem& b, const GUID& desktop) const {
    if (!a.monitor || a.monitor != b.monitor) return false;
    if (SameApp(a, b)) return true;
    if (!state_) return false;
    const auto group = state_->Find(a, desktop);
    return group != state_->groups.end() && group->Contains(b);
}

void StageManager::Join(const WindowItem& lead, const WindowItem& other, const GUID& desktop) {
    if (!state_ || desktop == GUID{} || !lead.monitor || lead.monitor != other.monitor ||
        (!lead.processId && lead.exePath.empty()) || (!other.processId && other.exePath.empty()) ||
        Together(lead, other, desktop)) return;
    auto& groups = state_->groups;
    auto a = state_->Find(lead, desktop);
    auto b = state_->Find(other, desktop);
    if (a == groups.end() && b == groups.end())
        groups.push_back({{lead.monitor, desktop}, {AppKey(lead), AppKey(other)}});
    else if (a == groups.end()) b->members.emplace_back(lead);
    else if (b == groups.end()) a->members.emplace_back(other);
    else {
        a->members.insert(a->members.end(), b->members.begin(), b->members.end());
        groups.erase(b);
    }
    state_->last = nullptr;
}

void StageManager::Separate(const WindowItem& item, const GUID& desktop) {
    if (!state_) return;
    const auto group = state_->Find(item, desktop);
    if (group == state_->groups.end()) return;
    std::erase_if(group->members, [&](const auto& app) { return app.Is(item); });
    if (group->members.size() < 2) state_->groups.erase(group);
    state_->last = nullptr;
}

void StageManager::DesktopResults::Observe() {
    if (waiting.empty()) return;
    const auto now=GetTickCount64();
    std::erase_if(waiting,[&](const Ticket& t){
        if (ThreadOf(t.hwnd,t.pid)!=t.thread || !IsWindowVisible(t.hwnd)) ++superseded;
        else if (IsIconic(t.hwnd)) ++confirmed;
        else if (GetForegroundWindow()==t.hwnd) ++superseded;
        else if (now-t.sent>=350) ++unconfirmed;
        else return false;
        return true;
    });
}

bool StageManager::ParkDesktop(std::span<const WindowItem> current, HMONITOR monitor,
                               const GUID& desktop, HWND desktopWindow, ReadFocus foreground,DesktopResults* results) {
    if (!state_ || !monitor || desktop==GUID{} || !desktopWindow || !foreground) return false;
    if (current.empty()) {
        if (results) ++results->empty;
        return false;
    }
    if (foreground()!=desktopWindow ||
        std::ranges::find(current,desktopWindow,&WindowItem::handle)!=current.end()) return false;
    auto& state=*state_;
    const Scope scope{monitor,desktop};
    state.Prune();
    bool sent=false,visible=false;
    for (const auto& item:current) {
        if (item.monitor!=monitor) continue;
        visible|=!item.isMinimized;
        if (foreground()!=desktopWindow) break;
        if (!state.Park(item,scope,desktopWindow,foreground,true)) continue;
        sent=true;
        if (results) {
            const auto& p=state.parked.at(item.handle);
            results->waiting.push_back({item.handle,p.pid,p.thread,p.sent});
            ++results->submitted;
        }
    }
    if (results && !sent) {
        if (visible) ++results->skipped;
        else ++results->empty;
    }
    // 用户点回原应用也算一次切换，需要同时还原同屏的组合窗口。
    if (sent && state.scope==scope) state.last=nullptr;
    return sent;
}

bool StageManager::ShowDesktop(std::span<const WindowItem> items,const GUID& desktop,DesktopResults& results) {
    if (!state_ || desktop==GUID{}) return false;
    auto& state=*state_;
    state.Prune();
    bool sent=false;
    for (const auto& item:items) {
        if (!item.monitor) continue;
        // 用户主动点击程序坞，前台会在第一扇窗口收起时切换。逐扇重新核对当前桌面。
        if (!state.Park(item,{item.monitor,desktop},nullptr,nullptr,true)) continue;
        const auto& record=state.parked.at(item.handle);
        results.waiting.push_back({item.handle,record.pid,record.thread,record.sent});
        ++results.submitted;
        sent=true;
    }
    if (sent) {
        state.last=state.single=nullptr;
        if (const auto shell=GetShellWindow()) SetForegroundWindow(shell);
    }
    return sent;
}

void StageManager::EndTraySwitch() {
    if (!state_) return;
    state_->trayOrigins.clear();
    state_->trayUntil=0;
}

void StageManager::BeginTraySwitch(std::span<const WindowItem> current,const GUID& desktop) {
    EndTraySwitch();
    if (!state_ || desktop==GUID{}) return;
    auto& state=*state_;
    for (const auto& w:current) {
        if ((!w.isActive && !w.stillOnStage) || w.isMinimized || !w.monitor) continue;
        if (const auto thread=ThreadOf(w.handle,w.processId))
            state.trayOrigins.push_back({w.handle,w.processId,thread,{w.monitor,desktop}});
    }
    state.trayUntil=GetTickCount64()+1500;
}

void StageManager::Focus(const std::vector<WindowItem>& current, HWND target, const GUID& desktop,
                         ReadFocus foreground) {
    if (!state_ || !target || !foreground || foreground() != target || IsIconic(target)) return;
    auto& state = *state_;
    const auto lead = std::ranges::find(current, target, &WindowItem::handle);
    // 独立应用从托盘还原时可能临时置顶。它可以成为切换目标，但不主动收起置顶窗口。
    const bool tray=GetTickCount64()<state.trayUntil;
    if (lead == current.end() || !lead->monitor || !ThreadOf(target, lead->processId) ||
        !Ordinary(target,tray)) return;
    const Scope scope{lead->monitor, desktop};
    if (!state.InScope(target, scope, true)) return;
    const bool switched=state.last!=target || state.scope!=scope;
    state.scope=scope;
    state.Prune();

    // 非前台的新窗口、标题更新和缩放通知不构成切换，不能因此收起用户的新窗口。
    if (!switched) {
        if (tray) {
            // 主窗口获焦时，原应用可能仍被临时弹窗禁用。只补做本次点击前的前台，
            // 不收起之后新开的窗口，也不重复还原已经单独选取的同组窗口。
            std::erase_if(state.trayOrigins,[&](const State::TrayOrigin& old) {
                if (old.scope!=scope || old.window==target) return false;
                const auto it=std::ranges::find(current,old.window,&WindowItem::handle);
                if (it==current.end() || it->processId!=old.pid || it->monitor!=scope.monitor ||
                    ThreadOf(old.window,old.pid)!=old.thread || it->isMinimized || Together(*lead,*it,desktop))
                    return true;
                return state.Park(*it,scope,target,foreground,false);
            });
        }
        return;
    }
    const bool single=state.single==target && state.singlePid==lead->processId;
    // 短暂失焦可能中断同组处理，只有整次遍历完成后才能去重相同的前台通知。
    state.last=nullptr;
    for (const auto& item : current) {
        if (item.monitor != scope.monitor) continue;
        HWND window = item.handle;
        if (foreground() != target) return;
        if (Together(*lead, item, desktop)) {
            if (single && window!=target && SameApp(*lead,item)) continue;
            const auto held = state.parked.find(window);
            const bool ours = held != state.parked.end() && held->second.scope == scope &&
                              held->second.pid==item.processId;
            if (ours && !held->second.inherited && held->second.phase != Parked::Restoring) {
                if (window == target) {
                    CancelPendingMinimize(item,desktop);
                }
                else if (state.CanRestore(window, held->second) && foreground() == target &&
                         State::Restore(window, held->second))
                    held->second.Reverse(Parked::Restoring);
            }
            continue;
        }
        state.Park(item,scope,target,foreground,false);
    }
    if (foreground()==target) {
        state.last=target;
        state.single=nullptr;
    }
}

} // namespace lume
