# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs pen-latency measurements on a Windows device inside the interactive
# desktop session (started through the scheduled task that setup-surface.ps1
# registers). Parameters come from request.json next to this script:
#
#   { "target": "LibrePaint" | "Krita" | "PenProbe",
#     "runs": 5, "app": "<path to the executable>",
#     "settleSeconds": 12, "inject": { <PenInject.Options fields> },
#     "capture": false, "presentmon": "on",
#     "env": { "LIBREPAINT_L1_SWAP_INTERVAL": "0" } }
#
# With "capture": true, windows_capture.exe replays plan.csv (written by
# trajectory.py) next to this script and records the screen with DXGI
# Desktop Duplication instead of PenInject.cs replaying its own trajectory.
#
# Each run writes <root>\runs\<id>-<n>\ with presentmon.csv, probe.csv
# (LibrePaint and PenProbe), inject.csv, capture.csv (capture mode) and
# meta.txt. PresentMon records the app process by its process ID with one
# fixed session name; the runner stops that session before and after the run
# and records whether the session started and how large the log is. meta.txt
# also records the timer resolution, the foreground window and the app process
# settings at the start, after the first window and before the capture.
# status.txt reports progress and ends with "done" or "failed: <reason>".
# A run fails when %LOCALAPPDATA%\librepaintcrash.log gains "Error occurred on"
# records during it: the application crashed without exiting (2026-12-08),
# so its values cannot be compared with a run that did not crash.
#
# Before each run the runner waits for the device to cool. On 2026-11-21 the
# measuring device limited the CPU package to 3-9 W once the maximum
# HighPrecisionTemperature of Win32_PerfFormattedData_Counters_
# ThermalZoneInformation reached about 50 C, from 25-32 W when cold. A load on
# every core from 44 C held 220 % performance for 28 s and dropped above
# 50 C; started at 49 C it stayed near 9 W from the beginning, and about six
# minutes of idle from 49 C reached 42 C. A run started while the device is
# hot therefore records values that cannot be compared with a cool one. The
# wait reads that temperature every five seconds and returns once it is below
# 45 C for two samples in a row, with a 900 s cap. It runs in its own process
# so a blocked WMI read cannot hold the runner.
#
# Before a LibrePaint run the runner pins the brush colors in kritarc to a
# black foreground and a white background. A leftover white foreground made
# the synthetic strokes invisible on the white canvas, so the capture held only
# the brush outline and the prediction line (2026-11-21). The whole file is
# restored after the application exits, as for the scenario's kritarc keys.

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$status = Join-Path $here 'status.txt'
$script:runStatus = $null
Set-Content -Path $status -Value 'starting'

# run-ui-check-windows.sh starts the UI check through this same scheduled task,
# so the check also runs in the logged-on interactive desktop. The marker file
# exists only for the run that the tool starts, and the tool removes it.
$uiCheckRequest = Join-Path $here 'ui-check-request.json'
if (Test-Path -LiteralPath $uiCheckRequest) {
    & (Join-Path $here 'ui-check-windows.ps1')
    exit 0
}

function Log([string]$text) {
    Add-Content -Path $status -Value $text
    # Keep each run's own progress: the next run overwrites the shared
    # status.txt, which hid the progress lines of an earlier run (2026-11-10).
    if ($script:runStatus) { Add-Content -Path $script:runStatus -Value $text }
}

# The application's crash log is append-only. A launch that adds
# "Error occurred on" records has crashed even while the process stays alive
# (2026-12-08), so the values of that run do not belong to the measurement.
$crashLogPath = if ($env:LOCALAPPDATA) { Join-Path $env:LOCALAPPDATA 'librepaintcrash.log' } else { $null }

