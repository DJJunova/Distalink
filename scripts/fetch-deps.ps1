# Fetches the third-party sources that are not stored in this repository:
#
#   third_party\chiaki-ng     the Remote Play protocol library (AGPL-3.0), at the
#                             exact release Distalink was written against, with
#                             the patches from patches\chiaki-ng applied
#   third_party\nvidia\RTXVideoSDK   unpacked from the archive you downloaded
#                             yourself, when it is present (see LISEZMOI.txt there)
#   third_party\nvidia\DLSS   NVIDIA's public DLSS SDK, for the DLSS mode (not
#                             fetched with -NoDlss)
#   third_party\upscalers\fsr   AMD's public FSR SDK and
#   third_party\upscalers\xess  Intel's public XeSS SDK, for the upscalers module
#                             (not fetched with -NoUpscalers)
#
#   .\scripts\fetch-deps.ps1 [-Force] [-NoDlss] [-NoUpscalers]
#
# Needs git. Nothing is installed system-wide.
# Keep this file ASCII-only (Windows PowerShell 5.1).
param([switch]$Force, [switch]$NoDlss, [switch]$NoUpscalers)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$thirdParty = Join-Path $repo 'third_party'
New-Item -ItemType Directory -Force $thirdParty | Out-Null

$chiakiTag = 'v1.10.1'
$chiakiUrl = 'https://github.com/chiaki-ng/chiaki-ng'
$chiakiDir = Join-Path $thirdParty 'chiaki-ng'

function Invoke-Git {
    param([string[]]$Arguments)
    & git @Arguments
    if ($LASTEXITCODE -ne 0) { throw "git $($Arguments -join ' ') failed with exit code $LASTEXITCODE" }
}

if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
    throw 'git is required (https://git-scm.com/download/win).'
}

if ($Force -and (Test-Path $chiakiDir)) {
    Write-Host "== Removing $chiakiDir"
    Remove-Item -Recurse -Force $chiakiDir
}

if (-not (Test-Path (Join-Path $chiakiDir 'lib\CMakeLists.txt'))) {
    Write-Host "== Cloning chiaki-ng $chiakiTag"
    Invoke-Git @('clone', '--depth', '1', '--branch', $chiakiTag, '--recurse-submodules', '--shallow-submodules', $chiakiUrl, $chiakiDir)
} else {
    Write-Host "== chiaki-ng is already present ($chiakiDir)"
}

# The patches go on a fresh copy, and also on an existing one that does not have
# them yet (a patch added since that copy was fetched). git's own messages are
# hidden here: only its verdict matters.
function Test-GitQuiet {
    param([string]$Arguments)
    cmd /c "git $Arguments >nul 2>&1"
    return ($LASTEXITCODE -eq 0)
}

