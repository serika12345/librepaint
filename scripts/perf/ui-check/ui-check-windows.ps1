# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs the UI check on Windows in the interactive desktop session. The
# scheduled task that runs run-surface.ps1 starts this script when
# ui-check-request.json exists next to run-surface.ps1:
#
#   { "app": "<path to LibrePaint.exe>", "name": "default" | "off" | "child",
#     "child": "" | "0" | "1" }
#
# The script installs the waylandcheck plugin into the user's data directory
# for the run and removes it afterwards, saves and restores kritarc, starts the
# application with LIBREPAINT_UI_CHECK_OUT and captures the main window's
# client area at every state the plugin records. Pen strokes come from
# PenInject.cs (CheckStroke). status.txt reports progress and ends with "done"
# or "failed: <reason>". The run directory holds states.jsonl, <state>.png,
# pen.csv, app.log and meta.txt.
#
# The user's data directory is used because Krita reads its standard Windows
# locations; a copy of a plugin that was already there is put back, and the
# whole kritarc is restored after the application exits.

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$status = Join-Path $here 'status.txt'
$requestPath = Join-Path $here 'ui-check-request.json'

function Log([string]$text) {
    Add-Content -Path $status -Value $text
    if ($script:meta) { Add-Content -Path $script:meta -Value $text }
}

$request = Get-Content -LiteralPath $requestPath -Raw | ConvertFrom-Json
Remove-Item -LiteralPath $requestPath -Force
$name = [string]$request.name
$child = [string]$request.child
$stepList = [string]$request.states
$out = Join-Path $here ("runs\ui-check-" + $name)
Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $out | Out-Null
$script:meta = Join-Path $out 'meta.txt'
Set-Content -Path $status -Value ("starting ui-check " + $name)

$states = Join-Path $out 'states.jsonl'
New-Item -ItemType File -Force $states | Out-Null
$app = $null
$script:kritarcTouched = $false
$script:pluginStarted = $false
$script:verdict = 'failed: the check stopped before it recorded a verdict'
$kritarc = Join-Path $env:LOCALAPPDATA 'librepaintrc'
$kritarcBackup = Join-Path $out 'kritarc-before.txt'
$resource = Join-Path $env:APPDATA 'librepaint\pykrita'
$pluginSource = Join-Path $here 'waylandcheck'
$pluginDesktop = Join-Path $here 'kritapykrita_waylandcheck.desktop'
$pluginDir = Join-Path $resource 'waylandcheck'
$pluginDirBackup = Join-Path $out 'plugin-before\waylandcheck'
$pluginDesktopBackup = Join-Path $out 'plugin-before\kritapykrita_waylandcheck.desktop'
$canvas = Join-Path $here 'ui-check-canvas.png'

function Set-KritarcRootKey([string]$key, [string]$value) {
    # Root keys must go before the first [Group] line; replace in place or
    # append to the root block, as run-surface.ps1 does.
    $lines = @()
    if (Test-Path -LiteralPath $kritarc) { $lines = @([System.IO.File]::ReadAllLines($kritarc)) }
    $section = $lines.Count
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match '^\s*\[') { $section = $i; break }
    }
    $root = New-Object System.Collections.Generic.List[string]
    for ($i = 0; $i -lt $section; $i++) { $root.Add($lines[$i]) }
    $rest = New-Object System.Collections.Generic.List[string]
    for ($i = $section; $i -lt $lines.Count; $i++) { $rest.Add($lines[$i]) }
    $pattern = '^\s*' + [regex]::Escape($key) + '\s*='
    $found = $false
    for ($i = 0; $i -lt $root.Count; $i++) {
        if ($root[$i] -match $pattern) { $root[$i] = "$key=$value"; $found = $true }
    }
    if (-not $found) { $root.Add("$key=$value") }
    $all = @($root) + @($rest)
    [System.IO.File]::WriteAllLines($kritarc, [string[]]$all, (New-Object System.Text.UTF8Encoding($false)))
}

function Set-KritarcGroupKey([string]$group, [string]$key, [string]$value) {
    $lines = @()
    if (Test-Path -LiteralPath $kritarc) { $lines = @([System.IO.File]::ReadAllLines($kritarc)) }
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
    [System.IO.File]::WriteAllLines($kritarc, [string[]]$result, (New-Object System.Text.UTF8Encoding($false)))
}

