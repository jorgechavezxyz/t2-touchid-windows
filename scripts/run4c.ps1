# Step 4c (after reboot): bring up the transport WITH provisioning armed (ACM OOL registered), confirm the
# Secure Enclave still reports no identity, then run the ONE-SHOT identity create. IRREVERSIBLE. Run elevated.
param([string]$Log = "$PSScriptRoot\run4c.log")
Start-Transcript -Path $Log -Force | Out-Null
$id = (Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'PCI\VEN_106B&DEV_1802*').InstanceId
$dp = "HKLM:\SYSTEM\CurrentControlSet\Enum\$id\Device Parameters"
$ctl = Join-Path $PSScriptRoot 't2sepctl\t2sepctl.exe'
function Show { param($t) "== $t"; $k = "$dp\T2SepTransport"; if (Test-Path $k) { $v = Get-ItemProperty $k
  foreach ($n in 'InboxStatus','OutboxStatus','NopCode','Pinned','OolInCode','OolOutCode','CapsCode','CapsSepStatus','CapsLow','HeaderVersion','AcmOolCode','ProvisionArmed','InitCode','InboxStatusAfter','OutboxStatusAfter') { if ($null -ne $v.$n) { "{0,-18} 0x{1:X8}" -f $n, [uint32]$v.$n } } } }
"driver: " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_DriverInfPath).Data + " version " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_DriverVersion).Data
Show 'boot state (expect passive)'
$v = Get-ItemProperty "$dp\T2SepTransport" -ErrorAction SilentlyContinue
if ($v.Pinned -eq 1) { 'Device already pinned this boot: reboot first.'; Stop-Transcript; exit 1 }
if (Test-Path 'C:\ProgramData\OpenBootCamp\TouchID\provision-journal.txt') { 'A create was already attempted (journal exists). Never re-run.'; Stop-Transcript; exit 1 }
Set-ItemProperty $dp -Name EnableTransport -Value 1 -Type DWord
Set-ItemProperty $dp -Name EnableProvision -Value 1 -Type DWord
pnputil /restart-device "$id"
Start-Sleep 8
Show 'after bring-up'
$v = Get-ItemProperty "$dp\T2SepTransport"
'== t2sepctl info'; & $ctl info
'== t2sepctl primary (read-only pre-check)'; & $ctl primary
if ($v.InitCode -ne 0 -or $v.HeaderVersion -ne 2 -or $v.ProvisionArmed -ne 1) {
  'Bring-up incomplete: NOT provisioning.'
} else {
  '== t2sepctl provision (ONE SHOT)'; & $ctl provision --i-accept-irreversible
  '== t2sepctl primary (after)'; & $ctl primary
}
Set-ItemProperty $dp -Name EnableProvision -Value 0 -Type DWord
Set-ItemProperty $dp -Name EnableTransport -Value 0 -Type DWord
"gates closed (take effect next boot); ProblemCode: " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_ProblemCode).Data
'== state folder'; Get-ChildItem 'C:\ProgramData\OpenBootCamp\TouchID' -ErrorAction SilentlyContinue | Select-Object Name, Length | Format-Table -AutoSize | Out-String
Stop-Transcript
