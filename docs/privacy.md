# Privacy policy

Lume runs locally on Windows. It has no user account, analytics, advertising or crash reporting service.

Lume reads desktop and recent download entries, application icons, window titles, thumbnails, display layout, notification area items and battery status to draw the desktop. It saves preferences, zone names, file assignments, display identifiers and pinned app paths in `%LOCALAPPDATA%\Lume\desktop.layout`. Organizing a file changes its assignment in Lume and leaves the file in place.

In 0.18.0, **Settings → Agent** can copy a prompt containing the current executable path and an offline help command. Copying the prompt does not run the command or grant access to your computer. The [local command interface](desktop-agent.md) uses the current Windows session. It does not listen on a network port or send data to an agent service.

Tools with local command access can change settings and desktop zones, open or rename files, control windows and request updates. Limit access to trusted tools. Results may include pinned app paths, desktop and download paths, file sizes and dates, window titles and tray descriptions. Per-app recent documents and browser tab labels require a separate query. Its result is held in memory for up to 30 seconds and contains no screenshots. Exported results and data you share with an agent are subject to that tool’s own storage and privacy practices.

Starting with 0.17.0, Lume subscribes to device changes while the status area is beside the dock. It reads the network connection type and signal strength, Bluetooth radio state, and the default audio output’s volume and mute state from Windows. It uses these readings in memory and stops listening when you leave this layout. The indicators do not send network probes, scan for nearby devices or record audio.

In 0.13.0, right-clicking an app looks up its Windows taskbar button. If the Windows menu cannot open or you request the Lume menu, Lume can read recent and frequent document paths for the matched app when Windows history is enabled. The menu uses this data in memory. Desktop organization commands return local file paths and layout data to the caller. A saved inventory or plan may contain private information. Only share it with trusted tools. Lume does not upload these files.

Lume uses icons supplied by each window, including local icon resources the app registers for the taskbar. Lume does not read browser account settings. Windows draws live window previews.

Starting with 0.16.0, browser tab previews are enabled by default. Lume reads tab names, selection and runtime identifiers through accessibility services. When a supported foreground tab settles, Lume asks the browser to render the visible window, including browser controls, into a temporary local buffer. Lume retains up to 48 small images in memory, each at most 284 × 174 pixels. It skips image capture for recognized private windows and windows with capture protection. Edge can temporarily remove its tab strip when minimized. To support this, Lume can retain tab titles and identifiers in memory for up to 16 Edge windows with up to 512 tabs each, including titles from private windows. Lume does not bring unseen tabs to the foreground for a preview. It does not write these images to files or upload them. Closing a window or leaving its desktop removes its cache entries. Turn off **浏览器标签页预览** under **设置 → 程序坞与顶栏**, turn off the dock or quit Lume to clear the cache.

File menus load Windows shell commands and installed extensions for the selected file. Commands such as rename and delete affect the actual item. A storage provider or extension may contact its own service. The optional touchpad gesture recognizer processes contact data locally and does not store a gesture history.

Lume 0.11.0 has no background update check. Starting with 0.12.0, Lume checks the latest public release on GitHub once a day by default. Turn off **自动检查更新** in **设置 → 启动与更新** to check manually. The request uses the same public address and client name for everyone. GitHub can see your network address. Lume sends no account token, device identifier, desktop contents, configuration or window list. The time and version of the last successful check stay in `desktop.layout.update` next to your preferences. The link at the bottom of Settings opens the project page only when you select it.

