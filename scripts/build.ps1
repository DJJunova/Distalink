# Builds everything and assembles the application in dist\Distalink:
#
#   1. third-party sources          (scripts\fetch-deps.ps1, only what is missing)
#   2. distalink_core.dll            (scripts\build-core.ps1, GCC from MSYS2)
#   3. Distalink.exe + interface     (scripts\build-app.ps1, MSVC)
#
#   .\scripts\build.ps1 [-Config RelWithDebInfo|Release|Debug] [-Clean] [-NoNvidia] [-NoUpscalers]
#
# The technologies of NVIDIA, AMD and Intel are not in the sources: their public
# kits (DLSS, FSR, XeSS) are fetched, and each goes into its own module next to the
# program. -NoNvidia builds without any NVIDIA code (the DLSS SDK is not fetched
# and no NVIDIA SDK is used, even one already in third_party\nvidia), -NoUpscalers
# without FSR and XeSS; with both, the program is exactly what the sources hold
# (see scripts\build-app.ps1).
#
# Requirements: Visual Studio Build Tools 2022 (C++ workload, with its CMake and
# vcpkg components), MSYS2 with the UCRT64 GCC toolchain in C:\msys64, git and
# Python 3. The first run downloads and compiles the libraries (FFmpeg, SDL,
# OpenSSL...): count twenty to forty minutes. Later runs take a minute or two.
# Keep this file ASCII-only (Windows PowerShell 5.1).
param(
    [ValidateSet('RelWithDebInfo', 'Release', 'Debug')]
    [string]$Config = 'RelWithDebInfo',
    [switch]$Clean,
    [switch]$NoNvidia,
    [switch]$NoUpscalers
)

$ErrorActionPreference = 'Stop'
$scripts = $PSScriptRoot

function Invoke-Step {
    param([string]$Script, [string[]]$Arguments)
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $scripts $Script) @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Script failed with exit code $LASTEXITCODE" }
}

$common = @('-Config', $Config)
if ($Clean) { $common += '-Clean' }

$fetch = @()
$app = $common
if ($NoNvidia) {
    $fetch += '-NoDlss'
    $app += '-NoNvidia'
}
if ($NoUpscalers) {
    $fetch += '-NoUpscalers'
    $app += '-NoUpscalers'
}

Invoke-Step 'fetch-deps.ps1' $fetch
Invoke-Step 'build-core.ps1' $common
Invoke-Step 'build-app.ps1' $app

$dist = Join-Path (Split-Path -Parent $scripts) 'dist\Distalink'
Write-Host ''
Write-Host "Distalink is ready: $dist\Distalink.exe"
