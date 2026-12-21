# 为微光桌面做贡献

先读[行为准则](CODE_OF_CONDUCT.md)和[路线图](ROADMAP.md)。可从[问题列表](https://github.com/fangears/Lume/issues)挑选任务，也可提交最小复现或完善文档。较大的改动请先说明场景与验收方式。涉及安全漏洞请走[私密披露流程](SECURITY.md)。

## 开发环境

- `Windows 10/11 x64`（64 位微软桌面操作系统），使用普通用户账户。
- `Visual Studio 2022 Build Tools`（微软编译工具集）中的桌面开发组件、`MSVC`（微软编译器）和 `Windows SDK`（系统开发工具包）。运行内存检查还需安装 `C++ AddressSanitizer`（地址消毒器，简称 `ASan`）。
- `CMake`（构建系统生成器）3.22 及以上和随附的 `CTest`（测试运行器）。构建脚本也会查找编译工具集内置的版本。
- 建议使用 `PowerShell 7`（命令行环境）。仅打包需要 `NSIS 3`（安装包制作工具）。

## 构建与验证

从仓库根目录运行。默认使用 `Release`（发布配置）构建、运行全量测试，成功后更新 `dist/Lume.exe`（本机主程序）并清理临时目录。调试和内存检查时加 `-NoInstall`（跳过安装），保留原有主程序。

```powershell
./build.ps1
# 保留 build 目录以便增量编译，将编译警告视为错误
./build.ps1 -KeepBuild -WarningsAsErrors -NoInstall
# 只运行确定性单元测试，任何跳过都会失败
./build.ps1 -KeepBuild -WarningsAsErrors -TestLabel unit -NoInstall
# 使用调试配置和地址消毒器
./build.ps1 -Config Debug -Asan -TestLabel unit -NoInstall
# 在具备交互桌面的机器上按需分组回归
./build.ps1 -KeepBuild -TestLabel desktop -NoInstall
./build.ps1 -KeepBuild -TestLabel hardware -NoInstall
./build.ps1 -KeepBuild -TestLabel integration -NoInstall
```

`-Config`（构建配置）接受发布配置或 `Debug`（调试配置）。`-WarningsAsErrors`（警告视为错误）对应 `/WX`（编译器严格警告开关）。`-TestLabel`（按标签筛选）只影响测试执行，仍会编译测试目标。使用 `-KeepBuild`（保留构建目录）复用缓存时，每次都要传入希望保留的选项。

`./build.ps1 -SkipTests`（跳过测试目标和执行）仅适合快速编译，不与标签筛选合用。用 `./build.ps1 -Package`（构建并隔离验证安装包）更新发布目录，可追加 `-MakeNsis`（指定安装包编译器路径）。打包仅使用常规发布配置，不能与调试、地址消毒器或跳过安装组合。手动验证步骤见[架构与构建说明](docs/architecture.md#构建和打包)。

## 测试分层

| 标签 | 适用范围 | 验收方式 |
| --- | --- | --- |
| `unit`（单元测试） | 浏览器标签缓存、模拟虚拟桌面隔离、侧栏几何和模拟工作区启动。无需真实桌面交互。 | 正常与地址消毒器构建都必须匹配至少一项，全部通过，零跳过。 |
| `integration`（集成测试） | 系统状态、文件与注册表、更新交接、离屏面板、智能体及跨进程通信。 | 在发布配置全量回归，核对隔离目录、子进程退出与清理。 |
| `desktop`（桌面测试） | 真实或隔离桌面上的窗口、菜单、拖放、动效、外壳恢复。综合测试 `core`（核心功能合集）也会创建真实窗口。 | 记录会话和缩放条件。仅已声明跳过码的测试可在环境不足时返回 77，需说明原因并用合适的实机补测。 |
| `hardware`（硬件相关测试） | 触控板手势同时属于桌面组。 | 自动测试之外，涉及设备行为的改动需在相应硬件上复核。 |

新增测试时在 [CMakeLists.txt](CMakeLists.txt) 登记名称、标签和必要的超时。避免将依赖真实焦点、硬件、网络或时间窗口的测试放进单元组。修改外壳接管逻辑前，先读[桌面恢复指南](docs/desktop-0.13.md)，在隔离环境验证正常退出、异常退出和升级交接。

## 代码与提交

- 遵循 `C++20`（编程语言标准）和 [.editorconfig](.editorconfig)（编辑器配置），使用 `UTF-8`（统一字符编码）、无 `BOM`（字节顺序标记）、`LF`（单换行符）。避免无关的全文件格式化。
- 调用 `Win32`（系统原生接口）时核对窗口身份和归属，释放句柄，处理拒绝访问与迟到回调。禁止注入资源管理器、永久替换系统文件或接管其他工具的预留空间。保留普通用户权限和外壳恢复路径。
- 每个独立阶段建立一个本地 `Git`（版本控制工具）提交。标题简述动词、对象和结果，正文说明原因、风险与验证。提交前运行 `git diff --check`（空白检查）和 `git status`（查看改动），不提交构建产物、用户配置和个人日志。
- 提交 `PR`（合并请求）时按[模板](.github/PULL_REQUEST_TEMPLATE.md)关联问题或路线图编号，列出命令、结果、跳过项与恢复验证。界面变更附脱敏截图和缩放条件，用户可见变更同步说明与[更新日志](CHANGELOG.md)。

## English quick guide

Use Windows 10/11 x64, Visual Studio 2022 C++ Build Tools, Windows SDK, CMake 3.22+ and PowerShell 7. Install the C++ AddressSanitizer component for memory checks. NSIS 3 is only needed to package releases.

Run the three checks above for Release with warnings as errors, the non-empty unit suite with no skips and Debug with ASan. Report environment-dependent skips separately. Use `-NoInstall` to preserve your local executable. Test shell recovery in isolation and protect personal data. Keep changes focused, use UTF-8 without BOM and LF endings, and link your issue, evidence and documentation updates in the pull request. Please follow the [code of conduct](CODE_OF_CONDUCT.md) and [report vulnerabilities privately](SECURITY.md).
