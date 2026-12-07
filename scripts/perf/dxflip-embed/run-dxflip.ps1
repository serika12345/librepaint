# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs the dxflip_embed probe in the interactive desktop session of the
# Surface and records PresentMon, the application's per-frame CSV, and one
# screenshot per mode. Start it through a scheduled task whose principal is
# the logged-on user (LogonType Interactive, RunLevel Highest); a process
# started directly from an ssh session cannot show a window on the desktop,
# and PresentMon needs the elevated token for ETW.
#
# Everything the script writes stays under C:\Users\masato\pen-latency\dxflip0.

$ErrorActionPreference = 'Stop'
$root = 'C:\Users\masato\pen-latency\dxflip0'
$exe = 'C:\Users\masato\pen-latency\dxflip0\dxflip_embed.exe'
$presentMon = 'C:\Users\masato\pen-latency\PresentMon.exe'
$out = 'C:\Users\masato\pen-latency\dxflip0\out'
$status = 'C:\Users\masato\pen-latency\dxflip0\status.txt'
$session = 'DxflipProbe'

New-Item -ItemType Directory -Force $out | Out-Null
Set-Content -Path $status -Value 'starting'

function Log([string]$text) {
    Add-Content -Path $status -Value $text
}

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class DxflipNative {
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int command);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT rect);
    [DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(uint flags);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }
}
"@
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms

function Wait-MainWindow($process, [int]$seconds) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $deadline) {
        $process.Refresh()
        if ($process.HasExited) { throw "process exited before showing a window: $($process.ExitCode)" }
        if ($process.MainWindowHandle -ne [IntPtr]::Zero) { return $process.MainWindowHandle }
        Start-Sleep -Milliseconds 200
    }
    throw 'no main window'
}

function Stop-PresentMonSession([string]$name) {
    & logman stop $name -ets 2>&1 | Out-Null
}

function Test-PresentMonSession([string]$name) {
    & logman query $name -ets 2>&1 | Out-Null
    return $LASTEXITCODE -eq 0
}

function Save-WindowShot([string]$name, [IntPtr]$handle) {
    $rect = New-Object DxflipNative+RECT
    $windowRect = [DxflipNative]::GetWindowRect($handle, [ref]$rect)
    if ($windowRect) {
        $left = $rect.Left
        $top = $rect.Top
        $width = $rect.Right - $rect.Left
        $height = $rect.Bottom - $rect.Top
        Log "screenshot_source=window handle=$handle"
    } else {
        $bounds = [System.Windows.Forms.SystemInformation]::VirtualScreen
        $left = $bounds.Left
        $top = $bounds.Top
        $width = $bounds.Width
        $height = $bounds.Height
        Log "screenshot_source=screen handle=$handle"
    }
    if ($width -le 0 -or $height -le 0) { throw 'empty screenshot area' }
    $bitmap = New-Object System.Drawing.Bitmap $width, $height
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.CopyFromScreen($left, $top, 0, 0, $bitmap.Size)
    $graphics.Dispose()
    $path = Join-Path $out "shot-$name.png"
    $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bitmap.Dispose()
    Log "screenshot=$path width=$width height=$height"
}

