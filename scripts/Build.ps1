param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
    [switch]$Test
)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
& (Join-Path $PSScriptRoot 'Enter-DevEnvironment.ps1') | Out-Null
Push-Location -LiteralPath $projectRoot
try {
    $preset = $Configuration.ToLowerInvariant()
    cmake --preset $preset
    if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed' }
    cmake --build --preset $preset
    if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
    if ($Test) {
        ctest --preset $preset
        if ($LASTEXITCODE -ne 0) { throw 'Tests failed' }
    }
} finally { Pop-Location }
