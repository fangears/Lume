#pragma once
#include "MissionView.h"
#include "Motion.h"

namespace lume {
inline constexpr UINT missionDone=WM_APP+24;

class MissionControl final {
public:
    struct Choice {
        HWND window{};
        DWORD pid{},thread{};
        bool selected{};
        bool Valid() const;
    };
    MissionControl();
    ~MissionControl();
    MissionControl(const MissionControl&)=delete;
    MissionControl& operator=(const MissionControl&)=delete;

    bool Show(HWND owner,const Model&,const DockPalette&,MissionScope,bool animate);
    bool Active() const {return session_!=nullptr;}
    bool Moving() const;
    MissionScope Scope() const;
    void SetScope(MissionScope scope);
    void CheckSources();
    void Tick(Clock::time_point now);
    // 取消或选中后由主窗口处理结果。过期的通知不能关掉新一轮预览。
    bool Pending(WPARAM token) const;
    Choice Close(bool restore=false);
private:
    struct Session;
    std::unique_ptr<Session> session_;
    UINT_PTR generation_{};
};
} // namespace lume
