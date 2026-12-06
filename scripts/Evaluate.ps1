param(
    [string]$GpuName = 'NVIDIA GeForce RTX 3050 Laptop GPU',
    [ValidateRange(0, 100000)][int]$Warmup = 20,
    [ValidateRange(1, 100000)][int]$Frames = 200,
    [string]$Output = 'results',
    [ValidateSet('airy', 'multilayer')][string]$Model = 'airy',
    [ValidateSet('uniform', 'cmf', 'gauss', 'optimized')][string]$Grid = 'uniform',
    [ValidateSet('default', 'rockdove', 'starling', 'bronzewing')][string]$Species = 'default'
)
# One-command evaluation: Release build -> dense CPU reference -> validated GPU run -> timing run -> scripts/eval.py.
# -Model airy (single thin film, default) or multilayer; use a separate -Output per model, e.g. results\multilayer.
# -Grid uniform (midpoint, default), cmf, gauss or optimized (see src/core/spectral.hpp); the dense reference is the same.
# -Species rockdove|starling|bronzewing: FeatherLab-based material preset (sets the model, so -Model is ignored).
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
& (Join-Path $PSScriptRoot 'Build.ps1') -Configuration Release
& (Join-Path $PSScriptRoot 'Enter-DevEnvironment.ps1') | Out-Null
Push-Location -LiteralPath $projectRoot
# Native tools print third-party Vulkan loader notices on stderr; rely on exit codes instead of stderr.
$ErrorActionPreference = 'Continue'
try {
    $bin = Join-Path $projectRoot 'build\release'
    & "$bin\feather-reference.exe" --model $Model --species $Species --out "$Output\reference\dense.pfm"
    if ($LASTEXITCODE -ne 0) { throw 'Dense reference failed' }
    & "$bin\feather-viewer.exe" --benchmark "$Output\gpu_validation" --model $Model --grid $Grid --species $Species --warmup 2 --frames 5 --gpu-name $GpuName
    if ($LASTEXITCODE -ne 0) { throw 'Validated GPU run failed or reported validation errors' }
    & "$bin\feather-viewer.exe" --benchmark "$Output\gpu" --model $Model --grid $Grid --species $Species --no-validation --warmup $Warmup --frames $Frames --gpu-name $GpuName
    if ($LASTEXITCODE -ne 0) { throw 'GPU timing run failed' }
    & (Join-Path $projectRoot '.venv\Scripts\python.exe') (Join-Path $PSScriptRoot 'eval.py') `
        --reference "$Output\reference\dense.pfm" --gpu-dir "$Output\gpu" --out "$Output\eval"
    if ($LASTEXITCODE -ne 0) { throw 'Evaluation failed' }
} finally { Pop-Location }
