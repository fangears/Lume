#pragma once
#include "DockGlass.h"
#include "SettingsAgent.h"
#include "Services/Update.h"
#include "Services/TouchpadGesture.h"
#include <optional>

namespace lume {

// 设置页仅在打开时构造。绘制与命中共用逻辑坐标，更新进度来自服务的状态快照。
struct SettingsView {
    enum class Page { Dock,Stage,Zones,Mission,Agent,Updates };
    static constexpr int pageCount=static_cast<int>(Page::Updates)+1;
    static constexpr int navCount=pageCount+1; // 页面与固定在侧栏底部的项目链接
    enum class Option {
        Navigate, Project, Dock, MenuBar, AutoZones, Screens, Desktops, DockBackground, DockZoom, Magnify, SystemBar, TabPreviews,
        Stage, StageMotion, DesktopTap, Position, Reserve, RetryReserve,
        Zones, Appearance, ZoneDensity, Counts, Manage, NewZone, ArrangeZones, Genie, MissionKey, MissionPinned, MissionGestures, MissionMotion, TryMission,
        CopyAgentPrompt, AutoStart, AutoUpdate, CheckUpdate, InstallUpdate, CancelUpdate, ReleaseNotes,
        OpenSetup, ResetDefaults, ResetAll, ExportDiagnostics, FinishSetup, EnterSettings
    };
    struct Row {
        Box area;
        Option option{};
        int index{};
        std::wstring name,detail;
        bool checked{},enabled{true};
        StageSide side{};
        bool operator==(const Row&) const=default;
    };
    struct Group {Box area;std::wstring title;};
    Page page{Page::Dock};
    bool setupMode{};
    SettingsAgent agent;
    std::vector<std::wstring> agentLines;
    UpdateStatus update;
    std::optional<bool> autoStart;
    bool autoStartError{};
    bool safeMode{};
    std::vector<Row> rows;
    std::vector<Group> groups;
    Box hero;
    int width{},height{},sidebar{},scroll{},limit{},wheel{},hot{-1},pressed{-1},focus{-1};
    int thumbOffset{-1};
    bool tracking{},keyboard{},dark{};
    int recording{-1};
    std::wstring keyError;
    std::array<bool,2> keyUnavailable{};
    TouchpadGesture::Status touchpad{TouchpadGesture::Status::Off};
    int NavRows() const {return setupMode?0:navCount;}
    void EndRecording() {recording=-1;keyError.clear();}
    void Navigate(Page target) {
        EndRecording();
        setupMode=false;
        agent.feedback=SettingsAgent::Feedback::Idle;
        page=target;
        focus=static_cast<int>(target);
        scroll=wheel=0;
    }
    void EnterSetup() {
        EndRecording();
        setupMode=true;
        agent.feedback=SettingsAgent::Feedback::Idle;
        focus=0;
        scroll=wheel=0;
        hot=pressed=-1;
    }
    void Arrange(const Model&,int w,int h,int dpi=96,FontCache* fonts=nullptr);
    int Hit(POINT client) const;
    bool Scroll(int amount);
    Box Scrollbar() const;
    bool Focus(int next);
    void Draw(HDC dc,int dpi,const Model&,HICON logo,FontCache&,DockPalette&);
private:
    UpdatePhase lastPhase_{};
    std::optional<bool> lastAutoStart_;
    bool lastAutoStartError_{};
    int logoSize_{};
    std::wstring agentLineCommand_;
    int agentLineSpan_{},agentLineDpi_{};
    std::unique_ptr<HICON__,decltype(&DestroyIcon)> logo_{nullptr,DestroyIcon};
};
} // namespace lume
