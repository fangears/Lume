# 安全政策 · Security policy

## 支持范围 · Supported versions

| 版本 / Version | 处理方式 / Support |
| --- | --- |
| 最新稳定版，当前为 0.19.1 / Latest stable | 优先调查，修复随后续版本提供 / Prioritized for fixes in subsequent releases |
| 主分支 / `main` | 接受开发中代码的报告 / Reports welcome for unreleased code |
| 较早版本 / Older releases | 请说明受影响版本，不承诺逐版回补 / Identify affected builds. Backports are not guaranteed. |

## 私密披露

1. 使用 [GitHub Security Advisories（代码托管平台的安全公告与私密报告）](https://github.com/fangears/Lume/security/advisories/new)。登录后在仓库安全页选择“报告漏洞”。若未开放入口，请通过[维护者主页](https://github.com/fangears)列出的联系方式索取私密渠道，或在[仓库](https://github.com/fangears/Lume/issues/new/choose)仅询问联系方式。[平台说明](https://docs.github.com/en/code-security/how-tos/report-and-fix-vulnerabilities/report-privately)
2. 说明版本、下载来源、安装形式、系统版本、所需权限、影响和最小复现步骤。使用虚构文件名和隔离环境。请勿公开漏洞细节、令牌、私人路径、窗口标题或内存转储。
3. 维护者以 7 天内确认收到为目标，随后通过私密渠道核实影响、讨论修复和披露时间。具体周期取决于复现与验证进度。请在协调公开前保留细节。

## 0.19.1 的安全边界

- **本机智能体**通过同一会话内的 `IPC`（进程间通信）工作。[命令入口](Services/DesktopPlanCommand.cpp)向已有实例发送 `WM_COPYDATA`（窗口数据消息），通过单次共享内存接收答复，无网络监听端口。同会话进程可能提交操作请求。请仅向信任的工具授权，先预览再应用，注意[查询结果的隐私](docs/privacy.md)。
- **更新**在用户确认后通过 `HTTPS`（加密超文本传输协议）下载。[下载器](Services/UpdateFeed.cpp)限制来源、核对大小以及平台与校验清单的 `SHA-256`（安全散列算法）摘要。[安装校验](Services/UpdateInstall.cpp)再检查产品、架构和版本。已签名版本升级需通过系统信任验证且发布者一致。**0.19.1 两种下载均未签名**。过渡期允许未签名包或受信任的 `SignPath Foundation`（签名服务基金会）签名包。摘要只能核验文件完整性，无法证明发布者身份。参见[签名政策](docs/code-signing.md)。
- **加载与权限**方面，[主程序](src/Main.cpp)通过 `LOAD_LIBRARY_SEARCH_SYSTEM32`（限制默认动态链接库搜索目录）和[链接选项](CMakeLists.txt) `/DEPENDENTLOADFLAG:0x800`（限制导入依赖搜索目录）收紧 `DLL`（动态链接库）加载。正常使用和[当前用户安装](packaging/Lume.nsi)无需 `UAC`（用户账户控制）提权。
- **外壳恢复**由[保护进程](Services/ShellVisibility.cpp)跟踪接管标记。异常退出后尝试恢复本实例管理的桌面图标、任务栏与工作区。若恢复失败，请按[恢复指南](docs/desktop-0.13.md)操作。

## Private disclosure

Use [GitHub's private reporting form](https://github.com/fangears/Lume/security/advisories/new). If unavailable, ask [the maintainer](https://github.com/fangears) for a private contact method. Keep public requests free of technical details. Include the affected version, download source, edition, Windows build, required privileges, impact and minimal steps using synthetic data. Remove secrets, paths, window titles and memory dumps.

We aim to acknowledge reports within seven days. We will discuss reproducibility, remediation and publication privately. Timing depends on verification. Please coordinate disclosure before sharing details.

## Security boundaries in 0.19.1

- Agent commands use same-session `WM_COPYDATA` messages and single-use shared memory. The agent opens no network listener. Local processes may request actions. Use trusted clients and review previews.
- Updates require confirmation, HTTPS, origin and size checks, matching SHA-256 digests, and product, architecture and version checks. Signed builds require a trusted matching publisher. Both 0.19.1 downloads are unsigned. During the transition, an unsigned build accepts unsigned packages or a trusted SignPath Foundation signature. Checksums alone cannot identify the publisher.
- The executable restricts dependency and default DLL searches to System32. Normal use and per-user installation require no elevation. A guard attempts to restore shell elements and workspace reservations owned by the interrupted instance. See [shell recovery](docs/desktop-0.13.md) and [signing policy](docs/code-signing.md).
