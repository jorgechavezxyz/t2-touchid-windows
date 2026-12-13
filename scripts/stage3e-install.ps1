# Stage 3e, part 1 (before reboot): stage the v0.3.5.0 package. The 1802 device is pinned by 3c,
# so the new driver only takes over at the next boot (gates all 0, so that boot is passive). Run elevated.
param([string]$Log = "$PSScriptRoot\stage3e-install.log")
Start-Transcript -Path $Log -Force | Out-Null
pnputil /add-driver (Join-Path $PSScriptRoot '..\driver\T2SepProbe\bin\T2SepProbe\T2SepProbe.inf') /install
Stop-Transcript