function Install-Plugin {
    $script:pluginStarted = $true
    $script:stalePlugin = $false
    New-Item -ItemType Directory -Force $resource | Out-Null
    if (Test-Path -LiteralPath $pluginDir) {
        if (Test-Path -LiteralPath (Join-Path $pluginDir 'ui-check-run.txt')) {
            # A copy this tool left behind (the run was ended before its
            # cleanup) is removed, not kept as the user's.
            Remove-Item -Recurse -Force $pluginDir
            $script:stalePlugin = $true
            Log 'plugin_before=stale'
        } else {
            New-Item -ItemType Directory -Force (Split-Path -Parent $pluginDirBackup) | Out-Null
            Copy-Item -Recurse -Force $pluginDir $pluginDirBackup
            Remove-Item -Recurse -Force $pluginDir
            Log 'plugin_before=kept'
        }
    } else {
        Log 'plugin_before=absent'
    }
    $desktop = Join-Path $resource 'kritapykrita_waylandcheck.desktop'
    if (Test-Path -LiteralPath $desktop) {
        if ($script:stalePlugin) {
            Remove-Item -Force $desktop
        } else {
            New-Item -ItemType Directory -Force (Split-Path -Parent $pluginDesktopBackup) | Out-Null
            Copy-Item -Force $desktop $pluginDesktopBackup
            Log 'plugin_desktop_before=kept'
        }
    } else {
        Log 'plugin_desktop_before=absent'
    }
    Copy-Item -Recurse -Force $pluginSource $resource
    Copy-Item -Force $pluginDesktop (Join-Path $resource 'kritapykrita_waylandcheck.desktop')
    Set-Content -Path (Join-Path $pluginDir 'ui-check-run.txt') -Value $out
}

function Remove-Plugin {
    if (Test-Path -LiteralPath $pluginDir) { Remove-Item -Recurse -Force $pluginDir }
    $desktop = Join-Path $resource 'kritapykrita_waylandcheck.desktop'
    if (Test-Path -LiteralPath $desktop) { Remove-Item -Force $desktop }
    if (Test-Path -LiteralPath $pluginDirBackup) {
        Copy-Item -Recurse -Force $pluginDirBackup $resource
        Log 'plugin_restored=directory'
    }
    if (Test-Path -LiteralPath $pluginDesktopBackup) {
        Copy-Item -Force $pluginDesktopBackup (Join-Path $resource 'kritapykrita_waylandcheck.desktop')
        Log 'plugin_desktop_restored=true'
    }
    Log 'plugin_removed=true'
}

function Restore-Kritarc {
    if (-not $script:kritarcTouched) { return }
    if ($script:kritarcExisted) {
        Copy-Item -Force $kritarcBackup $kritarc
        Log 'kritarc_restored=true'
    } elseif (Test-Path -LiteralPath $kritarc) {
        Remove-Item -Force $kritarc
        Log 'kritarc_restored=removed'
    }
}

