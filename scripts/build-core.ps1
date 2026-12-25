# Builds distalink_core.dll (the Remote Play protocol library behind a C ABI)
# with GCC from MSYS2 (UCRT64), then creates the MSVC import library for it.
#
#   .\scripts\build-core.ps1 [-Config RelWithDebInfo|Release|Debug] [-Clean] [-Check] [-Bench]
#
# -Check also builds and runs tests\receive_check.c: the checks of the receive
# path (large pictures, the socket's receive buffer). Nothing leaves the computer.
# -Bench also builds and runs tests\receive_bench.c: what receiving a stream
# costs, picture by picture, against a pretend console on 127.0.0.1.
#
# The MSVC environment is deliberately NOT loaded here, so nothing from the
# Windows SDK or MSVC can leak into the GCC build. Where the calling session has
# it loaded, it is set aside: CMake looks for libraries where LIB says, and a
# library linked with those of the Windows SDK is one Windows refuses to load.
# Keep this file ASCII-only (Windows PowerShell 5.1).
param(
    [ValidateSet('RelWithDebInfo', 'Release', 'Debug')]
    [string]$Config = 'RelWithDebInfo',
    [switch]$Clean,
    [switch]$Check,
    [switch]$Bench
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'env.ps1') -NoMsvc

$repo = $env:DISTALINK_REPO
$buildRoot = $env:DISTALINK_BUILD_ROOT

function Invoke-Native {
    param([string]$What, [scriptblock]$Command)
    & $Command
    if ($LASTEXITCODE -ne 0) { throw "$What failed with exit code $LASTEXITCODE" }
}

function ConvertTo-CMakePath([string]$Path) { return $Path -replace '\\', '/' }

# ---- toolchain -------------------------------------------------------------
$mingw = $env:DISTALINK_MINGW
if (-not $mingw) { $mingw = 'C:\msys64\ucrt64' }
$gcc = Join-Path $mingw 'bin\gcc.exe'
if (-not (Test-Path $gcc)) {
    throw "GCC not found at $gcc. Install MSYS2 (UCRT64 toolchain) or set DISTALINK_MINGW."
}
$pkgConfig = Join-Path $mingw 'bin\pkg-config.exe'
if (-not (Test-Path $pkgConfig)) { throw "pkg-config not found at $pkgConfig" }

# Resolve the Windows Python before MinGW (which ships its own) joins PATH.
$python = (Get-Command python.exe -All -ErrorAction SilentlyContinue |
    Where-Object { $_.Source -notmatch 'msys64|WindowsApps' } | Select-Object -First 1).Source

$savedPath = $env:PATH
$savedLibDir = $env:PKG_CONFIG_LIBDIR
$savedPkgPath = $env:PKG_CONFIG_PATH
$env:PATH = (Join-Path $mingw 'bin') + ';' + $env:PATH
$msvc = @{}
foreach ($name in 'LIB', 'LIBPATH', 'INCLUDE', 'EXTERNAL_INCLUDE') {
    $msvc[$name] = [Environment]::GetEnvironmentVariable($name)
    [Environment]::SetEnvironmentVariable($name, $null)
}

