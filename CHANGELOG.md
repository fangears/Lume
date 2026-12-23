# 更新日志

采用 [Keep a Changelog 1.1.0（更新日志规范）](https://keepachangelog.com/zh-CN/1.1.0/) 和[语义化版本](https://semver.org/lang/zh-CN/)。日期取自仓库提交记录。标注“源码”的版本没有独立标签，链接指向版本变更提交，不能据此推断曾发布下载包。

## [Unreleased]

## [0.19.3] - 2026-12-23

### Fixed

- 隐藏系统任务栏时保留其系统可见状态，通过透明和鼠标穿透隐藏栏体，恢复 `Win + R`（运行）、`Win + Q`（搜索）等系统快捷键。
- 完善退出时和运行中的任务栏归还重试，在主、副屏任务栏状态或位置漂移时自动修复。

### Added

- 程序坞通过 `HSHELL_FLASH`（窗口闪烁消息）和 `wpndatabase.db`（系统通知数据库）双通道检测窗口闪烁、系统通知与应用角标，显示抗锯齿红点并播放有限次阻尼双跳。应用切入前台或点击对应图标时立即清除提醒。

## [0.19.2] - 2026-12-21

### Fixed

- 台前调度转场 1∶1 壁纸底图改为优先通过 Win32 原生 `PaintDesktop` 按各屏物理坐标直接获取系统实际渲染的壁纸（保留 WIC 采样回退），彻底消除多屏、混合缩放、Windows 聚焦与虚拟桌面独立壁纸切换时的背景图尺寸与位置偏移。

## [0.19.1] - 2026-12-21

### Added

- 新增[路线图](ROADMAP.md)、[贡献指南](CONTRIBUTING.md)、[安全政策](SECURITY.md)、[行为准则](CODE_OF_CONDUCT.md)与问题、合并请求模板。
- 构建脚本支持配置选择、按标签测试、警告视为错误、地址消毒器和跳过安装。自动检查治理文件与单元测试零跳过。
- 落地本机诊断与自愈（M1-4）：按天滚动限量保留结构化日志、记录窗口决策与拒绝原因、未处理异常小型转储、断电外壳自愈与崩溃循环安全模式，并在「启动与更新」及 `--export-diagnostics` 提供一键导出脱敏诊断包（默认不含原始转储）。

### Fixed

- 修复第三方置顶悬浮工具栏（如飞书录屏结束条）被程序坞两侧透明热区 `Lume.DockEdge` 或刷新中的顶栏/底栏置顶层级遮挡导致无法点击的问题（M1-3）。
- 收紧桌面点击判定与程序坞边缘防误触逻辑，并在台前调度与窗口枚举中排除工具浮窗、穿透层、完全透明辅助窗与系统遮蔽窗，防止前台应用误收（M1-1）。
- 分离毛玻璃低清采样与 1∶1 原生分辨率转场底图，修正跨屏源矩形取整漂移并在虚拟桌面切换后自动刷新壁纸，消除切换时的壁纸模糊或跳变（M1-2）。

## [0.19.0] - 2026-12-18

### Added

- 首次运行显示初始化向导，可在设置中重新运行或恢复默认值。开始菜单支持中英文搜索。

### Changed

- 新配置默认启用程序坞并隐藏系统任务栏，桌面分区和台前调度默认关闭。分区可根据可用空间切换密度并避让侧栏。

### Fixed

- 修复切换应用时窗口边缘掠过任务栏与程序坞的现象，改进更新和卸载时的进程退出协调。

## [0.18.2] - 2026-12-18

### Fixed

- 修复模态重入、越界和后台停机问题，改进外壳恢复、触控板兼容性与系统状态服务的线程生命周期。

### Security

- 收紧动态链接库加载、进程间通信和更新校验，完善浏览器隐私标签过滤。

## [0.18.1] - 2026-12-17

### Added

- 顶栏与程序坞的设备图标组可打开系统快速设置，支持通过本机智能体查询及关闭面板。

### Changed

- 悬停时按真实窗口展示缩略图和标题，浏览器标签移至独立列表。改进设置窗口的图标识别。

## [0.18.0] - 2026-12-17（源码）

### Added

- 增加[本机智能体入口](docs/desktop-agent.md)，支持查询可用命令、按范围读取设置、预览计划及校验后保存。

## [0.17.0] - 2026-12-17（源码）

### Added

- [关闭顶栏时](docs/desktop-0.17.md)，程序坞可提供系统状态、托盘与日历。侧栏滚动时显示两端隐藏的窗口数。

### Changed

- 顶栏与程序坞共用背景风格。台前调度按应用连排窗口，保留完整分屏组合。

## [0.16.0] - 2026-12-17（源码）

### Added

- [程序坞按窗口排列](docs/desktop-0.16.md)，支持悬停预览窗口与浏览器标签。分区文件可调用系统右键菜单并原位改名。
- 精准触控板可通过四指开合控制调度中心。

## [0.15.1] - 2026-12-17（源码）

### Fixed

- [台前调度](docs/desktop-0.15.md)为同一应用的独立窗口分别保留卡片。分屏按成员身份还原，减少窗口换序、标题短暂清空时的误选。

## [0.15.0] - 2026-12-17（源码）

### Added

- 识别同屏贴靠布局，成组收起和还原分屏窗口。在启动与更新页管理当前账户的登录启动项。

## [0.14.0] - 2026-12-16

### Added

- [调度中心](docs/desktop-0.14.md)支持按屏幕与应用筛选窗口、分页和键盘选择，可录制快捷键。桌面分区可从四边和四角缩放。

## [0.13.1] - 2026-12-16（源码）

### Fixed

- 改进升级重启后的侧栏预留恢复、分区顶部间距迁移及临时面板排除。详见[试用和恢复指南](docs/desktop-0.13.md)。

## [0.13.0] - 2026-12-16（源码）

### Added

- 提供手动桌面分区、本机整理计划预览与版本校验。程序坞右击应用时优先使用系统应用菜单。

### Changed

- 顶栏、程序坞和侧栏分别协商工作区，启动时复核最大化窗口边界。

## [0.12.0] - 2026-12-16

### Added

- 设置页可自动检查更新。用户确认后下载并校验对应的快捷版或安装版，支持更新交接和失败恢复。

## [0.11.0] - 2026-12-16

### Added

- 顶栏显示电量百分比、充电与节能状态。

## [0.10.0] - 2026-12-16（源码）

### Added

- 分区可独立排序、切换升降序，移动或调整大小时可吸附邻边。

## [0.9.0] - 2026-12-16（源码）

### Added

- 设置页可预览和切换分区的毛玻璃、普通浅色和普通深色外观。

## [0.8.0] - 2026-12-16（源码）

### Added

- 每块屏幕可独立选择自动、左侧或右侧停靠，保留各自的预留空间偏好。

## [0.7.0] - 2026-12-15（源码）

### Added

- 提供独立设置页与控制中心快捷入口。程序坞汇总多屏和虚拟桌面上的应用。

## [0.6.0] - 2026-12-15

### Added

- 程序坞可拖动排序和常驻应用，提供快捷版、当前用户安装版与文件校验清单。

## [0.5.1] - 2026-12-15（源码）

### Added

- 可右击顶栏空白处进入设置。

## [0.5.0] - 2026-12-15（源码）

### Added

- 首次提交包含台前调度、程序坞、顶部状态栏、桌面分区、控制中心、日历和下载叠放。

[Unreleased]: https://github.com/fangears/Lume/compare/v0.19.3...main
[0.19.3]: https://github.com/fangears/Lume/releases/tag/v0.19.3
[0.19.2]: https://github.com/fangears/Lume/releases/tag/v0.19.2
[0.19.1]: https://github.com/fangears/Lume/releases/tag/v0.19.1
[0.19.0]: https://github.com/fangears/Lume/releases/tag/v0.19.0
[0.18.2]: https://github.com/fangears/Lume/releases/tag/v0.18.2
[0.18.1]: https://github.com/fangears/Lume/releases/tag/v0.18.1
[0.18.0]: https://github.com/fangears/Lume/commit/824442c23168c1640c0c05cf22a0eda23edcf5c9
[0.17.0]: https://github.com/fangears/Lume/commit/4f67f59eff977e8c3c263a4e9c19339e2e637d3a
[0.16.0]: https://github.com/fangears/Lume/commit/a84c175fcd9b2a3bf79796ee30376756c21b7238
[0.15.1]: https://github.com/fangears/Lume/commit/a3796cf9111e9917aacb23d49e3bd708acf99ca8
[0.15.0]: https://github.com/fangears/Lume/commit/b8e959bf186a4134c45d3af6c8e7a348b41bec10
[0.14.0]: https://github.com/fangears/Lume/releases/tag/v0.14.0
[0.13.1]: https://github.com/fangears/Lume/commit/205e1875d84deab0044d189a25db68c9434194e1
[0.13.0]: https://github.com/fangears/Lume/commit/6b04999d4e4e459c8f1bbf623e3d53702c6482d3
[0.12.0]: https://github.com/fangears/Lume/releases/tag/v0.12.0
[0.11.0]: https://github.com/fangears/Lume/releases/tag/v0.11.0
[0.10.0]: https://github.com/fangears/Lume/commit/da86f7118e76c7b1f0c010f065dc0af4eccde1b5
[0.9.0]: https://github.com/fangears/Lume/commit/9014c665e09c9cd5fa90d9034051493ead931074
[0.8.0]: https://github.com/fangears/Lume/commit/40a7d057f3a2ab9ecc6f6c88d6329c5d632d3a0f
[0.7.0]: https://github.com/fangears/Lume/commit/5d20227ed48cb9302c8b6db18ac8aa386625d2f1
[0.6.0]: https://github.com/fangears/Lume/releases/tag/v0.6.0
[0.5.1]: https://github.com/fangears/Lume/commit/d91a8d316ab36900429e24b14c04b9709ff07d40
[0.5.0]: https://github.com/fangears/Lume/commit/cecd7728c5251939ab80b6a1999bff2b3ee6de74
