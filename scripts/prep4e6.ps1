# Step 4e-6 prep (before the full power-off): move the attempt-1 staged user archive aside (nothing is deleted),
# so a fresh save can stage its own files. Run elevated.
param([string]$Log = "$PSScriptRoot\prep4e6.log")
Start-Transcript -Path $Log -Force | Out-Null
$s = 'C:\ProgramData\OpenBootCamp\TouchID'; $a = Join-Path $s 'attempt1-20261212'
New-Item -ItemType Directory -Force $a | Out-Null
foreach ($f in 'user_000001f5.cat.dpapi.staged') { if (Test-Path (Join-Path $s $f)) { Move-Item (Join-Path $s $f) $a; "moved $f -> $a" } }
Add-Content (Join-Path $s 'provision-journal.txt') ((Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ') + ' ATTEMPT1-ARCHIVED staged user archive moved to attempt1-20261212 (master prepare status 6); next: cold restart, re-enroll, save')
Get-ChildItem $s -Recurse | Select-Object FullName, Length | Format-Table -AutoSize | Out-String -Width 200
Stop-Transcript
