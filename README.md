# 微光桌面 (Lume)

面向 `Windows 10/11`（微软桌面操作系统）64 位版的原生桌面工具。用主屏程序坞打开应用，在每块屏幕的侧栏切换窗口，按分区整理桌面文件并保留原路径。

**当前源码 0.19.0**　[智能体操作指南](docs/desktop-agent.md) · [底部状态区、侧栏滚动和窗口还原](docs/desktop-0.17.md) · [标签页预览、文件菜单和四指手势](docs/desktop-0.16.md) · [分屏与启动设置](docs/desktop-0.15.md) · [桌面恢复](docs/desktop-0.13.md) · [English guide](README.en.md)

**让智能体操作微光**　在「设置 → [智能体](docs/agent-0.18.png)」点「复制提示词」，粘贴给能在本机执行命令的可信智能体，再写下需求。例如“把程序坞悬停放大调成 150%，把桌面上名称含‘周报’的文档归入‘本周交付’分区，按修改时间倒序。先预览，等我确认。”提示词包含当前程序路径和本机帮助命令。微光支持按范围读取、预览与应用计划，也能直接操作窗口、侧栏和托盘。详见[使用示例与授权范围](docs/desktop-agent.md)。

**打开系统快速设置**　点顶栏或底部状态区的网络、音量或电量，在[系统面板](https://support.microsoft.com/zh-cn/windows/experience/personalization/customize-the-taskbar-in-windows)调节亮度和声音、选择无线网络或蓝牙设备。再次点击这组图标可收起面板，右击图标可进入对应的详细设置。微光控制中心仍负责桌面分区和台前调度，右击它也能找到「系统快速设置」。

**只显示底部程序坞**　在「设置 → [程序坞与顶栏](docs/dock-0.18.1.png)」打开「显示底部程序坞」和「隐藏系统任务栏」，关闭「显示顶部状态栏」。主屏右下角会显示蓝牙、网络、音量和日期时间。系统能读取电量时还会显示电池。点上箭头可查看后台应用和控制中心。顶栏和程序坞共用「两栏背景」设置。

![关闭顶栏后的程序坞与右下角状态区，使用演示应用和模拟电量](docs/status-0.18.1.png)

**切换窗口**　资源管理器、开始菜单等入口优先使用系统图标。悬停查看[同一应用的窗口画面和标题](docs/dock-preview-0.18.1.png)，单击预览切换，滚轮翻页。浏览器有多个标签时，点悬停窗口标题旁的「标签」打开[标签列表](docs/dock-tabs-0.18.1.png)。手动最小化后，每扇窗口在程序坞只留一个还原入口。常驻图标绑定的窗口和首个文件夹用原图标还原，其他本桌面窗口移到右侧缩略图区。以管理员身份运行的应用拒绝常规请求时，微光会尝试用该窗口的系统菜单命令收起或还原。

**台前调度**　同一应用的窗口自动排在一起，每个独立窗口保留一张卡片。侧栏上方或下方出现[「已隐藏 2 个窗口」](docs/stage-scroll-0.17.png)等提示时，点提示或用滚轮即可查看更多。系统贴靠的分屏共用一张卡片，点其中一侧可还原整组并选中该窗口。

单击程序坞中开始菜单右边的**调度中心**，或在支持的触控板上四指散开，摊开当前桌面的全部窗口。四指收拢退出。右击图标可移除入口或进入[调度中心设置](docs/mission-0.16.png)。默认按 `Ctrl + Alt + ↑`（摊开所有应用）或 `Ctrl + Alt + ↓`（摊开当前应用）。单击程序坞空白处显示桌面。拖动分区标题即可移动，四边四角均可调整大小。

[观看十秒演示](docs/mission-0.14.mp4) · [查看调度中心](docs/mission-0.14.png)

回到桌面后，点顶栏左端的微光图标打开设置。顶栏已关闭时，可从控制中心进入设置。设置窗口也可从程序坞和台前调度切换。更新后会逐屏复核侧栏预留。[两组分屏和两个单窗的侧栏示例](docs/stage-cards-0.16.png) · [预留失败时重试](docs/reserve-0.13.1.png)

全新配置默认启用程序坞、顶部状态栏与当前账户的登录启动，桌面分区和台前调度默认关闭，已有配置保留原开关。首次启动提供初始化向导，也可随时在「[启动与更新](docs/startup-0.15.png)」打开初始化向导或恢复默认设置。Windows 10 兼容性仍需实机核对。

**[0.19.0 快捷版 · 下载即用](https://github.com/fangears/Lume/releases/download/v0.19.0/Lume-0.19.0-Portable-x64.exe)**　·　[安装版](https://github.com/fangears/Lume/releases/download/v0.19.0/Lume-0.19.0-Setup-x64.exe)　·　[文件校验清单](https://github.com/fangears/Lume/releases/download/v0.19.0/SHA256SUMS.txt)　·　[版本记录](https://github.com/fangears/Lume/releases)

![微光桌面十秒演示，拖动图标到程序坞常驻，点侧栏预览连续切换窗口，从顶栏打开控制中心和日历](docs/motion.gif)

[下载原视频（每秒 60 帧）](https://github.com/fangears/Lume/raw/refs/heads/main/docs/motion.mp4) · [桌面分区](docs/preview.png) · [控制中心](docs/control.png) · [日历](docs/calendar.png) · [下载叠放](docs/downloads.png)

## 0.19.0 安装与首次启动

[0.19.0](https://github.com/fangears/Lume/releases/tag/v0.19.0) 适用于 Windows 11 `x64`（64 位处理器架构）。快捷版双击即可运行。安装版为当前用户添加开始菜单快捷方式和卸载入口。两版功能相同。

**从 0.11.0 或更早版本升级**　这次需要手动更新。请先退出微光桌面。使用快捷版时，用新下载的程序替换原文件。使用安装版时，直接运行新版安装包。两种方式均保留个人设置。

<details>
<summary>两个版本均未签名。如何核对下载文件？</summary>

把校验清单和下载的程序放在同一文件夹。在该文件夹打开 `PowerShell`（命令行工具），运行下面两行，核对同名文件的 `SHA-256`（安全散列算法）校验值。忽略字母大小写，若数值不一致，请勿运行程序。

```powershell
Get-FileHash -Path .\Lume-0.19.0-*-x64.exe -Algorithm SHA256 | Format-List Path, Hash
Get-Content -LiteralPath .\SHA256SUMS.txt
```

</details>

**首次运行默认启用程序坞并隐藏系统任务栏（桌面分区与台前调度默认关闭）。** 首次启动会自动打开初始化向导，也可右击顶栏空白处选择「设置…」打开[独立设置](docs/dock-0.18.1.png)，或在「启动与更新」中随时重新运行初始化向导 / 恢复默认设置（命令行支持 `--setup`、`--reset-defaults`）。在「程序坞与顶栏」页关闭「隐藏系统任务栏」即可恢复任务栏。要退出微光，请点时钟左侧的控制中心图标，选择底部的「退出微光并恢复系统桌面」。

## 0.19.0 快速上手

- **程序坞**　主屏默认汇总各屏幕和虚拟桌面的应用，每扇窗口都可单独切换。悬停查看同一应用的窗口，按住上档键右击图标可切换「常驻程序坞」和「取消常驻」。拖动图标时分隔线始终可见，拖到左侧出现绿色加号后松手即可常驻，拖回右侧取消常驻。
- **台前调度**　在设置的「台前调度」页打开同名开关，在同一块屏幕上打开两个不同的应用。点侧栏预览切换应用，同屏的其他应用会自动收起。侧栏只预览本屏的后台应用，收起后将指针停在边缘细条上即可展开。在「显示器」下为每块屏幕选择「自动」「左侧」或「右侧」。想让副屏的最大化窗口覆盖侧栏，只需关闭副屏的「预留空间」。
- **桌面分区**　按 `Ctrl + Alt + D` 打开或收起分区管理面板。拖动标题或任意边角时，相邻分区会[自动对齐](docs/zone-snap.png)。右击标题可[新建](docs/zone-new.png)、[重命名](docs/zone-rename.png)、删除分区或单独排序。拖放文件只改变归类。选择「桌面分区设置…」可将[分区外观](docs/zone-settings.png)从默认的毛玻璃切换为普通浅色或普通深色。
- **顶部状态栏**　右侧显示托盘图标，空间不足时自动折叠。点时钟打开日历，点控制中心快速开关台前调度和桌面分区。系统能读取[电池电量](docs/battery.png)时，悬停可查看充电和节能状态，右击可打开系统电源设置。
- **软件更新**　右击顶栏空白处，选择「设置… → [启动与更新](docs/startup-0.15.png)」。默认每 24 小时检查一次，可关闭自动检查或随时手动检查。确认「更新并重启」后，微光会下载对应的快捷版或安装版，校验通过后更新并重启。

## 和 Windows 11 自带功能有什么区别？

| 场景 | 微光桌面 (Lume) | Windows 11 自带功能 | 第三方工具示例 |
| --- | --- | --- | --- |
| 切换窗口 | 每块屏幕独立显示当前虚拟桌面的应用预览 | [`Alt + Tab`（切换窗口快捷键）或任务视图](https://support.microsoft.com/zh-cn/windows/experience/how-to-multitask-in-windows) | [`AltTabby`](https://www.stardock.com/products/alttabby/)（切换时可搜索窗口） |
| 整理桌面文件 | 按类型分区，可拖放、折叠和单独排序 | [按类型排序或对齐网格](https://support.microsoft.com/zh-cn/windows/experience/backup-recovery/windows-backup-settings-catalog) | [`Fences`](https://www.stardock.com/products/fences/)（按名称、日期等规则分组） |
| 固定常用应用 | 拖过程序坞分隔线，单击启动或切回 | [固定到任务栏](https://support.microsoft.com/zh-cn/windows/experience/personalization/customize-the-taskbar-in-windows) | [`ObjectDock`](https://www.stardock.com/products/objectdock/)（自定义程序坞外观和快捷方式） |

## 原生实现与性能

微光桌面用 `C++`（编程语言）和 `Win32`（系统原生接口）创建窗口，由 Windows 桌面窗口管理器提供实时缩略图。界面按事件刷新，动画结束后停止逐帧绘制。

[台前调度与程序坞的实现](docs/animations.md) · [本机性能记录（0.5.0）](docs/performance.md) · [构建与测试](docs/architecture.md#构建和打包) · [反馈问题](https://github.com/fangears/Lume/issues)

[路线图](ROADMAP.md) · [更新日志](CHANGELOG.md) · [贡献指南](CONTRIBUTING.md) · [安全政策](SECURITY.md)

[Code signing policy（代码签名政策）](docs/code-signing.md) · [隐私说明](docs/privacy.md) · © 2026 fangears · [`Apache-2.0`（阿帕奇许可证 2.0 版）](LICENSE)
