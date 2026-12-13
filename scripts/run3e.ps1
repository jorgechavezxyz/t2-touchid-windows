# Stage 3e, part 2 (after reboot): NOP + OOL registration + AKS GET_CAPABILITIES + ACM OOL + ONE transient ACM context create/delete. Run elevated.
# Registers OOL again for this boot, so the device is pinned until the next reboot afterwards.
param([string]$Log = "$PSScriptRoot\run3e.log")
Start-Transcript -Path $Log -Force | Out-Null
$id = (Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'PCI\VEN_106B&DEV_1802*').InstanceId
$dp = "HKLM:\SYSTEM\CurrentControlSet\Enum\$id\Device Parameters"
function Show { param($t) "== $t"; $k = "$dp\T2SepProbe"; if (Test-Path $k) { $v = Get-ItemProperty $k
  foreach ($n in 'Stage','Error','InboxStatus','OutboxStatus','NopResult','OolResult','OolPinned','AksReplyW0','AksReplyW1','AksReplyLen','AksOutHdrSize','AksOutVersion','AksDigestOk','AksStatus','AksCapsHigh','AksCapsLow','AksResult','AcmOolInCode','AcmOolOutCode','AcmCreateCode','AcmCreateLen','AcmCreateInfo','AcmContextNonZero','AcmPayload','AcmFlag','AcmDeleteCode','AcmDeleteLen','AcmDeleteInfo','AcmResult','InboxStatusAfter','OutboxStatusAfter') { if ($null -ne $v.$n) { "{0,-18} 0x{1:X8}" -f $n, [uint32]$v.$n } } } }
"driver: " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_DriverInfPath).Data + " version " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_DriverVersion).Data
Show 'boot state (expect passive 3a, counters reset?)'
$v = Get-ItemProperty "$dp\T2SepProbe" -ErrorAction SilentlyContinue
if ($v.OolPinned -eq 1) { 'Device already pinned this boot: reboot first.'; Stop-Transcript; exit 1 }
Set-ItemProperty $dp -Name EnableAcm -Value 1 -Type DWord
pnputil /restart-device "$id"
Start-Sleep 8
Show 'after NOP + OOL + AKS caps + ACM lifecycle'
Set-ItemProperty $dp -Name EnableAcm -Value 0 -Type DWord
"gate closed; ProblemCode: " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_ProblemCode).Data
Stop-Transcript

