# Read-only Touch ID state check (no driver gates, no state change). Run elevated.
param([string]$Log = "$PSScriptRoot\runstatus.log")
Start-Transcript -Path $Log -Force | Out-Null
"boot: " + (Get-CimInstance Win32_OperatingSystem).LastBootUpTime
& (Join-Path $PSScriptRoot 'T2TouchIdTool\T2TouchIdTool.exe') status; "exit code: $LASTEXITCODE"
Stop-Transcript
