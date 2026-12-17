# Privacy policy

Lume runs locally on Windows. It has no user account, analytics, advertising or crash reporting service.

Lume reads desktop and recent download entries, application icons, window titles, thumbnails, display layout, notification area items and battery status to draw the desktop. It saves preferences, zone names, file assignments, display identifiers and pinned app paths in `%LOCALAPPDATA%\Lume\desktop.layout`. Organizing a file changes its assignment in Lume and leaves the file in place.

In 0.13.0, right-clicking an app looks up its Windows taskbar button. If the Windows menu cannot open or you request the Lume menu, Lume can read recent and frequent document paths for the matched app when Windows history is enabled. The menu uses this data in memory. Desktop organization commands return local file paths and layout data to the caller. A saved inventory or plan may contain private information. Only share it with trusted tools. Lume does not upload these files.

In 0.15.0, Lume uses icons supplied by each window, including local icon resources the app registers for the taskbar. Lume does not read browser account settings. Windows draws the thumbnails. Lume does not save thumbnail images or upload them.

Lume 0.11.0 has no background update check. Starting with 0.12.0, Lume checks the latest public release on GitHub once a day by default. Turn off **自动检查更新** in **设置 → 启动与更新** to check manually. The request uses the same public address and client name for everyone. GitHub can see your network address. Lume sends no account token, device identifier, desktop contents, configuration or window list. The time and version of the last successful check stay in `desktop.layout.update` next to your preferences. The link at the bottom of Settings opens the project page only when you select it.

Downloads start after you confirm an update. Lume retrieves the matching program and checksum list from the project release. Windows may contact a certificate authority to verify a signature. Opening a link or file can contact the selected site or storage provider through Windows or the associated app. [GitHub's privacy statement](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement) applies to project visits, update checks and downloads.

A fresh 0.15.0 profile registers the executable path and a quiet launch argument in the current user's sign-in entries. Existing profiles keep their previous setting. Turn off **登录时自动启动微光桌面** in **设置 → 启动与更新** before moving or removing the portable program. The uninstaller only removes a matching sign-in entry for the installed copy.

Quit Lume to restore the Windows taskbar and desktop icons. Uninstall the installed edition through Windows Settings, or remove the portable executable. Both leave preferences in place. To reset them, quit Lume and remove the layout file and its update cache. Diagnostic files requested through `--status` or `--profile` stay in the Windows temporary folder.

## 隐私说明

微光在本机读取桌面与最近下载的文件信息、窗口标题及预览、应用图标、屏幕布局、托盘和电量，用于显示桌面。程序不上传这些内容，不提供账号、广告、使用统计或崩溃上报服务。

0.13.0 中，右击应用时会核对对应的系统任务栏按钮。需要微光菜单且系统允许使用历史记录时，微光可读取已匹配应用的最近和常用文档路径。菜单数据仅在内存中使用。[智能体整理命令](desktop-agent.md)向调用方返回文件完整路径和分区信息。请妥善保管导出的清单和计划，只交给可信工具。微光不会上传这些文件。

0.15.0 按窗口使用应用提供的图标，包括应用为任务栏登记的本地图标资源。微光不读取浏览器账号配置。窗口缩略图由系统合成，微光不会把缩略图存盘或上传。

0.11.0 不会在后台联网检查更新。从 0.12.0 起，微光默认每天向 `GitHub`（代码托管平台）查询最新版，可在「设置 → 启动与更新」关闭「自动检查更新」。所有设备使用相同的公开地址和客户端名称。托管平台可见请求的网络地址，微光不发送账号凭据、设备标识或个人设置。上次成功检查的时间和版本号仅保存在本机布局文件旁的 `desktop.layout.update`（更新缓存）。设置左下角的收藏入口仅在点击时打开项目主页。

确认更新后，微光才会下载对应程序和校验清单。系统验证签名时可能联系证书机构。访问项目、检查更新和下载版本时适用上方的托管平台隐私声明。打开网络文件或链接时，系统和关联应用可能访问对应服务。

0.15.0 首次创建配置时会为当前账户登记程序路径和静默启动参数。已有配置保留原登录启动状态。移动或移除快捷版前，在「设置 → 启动与更新」关闭「登录时自动启动微光桌面」。安装版卸载时只清理与本次安装路径和参数匹配的启动项。

退出微光可恢复系统任务栏和桌面图标。安装版从系统设置卸载，快捷版退出后移除程序即可。两种方式都保留个人设置。需要重置时，退出后移除 `%LOCALAPPDATA%\Lume\desktop.layout`（当前用户的布局文件）及更新缓存。主动请求的状态和性能诊断文件保存在系统临时目录。
