# Builds Distalink.exe with MSVC against the vcpkg dependencies and the already
# built distalink_core, then assembles a runnable folder in dist\Distalink.
#
#   .\scripts\build-app.ps1 [-Config RelWithDebInfo|Release|Debug] [-Clean] [-NoStage] [-NoNvidia]
#
# -NoNvidia makes a build that can be redistributed: the NVIDIA SDKs are left
# out even when they are in third_party\nvidia, the build has its own folder
# (the everyday one is left as it is), dist\Distalink is assembled from an empty
# folder, and interface files kept out of the published sources (.gitignore)
# stay out of it.
#
# Keep this file ASCII-only (Windows PowerShell 5.1).
param(
    [ValidateSet('RelWithDebInfo', 'Release', 'Debug')]
    [string]$Config = 'RelWithDebInfo',
    [switch]$Clean,
    [switch]$NoStage,
    [switch]$NoNvidia
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'env.ps1')

$repo = $env:DISTALINK_REPO
$buildRoot = $env:DISTALINK_BUILD_ROOT

function Invoke-Native {
    param([string]$What, [scriptblock]$Command)
    & $Command
    if ($LASTEXITCODE -ne 0) { throw "$What failed with exit code $LASTEXITCODE" }
}

function ConvertTo-CMakePath([string]$Path) { return $Path -replace '\\', '/' }

$installed = Join-Path $buildRoot 'vcpkg_installed'
Write-Host '== Installing application dependencies (vcpkg, x64-windows-static-md)'
Invoke-Native 'vcpkg install' {
    & $env:DISTALINK_VCPKG install "--x-manifest-root=$repo" "--x-install-root=$installed" --triplet x64-windows-static-md
}

$coreDir = Join-Path $buildRoot "core_out\$Config"
if (-not (Test-Path (Join-Path $coreDir 'distalink_core.lib'))) {
    $coreDir = Join-Path $buildRoot 'core_out\RelWithDebInfo'
}
if (-not (Test-Path (Join-Path $coreDir 'distalink_core.lib'))) {
    throw 'distalink_core is not built yet. Run scripts\build-core.ps1 first.'
}

$buildName = $Config
if ($NoNvidia) { $buildName = "$Config-redist" }
$buildDir = Join-Path $buildRoot "app_build\$buildName"
$nvidiaSdks = 'ON'
if ($NoNvidia) { $nvidiaSdks = 'OFF' }
if ($Clean -and (Test-Path $buildDir)) { Remove-Item -Recurse -Force $buildDir }

