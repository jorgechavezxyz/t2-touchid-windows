# Step 4e-5b: activate (unlock -501) then the same probe. Was: step 4e-5, part 2 (after an ordinary restart, so the T2 stays warm): read-only AKS probe of keybag handles -501, 0, -4, -1
# (0x06 bag UUID, 0x19 device state "sls", 0x23 config length), then the BiometricKit status read. Run elevated.
param([string]$Log = "$PSScriptRoot\run4e5b.log")
Start-Transcript -Path $Log -Force | Out-Null
$id = (Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'PCI\VEN_106B&DEV_1802*').InstanceId
$dp = "HKLM:\SYSTEM\CurrentControlSet\Enum\$id\Device Parameters"
$ctl = Join-Path $PSScriptRoot 't2sepctl\t2sepctl.exe'
"boot: " + (Get-CimInstance Win32_OperatingSystem).LastBootUpTime
"driver: " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_DriverInfPath).Data + " version " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_DriverVersion).Data
$v = Get-ItemProperty "$dp\T2SepTransport" -ErrorAction SilentlyContinue
if ($v.Pinned -eq 1) { 'Device already pinned this boot: reboot first.'; Stop-Transcript; exit 1 }
Set-ItemProperty $dp -Name EnableTransport -Value 1 -Type DWord
Set-ItemProperty $dp -Name EnableProbe -Value 1 -Type DWord
Set-ItemProperty $dp -Name EnableActivate -Value 1 -Type DWord
foreach ($g in 'EnableProvision','EnableReload') { Set-ItemProperty $dp -Name $g -Value 0 -Type DWord }
pnputil /restart-device "$id"
Start-Sleep 8
$v = Get-ItemProperty "$dp\T2SepTransport"
"InitCode 0x{0:X8} HeaderVersion {1}" -f [uint32]$v.InitCode, $v.HeaderVersion
if ($v.InitCode -eq 0 -and $v.HeaderVersion -eq 2) {
  '== t2sepctl info'; & $ctl info
  '== t2sepctl activate'; & $ctl activate; "exit code: $LASTEXITCODE"
  '== t2sepctl probe'; & $ctl probe; "exit code: $LASTEXITCODE"
} else { 'Bring-up not as expected: probe NOT sent.' }
Set-ItemProperty $dp -Name EnableProbe -Value 0 -Type DWord
Set-ItemProperty $dp -Name EnableActivate -Value 0 -Type DWord
Set-ItemProperty $dp -Name EnableTransport -Value 0 -Type DWord
'gates closed (take effect next boot)'
'== BiometricKit status'; & (Join-Path $PSScriptRoot 'T2TouchIdTool\T2TouchIdTool.exe') status; "exit code: $LASTEXITCODE"
Stop-Transcript