$patches = Get-ChildItem (Join-Path $repo 'patches\chiaki-ng') -Filter '*.patch' -ErrorAction SilentlyContinue | Sort-Object Name
foreach ($patch in $patches) {
    $apply = "-C `"$chiakiDir`" apply --whitespace=nowarn"
    if (Test-GitQuiet "$apply --check -R `"$($patch.FullName)`"") {
        continue # already applied
    }
    if (Test-GitQuiet "$apply --check `"$($patch.FullName)`"") {
        Write-Host "== Applying $($patch.Name)"
        Invoke-Git @('-C', $chiakiDir, 'apply', '--whitespace=nowarn', $patch.FullName)
    } else {
        throw "The patch $($patch.Name) does not apply to $chiakiDir and is not there already. Run scripts\fetch-deps.ps1 -Force to fetch these sources again."
    }
}

# The RTX Video SDK cannot be downloaded without an NVIDIA account: only unpack
# it when the user has put the archive in place.
$nvidiaDir = Join-Path $thirdParty 'nvidia'
$rtxDir = Join-Path $nvidiaDir 'RTXVideoSDK'
if (-not (Test-Path (Join-Path $rtxDir 'include\nvsdk_ngx.h'))) {
    $archive = Get-ChildItem $nvidiaDir -Filter '*.zip' -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match 'rtx.?video' } | Select-Object -First 1
    if ($archive) {
        Write-Host "== Unpacking $($archive.Name)"
        $staging = Join-Path $nvidiaDir '_unpack'
        if (Test-Path $staging) { Remove-Item -Recurse -Force $staging }
        Expand-Archive -Path $archive.FullName -DestinationPath $staging
        # The archive holds one top-level folder, whatever its name.
        $root = Get-ChildItem $staging -Recurse -Filter 'nvsdk_ngx.h' | Select-Object -First 1
        if (-not $root) { throw 'This archive does not look like the RTX Video SDK.' }
        $sdkRoot = Split-Path -Parent (Split-Path -Parent $root.FullName)
        if (Test-Path $rtxDir) { Remove-Item -Recurse -Force $rtxDir }
        Move-Item $sdkRoot $rtxDir
        Remove-Item -Recurse -Force $staging
    } else {
        Write-Host '== RTX Video SDK not found: RTX Video Super Resolution will go through the driver only.'
        Write-Host '   See third_party\nvidia\LISEZMOI.txt to add it.'
    }
} else {
    Write-Host "== RTX Video SDK is already present ($rtxDir)"
}

# The DLSS SDK is public (github.com/NVIDIA/DLSS, NVIDIA RTX SDKs License).
# Only what the application uses is fetched: headers, the NGX library, the DLSS
# feature library and the programming guide. Skipped with -NoDlss.
$dlssTag = 'v310.9.16'
$dlssUrl = 'https://github.com/NVIDIA/DLSS'
$dlssDir = Join-Path $nvidiaDir 'DLSS'
if ($NoDlss) {
    Write-Host '== DLSS SDK skipped (-NoDlss): the DLSS mode will not be built.'
} elseif (-not (Test-Path (Join-Path $dlssDir 'include\nvsdk_ngx_helpers.h'))) {
    Write-Host "== Fetching the DLSS SDK $dlssTag (about 130 MB)"
    New-Item -ItemType Directory -Force $nvidiaDir | Out-Null
    if (Test-Path $dlssDir) { Remove-Item -Recurse -Force $dlssDir }
    Invoke-Git @('clone', '--depth', '1', '--branch', $dlssTag, '--filter=blob:none', '--sparse', $dlssUrl, $dlssDir)
    Invoke-Git @('-C', $dlssDir, 'sparse-checkout', 'set', '--no-cone', 'include/*', 'lib/Windows_x86_64/x64/nvsdk_ngx_d.lib',
        'lib/Windows_x86_64/x64/nvsdk_ngx_d_dbg.lib', 'lib/Windows_x86_64/rel/nvngx_dlss.dll', 'doc/DLSS_Programming_Guide_Release.pdf',
        'LICENSE.txt', 'README.md')
    # The library that ends up next to the application must really be NVIDIA's.
    $dll = Join-Path $dlssDir 'lib\Windows_x86_64\rel\nvngx_dlss.dll'
    $signature = Get-AuthenticodeSignature $dll
    if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'NVIDIA') {
        Remove-Item -Recurse -Force $dlssDir
        throw 'nvngx_dlss.dll is not signed by NVIDIA: the DLSS SDK was removed.'
    }
} else {
    Write-Host "== DLSS SDK is already present ($dlssDir)"
}

# AMD's FSR SDK and Intel's XeSS SDK are public too. Only what the upscalers
# module uses is fetched: the headers of each interface and the libraries their
# makers built and signed (the Radeon driver only gives FSR 4 to an application
# that carries AMD's own signed libraries). Skipped with -NoUpscalers.
$upscalersDir = Join-Path $thirdParty 'upscalers'
function Test-Signed {
    param([string]$File, [string]$Signer)
    $signature = Get-AuthenticodeSignature $File
    return ($signature.Status -eq 'Valid' -and $signature.SignerCertificate.Subject -match $Signer)
}

$fsrTag = 'v2.4.0'
$fsrUrl = 'https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK'
$fsrDir = Join-Path $upscalersDir 'fsr'
$fsrBin = Join-Path $fsrDir 'Kits\FidelityFX\signedbin'
if ($NoUpscalers) {
    Write-Host '== FSR and XeSS SDKs skipped (-NoUpscalers): the upscalers module will not be built.'
} elseif (-not (Test-Path (Join-Path $fsrDir 'Kits\FidelityFX\upscalers\include\ffx_upscale.h'))) {
    Write-Host "== Fetching the AMD FSR SDK $fsrTag (about 60 MB)"
    New-Item -ItemType Directory -Force $upscalersDir | Out-Null
    if (Test-Path $fsrDir) { Remove-Item -Recurse -Force $fsrDir }
    Invoke-Git @('clone', '--depth', '1', '--branch', $fsrTag, '--filter=blob:none', '--sparse', $fsrUrl, $fsrDir)
    # (a leading slash: that file of the repository's root only, not every file of that name)
    Invoke-Git @('-C', $fsrDir, 'sparse-checkout', 'set', '--no-cone', '/Kits/FidelityFX/api/include/*', '/Kits/FidelityFX/upscalers/include/*',
        '/Kits/FidelityFX/signedbin/amd_fidelityfx_loader_dx12.dll', '/Kits/FidelityFX/signedbin/amd_fidelityfx_loader_dx12.lib',
        '/Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_dx12.dll', '/docs/license.md')
    foreach ($name in 'amd_fidelityfx_loader_dx12.dll', 'amd_fidelityfx_upscaler_dx12.dll') {
        if (-not (Test-Signed (Join-Path $fsrBin $name) 'Advanced Micro Devices')) {
            Remove-Item -Recurse -Force $fsrDir
            throw "$name is not signed by AMD: the FSR SDK was removed."
        }
    }
} else {
    Write-Host "== FSR SDK is already present ($fsrDir)"
}

$xessTag = 'v3.0.2'
$xessUrl = 'https://github.com/intel/xess'
$xessDir = Join-Path $upscalersDir 'xess'
if ($NoUpscalers) {
    # (said above)
} elseif (-not (Test-Path (Join-Path $xessDir 'inc\xess\xess_d3d12.h'))) {
    Write-Host "== Fetching the Intel XeSS SDK $xessTag (about 80 MB)"
    New-Item -ItemType Directory -Force $upscalersDir | Out-Null
    if (Test-Path $xessDir) { Remove-Item -Recurse -Force $xessDir }
    Invoke-Git @('clone', '--depth', '1', '--branch', $xessTag, '--filter=blob:none', '--sparse', $xessUrl, $xessDir)
    Invoke-Git @('-C', $xessDir, 'sparse-checkout', 'set', '--no-cone', '/inc/xess/*', '/lib/libxess.lib', '/bin/libxess.dll', '/LICENSE.txt',
        '/third-party-programs.txt')
    if (-not (Test-Signed (Join-Path $xessDir 'bin\libxess.dll') 'Intel')) {
        Remove-Item -Recurse -Force $xessDir
        throw 'libxess.dll is not signed by Intel: the XeSS SDK was removed.'
    }
} else {
    Write-Host "== XeSS SDK is already present ($xessDir)"
}

Write-Host '== Dependencies ready'
