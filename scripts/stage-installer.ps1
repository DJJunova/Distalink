# Prepares what Inno Setup compiles, in the staging folder creer_installeur.bat
# made (a path without accents, with the application already copied in "app"):
#
#   installer.iss and the texts shown before installing, as UTF-8 with a byte order
#       mark (accents then arrive intact whatever editor saved the originals);
#   LICENCES_FR.txt / LICENSES_EN.txt, the licence page: the licences of the
#       technologies of NVIDIA, AMD and Intel this build contains (none: no page);
#   version.iss, which tells the script the version and which of those
#       technologies are there (each is a component of the installer).
#
# The texts name exactly what this build contains: @LIST@ (the technologies, each
# with its maker), @MAKERS@ and @MAKERS_OR@ (the makers) are filled in here, and a line
# that begins with [NVIDIA] is left out of an installer without NVIDIA's part.
#
#   .\scripts\stage-installer.ps1 -Stage <folder> -Version 1.2.3 -Version4 1.2.3.0
#
# Keep this file ASCII-only (Windows PowerShell 5.1).
param(
    [Parameter(Mandatory = $true)][string]$Stage,
    [Parameter(Mandatory = $true)][string]$Version,
    [Parameter(Mandatory = $true)][string]$Version4
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$source = Join-Path $repo 'installer'
$app = Join-Path $Stage 'app'
$bom = New-Object System.Text.UTF8Encoding $true
$utf8 = [Text.Encoding]::UTF8
$nl = "`r`n"

if (-not (Test-Path (Join-Path $app 'Distalink.exe'))) { throw "The application is not in $app" }

# What this build contains. FSR and XeSS both need the module that drives them.
$nvidia = Test-Path (Join-Path $app 'nvidia\distalink_nvidia.dll')
$module = Test-Path (Join-Path $app 'upscalers\distalink_upscalers.dll')
$fsr = $module -and (Test-Path (Join-Path $app 'upscalers\amd_fidelityfx_loader_dx12.dll'))
$xess = $module -and (Test-Path (Join-Path $app 'upscalers\libxess.dll'))
$any = $nvidia -or $fsr -or $xess
if ((Test-Path (Join-Path $app 'upscalers')) -and -not ($fsr -or $xess)) {
    throw 'The upscalers folder holds neither FSR nor XeSS: it must not be in the application.'
}
# (NVIDIA's part depends on which of its kits were there: the RTX Video SDK cannot be fetched)
$nvidiaNames = @()
if ($nvidia -and (Test-Path (Join-Path $app 'nvidia\nvngx_dlss.dll'))) { $nvidiaNames += 'DLSS' }
if ($nvidia -and (Test-Path (Join-Path $app 'nvidia\nvngx_vsr.dll'))) { $nvidiaNames += 'RTX Video Super Resolution' }
if ($nvidia -and (Test-Path (Join-Path $app 'nvidia\nvngx_truehdr.dll'))) { $nvidiaNames += 'RTX Video HDR' }
if ($nvidia -and $nvidiaNames.Count -eq 0) { throw 'The nvidia folder holds none of NVIDIA''s libraries: it must not be in the application.' }
# (what the NVIDIA component brings: the same, and Reflex, which the module has without any
# library of NVIDIA's; the licence texts go on naming only what is under NVIDIA's licence)
$nvidiaBrings = $nvidiaNames + @('Reflex')

function Read-Text([string]$File) {
    return [IO.File]::ReadAllText($File, $utf8).Replace("`r`n", "`n").Replace("`n", $nl)
}

# "a", "a et b", "a, b et c"
function Join-List([string[]]$Items, [string]$Last) {
    if ($Items.Count -le 1) { return ($Items -join '') }
    return (($Items[0..($Items.Count - 2)] -join ', ') + " $Last " + $Items[-1])
}

# The technologies this build contains, each with its maker, and the makers.
function Get-Names([string]$And, [string]$Or) {
    $groups = @()
    $makers = @()
    if ($nvidia) { $groups += ((Join-List $nvidiaNames $And) + ' (NVIDIA)'); $makers += 'NVIDIA' }
    if ($fsr) { $groups += 'FSR (AMD)'; $makers += 'AMD' }
    if ($xess) { $groups += 'XeSS (Intel)'; $makers += 'Intel' }
    return @{ List = (Join-List $groups $And); Makers = (Join-List $makers $And); MakersOr = (Join-List $makers $Or) }
}

function Set-Names([string]$Text, $Names) {
    return $Text.Replace('@LIST@', $Names.List).Replace('@MAKERS_OR@', $Names.MakersOr).Replace('@MAKERS@', $Names.Makers)
}

# The texts shown before installing hold one paragraph for an installer with these
# technologies and one for an installer without: only the one that is true stays.
function Select-Paragraph([string]$Text, [bool]$With) {
    $found = [regex]::Match($Text, '(?s)\[WITH\]\r\n(.*?)\[WITHOUT\]\r\n(.*?)\[END\]\r\n')
    if (-not $found.Success) { throw 'A text shown before installing has no [WITH] ... [WITHOUT] ... [END] paragraph.' }
    $kept = $found.Groups[2].Value
    if ($With) { $kept = $found.Groups[1].Value }
    return $Text.Substring(0, $found.Index) + $kept + $Text.Substring($found.Index + $found.Length)
}

$french = Get-Names 'et' 'ou'
$english = Get-Names 'and' 'or'

[IO.File]::WriteAllText((Join-Path $Stage 'installer.iss'), (Read-Text (Join-Path $source 'installer.iss')), $bom)
foreach ($pair in @(@('AVANT_INSTALLATION.txt', $french), @('BEFORE_INSTALLING.txt', $english))) {
    $text = Select-Paragraph (Read-Text (Join-Path $source $pair[0])) $any
    $line = ''
    if ($nvidia) { $line = '$1' }
    $text = [regex]::Replace($text, '(?m)^\[NVIDIA\] (.*\r\n)', $line)
    $text = Set-Names $text $pair[1]
    if ($text.Contains('@')) { throw "A name was not filled in $($pair[0])" }
    [IO.File]::WriteAllText((Join-Path $Stage $pair[0]), $text, $bom)
}

# The licence page: what Distalink says about each part, then its maker's own text.
if ($any) {
    $rule = '=' * 70
    $parts = @()
    if ($nvidia) {
        $parts += (Read-Text (Join-Path $app 'nvidia\LICENSE.txt')).TrimEnd()
        $text = Join-Path $app 'nvidia\NVIDIA-RTX-SDKs-LICENSE.txt'
        if (Test-Path $text) { $parts += (Read-Text $text).TrimEnd() }
    }
    if ($fsr -or $xess) { $parts += (Read-Text (Join-Path $app 'upscalers\LICENSE.txt')).TrimEnd() }
    if ($fsr) {
        # AMD's text goes on with the list of the SDK's source files and their own
        # licence: the page shows what applies to the libraries installed here, and
        # says where the whole text is.
        $text = Read-Text (Join-Path $app 'upscalers\AMD-FSR-LICENSE.txt')
        $rest = $text.IndexOf($nl + 'These source files')
        if ($rest -gt 0) { $text = $text.Substring(0, $rest).TrimEnd() + $nl + $nl + '(Complete text: upscalers\AMD-FSR-LICENSE.txt, installed with FSR.)' }
        $parts += 'AMD FSR' + $nl + $nl + $text.TrimEnd()
    }
    if ($xess) { $parts += (Read-Text (Join-Path $app 'upscalers\INTEL-XeSS-LICENSE.txt')).TrimEnd() }
    foreach ($entry in @(@('LICENCES_EN_TETE.txt', 'LICENCES_FR.txt', $french), @('LICENSES_HEADER.txt', 'LICENSES_EN.txt', $english))) {
        $page = Set-Names (Read-Text (Join-Path $source $entry[0])).TrimEnd() $entry[2]
        if ($page.Contains('@')) { throw "A name was not filled in $($entry[0])" }
        foreach ($part in $parts) { $page += $nl + $nl + $rule + $nl + $nl + $part }
        [IO.File]::WriteAllText((Join-Path $Stage $entry[1]), $page + $nl, $bom)
    }
}

$lines = @("#define MyAppVersion `"$Version`"", "#define MyAppVersion4 `"$Version4`"")
if ($any) { $lines += '#define WithTechnologies' }
if ($nvidia) {
    $lines += '#define WithNvidia'
    # (what the NVIDIA component is said to bring)
    $lines += "#define NvidiaList `"$($nvidiaBrings -join ', ')`""
}
if ($fsr) { $lines += '#define WithFsr' }
if ($xess) { $lines += '#define WithXess' }
# (the components the module that drives FSR and XeSS is installed with)
$drives = @()
if ($fsr) { $drives += 'fsr' }
if ($xess) { $drives += 'xess' }
if ($drives.Count -gt 0) { $lines += "#define UpscalerComponents `"$($drives -join ' ')`"" }
[IO.File]::WriteAllLines((Join-Path $Stage 'version.iss'), $lines, $bom)

$summary = 'none'
if ($any) { $summary = $english.List }
Write-Host "== Installer prepared in $Stage (technologies: $summary)"