try {
    $version = ''
    try { $version = (Get-Item -LiteralPath $request.app).VersionInfo.FileVersion } catch { }
    Log ("app=" + $request.app)
    Log ("app_version=" + $version)
    Log ("cpu=" + (Get-CimInstance Win32_ComputerSystem).Model)
    Log ("os=" + [System.Environment]::OSVersion.VersionString)
    Log ("child_switch=" + $child)
    $script:kritarcExisted = Test-Path -LiteralPath $kritarc
    Log ("kritarc_existed=" + $script:kritarcExisted)
    if ($script:kritarcExisted) { Copy-Item -Force $kritarc $kritarcBackup }
    $script:kritarcTouched = $true
    Set-KritarcRootKey 'newCursorStyle' '0'
    Set-KritarcRootKey 'newOutlineStyle' '2'
    Set-KritarcGroupKey 'python' 'enable_waylandcheck' 'true'
    Install-Plugin

    Add-Type -Path (Join-Path $here 'ScreenInput.cs')
    Add-Type -Path (Join-Path $here 'PenInject.cs')
    Add-Type -Path (Join-Path $here 'WindowCapture.cs') -ReferencedAssemblies System.Drawing

    function Invoke-InputAction($entry, [IntPtr]$handle, [string]$out) {
        $action = [string]$entry.action
        if (-not $action) { return }
        $point = @($entry.point)
        $result = ''
        switch ($action) {
            'left_click' { $result = [ScreenInput]::Click([int]$point[0], [int]$point[1]) }
            'right_click' { $result = [ScreenInput]::RightClick([int]$point[0], [int]$point[1]) }
            'key' { $result = [ScreenInput]::Key([uint16]$entry.key) }
            'switch_app' { $result = [ScreenInput]::SwitchApplication() }
            'brush_slots' {
                foreach ($slot in @($entry.points)) {
                    $result += [ScreenInput]::Click([int]$slot[0], [int]$slot[1]) + ' '
                    Start-Sleep -Milliseconds 250
                }
            }
            'esc_pen' {
                $result = [ScreenInput]::Key(0x1B)
                Start-Sleep -Milliseconds 150
                $result += ' ' + [PenInject]::CheckStroke($handle, (Join-Path $out ('pen-' + $entry.state + '.csv')), $false)
            }
            'click_pen' {
                $result = [ScreenInput]::Click([int]$point[0], [int]$point[1])
                Start-Sleep -Milliseconds 150
                $result += ' ' + [PenInject]::CheckStroke($handle, (Join-Path $out ('pen-' + $entry.state + '.csv')), $false)
            }
        }
        Log ('input ' + $entry.state + '=' + $action + ' ' + $result)
    }

    Get-Process LibrePaint -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -like '*\pen-latency\*' } |
        Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Seconds 1

    $env:LIBREPAINT_UI_CHECK_OUT = $states
    $env:LIBREPAINT_UI_CHECK_CAPTURE = 'window'
    # The check does not maximize the window: the application maximizes again
    # while it loads the document, and a maximized client area reaches under
    # the taskbar, which makes WindowCapture refuse every image. The normal
    # size is placed inside the work area after the main window appears.
    if ($child -eq '1') {
        $env:LIBREPAINT_CANVAS_CHILD_WINDOW = '1'
    } elseif ($child -eq '0') {
        $env:LIBREPAINT_CANVAS_CHILD_WINDOW = '0'
    } else {
        Remove-Item Env:LIBREPAINT_CANVAS_CHILD_WINDOW -ErrorAction SilentlyContinue
    }
    if ($stepList) {
        $env:LIBREPAINT_UI_CHECK_STATES = $stepList
        Log ('states=' + $stepList)
    } else {
        Remove-Item Env:LIBREPAINT_UI_CHECK_STATES -ErrorAction SilentlyContinue
    }
    $app = Start-Process -FilePath $request.app -ArgumentList @('--nosplash', "`"$canvas`"") -PassThru `
        -RedirectStandardOutput (Join-Path $out 'app.log') -RedirectStandardError (Join-Path $out 'app.err')
    Log ("pid=" + $app.Id)

    $handle = [IntPtr]::Zero
    for ($i = 0; $i -lt 240; $i++) {
        $app.Refresh()
        if ($app.MainWindowHandle -ne [IntPtr]::Zero) { $handle = $app.MainWindowHandle; break }
        Start-Sleep -Milliseconds 500
    }
    if ($handle -eq [IntPtr]::Zero) { throw 'the application did not show a main window' }
    Log ("handle=0x{0:X}" -f $handle.ToInt64())
    # The application maximizes the window at start, and a maximized client
    # area can reach below the taskbar, which makes WindowCapture refuse every
    # image. Put the client area inside the work area before the first capture.
    Log ('placement=' + [WindowCapture]::PlaceInsideWorkArea($handle))

    $seen = 0
    $finished = $false
    $lastChange = Get-Date
    # The plugin holds every state for 12 seconds; the full sequence is longer
    # than five minutes.
    $deadline = (Get-Date).AddSeconds(900)
    while (-not $finished -and (Get-Date) -lt $deadline) {
        $lines = @(Get-Content -LiteralPath $states -ErrorAction SilentlyContinue)
        if ($lines.Count -ne $seen) { $lastChange = Get-Date }
        while ($seen -lt $lines.Count) {
            $entry = $lines[$seen] | ConvertFrom-Json
            $seen++
            $state = [string]$entry.state
            Log ('state ' + $state)
            if ($state -eq 'done') { $finished = $true; break }
            if ($state -eq 'tablet') {
                $stroke = [PenInject]::CheckStroke($handle, (Join-Path $out 'pen.csv'))
                Log ('pen=' + $stroke)
                continue
            }
            # The application maximizes the window while it loads the
            # document, which happens after the main window appears. Put the
            # client area back inside the work area whenever that changed.
            $placement = [WindowCapture]::EnsureInsideWorkArea($handle)
            if ($placement -ne 'inside') { Log ('placement ' + $state + '=' + $placement) }
            $image = Join-Path $out ($state + '.png')
            if ($state -like '*_setup') {
                # A setup state is the picture before the operation; the real
                # input goes to the window after the picture is taken, so the
                # result state can show what the operation did.
                $captureError = [WindowCapture]::Save($handle, $image)
                if ($captureError) { Log ('image ' + $state + '=failed: ' + $captureError) }
                else { Log ('image ' + $state + '=saved') }
                Invoke-InputAction $entry $handle $out
                continue
            }
            if ($entry.drag) {
                # A mouse drag at the operation's result state shows whether
                # the canvas still takes input. It uses the mouse, so it does
                # not start a second stroke type over the operation's stroke.
                [void][ScreenInput]::Activate($handle)
                $a = @($entry.drag[0])
                $b = @($entry.drag[1])
                $line = [ScreenInput]::Drag([int]$a[0], [int]$a[1], [int]$b[0], [int]$b[1])
                Log ('drag ' + $state + '=' + $line)
            }
            $captureError = [WindowCapture]::Save($handle, $image)
            if ($captureError) { Log ('image ' + $state + '=failed: ' + $captureError) }
            else { Log ('image ' + $state + '=saved') }
        }
        if ($finished) { break }
        $app.Refresh()
        if ($app.HasExited) { throw 'the application exited before the check finished' }
        if (((Get-Date) - $lastChange).TotalSeconds -gt 90) {
            # A state the application does not write after this long shows the
            # application stopped recording. Keep what can be measured: whether
            # its window answers and whether the picture changes at all.
            $quiet = [int]((Get-Date) - $lastChange).TotalSeconds
            Log ('stall after ' + $seen + ' states, quiet=' + $quiet + 's')
            Log ('stall responding=' + $app.Responding)
            $beforeImage = Join-Path $out 'stall-before.png'
            $afterImage = Join-Path $out 'stall-after.png'
            $firstError = [WindowCapture]::Save($handle, $beforeImage)
            Start-Sleep -Seconds 5
            $secondError = [WindowCapture]::Save($handle, $afterImage)
            if ($firstError -or $secondError) {
                Log ('stall images=failed: ' + $firstError + ' ' + $secondError)
            } else {
                $firstHash = (Get-FileHash -LiteralPath $beforeImage -Algorithm SHA256).Hash
                $secondHash = (Get-FileHash -LiteralPath $afterImage -Algorithm SHA256).Hash
                Log ('stall images_identical=' + ($firstHash -eq $secondHash))
            }
            throw ('stalled after ' + $seen + ' states')
        }
        Start-Sleep -Milliseconds 300
    }
    if (-not $finished) { throw 'the check did not finish within 900 seconds' }
    $script:verdict = 'done'
}
catch {
    $script:verdict = 'failed: ' + $_.Exception.Message
}
finally {
    if ($app) {
        try {
            $app.Refresh()
            if (-not $app.HasExited) {
                Stop-Process -Id $app.Id -Force
                [void]$app.WaitForExit(5000)
            }
        } catch { }
    }
    try { if ($script:pluginStarted) { Remove-Plugin } } catch { Log ('plugin_cleanup_failed: ' + $_.Exception.Message) }
    try { Restore-Kritarc } catch { Log ('kritarc_restore_failed: ' + $_.Exception.Message) }
    Remove-Item Env:LIBREPAINT_UI_CHECK_OUT -ErrorAction SilentlyContinue
    Remove-Item Env:LIBREPAINT_UI_CHECK_CAPTURE -ErrorAction SilentlyContinue
    Remove-Item Env:LIBREPAINT_UI_CHECK_STATES -ErrorAction SilentlyContinue
}
# The verdict is the last line, so a reader of status.txt sees the outcome
# after the cleanup records.
Log $script:verdict
