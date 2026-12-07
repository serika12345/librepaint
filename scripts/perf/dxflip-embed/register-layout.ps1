# SPDX-License-Identifier: GPL-3.0-or-later
#
# Registers the scheduled task for the layout-only pass of the dxflip probe.
# Run once from an elevated shell, for example over ssh.

$ErrorActionPreference = 'Stop'
$script = 'C:\Users\masato\pen-latency\dxflip0\run-layout.ps1'
$action = New-ScheduledTaskAction -Execute 'powershell.exe' `
    -Argument "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$script`""
$principal = New-ScheduledTaskPrincipal -UserId $env:USERNAME -LogonType Interactive -RunLevel Highest
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
    -ExecutionTimeLimit (New-TimeSpan -Hours 1) -MultipleInstances IgnoreNew
Register-ScheduledTask -TaskName 'DxflipLayout' -Action $action -Principal $principal `
    -Settings $settings -Force | Out-Null
'registered DxflipLayout'
