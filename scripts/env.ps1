# Locates the build tools that ship with Visual Studio (MSVC, CMake, Ninja,
# vcpkg) and, unless -NoMsvc is given, loads the MSVC x64 environment into the
# current PowerShell session.
#
#   . .\scripts\env.ps1            # MSVC environment + tool paths
#   . .\scripts\env.ps1 -NoMsvc    # tool paths only (used for the GCC build)
#
# Keep this file ASCII-only: Windows PowerShell 5.1 reads BOM-less files as ANSI.
param([switch]$NoMsvc)

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) {
    throw 'vswhere.exe not found. Install Visual Studio Build Tools 2022 with the C++ workload.'
}
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    throw 'No Visual Studio installation with the MSVC x64 toolset was found.'
}
$env:DISTALINK_VS = $vsPath

$cmakeBin = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
$ninjaBin = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'
foreach ($p in @($cmakeBin, $ninjaBin)) {
    if (-not (Test-Path $p)) { throw "Missing Visual Studio component: $p" }
}
# Absolute paths, so PATH changes (MinGW) can never swap these tools.
$env:DISTALINK_CMAKE = Join-Path $cmakeBin 'cmake.exe'
$env:DISTALINK_NINJA = Join-Path $ninjaBin 'ninja.exe'

$env:VCPKG_ROOT = Join-Path $vsPath 'VC\vcpkg'
$env:DISTALINK_VCPKG = Join-Path $env:VCPKG_ROOT 'vcpkg.exe'
if (-not (Test-Path $env:DISTALINK_VCPKG)) {
    throw 'The vcpkg component of Visual Studio is missing.'
}

$msvcTools = Get-ChildItem (Join-Path $vsPath 'VC\Tools\MSVC') -Directory | Sort-Object Name -Descending | Select-Object -First 1
if (-not $msvcTools) { throw 'No MSVC toolset found.' }
$env:DISTALINK_LIBEXE = Join-Path $msvcTools.FullName 'bin\Hostx64\x64\lib.exe'

if (-not $NoMsvc -and -not $env:DISTALINK_MSVC_LOADED) {
    $vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
    if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found at $vcvars" }

    # Import the environment that vcvars64 sets up.
    $dump = cmd /c "`"$vcvars`" >nul 2>&1 && set"
    foreach ($line in $dump) {
        if ($line -match '^([^=]+)=(.*)$') {
            Set-Item -Path ("Env:" + $Matches[1]) -Value $Matches[2]
        }
    }
    $env:PATH = "$cmakeBin;$ninjaBin;$env:VCPKG_ROOT;$env:PATH"
    # English tool output keeps Ninja's dependency parsing reliable.
    $env:VSLANG = '1033'
    # When the English messages are not installed the compiler answers in the
    # system language; its "included file" lines must then at least always come
    # out in the same encoding, whichever shell started the build, or Ninja
    # stops recognising them and loses track of header dependencies.
    & chcp.com 65001 | Out-Null
    $env:DISTALINK_MSVC_LOADED = '1'
}

# Project layout. Sources stay in the repository; everything that gets built
# lives under an ASCII-only path because several third-party build systems
# (FFmpeg, OpenSSL) do not cope with accented characters in paths.
#
# That folder is deliberately outside AppData: programs installed as Store
# packages (the Claude desktop app is one) each get a private copy of AppData,
# so a build started from one of them would be invisible to a build started
# from the Explorer, and everything would be compiled twice.
# Set DISTALINK_BUILD_ROOT to put it elsewhere.
$env:DISTALINK_REPO = Split-Path -Parent $PSScriptRoot
if (-not $env:DISTALINK_BUILD_ROOT) {
    $env:DISTALINK_BUILD_ROOT = Join-Path $env:SystemDrive 'DistalinkBuild'
}
if (-not (Test-Path $env:DISTALINK_BUILD_ROOT)) {
    New-Item -ItemType Directory -Force $env:DISTALINK_BUILD_ROOT | Out-Null
}
# The compiled libraries vcpkg keeps for reuse go there too, for the same reason.
$vcpkgCache = Join-Path $env:DISTALINK_BUILD_ROOT 'vcpkg_cache'
if (-not (Test-Path $vcpkgCache)) { New-Item -ItemType Directory -Force $vcpkgCache | Out-Null }
$env:VCPKG_DEFAULT_BINARY_CACHE = $vcpkgCache
