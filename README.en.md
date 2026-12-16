# 微光桌面 (Lume)

[简体中文](README.md) · **Windows 11 x64** · Chinese interface

Switch apps from live previews at the left edge of each screen. Pin apps to a native dock for Windows and group desktop files into collapsible zones without moving the originals.

**[Download portable · no installation](https://github.com/fangears/Lume/releases/download/v0.6.0/Lume-0.6.0-Portable-x64.exe)** · [Installer](https://github.com/fangears/Lume/releases/download/v0.6.0/Lume-0.6.0-Setup-x64.exe) · [SHA-256 checksums](https://github.com/fangears/Lume/releases/download/v0.6.0/SHA256SUMS.txt) · [Releases](https://github.com/fangears/Lume/releases)

![Pin an app by dragging it across the dock divider, switch windows from the sidebar, then open Control Center and the calendar.](docs/motion.gif)

[60 fps video](https://github.com/fangears/Lume/raw/refs/heads/main/docs/motion.mp4) · [Desktop zones](docs/preview.png) · [Control Center](docs/control.png) · [Calendar](docs/calendar.png) · [Downloads](docs/downloads.png)

## Main branch preview (0.11.0)

The [source build](docs/architecture.md#构建和打包) adds a dock that groups apps across monitors and virtual desktops, a choice of sidebar edge per display, and independent sorting for each desktop zone. Right-click a blank area of the top bar and choose **设置…** to open the new Settings window. These updates are not included in the v0.6.0 downloads above.

[Settings](docs/settings.png) · [Zone styles](docs/zone-settings.png) · [Snapping](docs/zone-snap.png) · [Create a zone](docs/zone-new.png) · [Rename a zone](docs/zone-rename.png) · [Battery status](docs/battery.png)

## First run with v0.6.0

Both [v0.6.0 builds](https://github.com/fangears/Lume/releases/tag/v0.6.0) are unsigned. To check a download, run the following command in PowerShell in your download folder and compare the hash with the matching filename in the checksum list.

```powershell
Get-FileHash .\Lume-0.6.0-*-x64.exe -Algorithm SHA256 | Format-List Path, Hash
```

Run the portable executable directly or use the installer for a Start menu shortcut and an uninstall entry. Quit the app before updating.

**The Windows taskbar is hidden by default.** Right-click a blank area of the top bar and choose **设置…** (Settings) to open Control Center. Turn on **系统任务栏** to show the taskbar, or choose **退出微光并恢复系统桌面** at the bottom to quit and restore your desktop.

| What to try | How it works |
| --- | --- |
| Stage Manager | Open two different apps on one screen. Turn on **台前调度** in Control Center. Click a preview to bring an app forward and minimize other apps on that screen. Move the pointer to the middle of the left edge to reveal a collapsed sidebar. |
| Dock | On the primary monitor, drag a running app to the left of the divider and release when a green plus appears. Drag it back to the right to unpin it. |
| Desktop zones | Press `Ctrl + Alt + D` to toggle the organizer. Drag files into custom groups or collapse a group to clear space. File paths stay the same. |

The app uses C++ and Win32 with live previews from the Windows Desktop Window Manager. It stops requesting animation frames when motion ends.

[Build and test instructions (Chinese)](docs/architecture.md#构建和打包) · [Report an issue](https://github.com/fangears/Lume/issues) · [Apache-2.0](LICENSE)
