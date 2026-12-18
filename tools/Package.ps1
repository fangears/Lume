[CmdletBinding()]
param(
    [string]$MakeNsis,
    [string]$OutputDirectory,
    [switch]$Verify,
    [string]$PayloadPath
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (!$PayloadPath) { $PayloadPath = Join-Path $root 'dist\Lume.exe' }
if (!(Test-Path -LiteralPath $PayloadPath -PathType Leaf)) { throw '未找到待打包的主程序，请先构建。' }
$payload = (Get-Item -LiteralPath $PayloadPath).FullName
$managed = !$OutputDirectory
if (!$OutputDirectory) { $OutputDirectory = Join-Path $root 'dist\release' }
$resolvedOutput = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
if ($managed) {
    foreach ($dir in (Split-Path -Parent $resolvedOutput), $resolvedOutput) {
        if ((Test-Path -LiteralPath $dir) -and
            ((Get-Item -LiteralPath $dir -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "默认发布目录包含链接，停止替换 $dir"
        }
    }
}
$output = [IO.Directory]::CreateDirectory($resolvedOutput).FullName
$packaging = Join-Path $root 'packaging'
$license = Join-Path $root 'LICENSE'
$notice = Join-Path $root 'NOTICE'
$icon = Join-Path $root 'src\Lume.ico'
foreach ($file in $license, $notice, $icon) {
    if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "缺少发布文件 $file" }
}

function Resolve-LumeCompiler {
    if ($MakeNsis) { return (Get-Item -LiteralPath $MakeNsis -ErrorAction Stop).FullName }
    $command = Get-Command 'makensis.exe' -CommandType Application -ErrorAction Ignore | Select-Object -First 1
    if ($command) { return $command.Source }
    foreach ($base in $env:NSISDIR, "${env:ProgramFiles(x86)}\NSIS", "$env:ProgramFiles\NSIS") {
        if (!$base) { continue }
        foreach ($name in 'Bin\makensis.exe', 'makensis.exe') {
            $candidate = Join-Path $base $name
            if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
        }
    }
    throw '请安装 NSIS（安装包生成工具）3，或用 -MakeNsis 指定官方便携版中 Bin\makensis.exe 的路径。'
}

function New-LumeSetup {
    param(
        [string]$Source, [string]$Version, [string]$Destination,
        [string]$TestDirectory, [string]$TestId
    )
    foreach ($argPath in $Source, $Destination, $icon, $license, $notice, $TestDirectory) {
        if ($argPath -and $argPath.Contains('$')) {
            throw "打包路径不能包含 `$ 字符：$argPath"
        }
    }
    $files = Get-Item -LiteralPath $Source, $license, $notice
    $size = [Math]::Ceiling(($files | Measure-Object -Property Length -Sum).Sum / 1KB)
    $options = @('/NOCONFIG', '/WX', '/V2', '/INPUTCHARSET', 'UTF8', '/OUTPUTCHARSET', 'UTF8',
        "/DPAYLOAD=$Source", "/DOUTPUT=$Destination", "/DVERSION=$Version",
        "/DICON=$icon", "/DLICENSE_FILE=$license", "/DNOTICE_FILE=$notice", "/DSIZE_KB=$size")
    if ($TestDirectory) {
        if ($TestId -notmatch '^[a-f0-9]{32}$') { throw '无效测试标识。' }
        $options += "/DTEST_ROOT=$TestDirectory", "/DTEST_ID=$TestId"
    }
    & $compiler @options (Join-Path $packaging 'Lume.nsi')
    if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $Destination -PathType Leaf)) {
        throw '安装包编译失败。'
    }
}

$compiler = Resolve-LumeCompiler
$info = [Diagnostics.FileVersionInfo]::GetVersionInfo($payload)
if (!$info.FileVersion -or $info.FilePrivatePart -ne 0) { throw '主程序必须包含三段式文件版本号。' }
if ($info.FileDescription -cne 'Lume Desktop') { throw '主程序文件说明必须为 Lume Desktop。' }
$version = "$($info.FileMajorPart).$($info.FileMinorPart).$($info.FileBuildPart)"
$reader = [IO.BinaryReader]::new([IO.File]::OpenRead($payload))
try {
    $reader.BaseStream.Position = 0x3c
    $reader.BaseStream.Position = $reader.ReadUInt32()
    if ($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664) {
        throw '主程序不是适用于 64 位英特尔或兼容处理器的可执行文件。'
    }
} finally { $reader.Dispose() }

# 先在同卷暂存，编译或验证失败时保留原发布文件和摘要。
$stage = Join-Path $output ('.lume-' + [guid]::NewGuid().ToString('N'))
$portable = Join-Path $stage "Lume-$version-Portable-x64.exe"
$setup = Join-Path $stage "Lume-$version-Setup-x64.exe"
$checksums = Join-Path $stage 'SHA256SUMS.txt'
[void][IO.Directory]::CreateDirectory($stage)
try {
    Copy-Item -LiteralPath $payload -Destination $portable
    New-LumeSetup -Source $portable -Version $version -Destination $setup
    . (Join-Path $packaging 'Publish.ps1')
    if ($Verify) {
        . (Join-Path $packaging 'Verify.ps1')
        Test-LumePackage
    }
    $lines = foreach ($path in $portable, $setup) {
        $digest = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
        "$digest  $([IO.Path]::GetFileName($path))"
    }
    [IO.File]::WriteAllLines($checksums, [string[]]$lines, [Text.Encoding]::ASCII)
    Publish-LumeFiles -Directory $output -Files $portable,$setup,$checksums -Managed:$managed
} finally {
    foreach ($path in $portable, $setup, $checksums) {
        if (Test-Path -LiteralPath $path -PathType Leaf) { Remove-Item -LiteralPath $path -Force }
    }
    foreach ($leftover in (Get-ChildItem -LiteralPath $stage -Filter 'previous-*' -File -Force -ErrorAction Ignore)) {
        Remove-Item -LiteralPath $leftover.FullName -Force
    }
    if (!(Get-ChildItem -LiteralPath $stage -Force)) { [IO.Directory]::Delete($stage) }
}
