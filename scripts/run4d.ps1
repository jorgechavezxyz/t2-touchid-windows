# Step 4d (after a reboot, or after a full power-off): bring up the transport, then load the saved keybag,
# read its UUID, compare with the one recorded at creation, and unload. No durable change. Run elevated.
param([string]$Tag = 'reboot', [string]$Log = "$PSScriptRoot\run4d-$Tag.log")
Start-Transcript -Path $Log -Force | Out-Null
$id = (Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'PCI\VEN_106B&DEV_1802*').InstanceId
$dp = "HKLM:\SYSTEM\CurrentControlSet\Enum\$id\Device Parameters"
$ctl = Join-Path $PSScriptRoot 't2sepctl\t2sepctl.exe'
function Show { param($t) "== $t"; $k = "$dp\T2SepTransport"; if (Test-Path $k) { $v = Get-ItemProperty $k
  foreach ($n in 'InboxStatus','OutboxStatus','NopCode','Pinned','CapsLow','HeaderVersion','InitCode','InboxStatusAfter','OutboxStatusAfter') { if ($null -ne $v.$n) { "{0,-18} 0x{1:X8}" -f $n, [uint32]$v.$n } } } }
"boot: " + (Get-CimInstance Win32_OperatingSystem).LastBootUpTime + "  tag: $Tag"
"driver: " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_DriverInfPath).Data + " version " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_DriverVersion).Data
Show 'boot state (expect passive)'
$v = Get-ItemProperty "$dp\T2SepTransport" -ErrorAction SilentlyContinue
if ($v.Pinned -eq 1) { 'Device already pinned this boot: reboot first.'; Stop-Transcript; exit 1 }
Set-ItemProperty $dp -Name EnableTransport -Value 1 -Type DWord
Set-ItemProperty $dp -Name EnableReload -Value 1 -Type DWord
Set-ItemProperty $dp -Name EnableProvision -Value 0 -Type DWord
pnputil /restart-device "$id"
Start-Sleep 8
Show 'after bring-up'
'== t2sepctl info'; & $ctl info
'== t2sepctl primary (before load)'; & $ctl primary
'== t2sepctl reload'; & $ctl reload; "exit code: $LASTEXITCODE"
'== t2sepctl primary (after unload)'; & $ctl primary
Set-ItemProperty $dp -Name EnableReload -Value 0 -Type DWord
Set-ItemProperty $dp -Name EnableTransport -Value 0 -Type DWord
"gates closed (take effect next boot); ProblemCode: " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_ProblemCode).Data
Stop-Transcript
