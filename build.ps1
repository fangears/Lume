param([switch]$SkipTests)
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
& $cmake -S $root -B "$root\build" -G 'Visual Studio 17 2022' -A x64 "-DBUILD_TESTING=$(if ($SkipTests) {'OFF'} else {'ON'})"
if ($LASTEXITCODE) { throw 'Configure failed' }
& $cmake --build "$root\build" --config Release --parallel
if ($LASTEXITCODE) { throw 'Build failed' }
if (!$SkipTests) {
    & $ctest --test-dir "$root\build" -C Release --output-on-failure
    if ($LASTEXITCODE) { throw 'Tests failed' }
}
& $cmake --install "$root\build" --config Release --prefix "$root\dist"
if ($LASTEXITCODE) { throw 'Install failed. Close the previous Lume process first.' }
