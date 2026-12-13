# Step 4f-0: verify-only match test (no state change). Interactive: touch with the enrolled finger, then other fingers. Run elevated.
param([string]$Log = "$PSScriptRoot\runmatch.log", [int]$Tries = 6, [int]$Flags = 1)
Start-Transcript -Path $Log -Force | Out-Null
"boot: " + (Get-CimInstance Win32_OperatingSystem).LastBootUpTime
'Tries 1-3: use the ENROLLED finger. Tries 4-6: use a DIFFERENT finger.'
& (Join-Path $PSScriptRoot 'T2TouchIdTool\T2TouchIdTool.exe') match $Tries $Flags; "exit code: $LASTEXITCODE"
Stop-Transcript
Read-Host 'Done. Press Enter to close'
