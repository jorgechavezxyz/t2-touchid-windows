# Step 4e-3 (after a FULL power-off): first fingerprint enrollment (pre-client, activation, Mesa preparation,
# enroll with on-screen prompts, double confirmation, release). NO Catacomb save. Run elevated, interactively.
param([string]$Log = "$PSScriptRoot\run4e3.log")
Start-Transcript -Path $Log -Force | Out-Null
$id = (Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'PCI\VEN_106B&DEV_1802*').InstanceId
$dp = "HKLM:\SYSTEM\CurrentControlSet\Enum\$id\Device Parameters"
$ctl = Join-Path $PSScriptRoot 't2sepctl\t2sepctl.exe'
function Show { param($t) "== $t"; $k = "$dp\T2SepTransport"; if (Test-Path $k) { $v = Get-ItemProperty $k
  foreach ($n in 'InboxStatus','OutboxStatus','NopCode','Pinned','CapsLow','HeaderVersion','AcmOolCode','ActivateArmed','InitCode','InboxStatusAfter','OutboxStatusAfter') { if ($null -ne $v.$n) { "{0,-18} 0x{1:X8}" -f $n, [uint32]$v.$n } } } }
"boot: " + (Get-CimInstance Win32_OperatingSystem).LastBootUpTime + ""
"driver: " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_DriverInfPath).Data + " version " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_DriverVersion).Data
Show 'boot state (expect passive)'
$v = Get-ItemProperty "$dp\T2SepTransport" -ErrorAction SilentlyContinue
if ($v.Pinned -eq 1) { 'Device already pinned this boot: reboot first.'; Stop-Transcript; exit 1 }
Set-ItemProperty $dp -Name EnableTransport -Value 1 -Type DWord
Set-ItemProperty $dp -Name EnableActivate -Value 1 -Type DWord
Set-ItemProperty $dp -Name EnableProvision -Value 0 -Type DWord
pnputil /restart-device "$id"
Start-Sleep 8
Show 'after bring-up'
$v = Get-ItemProperty "$dp\T2SepTransport"
if ($v.InitCode -ne 0 -or $v.HeaderVersion -ne 2 -or $v.ActivateArmed -ne 1) { 'Bring-up not as expected: activation NOT attempted.'; Set-ItemProperty $dp -Name EnableActivate -Value 0 -Type DWord; Set-ItemProperty $dp -Name EnableTransport -Value 0 -Type DWord; Stop-Transcript; exit 1 }
'== t2sepctl info'; & $ctl info
'== t2sepctl primary (before load)'; & $ctl primary
'== alias state before load'; & $ctl state -501
'== T2TouchIdTool enroll'; & (Join-Path $PSScriptRoot 'T2TouchIdTool\T2TouchIdTool.exe') enroll; "exit code: $LASTEXITCODE"
'== alias state after release'; & $ctl state -501
'== t2sepctl primary (after release)'; & $ctl primary
Set-ItemProperty $dp -Name EnableActivate -Value 0 -Type DWord
Set-ItemProperty $dp -Name EnableTransport -Value 0 -Type DWord
"gates closed (take effect next boot); ProblemCode: " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_ProblemCode).Data
Stop-Transcript


Read-Host 'Done. Press Enter to close this window'
