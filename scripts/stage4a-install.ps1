# Step 4a, part 1 (before reboot): stage T2SepTransport v0.4.1.0 on PCI 106B:1802, replacing T2SepProbe.
# The device is pinned by 3e, so the new driver only takes over at the next boot (EnableTransport = 0: passive). Run elevated.
param([string]$Log = "$PSScriptRoot\stage4a-install.log")
Start-Transcript -Path $Log -Force | Out-Null
pnputil /add-driver (Join-Path $PSScriptRoot '..\driver\T2SepTransport\bin\T2SepTransport\T2SepTransport.inf') /install
Stop-Transcript
