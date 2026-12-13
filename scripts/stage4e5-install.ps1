# Step 4e-5, part 1: stage T2SepTransport v0.5.2.0 (adds the EnableProbe gate, default 0). Takes over at the next boot. Run elevated.
param([string]$Log = "$PSScriptRoot\stage4e5-install.log")
Start-Transcript -Path $Log -Force | Out-Null
pnputil /add-driver (Join-Path $PSScriptRoot '..\driver\T2SepTransport\bin\T2SepTransport\T2SepTransport.inf') /install
Stop-Transcript