function Get-CrashRecordLines([string]$path) {
    if (-not $path -or -not (Test-Path -LiteralPath $path)) { return @() }
    return @(Select-String -LiteralPath $path -SimpleMatch -Pattern 'Error occurred on' `
        -ErrorAction SilentlyContinue | ForEach-Object { $_.Line })
}

# The end-of-run count must tell "no record" apart from "could not read the
# log". An unreadable log is written to meta.txt as unreadable instead of 0,
# so a later analysis never reads it as a run without a new record.
function Test-CrashLogReadable([string]$path) {
    if (-not $path -or -not (Test-Path -LiteralPath $path)) { return $false }
    try {
        $null = Get-Content -LiteralPath $path -TotalCount 1 -ErrorAction Stop
        return $true
    } catch {
        return $false
    }
}

# Launch-time facts that can latch the hover state of one run (L1 of Issue
# #108): the system timer resolution, which window is in front, and the app
# process settings. Each is written to meta.txt so a later analysis can tell
# the two states apart without changing the application.
$probeSource = @'
using System;
using System.Runtime.InteropServices;
public static class L1Probe
{
    [DllImport("ntdll.dll")]
    public static extern int NtQueryTimerResolution(out uint minimum, out uint maximum, out uint current);
    [DllImport("user32.dll")]
    public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")]
    public static extern bool IsIconic(IntPtr window);
    [DllImport("user32.dll")]
    public static extern bool SetForegroundWindow(IntPtr window);
    [DllImport("user32.dll")]
    public static extern bool ShowWindow(IntPtr window, int command);
}
'@
try { Add-Type -TypeDefinition $probeSource } catch { Log ("probe type unavailable: " + $_.Exception.Message) }

function Get-TimerResolution {
    try {
        [uint32]$minimum = 0
        [uint32]$maximum = 0
        [uint32]$current = 0
        [void][L1Probe]::NtQueryTimerResolution([ref]$minimum, [ref]$maximum, [ref]$current)
        return "min100ns=$minimum current100ns=$current max100ns=$maximum"
    } catch { return 'unavailable' }
}

function Get-Foreground {
    try {
        $window = [L1Probe]::GetForegroundWindow()
        [uint32]$ownerPid = 0
        [void][L1Probe]::GetWindowThreadProcessId($window, [ref]$ownerPid)
        $name = ''
        try { $name = (Get-Process -Id $ownerPid -ErrorAction Stop).ProcessName } catch { }
        return [pscustomobject]@{
            hwnd = $window
            pid = $ownerPid
            name = $name
            visible = [L1Probe]::IsWindowVisible($window)
            iconic = [L1Probe]::IsIconic($window)
        }
    } catch {
        return [pscustomobject]@{ hwnd = [IntPtr]::Zero; pid = 0; name = 'unavailable'; visible = $false; iconic = $false }
    }
}

function Write-LaunchFacts($dir, $stage, $app) {
    $foreground = Get-Foreground
    $lines = @(
        "timer_resolution_$stage=$(Get-TimerResolution)",
        "foreground_$stage=pid=$($foreground.pid) name=$($foreground.name) visible=$($foreground.visible) iconic=$($foreground.iconic)"
    )
    if ($app) {
        $lines += "app_foreground_$stage=$($foreground.pid -eq $app.Id)"
        try {
            $lines += "app_priority_$stage=$($app.PriorityClass)"
            $lines += "app_affinity_$stage=$($app.ProcessorAffinity)"
        } catch { }
    }
    Add-Content -Path (Join-Path $dir 'meta.txt') -Value $lines
}

# The device state decides whether two runs can be compared: on 2026-11-11 the
# reference target's ink latency jumped from 17.8-18.1 to 29-33 ms in the
# middle of one session and the runs after the change were not comparable
# (progress.md, q4-focus-gate). surface_state.ps1 samples the temperatures,
# the processor performance, the total CPU use and the busiest processes; this
# writes the numbers a later analysis reads from meta.txt.
function Write-SurfaceStateSummary($dir, $csv) {
    if (-not (Test-Path $csv)) { return }
    $rows = @(Import-Csv $csv)
    $during = @($rows | Where-Object { $_.phase -eq 'during' })
    $lines = @()
    foreach ($phase in @('before', 'after')) {
        $row = $rows | Where-Object { $_.phase -eq $phase } | Select-Object -First 1
        $lines += "surface_state_${phase}_max_temp_c=$(if ($row) { $row.max_temp_c } else { 'unavailable' })"
        $lines += "surface_state_${phase}_processor_performance_pct=$(if ($row) { $row.processor_performance_pct } else { 'unavailable' })"
        $lines += "surface_state_${phase}_total_cpu_pct=$(if ($row) { $row.total_cpu_pct } else { 'unavailable' })"
    }
    $temps = @($during | Where-Object { $_.max_temp_c -match '^-?[0-9]+(\.[0-9]+)?$' } | ForEach-Object { [double]$_.max_temp_c })
    $performance = @($during | Where-Object { $_.processor_performance_pct -match '^[0-9]+$' } | ForEach-Object { [int]$_.processor_performance_pct })
    $cpu = @($during | Where-Object { $_.total_cpu_pct -match '^[0-9]+$' } | ForEach-Object { [int]$_.total_cpu_pct })
    $lines += "surface_state_during_samples=$($during.Count)"
    $lines += "surface_state_during_max_temp_c=$(if ($temps.Count) { ($temps | Measure-Object -Maximum).Maximum } else { 'unavailable' })"
    $lines += "surface_state_during_min_processor_performance_pct=$(if ($performance.Count) { ($performance | Measure-Object -Minimum).Minimum } else { 'unavailable' })"
    $lines += "surface_state_during_max_total_cpu_pct=$(if ($cpu.Count) { ($cpu | Measure-Object -Maximum).Maximum } else { 'unavailable' })"
    $lines += "surface_state_during_mean_total_cpu_pct=$(if ($cpu.Count) { [math]::Round(($cpu | Measure-Object -Average).Average, 1) } else { 'unavailable' })"
    $names = @()
    foreach ($row in $during) {
        if ($row.top_processes -and $row.top_processes -notmatch '^(unavailable|none)$') {
            $names += ($row.top_processes -split ';')[0].Trim()
        }
    }
    $top = if ($names.Count) {
        ($names | Group-Object | Sort-Object -Property Count -Descending | Select-Object -First 1).Name
    } else { 'unavailable' }
    $lines += "surface_state_top_process=$top"
    Add-Content -Path (Join-Path $dir 'meta.txt') -Value $lines
}

function Stop-PresentMonSession([string]$name) {
    # logman returns a non-zero code when the session does not exist. That is
    # the normal case before the first run, so ignore it.
    & logman stop $name -ets 2>&1 | Out-Null
}

function Test-PresentMonSession([string]$name) {
    & logman query $name -ets 2>&1 | Out-Null
    return $LASTEXITCODE -eq 0
}

function Wait-MainWindow($process, [int]$seconds) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $deadline) {
        $process.Refresh()
        if ($process.HasExited) { throw "process exited before showing a window" }
        if ($process.MainWindowHandle -ne [IntPtr]::Zero) { return $process.MainWindowHandle }
        Start-Sleep -Milliseconds 250
    }
    throw "no main window after $seconds s"
}

function Invoke-SurfaceStateWait($surfaceScript, $dir, [int]$timeoutSeconds, [int]$maximumC) {
    # The wait must never hold the runner. On 2026-11-11 the first wait hung
    # the runner for 36 minutes before the application started: the call did
    # not pass -Out, which used to be a mandatory parameter, so the hidden,
    # non-interactive console waited at a parameter prompt. The wait's own
    # cap never started. -Out is now optional, and this still passes a
    # path and runs the wait in its own powershell.exe with a wall-clock
    # limit: one blocked WMI read must not hold the runner either.
    $graceSeconds = 15
    $out = Join-Path $dir 'surface-state-wait.out'
    $err = Join-Path $dir 'surface-state-wait.err'
    $waitCsv = Join-Path $dir 'surface-state-wait.csv'
    $started = Get-Date
    $process = Start-Process -FilePath 'powershell.exe' -PassThru -WindowStyle Hidden `
        -ArgumentList @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass',
            '-File', "`"$surfaceScript`"", '-Out', "`"$waitCsv`"", '-WaitForCoolDevice',
            '-WaitMaximumC', [string]$maximumC, '-WaitTimeoutSeconds', [string]$timeoutSeconds) `
        -RedirectStandardOutput $out -RedirectStandardError $err
    $finished = $process.WaitForExit(($timeoutSeconds + $graceSeconds) * 1000)
    $elapsed = [math]::Round(((Get-Date) - $started).TotalSeconds, 1)
    if (-not $finished) {
        # Kill the blocked reader so the run can start. The result is recorded
        # as a timeout; the next run tries again.
        try { $process.Kill() } catch { }
        try { [void]$process.WaitForExit(5000) } catch { }
        Log ("surface state wait process stopped after $elapsed s")
    }
    $lines = @()
    if (Test-Path $out) {
        $lines = @(Get-Content -Path $out | Where-Object { $_ -match '^surface_state_wait' })
    }
    if (-not $finished -and -not ($lines | Where-Object { $_ -match '^surface_state_wait=' })) {
        $lines = @(
            'surface_state_wait=timeout',
            "surface_state_wait_seconds=$elapsed",
            'surface_state_wait_samples=0',
            "surface_state_wait_maximum_c=$maximumC",
            'surface_state_wait_first_c=unavailable',
            'surface_state_wait_last_c=unavailable',
            'surface_state_wait_source=wmi',
            'surface_state_wait_timed_out=process'
        )
    }
    if (-not $lines.Count) {
        $message = ''
        if (Test-Path $err) { $message = (@(Get-Content -Path $err -TotalCount 2) -join ' ') }
        $lines = @(
            'surface_state_wait=failed',
            ('surface_state_wait_error=' + $message)
        )
        Log ("surface state wait failed: " + $message)
    }
    return $lines
}

function Set-TargetEnvironment($envMap) {
    # Environment variables from hosts.json reach the measured application.
    # They are applied to this PowerShell process before Start-Process, so no
    # value is ever part of a command line.
    if (-not $envMap) { return }
    foreach ($property in $envMap.PSObject.Properties) {
        $name = [string]$property.Name
        if ($name -notmatch '^[A-Za-z_][A-Za-z0-9_]*$') {
            throw "invalid environment variable name: $name"
        }
        Set-Item -Path ("Env:" + $name) -Value ([string]$property.Value)
    }
}

function Set-TargetKritarc($dir, $map) {
    # Apply root kritarc keys (the empty KConfig group) for one run. The file
    # is backed up next to meta.txt and restored after the application exits.
    # Root keys must go before the first [Group] line, so an existing key is
    # replaced in place and a new key is appended to the root block.
    if (-not $map) { return $null }
    $path = Join-Path $env:LOCALAPPDATA 'librepaintrc'
    $backup = Join-Path $dir 'kritarc-before.txt'
    $existed = Test-Path $path
    $lines = @()
    if ($existed) {
        Copy-Item -Force $path $backup
        $lines = @([System.IO.File]::ReadAllLines($path))
    }
    $section = $lines.Count
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match '^\s*\[') { $section = $i; break }
    }
    $root = New-Object System.Collections.Generic.List[string]
    for ($i = 0; $i -lt $section; $i++) { $root.Add($lines[$i]) }
    $rest = New-Object System.Collections.Generic.List[string]
    for ($i = $section; $i -lt $lines.Count; $i++) { $rest.Add($lines[$i]) }

    $meta = @(
        'kritarc_override=applied',
        "kritarc_existed=$existed",
        "kritarc_backup=$backup"
    )
    foreach ($property in $map.PSObject.Properties) {
        $name = [string]$property.Name
        $value = [string]$property.Value
        $pattern = '^\s*' + [regex]::Escape($name) + '\s*=(.*)$'
        $found = $false
        $original = 'absent'
        for ($i = 0; $i -lt $root.Count; $i++) {
            $match = [regex]::Match($root[$i], $pattern)
            if ($match.Success) {
                if (-not $found) { $original = $match.Groups[1].Value.Trim() }
                $root[$i] = "$name=$value"
                $found = $true
            }
        }
        if (-not $found) { $root.Add("$name=$value") }
        $meta += "kritarc_original.$name=$original"
        $meta += "kritarc_override.$name=$value"
    }
    $out = @($root) + @($rest)
    [System.IO.File]::WriteAllLines($path, [string[]]$out, (New-Object System.Text.UTF8Encoding($false)))
    Add-Content -Path (Join-Path $dir 'meta.txt') -Value $meta
    return [pscustomobject]@{ Path = $path; Backup = $backup; Existed = $existed }
}

function Set-KritarcGroupKey([string]$group, [string]$key, [string]$value) {
    # Add a key to a named group, as ui-check-windows.ps1 does for the
    # waylandcheck plugin. Set-TargetKritarc already backed the file up, and
    # Restore-TargetKritarc puts the whole file back after the run.
    $path = Join-Path $env:LOCALAPPDATA 'librepaintrc'
    $lines = @()
    if (Test-Path $path) { $lines = @([System.IO.File]::ReadAllLines($path)) }
    $result = New-Object System.Collections.Generic.List[string]
    $inGroup = $false
    $seenGroup = $false
    $done = $false
    foreach ($line in $lines) {
        if ($line -match '^\s*\[(.*)\]\s*$') {
            if ($inGroup -and -not $done) { $result.Add("$key=$value"); $done = $true }
            $inGroup = ($matches[1] -eq $group)
            if ($inGroup) { $seenGroup = $true }
            $result.Add($line)
            continue
        }
        if ($inGroup -and ($line -match ('^\s*' + [regex]::Escape($key) + '\s*='))) {
            if (-not $done) { $result.Add("$key=$value"); $done = $true }
            continue
        }
        $result.Add($line)
    }
    if ($inGroup -and -not $done) { $result.Add("$key=$value"); $done = $true }
    if (-not $seenGroup) { $result.Add("[$group]"); $result.Add("$key=$value") }
    [System.IO.File]::WriteAllLines($path, [string[]]$result, (New-Object System.Text.UTF8Encoding($false)))
}

function Set-TargetKritarcColors($dir) {
    # Pin the brush colors in kritarc for a LibrePaint capture run. A leftover
    # white foreground made the synthetic strokes invisible on the white
    # canvas, so the capture kept only the brush outline and the prediction
    # line (2026-11-21). Set-TargetKritarc already backed the file up; the whole
    # file is restored after the application exits.
    $path = Join-Path $env:LOCALAPPDATA 'librepaintrc'
    $lines = @()
    if (Test-Path $path) {
        $lines = @([System.IO.File]::ReadAllLines($path))
    }
    $section = $lines.Count
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match '^\s*\[') { $section = $i; break }
    }
    $root = New-Object System.Collections.Generic.List[string]
    for ($i = 0; $i -lt $section; $i++) { $root.Add($lines[$i]) }
    $rest = New-Object System.Collections.Generic.List[string]
    for ($i = $section; $i -lt $lines.Count; $i++) { $rest.Add($lines[$i]) }

    # KConfig stores a multi-line value as one line whose line breaks are the
    # two characters \n, so each pin is a single line in the root group.
    $pins = @{
        'LastForeGroundColor' = 'LastForeGroundColor=<!DOCTYPE LastForeGroundColor>\n<LastForeGroundColor>\n <RGB b="0" g="0" r="0" space="sRGB-elle-V2-srgbtrc.icc"/>\n</LastForeGroundColor>\n'
        'LastBackGroundColor' = 'LastBackGroundColor=<!DOCTYPE LastBackGroundColor>\n<LastBackGroundColor>\n <RGB b="1" g="1" r="1" space="sRGB-elle-V2-srgbtrc.icc"/>\n</LastBackGroundColor>\n'
    }
    foreach ($name in @('LastForeGroundColor', 'LastBackGroundColor')) {
        $pattern = '^\s*' + [regex]::Escape($name) + '\s*='
        $found = $false
        for ($i = 0; $i -lt $root.Count; $i++) {
            if ($root[$i] -match $pattern) {
                $root[$i] = $pins[$name]
                $found = $true
            }
        }
        if (-not $found) { $root.Add($pins[$name]) }
    }
    $out = @($root) + @($rest)
    [System.IO.File]::WriteAllLines($path, [string[]]$out, (New-Object System.Text.UTF8Encoding($false)))
    Add-Content -Path (Join-Path $dir 'meta.txt') -Value 'kritarc_pinned.colors=fg_black,bg_white'
}

function Restore-TargetKritarc($dir, $state) {
    if (-not $state) { return }
    $ok = $true
    $message = ''
    try {
        if ($state.Existed) {
            Copy-Item -Force $state.Backup $state.Path
        } elseif (Test-Path $state.Path) {
            Remove-Item -Force $state.Path
        }
    } catch {
        $ok = $false
        $message = $_.Exception.Message
    }
    $lines = @("kritarc_restored=$ok")
    if (-not $ok) { $lines += "kritarc_restore_error=$message" }
    Add-Content -Path (Join-Path $dir 'meta.txt') -Value $lines
}

function Install-SelectionPlugin($dir) {
    # A selection run loads the perfselection plugin from the user's data
    # directory, the way ui-check-windows.ps1 installs waylandcheck. A copy of
    # the same name that is already there is backed up and put back after the
    # run, and a copy this runner left behind is removed instead of kept.
    $resource = Join-Path $env:APPDATA 'librepaint\pykrita'
    $source = Join-Path $here 'perfselection'
    $desktopSource = Join-Path $here 'kritapykrita_perfselection.desktop'
    $target = Join-Path $resource 'perfselection'
    $targetDesktop = Join-Path $resource 'kritapykrita_perfselection.desktop'
    $backup = Join-Path $dir 'plugin-before'
    if (-not (Test-Path $source) -or -not (Test-Path $desktopSource)) {
        throw "the selection plugin is missing next to the runner"
    }
    New-Item -ItemType Directory -Force $resource | Out-Null
    $state = [pscustomobject]@{ Target = $target; TargetDesktop = $targetDesktop;
        Backup = (Join-Path $backup 'perfselection');
        BackupDesktop = (Join-Path $backup 'kritapykrita_perfselection.desktop');
        Existed = $false; DesktopExisted = $false }
    if (Test-Path $target) {
        if (Test-Path (Join-Path $target 'pen-latency-run.txt')) {
            Remove-Item -Recurse -Force $target
            Add-Content -Path (Join-Path $dir 'meta.txt') -Value 'plugin_before=stale'
        } else {
            New-Item -ItemType Directory -Force $backup | Out-Null
            Copy-Item -Recurse -Force $target $state.Backup
            Remove-Item -Recurse -Force $target
            $state.Existed = $true
            Add-Content -Path (Join-Path $dir 'meta.txt') -Value 'plugin_before=kept'
        }
    } else {
        Add-Content -Path (Join-Path $dir 'meta.txt') -Value 'plugin_before=absent'
    }
    if (Test-Path $targetDesktop) {
        New-Item -ItemType Directory -Force $backup | Out-Null
        Copy-Item -Force $targetDesktop $state.BackupDesktop
        $state.DesktopExisted = $true
    }
    Copy-Item -Recurse -Force $source $resource
    Copy-Item -Force $desktopSource $targetDesktop
    Set-Content -Path (Join-Path $target 'pen-latency-run.txt') -Value $dir
    return $state
}

function Remove-SelectionPlugin($state) {
    if (-not $state) { return }
    if (Test-Path $state.Target) { Remove-Item -Recurse -Force $state.Target }
    if (Test-Path $state.TargetDesktop) { Remove-Item -Force $state.TargetDesktop }
    if (Test-Path $state.Backup) { Copy-Item -Recurse -Force $state.Backup (Split-Path -Parent $state.Target) }
    if (Test-Path $state.BackupDesktop) { Copy-Item -Force $state.BackupDesktop $state.TargetDesktop }
}

function Get-KritarcValues($names) {
    # Read root kritarc keys written by the application during the run. The
    # canvas records its OpenGL state there (canvasState), so a run that never
    # repainted can be told apart from one that never started OpenGL.
    $path = Join-Path $env:LOCALAPPDATA 'librepaintrc'
    $values = @{}
    if (-not (Test-Path $path)) { return $values }
    $section = $true
    foreach ($line in [System.IO.File]::ReadAllLines($path)) {
        if ($line -match '^\s*\[') { $section = $false }
        if (-not $section) { continue }
        foreach ($name in $names) {
            $match = [regex]::Match($line, '^\s*' + [regex]::Escape($name) + '\s*=(.*)$')
            if ($match.Success) { $values[$name] = $match.Groups[1].Value.Trim() }
        }
    }
    return $values
}

function Get-KritarcGroupValues($group, $names) {
    # Read keys of one named group (for example [General]). The scenario's
    # newOutlineStyle and fpsLimit live there, and the run must record the
    # values that were actually in effect, not the ones the scenario expects.
    $path = Join-Path $env:LOCALAPPDATA 'librepaintrc'
    $values = @{}
    if (-not (Test-Path $path)) { return $values }
    $current = ''
    foreach ($line in [System.IO.File]::ReadAllLines($path)) {
        $header = [regex]::Match($line, '^\s*\[(.*)\]\s*$')
        if ($header.Success) { $current = $header.Groups[1].Value; continue }
        if ($current -ne $group) { continue }
        foreach ($name in $names) {
            $match = [regex]::Match($line, '^\s*' + [regex]::Escape($name) + '\s*=(.*)$')
            if ($match.Success) { $values[$name] = $match.Groups[1].Value.Trim() }
        }
    }
    return $values
}

function Send-ZoomKeys($app, [int]$percent) {
    # Use the application shortcuts (krita_default.shortcuts): Ctrl+0 puts the
    # canvas at 100 %, and Ctrl+= steps through the standard zoom levels
    # 4/3, 2, 8/3, 4. The window must be in front; record whether it was.
    # Maximize the window so the 100 % capture shows most of the test image.
    # The zoom actions keep the image centre in the middle of the canvas, so
    # both captures show the centre of the image (the fixed position).
    [void][L1Probe]::ShowWindow($app.MainWindowHandle, 3)
    [void][L1Probe]::SetForegroundWindow($app.MainWindowHandle)
    Start-Sleep -Milliseconds 1000
    $shell = New-Object -ComObject WScript.Shell
    $shell.SendKeys('^0')
    Start-Sleep -Milliseconds 800
    if ($percent -ge 400) {
        for ($i = 0; $i -lt 4; $i++) {
            $shell.SendKeys('^{=}')
            Start-Sleep -Milliseconds 250
        }
        Start-Sleep -Milliseconds 800
    }
    $foreground = Get-Foreground
    return ($foreground.pid -eq $app.Id)
}

function Invoke-Frame($dir, [string]$name) {
    # Save one full desktop frame through windows_capture.exe. It uses the
    # same DXGI Desktop Duplication clock as the latency capture, so the
    # images contain exactly what the display showed.
    $tool = Join-Path $here 'windows_capture.exe'
    if (-not (Test-Path $tool)) { throw 'windows_capture.exe is missing' }
    $log = Join-Path $dir ("frame-$name.log")
    $err = Join-Path $dir ("frame-$name.err")
    $process = Start-Process -FilePath $tool -ArgumentList @('--out', "`"$dir`"", '--snapshot-frame', $name) `
        -PassThru -Wait -WindowStyle Hidden -RedirectStandardOutput $log -RedirectStandardError $err
    if ($process.ExitCode -ne 0) {
        throw "windows_capture --snapshot-frame failed: $(Get-Content $err -Raw)"
    }
}

function Invoke-DisplayCheck($dir, $app, [string]$image) {
    Add-Content -Path (Join-Path $dir 'meta.txt') -Value @(
        "display_check_image=$image",
        'display_check_captures=100,400',
        'display_check_window=maximized',
        'display_check_anchor=image-center'
    )
    $foreground = Send-ZoomKeys $app 100
    Add-Content -Path (Join-Path $dir 'meta.txt') -Value "display_check_foreground_100=$foreground"
    Invoke-Frame $dir 'display-100'
    $foreground = Send-ZoomKeys $app 400
    Add-Content -Path (Join-Path $dir 'meta.txt') -Value "display_check_foreground_400=$foreground"
    Invoke-Frame $dir 'display-400'
    Log 'display check captured 100 and 400'
}

function Write-Meta($dir, $request, $target, $surfaceStateMode, $surfaceStateWait) {
    $lines = @(
        "target=$target",
        "app=$($request.app)",
        "date=$(Get-Date -Format o)",
        "computer=$((Get-CimInstance Win32_ComputerSystem).Model)",
        "os=$([System.Environment]::OSVersion.VersionString)",
        "presentmon=$(if ($request.presentmon) { $request.presentmon } else { 'on' })",
        "surface_state_mode=$surfaceStateMode",
        "surface_state_wait_mode=$surfaceStateWait"
    )
    if ($request.env) {
        foreach ($property in $request.env.PSObject.Properties) {
            $lines += "env.$($property.Name)=$($property.Value)"
        }
    }
    $battery = Get-CimInstance Win32_Battery -ErrorAction SilentlyContinue
    if ($battery) { $lines += "battery_status=$($battery.BatteryStatus) charge=$($battery.EstimatedChargeRemaining)" }
    $video = Get-CimInstance Win32_VideoController | Select-Object -First 1
    $lines += "display=$($video.CurrentHorizontalResolution)x$($video.CurrentVerticalResolution)@$($video.CurrentRefreshRate)"
    $kritarc = Join-Path $env:LOCALAPPDATA 'librepaintrc'
    if (Test-Path $kritarc) {
        $keys = 'newCursorStyle|newOutlineStyle|useWin8PointerInput|fpsLimit|tabletEventsDelay|OpenGLRenderer|rootSurfaceFormat|useOpenGLTextureBuffer|disableVSync'
        $lines += Get-Content $kritarc | Where-Object { $_ -match "^($keys)=" } | ForEach-Object { "kritarc.$_" }
    }
    Set-Content -Path (Join-Path $dir 'meta.txt') -Value $lines
}

