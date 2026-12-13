# Installs the stage 3a passive SEP probe on PCI 106B:1802 and prints what it recorded. Run elevated.
param([string]$Log = "$PSScriptRoot\install3a.log")
Start-Transcript -Path $Log -Force | Out-Null
"testsigning: " + ((bcdedit /enum '{current}' | Select-String testsigning) -replace '\s+', ' ')
$pkg = Join-Path $PSScriptRoot '..\driver\T2SepProbe\bin\T2SepProbe\T2SepProbe.inf'
$dev = Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'PCI\VEN_106B&DEV_1802*'
"before: " + (Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName DEVPKEY_Device_DriverInfPath).Data
pnputil /add-driver "$pkg" /install
Start-Sleep 3
$p = Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName DEVPKEY_Device_DriverInfPath, DEVPKEY_Device_Service, DEVPKEY_Device_ProblemCode
$p | Format-Table KeyName, Data -AutoSize | Out-String
$key = "HKLM:\SYSTEM\CurrentControlSet\Enum\$($dev.InstanceId)\Device Parameters\T2SepProbe"
if (Test-Path $key) {
  $v = Get-ItemProperty $key
  foreach ($n in 'Stage','Error','Bar4High','Bar4Low','Bar4Length','InboxStatus','OutboxStatus') { if ($null -ne $v.$n) { "{0,-13} 0x{1:X8}" -f $n, [uint32]$v.$n } }
} else { "no T2SepProbe results key (driver did not run PrepareHardware)" }
Stop-Transcript
