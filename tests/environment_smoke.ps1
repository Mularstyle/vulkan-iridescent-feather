param([string]$Source, [string]$OutputRoot)
$ErrorActionPreference = 'Stop'
$isolatedRoot = Join-Path $OutputRoot ([guid]::NewGuid().ToString('N'))
$isolatedScripts = Join-Path $isolatedRoot 'scripts'
New-Item -ItemType Directory -Force -Path $isolatedScripts | Out-Null
$isolatedScript = Join-Path $isolatedScripts 'Enter-DevEnvironment.ps1'
Copy-Item -LiteralPath $Source -Destination $isolatedScript
# Simulate a clone without the local Python environment; do not alter the machine PATH.
$env:PATH = (($env:PATH -split ';') | Where-Object { $_ -notmatch '\.venv[\\/]Scripts' }) -join ';'
& $isolatedScript | Out-Null
Get-Command cl, cmake, ninja, glslc -ErrorAction Stop | Out-Null
Write-Output 'Fresh environment without project FLIP: PASS'
