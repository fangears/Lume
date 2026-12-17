# 用智能体整理桌面

从 0.15.0 起，`Lume`（微光桌面）的新配置默认显示分区并按类型分类。可以让本机 `Agent`（智能体）按工作项目或个人习惯整理分区。它只需读取清单并提交一份计划。文件仍在原路径，关闭自动分类后新出现的项目留在「未分区」。

## 三步整理

| 步骤 | 命令 | 结果 |
| --- | --- | --- |
| 读取 | `Lume.exe --desktop-list --output before.json` | 列出当前分区及个人、公共桌面的可整理项目 |
| 预览 | `Lume.exe --desktop-preview plan.json --output preview.json` | 校验计划，返回预计布局，保留现有设置 |
| 应用 | `Lume.exe --desktop-apply plan.json --output after.json` | 全部校验通过后保存分区，返回保存的布局 |

运行中的微光会接收命令并刷新界面。未运行时可离线整理，下次启动会载入布局。每一步都要等进程结束并检查退出码。省略 `--output`（结果文件选项）可从标准输出读取结果。指定结果文件时，请使用桌面目录以外的新 `.json` 文件，避免覆盖已有内容或改变桌面清单。清单含完整路径，请只向可信的本地工具提供。

## 计划示例

计划使用 `UTF-8`（统一字符编码）保存为 `JSON`（结构化数据格式）。将 `ifRevision`（预期清单版本）替换为整理前清单的 `revision`（版本摘要），将示例路径换成清单中 `files`（桌面项目列表）的 `path`（完整路径）。这能区分个人桌面和公共桌面的同名文件。

```json
{
  "version": 1,
  "ifRevision": "替换成 before.json 中的版本摘要",
  "showZones": true,
  "autoZones": false,
  "zones": [
    {
      "name": "本周交付",
      "items": ["C:\\Users\\Example\\Desktop\\周报.docx"],
      "bounds": [36, 88, 380, 228],
      "sort": "modified",
      "descending": true
    },
    {
      "name": "偶尔使用",
      "items": ["C:\\Users\\Public\\Desktop\\会议工具.lnk"],
      "folded": true
    }
  ]
}
```

| 字段 | 含义 |
| --- | --- |
| `version` | 计划格式版本，必填，固定为 `1` |
| `ifRevision` | 建议填写。清单变化时整份计划停止。预览返回的是预计版本，应用同一份计划时继续使用整理前版本 |
| `showZones`、`autoZones` | 是否显示分区、是否将未指定的项目按类型分类。省略时保留原设置 |
| `zones` | 要修改的分区列表。未提及的分区与项目保留原有设置 |
| `name`、`id` | 按名称复用或新建自定义分区。存在重名时使用清单中的分区编号。两项同时提供时须与已有分区匹配 |
| `items` | 要移入此自定义分区的完整路径。每个项目在整份计划中最多出现一次 |
| `unassign` | 顶层字段。列出要移出自定义分区的完整路径，回到「未分区」或按类型分类 |
| `bounds` | 依次设置相对工作区的横坐标、纵坐标、宽、高，单位为逻辑像素。显示时按屏幕约束。空数组表示自动放置 |
| `folded` | 是否折叠分区 |
| `sort`、`descending` | 排序方式与是否降序。支持 `default`（默认）、`name`（名称）、`type`（类型）、`modified`（修改时间）、`created`（创建时间）、`size`（大小） |

分区名最多 36 个编码单元。包括内置分区在内最多 64 个分区。计划上限为 1 兆字节，结果上限为 8 兆字节。未知字段、无效路径、重复指定、保存失败均会中止操作。命令不会执行快捷方式、读取文件正文、移动、改名或删除桌面原件。

## 在命令行等待结果

`PowerShell`（命令行工具）中可用以下示例等待图形程序退出。请在微光程序所在目录运行。

```powershell
$exe = (Resolve-Path -LiteralPath '.\Lume.exe').Path
$work = Join-Path ([IO.Path]::GetTempPath()) ([Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work | Out-Null

function Invoke-LumeDesktopPlan([string]$Operation, [string]$ResultName) {
    $command = "--desktop-$Operation"
    if ($Operation -ne 'list') { $command += ' plan.json' }
    $process = Start-Process -FilePath $exe -WorkingDirectory $work -WindowStyle Hidden `
        -ArgumentList "$command --output $ResultName" -Wait -PassThru
    $output = Join-Path $work $ResultName
    if ($process.ExitCode -ne 0) { throw "微光退出码 $($process.ExitCode)，请检查 $output" }
    Get-Content -LiteralPath $output -Raw -Encoding UTF8 | ConvertFrom-Json
}

$before = Invoke-LumeDesktopPlan list before.json
$before.files | Format-Table name, path, zone
$work
```

将计划保存到上方打印的目录，文件名为 `plan.json`。执行 `Invoke-LumeDesktopPlan preview preview.json` 并核对文件归属。确认符合预期后执行 `Invoke-LumeDesktopPlan apply after.json`。

**退出码**　`0` 成功，`2` 参数有误，`3` 计划或清单无效，`4` 读写失败，`5` 实例正忙，`6` 清单已变化，`7` 未收到有效确认。读写失败或没有确认时先重新读取清单，核对是否已经保存，再决定是否重试。
