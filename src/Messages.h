#pragma once
#include <windows.h>

namespace lume {

// 主窗口（board_）及应用内部使用的 WM_APP 消息编号集中声明，避免跨文件重复定义或编号冲突。
// 独立子模块使用的专用消息（如 UpdateService::changed、missionDone、previewPicked、FrameClock::Pulse）
// 仍保留在各自头文件中，并在此预留对应槽位与编译期断言。
inline constexpr UINT openBoard=WM_APP+1;
inline constexpr UINT quit=WM_APP+2;
inline constexpr UINT openRail=WM_APP+3;
inline constexpr UINT filesChanged=WM_APP+4;
inline constexpr UINT filesReady=WM_APP+5;
inline constexpr UINT trayCallback=WM_APP+6;
inline constexpr UINT spaceChanged=WM_APP+7;
inline constexpr UINT barChanged=WM_APP+8;
inline constexpr UINT diagnose=WM_APP+10;
inline constexpr UINT nameDone=WM_APP+11;
inline constexpr UINT downloadsReady=WM_APP+13;
inline constexpr UINT glassReady=WM_APP+14;
inline constexpr UINT trayChanged=WM_APP+15;
inline constexpr UINT trayInvalidated=WM_APP+16;
inline constexpr UINT setReserve=WM_APP+17;
inline constexpr UINT barShown=WM_APP+18;
inline constexpr UINT pinIconsReady=WM_APP+19;
inline constexpr UINT openSettings=WM_APP+20;
inline constexpr UINT showNameInput=WM_APP+21; // 分区命名对话框专用
inline constexpr UINT updateChanged=WM_APP+22; // 与 UpdateService::changed 一致
inline constexpr UINT taskMenuReady=WM_APP+23;
// WM_APP+24: missionDone (MissionControl.h)
inline constexpr UINT windowIconsReady=WM_APP+25;
inline constexpr UINT touchpadEvent=WM_APP+26;
// WM_APP+27: previewPicked (DockPreview.h)
inline constexpr UINT tabsReady=WM_APP+28;
inline constexpr UINT statusChanged=WM_APP+29;
inline constexpr UINT agentConfirm=WM_APP+30;
inline constexpr UINT resetDefaults=WM_APP+31;
inline constexpr UINT dockAlertChanged=WM_APP+32;
// WM_APP+50: FrameClock::Pulse (FrameClock.h)

} // namespace lume