Write-Host "== Configuring Distalink ($Config)"
Invoke-Native 'cmake configure' {
    & $env:DISTALINK_CMAKE -Wno-dev -S (Join-Path $repo 'app') -B $buildDir -G Ninja `
        "-DCMAKE_MAKE_PROGRAM=$(ConvertTo-CMakePath $env:DISTALINK_NINJA)" `
        "-DCMAKE_BUILD_TYPE=$Config" `
        "-DCMAKE_TOOLCHAIN_FILE=$(ConvertTo-CMakePath (Join-Path $env:VCPKG_ROOT 'scripts\buildsystems\vcpkg.cmake'))" `
        -DVCPKG_TARGET_TRIPLET=x64-windows-static-md `
        "-DVCPKG_INSTALLED_DIR=$(ConvertTo-CMakePath $installed)" `
        "-DVCPKG_MANIFEST_DIR=$(ConvertTo-CMakePath $repo)" `
        -DVCPKG_MANIFEST_INSTALL=OFF `
        "-DPSR_CORE_DIR=$(ConvertTo-CMakePath $coreDir)" `
        "-DPSR_USE_NVIDIA_SDKS=$nvidiaSdks"
}

Write-Host '== Building Distalink'
Invoke-Native 'cmake build' { & $env:DISTALINK_CMAKE --build $buildDir }

$exe = Join-Path $buildDir 'Distalink.exe'
if (-not (Test-Path $exe)) { throw "Build did not produce $exe" }

if (-not $NoStage) {
    $dist = Join-Path $repo 'dist\Distalink'
    # A build meant to be shared starts from an empty folder: nothing from an
    # everyday build (NVIDIA libraries, local files) can stay behind in it.
    if ($NoNvidia -and (Test-Path $dist)) { Remove-Item -Recurse -Force $dist }
    New-Item -ItemType Directory -Force $dist | Out-Null
    Copy-Item $exe $dist -Force
    Copy-Item (Join-Path $buildDir 'distalink_core.dll') $dist -Force
    $pdb = Join-Path $buildDir 'Distalink.pdb'
    if (Test-Path $pdb) { Copy-Item $pdb $dist -Force }
    # The NVIDIA module (built when the RTX Video SDK and / or the DLSS SDK were
    # found): distalink_nvidia.dll and NVIDIA's feature libraries in their own
    # folder, with the two licences that apply to them. What an earlier build
    # left (NVIDIA libraries were once next to the program) is removed first.
    Get-ChildItem $dist -Filter 'nvngx_*.dll' -ErrorAction SilentlyContinue | Remove-Item -Force
    $nvidiaDist = Join-Path $dist 'nvidia'
    if (Test-Path $nvidiaDist) { Remove-Item -Recurse -Force $nvidiaDist }
    $nvidiaBuild = Join-Path $buildDir 'nvidia'
    if (-not $NoNvidia -and (Test-Path (Join-Path $nvidiaBuild 'distalink_nvidia.dll'))) {
        New-Item -ItemType Directory -Force $nvidiaDist | Out-Null
        Get-ChildItem $nvidiaBuild -File | Where-Object { $_.Name -eq 'distalink_nvidia.dll' -or $_.Name -like 'nvngx_*.dll' } |
            ForEach-Object { Copy-Item $_.FullName $nvidiaDist -Force }
        Copy-Item (Join-Path $repo 'nvidia\LICENSE.txt') (Join-Path $nvidiaDist 'LICENSE.txt') -Force
        # NVIDIA's licence: the DLSS SDK's text covers every RTX SDK; the RTX Video
        # SDK alone only has it as a PDF.
        $nvidiaLicense = Join-Path $repo 'third_party\nvidia\DLSS\LICENSE.txt'
        $rtxLicense = Join-Path $repo 'third_party\nvidia\RTXVideoSDK\NVIDIA_RTX_Video_SDK_License.pdf'
        if (Test-Path $nvidiaLicense) {
            Copy-Item $nvidiaLicense (Join-Path $nvidiaDist 'NVIDIA-RTX-SDKs-LICENSE.txt') -Force
        } elseif (Test-Path $rtxLicense) {
            Copy-Item $rtxLicense (Join-Path $nvidiaDist 'NVIDIA-RTX-Video-SDK-License.pdf') -Force
        } else {
            throw "NVIDIA's licence text was not found next to the SDKs: the module cannot be assembled without it."
        }
    }

    # The Visual C++ runtime, next to the executable: the application then
    # starts on a PC where the redistributable was never installed.
    $redistRoot = Join-Path $env:DISTALINK_VS 'VC\Redist\MSVC'
    $redist = Get-ChildItem $redistRoot -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^\d' -and (Test-Path (Join-Path $_.FullName 'x64\Microsoft.VC143.CRT')) } |
        Sort-Object Name -Descending | Select-Object -First 1
    if ($redist) {
        $crt = Join-Path $redist.FullName 'x64\Microsoft.VC143.CRT'
        foreach ($name in @('msvcp140.dll', 'msvcp140_1.dll', 'msvcp140_2.dll', 'msvcp140_atomic_wait.dll',
                'msvcp140_codecvt_ids.dll', 'vcruntime140.dll', 'vcruntime140_1.dll', 'concrt140.dll')) {
            $file = Join-Path $crt $name
            if (Test-Path $file) { Copy-Item $file $dist -Force }
        }
    } else {
        Write-Host 'WARNING: Visual C++ runtime files not found; the application will need the redistributable to be installed.'
    }

    # Licence texts of everything the application contains.
    Copy-Item (Join-Path $repo 'LICENSE') (Join-Path $dist 'LICENSE.txt') -Force
    $licenses = Join-Path $dist 'licenses'
    if (Test-Path $licenses) { Remove-Item -Recurse -Force $licenses }
    New-Item -ItemType Directory -Force $licenses | Out-Null
    $shares = @((Join-Path $installed 'x64-windows-static-md\share'), (Join-Path $buildRoot 'core_installed\x64-mingw-static\share'))
    foreach ($share in $shares) {
        Get-ChildItem $share -Directory -ErrorAction SilentlyContinue | ForEach-Object {
            $copyright = Join-Path $_.FullName 'copyright'
            if (Test-Path $copyright) { Copy-Item $copyright (Join-Path $licenses ($_.Name + '.txt')) -Force }
        }
    }
    $chiaki = Join-Path $repo 'third_party\chiaki-ng'
    if (Test-Path (Join-Path $chiaki 'COPYING')) { Copy-Item (Join-Path $chiaki 'COPYING') (Join-Path $licenses 'chiaki-ng.txt') -Force }
    Get-ChildItem (Join-Path $chiaki 'third-party') -Directory -ErrorAction SilentlyContinue | ForEach-Object {
        $text = Get-ChildItem $_.FullName -File -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -match '^(LICENSE|LICENCE|COPYING)' } | Select-Object -First 1
        if ($text) { Copy-Item $text.FullName (Join-Path $licenses ('chiaki-ng-' + $_.Name + '.txt')) -Force }
    }
    $ui = Join-Path $repo 'ui'
    if (Test-Path (Join-Path $ui 'index.html')) {
        $excluded = @('*.d.ts')
        if ($NoNvidia -and (Test-Path (Join-Path $repo '.git'))) {
            # Only what the published sources hold: a file kept out of the
            # repository on purpose (.gitignore) never goes into a shared build.
            $ignored = & git -C $repo ls-files --others --ignored --exclude-standard -- ui
            if ($LASTEXITCODE -ne 0) { throw 'git could not list the files kept out of the repository' }
            foreach ($path in $ignored) {
                if ($path) { $excluded += (Join-Path $repo ($path -replace '/', '\')) }
            }
        }
        & robocopy $ui (Join-Path $dist 'ui') /MIR /NFL /NDL /NJH /NJS /NP /XF @excluded | Out-Null
        if ($LASTEXITCODE -ge 8) { throw "robocopy failed with exit code $LASTEXITCODE" }
    }
    Write-Host "== Distalink staged in $dist"
}
Write-Host "== Build output: $exe"
