#include "StageManager.h"
#include "WindowCommand.h"
#include "Dpi.h"
#include "SnapLayout.h"

#include <dwmapi.h>
#include <shobjidl.h>
#include <shellscalingapi.h>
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

struct Member {
    HWND window;
    DWORD pid,thread;
    explicit Member(const WindowItem& item) : window(item.handle),pid(item.processId),
        thread(item.threadId?item.threadId:GetWindowThreadProcessId(window,nullptr)) {}
    bool Is(const WindowItem& item) const {
        return window==item.handle && pid==item.processId && (!item.threadId || thread==item.threadId);
    }
};

struct Scope {
    HMONITOR monitor{};
    GUID desktop{};
    bool operator==(const Scope&) const = default;
};

struct Group {
    Scope scope;
    std::vector<Member> members;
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

// 枚举和投递之间即使碰到同一进程复用句柄，旧快照也不能操作新线程的窗口。
DWORD ThreadOf(const WindowItem& item) {
    const auto actual=ThreadOf(item.handle,item.processId);
    return item.threadId && actual!=item.threadId?0:actual;
}

StageManager::DecisionLogger gDecisionLogger{};

bool Ordinary(HWND window,bool allowTopmostLead=false,const char** reason=nullptr) {
    auto reject=[&](const char* why) {
        if (reason) *reason=why;
        return false;
    };
    const auto style = GetWindowLongPtrW(window, GWL_STYLE);
    const auto extra = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (!(style & WS_MINIMIZEBOX)) return reject("no_minimizebox");
    if (style & (WS_CHILD | WS_DISABLED)) return reject("child_or_disabled");
    if (extra & WS_EX_TRANSPARENT) return reject("transparent_overlay");
    if (extra & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_DLGMODALFRAME)) return reject("tool_or_nonactive");
    if ((extra & WS_EX_TOPMOST) && (!allowTopmostLead || !(style & (WS_THICKFRAME | WS_CAPTION)))) return reject("topmost");
    if (GetWindow(window, GW_OWNER)) return reject("owned_window");
    if (!IsWindowVisible(window) || IsHungAppWindow(window)) return reject("invisible_or_hung");
    // 无标题栏且无缩放边框的纯弹出条（如录屏工具栏、轻浮窗）未声明应用窗时不参与台前调度。
    if ((style & WS_POPUP) && !(style & (WS_CAPTION | WS_THICKFRAME)) && !(extra & WS_EX_APPWINDOW))
        return reject("popup_floating");
    // 完全透明的分层辅助窗对用户不可见，不能触发切走当前前台应用。
    if (extra & WS_EX_LAYERED) {
        BYTE alpha = 255;
        DWORD flags{};
        if (GetLayeredWindowAttributes(window, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0)
            return reject("alpha_zero");
    }
    // 排除系统或应用遮蔽的不可见窗（最小化 UWP 窗口的壳层遮蔽允许保留用于还原）。
    DWORD cloaked{};
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) {
        if (!IsIconic(window) || cloaked != DWM_CLOAKED_SHELL) return reject("cloaked");
    }
    HWND popup = GetLastActivePopup(window);
    if (popup && popup != window && IsWindowVisible(popup)) return reject("active_popup");
    wchar_t name[128];
    if (!GetClassNameW(window, name, static_cast<int>(std::size(name))) || std::wstring_view(name) == L"#32770")
        return reject("dialog");
    return true;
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
                 RequestWindowShow({it->handle,it->pid,it->thread},SW_SHOWNOACTIVATE,manager.Get())) first=it->handle;
        }
        std::erase_if(held_,[&](const Entry& e){return e.desktop==desktop;});
    } else if (action==DesktopAction::RestoreAll) {
        // 仅在所有应用已经最小化且用户明确选择了“还原全部”时才走这里。
        if (!std::ranges::all_of(items,&WindowItem::isMinimized)) return false;
        for (auto it=items.rbegin();it!=items.rend();++it) {
            const auto thread=ThreadOf(*it);
            if (thread && IsIconic(it->handle) && OnSpace(manager.Get(),it->handle,desktop) &&
                RequestWindowShow({it->handle,it->processId,thread},SW_SHOWNOACTIVATE,manager.Get()))
                first=it->handle;
        }
    } else {
        for (const auto& item:items) {
            auto h=item.handle;
            if (item.isMinimized || IsIconic(h)) continue;
            auto thread=ThreadOf(item);
            if (thread && OnSpace(manager.Get(),h,desktop) && !IsIconic(h) &&
                RequestWindowShow({h,item.processId,thread},SW_SHOWMINNOACTIVE,manager.Get())) {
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
               ThreadOf(item)==e.thread;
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
        return RequestWindowShow({e.handle,e.pid,e.thread},SW_SHOWNOACTIVATE,manager.Get());
    });
}

