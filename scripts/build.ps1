# Builds everything and assembles the application in dist\Distalink:
#
#   1. third-party sources          (scripts\fetch-deps.ps1, only what is missing)
#   2. distalink_core.dll            (scripts\build-core.ps1, GCC from MSYS2)
#   3. Distalink.exe + interface     (scripts\build-app.ps1, MSVC)
#
#   .\scripts\build.ps1 [-Config RelWithDebInfo|Release|Debug] [-Clean] [-NoNvidia]
#
# -NoNvidia builds a version without any NVIDIA code, the only kind that can be
# redistributed: the DLSS SDK is not fetched and no NVIDIA SDK is used, even one
# already in third_party\nvidia (see scripts\build-app.ps1).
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
    [switch]$NoNvidia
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

Invoke-Step 'fetch-deps.ps1' $fetch
Invoke-Step 'build-core.ps1' $common
Invoke-Step 'build-app.ps1' $app

$dist = Join-Path (Split-Path -Parent $scripts) 'dist\Distalink'
Write-Host ''
Write-Host "Distalink is ready: $dist\Distalink.exe"
