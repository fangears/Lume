#pragma once
#include "Model.h"

namespace lume {
// 与布局文件中的 Off 记录及本机操作入口共享名称，新增开关时只需登记一次。
struct Preference {const wchar_t* name;bool Model::*value;const wchar_t* label;};
inline constexpr Preference preferences[]{
    {L"showDock",&Model::showDock,L"显示底部程序坞"},
    {L"showMenuBar",&Model::showMenuBar,L"显示顶部状态栏"},
    {L"dockScreens",&Model::dockScreens,L"显示其他屏幕上的应用"},
    {L"dockDesktops",&Model::dockDesktops,L"显示其他虚拟桌面上的应用"},
    {L"dockMagnify",&Model::dockMagnify,L"悬停放大"},
    {L"stageAnimations",&Model::stageAnimations,L"台前调度动画"},
    {L"parkOnDesktop",&Model::parkOnDesktop,L"点按桌面收起窗口"},
    {L"zoneCounts",&Model::zoneCounts,L"显示分区项目数量"},
    {L"autoUpdate",&Model::autoUpdate,L"自动检查更新"},
    {L"missionMotion",&Model::missionMotion,L"调度中心动画"},
    {L"missionPinned",&Model::missionPinned,L"程序坞显示调度中心"},
    {L"missionGestures",&Model::missionGestures,L"四指触控板手势"},
    {L"genieEffect",&Model::genieEffect,L"最小化时使用神奇效果"},
    {L"tabPreviews",&Model::tabPreviews,L"浏览器标签页预览"}
};
// 这些字段使用布局文件头和 ZoneMode 单独保存。
inline constexpr Preference layoutFlags[]{
    {L"hideTaskbar",&Model::hideTaskbar,L"隐藏系统任务栏"},
    {L"showZones",&Model::showZones,L"显示桌面分区"},
    {L"autoZones",&Model::autoZones,L"按类型自动分类"},
    {L"stageMode",&Model::stageMode,L"开启台前调度"}
};
} // namespace lume
