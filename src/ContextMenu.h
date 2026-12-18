#pragma once
#include "Model.h"

namespace lume::menu {
// 命令与参数分离，长窗口列表或分区编号不会与另一组命令重叠。
enum class Command {
    Separator, Window, Minimize, Group, Separate, Reveal, Open,
    Heading, Document, Launch, NewWindow, PrivateWindow, EndTask, CloseWindow, CloseAll,
    Add, Arrange, FoldAll, UnfoldAll, Locate, Rename, Remove, Fold, ZoneTo, Automatic, Stacks, ZoneAppearance, ZoneDensity,
    ZoneActions, ZoneSettings, RestoreCategory, SortBy, SortDirection,
    Personal, Downloads, Pictures, Documents, OpenDesktop, Trash, Recent, Start,
    ToggleRail, ToggleStage, ReserveMenu, ReserveScreen, PositionMenu, PositionAuto, PositionLeft, PositionRight,
    Control, QuickSettings, Settings, Exit, Clock, DateSettings, Today, TaskbarSettings,
    SystemBar, Background, Overflow, RefreshTray, NativeTray, Pin, Unpin, MissionSettings, HideMission
};
struct Entry {
    Command command{};
    std::wstring label;
    int index{};
    bool checked{},enabled{true};
    std::vector<Entry> children;
};
struct Selection {
    View view{};
    Button button{};
    int zone{};
    bool appMenu{},canGroup{},together{},railOpen{},canExpand{};
    int screen{-1};
    int renaming{};
};
std::vector<Entry> Build(const Model& model,const Selection& selection);
} // namespace lume::menu
