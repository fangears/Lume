# Code signing policy

**The Lume 0.12.0 portable executable and installer are unsigned.** Check your file against the [0.12.0 checksums](https://github.com/fangears/Lume/releases/download/v0.12.0/SHA256SUMS.txt). These verify file integrity only. They do not identify the publisher. Both 0.11.0 downloads are also unsigned and have a [separate checksum list](https://github.com/fangears/Lume/releases/download/v0.11.0/SHA256SUMS.txt).

Lume has applied for free code signing from [SignPath.io](https://signpath.io/) with a certificate issued to the [SignPath Foundation](https://signpath.org/). The application is pending review. Each release will state its signing status.

## Responsibilities

| Role | Maintainer | Responsibility |
| --- | --- | --- |
| Author | [fangears](https://github.com/fangears) | Maintain the application, installer and build scripts. |
| Reviewer | [fangears](https://github.com/fangears) | Review external contributions and changes to the build process. |
| Signing approver | [fangears](https://github.com/fangears) | Check the source revision, build run, product names and versions. Approve each signing request manually. |

The maintainer must use multi-factor authentication on both platforms. The [Windows build](../.github/workflows/windows.yml) runs on a GitHub-hosted runner. It checks out the selected revision of the main branch, tests Lume, verifies the installer in isolation and archives the unsigned files under the commit ID. The workflow cannot publish a release. See [build runs](https://github.com/fangears/Lume/actions/workflows/windows.yml) and [privacy policy](privacy.md).

Only Lume's own programs are in scope. Once signing is available, the signed desktop executable must be the one packaged in the installer. The installer must then be signed and the checksums generated from the final downloads.

## 中文说明

**微光桌面 0.12.0 的快捷版和安装版均未签名。** [0.12.0 文件校验清单](https://github.com/fangears/Lume/releases/download/v0.12.0/SHA256SUMS.txt)可用于检查文件完整性，无法证明发布者身份。0.11.0 的两个版本同样未签名，请使用[该版本的校验清单](https://github.com/fangears/Lume/releases/download/v0.11.0/SHA256SUMS.txt)。

项目已提交开源代码签名申请，正在等待审核。维护者 [fangears](https://github.com/fangears) 负责开发、审查外部贡献和逐次批准签名。签名前应核对公开源码、托管构建记录以及两个文件的产品名称与版本。发布页会注明各版本的签名状态。
