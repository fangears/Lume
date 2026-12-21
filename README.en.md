# 微光桌面 (Lume)

[简体中文](README.md) · **Windows 10 and 11, 64-bit** · Chinese interface

Launch apps from a native dock on your primary monitor. Switch windows from live previews on each display and organize desktop files into collapsible zones without moving the originals.

**Source version 0.19.2** · [Dock status, sidebar scrolling and window restoration in Chinese](docs/desktop-0.17.md) · [Tab previews, file menus and gestures](docs/desktop-0.16.md) · [Split layouts](docs/desktop-0.15.md) · [Overview demo](docs/mission-0.14.mp4)

**Use a local agent.** Open **设置 → [智能体](docs/agent-0.18.png)** (Settings → Agent), then choose **复制提示词** (Copy prompt). Paste it into a trusted agent that can run commands on this computer and describe what you want it to do. The prompt includes the executable’s current path and the offline help command. Agents can preview plans for preferences, displays, pinned apps and desktop zones. Immediate actions such as activating a window take effect without a preview. See the [agent guide in Chinese](docs/desktop-agent.md).

**Keep just the dock.** Under [程序坞与顶栏](docs/dock-0.18.1.png) (Dock and Top Bar), enable **显示底部程序坞** (Show dock) and **隐藏系统任务栏** (Hide Windows taskbar), then turn off **显示顶部状态栏** (Show top bar). Bluetooth, network, volume, battery level when available, and the clock appear at the bottom right. Click network, volume or battery on either bar for [Windows Quick Settings](https://support.microsoft.com/en-us/windows/experience/personalization/customize-the-taskbar-in-windows). Click the group again to dismiss the panel, or right-click an indicator to open its settings page. Click the clock for the calendar or the up arrow for tray apps and Lume Control Center. If you keep the Windows taskbar visible, it handles these indicators.

![Dock and status area with sample apps and simulated battery and network readings](docs/status-0.18.1.png)

**Restore a window.** The dock uses Windows icons for File Explorer, Start, the window overview, Downloads and the Recycle Bin when available. Hover to [preview the app’s windows](docs/dock-preview-0.18.1.png) with their titles. Select **标签** (Tabs) in a browser window’s title row to [switch tabs](docs/dock-tabs-0.18.1.png). Each window has one place in the dock. When you minimize a window manually, its icon moves to the preview area on the right as a thumbnail. Windows bound to a pinned icon and the first File Explorer window keep their original icons. Click the thumbnail or icon to restore the window. If an elevated app refuses a window request, Lume can retry through that window’s system menu. Apps that hide in the tray still use their own tray controls.

**Find related windows.** Each display’s sidebar places windows from the same app next to each other and keeps a separate card for each independent window. Snapped windows share a card. Click a pane to restore the whole layout and focus the window you chose. The [arrows above and below the cards](docs/stage-scroll-0.17.png) show how many windows lie beyond each end. Click an arrow to scroll by one card or use the mouse wheel.

Click the dock icon next to Start to see every window on the current desktop, including minimized ones. On a supported touchpad, spread four fingers to see all windows and pinch them together to exit. Right-click the icon to remove it or open [shortcut and gesture settings](docs/mission-0.16.png). You can still use gestures and shortcuts when the icon is hidden. The defaults are `Ctrl + Alt + ↑`（摊开所有应用）for all apps and `Ctrl + Alt + ↓`（摊开当前应用）for the active app. Click empty dock space to show the desktop. Drag any side or corner of an expanded zone to resize it, or drag its title to move it. Right-click a file for the Windows file menu or right-click empty space to manage the zone.

Click the Lume icon in the top bar on the desktop to open Settings. The window participates in the dock and Stage Manager until you close it. Lume checks each display’s reserved space after an update. [Two snapped layouts and two independent windows](docs/stage-cards-0.16.png) · [Retry a failed reservation](docs/reserve-0.13.1.png)

A fresh 0.19.2 profile enables the dock, top bar and sign-in startup for the current user, with desktop zones and Stage Manager turned off by default. Existing profiles keep their preferences. A first-run setup wizard opens automatically and can be reopened or reset anytime under [启动与更新](docs/startup-0.15.png). **两栏背景** (Background for both bars) applies a transparent, frosted or solid background to the dock and status bar together. Change sign-in behavior under [启动与更新](docs/startup-0.15.png). Right-click an app to request its Windows menu. Hold the Shift key to choose individual windows or manage dock pins in Lume’s [light](docs/task-menu.png) or [dark](docs/task-menu-night.png) menu. Windows 10 still needs testing on hardware. See the [trial and recovery guide](docs/desktop-0.13.md) and [agent guide](docs/desktop-agent.md) in Chinese.

The downloads and quick start below cover the published 0.19.2 release for Windows 11.

**[Download 0.19.2 portable · no installation](https://github.com/fangears/Lume/releases/download/v0.19.2/Lume-0.19.2-Portable-x64.exe)** · [Installer](https://github.com/fangears/Lume/releases/download/v0.19.2/Lume-0.19.2-Setup-x64.exe) · [SHA-256 checksums](https://github.com/fangears/Lume/releases/download/v0.19.2/SHA256SUMS.txt) · [Releases](https://github.com/fangears/Lume/releases)

![Pin an app by dragging it across the dock divider, switch windows from the sidebar, then open Control Center and the calendar.](docs/motion.gif)

[60 fps video](https://github.com/fangears/Lume/raw/refs/heads/main/docs/motion.mp4) · [Desktop zones](docs/preview.png) · [Control Center](docs/control.png) · [Calendar](docs/calendar.png) · [Downloads](docs/downloads.png)

## 0.19.2 installation and first launch

Both [0.19.2 downloads](https://github.com/fangears/Lume/releases/tag/v0.19.2) include the same features. Run the portable executable directly or use the installer to add a Start menu shortcut and an uninstall entry for your Windows account.

**Upgrading from 0.11.0 or earlier?** Update manually this time. Quit Lume, then replace the portable executable or run the new installer. Both options preserve your settings.

<details>
<summary>Both downloads are unsigned. How do I verify my file?</summary>

Save the checksum list alongside the executable. Open PowerShell in that folder and run both commands. Compare the SHA-256 hash with the entry for the same filename, ignoring letter case. If the values differ, do not run the file.

```powershell
Get-FileHash -Path .\Lume-0.19.2-*-x64.exe -Algorithm SHA256 | Format-List Path, Hash
Get-Content -LiteralPath .\SHA256SUMS.txt
```

</details>

**By default, Lume enables the dock and hides the Windows taskbar (with desktop zones and Stage Manager off).** First launch opens the setup wizard automatically, and you can reopen it or restore defaults anytime under **启动与更新** (Startup and Updates) or via `--setup` / `--reset-defaults`. Right-click a blank area of the top bar and choose **设置…** to open [Settings](docs/dock-0.18.1.png). Under **程序坞与顶栏** (Dock and Top Bar), turn off **隐藏系统任务栏** (Hide Windows taskbar). To quit and restore your desktop, click the Control Center icon next to the clock and select **退出微光并恢复系统桌面** at the bottom.

## 0.19.2 quick start

- **Dock** — By default, the dock shows windows from all monitors and virtual desktops. Hover to pick a window. Hold Shift and right-click an icon to pin the app (**常驻程序坞**) or unpin it (**取消常驻**). You can also drag an icon left of the divider and release when a green plus appears. Drag it back to the right to unpin it.
- **Stage Manager** — In Settings, open **台前调度** and turn on the switch with the same name. Open two different apps on one screen. Click a sidebar preview to bring an app forward and minimize the others on that screen. Hover over the thin strip at the screen edge to reveal a collapsed sidebar. Under **显示器** (Displays), choose **自动** (Auto), **左侧** (Left) or **右侧** (Right) per monitor. Turn off **预留空间** (Reserve space) on a secondary monitor to let maximized windows cover its sidebar.
- **Desktop zones** — Press `Ctrl + Alt + D` to toggle the organizer. Drag a zone by its title or resize it from any side or corner to [snap it into place](docs/zone-snap.png). Right-click a title to [create](docs/zone-new.png), [rename](docs/zone-rename.png), delete or sort a zone. Dragging files between zones keeps their paths intact. Choose **桌面分区设置…** to switch the [zone style](docs/zone-settings.png) from frosted glass to solid light or dark.
- **Top bar** — Tray icons collapse only when space runs out. Click the clock for the calendar or use Control Center to toggle Stage Manager and desktop zones. When Windows reports a [battery level](docs/battery.png), hover over the battery for charging and energy saver details or right-click it to open Windows power settings.
- **Software updates** — Right-click a blank area of the top bar and choose **设置… → [启动与更新](docs/startup-0.15.png)** (Settings → Startup and Updates). Lume checks every 24 hours by default. You can turn off automatic checks or check manually. When you confirm **更新并重启** (Update and Restart), Lume downloads and verifies the package for your edition, updates in place and restarts.

## Native implementation and performance

Lume uses C++ and Win32 with live previews from the Windows Desktop Window Manager. It redraws in response to events and stops requesting animation frames when motion ends.

[Stage Manager and dock animations (Chinese)](docs/animations.md) · [Performance measurements for 0.5.0 (Chinese)](docs/performance.md) · [Build and test instructions (Chinese)](docs/architecture.md#构建和打包) · [Report an issue](https://github.com/fangears/Lume/issues)

[Roadmap](ROADMAP.md) · [Changelog](CHANGELOG.md) · [Contributing](CONTRIBUTING.md) · [Security](SECURITY.md)

[Code signing policy](docs/code-signing.md) · [Privacy](docs/privacy.md) · © 2026 fangears · [Apache-2.0](LICENSE)