try {
    # ---- Python environment for the protobuf code generator ---------------
    $venv = Join-Path $buildRoot 'pyenv'
    $venvPython = Join-Path $venv 'Scripts\python.exe'
    if (-not (Test-Path $venvPython)) {
        if (-not $python) { throw 'A Windows Python 3 installation is required (python.exe).' }
        Write-Host '== Creating the Python environment for nanopb'
        Invoke-Native 'python -m venv' { & $python -m venv $venv }
        Invoke-Native 'pip install' { & $venvPython -m pip install --quiet --disable-pip-version-check protobuf grpcio-tools }
    }

    $tools = Join-Path $buildRoot 'tools'
    New-Item -ItemType Directory -Force $tools | Out-Null
    $protoc = Join-Path $tools 'protoc.bat'
    $shim = "@echo off`r`n`"$venvPython`" -m grpc_tools.protoc %*`r`n"
    [IO.File]::WriteAllText($protoc, $shim, [Text.Encoding]::ASCII)

    # ---- dependencies (vcpkg, MinGW static triplet) -------------------------
    # The overlay ports are mirrored to an ASCII-only path first.
    $overlays = Join-Path $buildRoot 'core_overlays'
    & robocopy (Join-Path $repo 'core\vcpkg-overlays') $overlays /MIR /NFL /NDL /NJH /NJS /NP | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "robocopy failed with exit code $LASTEXITCODE" }

    $installed = Join-Path $buildRoot 'core_installed'
    Write-Host '== Installing core dependencies (vcpkg, x64-mingw-static)'
    Invoke-Native 'vcpkg install' {
        & $env:DISTALINK_VCPKG install `
            "--x-manifest-root=$(Join-Path $repo 'core')" `
            "--x-install-root=$installed" `
            "--x-buildtrees-root=$(Join-Path $buildRoot 'core_bt')" `
            "--x-packages-root=$(Join-Path $buildRoot 'core_pk')" `
            "--overlay-ports=$overlays" `
            --triplet x64-mingw-static --host-triplet x64-mingw-static
    }

    # ---- configure + build -------------------------------------------------
    $buildDir = Join-Path $buildRoot "core_build\$Config"
    if ($Clean -and (Test-Path $buildDir)) { Remove-Item -Recurse -Force $buildDir }
    # (what an earlier configuration found in the Windows SDK would be kept)
    $cache = Join-Path $buildDir 'CMakeCache.txt'
    if ((Test-Path $cache) -and (Select-String -Path $cache -Pattern '=.*Windows Kits.*\.lib' -Quiet)) { Remove-Item -Force $cache }

    # Only the vcpkg-built libraries may be picked up through pkg-config:
    # MSYS2's own packages must stay invisible.
    $prefix = Join-Path $installed 'x64-mingw-static'
    $env:PKG_CONFIG_LIBDIR = (Join-Path $prefix 'lib\pkgconfig') + ';' + (Join-Path $prefix 'share\pkgconfig')
    $env:PKG_CONFIG_PATH = ''

    Write-Host "== Configuring distalink_core ($Config)"
    Invoke-Native 'cmake configure' {
        & $env:DISTALINK_CMAKE -Wno-dev -S (Join-Path $repo 'core') -B $buildDir -G Ninja `
            "-DCMAKE_MAKE_PROGRAM=$(ConvertTo-CMakePath $env:DISTALINK_NINJA)" `
            "-DCMAKE_BUILD_TYPE=$Config" `
            "-DCMAKE_C_COMPILER=$(ConvertTo-CMakePath $gcc)" `
            "-DCMAKE_CXX_COMPILER=$(ConvertTo-CMakePath (Join-Path $mingw 'bin\g++.exe'))" `
            "-DCMAKE_TOOLCHAIN_FILE=$(ConvertTo-CMakePath (Join-Path $env:VCPKG_ROOT 'scripts\buildsystems\vcpkg.cmake'))" `
            -DVCPKG_TARGET_TRIPLET=x64-mingw-static -DVCPKG_HOST_TRIPLET=x64-mingw-static `
            "-DVCPKG_INSTALLED_DIR=$(ConvertTo-CMakePath $installed)" `
            -DVCPKG_MANIFEST_INSTALL=OFF `
            -DPKG_CONFIG_USE_CMAKE_PREFIX_PATH=OFF `
            "-DPYTHON_EXECUTABLE=$(ConvertTo-CMakePath $venvPython)" `
            "-DPROTOC=$(ConvertTo-CMakePath $protoc)" `
            "-Dnanopb_PROTOC_PATH=$(ConvertTo-CMakePath $protoc)" `
            "-DPKG_CONFIG_EXECUTABLE=$(ConvertTo-CMakePath $pkgConfig)"
    }

    Write-Host '== Building distalink_core'
    Invoke-Native 'cmake build' { & $env:DISTALINK_CMAKE --build $buildDir --target distalink_core }

    # ---- MSVC import library ------------------------------------------------
    $dll = Join-Path $buildDir 'distalink_core.dll'
    $def = Join-Path $buildDir 'distalink_core.def'
    if (-not (Test-Path $dll)) { throw "Build did not produce $dll" }
    if (-not (Test-Path $def)) { throw "Build did not produce $def" }
    # Would Windows load it? Asked here, where the answer is an error of this script
    # rather than a window in front of whoever starts the application next.
    & $venvPython -c "import ctypes, sys; k = ctypes.WinDLL('kernel32'); k.SetErrorMode(1); k.LoadLibraryExW.restype = ctypes.c_void_p; sys.exit(0 if k.LoadLibraryExW(sys.argv[1], None, 0x1100) else 1)" $dll
    if ($LASTEXITCODE -ne 0) { throw "Windows cannot load $dll" }

    $out = Join-Path $buildRoot "core_out\$Config"
    New-Item -ItemType Directory -Force $out | Out-Null
    Copy-Item $dll $out -Force
    Invoke-Native 'lib /def' {
        & $env:DISTALINK_LIBEXE /nologo "/def:$def" /machine:x64 "/out:$(Join-Path $out 'distalink_core.lib')" | Out-Null
    }

    Write-Host "== distalink_core ready: $out"

    if ($Check) {
        Write-Host '== Checking the receive path'
        Invoke-Native 'cmake build (check)' { & $env:DISTALINK_CMAKE --build $buildDir --target psr_receive_check }
        Invoke-Native 'receive path check' { & (Join-Path $buildDir 'psr_receive_check.exe') }
    }

    if ($Bench) {
        Write-Host '== Measuring the receive path'
        Invoke-Native 'cmake build (bench)' { & $env:DISTALINK_CMAKE --build $buildDir --target psr_receive_bench }
        Invoke-Native 'receive path measure' { & (Join-Path $buildDir 'psr_receive_bench.exe') }
    }
}
finally {
    $env:PATH = $savedPath
    $env:PKG_CONFIG_LIBDIR = $savedLibDir
    $env:PKG_CONFIG_PATH = $savedPkgPath
    foreach ($name in $msvc.Keys) { [Environment]::SetEnvironmentVariable($name, $msvc[$name]) }
}
