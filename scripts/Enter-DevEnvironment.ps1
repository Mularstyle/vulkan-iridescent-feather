# Run from PowerShell: & .\scripts\Enter-DevEnvironment.ps1
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$vsLocator = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vsLocator)) { throw 'Visual Studio Build Tools locator not found.' }
$vsInstall = & $vsLocator -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsInstall) { throw 'A complete MSVC C++ Build Tools installation was not found.' }
Import-Module (Join-Path $vsInstall 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
Enter-VsDevShell -VsInstallPath $vsInstall -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
foreach ($buildToolBin in @('Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin', 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja')) {
    $buildToolPath = Join-Path $vsInstall $buildToolBin
    if (Test-Path -LiteralPath $buildToolPath) { $env:PATH = $buildToolPath + ';' + $env:PATH }
}

$sdkRoot = $env:VULKAN_SDK
if (-not $sdkRoot) { $sdkRoot = [Environment]::GetEnvironmentVariable('VULKAN_SDK', 'Machine') }
if (-not $sdkRoot) { $sdkRoot = [Environment]::GetEnvironmentVariable('VULKAN_SDK', 'User') }
if (-not $sdkRoot -or -not (Test-Path -LiteralPath (Join-Path $sdkRoot 'Bin\glslc.exe'))) {
    throw 'Vulkan SDK with glslc was not found. Open a fresh terminal after SDK installation.'
}
$env:VULKAN_SDK = $sdkRoot
$env:PATH = (Join-Path $sdkRoot 'Bin') + ';' + $env:PATH
$venvScripts = Join-Path $projectRoot '.venv\Scripts'
if (Test-Path -LiteralPath $venvScripts) { $env:PATH = $venvScripts + ';' + $env:PATH }
Write-Output "MSVC x64 and Vulkan SDK ready: $sdkRoot"
Get-Command cl, cmake, ninja, glslc -ErrorAction Stop | Select-Object Name, Source
$optionalFlip = Get-Command flip -ErrorAction SilentlyContinue
if ($optionalFlip) { $optionalFlip | Select-Object Name, Source }
