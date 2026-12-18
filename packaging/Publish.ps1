# 仅在程序和安装包均通过验证后切换发布文件。暂存目录与目标同卷。
function Publish-LumeFiles {
    param([string]$Directory, [string[]]$Files, [switch]$Managed)
    $staging = Split-Path -Parent $Files[0]
    $targets = foreach ($file in $Files) { Join-Path $Directory ([IO.Path]::GetFileName($file)) }
    $manifest = Join-Path $Directory 'SHA256SUMS.txt'
    $previous = @()
    if ($Managed -and (Test-Path -LiteralPath $manifest -PathType Leaf)) {
        if ((Get-Item -LiteralPath $manifest -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "发布清单为链接文件，停止读取 $manifest"
        }
        # 上一次生成的清单限定了可清理的文件名和内容。保留改动过的文件及其他输出。
        foreach ($line in (Get-Content -LiteralPath $manifest)) {
            if ($line -cnotmatch '^([0-9a-fA-F]{64})  (Lume-[0-9]+\.[0-9]+\.[0-9]+-(?:Portable|Setup)-x64\.exe)$') { continue }
            $hash = $Matches[1]
            $old = Join-Path $Directory $Matches[2]
            if ($old -in $targets -or $old -in $previous -or !(Test-Path -LiteralPath $old -PathType Leaf)) { continue }
            if (((Get-Item -LiteralPath $old -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) -or
                (Get-FileHash -LiteralPath $old -Algorithm SHA256).Hash -ne $hash) { continue }
            $previous += $old
        }
    }
    $backups = @{}
    $published = @()
    try {
        foreach ($destination in ($targets + $previous)) {
            if (!(Test-Path -LiteralPath $destination)) { continue }
            $entry = Get-Item -LiteralPath $destination -Force
            if ($entry.PSIsContainer -or ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw "发布文件名被目录或链接占用，停止替换 $destination"
            }
            $backup = Join-Path $staging ('previous-' + $entry.Name)
            Move-Item -LiteralPath $destination -Destination $backup
            $backups[$destination] = $backup
        }
        for ($i = 0; $i -lt $Files.Count; ++$i) {
            [IO.File]::Move($Files[$i], $targets[$i])
            $published += $targets[$i]
        }
    } catch {
        foreach ($path in $published) {
            try { Remove-Item -LiteralPath $path -Force } catch {}
        }
        foreach ($path in $backups.Keys) {
            try { Move-Item -LiteralPath $backups[$path] -Destination $path } catch {}
        }
        throw
    }
    foreach ($path in $backups.Values) { Remove-Item -LiteralPath $path -Force }
    Get-Item -LiteralPath $targets | Select-Object FullName, Length
}
