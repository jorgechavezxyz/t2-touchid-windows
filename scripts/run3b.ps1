# Stage 3b: update the T2SepProbe driver, send ONE control NOP, read the reply, re-disable the gate. Run elevated.
param([string]$Log = "$PSScriptRoot\run3b.log")
Start-Transcript -Path $Log -Force | Out-Null
$pkg = Join-Path $PSScriptRoot '..\driver\T2SepProbe\bin\T2SepProbe\T2SepProbe.inf'
$id  = (Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'PCI\VEN_106B&DEV_1802*').InstanceId
$dp  = "HKLM:\SYSTEM\CurrentControlSet\Enum\$id\Device Parameters"
function Show { param($t) "== $t"; $k = "$dp\T2SepProbe"; if (Test-Path $k) { $v = Get-ItemProperty $k
  foreach ($n in 'Stage','Error','InboxStatus','OutboxStatus','NopSent','NopResult','NopReplyW0','NopReplyW1','NopReplyW2','NopReplyW3','NopSkipped','FirstSkippedW0','NopWaitMs','InboxStatusAfter','OutboxStatusAfter') { if ($null -ne $v.$n) { "{0,-18} 0x{1:X8}" -f $n, [uint32]$v.$n } } } }
"== update driver package (EnableNop defaults to 0)"
pnputil /add-driver "$pkg" /install
Start-Sleep 3
Show 'after update (passive)'
"EnableNop now: " + (Get-ItemProperty $dp).EnableNop
"== enabling NOP gate and restarting device"
Set-ItemProperty $dp -Name EnableNop -Value 1 -Type DWord
pnputil /restart-device "$id"
Start-Sleep 5
Show 'after NOP'
"== closing gate"
Set-ItemProperty $dp -Name EnableNop -Value 0 -Type DWord
"EnableNop now: " + (Get-ItemProperty $dp).EnableNop
"ProblemCode: " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_ProblemCode).Data
Stop-Transcript
