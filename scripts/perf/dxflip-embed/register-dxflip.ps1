# SPDX-License-Identifier: GPL-3.0-or-later
#
# Registers the scheduled task that starts the dxflip probe in the logged-on
# user's interactive desktop session with the highest privileges. Run once
# from an elevated shell, for example over ssh.

$ErrorActionPreference = 'Stop'
$script = 'C:\Users\masato\pen-latency\dxflip0\run-dxflip.ps1'
$action = New-ScheduledTaskAction -Execute 'powershell.exe' `
    -Argument "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$script`""
$principal = New-ScheduledTaskPrincipal -UserId $env:USERNAME -LogonType Interactive -RunLevel Highest
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
    -ExecutionTimeLimit (New-TimeSpan -Hours 2) -MultipleInstances IgnoreNew
Register-ScheduledTask -TaskName 'DxflipProbe' -Action $action -Principal $principal `
    -Settings $settings -Force | Out-Null
'registered DxflipProbe'
