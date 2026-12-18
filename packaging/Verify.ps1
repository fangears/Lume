# 由 tools\Package.ps1 -Verify 调用。仅运行另行编译的验证安装包，不启动微光。
function Test-LumePackage {
    $id = [guid]::NewGuid().ToString('N')
    $parent = $stage
    $case = Join-Path $parent "verify-$id"
    $location = Join-Path $case 'Installed'
    $programs = Join-Path $case 'Programs'
    $scratch = Join-Path $case 'Temp'
    $key = "HKCU:\Software\Lume.PackageTest.$id"
    $runKey = "HKCU:\Software\Lume.PackageTest.Startup.$id"
    $appPathRoot = "HKCU:\Software\Lume.PackageTest.AppPaths.$id"
    $appPathKey = "$appPathRoot\Lume.exe"
    $runName = 'fangears.Lume'
    $link = Join-Path $programs '微光桌面安装验证 (Lume).lnk'
    $legacyLink = Join-Path $programs '微光桌面安装验证.lnk'
    $exe = Join-Path $location 'Lume.exe'
    $command = '"' + $exe + '" --quiet'
    $uninstall = Join-Path $location 'Uninstall.exe'
    $first = Join-Path $case 'setup-old.exe'
    $update = Join-Path $case 'setup-new.exe'
    $legacy = Join-Path $case 'fixture.exe'
    $savedTemp, $savedTmp = $env:TEMP, $env:TMP

    function Assert-LumeTest([bool]$Ok, [string]$Description) {
        if (!$Ok) { throw "安装包验证失败，$Description" }
    }
    function Invoke-LumeTestSetup([string]$Path, [switch]$Reject) {
        Assert-LumeTest ($Path -in $first, $update, $uninstall) '拒绝执行验证目录之外的程序。'
        $argsList = if ($Path -eq $uninstall -and $Reject) { @('/S', "_?=$location") } else { @('/S') }
        $job = Start-Process -FilePath $Path -WorkingDirectory $case -ArgumentList $argsList -WindowStyle Hidden -Wait -PassThru
        Assert-LumeTest (($job.ExitCode -ne 0) -eq $Reject.IsPresent) "安装或卸载返回代码 $($job.ExitCode)。"
    }
    function Get-LumeHash([string]$Path) {
        return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
    }
    function Test-LumeReleaseFiles {
        $directory = [IO.Directory]::CreateDirectory((Join-Path $case 'release')).FullName
        $source = [IO.Directory]::CreateDirectory((Join-Path $case 'input')).FullName
        $names = 'Lume-0.0.2-Portable-x64.exe', 'Lume-0.0.2-Setup-x64.exe', 'SHA256SUMS.txt'
        $inputs = foreach ($name in $names) { Join-Path $source $name }
        $old = Join-Path $directory 'Lume-0.0.1-Portable-x64.exe'
        $changed = Join-Path $directory 'Lume-0.0.1-Setup-x64.exe'
        $other = Join-Path $directory 'notes.txt'
        $manifest = Join-Path $directory 'SHA256SUMS.txt'
        foreach ($file in $old, $changed, $other) { [IO.File]::WriteAllText($file, 'old') }
        $hash = Get-LumeHash $old
        [IO.File]::WriteAllLines($manifest, [string[]]@(
            "$hash  Lume-0.0.1-Portable-x64.exe", "$hash  Lume-0.0.1-Setup-x64.exe", "$hash  notes.txt"))
        [IO.File]::WriteAllText($changed, 'edited')
        $before = Get-LumeHash $manifest

        # 第二件文件缺失，模拟替换到一半失败。上一套程序与清单必须恢复。
        [IO.File]::WriteAllText($inputs[0], 'new')
        $failed = $false
        try { Publish-LumeFiles -Directory $directory -Files $inputs -Managed | Out-Null }
        catch { $failed = $true }
        Assert-LumeTest ($failed -and (Get-LumeHash $manifest) -eq $before -and (Get-LumeHash $old) -eq $hash -and
            !(Test-Path -LiteralPath (Join-Path $directory $names[0]))) '打包失败未恢复前一版。'
        foreach ($managed in $false, $true, $true) {
            foreach ($inputFile in $inputs) { [IO.File]::WriteAllText($inputFile, 'new') }
            if (!$managed) { Copy-Item -LiteralPath $manifest -Destination $inputs[2] -Force }
            Publish-LumeFiles -Directory $directory -Files $inputs -Managed:$managed | Out-Null
            Assert-LumeTest ((Test-Path -LiteralPath $old) -ne $managed -and
                [IO.File]::ReadAllText($changed) -ceq 'edited' -and (Get-LumeHash $other) -eq $hash -and
                @(Get-ChildItem -LiteralPath $directory -File).Count -eq (6-[int]$managed) -and
                !(Get-ChildItem -LiteralPath $source -Force)) '重复打包有残留，或误删了保留文件。'
        }
    }
    function Confirm-LumeInstall([string]$Expected, [string]$Image) {
        $entry = Get-ItemProperty -LiteralPath $key
        Assert-LumeTest ($entry.InstallLocation -eq $location -and $entry.DisplayVersion -eq $Expected -and
            $entry.DisplayName -eq '微光桌面安装验证 (Lume)') '登记版本、显示名或目录不匹配。'
        $appPath = Get-ItemProperty -LiteralPath $appPathKey
        Assert-LumeTest ($appPath.'(default)' -eq $exe -and $appPath.Path -eq $location) 'App Paths 登记不匹配。'
        Assert-LumeTest ($entry.UninstallString -eq ('"' + $uninstall + '"') -and
            $entry.QuietUninstallString -eq ('"' + $uninstall + '" /S')) '卸载命令不匹配。'
        Assert-LumeTest ($entry.Publisher -eq 'fangears' -and (Test-Path -LiteralPath $uninstall)) '发布者或卸载程序缺失。'
        $installed = Get-Item -LiteralPath $exe, $uninstall, (Join-Path $location 'LICENSE'), (Join-Path $location 'NOTICE')
        $kib = [Math]::Ceiling(($installed | Measure-Object -Property Length -Sum).Sum / 1KB)
        Assert-LumeTest ($entry.EstimatedSize -ge $kib -and $entry.EstimatedSize -le ($kib + 1)) '安装占用空间登记不匹配。'
        Assert-LumeTest ((Get-LumeHash $exe) -eq (Get-LumeHash $Image)) '主程序内容有变化。'
        Assert-LumeTest ($entry.'File.Lume' -eq (Get-LumeHash $exe) -and
            $entry.'File.Uninstall' -eq (Get-LumeHash $uninstall) -and
            $entry.'File.Shortcut' -eq (Get-LumeHash $link)) '文件登记摘要不匹配。'
        foreach ($name in 'LICENSE', 'NOTICE') {
            Assert-LumeTest ((Get-LumeHash (Join-Path $location $name)) -eq (Get-LumeHash (Join-Path $root $name))) "缺少许可或署名文件 $name。"
        }
        Assert-LumeTest (Test-Path -LiteralPath $link) '快捷方式未生成。'
        # 非中文系统上的脚本宿主会按系统代码页打开快捷方式。先核对真实中文
        # 文件名和摘要，再在同一目录读取字节相同的副本，保留相对路径语义。
        $inspection = Join-Path $programs 'Inspect.lnk'
        Copy-Item -LiteralPath $link -Destination $inspection
        $shell = New-Object -ComObject WScript.Shell
        try {
            $shortcut = $shell.CreateShortcut($inspection)
            Assert-LumeTest ($shortcut.TargetPath -eq $exe) "快捷方式目标不正确，实际路径 $($shortcut.TargetPath)。"
            Assert-LumeTest ($shortcut.WorkingDirectory.TrimEnd('\') -eq $location) "快捷方式工作目录不正确，实际目录 $($shortcut.WorkingDirectory)。"
            Assert-LumeTest (!$shortcut.Arguments) '快捷方式包含意外参数。'
        } finally {
            if ($shortcut) { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($shortcut) }
            [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($shell)
            Remove-Item -LiteralPath $inspection -Force
        }
    }
    Assert-LumeTest (!(Test-Path -LiteralPath $case) -and !(Test-Path -LiteralPath $key) -and
        !(Test-Path -LiteralPath $runKey) -and !(Test-Path -LiteralPath $appPathRoot)) '验证标识已存在。'
    try {
        foreach ($path in $location, $programs, $scratch) { [void][IO.Directory]::CreateDirectory($path) }
        $env:TEMP = $scratch
        $env:TMP = $scratch
        Test-LumeReleaseFiles
        Assert-LumeTest ((Get-LumeHash $portable) -eq (Get-LumeHash $payload)) '快捷版和原程序内容不一致。'
        foreach ($item in $portable, $setup) {
            $metadata = [Diagnostics.FileVersionInfo]::GetVersionInfo($item)
            Assert-LumeTest ($metadata.ProductName -ceq 'Lume' -and $metadata.ProductVersion -ceq $version -and
                $metadata.FileVersion -ceq $version) '程序和安装包的产品名称与版本必须一致。'
        }
        $portableInfo = [Diagnostics.FileVersionInfo]::GetVersionInfo($portable)
        Assert-LumeTest ($portableInfo.FileDescription -ceq 'Lume Desktop') '主程序文件说明必须为 Lume Desktop。'
        $setupInfo = [Diagnostics.FileVersionInfo]::GetVersionInfo($setup)
        Assert-LumeTest ($setupInfo.FileDescription -ceq '微光桌面安装程序') '安装程序文件说明必须为 微光桌面安装程序。'
        $binary = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($setup))
        Assert-LumeTest ($binary -match '<requestedExecutionLevel\s+level="asInvoker"') '安装程序请求了额外权限。'
        Copy-Item -LiteralPath $portable -Destination $legacy
        [IO.File]::AppendAllText($legacy, "isolated fixture $id")
        New-LumeSetup -Source $legacy -Version '0.0.0' -Destination $first -TestDirectory $case -TestId $id
        New-LumeSetup -Source $portable -Version $version -Destination $update -TestDirectory $case -TestId $id

        # 未登记的同名程序和外部快捷方式都不可覆盖。
        foreach ($occupied in $exe, $link) {
            [IO.File]::WriteAllText($occupied, $id)
            Invoke-LumeTestSetup $first -Reject
            Assert-LumeTest ([IO.File]::ReadAllText($occupied) -eq $id -and !(Test-Path -LiteralPath $key)) '覆盖了同名文件。'
            Remove-Item -LiteralPath $occupied -Force
        }
        $keep = Join-Path $location 'personal-settings.ini'
        [IO.File]::WriteAllText($keep, $id)
        Invoke-LumeTestSetup $first
        Confirm-LumeInstall '0.0.0' $legacy
        Assert-LumeTest (!(Test-Path -LiteralPath $runKey)) '初次安装不应自动登记登录启动项。'
        [void](New-Item -Path $runKey)
        [void](New-ItemProperty -LiteralPath $runKey -Name $runName -PropertyType String -Value $command)
        [void](New-ItemProperty -LiteralPath $runKey -Name 'Other' -PropertyType String -Value $id)
        # 锁定主程序验证预检。锁定后替换的署名文件，验证已替换的主程序会回退。
        $installedNotice = Join-Path $location 'NOTICE'
        foreach ($occupied in $exe, $installedNotice) {
            $lock = [IO.File]::Open($occupied, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
            try { Invoke-LumeTestSetup $update -Reject } finally { $lock.Dispose() }
            Confirm-LumeInstall '0.0.0' $legacy
            Assert-LumeTest (!(Get-ChildItem -LiteralPath $location -Directory -Force)) '回退后残留暂存目录。'
        }
        Invoke-LumeTestSetup $update
        Confirm-LumeInstall $version $portable
        Assert-LumeTest ((Get-ItemPropertyValue -LiteralPath $runKey -Name $runName) -ceq $command) '升级改变了登录启动项。'
        # 模拟旧版纯中文快捷方式升级平滑迁移为双语快捷方式，避免开始菜单重复图标。
        Move-Item -LiteralPath $link -Destination $legacyLink -Force
        Invoke-LumeTestSetup $update
        Confirm-LumeInstall $version $portable
        Assert-LumeTest (!(Test-Path -LiteralPath $legacyLink) -and (Test-Path -LiteralPath $link)) '升级未迁移旧版快捷方式。'
        Invoke-LumeTestSetup $first -Reject
        Confirm-LumeInstall $version $portable
        Invoke-LumeTestSetup $update
        Confirm-LumeInstall $version $portable
        Assert-LumeTest ((Get-ItemPropertyValue -LiteralPath $runKey -Name $runName) -ceq $command) '重装改变了登录启动项。'

        # 锁定后置文件验证卸载阶段回退，主程序、登记信息和暂存目录均不得受损。
        $lock = [IO.File]::Open($installedNotice, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
        try { Invoke-LumeTestSetup $uninstall -Reject } finally { $lock.Dispose() }
        Confirm-LumeInstall $version $portable
        Assert-LumeTest (!(Get-ChildItem -LiteralPath $location -Directory -Force)) '卸载回退后残留暂存目录。'

        # 模拟用户以相同长度、相同时间戳替换同名文件。升级与卸载都不得覆盖。
        $bytes = [IO.File]::ReadAllBytes($installedNotice)
        $timestamp = [IO.File]::GetLastWriteTimeUtc($installedNotice)
        $bytes[0] = $bytes[0] -bxor 1
        [IO.File]::WriteAllBytes($installedNotice, $bytes)
        [IO.File]::SetLastWriteTimeUtc($installedNotice, $timestamp)
        $changed = Get-LumeHash $installedNotice
        Invoke-LumeTestSetup $update -Reject
        Invoke-LumeTestSetup $uninstall
        $remaining = Get-ItemProperty -LiteralPath $runKey
        Assert-LumeTest (!$remaining.PSObject.Properties[$runName] -and $remaining.Other -ceq $id) '卸载没有准确清理本安装的启动项。'
        foreach ($removed in $exe, $uninstall, $link, $key, $appPathKey, (Join-Path $location 'LICENSE')) {
            Assert-LumeTest (!(Test-Path -LiteralPath $removed)) "卸载后仍有 $removed。"
        }
        Assert-LumeTest ([IO.File]::ReadAllText($keep) -eq $id) '卸载删除了个人文件。'
        Assert-LumeTest ((Get-LumeHash $installedNotice) -eq $changed) '卸载删除了同名个人文件。'
        Remove-Item -LiteralPath $keep, $installedNotice -Force
        # 仅路径大小写不同仍属于本安装，卸载应准确清理。
        $lowerCommand = '"' + $exe.ToLowerInvariant() + '" --quiet'
        [void](New-ItemProperty -LiteralPath $runKey -Name $runName -PropertyType String -Value $lowerCommand -Force)
        Invoke-LumeTestSetup $update
        Invoke-LumeTestSetup $uninstall
        Assert-LumeTest (!(Get-ItemProperty -LiteralPath $runKey).PSObject.Properties[$runName]) '卸载未清理路径大小写不同的本安装启动项。'

        # 便携版、同长度不同参数、附加参数和不同值类型均不属于本安装。仅操作独立测试键。
        foreach ($item in @(
            @{ Type = 'String'; Command = ('"' + $legacy + '" --quiet') },
            @{ Type = 'String'; Command = $command.Replace('--quiet', '--Quiet') },
            @{ Type = 'String'; Command = ($command + ' --settings') },
            @{ Type = 'ExpandString'; Command = $command }
        )) {
            [void](New-ItemProperty -LiteralPath $runKey -Name $runName -PropertyType $item.Type -Value $item.Command -Force)
            Invoke-LumeTestSetup $update
            Invoke-LumeTestSetup $uninstall
            Assert-LumeTest ((Get-ItemPropertyValue -LiteralPath $runKey -Name $runName) -ceq $item.Command) '卸载误删了同名启动项。'
        }
        Assert-LumeTest (!(Test-Path -LiteralPath $location)) '卸载未清理空的安装目录。'
        Write-Host '隔离验证通过，已检查同名文件保护、安装、锁定保护、升级、拒绝降级、重装、开始菜单、登录启动项、许可文件和卸载还原。'
    } finally {
        $env:TEMP, $env:TMP = $savedTemp, $savedTmp
        if (Test-Path -LiteralPath $key) { Remove-Item -LiteralPath $key -Force }
        if (Test-Path -LiteralPath $runKey) { Remove-Item -LiteralPath $runKey -Force }
        if (Test-Path -LiteralPath $appPathRoot) { Remove-Item -LiteralPath $appPathRoot -Recurse -Force }
        if (Test-Path -LiteralPath $case) {
            $resolved = (Resolve-Path -LiteralPath $case).ProviderPath
            if ((Split-Path -Parent $resolved) -ne $parent -or (Split-Path -Leaf $resolved) -ne "verify-$id") {
                throw '验证目录不匹配，停止清理。'
            }
            Remove-Item -LiteralPath $resolved -Recurse -Force
        }
    }
}
