# Privacy policy

Lume runs locally on Windows. It has no user account, analytics, advertising or crash reporting service.

Lume reads desktop and recent download entries, application icons, window titles, thumbnails, display layout, notification area items and battery status to draw the desktop. It saves preferences, zone names, file assignments, display identifiers and pinned app paths in `%LOCALAPPDATA%\Lume\desktop.layout`. Organizing a file changes its assignment in Lume and leaves the file in place.

Lume 0.11.0 has no background update check. Starting with 0.12.0, Lume checks the latest public release on GitHub once a day by default. Turn off **自动检查更新** in **设置 → 软件更新** to check manually. The request uses the same public address and client name for everyone. GitHub can see your network address. Lume sends no account token, device identifier, desktop contents, configuration or window list. The time and version of the last successful check stay in `desktop.layout.update` next to your preferences.

Downloads start after you confirm an update. Lume retrieves the matching program and checksum list from the project release. Windows may contact a certificate authority to verify a signature. Opening a link or file can contact the selected site or storage provider through Windows or the associated app. [GitHub's privacy statement](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement) applies to project visits, update checks and downloads.

Quit Lume to restore the Windows taskbar and desktop icons. Uninstall the installed edition through Windows Settings, or remove the portable executable. Both leave preferences in place. To reset them, quit Lume and remove the layout file and its update cache. Diagnostic files requested through `--status` or `--profile` stay in the Windows temporary folder.

## 隐私说明

微光在本机读取桌面与最近下载的文件信息、窗口标题及预览、应用图标、屏幕布局、托盘和电量，用于显示桌面。程序不上传这些内容，不提供账号、广告、使用统计或崩溃上报服务。

0.11.0 不会在后台联网检查更新。从 0.12.0 起，微光默认每天向 `GitHub`（代码托管平台）查询最新版，可在「设置 → 软件更新」关闭「自动检查更新」。所有设备使用相同的公开地址和客户端名称。托管平台可见请求的网络地址，微光不发送账号凭据、设备标识或个人设置。上次成功检查的时间和版本号仅保存在本机布局文件旁的 `desktop.layout.update`（更新缓存）。

确认更新后，微光才会下载对应程序和校验清单。系统验证签名时可能联系证书机构。访问项目、检查更新和下载版本时适用上方的托管平台隐私声明。打开网络文件或链接时，系统和关联应用可能访问对应服务。

退出微光可恢复系统任务栏和桌面图标。安装版从系统设置卸载，快捷版退出后移除程序即可。两种方式都保留个人设置。需要重置时，退出后移除 `%LOCALAPPDATA%\Lume\desktop.layout`（当前用户的布局文件）及更新缓存。主动请求的状态和性能诊断文件保存在系统临时目录。
