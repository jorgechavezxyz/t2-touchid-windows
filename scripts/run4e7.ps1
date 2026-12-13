# Step 4e-7: BioLockout export-only probe + master prepare v1 probe. Run elevated.
param([string]$Log = "$PSScriptRoot\run4e7.log")
Start-Transcript -Path $Log -Force | Out-Null
"boot: " + (Get-CimInstance Win32_OperatingSystem).LastBootUpTime
& (Join-Path $PSScriptRoot 'T2TouchIdTool\T2TouchIdTool.exe') probe-master; "exit code: $LASTEXITCODE"
Stop-Transcript

