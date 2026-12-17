# 微光桌面 (Lume)

[简体中文](README.md) · **Windows 10 and 11, 64-bit** · Chinese interface

Launch apps from a native dock on your primary monitor. Switch windows from live previews on each display and organize desktop files into collapsible zones without moving the originals.

**Source version 0.16.0** · [Window and tab previews, file menus and gestures in Chinese](docs/desktop-0.16.md) · [Split layouts](docs/desktop-0.15.md) · [Overview demo](docs/mission-0.14.mp4) · [Shortcut and gesture settings](docs/mission-0.16.png)

Each open window gets its own dock icon. Hover to preview a window or its browser tabs. Select a preview to switch directly to that window and tab. Lume keeps small images of previously viewed tabs in memory until you turn off tab previews or quit. Unseen tabs show their titles. Manually minimized windows also appear on the right at their original aspect ratio. Right-click a file in a zone for the Windows file menu or right-click empty space to manage the zone.

![Sample dock and tab previews using illustrative content](docs/dock-preview-0.16.png)

Each independent window gets its own sidebar card, even when several belong to the same app. Windows snapped together share a card. Click a pane to restore the whole layout and focus the window you chose. Each window keeps any profile icon supplied by the app.

Click the dock icon next to Start to see every window on the current desktop, including minimized ones. On a supported touchpad, spread four fingers to see all windows and pinch them together to exit. Right-click the icon to remove it or open settings. You can still use gestures and shortcuts when the icon is hidden. The defaults are `Ctrl + Alt + ↑`（摊开所有应用）for all apps and `Ctrl + Alt + ↓`（摊开当前应用）for the active app. Each running window keeps its white dot. When you minimize a window, it curves into its own restore tile. Click empty dock space to show the desktop. Drag any side or corner of an expanded zone to resize it, or drag its title to move it.

Click the Lume icon in the top bar on the desktop to open Settings. The window participates in the dock and Stage Manager until you close it. Lume checks each display’s reserved space after an update. [Two snapped layouts and two independent windows](docs/stage-cards-0.16.png) · [Retry a failed reservation](docs/reserve-0.13.1.png)

A fresh 0.16.0 profile enables all modules and starts Lume at sign-in for the current user. Existing profiles keep their preferences. Choose a transparent, frosted or solid background and set hover magnification under [程序坞与顶栏](docs/dock-0.16.png). Change sign-in behavior under [启动与更新](docs/startup-0.15.png). Right-click an app to request its Windows menu. Hold the Shift key to choose individual windows or manage dock pins in Lume’s [light](docs/task-menu.png) or [dark](docs/task-menu-night.png) menu. Windows 10 still needs testing on hardware. See the [trial and recovery guide](docs/desktop-0.13.md) and [desktop automation guide](docs/desktop-agent.md) in Chinese.

The downloads and quick start below cover the published 0.14.0 release for Windows 11.

**[Download 0.14.0 portable · no installation](https://github.com/fangears/Lume/releases/download/v0.14.0/Lume-0.14.0-Portable-x64.exe)** · [Installer](https://github.com/fangears/Lume/releases/download/v0.14.0/Lume-0.14.0-Setup-x64.exe) · [SHA-256 checksums](https://github.com/fangears/Lume/releases/download/v0.14.0/SHA256SUMS.txt) · [Releases](https://github.com/fangears/Lume/releases)

![Pin an app by dragging it across the dock divider, switch windows from the sidebar, then open Control Center and the calendar.](docs/motion.gif)

[60 fps video](https://github.com/fangears/Lume/raw/refs/heads/main/docs/motion.mp4) · [Desktop zones](docs/preview.png) · [Control Center](docs/control.png) · [Calendar](docs/calendar.png) · [Downloads](docs/downloads.png)

## 0.14.0 installation and first launch

Both [0.14.0 downloads](https://github.com/fangears/Lume/releases/tag/v0.14.0) include the same features. Run the portable executable directly or use the installer to add a Start menu shortcut and an uninstall entry for your Windows account.

**Upgrading from 0.11.0 or earlier?** Update manually this time. Quit Lume, then replace the portable executable or run the new installer. Both options preserve your settings.

<details>
<summary>Both downloads are unsigned. How do I verify my file?</summary>

Save the checksum list alongside the executable. Open PowerShell in that folder and run both commands. Compare the SHA-256 hash with the entry for the same filename, ignoring letter case. If the values differ, do not run the file.

```powershell
Get-FileHash -Path .\Lume-0.14.0-*-x64.exe -Algorithm SHA256 | Format-List Path, Hash
Get-Content -LiteralPath .\SHA256SUMS.txt
```

</details>

**Lume hides the Windows taskbar by default.** Right-click a blank area of the top bar and choose **设置…** to open [Settings](docs/settings.png). Under **程序坞与顶栏** (Dock and Top Bar), turn on **同时显示系统任务栏** (Show Windows taskbar). To quit and restore your desktop, click the Control Center icon next to the clock and select **退出微光并恢复系统桌面** at the bottom.

## 0.14.0 quick start

- **Dock** — By default, the dock groups windows from all monitors and virtual desktops under one icon per app. Hold Shift and right-click an icon to pick a window, pin the app (**常驻程序坞**) or unpin it (**取消常驻**). You can also drag an icon left of the divider and release when a green plus appears. Drag it back to the right to unpin it.
- **Stage Manager** — In Settings, open **台前调度** and turn on the switch with the same name. Open two different apps on one screen. Click a sidebar preview to bring an app forward and minimize the others on that screen. Hover over the thin strip at the screen edge to reveal a collapsed sidebar. Under **显示器** (Displays), choose **自动** (Auto), **左侧** (Left) or **右侧** (Right) per monitor. Turn off **预留空间** (Reserve space) on a secondary monitor to let maximized windows cover its sidebar.
- **Desktop zones** — Press `Ctrl + Alt + D` to toggle the organizer. Drag a zone by its title or resize it from any side or corner to [snap it into place](docs/zone-snap.png). Right-click a title to [create](docs/zone-new.png), [rename](docs/zone-rename.png), delete or sort a zone. Dragging files between zones keeps their paths intact. Choose **桌面分区设置…** to switch the [zone style](docs/zone-settings.png) from frosted glass to solid light or dark.
- **Top bar** — Tray icons collapse only when space runs out. Click the clock for the calendar or use Control Center to toggle Stage Manager and desktop zones. When Windows reports a [battery level](docs/battery.png), hover over the battery for charging and energy saver details or click it to open Windows power settings.
- **Software updates** — Right-click a blank area of the top bar and choose **设置… → [软件更新](docs/updates.png)** (Settings → Software Update). Lume checks every 24 hours by default. You can turn off automatic checks or check manually. When you confirm **更新并重启** (Update and Restart), Lume downloads and verifies the package for your edition, updates in place and restarts.

## Native implementation and performance

Lume uses C++ and Win32 with live previews from the Windows Desktop Window Manager. It redraws in response to events and stops requesting animation frames when motion ends.

[Stage Manager and dock animations (Chinese)](docs/animations.md) · [Performance measurements for 0.5.0 (Chinese)](docs/performance.md) · [Build and test instructions (Chinese)](docs/architecture.md#构建和打包) · [Report an issue](https://github.com/fangears/Lume/issues)

[Code signing policy](docs/code-signing.md) · [Privacy](docs/privacy.md) · © 2026 fangears · [Apache-2.0](LICENSE)
