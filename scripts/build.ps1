# Builds everything and assembles the application in dist\PSRemote:
#
#   1. third-party sources          (scripts\fetch-deps.ps1, only what is missing)
#   2. psremote_core.dll            (scripts\build-core.ps1, GCC from MSYS2)
#   3. PSRemote.exe + interface     (scripts\build-app.ps1, MSVC)
#
#   .\scripts\build.ps1 [-Config RelWithDebInfo|Release|Debug] [-Clean]
#
# Requirements: Visual Studio Build Tools 2022 (C++ workload, with its CMake and
# vcpkg components), MSYS2 with the UCRT64 GCC toolchain in C:\msys64, git and
# Python 3. The first run downloads and compiles the libraries (FFmpeg, SDL,
# OpenSSL...): count twenty to forty minutes. Later runs take a minute or two.
# Keep this file ASCII-only (Windows PowerShell 5.1).
param(
    [ValidateSet('RelWithDebInfo', 'Release', 'Debug')]
    [string]$Config = 'RelWithDebInfo',
    [switch]$Clean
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

Invoke-Step 'fetch-deps.ps1' @()
Invoke-Step 'build-core.ps1' $common
Invoke-Step 'build-app.ps1' $common

$dist = Join-Path (Split-Path -Parent $scripts) 'dist\PSRemote'
Write-Host ''
Write-Host "PSRemote is ready: $dist\PSRemote.exe"
