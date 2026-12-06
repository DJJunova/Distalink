# Tries the installer creer_installeur.bat has just prepared, without touching the
# copy of Distalink installed on this PC: the same script is compiled as a test
# installation (its own identity, no administrator rights, no firewall rule, no
# shortcut), installed in a folder of the build root with different choices of
# components, and removed again. What is checked each time: which folders of the
# technologies are there, and with which files.
#
#   .\scripts\test-installer.ps1 [-Keep]
#
# Needs the staging folder (<build root>\installer) of a creer_installeur.bat run
# and Inno Setup 6. Exit code 0: every check passed.
# Keep this file ASCII-only (Windows PowerShell 5.1).
param([switch]$Keep)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'env.ps1')

$stage = Join-Path $env:DISTALINK_BUILD_ROOT 'installer'
$work = Join-Path $env:DISTALINK_BUILD_ROOT 'installer-test'
if (-not (Test-Path (Join-Path $stage 'installer.iss'))) { throw "No prepared installer in $stage : run creer_installeur.bat first." }

$iscc = $null
foreach ($root in ${env:ProgramFiles(x86)}, $env:ProgramFiles) {
    $candidate = Join-Path $root 'Inno Setup 6\ISCC.exe'
    if ($root -and (Test-Path $candidate)) { $iscc = $candidate }
}
if (-not $iscc) { throw 'Inno Setup 6 was not found.' }

$version = Get-Content (Join-Path $stage 'version.iss')
$has = @{
    nvidia = [bool]($version -match '^#define WithNvidia')
    fsr = [bool]($version -match '^#define WithFsr')
    xess = [bool]($version -match '^#define WithXess')
}
$all = @('main') + @('nvidia', 'fsr', 'xess' | Where-Object { $has[$_] })

if (Test-Path $work) { Remove-Item -Recurse -Force $work }
New-Item -ItemType Directory -Force $work | Out-Null
Write-Host "== Compiling the test installation (components: $($all -join ', '))"
& $iscc /Q /DTestInstall "/O$work" /FDistalink_TestSetup (Join-Path $stage 'installer.iss')
if ($LASTEXITCODE -ne 0) { throw "Inno Setup failed with exit code $LASTEXITCODE" }
$setup = Join-Path $work 'Distalink_TestSetup.exe'

$failures = 0
function Check([string]$What, [bool]$Ok) {
    if ($Ok) { Write-Host "  ok    $What" } else { Write-Host "  FAIL  $What"; $script:failures++ }
}

function Install([string]$Dir, [string]$Components) {
    $arguments = @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/NOICONS', '/TASKS=', "/DIR=$Dir", "/LOG=$Dir.log")
    if ($Components) { $arguments += "/COMPONENTS=$Components" }
    $process = Start-Process -FilePath $setup -ArgumentList $arguments -Wait -PassThru
    if ($process.ExitCode -ne 0) { throw "The test installation ended with code $($process.ExitCode) (see $Dir.log)" }
}

# What a choice of components must leave in the folder.
function Expect([string]$Dir, [string[]]$Chosen) {
    Check 'the program is there' ((Test-Path (Join-Path $Dir 'Distalink.exe')) -and (Test-Path (Join-Path $Dir 'ui\index.html')) -and (Test-Path (Join-Path $Dir 'LICENSE.txt')))
    $nvidia = $Chosen -contains 'nvidia'
    Check "nvidia folder $(if ($nvidia) { 'installed' } else { 'absent' })" ((Test-Path (Join-Path $Dir 'nvidia\distalink_nvidia.dll')) -eq $nvidia -and (Test-Path (Join-Path $Dir 'nvidia')) -eq $nvidia)
    if ($nvidia) { Check 'NVIDIA licence next to it' ((Test-Path (Join-Path $Dir 'nvidia\LICENSE.txt')) -and @(Get-ChildItem (Join-Path $Dir 'nvidia') -Filter 'NVIDIA-*').Count -gt 0) }
    $fsr = $Chosen -contains 'fsr'
    $xess = $Chosen -contains 'xess'
    $module = $fsr -or $xess
    Check "upscalers module $(if ($module) { 'installed' } else { 'absent' })" ((Test-Path (Join-Path $Dir 'upscalers\distalink_upscalers.dll')) -eq $module -and (Test-Path (Join-Path $Dir 'upscalers')) -eq $module)
    Check "FSR $(if ($fsr) { 'installed' } else { 'absent' })" ((Test-Path (Join-Path $Dir 'upscalers\amd_fidelityfx_loader_dx12.dll')) -eq $fsr -and (Test-Path (Join-Path $Dir 'upscalers\amd_fidelityfx_upscaler_dx12.dll')) -eq $fsr -and (Test-Path (Join-Path $Dir 'upscalers\AMD-FSR-LICENSE.txt')) -eq $fsr)
    Check "XeSS $(if ($xess) { 'installed' } else { 'absent' })" ((Test-Path (Join-Path $Dir 'upscalers\libxess.dll')) -eq $xess -and (Test-Path (Join-Path $Dir 'upscalers\INTEL-XeSS-LICENSE.txt')) -eq $xess)
    Check 'no debugging symbols' (@(Get-ChildItem $Dir -Recurse -Filter '*.pdb').Count -eq 0)
}

function Uninstall([string]$Dir) {
    $uninstaller = Get-ChildItem $Dir -Filter 'unins*.exe' | Select-Object -First 1
    if (-not $uninstaller) { Check 'an uninstaller is there' $false; return }
    Start-Process -FilePath $uninstaller.FullName -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART' -Wait
    # (the uninstaller finishes from a copy of itself)
    for ($i = 0; $i -lt 50 -and (Test-Path $Dir); $i++) { Start-Sleep -Milliseconds 200 }
    Check 'uninstalling leaves nothing' (-not (Test-Path $Dir))
}

$dir = Join-Path $work 'a'
Write-Host '== A first installation with everything (no choice given, as a new user gets it)'
Install $dir ''
Expect $dir $all
Write-Host '== The same folder again with the program alone (technologies unticked)'
Install $dir 'main'
Expect $dir @('main')
if ($has.xess) {
    Write-Host '== Again with XeSS only'
    Install $dir 'main,xess'
    Expect $dir @('main', 'xess')
    Write-Host '== An update without any choice given (what Distalink starts itself): the choice is kept'
    Install $dir ''
    Expect $dir @('main', 'xess')
}
Write-Host '== Again with everything'
Install $dir ($all -join ',')
Expect $dir $all
Write-Host '== Removal'
Uninstall $dir

if (-not $Keep -and (Test-Path $work)) { Remove-Item -Recurse -Force $work }
if ($failures -gt 0) { Write-Host "== $failures check(s) FAILED"; exit 1 }
Write-Host '== Installer checks passed'
exit 0
