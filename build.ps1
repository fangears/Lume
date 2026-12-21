[CmdletBinding()]
param(
    [switch]$SkipTests,
    [switch]$KeepBuild,
    [switch]$Package,
    [string]$MakeNsis,
    [ValidateSet('Release', 'Debug')][string]$Config = 'Release',
    [switch]$WarningsAsErrors,
    [switch]$Asan,
    [string]$TestLabel,
    [switch]$NoInstall
)
$ErrorActionPreference = 'Stop'
if ($SkipTests -and $TestLabel) { throw '-TestLabel cannot be combined with -SkipTests.' }
if ($Package -and ($Asan -or $Config -ne 'Release' -or $NoInstall)) {
    throw '-Package requires a normal Release build without -Asan or -NoInstall.'
}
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

# Use ASCII literals so Windows PowerShell 5.1 can read this UTF-8 file without a BOM.
function Invoke-LumeBuildStep([string]$Label, [string]$Tool, [string[]]$Arguments, [switch]$RequireUnit) {
    Write-Host $Label
    $log = & $Tool @Arguments
    if ($LASTEXITCODE) {
        $log | Out-Host
        throw "Build failed during $Label"
    }
    if ($RequireUnit -and ($log -match '\*\*\*(Skipped|Not Run)|\((Skipped|Disabled)\)\s*$' -or
            !($log -match '100% tests passed, 0 tests failed out of [1-9]\d*'))) {
        $log | Out-Host
        throw 'Expected at least one unit test and no skipped or disabled tests.'
    }
    $log | Select-String -Pattern 'warning [A-Z]+\d+|\u8B66\u544A [A-Z]+\d+|tests passed|\*\*\*(Skipped|Not Run)' | Out-Host
}

function Clear-LumeIntermediate {
    # Only clean a verified temporary build owned by this script.
    if ($KeepBuild -or !(Test-Path -LiteralPath $build)) { return }
    $path = (Resolve-Path -LiteralPath $build).ProviderPath
    if ($path -ne (Join-Path $root 'build-temp') -or
        ((Get-Item -LiteralPath $path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        !(Test-Path -LiteralPath $marker -PathType Leaf) -or
        [IO.File]::ReadAllText($marker) -ne $root -or
        (Get-ChildItem -LiteralPath $path -Attributes ReparsePoint -Force -Recurse | Select-Object -First 1)) {
        throw "Cannot verify ownership of the temporary directory. Preserving $path"
    }
    Remove-Item -LiteralPath $path -Recurse -Force
}

# Release the lock on exit so concurrent builds cannot clean each other up.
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
        $wx = if ($WarningsAsErrors) { 'ON' } else { 'OFF' }
        $sanitize = if ($Asan) { 'ON' } else { 'OFF' }
        Invoke-LumeBuildStep 'Configure project' $cmake @(
            '-S', $root, '-B', $build, '-G', 'Visual Studio 17 2022', '-A', 'x64',
            "-DBUILD_TESTING=$testing", "-DLUME_WARNINGS_AS_ERRORS=$wx", "-DLUME_ENABLE_ASAN=$sanitize"
        )
        Invoke-LumeBuildStep "Build Lume ($Config)" $cmake @('--build', $build, '--config', $Config, '--parallel', '3')
        if (!$SkipTests) {
            $testArgs = @('--test-dir', $build, '-C', $Config, '--output-on-failure')
            if ($TestLabel) { $testArgs += @('-L', $TestLabel, '--no-tests=error') }
            Invoke-LumeBuildStep 'Run tests' $ctest $testArgs -RequireUnit:($TestLabel -eq 'unit')
        }
        if ($Package) {
            & "$root\tools\Package.ps1" -PayloadPath "$build\Release\Lume.exe" -MakeNsis $MakeNsis -Verify
        } elseif (!$NoInstall) {
            Invoke-LumeBuildStep 'Install executable' $cmake @('--install', $build, '--config', $Config, '--prefix', $dist)
            Write-Host "$dist\Lume.exe"
        }
    } finally { Clear-LumeIntermediate }
} finally { $lock.Dispose() }
