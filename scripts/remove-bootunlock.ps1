# Undo install-bootunlock.ps1: remove the startup task and close the driver gates (effective next boot). Run elevated.
Unregister-ScheduledTask -TaskName 'OpenBootCamp TouchID Unlock' -TaskPath '\OpenBootCamp\' -Confirm:$false -ErrorAction SilentlyContinue
$id = (Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'PCI\VEN_106B&DEV_1802*').InstanceId
$dp = "HKLM:\SYSTEM\CurrentControlSet\Enum\$id\Device Parameters"
foreach ($g in 'EnableTransport','EnableActivate','EnableProvision','EnableReload','EnableProbe') { Set-ItemProperty $dp -Name $g -Value 0 -Type DWord }
'boot unlock removed; gates closed'