Downloads start after you confirm an update. Lume retrieves the matching program and checksum list from the project release. Windows may contact a certificate authority to verify a signature. Opening a link or file can contact the selected site or storage provider through Windows or the associated app. [GitHub's privacy statement](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement) applies to project visits, update checks and downloads.

A fresh 0.15.0 profile registers the executable path and a quiet launch argument in the current user's sign-in entries. Existing profiles keep their previous setting. Turn off **登录时自动启动微光桌面** in **设置 → 启动与更新** before moving or removing the portable program. The uninstaller only removes a matching sign-in entry for the installed copy.

Quit Lume to restore the Windows taskbar and desktop icons. Uninstall the installed edition through Windows Settings, or remove the portable executable. Both leave preferences in place. To reset them, quit Lume and remove the layout file and its update cache. Diagnostic files requested through `--status` or `--profile` stay in the Windows temporary folder.

## 隐私说明

微光在本机读取桌面与最近下载的文件信息、窗口标题及预览、应用图标、屏幕布局、托盘和电量，用于显示桌面。程序不上传这些内容，不提供账号、广告、使用统计或崩溃上报服务。

从 0.18.0 起，在「设置 → 智能体」复制提示词会将当前程序路径和离线帮助命令放入剪贴板。复制本身不会执行命令或授予本机操作权限。[本机操作入口](desktop-agent.md)通过当前系统会话工作，不监听网络端口，也不把信息发送给智能体服务。

能在本机执行命令的工具可以调整设置和分区、打开或改名桌面文件、控制窗口和请求更新。请只向可信工具开放这些权限。按需读取的清单可能含常驻应用路径、桌面及下载项目路径、文件大小和日期、窗口标题和托盘说明。最近文档和标签标题需要单独指定应用查询，查询结果在内存中最多保留 30 秒，不含截图。导出的文件由你保管，分享给智能体的数据由相应工具按其规则处理。

从 0.17.0 起，系统状态区显示在程序坞右侧时，微光会向系统订阅网络连接类型和信号强度、蓝牙开关、默认音频输出的音量和静音状态。这些读数只在内存中使用，切换到其他布局后停止订阅。显示这些状态无需主动探测网络、扫描附近的蓝牙设备或录制音频。

0.13.0 中，右击应用时会核对对应的系统任务栏按钮。需要微光菜单且系统允许使用历史记录时，微光可读取已匹配应用的最近和常用文档路径。菜单数据仅在内存中使用。[智能体整理命令](desktop-agent.md)向调用方返回文件完整路径和分区信息。请妥善保管导出的清单和计划，只交给可信工具。微光不会上传这些文件。

微光按窗口使用应用提供的图标，包括应用为任务栏登记的本地图标资源。微光不读取浏览器账号配置。实时窗口预览由系统合成。

从 0.16.0 起，浏览器标签页预览默认开启。微光通过系统辅助功能读取标签名称、选中状态和运行时标识。受支持的前台标签稳定显示后，微光请求浏览器把当前窗口（含浏览器工具栏等内容）绘制到临时内存，缩小后最多缓存 48 张小图，每张最大 284 × 174 像素。识别到无痕、访客或受保护的窗口时不记录小图。微软浏览器最小化后可能暂时移除标签栏。微光会在内存保留至多 16 个此类窗口的标签标题与标识，每窗最多 512 个，可能包含隐私窗口的标题。预览时不会为了取图主动切换后台标签。微光不会将图像存入文件或上传。关闭窗口、离开所在桌面时移除对应缓存。在「设置 → 程序坞与顶栏」关闭「浏览器标签页预览」、关闭程序坞或退出微光均会清空缓存。

文件右键菜单会加载系统命令及已安装的外壳扩展。重命名、删除等命令直接作用于对应文件，存储提供商或扩展可能连接自己的服务。触控板手势识别只在本机处理触点数据，不保存手势记录。

0.11.0 不会在后台联网检查更新。从 0.12.0 起，微光默认每天向 `GitHub`（代码托管平台）查询最新版，可在「设置 → 启动与更新」关闭「自动检查更新」。所有设备使用相同的公开地址和客户端名称。托管平台可见请求的网络地址，微光不发送账号凭据、设备标识或个人设置。上次成功检查的时间和版本号仅保存在本机布局文件旁的 `desktop.layout.update`（更新缓存）。设置左下角的收藏入口仅在点击时打开项目主页。

确认更新后，微光才会下载对应程序和校验清单。系统验证签名时可能联系证书机构。访问项目、检查更新和下载版本时适用上方的托管平台隐私声明。打开网络文件或链接时，系统和关联应用可能访问对应服务。

0.15.0 首次创建配置时会为当前账户登记程序路径和静默启动参数。已有配置保留原登录启动状态。移动或移除快捷版前，在「设置 → 启动与更新」关闭「登录时自动启动微光桌面」。安装版卸载时只清理与本次安装路径和参数匹配的启动项。

退出微光可恢复系统任务栏和桌面图标。安装版从系统设置卸载，快捷版退出后移除程序即可。两种方式都保留个人设置。需要重置时，退出后移除 `%LOCALAPPDATA%\Lume\desktop.layout`（当前用户的布局文件）及更新缓存。主动请求的状态和性能诊断文件保存在系统临时目录。
