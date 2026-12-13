# Per-boot unlock: copy the signed tool to Program Files, keep driver gates EnableTransport=1 and EnableActivate=1
# (the driver brings the SEP transport up at boot and allows ONE activation per boot), and register a startup task
# that runs "T2TouchIdTool unlock" as SYSTEM. Undo with remove-bootunlock.ps1. Run elevated.
param([string]$Log = "$PSScriptRoot\install-bootunlock.log")
Start-Transcript -Path $Log -Force | Out-Null
$dst = Join-Path $env:ProgramFiles 'OpenBootCamp\TouchID'
New-Item -ItemType Directory -Force $dst | Out-Null
Copy-Item (Join-Path $PSScriptRoot 'T2TouchIdTool\T2TouchIdTool.exe') $dst -Force
"tool: " + (Get-AuthenticodeSignature (Join-Path $dst 'T2TouchIdTool.exe')).Status
$id = (Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'PCI\VEN_106B&DEV_1802*').InstanceId
$dp = "HKLM:\SYSTEM\CurrentControlSet\Enum\$id\Device Parameters"
Set-ItemProperty $dp -Name EnableTransport -Value 1 -Type DWord
Set-ItemProperty $dp -Name EnableActivate -Value 1 -Type DWord
foreach ($g in 'EnableProvision','EnableReload','EnableProbe') { Set-ItemProperty $dp -Name $g -Value 0 -Type DWord }
Get-ItemProperty $dp | Select-Object Enable* | Format-List | Out-String
$a = New-ScheduledTaskAction -Execute (Join-Path $dst 'T2TouchIdTool.exe') -Argument 'unlock'
$t1 = New-ScheduledTaskTrigger -AtStartup; $t1.Delay = 'PT20S'
$t2 = New-ScheduledTaskTrigger -AtLogOn                                  # backup: the driver allows one unlock per boot, a second run is refused harmlessly
$t = @($t1, $t2)
$p = New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
$s = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable -ExecutionTimeLimit (New-TimeSpan -Minutes 2) -RestartCount 2 -RestartInterval (New-TimeSpan -Minutes 1)
wevtutil sl Microsoft-Windows-TaskScheduler/Operational /e:true          # keep Task Scheduler history for diagnosis
Register-ScheduledTask -TaskName 'OpenBootCamp TouchID Unlock' -TaskPath '\OpenBootCamp\' -Action $a -Trigger $t -Principal $p -Settings $s -Force | Select-Object TaskName, State
Stop-Transcript