function New-CheckImage([string]$path, [int]$width, [int]$height, [switch]$Alpha) {
    Add-Type -AssemblyName System.Drawing
    $bitmap = New-Object System.Drawing.Bitmap $width, $height
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    if ($Alpha) {
        $graphics.Clear([System.Drawing.Color]::Transparent)
        $red = New-Object System.Drawing.SolidBrush -ArgumentList @([System.Drawing.Color]::FromArgb(255, 220, 40, 40))
        $green = New-Object System.Drawing.SolidBrush -ArgumentList @([System.Drawing.Color]::FromArgb(255, 40, 200, 80))
        $graphics.FillRectangle($red, 0, 0, [int]($width / 2), $height)
        $graphics.FillRectangle($green, [int]($width / 2), 0, [int]($width / 2), [int]($height / 2))
        $red.Dispose()
        $green.Dispose()
    } else {
        $graphics.Clear([System.Drawing.Color]::White)
        $graphics.FillRectangle([System.Drawing.Brushes]::Red, 40, 40, 240, 160)
        $graphics.FillRectangle([System.Drawing.Brushes]::Blue, 360, 80, 280, 200)
        $graphics.FillRectangle([System.Drawing.Brushes]::Green, 120, 320, 400, 180)
        $graphics.FillRectangle([System.Drawing.Brushes]::Black, 700, 100, 120, 120)
        $blackPen = New-Object System.Drawing.Pen -ArgumentList @([System.Drawing.Color]::Black, 8)
        $bluePen = New-Object System.Drawing.Pen -ArgumentList @([System.Drawing.Color]::DarkBlue, 6)
        $graphics.DrawLine($blackPen, 30, 600, $width - 30, 600)
        $graphics.DrawLine($bluePen, 60, 60, $width - 60, $height - 60)
        $blackPen.Dispose()
        $bluePen.Dispose()
    }
    $graphics.Dispose()
    $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bitmap.Dispose()
}

function Start-CheckApp([string[]]$images, [string]$probePath, [string]$dir, [string]$name) {
    $env:LIBREPAINT_LATENCY_LOG = $probePath
    $arguments = @('--nosplash')
    foreach ($image in $images) { $arguments += "`"$image`"" }
    $process = Start-Process -FilePath $request.app -ArgumentList $arguments -PassThru `
        -RedirectStandardOutput (Join-Path $dir "$name.out") `
        -RedirectStandardError (Join-Path $dir "$name.err")
    $handle = Wait-MainWindow $process 120
    return [pscustomobject]@{ Process = $process; Handle = $handle }
}

function Stop-CheckApp($app) {
    if (-not $app) { return }
    try {
        $app.Process.Refresh()
        if (-not $app.Process.HasExited) {
            Stop-Process -Id $app.Process.Id -Force
            [void]$app.Process.WaitForExit(5000)
        }
    } catch { }
}

function Wait-CheckTitle($app, [string]$match, [int]$seconds) {
    $deadline = (Get-Date).AddSeconds($seconds)
    $title = ''
    while ((Get-Date) -lt $deadline) {
        try { $title = [Q4Check]::WindowText($app.Handle) } catch { $title = '' }
        if ($match -and $title -match $match) { return $title }
        if (-not $match -and $title) { return $title }
        Start-Sleep -Milliseconds 250
    }
    return $title
}

function Invoke-CheckSnapshot([string]$dir) {
    $tool = Join-Path $here 'windows_capture.exe'
    $process = Start-Process -FilePath $tool -ArgumentList @('--out', "`"$dir`"", '--snapshot') `
        -PassThru -Wait -WindowStyle Hidden -RedirectStandardOutput (Join-Path $dir 'snapshot.out') `
        -RedirectStandardError (Join-Path $dir 'snapshot.err')
    if ($process.ExitCode -ne 0) { return $null }
    $path = Join-Path $dir 'canvas.json'
    if (-not (Test-Path $path)) { return $null }
    try { return (Get-Content $path -Raw | ConvertFrom-Json) } catch { return $null }
}

function Invoke-CheckFrame([string]$dir, [string]$name) {
    Invoke-Frame $dir $name
    return (Join-Path $dir "$name.bmp")
}

# The settings dialog is opened with the keyboard only. The UI Automation
# route called InvokePattern.Invoke() on the menu item, and that call did not
# return until the modal dialog was closed, so the step that closes the
# dialog never ran and the check stopped with the dialog open (2026-11-11).
function Invoke-SettingsDialog($main, [int]$processId, [string]$dir) {
    $result = [ordered]@{ opened = $false; method = 'none'; handle = 0; title = '' }
    try {
        [void][Q4Check]::BringToFront($main)
        $shell = New-Object -ComObject WScript.Shell
        $shell.SendKeys('%s')
        Start-Sleep -Milliseconds 500
        $shell.SendKeys('c')
        Start-Sleep -Milliseconds 1200
        $result.method = 'keys'
    } catch { }
    $windows = [Q4Check]::WindowList($processId)
    Set-Content -Path (Join-Path $dir 'dialog-windows.txt') -Value $windows
    $best = $null
    $bestArea = 0
    foreach ($line in ($windows -split "`r?`n")) {
        if (-not $line) { continue }
        $parts = $line.Split('|')
        if ($parts.Count -lt 6) { continue }
        if ([int64]$parts[0] -eq $main.ToInt64()) { continue }
        if ($parts[1] -match 'tooltips|IME|MSCTF') { continue }
        if (-not $parts[2]) { continue }
        $size = $parts[5].Split('x')
        if ($size.Count -ne 2) { continue }
        $area = [int]$size[0] * [int]$size[1]
        if ($area -gt $bestArea) { $bestArea = $area; $best = $parts }
    }
    if ($best) {
        $result.opened = $true
        if ($result.method -eq 'none') { $result.method = 'window' }
        $result.handle = [int64]$best[0]
        $result.title = $best[2]
    }
    Add-Content -Path (Join-Path $dir 'dialog.txt') -Value ($result.GetEnumerator() | ForEach-Object { "$($_.Key)=$($_.Value)" })
    return $result
}

# A step that opens a modal dialog can wait forever, and the whole check then
# stops with the dialog open (2026-11-11). This hidden watchdog stops the
# application after the limit and writes "timeout" to the run status files so
# the runner and check.py move on to the next target.
function Start-CheckWatchdog([string]$appPath, [int]$seconds, [string[]]$statusPaths) {
    $name = [System.IO.Path]::GetFileNameWithoutExtension($appPath)
    $lines = New-Object System.Collections.Generic.List[string]
    # When the runner is gone, stop the application it started and record the
    # failure so the next run does not inherit a window that is still open
    # (2026-11-11).
    $lines.Add('function Exit-WithFailure {')
    $lines.Add('    $targets = @(Get-Process -Name ' + "'" + $name.Replace("'", "''") + "'" +
        ' -ErrorAction SilentlyContinue)')
    $lines.Add('    if ($targets.Count -gt 0) {')
    $lines.Add('        $targets | Stop-Process -Force -ErrorAction SilentlyContinue')
    $lines.Add('    }')
    foreach ($path in $statusPaths) {
        $lines.Add('    Set-Content -Path ' + "'" + $path.Replace("'", "''") +
            "' -Value 'failed: runner exited'")
    }
    $lines.Add('    exit 0')
    $lines.Add('}')
    $lines.Add('for ($i = 0; $i -lt ' + $seconds + '; $i += 5) {')
    $lines.Add('    if (-not (Get-Process -Id ' + $PID + ' -ErrorAction SilentlyContinue)) { Exit-WithFailure }')
    $lines.Add('    Start-Sleep -Seconds 5')
    $lines.Add('}')
    $lines.Add('if (-not (Get-Process -Id ' + $PID + ' -ErrorAction SilentlyContinue)) { Exit-WithFailure }')
    $lines.Add('$targets = @(Get-Process -Name ' + "'" + $name.Replace("'", "''") + "'" +
        ' -ErrorAction SilentlyContinue)')
    $lines.Add('if ($targets.Count -gt 0) {')
    $lines.Add('    $targets | Stop-Process -Force -ErrorAction SilentlyContinue')
    foreach ($path in $statusPaths) {
        $lines.Add('    Set-Content -Path ' + "'" + $path.Replace("'", "''") + "' -Value 'timeout'")
    }
    $lines.Add('}')
    $source = $lines -join "`r`n"
    $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($source))
    return Start-Process -FilePath 'powershell.exe' -PassThru -WindowStyle Hidden `
        -ArgumentList @('-NoProfile', '-NonInteractive', '-EncodedCommand', $encoded)
}

function Stop-CheckWatchdog($watchdog) {
    if (-not $watchdog) { return }
    try {
        $watchdog.Refresh()
        if (-not $watchdog.HasExited) { Stop-Process -Id $watchdog.Id -Force }
    } catch { }
}

function Quote-PowerShell([string]$text) {
    return "'" + $text.Replace("'", "''") + "'"
}

# Each step of the automatic check has its own limit. A step that opens a
# modal dialog used to hold the whole check until the 600 s watchdog
# (2026-11-11). This hidden watchdog ends one step at its limit: it closes a
# window of the application other than the main one (the settings dialog),
# sends Escape, writes "step <name> end timeout" to the status files and
# leaves a marker file. The runner records the timeout and goes on to the next
# step. The watchdog stops the application only when the runner itself has
# exited.
function Start-StepWatchdog([string]$name, [int]$seconds, [string[]]$statusPaths,
        [int]$processId, [long]$mainHandle, [string]$checkSource, [string]$marker) {
    $source = New-Object System.Collections.Generic.List[string]
    $source.Add('$parent = ' + $PID)
    $source.Add('$name = ' + (Quote-PowerShell $name))
    $source.Add('$seconds = ' + $seconds)
    $source.Add('$marker = ' + (Quote-PowerShell $marker))
    $source.Add('$processId = ' + $processId)
    $source.Add('$mainHandle = ' + $mainHandle)
    $source.Add('$checkSource = ' + (Quote-PowerShell $checkSource))
    $paths = ($statusPaths | ForEach-Object { Quote-PowerShell $_ }) -join ','
    $source.Add('$statusPaths = @(' + $paths + ')')
    # If the runner is gone, stop the application this step belongs to and
    # record the failure (2026-11-11).
    $source.Add('function Exit-WithFailure {')
    $source.Add('    Stop-Process -Id $processId -Force -ErrorAction SilentlyContinue')
    $source.Add('    foreach ($path in $statusPaths) {')
    $source.Add('        Add-Content -Path $path -Value ''failed: runner exited''')
    $source.Add('    }')
    $source.Add('    exit 0')
    $source.Add('}')
    $source.Add('for ($i = 0; $i -lt $seconds; $i += 5) {')
    $source.Add('    if (-not (Get-Process -Id $parent -ErrorAction SilentlyContinue)) { Exit-WithFailure }')
    $source.Add('    if (Test-Path -LiteralPath $marker) { exit 0 }')
    $source.Add('    Start-Sleep -Seconds 5')
    $source.Add('}')
    $source.Add('if (-not (Get-Process -Id $parent -ErrorAction SilentlyContinue)) { Exit-WithFailure }')
    $source.Add('if (Test-Path -LiteralPath $marker) { exit 0 }')
    $source.Add('Set-Content -Path $marker -Value ''timeout''')
    $source.Add('try {')
    $source.Add('    Add-Type -Path $checkSource')
    $source.Add('    foreach ($line in ([Q4Check]::WindowList($processId) -split "`r?`n")) {')
    $source.Add('        if (-not $line) { continue }')
    $source.Add('        $parts = $line.Split("|")')
    $source.Add('        if ($parts.Count -lt 3) { continue }')
    $source.Add('        if ([int64]$parts[0] -eq $mainHandle) { continue }')
    $source.Add('        if ($parts[1] -match ''tooltips|IME|MSCTF'') { continue }')
    $source.Add('        if (-not $parts[2]) { continue }')
    $source.Add('        [void][Q4Check]::CloseWindow([IntPtr][int64]$parts[0])')
    $source.Add('    }')
    $source.Add('} catch { }')
    $source.Add('try { (New-Object -ComObject WScript.Shell).SendKeys(''{ESC}'') } catch { }')
    $source.Add('foreach ($path in $statusPaths) {')
    $source.Add('    Add-Content -Path $path -Value (''step '' + $name + '' end timeout'')')
    $source.Add('}')
    $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes(($source -join "`r`n")))
    return Start-Process -FilePath 'powershell.exe' -PassThru -WindowStyle Hidden `
        -ArgumentList @('-NoProfile', '-NonInteractive', '-EncodedCommand', $encoded)
}

function Close-CheckWindows($app) {
    # Close the windows the application left open (for example the settings
    # dialog), except the main window, so a step that hit its limit does not
    # leave the dialog in front of the next step.
    if (-not $app) { return }
    try {
        foreach ($line in ([Q4Check]::WindowList($app.Process.Id) -split "`r?`n")) {
            if (-not $line) { continue }
            $parts = $line.Split('|')
            if ($parts.Count -lt 3) { continue }
            if ([int64]$parts[0] -eq $app.Handle.ToInt64()) { continue }
            if ($parts[1] -match 'tooltips|IME|MSCTF') { continue }
            if (-not $parts[2]) { continue }
            [void][Q4Check]::CloseWindow([IntPtr][int64]$parts[0])
        }
    } catch { }
}

function Invoke-CheckStep($app, [string]$name, [int]$seconds, [scriptblock]$body) {
    # Run one step under its own limit and write "step <name> start" and
    # "step <name> end <result>" to the status files, so the reader sees the
    # step's progress without waiting for the whole check.
    $marker = Join-Path (Split-Path -Parent $script:runStatus) ('step-' + $name + '.watch')
    Remove-Item -LiteralPath $marker -Force -ErrorAction SilentlyContinue
    Log ('step ' + $name + ' start')
    $watchdog = $null
    try {
        $watchdog = Start-StepWatchdog $name $seconds @($status, $script:runStatus) `
            $app.Process.Id $app.Handle.ToInt64() (Join-Path $here 'Q4Check.cs') $marker
    } catch { Log ('step watchdog did not start: ' + $_.Exception.Message) }
    try {
        & $body | Out-Null
    } finally {
        $timedOut = Test-Path -LiteralPath $marker
        Stop-CheckWatchdog $watchdog
        if ($timedOut) {
            # The watchdog also closes the dialog and writes the end line;
            # close again and write the line here in case it was stopped
            # between the marker and its work.
            Close-CheckWindows $app
            $pattern = '^step ' + [regex]::Escape($name) + ' end timeout$'
            if (-not (Select-String -Path $script:runStatus -Pattern $pattern -Quiet)) {
                Log ('step ' + $name + ' end timeout')
            }
        } else {
            Log ('step ' + $name + ' end done')
        }
        Remove-Item -LiteralPath $marker -Force -ErrorAction SilentlyContinue
    }
    return $timedOut
}

