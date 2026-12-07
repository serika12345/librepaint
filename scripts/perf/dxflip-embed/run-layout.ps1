# SPDX-License-Identifier: GPL-3.0-or-later
#
# Layout-only pass of the dxflip probe: moves and resizes the window in each
# mode and captures the whole window at native pixels. Run through the
# DxflipLayout scheduled task in the interactive session.

$ErrorActionPreference = 'Stop'
$root = 'C:\Users\masato\pen-latency\dxflip0'
$exe = 'C:\Users\masato\pen-latency\dxflip0\dxflip_embed.exe'
$out = 'C:\Users\masato\pen-latency\dxflip0\out'
$status = 'C:\Users\masato\pen-latency\dxflip0\status-layout.txt'

Set-Content -Path $status -Value 'starting'
function Log([string]$text) {
    Add-Content -Path $status -Value $text
}

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class DxflipLayoutNative {
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int command);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT rect);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr context);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }
}
"@
Add-Type -AssemblyName System.Drawing

try {
    [void][DxflipLayoutNative]::SetProcessDpiAwarenessContext([IntPtr]-4)
} catch {
    [void][DxflipLayoutNative]::SetProcessDPIAware()
}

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

function Save-Shot([string]$name, [IntPtr]$handle) {
    $rect = New-Object DxflipLayoutNative+RECT
    if (-not [DxflipLayoutNative]::GetWindowRect($handle, [ref]$rect)) { throw 'GetWindowRect failed' }
    $width = $rect.Right - $rect.Left
    $height = $rect.Bottom - $rect.Top
    if ($width -le 0 -or $height -le 0) { throw 'empty window rect' }
    $bitmap = New-Object System.Drawing.Bitmap $width, $height
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.CopyFromScreen($rect.Left, $rect.Top, 0, 0, $bitmap.Size)
    $graphics.Dispose()
    $path = Join-Path $out "shot-$name.png"
    $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bitmap.Dispose()
    Log "screenshot=$path width=$width height=$height"
}

function Run-Layout([string]$name, [string]$mode) {
    $log = Join-Path $out "$name-layout-app.csv"
    $app = Start-Process -FilePath $exe -ArgumentList @('--mode', $mode, '--log', $log,
        '--layout-check', '--seconds', '6') -PassThru -WindowStyle Normal
    $handle = Wait-MainWindow $app 30
    [void][DxflipLayoutNative]::ShowWindow($handle, 9)
    [void][DxflipLayoutNative]::SetForegroundWindow($handle)
    Start-Sleep -Milliseconds 2000
    Save-Shot "$name-layout-moved" $handle
    Start-Sleep -Milliseconds 1600
    Save-Shot "$name-layout-resized" $handle
    [void]$app.WaitForExit(30000)
    if (-not $app.HasExited) { Stop-Process -Id $app.Id -Force }
    Log "layout=$name exit=$($app.ExitCode)"
}

try {
    Run-Layout 'flip1' 'flip1'
    Run-Layout 'flip0' 'flip0'
    Run-Layout 'wgl' 'wgl'
    Set-Content -Path $status -Value 'done'
} catch {
    Log "failed: $($_.Exception.Message)"
    Set-Content -Path $status -Value "failed: $($_.Exception.Message)"
}
