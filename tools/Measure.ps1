param([switch]$Original, [ValidateRange(1,3600)][int]$Seconds = 30)
$ErrorActionPreference = 'Stop'
$names = if ($Original) { @('muelle','StageManagerForWindows','pecofence','pecofence-shell','pecofence-watchdog') } else { @('Lume') }
function Get-ProcessSample {
    Get-Process -Name $names | ForEach-Object {
        [pscustomobject]@{Id=$_.Id;Name=$_.ProcessName;Time=$_.TotalProcessorTime.TotalMilliseconds;Working=$_.WorkingSet64;Private=$_.PrivateMemorySize64;Handles=$_.HandleCount}
    } | Sort-Object Id
}
$sample = @(Get-ProcessSample)
$clock = [System.Diagnostics.Stopwatch]::StartNew()
Start-Sleep -Seconds $Seconds
$end = @(Get-ProcessSample)
$clock.Stop()
if (($end.Id -join ',') -ne ($sample.Id -join ',')) { throw 'The process set changed during measurement.' }
$ms = ($end.Time | Measure-Object -Sum).Sum - ($sample.Time | Measure-Object -Sum).Sum
[pscustomobject]@{
    Label=if ($Original) {'Original'} else {'Lume'}
    Processes=$end.Count
    ElapsedSeconds=[Math]::Round($clock.Elapsed.TotalSeconds,3)
    CpuMs=[Math]::Round($ms,2)
    OneCorePercent=[Math]::Round(100*$ms/$clock.Elapsed.TotalMilliseconds,4)
    LogicalCores=[Environment]::ProcessorCount
    WorkingSetMiB=[Math]::Round(($end.Working | Measure-Object -Sum).Sum / 1MB,2)
    PrivateCommitMiB=[Math]::Round(($end.Private | Measure-Object -Sum).Sum / 1MB,2)
    Handles=($end.Handles | Measure-Object -Sum).Sum
}
