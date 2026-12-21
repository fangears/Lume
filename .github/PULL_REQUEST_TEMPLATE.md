## 关联问题与改动

<!-- 填写问题链接或路线图编号，说明原有行为、改动与用户可见影响。 -->

## 验证记录

<!-- 列出命令和结果、跳过项及原因。不适用的检查请注明理由。界面变更请附脱敏截图和显示器缩放信息。 -->

- [ ] 已运行 `./build.ps1 -KeepBuild -WarningsAsErrors -NoInstall`，发布配置全量测试通过。
- [ ] 已运行 `./build.ps1 -KeepBuild -WarningsAsErrors -TestLabel unit -NoInstall`，单元测试非空且零跳过。
- [ ] 已用地址消毒器运行单元测试，未发现内存错误。
- [ ] 已检查退出、异常终止和更新交接对系统任务栏、桌面图标、工作区恢复的影响。
- [ ] 已检查隐私、兼容性和配置迁移影响，补充相关回归测试。
- [ ] 已同步文档与 [更新日志](https://github.com/fangears/Lume/blob/main/CHANGELOG.md)。
