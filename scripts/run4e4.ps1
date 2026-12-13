# Step 4e-4: save the enrolled fingerprint (user + master Catacombs, BioLockout) to C:\ProgramData\OpenBootCamp\TouchID.
# Must run in the SAME T2 session as step 4e-3 (no full power-off in between). Needs no driver gates. Run elevated.
param([string]$Log = "$PSScriptRoot\run4e4.log")
Start-Transcript -Path $Log -Force | Out-Null
"boot: " + (Get-CimInstance Win32_OperatingSystem).LastBootUpTime
'== T2TouchIdTool save'; & (Join-Path $PSScriptRoot 'T2TouchIdTool\T2TouchIdTool.exe') save; "exit code: $LASTEXITCODE"
'== state folder'; Get-ChildItem 'C:\ProgramData\OpenBootCamp\TouchID' | Select-Object Name, Length | Format-Table -AutoSize | Out-String
Stop-Transcript