struct StageManager::State {
    Microsoft::WRL::ComPtr<IVirtualDesktopManager> manager;
    std::vector<Group> groups;
    std::unordered_map<HWND, Parked> parked;
    WindowIdentity last{};
    Scope scope{};
    struct TrayOrigin { HWND window; DWORD pid,thread; Scope scope; };
    std::vector<TrayOrigin> trayOrigins;
    ULONGLONG trayUntil{};
    struct Snapped {
        Scope scope;
        DWORD pid,thread;
        ULONGLONG group;
        RECT frame;
    };
    std::unordered_map<HWND,Snapped> snapped;
    ULONGLONG serial{};
    std::vector<HWND> awaitingPartner;
    HWND snapTarget{};
    ULONGLONG snapUntil{},lastGroup{};
    struct RestoreCheck {
        ULONGLONG group{},due{};
        bool retried{};
    } restoreCheck;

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

    void Prune(std::span<WindowItem> snapshot={}) {
        for (auto& group:groups) {
            std::erase_if(group.members,[&](const Member& m) {
                return !m.thread || ThreadOf(m.window,m.pid)!=m.thread ||
                    MonitorFromWindow(m.window,MONITOR_DEFAULTTONEAREST)!=group.scope.monitor;
            });
        }
        std::erase_if(groups,[](const Group& group){return group.members.size()<2;});
        std::erase_if(parked, [&](auto& pair) {
            auto& [window, record] = pair;
            if (ThreadOf(window,record.pid)!=record.thread || !IsWindowVisible(window)) return true;
            // 显示器断开或句柄重分配后，已最小化窗口会被系统迁到存活屏幕；同步更新归属以便退出时还原。
            MONITORINFO mi{sizeof(mi)};
            if (!GetMonitorInfoW(record.scope.monitor,&mi)) {
                if (const auto migrated=MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST))
                    record.scope.monitor=migrated;
            }
            // 异步还原可能在枚举与这里之间完成。用同一份最小化读数更新快照和归属，
            // 避免刚清掉收起记录，就把旧快照中的最小化误当成用户主动拆组。
            const bool iconic=IsIconic(window)!=FALSE;
            if (!snapshot.empty()) {
                const auto item=std::ranges::find(snapshot,window,&WindowItem::handle);
                if (item!=snapshot.end() && item->processId==record.pid &&
                    (!item->threadId || item->threadId==record.thread)) item->isMinimized=iconic;
            }
            return record.Released(iconic);
        });
    }

    void CheckPartners(std::span<const WindowItem> items) {
        const auto lead=std::ranges::find_if(items,[](const auto& w){return w.isActive && !w.isMinimized;});
        const auto active=lead==items.end()?snapped.end():snapped.find(lead->handle);
        const auto id=active==snapped.end()?0:active->second.group;
        if (!id || restoreCheck.group!=id) restoreCheck={};
        if (!id) return;
        const auto missing=[&](const WindowItem& w) {
            if (!w.isMinimized || !w.stageParked) return false;
            const auto it=snapped.find(w.handle);
            return it!=snapped.end() && it->second.group==id;
        };
        if (std::ranges::none_of(items,missing)) {restoreCheck={};return;}
        const auto now=GetTickCount64();
        if (!restoreCheck.group) restoreCheck={id,now+360};
        if (!restoreCheck.retried || now<restoreCheck.due) return;
        // 只要一扇在前台，整组就没有侧栏入口。补发一次仍未恢复时单列缺失的
        // 窗口，保留收起记录，允许用户重试。已经正常还原的成员不受影响。
        for (const auto& w:items) if (missing(w)) snapped.erase(w.handle);
        restoreCheck={};
    }

    void KeepSnaps(const Scope& expected,std::vector<snap::Pane>& panes,RECT work,int scale) const {
        struct Layout {
            std::vector<snap::Pane> present;
            bool missing{},changed{},keep{};
        };
        std::unordered_map<ULONGLONG,Layout> layouts;
        for (const auto& [h,record]:snapped) {
            if (record.scope!=expected) continue;
            auto& layout=layouts[record.group];
            const auto pane=std::ranges::find(panes,h,&snap::Pane::window);
            if (pane==panes.end()) layout.missing=true;
            else if (!EqualRect(&pane->frame,&record.frame)) layout.changed=true;
            else layout.present.push_back(*pane);
        }
        for (auto& [id,layout]:layouts) {
            // 成员尚未收齐或还原完时不借用别组的窗口补位。完整且未移动的布局也无需
            // 重新配对，否则还原到同一位置的单窗会把原组另一半带走。仍留有空位的
            // 三栏和四格布局继续参与匹配，以便接入贴靠助手选中的下一个成员。
            layout.keep=layout.missing || (!layout.changed && layout.present.size()>=2 &&
                                         snap::Complete(layout.present,work,scale));
        }
        std::erase_if(panes,[&](const snap::Pane& p) {
            const auto it=snapped.find(p.window);
            return it!=snapped.end() && it->second.scope==expected && layouts.at(it->second.group).keep;
        });
    }

    void TrackSnaps(std::span<WindowItem> items,const GUID& desktop) {
        awaitingPartner.clear();
        for (auto& item:items) {
            item.snapGroup=0;
            item.snapBounds={};
        }
        // 桌面切换中读不到归属时不做调度，也不清空刚收起的分屏记录。
        if (desktop==GUID{}) {restoreCheck={};return;}
        std::unordered_map<HMONITOR,std::vector<snap::Pane>> screens;
        std::erase_if(snapped,[&](const auto& pair) {
            const auto& [h,old]=pair;
            if (ThreadOf(h,old.pid)!=old.thread || !IsWindowVisible(h)) return true;
            const auto it=std::ranges::find(items,h,&WindowItem::handle);
            if (old.scope.desktop!=desktop) return it!=items.end();
            // 临时缺席快照不能等同于已经关闭。只保留仍属于原屏、原桌面的身份，
            // 没有重新枚举到之前，不给它绘制预览，也不向它投递操作。
            if (it==items.end()) return !InScope(h,old.scope) || (IsIconic(h) && !parked.contains(h));
            return it->processId!=old.pid || it->monitor!=old.scope.monitor ||
                   (it->isMinimized && !it->stageParked);
        });
        CheckPartners(items);
        for (auto& item:items) {
            if (item.isMinimized || item.stageParked || !item.monitor) continue;
            const Scope expected{item.monitor,desktop};
            const auto h=item.handle;
            const auto old=snapped.find(h);
            const bool known=old!=snapped.end() && old->second.scope==expected;
            auto pane=snap::Read(h,known);
            if (!pane || !ThreadOf(item) || !Ordinary(h) || !InScope(h,expected,true)) {
                if (known && !IsIconic(h) && (IsZoomed(h) || !InScope(h,expected))) snapped.erase(h);
                continue;
            }
            if (known) {
                // 系统还原后贴靠标志和隐形边框可能先后恢复。误差在一条边框以内时
                // 沿用原组的贴靠边界，避免临时重叠拆散原来共边的上下分屏。
                const auto& r=pane->frame;
                const auto& before=old->second.frame;
                const auto delta=std::max({std::abs(r.left-before.left),std::abs(r.top-before.top),
                                           std::abs(r.right-before.right),std::abs(r.bottom-before.bottom)});
                UINT mx=96,my=96;
                const int mdpi=item.monitor && SUCCEEDED(GetDpiForMonitor(item.monitor,MDT_EFFECTIVE_DPI,&mx,&my)) && mx
                    ?static_cast<int>(mx):static_cast<int>(dpi::Window(h));
                if (delta<=MulDiv(8,mdpi?mdpi:96,96)) {
                    pane->frame=before;
                    if (!pane->legacy) pane->arranged=true;
                } else if (!pane->arranged && !pane->legacy) {
                    snapped.erase(h);
                    continue;
                }
            }
            auto& panes=screens[item.monitor];
            if (item.isActive) panes.insert(panes.begin(),*pane);
            else panes.push_back(*pane);
        }
        for (auto& [screen,panes]:screens) {
            MONITORINFO info{sizeof(info)};
            if (!GetMonitorInfoW(screen,&info)) continue;
            UINT mx=96,my=96;
            const auto scale=SUCCEEDED(GetDpiForMonitor(screen,MDT_EFFECTIVE_DPI,&mx,&my)) && mx
                ?static_cast<int>(mx):static_cast<int>(dpi::Window(panes.front().window));
            KeepSnaps({screen,desktop},panes,info.rcWork,scale?scale:96);
            while (!panes.empty()) {
                const auto first=panes.front();
                // 两组窗口可以占用相同的分屏位置。切换前后层次变化不代表重新贴靠。
                if (const auto lead=snapped.find(first.window);lead!=snapped.end())
                    std::stable_partition(panes.begin()+1,panes.end(),[&](const auto& p) {
                        const auto peer=snapped.find(p.window);
                        return peer!=snapped.end() && peer->second.group==lead->second.group;
                    });
                const auto group=snap::Group(panes,first.window,info.rcWork,scale?scale:96);
                if (group.empty()) {
                    // 同组的另一扇若还在还原队列中，保留原有分屏。两者已经可见但不再
                    // 相邻则解除旧组合，避免把重新贴靠在同一位置的窗口当成分屏。
                    const auto old=snapped.find(first.window);
                    if (old!=snapped.end() && std::ranges::any_of(panes,[&](const auto& p) {
                        const auto peer=snapped.find(p.window);
                        return peer!=snapped.end() && peer!=old && peer->second.group==old->second.group;
                    })) snapped.erase(old);
                    if (first.arranged && !snapped.contains(first.window)) awaitingPartner.push_back(first.window);
                    panes.erase(panes.begin());
                    continue;
                }
                if (!snap::Complete(group,info.rcWork,scale)) awaitingPartner.push_back(first.window);
                // 同一组缩放或切换焦点不改变标识。只有新组合才分配新编号。
                const auto prior=snapped.find(first.window);
                auto id=prior==snapped.end()?0:prior->second.group;
                if (!id || std::ranges::any_of(group,[&](const auto& p) {
                    const auto it=snapped.find(p.window);
                    return it==snapped.end() || it->second.group!=id;
                }) || std::ranges::any_of(panes,[&](const auto& p) {
                    const auto it=snapped.find(p.window);
                    return it!=snapped.end() && it->second.group==id &&
                           std::ranges::find(group,p.window,&snap::Pane::window)==group.end();
                })) id=++serial;
                for (const auto& pane:group) {
                    const auto item=std::ranges::find(items,pane.window,&WindowItem::handle);
                    const auto thread=ThreadOf(*item);
                    if (!thread) continue;
                    snapped[pane.window]={{screen,desktop},item->processId,thread,id,pane.frame};
                }
                std::erase_if(panes,[&](const auto& p){
                    return std::ranges::find(group,p.window,&snap::Pane::window)!=group.end();
                });
            }
        }
        std::unordered_map<ULONGLONG,unsigned> counts;
        for (const auto& [h,old]:snapped) ++counts[old.group];
        std::erase_if(snapped,[&](const auto& pair){return counts[pair.second.group]<2;});
        for (auto& item:items) {
            const auto it=snapped.find(item.handle);
            if (it==snapped.end() || it->second.scope!=Scope{item.monitor,desktop} ||
                it->second.pid!=item.processId || (item.threadId && item.threadId!=it->second.thread)) continue;
            const auto& r=it->second.frame;
            item.snapGroup=it->second.group;
            item.snapBounds={r.left,r.top,r.right,r.bottom};
        }
    }

    bool Park(const WindowItem& item, const Scope& expected, HWND target,
              ReadFocus foreground, bool desktopClick) {
        const auto window=item.handle;
        if (window==target || item.monitor!=expected.monitor) return false;
        const auto thread=ThreadOf(item);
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
        if (!RequestWindowShow({window,item.processId,thread},SW_SHOWMINNOACTIVE,manager.Get())) return false;
        if (returning) held->second.Reverse(Parked::Minimizing);
        else parked[window]={item.processId,thread,expected,GetTickCount64()};
        return true;
    }

    bool CanRestore(HWND window, const Parked& record,bool current=false) const {
        return ThreadOf(window, record.pid) == record.thread && Ordinary(window) &&
               InScope(window, record.scope,current);
    }

    bool Restore(HWND window, const Parked& record) const {
        // 连续启用和关闭时，按同一消息队列的顺序抵消尚未完成的收起。
        // 确认收起后，用户自己展开过的窗口不再由本模块恢复。
        // 原前台也可能还没处理“显示桌面”的收起消息，归还时同样需要排队抵消。
        return (IsIconic(window) || record.Pending()) &&
               RequestWindowShow({window,record.pid,record.thread},SW_SHOWNOACTIVATE,manager.Get());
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

bool StageManager::Prepare(std::span<WindowItem> items,const GUID& desktop,HWND foreground,
                           DesktopResults& results) {
    if (!state_ || !state_->manager || desktop==GUID{}) return false;
    if (!foreground) {
        const bool anyVisible=std::ranges::any_of(items,[](const auto& item){return !item.isMinimized;});
        if (anyVisible) return false;
    } else if (foreground!=GetForegroundWindow()) return false;
    auto& state=*state_;
    MarkParked(items,desktop);
    std::unordered_map<HMONITOR,const WindowItem*> leads;
    for (const auto& item:items) {
        if (item.isMinimized && item.monitor && item.handle!=foreground) {
            // 仅启动时接入本桌面的普通窗口。无需投递最小化消息，也不算作待确认的收窗。
            const Scope scope{item.monitor,desktop};
            const auto thread=ThreadOf(item);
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
    state_->Prune(items);
    for (auto& item:items) {
        const auto held=state_->parked.find(item.handle);
        item.stageParked=held!=state_->parked.end() && held->second.pid==item.processId &&
            (!item.threadId || held->second.thread==item.threadId) &&
            held->second.scope==Scope{item.monitor,desktop} &&
            (item.isMinimized || held->second.phase==Parked::Minimizing);
    }
    state_->TrackSnaps(items,desktop);
}

void StageManager::Select(const WindowItem& target,std::span<const WindowItem> items,
                          const GUID& desktop) {
    if (!state_ || !target.monitor || !ThreadOf(target)) return;
    auto& state=*state_;
    const Scope scope{target.monitor,desktop};
    if (!state.InScope(target.handle,scope,true)) return;
    state.last={};
    if (!target.snapGroup) return;
    // 没有新窗口事件时，用户也可能再次点击上次未能还原的同一组。
    state.Prune();
    // 后排窗口先还原，主窗口由调用方最后激活。已列在程序坞的最小化窗口不跟随。
    for (const auto& item:items) {
        if (item.handle==target.handle || !Together(target,item,desktop) ||
            !ThreadOf(item)) continue;
        const auto held=state.parked.find(item.handle);
        if (held!=state.parked.end() && held->second.pid==item.processId && held->second.scope==scope) {
            auto& record=held->second;
            if (record.phase!=Parked::Restoring && state.CanRestore(item.handle,record,true) &&
                state.Restore(item.handle,record)) {
                record.Reverse(Parked::Restoring);
            }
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
        GetTickCount64()-it->second.sent<100 && ThreadOf(item)==it->second.thread;
}

void StageManager::RestoreSubmitted(const WindowItem& item,const GUID& desktop) {
    if (!state_) return;
    const auto it=state_->parked.find(item.handle);
    if (it==state_->parked.end()) return;
    auto& record=it->second;
    if (record.pid!=item.processId || record.scope!=Scope{item.monitor,desktop} ||
        ThreadOf(item)!=record.thread || !IsIconic(item.handle)) return;
    // 还原仍在目标线程的队列中。立即切到另一张卡片时，需要给主窗也补一条
    // 收起命令，防止迟到的还原只把一半分屏带到新窗口上方。
    record.Released(true);
    if (record.phase!=Parked::Restoring) record.Reverse(Parked::Restoring);
}

bool StageManager::CancelPendingMinimize(const WindowItem& item,const GUID& desktop) {
    if (!state_ || !item.handle || desktop==GUID{} || !item.monitor) return false;
    const auto it=state_->parked.find(item.handle);
    if (it==state_->parked.end()) return false;
    auto& record=it->second;
    if (record.phase!=Parked::Minimizing || !record.Pending() || record.pid!=item.processId ||
        record.scope!=Scope{item.monitor,desktop} || (item.threadId && record.thread!=item.threadId) || IsIconic(item.handle) ||
        !state_->CanRestore(item.handle,record,true)) return false;
    // 最小化已投递但对方的消息队列还未处理。按同一队列的顺序抵消，
    // 不能晚些再夺回焦点，也不能碰用户手动最小化的其他窗口。
    if (!RequestWindowShow({item.handle,record.pid,record.thread},SW_SHOWNOACTIVATE,state_->manager.Get())) return false;
    record.Reverse(Parked::Restoring);
    return true;
}

bool StageManager::Together(const WindowItem& a, const WindowItem& b, const GUID& desktop) const {
    if (!a.monitor || a.monitor != b.monitor) return false;
    if (a.snapGroup || b.snapGroup) {
        const auto matches=[&](const WindowItem& item) {
            const auto found=state_->snapped.find(item.handle);
            return found!=state_->snapped.end() && found->second.scope==Scope{item.monitor,desktop} &&
                   found->second.pid==item.processId && found->second.group==item.snapGroup &&
                   (!item.threadId || found->second.thread==item.threadId);
        };
        return state_ && SameStageCard(a,b) && matches(a) && matches(b);
    }
    if (SameStageCard(a,b)) return true;
    if (!state_) return false;
    const auto group = state_->Find(a, desktop);
    return group != state_->groups.end() && group->Contains(b);
}

void StageManager::Join(const WindowItem& lead, const WindowItem& other, const GUID& desktop) {
    if (!state_ || desktop == GUID{} || !lead.monitor || lead.monitor != other.monitor || lead.snapGroup || other.snapGroup ||
        !lead.handle || !other.handle || !lead.processId || !other.processId ||
        Together(lead, other, desktop)) return;
    auto& groups = state_->groups;
    auto a = state_->Find(lead, desktop);
    auto b = state_->Find(other, desktop);
    if (a == groups.end() && b == groups.end())
        groups.push_back({{lead.monitor, desktop}, {Member(lead), Member(other)}});
    else if (a == groups.end()) b->members.emplace_back(lead);
    else if (b == groups.end()) a->members.emplace_back(other);
    else {
        a->members.insert(a->members.end(), b->members.begin(), b->members.end());
        groups.erase(b);
    }
    state_->last={};
}

size_t StageManager::ManualGroup(const WindowItem& item,const GUID& desktop) const {
    // 只在当前快照内比较编号，不将临时分组写入个人配置。
    if (!state_ || item.snapGroup) return 0;
    const auto group=state_->Find(item,desktop);
    return group==state_->groups.end()?0:size_t(group-state_->groups.begin())+1;
}

void StageManager::Separate(const WindowItem& item, const GUID& desktop) {
    if (!state_) return;
    const auto group = state_->Find(item, desktop);
    if (group == state_->groups.end()) return;
    std::erase_if(group->members, [&](const auto& app) { return app.Is(item); });
    if (group->members.size() < 2) state_->groups.erase(group);
    state_->last={};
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
    if (sent && state.scope==scope) state.last={};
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
        state.last={};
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
        if (w.isMinimized || !w.monitor) continue;
        const bool paired=w.snapGroup && std::ranges::any_of(current,[&](const auto& other) {
            return SameStageCard(w,other) && (other.isActive || other.stillOnStage) && !other.isMinimized;
        });
        if (!w.isActive && !w.stillOnStage && !paired) continue;
        if (const auto thread=ThreadOf(w))
            state.trayOrigins.push_back({w.handle,w.processId,thread,{w.monitor,desktop}});
    }
    state.trayUntil=GetTickCount64()+1500;
}

UINT StageManager::SnapDelay() const {
    if (!state_) return 0;
    const auto now=GetTickCount64();
    auto due=state_->snapTarget && state_->snapUntil>now?state_->snapUntil:0;
    if (const auto next=state_->restoreCheck.due;next>now && (!due || next<due)) due=next;
    return static_cast<UINT>(due?due-now:0);
}

void StageManager::SetDecisionLogger(DecisionLogger logger) {
    gDecisionLogger = logger;
}

void StageManager::Focus(const std::vector<WindowItem>& current, HWND target, const GUID& desktop,
                         ReadFocus foreground) {
    if (!state_ || !target || !foreground || foreground() != target || IsIconic(target)) return;
    auto& state = *state_;
    const auto lead = std::ranges::find(current, target, &WindowItem::handle);
    // 独立应用从托盘还原时可能临时置顶。它可以成为切换目标，但不主动收起置顶窗口。
    const bool tray=GetTickCount64()<state.trayUntil;
    if (lead==current.end() || !lead->monitor) return;
    const auto thread=ThreadOf(*lead);
    const char* rejectReason=nullptr;
    if (!thread || !Ordinary(target,tray,&rejectReason)) {
        if (gDecisionLogger && rejectReason) gDecisionLogger("focus_reject",rejectReason);
        return;
    }
    const Scope scope{lead->monitor, desktop};
    if (!state.InScope(target, scope, true)) {
        if (gDecisionLogger) gDecisionLogger("focus_reject","out_of_scope");
        return;
    }
    const WindowIdentity identity{target,lead->processId,thread};
    const bool switched=state.last!=identity || state.scope!=scope || state.lastGroup!=lead->snapGroup;
    // 贴靠助手可能先激活新应用，随后才把它安排到余下的空间。只等尚未填满的
    // 贴靠窗口，普通应用切换及明确的托盘启动不受影响，同一目标不会连续推迟。
    const auto now=GetTickCount64();
    if (switched && !tray && !lead->snapGroup &&
        std::ranges::any_of(state.awaitingPartner,[&](HWND h){
            return h!=target && MonitorFromWindow(h,MONITOR_DEFAULTTONULL)==scope.monitor;
        })) {
        if (state.snapTarget!=target) {
            state.snapTarget=target;
            state.snapUntil=now+280;
        }
        if (now<state.snapUntil) return;
    }
    state.snapTarget=nullptr;
    state.scope=scope;
    state.Prune();
    auto& check=state.restoreCheck;
    const bool retry=check.group && check.group==lead->snapGroup && !check.retried && now>=check.due;
    if (retry) {
        check.retried=true;
        check.due=now+420;
    }

    // 非前台的新窗口、标题更新和缩放通知不构成切换，不能因此收起用户的新窗口。
    if (!switched && !retry) {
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
    // 短暂失焦可能中断同组处理，只有整次遍历完成后才能去重相同的前台通知。
    state.last={};
    for (const auto& item : current) {
        if (item.monitor != scope.monitor) continue;
        HWND window = item.handle;
        if (foreground() != target) return;
        if (Together(*lead, item, desktop)) {
            const auto held = state.parked.find(window);
            const bool ours = held != state.parked.end() && held->second.scope == scope &&
                              held->second.pid==item.processId;
            if (ours && !held->second.inherited && held->second.phase != Parked::Restoring) {
                if (window == target) {
                    CancelPendingMinimize(item,desktop);
                }
                else if (state.CanRestore(window, held->second) && foreground() == target &&
                         state.Restore(window, held->second))
                    held->second.Reverse(Parked::Restoring);
            }
            continue;
        }
        if (switched) state.Park(item,scope,target,foreground,false);
    }
    if (foreground()==target) {
        state.last=identity;
        state.lastGroup=lead->snapGroup;
    }
}

} // namespace lume
