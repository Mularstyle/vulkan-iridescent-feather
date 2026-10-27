param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
    [ValidateRange(0, 1000000)][int]$Frames = 0,
    [string]$GpuName = '',
    [switch]$ExerciseWindow,
    [switch]$NoValidation
)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
& (Join-Path $PSScriptRoot 'Enter-DevEnvironment.ps1') | Out-Null
$executable = Join-Path $projectRoot "build\$($Configuration.ToLowerInvariant())\feather-viewer.exe"
if (-not (Test-Path -LiteralPath $executable)) { throw 'Build this configuration first with scripts/Build.ps1.' }
$viewerArguments = @()
if ($Frames -gt 0) { $viewerArguments += @('--frames', "$Frames") }
if ($GpuName) { $viewerArguments += @('--gpu-name', $GpuName) }
if ($ExerciseWindow) { $viewerArguments += '--exercise-window' }
if ($NoValidation) { $viewerArguments += '--no-validation' }
& $executable @viewerArguments
if ($LASTEXITCODE -ne 0) { throw "Viewer failed with exit code $LASTEXITCODE" }
