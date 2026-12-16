# 微光桌面 (Lume)

为 `Windows 11`（微软桌面操作系统）打造的原生桌面工具。用程序坞打开应用，点屏幕边缘的台前调度预览切换窗口，在桌面分区里整理文件，保留原路径。

Windows 11 stage manager, desktop zones and a native dock for Windows · [English guide](README.en.md)

**[0.6.0 快捷版 · 下载即用](https://github.com/fangears/Lume/releases/download/v0.6.0/Lume-0.6.0-Portable-x64.exe)**　·　[安装版](https://github.com/fangears/Lume/releases/download/v0.6.0/Lume-0.6.0-Setup-x64.exe)　·　[文件校验清单](https://github.com/fangears/Lume/releases/download/v0.6.0/SHA256SUMS.txt)　·　[版本记录](https://github.com/fangears/Lume/releases)

![微光桌面十秒演示：拖动图标到程序坞常驻，点左侧预览连续切换窗口，从顶部状态栏打开控制中心和日历](docs/motion.gif)

[下载原视频（每秒 60 帧）](https://github.com/fangears/Lume/raw/refs/heads/main/docs/motion.mp4) · [桌面分区](docs/preview.png) · [控制中心](docs/control.png) · [日历](docs/calendar.png) · [下载叠放](docs/downloads.png)

## 主分支功能预览（0.11.0）

上方下载包为 0.6.0。要体验独立设置、分区吸附和顶栏电量等新功能，请按[构建说明](docs/architecture.md#构建和打包)编译主分支源码。

- **程序坞**　在主屏汇总各屏和虚拟桌面的应用。同一应用合并为一个图标，右击即可选择窗口或切换常驻。拖动时分隔线始终可见，左侧常驻，右侧只显示运行中的应用。
- **台前调度**　每屏只预览本屏的后台应用。侧栏自动避开两屏接缝，也可逐屏选左侧或右侧，设置是否为它预留空间。收起后，把指针停在边缘细条上即可展开。
- **桌面分区**　拖动分区自动对齐，拖放文件只改变归类。右击分区可新建、重命名、删除或单独排序。默认使用与程序坞一致的毛玻璃，也可切换为普通浅色或普通深色。
- **顶部状态栏**　集中显示托盘图标、电量、日历和控制中心。点击电池打开系统电源设置，右击顶栏空白处选择“设置…”打开微光设置。

[独立设置](docs/settings.png) · [分区外观](docs/zone-settings.png) · [分区自动对齐](docs/zone-snap.png) · [新建分区](docs/zone-new.png) · [重命名分区](docs/zone-rename.png) · [顶栏电量](docs/battery.png)

## 第一次使用 0.6.0

[0.6.0](https://github.com/fangears/Lume/releases/tag/v0.6.0) 适用于 Windows 11 `x64`（64 位处理器架构）。快捷版双击即可运行。安装版会添加开始菜单和卸载入口。两版功能相同，更新前请先退出微光桌面。

<details>
<summary>两个版本均未签名。如何核对文件校验值？</summary>

下载上方的校验清单，放在程序旁边。在该文件夹打开 `PowerShell`（命令行工具），运行下面两行，核对同名文件的 `SHA-256`（安全散列算法）校验值，忽略字母大小写。若不一致，请勿运行。

```powershell
Get-FileHash .\Lume-0.6.0-*-x64.exe -Algorithm SHA256 | Format-List Path, Hash
Get-Content .\SHA256SUMS.txt
```

</details>

1. **开启台前调度**　在同一块屏幕上打开两个不同的应用。右击顶栏空白处，选择「设置…」→ 开启「台前调度」。点左侧预览切换应用，同屏其他应用会自动收起。侧栏收起时，把指针移到屏幕左边缘中部即可展开。
2. **让应用常驻**　在主屏程序坞里，把运行中的应用图标拖到分隔线左侧，出现绿色加号后松手。关闭应用后图标仍在，拖回右侧即可取消常驻。
3. **整理桌面**　按 `Ctrl + Alt + D` 打开或收起分区面板。文档、图片和文件夹会自动归类，也可以拖进自建分区。归类不会移动原文件。
4. **查看顶部状态栏**　点击时钟打开日历，在控制中心调整各屏的侧栏预留空间。托盘图标也在顶栏右侧。

**想找回系统任务栏？** 首次运行默认隐藏它。右击顶栏空白处，选择「设置…」→ 打开「系统任务栏」。要恢复原来的桌面，选择同一面板底部的「退出微光并恢复系统桌面」。

## 和 Windows 11 自带功能有什么区别？

| 场景 | 微光桌面 (Lume) | Windows 11 自带功能 | 第三方工具示例 |
| --- | --- | --- | --- |
| 切换窗口 | 每块屏幕独立显示当前虚拟桌面的应用预览 | [Alt + Tab 或任务视图](https://support.microsoft.com/zh-cn/windows/experience/how-to-multitask-in-windows) | [AltTabby](https://www.stardock.com/products/alttabby/) 在切换时搜索窗口 |
| 整理桌面文件 | 按类型分区，可拖放、折叠 | [按类型排序或对齐网格](https://support.microsoft.com/zh-cn/windows/experience/backup-recovery/windows-backup-settings-catalog) | [Fences](https://www.stardock.com/products/fences/) 按名称、日期等规则分组 |
| 固定常用应用 | 拖过程序坞分隔线，单击启动或切回 | [固定到任务栏](https://support.microsoft.com/zh-cn/windows/experience/personalization/customize-the-taskbar-in-windows) | [ObjectDock](https://www.stardock.com/products/objectdock/) 自定义程序坞外观和快捷方式 |

## 原生实现与性能

微光桌面用 `C++`（编程语言）和 `Win32`（系统原生接口）创建窗口，由 Windows 桌面窗口管理器提供实时缩略图。界面按事件刷新，动画结束后停止逐帧绘制。

[台前调度与程序坞的实现](docs/animations.md) · [本机性能记录（0.5.0）](docs/performance.md) · [构建与测试](docs/architecture.md#构建和打包) · [反馈问题](https://github.com/fangears/Lume/issues)

© 2026 fangears · [`Apache-2.0`（阿帕奇许可证 2.0 版）](LICENSE)