function Run-Measure([string]$name, [string[]]$arguments) {
    $log = Join-Path $out "$name-app.csv"
    $pmCsv = Join-Path $out "$name-presentmon.csv"
    $go = Join-Path $out "$name-go.txt"
    if (Test-Path -LiteralPath $go) { Remove-Item -LiteralPath $go }
    Log "run=$name start=$(Get-Date -Format o)"
    Stop-PresentMonSession $session
    Get-Process -Name 'PresentMon*' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 500

    $appArguments = $arguments + @('--log', $log, '--go-file', $go)
    $app = Start-Process -FilePath $exe -ArgumentList $appArguments -PassThru -WindowStyle Normal
    $handle = Wait-MainWindow $app 30
    [void][DxflipNative]::ShowWindow($handle, 9)
    [void][DxflipNative]::SetForegroundWindow($handle)
    Start-Sleep -Seconds 1

    $pmArgs = @('--process_id', [string]$app.Id, '--output_file', $pmCsv, '--qpc_time',
        '--no_console_stats', '--terminate_on_proc_exit', '--session_name', $session)
    $pm = Start-Process -FilePath $presentMon -ArgumentList $pmArgs -PassThru -WindowStyle Hidden `
        -RedirectStandardError (Join-Path $out "$name-presentmon.err") `
        -RedirectStandardOutput (Join-Path $out "$name-presentmon.out")
    $started = $false
    for ($i = 0; $i -lt 40; $i++) {
        if (Test-PresentMonSession $session) { $started = $true; break }
        if ($pm.HasExited) { break }
        Start-Sleep -Milliseconds 250
    }
    Log "presentmon_started=$started"
    if (-not $started) { throw "PresentMon session did not start for $name" }

    [void][DxflipNative]::SetForegroundWindow($handle)
    Start-Sleep -Milliseconds 300
    $foreground = [DxflipNative]::GetForegroundWindow()
    Log "foreground_at_go=$($foreground -eq $handle)"
    Set-Content -Path $go -Value 'go'

    [void]$app.WaitForExit(180000)
    if (-not $app.HasExited) { Stop-Process -Id $app.Id -Force; throw "application did not exit: $name" }
    Log "app_exit=$($app.ExitCode)"
    if (-not $pm.WaitForExit(15000)) { Stop-Process -Id $pm.Id -Force }
    Stop-PresentMonSession $session
    Log "run=$name end=$(Get-Date -Format o)"
}

function Run-Layout([string]$name, [string]$mode) {
    $log = Join-Path $out "$name-layout-app.csv"
    $go = Join-Path $out "$name-layout-go.txt"
    if (Test-Path -LiteralPath $go) { Remove-Item -LiteralPath $go }
    $app = Start-Process -FilePath $exe -ArgumentList @('--mode', $mode, '--log', $log,
        '--layout-check', '--seconds', '6') -PassThru -WindowStyle Normal
    $handle = Wait-MainWindow $app 30
    [void][DxflipNative]::ShowWindow($handle, 9)
    [void][DxflipNative]::SetForegroundWindow($handle)
    Start-Sleep -Milliseconds 2000
    Save-WindowShot "$name-layout-moved" $handle
    Start-Sleep -Milliseconds 1600
    Save-WindowShot "$name-layout-resized" $handle
    [void]$app.WaitForExit(30000)
    if (-not $app.HasExited) { Stop-Process -Id $app.Id -Force }
    Log "layout=$name exit=$($app.ExitCode)"
}

try {
    [void][DxflipNative]::SetThreadExecutionState([uint32]2147483651)
    Log "start=$(Get-Date -Format o)"

    Run-Measure 'flip1' @('--mode', 'flip1', '--register', 'auto', '--seconds', '60')
    Start-Sleep -Seconds 5
    Run-Measure 'flip0' @('--mode', 'flip0', '--register', 'auto', '--seconds', '60')
    Start-Sleep -Seconds 5
    Run-Measure 'wgl' @('--mode', 'wgl', '--seconds', '60')
    Start-Sleep -Seconds 5
    Run-Measure 'idle-flip1' @('--mode', 'flip1', '--register', 'auto', '--bursts', '10',
        '--burst-ms', '2000', '--idle-ms', '1000')
    Start-Sleep -Seconds 5
    Run-Measure 'idle-wgl' @('--mode', 'wgl', '--bursts', '10',
        '--burst-ms', '2000', '--idle-ms', '1000')
    Start-Sleep -Seconds 5
    Run-Layout 'flip1' 'flip1'
    Run-Layout 'flip0' 'flip0'
    Run-Layout 'wgl' 'wgl'

    Set-Content -Path $status -Value 'done'
} catch {
    Log "failed: $($_.Exception.Message)"
    Set-Content -Path $status -Value "failed: $($_.Exception.Message)"
} finally {
    [void][DxflipNative]::SetThreadExecutionState([uint32]2147483648)
    Get-Process -Name 'PresentMon*' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
}
