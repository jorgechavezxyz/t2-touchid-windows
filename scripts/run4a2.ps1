# Step 4a, part 2 (after reboot): enable the transport (NOP + AKS OOL + pin + caps), then READ-ONLY queries:
# info, get_capabilities, get_primary_identity (expect -3 = absent). Run elevated. Pins the device until reboot.
param([string]$Log = "$PSScriptRoot\run4a2.log")
Start-Transcript -Path $Log -Force | Out-Null
$id = (Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'PCI\VEN_106B&DEV_1802*').InstanceId
$dp = "HKLM:\SYSTEM\CurrentControlSet\Enum\$id\Device Parameters"
$ctl = Join-Path $PSScriptRoot 't2sepctl\t2sepctl.exe'
function Show { param($t) "== $t"; $k = "$dp\T2SepTransport"; if (Test-Path $k) { $v = Get-ItemProperty $k
  foreach ($n in 'InboxStatus','OutboxStatus','NopCode','Pinned','OolInCode','OolOutCode','CapsCode','CapsSepStatus','CapsLow','HeaderVersion','InitCode','InboxStatusAfter','OutboxStatusAfter') { if ($null -ne $v.$n) { "{0,-18} 0x{1:X8}" -f $n, [uint32]$v.$n } } } }
"driver: " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_DriverInfPath).Data + " version " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_DriverVersion).Data
Show 'boot state (expect passive)'
$v = Get-ItemProperty "$dp\T2SepTransport" -ErrorAction SilentlyContinue
if ($v.Pinned -eq 1) { 'Device already pinned this boot: reboot first.'; Stop-Transcript; exit 1 }
if (-not $v) { 'T2SepTransport is not the active driver: reboot after stage4a-install.ps1.'; Stop-Transcript; exit 1 }
Set-ItemProperty $dp -Name EnableTransport -Value 1 -Type DWord
pnputil /restart-device "$id"
Start-Sleep 8
Show 'after bring-up'
'== t2sepctl info';    & $ctl info
'== t2sepctl caps';    & $ctl caps
'== t2sepctl primary (v2)'; & $ctl primary
'== t2sepctl -v1 primary'; & $ctl -v1 primary
'== t2sepctl state -10'; & $ctl state -10
'== t2sepctl config -10'; & $ctl config -10
Set-ItemProperty $dp -Name EnableTransport -Value 0 -Type DWord
"gate closed (takes effect next boot); ProblemCode: " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_ProblemCode).Data
Stop-Transcript
