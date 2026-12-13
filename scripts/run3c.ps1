# Stage 3c: update T2SepProbe, then NOP + register the two 16 KiB OOL DMA buffers with SEP (endpoint 7).
# IRREVERSIBLE until reboot: afterwards the device refuses stop/remove. Run elevated.
param([string]$Log = "$PSScriptRoot\run3c.log")
Start-Transcript -Path $Log -Force | Out-Null
$pkg = Join-Path $PSScriptRoot '..\driver\T2SepProbe\bin\T2SepProbe\T2SepProbe.inf'
$id  = (Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'PCI\VEN_106B&DEV_1802*').InstanceId
$dp  = "HKLM:\SYSTEM\CurrentControlSet\Enum\$id\Device Parameters"
function Show { param($t) "== $t"; $k = "$dp\T2SepProbe"; if (Test-Path $k) { $v = Get-ItemProperty $k
  foreach ($n in 'Stage','Error','InboxStatus','OutboxStatus','NopResult','NopReplyW1','OolInHigh','OolInLow','OolOutHigh','OolOutLow','OolInCode','OolInReplyW0','OolInReplyW1','OolOutCode','OolOutReplyW0','OolOutReplyW1','OolPinned','OolResult','InboxStatusAfter','OutboxStatusAfter') { if ($null -ne $v.$n) { "{0,-18} 0x{1:X8}" -f $n, [uint32]$v.$n } } } }
"== update driver package (gates default to 0)"
pnputil /add-driver "$pkg" /install
Start-Sleep 3
Show 'after update (passive)'
"== enabling OOL gate and restarting device"
Set-ItemProperty $dp -Name EnableOol -Value 1 -Type DWord
pnputil /restart-device "$id"
Start-Sleep 6
Show 'after OOL registration'
"== closing gate (a later restart is refused anyway while pinned)"
Set-ItemProperty $dp -Name EnableOol -Value 0 -Type DWord
"ProblemCode: " + (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_ProblemCode).Data
Stop-Transcript
