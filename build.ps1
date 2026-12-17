[CmdletBinding()]
param(
    [switch]$SkipTests,
    [switch]$KeepBuild,
    [switch]$Package,
    [string]$MakeNsis
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$cmake = (Get-Command cmake.exe -ErrorAction Ignore).Source
if (!$cmake) {
    $where = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $where -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
}
if (!(Test-Path $cmake)) { throw 'CMake and Visual Studio C++ Build Tools 2022 required.' }
$ctest = Join-Path (Split-Path $cmake) 'ctest.exe'
$dist = [IO.Directory]::CreateDirectory((Join-Path $root 'dist')).FullName
$build = if ($KeepBuild) { Join-Path $root 'build' } else { Join-Path $root 'build-temp' }
$marker = Join-Path $build '.lume-build'

function Invoke-LumeBuildStep([string]$Label, [string]$Tool, [string[]]$Arguments) {
    Write-Host $Label
    $log = & $Tool @Arguments
    if ($LASTEXITCODE) {
        $log | Out-Host
        throw "构建中止，$Label"
    }
    $log | Select-String -Pattern 'warning [A-Z]+\d+|警告 [A-Z]+\d+|tests passed' | Out-Host
}

function Clear-LumeIntermediate {
    # 只处理脚本自己的临时目录。保留手动构建、调试目录和任何未标记的同名目录。
    if ($KeepBuild -or !(Test-Path -LiteralPath $build)) { return }
    $path = (Resolve-Path -LiteralPath $build).ProviderPath
    if ($path -ne (Join-Path $root 'build-temp') -or
        ((Get-Item -LiteralPath $path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        !(Test-Path -LiteralPath $marker -PathType Leaf) -or
        [IO.File]::ReadAllText($marker) -ne $root -or
        (Get-ChildItem -LiteralPath $path -Attributes ReparsePoint -Force -Recurse | Select-Object -First 1)) {
        throw "无法确认临时目录的归属，保留原文件 $path"
    }
    Remove-Item -LiteralPath $path -Recurse -Force
}

# 锁随进程退出释放，防止同时运行的脚本清理对方的文件。
$lock = [IO.FileStream]::new((Join-Path $dist '.lume-build.lock'), [IO.FileMode]::CreateNew,
    [IO.FileAccess]::Write, [IO.FileShare]::None, 1, [IO.FileOptions]::DeleteOnClose)
try {
    if (!$KeepBuild) {
        Clear-LumeIntermediate
        [void](New-Item -Path $build -ItemType Directory)
        [IO.File]::WriteAllText($marker, $root)
    }
    try {
        $testing = if ($SkipTests) { 'OFF' } else { 'ON' }
        Invoke-LumeBuildStep '配置工程' $cmake @('-S', $root, '-B', $build, '-G', 'Visual Studio 17 2022', '-A', 'x64', "-DBUILD_TESTING=$testing")
        Invoke-LumeBuildStep '编译微光桌面' $cmake @('--build', $build, '--config', 'Release', '--parallel', '3')
        if (!$SkipTests) {
            Invoke-LumeBuildStep '运行测试' $ctest @('--test-dir', $build, '-C', 'Release', '--output-on-failure')
        }
        if ($Package) {
            & "$root\tools\Package.ps1" -PayloadPath "$build\Release\Lume.exe" -MakeNsis $MakeNsis -Verify
        } else {
            Invoke-LumeBuildStep '更新主程序' $cmake @('--install', $build, '--config', 'Release', '--prefix', $dist)
            Write-Host "$dist\Lume.exe"
        }
    } finally { Clear-LumeIntermediate }
} finally { $lock.Dispose() }