function Invoke-Q4Check($request, [string]$target) {
    $runName = if ($request.name) { [string]$request.name } else { 'q4-e2e' }
    $id = '{0}-{1}' -f $runName, (Get-Date -Format 'yyyyMMdd-HHmmss')
    $dir = Join-Path $here ("runs\{0}-1" -f $id)
    New-Item -ItemType Directory -Force $dir | Out-Null
    $script:runStatus = Join-Path $dir 'status.txt'
    Set-Content -Path $script:runStatus -Value 'starting'
    Log "check $dir"
    Write-Meta $dir $request $target 'off' 'off'
    $errors = New-Object System.Collections.Generic.List[string]
    $watchdog = $null
    try {
        $watchdog = Start-CheckWatchdog ([string]$request.app) 600 @($status, $script:runStatus)
    } catch { Log ("watchdog did not start: " + $_.Exception.Message) }
    $facts = [ordered]@{
        scenario = 'q4-e2e'
        app = $request.app
        date = (Get-Date -Format o)
        computer = (Get-CimInstance Win32_ComputerSystem).Model
        os = [System.Environment]::OSVersion.VersionString
        errors = @()
    }
    Add-Type -Path (Join-Path $here 'Q4Check.cs')

    $docA = Join-Path $dir 'doc-a.png'
    $docB = Join-Path $dir 'doc-b.png'
    $clipSource = Join-Path $dir 'clipboard-source.png'
    New-CheckImage $docA 1024 768
    New-CheckImage $docB 1024 768
    New-CheckImage $clipSource 96 64 -Alpha
    $penDir = Join-Path $dir 'pen'
    New-Item -ItemType Directory -Force $penDir | Out-Null
    $app = $null
    try {
        $app = Start-CheckApp @($docA, $docB) (Join-Path $penDir 'probe.csv') $dir 'app'
        $initialTitle = Wait-CheckTitle $app 'doc-a|doc-b' 30
        [void][Q4Check]::BringToFront($app.Handle)
        Start-Sleep -Seconds 2
        # The second document may be active after the start. Bring document A
        # to the front before the clipboard and tab steps so their order is
        # fixed.
        for ($i = 0; $i -lt 4; $i++) {
            $current = [Q4Check]::WindowText($app.Handle)
            if ($current -match [regex]::Escape([System.IO.Path]::GetFileNameWithoutExtension($docA))) { break }
            [void][Q4Check]::SendCtrl([uint32]0x09)
            Start-Sleep -Milliseconds 500
        }

        # (a) Clipboard: select all and copy the alpha test image.
        $timedOut = Invoke-CheckStep $app 'clipboard' 60 {
            try {
                $cleared = [Q4Check]::ClearClipboard()
                [void][Q4Check]::SendCtrl([uint32]0x41)
                Start-Sleep -Milliseconds 400
                [void][Q4Check]::SendCtrl([uint32]0x43)
                Start-Sleep -Milliseconds 1200
                $saved = [Q4Check]::SaveClipboardFormats($dir, $clipSource)
                $facts.clipboard = [ordered]@{ cleared = $cleared; saved = $saved;
                    formats = 'clipboard-formats.txt'; png = 'clipboard-png.png';
                    source = 'clipboard-source.png' }
            } catch { $errors.Add('clipboard: ' + $_.Exception.Message) }
        }
        if ($timedOut) { $errors.Add('clipboard: step timed out after 60 s') }

        # (b) Tab titles: two documents, switch tabs and read the window title.
        $timedOut = Invoke-CheckStep $app 'tabs' 60 {
            try {
                $titleInitial = [Q4Check]::WindowText($app.Handle)
                [void][Q4Check]::SendCtrl([uint32]0x09)
                Start-Sleep -Milliseconds 800
                $titleAfter = [Q4Check]::WindowText($app.Handle)
                [void][Q4Check]::SendCtrl([uint32]0x09)
                Start-Sleep -Milliseconds 800
                $titleBack = [Q4Check]::WindowText($app.Handle)
                $lines = @("initial=$titleInitial", "after=$titleAfter", "back=$titleBack",
                    "expected_a=$([System.IO.Path]::GetFileNameWithoutExtension($docA))",
                    "expected_b=$([System.IO.Path]::GetFileNameWithoutExtension($docB))")
                Set-Content -Path (Join-Path $dir 'tabs.txt') -Value $lines
                $facts.tabs = [ordered]@{ file = 'tabs.txt'; initial = $titleInitial;
                    after = $titleAfter; back = $titleBack }
            } catch { $errors.Add('tabs: ' + $_.Exception.Message) }
        }
        if ($timedOut) { $errors.Add('tabs: step timed out after 60 s') }

        # (c) Japanese layout: load 00000411 and send Ctrl+Tab with SendInput.
        $timedOut = Invoke-CheckStep $app 'keyboard' 60 {
            try {
                $layout = [Q4Check]::LoadJapaneseLayout($app.Handle)
                $titleBefore = [Q4Check]::WindowText($app.Handle)
                $sent = [Q4Check]::SendCtrl([uint32]0x09)
                Start-Sleep -Milliseconds 800
                $titleAfter = [Q4Check]::WindowText($app.Handle)
                $states = [Q4Check]::KeyStates()
                $lines = @("layout=$layout", "send=$sent", "title_before=$titleBefore",
                    "title_after=$titleAfter", "key_states=$states",
                    "modifier_down=$([Q4Check]::ModifierDown($states))")
                Set-Content -Path (Join-Path $dir 'keyboard.txt') -Value $lines
                $facts.keyboard = [ordered]@{ file = 'keyboard.txt'; layout = $layout;
                    send = $sent; title_before = $titleBefore; title_after = $titleAfter;
                    key_states = $states; modifier_down = [Q4Check]::ModifierDown($states) }
            } catch { $errors.Add('keyboard: ' + $_.Exception.Message) }
        }
        if ($timedOut) { $errors.Add('keyboard: step timed out after 60 s') }

        # (d) Flicker: record frames while resizing the window and opening and
        # closing the settings dialog. The development host counts blank and
        # unchanged frames and compares the counts with the fork version.
        $timedOut = Invoke-CheckStep $app 'flicker' 180 {
            try {
                [void][Q4Check]::BringToFront($app.Handle)
                Start-Sleep -Milliseconds 800
                $snapshot = Invoke-CheckSnapshot $dir
                $canvas = @(0, 0, 0, 0)
                if ($snapshot -and $snapshot.canvas) { $canvas = @($snapshot.canvas) }
                $tool = Join-Path $here 'windows_capture.exe'
                $monitorOut = Join-Path $dir 'monitor.out'
                $monitorErr = Join-Path $dir 'monitor.err'
                $monitor = Start-Process -FilePath $tool -ArgumentList @('--monitor', '--out', "`"$dir`"",
                    '--seconds', '18', '--window', ("0x{0:X}" -f $app.Handle.ToInt64()),
                    '--canvas', ("{0},{1},{2},{3}" -f $canvas[0], $canvas[1], $canvas[2], $canvas[3])) `
                    -PassThru -WindowStyle Hidden -RedirectStandardOutput $monitorOut -RedirectStandardError $monitorErr
                Start-Sleep -Milliseconds 800
                $log = New-Object System.Collections.Generic.List[string]
                foreach ($size in @(@(1400, 900), @(1100, 700), @(0, 0), @(1600, 1000), @(0, 0))) {
                    $start = [Q4Check]::NowTicks()
                    $detail = [Q4Check]::ResizeWindow($app.Handle, [int]$size[0], [int]$size[1])
                    Start-Sleep -Milliseconds 500
                    $log.Add("action=resize start=$start end=$([Q4Check]::NowTicks()) detail=$detail")
                }
                $dialog = Invoke-SettingsDialog $app.Handle $app.Process.Id $dir
                Start-Sleep -Milliseconds 700
                if ($dialog.handle -ne 0) {
                    [void][Q4Check]::CloseWindow([IntPtr]$dialog.handle)
                } else {
                    try { (New-Object -ComObject WScript.Shell).SendKeys('{ESC}') } catch { }
                }
                Start-Sleep -Milliseconds 1200
                foreach ($size in @(@(1200, 800), @(0, 0))) {
                    $start = [Q4Check]::NowTicks()
                    $detail = [Q4Check]::ResizeWindow($app.Handle, [int]$size[0], [int]$size[1])
                    Start-Sleep -Milliseconds 500
                    $log.Add("action=resize start=$start end=$([Q4Check]::NowTicks()) detail=$detail")
                }
                $log.Add("action=dialog start=$($dialog.opened) end=$([Q4Check]::NowTicks()) detail=$($dialog.title)")
                Set-Content -Path (Join-Path $dir 'flicker-log.txt') -Value $log
                if (-not $monitor.WaitForExit(30000)) {
                    try { Stop-Process -Id $monitor.Id -Force } catch { }
                    $errors.Add('flicker: monitor did not exit')
                }
                $monitorExit = -1
                try { $monitor.Refresh(); $monitorExit = $monitor.ExitCode } catch { }
                $facts.flicker = [ordered]@{ csv = 'flicker.csv'; log = 'flicker-log.txt';
                    monitor_exit = $monitorExit; canvas = $canvas;
                    dialog_opened = $dialog.opened; dialog_method = $dialog.method;
                    dialog_title = $dialog.title }
            } catch { $errors.Add('flicker: ' + $_.Exception.Message) }
        }
        if ($timedOut) { $errors.Add('flicker: step timed out after 180 s') }

        # (e) Pen: replay the stage 2/3 checks that synthetic input can reach.
        $penCanvas = @(0, 0, 0, 0)
        $events = New-Object System.Collections.Generic.List[string]
        try {
            [void][Q4Check]::BringToFront($app.Handle)
            Start-Sleep -Milliseconds 800
            # Return the foreground colour to black and the background to
            # white with the application's own shortcut (Krita default: D)
            # before any pen step, so the drawn line is visible on the white
            # canvas regardless of the keys sent by earlier steps.
            $shell = New-Object -ComObject WScript.Shell
            $shell.SendKeys('d')
            Start-Sleep -Milliseconds 500
            $events.Add("action=colors-reset qpc=$([Q4Check]::NowTicks()) detail=key-d")
            $penSnapshot = Invoke-CheckSnapshot $penDir
            if ($penSnapshot -and $penSnapshot.canvas) { $penCanvas = @($penSnapshot.canvas) }
            $started = [Q4Check]::PenStart((Join-Path $penDir 'pen-events.txt'))
            $events.Add("action=pen-start qpc=$([Q4Check]::NowTicks()) detail=$started")
        } catch { $errors.Add('pen: ' + $_.Exception.Message) }

        $timedOut = Invoke-CheckStep $app 'pen.enter_leave' 120 {
            try {
                $events.Add("action=enter qpc=$([Q4Check]::NowTicks()) detail=inside")
                [void][Q4Check]::PenHover($app.Handle, 0.5, 0.5, 500)
                Start-Sleep -Milliseconds 300
                Invoke-CheckFrame $penDir 'inside' | Out-Null
                $events.Add("action=leave qpc=$([Q4Check]::NowTicks()) detail=titlebar")
                [void][Q4Check]::PenHover($app.Handle, 0.5, -0.015, 800)
                Start-Sleep -Milliseconds 300
                Invoke-CheckFrame $penDir 'left' | Out-Null
                [void][Q4Check]::PenLeave($app.Handle, 0.5, -0.015)
            } catch { $errors.Add('pen: ' + $_.Exception.Message) }
        }
        if ($timedOut) { $errors.Add('pen: pen.enter_leave timed out after 120 s') }

        $timedOut = Invoke-CheckStep $app 'pen.edge_line' 120 {
            try {
                $events.Add("action=edge-start qpc=$([Q4Check]::NowTicks()) detail=right-edge")
                Invoke-CheckFrame $penDir 'edge-before' | Out-Null
                [void][Q4Check]::PenStroke($app.Handle, 0.9, 0.45, 1.02, 0.45, 350)
                Start-Sleep -Milliseconds 500
                Invoke-CheckFrame $penDir 'edge' | Out-Null
                $events.Add("action=edge-end qpc=$([Q4Check]::NowTicks()) detail=right-edge")
            } catch { $errors.Add('pen: ' + $_.Exception.Message) }
        }
        if ($timedOut) { $errors.Add('pen: pen.edge_line timed out after 120 s') }

        $timedOut = Invoke-CheckStep $app 'pen.single_line' 120 {
            try {
                $events.Add("action=single-start qpc=$([Q4Check]::NowTicks()) detail=one-line")
                Invoke-CheckFrame $penDir 'single-before' | Out-Null
                [void][Q4Check]::PenStroke($app.Handle, 0.2, 0.25, 0.8, 0.25, 350)
                Start-Sleep -Milliseconds 500
                Invoke-CheckFrame $penDir 'single' | Out-Null
                $events.Add("action=single-end qpc=$([Q4Check]::NowTicks()) detail=one-line")
            } catch { $errors.Add('pen: ' + $_.Exception.Message) }
        }
        if ($timedOut) { $errors.Add('pen: pen.single_line timed out after 120 s') }

        $timedOut = Invoke-CheckStep $app 'pen.long_press' 120 {
            try {
                $events.Add("action=hold-start qpc=$([Q4Check]::NowTicks()) detail=long-press")
                [void][Q4Check]::PenDownAt($app.Handle, 0.5, 0.7)
                [void][Q4Check]::PenHold($app.Handle, 0.5, 0.7, 1200)
                $popupLines = @([Q4Check]::WindowList($app.Process.Id) -split "`r?`n" |
                    Where-Object { $_ -and ([int64]($_ -split '\|')[0] -ne $app.Handle.ToInt64()) })
                Set-Content -Path (Join-Path $penDir 'popups.txt') -Value $popupLines
                [void][Q4Check]::PenUpAt($app.Handle, 0.5, 0.7)
                Start-Sleep -Milliseconds 500
                Invoke-CheckFrame $penDir 'longpress' | Out-Null
                $events.Add("action=hold-end qpc=$([Q4Check]::NowTicks()) detail=long-press")
            } catch { $errors.Add('pen: ' + $_.Exception.Message) }
        }
        if ($timedOut) { $errors.Add('pen: pen.long_press timed out after 120 s') }

        $timedOut = Invoke-CheckStep $app 'pen.dot' 120 {
            try {
                $events.Add("action=dot-start qpc=$([Q4Check]::NowTicks()) detail=one-dot")
                Invoke-CheckFrame $penDir 'dot-before' | Out-Null
                [void][Q4Check]::PenTap($app.Handle, 0.3, 0.6, 120)
                Start-Sleep -Milliseconds 500
                Invoke-CheckFrame $penDir 'dot' | Out-Null
                $events.Add("action=dot-end qpc=$([Q4Check]::NowTicks()) detail=one-dot")
            } catch { $errors.Add('pen: ' + $_.Exception.Message) }
        }
        if ($timedOut) { $errors.Add('pen: pen.dot timed out after 120 s') }

        $timedOut = Invoke-CheckStep $app 'pen.nonclient_return' 120 {
            try {
                $events.Add("action=return-start qpc=$([Q4Check]::NowTicks()) detail=inside")
                [void][Q4Check]::PenHover($app.Handle, 0.5, 0.5, 500)
                Start-Sleep -Milliseconds 300
                $cursorInside = [Q4Check]::CursorInfo()
                $events.Add("action=return-title qpc=$([Q4Check]::NowTicks()) detail=titlebar")
                [void][Q4Check]::PenHover($app.Handle, 0.5, -0.015, 600)
                Start-Sleep -Milliseconds 300
                $cursorTitle = [Q4Check]::CursorInfo()
                $events.Add("action=return-inside qpc=$([Q4Check]::NowTicks()) detail=inside")
                [void][Q4Check]::PenHover($app.Handle, 0.5, 0.5, 700)
                Start-Sleep -Milliseconds 400
                $cursorReturn = [Q4Check]::CursorInfo()
                Invoke-CheckFrame $penDir 'return' | Out-Null
                $events.Add("action=return-end qpc=$([Q4Check]::NowTicks()) detail=inside")
                Set-Content -Path (Join-Path $penDir 'cursors.txt') -Value @(
                    "inside=$cursorInside", "titlebar=$cursorTitle", "return=$cursorReturn")
                Set-Content -Path (Join-Path $penDir 'actions.txt') -Value $events
            } catch { $errors.Add('pen: ' + $_.Exception.Message) }
        }
        if ($timedOut) { $errors.Add('pen: pen.nonclient_return timed out after 120 s') }

        try {
            Start-Sleep -Milliseconds 1500
            [Q4Check]::PenStop()
            $facts.pen = [ordered]@{ dir = 'pen'; probe = 'pen/probe.csv';
                events = 'pen/pen-events.txt'; actions = 'pen/actions.txt'; canvas = $penCanvas;
                colors_reset = $true;
                captures = [ordered]@{ inside = 'pen/inside.bmp'; left = 'pen/left.bmp';
                    edge_before = 'pen/edge-before.bmp'; edge = 'pen/edge.bmp';
                    single_before = 'pen/single-before.bmp'; single = 'pen/single.bmp';
                    longpress = 'pen/longpress.bmp';
                    dot_before = 'pen/dot-before.bmp'; dot = 'pen/dot.bmp'; return = 'pen/return.bmp' };
                popups = 'pen/popups.txt'; cursors = 'pen/cursors.txt' }
        } catch { $errors.Add('pen: ' + $_.Exception.Message) }
    } catch { $errors.Add('app: ' + $_.Exception.Message) }
    finally { Stop-CheckApp $app }

    # First line right after a fresh start (stage 1/2 item 17).
    try {
        $firstDir = Join-Path $dir 'first'
        New-Item -ItemType Directory -Force $firstDir | Out-Null
        $first = $null
        try {
            $first = Start-CheckApp @($docA) (Join-Path $firstDir 'probe.csv') $firstDir 'first-app'
            $timedOut = Invoke-CheckStep $first 'pen.first_line' 120 {
                try {
                    Start-Sleep -Milliseconds 500
                    [void][Q4Check]::BringToFront($first.Handle)
                    $started = [Q4Check]::PenStart((Join-Path $firstDir 'pen-events.txt'))
                    $start = [Q4Check]::NowTicks()
                    [void][Q4Check]::PenStroke($first.Handle, 0.2, 0.5, 0.8, 0.5, 300)
                    $end = [Q4Check]::NowTicks()
                    Start-Sleep -Milliseconds 500
                    Invoke-CheckFrame $firstDir 'line' | Out-Null
                    Start-Sleep -Milliseconds 1500
                    [Q4Check]::PenStop()
                    Set-Content -Path (Join-Path $firstDir 'actions.txt') -Value @(
                        "pen_start=$started", "stroke_start=$start", "stroke_end=$end")
                    $facts.first_line = [ordered]@{ dir = 'first'; probe = 'first/probe.csv';
                        events = 'first/pen-events.txt'; actions = 'first/actions.txt';
                        capture = 'first/line.bmp'; stroke_start = $start; stroke_end = $end }
                } catch { $errors.Add('pen.first_line: ' + $_.Exception.Message) }
            }
            if ($timedOut) { $errors.Add('pen.first_line: timed out after 120 s') }
        } finally { Stop-CheckApp $first }
    } catch { $errors.Add('first-line: ' + $_.Exception.Message) }

    Stop-CheckWatchdog $watchdog
    $facts.errors = @($errors)
    $facts | ConvertTo-Json -Depth 8 | Set-Content -Path (Join-Path $dir 'facts.json')
    Set-Content -Path (Join-Path $dir 'meta.txt') -Value @(
        "target=$target", "app=$($request.app)", "date=$(Get-Date -Format o)",
        "check=q4-e2e", "errors=$($errors.Count)",
        "computer=$((Get-CimInstance Win32_ComputerSystem).Model)",
        "os=$([System.Environment]::OSVersion.VersionString)")
    Log "check done errors=$($errors.Count)"
    Log 'done'
}

function Get-PresentTail([string]$path) {
    # PresentMon appends rows while the run is live. Return the last row's
    # TimeInQPC, the bytes on disk and the number of data rows in the tail, or
    # a null QPC when the file has no row yet.
    $result = [pscustomobject]@{ Qpc = $null; Bytes = 0; Rows = 0 }
    if (-not (Test-Path $path)) { return $result }
    try { $result.Bytes = (Get-Item -Path $path).Length } catch { }
    try { $lines = @(Get-Content -Path $path -Tail 40 -ErrorAction Stop) } catch { return $result }
    foreach ($line in $lines) {
        $fields = $line.Split(',')
        if ($fields.Count -lt 9) { continue }
        $value = 0L
        if ([long]::TryParse($fields[8], [ref]$value)) { $result.Qpc = $value; $result.Rows++ }
    }
    return $result
}

function Get-ProbeLastQpc([string]$path) {
    if (-not (Test-Path $path)) { return $null }
    try { $lines = @(Get-Content -Path $path -Tail 5 -ErrorAction Stop) } catch { return $null }
    for ($i = $lines.Count - 1; $i -ge 0; $i--) {
        $fields = $lines[$i].Split(',')
        if ($fields.Count -lt 2) { continue }
        $value = 0L
        if ([long]::TryParse($fields[0], [ref]$value)) { return $value }
    }
    return $null
}

function Write-StallDiagnostics($dir, $app, [IntPtr]$hwnd, [string]$presentMonCsv, [string]$probePath,
    [long]$lastQpc, [double]$sincePresent, [int]$silentPolls, [int]$unresponsivePolls, $request) {
    $meta = Join-Path $dir 'meta.txt'
    $stamp = Get-Date
    $hoverSeconds = if ($request.stallHoverSeconds) { [double]$request.stallHoverSeconds } else { 0.5 }
    $resumeSeconds = if ($request.stallResumeSeconds) { [double]$request.stallResumeSeconds } else { 6 }
    # Thread-level CPU is not available from Get-Process, so sample the process
    # twice and divide by the elapsed time: once against one core and once
    # against the whole machine, which the "CPU usage" of the report needs.
    $process = $null
    try { $process = Get-Process -Id $app.Id -ErrorAction Stop } catch { }
    $responding = 'unavailable'
    $cpuCore = 'unavailable'
    $cpuMachine = 'unavailable'
    $workingSetMb = 'unavailable'
    $threads = 'unavailable'
    $handles = 'unavailable'
    if ($process) {
        try { $responding = $process.Responding } catch { }
        try { $workingSetMb = [math]::Round($process.WorkingSet64 / 1MB, 1) } catch { }
        try { $threads = $process.Threads.Count } catch { }
        try { $handles = $process.HandleCount } catch { }
        try {
            $cpuBefore = $process.TotalProcessorTime.TotalSeconds
            $timeBefore = Get-Date
            Start-Sleep -Seconds 2
            $process.Refresh()
            $cpuAfter = $process.TotalProcessorTime.TotalSeconds
            $elapsed = ((Get-Date) - $timeBefore).TotalSeconds
            if ($elapsed -gt 0) {
                $used = ($cpuAfter - $cpuBefore) / $elapsed * 100
                $cpuCore = [math]::Round($used, 1)
                $cpuMachine = [math]::Round($used / [Environment]::ProcessorCount, 1)
            }
        } catch { }
    }
    $lines = @(
        'stall_detected=1',
        ("stall_utc_ms=" + [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()),
        ("stall_qpc=" + [long][System.Diagnostics.Stopwatch]::GetTimestamp()),
        ("stall_last_present_qpc=" + $lastQpc),
        ("stall_seconds_since_last_present=" + [math]::Round($sincePresent, 2)),
        ("stall_silent_polls=" + $silentPolls),
        ("stall_unresponsive_polls=" + $unresponsivePolls),
        ("stall_process_responding=" + $responding),
        ("stall_process_cpu_percent_of_core=" + $cpuCore),
        ("stall_process_cpu_percent_of_machine=" + $cpuMachine),
        ("stall_process_working_set_mb=" + $workingSetMb),
        ("stall_process_threads=" + $threads),
        ("stall_process_handles=" + $handles)
    )
    # The probe is the application's own record. Its last ten lines and the
    # time of the last one are copied next to the run so the report can print
    # them without the whole file.
    $probeTail = @()
    if (Test-Path $probePath) {
        try { $probeTail = @(Get-Content -Path $probePath -Tail 10 -ErrorAction Stop) } catch { }
    }
    $probeLastQpc = Get-ProbeLastQpc $probePath
    Set-Content -Path (Join-Path $dir 'stall-probe-tail.txt') -Value $probeTail
    $lines += ("stall_probe_tail_lines=" + $probeTail.Count)
    $lines += ("stall_probe_last_qpc=" + $probeLastQpc)
    # The pacer keeps no log of its own in this build. Look for a file that
    # carries its name and for the literal in the application's own output so
    # the report can say "none" from a search instead of an assumption.
    $pacerRecords = @()
    foreach ($candidate in @((Join-Path $dir 'app.out'), (Join-Path $dir 'app.err'))) {
        if (Test-Path $candidate) {
            try {
                $pacerRecords += @(Select-String -Path $candidate -Pattern 'KisCanvasFramePacer' -SimpleMatch -ErrorAction SilentlyContinue |
                    ForEach-Object { "source=" + (Split-Path $candidate -Leaf) + " line=" + $_.LineNumber + " text=" + $_.Line })
            } catch { }
        }
    }
    try {
        $data = Join-Path $env:LOCALAPPDATA 'librepaint'
        if (Test-Path $data) {
            # A recursive walk of the application's data directory ran for
            # minutes on the Surface (winstall1), so this reads only the files
            # the application keeps next to kritarc.
            $pacerRecords += @(Get-ChildItem -Path $data -File -Filter '*pacer*' -ErrorAction SilentlyContinue |
                ForEach-Object { "source=" + $_.FullName })
        }
    } catch { }
    $lines += ("stall_pacer_records=" + $(if ($pacerRecords.Count -eq 0) { 'none' } else { $pacerRecords.Count }))
    if ($pacerRecords.Count -gt 0) {
        $lines += ("stall_pacer_last=" + $pacerRecords[-1])
    }
    Add-Content -Path $meta -Value $lines
    # One hover after the stop: the same synthetic pen device the measurement
    # uses, without a stroke. Whether PresentMon records a new present after it
    # tells apart a presentation that resumes from one that stays stopped.
    $hoverError = ''
    $hoverStartQpc = [long][System.Diagnostics.Stopwatch]::GetTimestamp()
    $hoverResult = ''
    try {
        $freshHwnd = [ScreenInput]::MainWindowOf([uint32]$app.Id)
        $hoverHwnd = $hwnd
        if ($freshHwnd -ne [IntPtr]::Zero) { $hoverHwnd = $freshHwnd }
        Set-Content -Path (Join-Path $dir 'stall-hover-window.txt') -Value @(
            ("recorded=0x{0:X}" -f $hwnd.ToInt64()),
            ("looked_up=0x{0:X}" -f $freshHwnd.ToInt64()),
            ("hovered=0x{0:X}" -f $hoverHwnd.ToInt64()),
            ("client=" + [ScreenInput]::ClientRect($hoverHwnd))
        )
        # HoverOnce does not call ShowWindow or SetForegroundWindow: a stopped
        # application does not answer them, and the first version of this test
        # hung the runner there.
        $hoverResult = [PenInject]::HoverOnce($hoverHwnd, (Join-Path $dir 'stall-hover.csv'), $hoverSeconds, 60)
    } catch { $hoverError = $_.Exception.Message }
    $before = (Get-PresentTail $presentMonCsv)
    Start-Sleep -Seconds $resumeSeconds
    $after = (Get-PresentTail $presentMonCsv)
    $hoverEndQpc = [long][System.Diagnostics.Stopwatch]::GetTimestamp()
    $resumed = 0
    if ($null -ne $after.Qpc -and ($null -eq $before.Qpc -or $after.Qpc -gt $before.Qpc)) { $resumed = 1 }
    Add-Content -Path $meta -Value @(
        ("stall_hover_error=" + $hoverError),
        ("stall_hover_result=" + $hoverResult),
        ("stall_hover_start_qpc=" + $hoverStartQpc),
        ("stall_hover_end_qpc=" + $hoverEndQpc),
        ("stall_hover_last_present_before_qpc=" + $before.Qpc),
        ("stall_hover_last_present_after_qpc=" + $after.Qpc),
        ("stall_hover_seconds=" + $hoverSeconds),
        ("stall_hover_wait_seconds=" + $resumeSeconds),
        ("stall_hover_resumed_present=" + $resumed)
    )
    Log ("stall: presenting stopped " + [math]::Round($sincePresent, 1) + " s ago; hover=" + $hoverResult)
}

function Get-PageRect($image) {
    # Finds the white page that fills the middle of a client-area image and
    # returns its rectangle as x,y,width,height in image pixels. The page is
    # the only large white area in the window, and no pointer has touched the
    # canvas before the selection, so the run starts from a clean image.
    Add-Type -AssemblyName System.Drawing
    $bitmap = [System.Drawing.Bitmap]::FromFile($image)
    try {
        $width = $bitmap.Width
        $height = $bitmap.Height
        $cx = [int]($width / 2)
        $cy = [int]($height / 2)
        $isPage = {
            param([int]$x, [int]$y)
            $pixel = $bitmap.GetPixel($x, $y)
            return ($pixel.R -ge 230 -and $pixel.G -ge 230 -and $pixel.B -ge 230)
        }
        if (-not (& $isPage $cx $cy)) {
            throw "the client image has no white page at its centre: $image"
        }
        $left = $cx
        while ($left -gt 0 -and (& $isPage ($left - 1) $cy)) { $left-- }
        $right = $cx
        while ($right -lt $width - 1 -and (& $isPage ($right + 1) $cy)) { $right++ }
        $top = $cy
        while ($top -gt 0 -and (& $isPage $cx ($top - 1))) { $top-- }
        $bottom = $cy
        while ($bottom -lt $height - 1 -and (& $isPage $cx ($bottom + 1))) { $bottom++ }
        return '{0},{1},{2},{3}' -f $left, $top, ($right - $left + 1), ($bottom - $top + 1)
    }
    finally {
        $bitmap.Dispose()
    }
}

function Wait-Hold($dir, $app, [IntPtr]$hwnd, [string]$presentMonCsv, [string]$probePath,
    [double]$holdSeconds, $request) {
    # Keep the application alive after its input so a stopped presentation can
    # be seen, sampled and tested with one hover. The stop is declared when
    # either PresentMon's last present or the application's own probe has not
    # grown for stallSeconds, or when the window stops answering.
    $meta = Join-Path $dir 'meta.txt'
    $holdStartQpc = [long][System.Diagnostics.Stopwatch]::GetTimestamp()
    Add-Content -Path $meta -Value @(
        ("hold_seconds=" + $holdSeconds),
        ("hold_start_qpc=" + $holdStartQpc),
        ("hold_start_utc_ms=" + [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds())
    )
    $stallCheck = [bool]$request.stallCheck
    $stallSeconds = if ($request.stallSeconds) { [double]$request.stallSeconds } else { 6 }
    $deadline = (Get-Date).AddSeconds($holdSeconds)
    $last = Get-PresentTail $presentMonCsv
    $lastPresentChange = Get-Date
    $probeLast = Get-ProbeLastQpc $probePath
    $probeChange = Get-Date
    $unresponsive = 0
    $recorded = $false
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 1000
        $current = Get-PresentTail $presentMonCsv
        if ($null -ne $current.Qpc -and ($null -eq $last.Qpc -or $current.Qpc -ne $last.Qpc)) {
            $last = $current
            $lastPresentChange = Get-Date
        }
        $currentProbe = Get-ProbeLastQpc $probePath
        if ($null -ne $currentProbe -and ($null -eq $probeLast -or $currentProbe -ne $probeLast)) {
            $probeLast = $currentProbe
            $probeChange = Get-Date
        }
        $alive = $true
        try { $alive = -not $app.HasExited } catch { }
        if (-not $alive) {
            if (-not $recorded) { Add-Content -Path $meta -Value 'stall_check_app_exited=1' }
            break
        }
        $stallCheck = [bool]$request.stallCheck
        if (-not $stallCheck -or $recorded) { continue }
        $silent = ((Get-Date) - $lastPresentChange).TotalSeconds
        $probeSilent = ((Get-Date) - $probeChange).TotalSeconds
        $responding = $true
        try {
            $process = Get-Process -Id $app.Id -ErrorAction SilentlyContinue
            if ($process) { $responding = $process.Responding }
        } catch { }
        if (-not $responding) { $unresponsive++ } else { $unresponsive = 0 }
        $stopped = ($unresponsive -ge 3) -or
            ($probeSilent -ge $stallSeconds -and $silent -ge $stallSeconds -and $null -ne $last.Qpc)
        if (-not $stopped) { continue }
        Write-StallDiagnostics $dir $app $hwnd $presentMonCsv $probePath $last.Qpc $silent `
            ([int][math]::Floor($silent)) $unresponsive $request
        $recorded = $true
    }
    $final = Get-PresentTail $presentMonCsv
    if (-not $recorded) { Add-Content -Path $meta -Value 'stall_detected=0' }
    Add-Content -Path $meta -Value @(
        ("hold_end_qpc=" + [long][System.Diagnostics.Stopwatch]::GetTimestamp()),
        ("hold_last_present_qpc=" + $final.Qpc),
        ("hold_probe_last_qpc=" + (Get-ProbeLastQpc $probePath))
    )
}

try {
    $request = Get-Content (Join-Path $here 'request.json') -Raw | ConvertFrom-Json
    $target = [string]$request.target
    $runs = [int]$request.runs
    $settle = if ($request.settleSeconds) { [int]$request.settleSeconds } else { 12 }

    if ($request.check) {
        Invoke-Q4Check $request $target
        return
    }

    $capture = [bool]$request.capture
    $displayCheck = $request.displayCheck
    $captureTool = Join-Path $here 'windows_capture.exe'
    $plan = Join-Path $here 'plan.csv'
    function Invoke-Capture([string]$dir) {
        $log = Join-Path $dir 'capture.log'
        # LIBREPAINT_CAPTURE_DENSE (a target env entry) sets --dense, the dark pixels per
        # column that count as ink. The default 6 also counts the brush outline ring, which
        # leads the ink in motion; a solid brush of 22 pixels needs about 16.
        $captureArguments = @('--out', "`"$dir`"", '--plan', "`"$plan`"")
        if ($env:LIBREPAINT_CAPTURE_DENSE) { $captureArguments += @('--dense', $env:LIBREPAINT_CAPTURE_DENSE) }
        $process = Start-Process -FilePath $captureTool -ArgumentList $captureArguments `
            -PassThru -Wait -WindowStyle Hidden -RedirectStandardOutput $log -RedirectStandardError (Join-Path $dir 'capture.err')
        if ($process.ExitCode -ne 0) { throw "windows_capture failed: $(Get-Content (Join-Path $dir 'capture.err') -Raw)" }
    }
    Add-Type -Path (Join-Path $here 'PenInject.cs')
    Add-Type -Path (Join-Path $here 'ScreenInput.cs')
    Add-Type -Path (Join-Path $here 'WindowCapture.cs') -ReferencedAssemblies System.Drawing
    if ($target -eq 'PenProbe') {
        Add-Type -Path (Join-Path $here 'PenProbe.cs') -ReferencedAssemblies System.Windows.Forms, System.Drawing
    }
    $options = New-Object PenInject+Options
    if ($request.inject) {
        foreach ($property in $request.inject.PSObject.Properties) { $options.($property.Name) = $property.Value }
    }
    $presentMon = Join-Path (Split-Path -Parent $here) 'PresentMon.exe'
    $presentMonEnabled = (-not ([string]$request.presentmon -eq 'off')) -and (-not $displayCheck)
    # Device-state recording is off unless the target asks for it: the
    # per-second WMI samples were suspected of changing the device's power
    # state during a measurement (2026-11-11 05:40).
    $surfaceStateMode = if ($request.surface_state) { [string]$request.surface_state } else { 'off' }
    if ($surfaceStateMode -notin @('off', 'on', 'light')) {
        Log ("unknown surface_state '" + $surfaceStateMode + "', recording nothing")
        $surfaceStateMode = 'off'
    }
    # Waiting for the device to cool is a setting of its own: it reads the
    # WMI temperature once per five seconds before the run and changes nothing
    # during it. It stays on when the state recording is off.
    $surfaceStateWait = if ($null -ne $request.surface_state_wait) { [string]$request.surface_state_wait } else { 'on' }
    if ($surfaceStateWait -notin @('off', 'on')) {
        Log ("unknown surface_state_wait '" + $surfaceStateWait + "', waiting")
        $surfaceStateWait = 'on'
    }
    $surfaceScript = Join-Path $here 'surface_state.ps1'
    # Per-thread CPU is a runner setting and off unless the target asks for
    # it, because it adds a sampling process to every run.
    $threadCpuMode = if ($request.thread_cpu) { [string]$request.thread_cpu } else { 'off' }
    if ($threadCpuMode -notin @('off', 'on')) {
        Log ("unknown thread_cpu '" + $threadCpuMode + "', recording nothing")
        $threadCpuMode = 'off'
    }
    $threadScript = Join-Path $here 'thread_cpu.ps1'
    # Battery power is a runner setting and off unless the target asks for it.
    # It samples Win32_Battery and root\wmi once a second, so a latency run
    # without a power comparison does not pay for it.
    $powerMode = if ($request.power) { [string]$request.power } else { 'off' }
    if ($powerMode -notin @('off', 'on')) {
        Log ("unknown power '" + $powerMode + "', recording nothing")
        $powerMode = 'off'
    }
    $powerScript = Join-Path $here 'power.ps1'
    $runName = if ($request.name) { [string]$request.name } else { $target }
    $id = '{0}-{1}' -f $runName, (Get-Date -Format 'yyyyMMdd-HHmmss')

    $crashLogFailureStreak = 0
    $crashLogFailedRuns = 0
    for ($n = 1; $n -le $runs; $n++) {
        $dir = Join-Path $here ("runs\{0}-{1}" -f $id, $n)
        New-Item -ItemType Directory -Force $dir | Out-Null
        $script:runStatus = Join-Path $dir 'status.txt'
        Set-Content -Path $script:runStatus -Value 'starting'
        Log "run $n $dir"
        Write-Meta $dir $request $target $surfaceStateMode $surfaceStateWait
        Add-Content -Path (Join-Path $dir 'meta.txt') -Value "thread_cpu_mode=$threadCpuMode"
        Add-Content -Path (Join-Path $dir 'meta.txt') -Value "power_mode=$powerMode"
        Write-LaunchFacts $dir 'start' $null
        # Wait for the device to cool before it is measured. The wait runs
        # in a separate process before the sampler and the application start,
        # so a hot device delays the run instead of changing its values,
        # and a blocked WMI read stops at a hard limit instead of holding
        # the runner.
        if ($surfaceStateWait -eq 'on' -and (Test-Path $surfaceScript)) {
            try {
                $waitLines = @(Invoke-SurfaceStateWait $surfaceScript $dir 900 45)
                if ($waitLines.Count) {
                    Add-Content -Path (Join-Path $dir 'meta.txt') -Value $waitLines
                    Log ("surface state wait: " + ($waitLines -join ' '))
                }
            } catch {
                Add-Content -Path (Join-Path $dir 'meta.txt') -Value @(
                    'surface_state_wait=failed',
                    ("surface_state_wait_error=" + $_.Exception.Message)
                )
                Log ("surface state wait failed: " + $_.Exception.Message)
            }
        } else {
            Add-Content -Path (Join-Path $dir 'meta.txt') -Value @(
                'surface_state_wait=off',
                'surface_state_wait_seconds=0'
            )
        }

        if ($target -eq 'PenProbe') {
            if ($capture) {
                $planSeconds = [double]((Get-Content $plan -Tail 1).Split(',')[0])
                $hwnd = [PenProbe]::Start((Join-Path $dir 'probe.csv'), [int]$planSeconds + 30)
                Start-Sleep -Seconds 2
                try { Invoke-Capture $dir } finally { [PenProbe]::Stop() }
            } else {
                $seconds = [int]($options.HoverSeconds + $options.Strokes * ($options.StrokeSeconds + $options.GapSeconds) + 8)
                $hwnd = [PenProbe]::Start((Join-Path $dir 'probe.csv'), $seconds)
                Start-Sleep -Seconds 2
                [PenInject]::Run($hwnd, (Join-Path $dir 'inject.csv'), $options) | Out-Null
                [PenProbe]::Stop()
            }
            continue
        }

        $canvas = Join-Path $dir 'canvas.png'
        Add-Type -AssemblyName System.Drawing
        $bitmap = New-Object System.Drawing.Bitmap 2048, 1536
        $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
        $graphics.Clear([System.Drawing.Color]::White)
        $graphics.Dispose()
        $bitmap.Save($canvas, [System.Drawing.Imaging.ImageFormat]::Png)
        $bitmap.Dispose()

        $sessionName = if ($request.presentmon_session) { [string]$request.presentmon_session } else { 'LibrePaintPenLatency' }
        $presentMonCsv = Join-Path $dir 'presentmon.csv'
        $presentMonErr = Join-Path $dir 'presentmon.err'
        $presentMonOut = Join-Path $dir 'presentmon.out'
        $pm = $null
        $sessionStarted = $false
        # PresentMon can stop consuming events while the application keeps
        # running (2026-11-10: a 1.2 s CSV for a 33 s run). Record whether the
        # process itself exited before the runner stopped it, and when.
        $pmExitedBeforeStop = $false
        $pmStartedAt = $null
        $pmStoppedAt = $null

        Set-TargetEnvironment $request.env
        if ($target -eq 'LibrePaint') { $env:LIBREPAINT_LATENCY_LOG = Join-Path $dir 'probe.csv' }
        else { Remove-Item Env:LIBREPAINT_LATENCY_LOG -ErrorAction SilentlyContinue }
        $kritarcRequest = $request.kritarc
        # The pinning below needs the backup that Set-TargetKritarc makes, so a
        # run without scenario keys still passes an (empty) key map.
        if (-not $kritarcRequest) { $kritarcRequest = [pscustomobject]@{} }
        $kritarcState = Set-TargetKritarc $dir $kritarcRequest
        if ($target -eq 'LibrePaint') { Set-TargetKritarcColors $dir }
        # Record the values that are actually in effect after the target's
        # overrides. The scenario's newOutlineStyle and fpsLimit are not
        # written by the Windows runner, so the run has to state what it read
        # instead of assuming the scenario was applied.
        $effective = Get-KritarcGroupValues 'General' @('newOutlineStyle', 'fpsLimit')
        $effectiveLines = @()
        foreach ($key in @('newOutlineStyle', 'fpsLimit')) {
            $value = if ($effective -and $effective.ContainsKey($key)) { $effective[$key] } else { 'absent' }
            $effectiveLines += "kritarc_effective.$key=$value"
        }
        Add-Content -Path (Join-Path $dir 'meta.txt') -Value $effectiveLines
        # Device state: one sample before the application starts, one per
        # second while the run happens, and one after the application exits.
        # The sampler is a separate process so it keeps sampling while this
        # script waits for the capture tool.
        $surfaceCsv = Join-Path $dir 'surface-state.csv'
        $surfaceStop = Join-Path $dir 'surface-state.stop'
        $surfaceSampler = $null
        $appExitedDuringRun = $false
        if ($surfaceStateMode -ne 'off' -and (Test-Path $surfaceScript)) {
            try {
                & $surfaceScript -Out $surfaceCsv -Phase before -Samples 1
            } catch {
                Log ("surface state before failed: " + $_.Exception.Message)
            }
            try {
                $surfaceSampler = Start-Process -FilePath 'powershell.exe' -PassThru -WindowStyle Hidden `
                    -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$surfaceScript`"",
                        '-Out', "`"$surfaceCsv`"", '-Phase', 'during', '-IntervalMs', '1000', '-Mode', $surfaceStateMode,
                        '-StopFile', "`"$surfaceStop`"") `
                    -RedirectStandardOutput (Join-Path $dir 'surface-state.out') `
                    -RedirectStandardError (Join-Path $dir 'surface-state.err')
            } catch {
                Log ("surface state sampler did not start: " + $_.Exception.Message)
            }
        }
        $appImage = if ($displayCheck) { [string]$displayCheck.image } else { $canvas }
        $app = $null
        $threadSampler = $null
        $threadStop = Join-Path $dir 'threads.stop'
        $threadCsv = Join-Path $dir 'threads.csv'
        $powerSampler = $null
        $powerStop = Join-Path $dir 'power.stop'
        $powerCsv = Join-Path $dir 'power.csv'
        $appOut = Join-Path $dir 'app.out'
        $appErr = Join-Path $dir 'app.err'
        $selectionPlugin = $null
        try {
            # Battery sampling starts before the application so the CSV has a
            # sample at the start as well as one per second through the input
            # window. It is one extra process reading the battery counters;
            # the mode is off by default.
            if ($powerMode -eq 'on' -and (Test-Path $powerScript)) {
                try {
                    $powerSampler = Start-Process -FilePath 'powershell.exe' -PassThru -WindowStyle Hidden `
                        -ArgumentList @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass',
                            '-File', "`"$powerScript`"", '-Out', "`"$powerCsv`"", '-IntervalMs', '1000',
                            '-StopFile', "`"$powerStop`"") `
                        -RedirectStandardOutput (Join-Path $dir 'power.out') `
                        -RedirectStandardError (Join-Path $dir 'power.err')
                } catch {
                    Log ("power sampler did not start: " + $_.Exception.Message)
                }
            }

            # Keep the application's own log: it names the OpenGL mode, failed
            # plugins and the canvas state, which the probe cannot show. A run
            # whose canvas stopped repainting (2026-11-10 22:55) needs these
            # lines to tell a failed GL start from a stalled update path.
            # Count the crash records immediately before the launch, so the
            # records the launch adds are attributed to this run.
            $crashBefore = @(Get-CrashRecordLines $crashLogPath).Count
            Add-Content -Path (Join-Path $dir 'meta.txt') -Value "crash_log_before=$crashBefore"
            # A selection run names how the selection is made. "pen" makes it
            # with the rectangular selection tool and a pen drag, without the
            # plugin. The other modes install and enable the perfselection
            # plugin: "window" and "change" let it create the selection through
            # document.setSelection after the trigger appears, and "plugin"
            # runs it with the trigger absent, so the plugin polls without
            # calling document.setSelection. That separates the selection from
            # a plugin that is merely running.
            $selectionMode = [string]$request.selection
            $selectionPen = $selectionMode -eq 'pen'
            if ($selectionMode -and -not $selectionPen) {
                $selectionPlugin = Install-SelectionPlugin $dir
                Set-KritarcGroupKey 'python' 'enable_perfselection' 'true'
                $env:LIBREPAINT_PERF_SELECTION = '1'
                $env:LIBREPAINT_PERF_SELECTION_OUT = Join-Path $dir 'selection.json'
                $env:LIBREPAINT_PERF_SELECTION_TRIGGER = Join-Path $dir 'selection-go'
                $env:LIBREPAINT_PERF_SELECTION_READY = Join-Path $dir 'selection-ready.json'
            } else {
                foreach ($name in @('LIBREPAINT_PERF_SELECTION', 'LIBREPAINT_PERF_SELECTION_OUT',
                        'LIBREPAINT_PERF_SELECTION_TRIGGER', 'LIBREPAINT_PERF_SELECTION_READY')) {
                    Remove-Item "Env:$name" -ErrorAction SilentlyContinue
                }
            }
            $app = Start-Process -FilePath $request.app -ArgumentList @('--nosplash', "`"$appImage`"") -PassThru `
                -RedirectStandardOutput $appOut -RedirectStandardError $appErr
            $hwnd = Wait-MainWindow $app 120
            Write-LaunchFacts $dir 'window' $app

            # Per-thread CPU sampling starts with the window and runs until
            # the application exits. It is one extra process reading the
            # process's own thread counters; the mode is off by default.
            if ($threadCpuMode -eq 'on' -and (Test-Path $threadScript)) {
                try {
                    $threadSampler = Start-Process -FilePath 'powershell.exe' -PassThru -WindowStyle Hidden `
                        -ArgumentList @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass',
                            '-File', "`"$threadScript`"", '-ProcessId', [string]$app.Id,
                            '-Out', "`"$threadCsv`"", '-IntervalMs', '500',
                            '-StopFile', "`"$threadStop`"") `
                        -RedirectStandardOutput (Join-Path $dir 'thread-cpu.out') `
                        -RedirectStandardError (Join-Path $dir 'thread-cpu.err')
                } catch {
                    Log ("thread CPU sampler did not start: " + $_.Exception.Message)
                }
            }

            # Start PresentMon after the app window exists: --process_id is
            # then valid and --terminate_on_proc_exit sees the process exit.
            # One fixed session name (see presentmon_command.py) is stopped
            # before and after each run so that a killed PresentMon cannot
            # leave a session behind.
            if ($presentMonEnabled) {
                Stop-PresentMonSession $sessionName
                Get-Process -Name 'PresentMon*' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
                Start-Sleep -Milliseconds 500
                $argTemplate = if ($request.presentmon_arguments) { @($request.presentmon_arguments) } else {
                    @('--process_id', '{pid}', '--output_file', '{output}', '--qpc_time',
                        '--no_console_stats', '--terminate_on_proc_exit', '--session_name', $sessionName)
                }
                $pmArgs = @($argTemplate | ForEach-Object {
                    ([string]$_).Replace('{pid}', [string]$app.Id).Replace('{output}', $presentMonCsv)
                })
                $pm = Start-Process -FilePath $presentMon -ArgumentList $pmArgs -PassThru -WindowStyle Hidden `
                    -RedirectStandardError $presentMonErr -RedirectStandardOutput $presentMonOut
                $pmStartedAt = Get-Date
                for ($i = 0; $i -lt 40; $i++) {
                    if (Test-PresentMonSession $sessionName) { $sessionStarted = $true; break }
                    if ($pm.HasExited) { break }
                    Start-Sleep -Milliseconds 250
                }
                if (-not $sessionStarted) { Log 'presentmon session did not start' }
            }

            Start-Sleep -Seconds $settle
            Write-LaunchFacts $dir 'capture' $app
            if ($selectionPen) {
                # The old selection procedure: the rectangular selection tool
                # (J), a pen drag in the bottom-right corner of the page, and
                # the brush (B). With the canvas as a child widget the drag
                # confirms the selection, and the corner keeps the outline out
                # of the trajectory, as the plugin's corner selection does. The
                # mode names the evidence: "pen" needs the images before and
                # after the selection to differ inside the application window.
                # WindowCapture refuses an image when another process's window
                # covers the application, so changed pixels lie inside the
                # application window.
                $selectionBefore = Join-Path $dir 'selection-before.png'
                $selectionAfter = Join-Path $dir 'selection-after.png'
                $selectionDrag = Join-Path $dir 'selection-drag.csv'
                [void][WindowCapture]::EnsureInsideWorkArea($hwnd)
                $firstError = [WindowCapture]::Save($hwnd, $selectionBefore)
                if ($firstError) { throw "the selection check could not capture before the selection: $firstError" }
                $client = [ScreenInput]::ClientRect($hwnd)
                $page = Get-PageRect $selectionBefore
                $clientParts = @($client.Split(',') | ForEach-Object { [int]$_ })
                $pageParts = @($page.Split(',') | ForEach-Object { [int]$_ })
                $inset = 8
                $x1 = $clientParts[0] + $pageParts[0] + $pageParts[2] - $inset
                $y1 = $clientParts[1] + $pageParts[1] + $pageParts[3] - $inset
                $x0 = $x1 - [int][math]::Round($pageParts[2] * 0.08)
                $y0 = $y1 - [int][math]::Round($pageParts[3] * 0.08)
                $selectionTool = [ScreenInput]::Key(0x4A)
                Start-Sleep -Milliseconds 300
                $selectionDragFacts = [PenInject]::SelectionDrag($hwnd, $selectionDrag, $x0, $y0, $x1, $y1)
                Start-Sleep -Milliseconds 600
                $selectionBrush = [ScreenInput]::Key(0x42)
                Start-Sleep -Milliseconds 600
                [void][WindowCapture]::EnsureInsideWorkArea($hwnd)
                $secondError = [WindowCapture]::Save($hwnd, $selectionAfter)
                if ($secondError) { throw "the selection check could not capture after the selection: $secondError" }
                $change = [WindowCapture]::MeasureChange($selectionBefore, $selectionAfter, 16)
                $changeCount = 0
                if ($change -match 'count=(\d+)') { $changeCount = [int]$Matches[1] }
                Add-Content -Path (Join-Path $dir 'meta.txt') -Value @(
                    ("selection_mode=" + $selectionMode),
                    ("selection_page=" + $page),
                    ("selection_client=" + $client),
                    ("selection_rect=" + $x0 + "," + $y0 + "," + $x1 + "," + $y1),
                    ("selection_drag=" + $selectionDragFacts),
                    ("selection_key_j=" + $selectionTool),
                    ("selection_key_b=" + $selectionBrush),
                    ("selection_change=" + $change),
                    ("selection_change_count=" + $changeCount)
                )
                Log ("selection panel: mode=pen rect=" + $x0 + "," + $y0 + "-" + $x1 + "," + $y1 + " " + $change)
                if ($changeCount -lt 1) {
                    throw "the selection change did not appear: " + $change
                }
                # The measurement and the capture tool start from the
                # maximized window, so return to it before the input window.
                [void][WindowCapture]::Maximize($hwnd)
            }
            elseif ($selectionMode -eq 'plugin') {
                # The plugin is installed, enabled and running with the
                # trigger absent, so it never creates a selection. The ready
                # record from its setup shows that the application loaded it.
                $readyRecord = Join-Path $dir 'selection-ready.json'
                $readyDeadline = (Get-Date).AddSeconds(10)
                while ((Get-Date) -lt $readyDeadline -and -not (Test-Path $readyRecord)) {
                    Start-Sleep -Milliseconds 250
                }
                $readyFacts = 'missing'
                if (Test-Path $readyRecord) { $readyFacts = (Get-Content $readyRecord -Raw).Trim() }
                Add-Content -Path (Join-Path $dir 'meta.txt') -Value @(
                    ("selection_mode=" + $selectionMode),
                    ("selection_plugin_ready=" + $readyFacts),
                    ("selection_plugin_trigger=absent")
                )
                Log ("selection panel: mode=plugin trigger=absent ready=" + $readyFacts)
                if ($readyFacts -eq 'missing') {
                    throw "the selection plugin did not report that it started"
                }
            }
            elseif ($selectionMode) {
                # The perfselection plugin creates the selection through
                # document.setSelection, which works with the canvas as a child
                # window too. The mode names the accepted evidence: "window"
                # needs the panel as its own window, "change" needs the images
                # before and after the selection to differ inside the
                # application window, and "nopanel" needs the selection with
                # the panel window absent. WindowCapture refuses an image when
                # another process's window covers the application, so changed
                # pixels lie inside the application window. No key or pen
                # input is sent for the selection.
                $selectionBefore = Join-Path $dir 'selection-before.png'
                $selectionAfter = Join-Path $dir 'selection-after.png'
                $selectionRecord = Join-Path $dir 'selection.json'
                $selectionTrigger = Join-Path $dir 'selection-go'
                [void][WindowCapture]::EnsureInsideWorkArea($hwnd)
                $firstError = [WindowCapture]::Save($hwnd, $selectionBefore)
                if ($firstError) { throw "the selection check could not capture before the selection: $firstError" }
                $windowsBefore = [ScreenInput]::VisibleWindows([uint32]$app.Id, $hwnd)
                New-Item -ItemType File -Force $selectionTrigger | Out-Null
                # The plugin records its own epoch time when it writes
                # selection.json. This pair maps that clock to the QPC clock of
                # PresentMon and the probe, so the report can measure from the
                # selection to the last present inside one run.
                Add-Content -Path (Join-Path $dir 'meta.txt') -Value @(
                    ("selection_trigger_utc_ms=" + [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()),
                    ("selection_trigger_qpc=" + [long][System.Diagnostics.Stopwatch]::GetTimestamp()),
                    ("qpc_frequency=" + [System.Diagnostics.Stopwatch]::Frequency)
                )
                $selectionDeadline = (Get-Date).AddSeconds(30)
                while ((Get-Date) -lt $selectionDeadline -and -not (Test-Path $selectionRecord)) {
                    Start-Sleep -Milliseconds 250
                }
                Start-Sleep -Milliseconds 1200
                $windowsAfter = [ScreenInput]::VisibleWindows([uint32]$app.Id, $hwnd)
                [void][WindowCapture]::EnsureInsideWorkArea($hwnd)
                $secondError = [WindowCapture]::Save($hwnd, $selectionAfter)
                if ($secondError) { throw "the selection check could not capture after the selection: $secondError" }
                $change = [WindowCapture]::MeasureChange($selectionBefore, $selectionAfter, 16)
                $selectionFacts = 'missing'
                if (Test-Path $selectionRecord) { $selectionFacts = (Get-Content $selectionRecord -Raw).Trim() }
                $afterCount = 0
                if ($windowsAfter -match 'count=(\d+)') { $afterCount = [int]$Matches[1] }
                $changeCount = 0
                if ($change -match 'count=(\d+)') { $changeCount = [int]$Matches[1] }
                Add-Content -Path (Join-Path $dir 'meta.txt') -Value @(
                    ("selection_mode=" + $selectionMode),
                    ("selection_plugin=" + $selectionFacts),
                    ("selection_windows_before=" + $windowsBefore),
                    ("selection_windows_after=" + $windowsAfter),
                    ("selection_windows_after_count=" + $afterCount),
                    ("selection_change=" + $change),
                    ("selection_change_count=" + $changeCount)
                )
                Log ("selection panel: mode=" + $selectionMode + " windows=" + $afterCount + " " + $change)
                if ($selectionMode -eq 'change') {
                    if ($changeCount -lt 1) {
                        throw "the selection change did not appear: " + $change
                    }
                }
                elseif ($selectionMode -eq 'nopanel') {
                    # A run without the panel needs the selection itself and
                    # no panel window. The plugin writes the panel state it
                    # left, so a missing record or field fails the run.
                    $selectionData = $null
                    if (Test-Path $selectionRecord) {
                        $selectionData = Get-Content $selectionRecord -Raw | ConvertFrom-Json
                    }
                    $panelEnabled = $null
                    $hasSelection = $false
                    if ($null -ne $selectionData) {
                        $panelEnabled = $selectionData.panel_enabled
                        $hasSelection = [bool]$selectionData.has_selection
                    }
                    if ($null -eq $selectionData -or -not $hasSelection -or $panelEnabled -ne $false -or $afterCount -ne 0) {
                        throw "the selection without the panel was not accepted: " + $selectionFacts + " windows=" + $windowsAfter
                    }
                }
                elseif ($afterCount -lt 1) {
                    throw "the selection panel did not appear: " + $windowsAfter
                }
                # The measurement and the capture tool start from the
                # maximized window, so return to it before the input window.
                [void][WindowCapture]::Maximize($hwnd)
            }
            if ($displayCheck) { Invoke-DisplayCheck $dir $app ([string]$displayCheck.image) }
            elseif ($capture) {
                # The capture tool injects the pointer itself (it replays the
                # plan without PenInject.cs), so the foreground has to be read
                # here, right before the tool starts its first sample. Without
                # this, every capture-mode run reported foreground_inject
                # unknown and a run that lost the foreground looked like a tool
                # that dropped the press.
                $injectForeground = Get-Foreground
                Add-Content -Path (Join-Path $dir 'meta.txt') -Value ("foreground_inject_start=pid={0} name={1} visible={2} same_window={3} app={4} retried=False" -f `
                    $injectForeground.pid, $injectForeground.name, $injectForeground.visible,
                    ($injectForeground.hwnd -eq $hwnd), ($injectForeground.pid -eq $app.Id))
                # The capture tool finds the canvas from the pixels. The two
                # window records below say where the application put the
                # canvas child window and its own client area, so a run that
                # detects the canvas at a different place can tell a moved
                # window from a changed canvas.
                Add-Content -Path (Join-Path $dir 'meta.txt') -Value @(
                    ("main_client=" + [ScreenInput]::ClientRect($hwnd)),
                    ("app_children=" + [ScreenInput]::ChildWindows($hwnd))
                )
                Invoke-Capture $dir
            }
            else {
                if ($request.noPen) {
                    # A run that measures the application without the pen sends
                    # no pointer event at all. PenInject.Run always ends with a
                    # leave sample, so it cannot express "no input".
                    Add-Content -Path (Join-Path $dir 'meta.txt') -Value 'pen_input=none'
                } else {
                    [PenInject]::Run($hwnd, (Join-Path $dir 'inject.csv'), $options) | Out-Null
                    # PenInject records the window in front right before the first
                    # sample (and after one retry), so the run separates "the app
                    # was in front when the capture began" from "it was still in
                    # front when the input began".
                    Add-Content -Path (Join-Path $dir 'meta.txt') `
                        -Value "foreground_inject_start=$([PenInject]::ForegroundInjectStart)"
                }
            }
            # The probe writer flushes every 500 ms; leave time for the last batch.
            Start-Sleep -Milliseconds 1500
            $holdSeconds = if ($request.holdSeconds) { [double]$request.holdSeconds } else { 0 }
            if ($holdSeconds -gt 0) {
                Wait-Hold $dir $app $hwnd $presentMonCsv (Join-Path $dir 'probe.csv') $holdSeconds $request
            }
        }
        finally {
            # An application that is gone before the runner stops it crashed
            # during the run; its capture has no ink to analyze, so the run
            # fails instead of stopping the whole measurement (Issue #108,
            # 2026-12-03: two paced launches crashed at startup).
            if ($app -and $app.HasExited) {
                $appExitedDuringRun = $true
                Add-Content -Path (Join-Path $dir 'meta.txt') `
                    -Value "app_exited_during_run=1", "app_exit_code=$($app.ExitCode)"
            } elseif ($app) {
                Stop-Process -Id $app.Id -Force
                [void]$app.WaitForExit(5000)
            }
            if ($threadSampler) {
                try { Set-Content -Path $threadStop -Value 'stop' } catch { }
                try {
                    if (-not $threadSampler.WaitForExit(15000)) {
                        Stop-Process -Id $threadSampler.Id -Force -ErrorAction SilentlyContinue
                        [void]$threadSampler.WaitForExit(5000)
                    }
                } catch { }
            }
            if ($powerSampler) {
                try { Set-Content -Path $powerStop -Value 'stop' } catch { }
                try {
                    if (-not $powerSampler.WaitForExit(15000)) {
                        Stop-Process -Id $powerSampler.Id -Force -ErrorAction SilentlyContinue
                        [void]$powerSampler.WaitForExit(5000)
                    }
                } catch { }
            }
            if ($pm) {
                try {
                    $pm.Refresh()
                    $pmExitedBeforeStop = $pm.HasExited
                } catch { }
                # Stop the session first: ProcessTrace then returns, PresentMon
                # flushes the CSV and exits even when it missed the process
                # exit event.
                Stop-PresentMonSession $sessionName
                if (-not $pm.WaitForExit(15000)) {
                    Stop-Process -Id $pm.Id -Force -ErrorAction SilentlyContinue
                    [void]$pm.WaitForExit(5000)
                }
                $pmStoppedAt = Get-Date
            }
            Restore-TargetKritarc $dir $kritarcState
            Remove-SelectionPlugin $selectionPlugin
            Remove-Item Env:LIBREPAINT_PERF_SELECTION -ErrorAction SilentlyContinue
            Remove-Item Env:LIBREPAINT_PERF_SELECTION_OUT -ErrorAction SilentlyContinue
            Remove-Item Env:LIBREPAINT_PERF_SELECTION_TRIGGER -ErrorAction SilentlyContinue
            # Stop the device sampler after the application is gone, so the
            # last samples describe the end of the run.
            if ($surfaceSampler) {
                try { Set-Content -Path $surfaceStop -Value 'stop' } catch { }
                try {
                    if (-not $surfaceSampler.WaitForExit(15000)) {
                        Stop-Process -Id $surfaceSampler.Id -Force -ErrorAction SilentlyContinue
                        [void]$surfaceSampler.WaitForExit(5000)
                    }
                } catch { }
            }
        }
        # Count again at the end of the run before the application exit check,
        # so a run whose application exited still records whether the crash
        # log grew. A record added by the launch marks the run failed even
        # though the process kept running, and the first added record names
        # the crash in the run's own status.txt.
        $crashReadable = Test-CrashLogReadable $crashLogPath
        $crashRecords = @()
        $crashAfter = 0
        $crashGrew = $false
        $crashFirstRecord = ''
        if ($crashReadable) {
            $crashRecords = @(Get-CrashRecordLines $crashLogPath)
            $crashAfter = $crashRecords.Count
            $crashGrew = $crashAfter -gt $crashBefore
            if ($crashGrew) { $crashFirstRecord = ([string]$crashRecords[$crashBefore]).Trim() }
        }
        $crashAfterLine = if ($crashReadable) { "crash_log_after=$crashAfter" } else { 'crash_log_after=unreadable' }
        $crashGrewLine = if ($crashReadable) { "crash_log_grew=$crashGrew" } else { 'crash_log_grew=unreadable' }
        Add-Content -Path (Join-Path $dir 'meta.txt') -Value @($crashAfterLine, $crashGrewLine)
        if ($crashGrew -and $crashFirstRecord) {
            Add-Content -Path (Join-Path $dir 'meta.txt') -Value ("crash_log_first_record=" + $crashFirstRecord)
        }
        if ($appExitedDuringRun) {
            if ($crashGrew -and $crashFirstRecord) { Log ("crash log first record: " + $crashFirstRecord) }
            throw "the application exited during the run"
        }
        if ($threadCpuMode -eq 'on') {
            $threadLines = @(
                "thread_cpu_csv_bytes=$(if (Test-Path $threadCsv) { (Get-Item $threadCsv).Length } else { 0 })",
                "thread_cpu_samples=$(if (Test-Path $threadCsv) { [math]::Max(0, @(Get-Content $threadCsv | Where-Object { $_ -and -not $_.StartsWith('#') }).Count - 1) } else { 0 })",
                "thread_cpu_process_exit=$(if ($threadSampler) { $threadSampler.HasExited } else { 'not-started' })"
            )
            Add-Content -Path (Join-Path $dir 'meta.txt') -Value $threadLines
        }
        if ($powerMode -eq 'on') {
            $powerAc = 0
            $powerRows = @()
            if (Test-Path $powerCsv) {
                try {
                    $powerRows = @(Get-Content $powerCsv |
                        Where-Object { $_ -and -not $_.StartsWith('#') } | ConvertFrom-Csv)
                    foreach ($row in $powerRows) {
                        $online = ([string]$row.power_online).Trim()
                        $charging = ([string]$row.charging).Trim()
                        $batteryStatus = ([string]$row.battery_status).Trim()
                        if ($online -in @('True', '1') -or $charging -in @('True', '1') -or
                            $batteryStatus -in @('2', '6', '7', '8', '9')) {
                            $powerAc = 1
                        }
                    }
                } catch {
                    Log ("power summary failed: " + $_.Exception.Message)
                }
            }
            $powerLines = @(
                "power_ac=$powerAc",
                "power_csv_bytes=$(if (Test-Path $powerCsv) { (Get-Item $powerCsv).Length } else { 0 })",
                "power_samples=$($powerRows.Count)",
                "power_sampler_exited=$(if ($powerSampler) { $powerSampler.HasExited } else { 'not-started' })"
            )
            Add-Content -Path (Join-Path $dir 'meta.txt') -Value $powerLines
        }
        if ($surfaceStateMode -ne 'off' -and (Test-Path $surfaceScript)) {
            try {
                & $surfaceScript -Out $surfaceCsv -Phase after -Samples 1
            } catch {
                Log ("surface state after failed: " + $_.Exception.Message)
            }
            try {
                Write-SurfaceStateSummary $dir $surfaceCsv
            } catch {
                Log ("surface state summary failed: " + $_.Exception.Message)
            }
        }
        # State the application left in kritarc, after the overrides are
        # restored: the canvas writes canvasState and the chosen renderer.
        $afterKeys = Get-KritarcValues @('canvasState', 'OpenGLRenderer', 'useOpenGL', 'useMaximumFrameLatencyOne')
        $afterLines = @()
        foreach ($key in @('canvasState', 'OpenGLRenderer', 'useOpenGL', 'useMaximumFrameLatencyOne')) {
            $value = if ($afterKeys -and $afterKeys.ContainsKey($key)) { $afterKeys[$key] } else { 'absent' }
            $afterLines += "kritarc_after.$key=$value"
        }
        $afterLines += "app_log_bytes=$(if (Test-Path $appOut) { (Get-Item $appOut).Length } else { 0 })"
        $afterLines += "app_err_bytes=$(if (Test-Path $appErr) { (Get-Item $appErr).Length } else { 0 })"
        Add-Content -Path (Join-Path $dir 'meta.txt') -Value $afterLines
        if ($presentMonEnabled) {
            $recorded = (Test-Path $presentMonCsv) -and ((Get-Item $presentMonCsv).Length -gt 0)
            $presentMonState = if ($recorded) { 'present' } else { 'none' }
            $lines = @(
                "presentmon_result=$presentMonState",
                "presentmon_session=$sessionName",
                "presentmon_session_started=$sessionStarted",
                "presentmon_session_after=$(Test-PresentMonSession $sessionName)",
                "presentmon_csv_bytes=$(if (Test-Path $presentMonCsv) { (Get-Item $presentMonCsv).Length } else { 0 })",
                "presentmon_err_bytes=$(if (Test-Path $presentMonErr) { (Get-Item $presentMonErr).Length } else { 0 })",
                "presentmon_out_bytes=$(if (Test-Path $presentMonOut) { (Get-Item $presentMonOut).Length } else { 0 })"
            )
            if ($pm) {
                $lines += "presentmon_exited_before_stop=$pmExitedBeforeStop"
                if ($pmStartedAt) { $lines += "presentmon_started_at=$($pmStartedAt.ToString('o'))" }
                if ($pmStoppedAt) { $lines += "presentmon_stopped_at=$($pmStoppedAt.ToString('o'))" }
                $exitCode = $null
                try { $exitCode = $pm.ExitCode } catch { }
                if ($null -ne $exitCode) { $lines += "presentmon_exit=$exitCode" }
                else { $lines += "presentmon_exit=unavailable" }
            }
            if ((Test-Path $presentMonErr) -and ((Get-Item $presentMonErr).Length -gt 2)) {
                $errText = ((Get-Content $presentMonErr -Raw) -replace "`r?`n", ' ').Trim()
                if ($errText.Length -gt 300) { $errText = $errText.Substring(0, 300) }
                $lines += "presentmon_error=$errText"
            }
            Add-Content -Path (Join-Path $dir 'meta.txt') -Value $lines
            Log "presentmon=$presentMonState"
        }
        Start-Sleep -Seconds 2
        if ($crashGrew) {
            $crashLogFailureStreak++
            $crashLogFailedRuns++
            if ($crashFirstRecord) { Log ("crash log first record: " + $crashFirstRecord) }
            Log 'failed: crash log grew during the run'
            # Two such runs in a row: stop here instead of leaving more
            # values that cannot enter the aggregation.
            if ($crashLogFailureStreak -ge 2) { exit 7 }
        } else {
            $crashLogFailureStreak = 0
        }
    }
    if ($crashLogFailedRuns -gt 0) { exit 1 }
    Log 'done'
}
catch {
    Log ("failed: " + $_.Exception.Message)
    exit 1
}
