#pragma once

#include "WindowService.h"
#include <chrono>
#include <map>
#include <set>
#include <string_view>

namespace lume {
struct Button;
struct Model;
struct Layout;

class DockAlertService {
public:
    using Time=std::chrono::steady_clock::time_point;
    struct Source {
        WindowItem item;
        HWND root{},owner{};
    };
    struct Arrival {
        long long toast{},badge{},expiry{};
    };
    struct IgnoreCase {
        bool operator()(const std::wstring& a,const std::wstring& b) const;
    };
    using Snapshot=std::map<std::wstring,Arrival,IgnoreCase>;
    struct Frame {
        bool changed{},moving{};
        Time wake{};
    };

    DockAlertService();
    ~DockAlertService();
    void Start(HWND board);
    void Stop();
    bool Running() const {return board_!=nullptr;}
    UINT ShellMessage() const {return shellMessage_;}
    void Refresh();
    bool Receive(const Model&,Time now);
    static Source Inspect(const Model&,HWND);
    static bool Badge(std::string_view xml);
    static bool Matches(std::wstring_view id,std::wstring_view appId,std::wstring_view path);
    static double Bounce(double elapsedSeconds);

    // 只有主线程更新提醒。源窗口、通知时间和动画时钟分离，方便重放事件。
    bool Shell(const Model&,WPARAM code,const Source& source,const Source& foreground,Time now);
    bool Observe(const Model&,const Snapshot&,const Source& foreground,Time now);
    bool Click(const Model&,const Button&);
    void Reconcile(const Model&);
    Frame Apply(const Model&,Layout&,Time now,bool animations);

private:
    struct Watcher;
    std::unique_ptr<Watcher> watcher_;
    HWND board_{};
    UINT shellMessage_{};
    struct Entry {
        WindowItem target;
        std::optional<Time> start;
        Time lastFlash{};
        long long confirmed{};
        std::set<std::wstring,IgnoreCase> badges;
        bool unread{},animate{};
        bool Active() const {return unread || !badges.empty();}
    };
    std::vector<Entry> entries_;
    Snapshot seen_;
    std::set<std::wstring,IgnoreCase> pendingBadges_;
    bool initialized_{};
    long long startTime_{};
    unsigned retries_{};
    bool Raise(const WindowItem&,Time now,Arrival event,std::wstring_view id={},bool silent=false);
    bool Clear(const WindowItem&);
};
} // namespace lume
