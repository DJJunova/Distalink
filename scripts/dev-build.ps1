# Development helper: rebuilds Distalink.exe in the existing build folder (no
# dependency check, no staging) and prints only the compiler's findings.
# Run scripts\build-app.ps1 once before using it.
#
#   .\scripts\dev-build.ps1 [-Config RelWithDebInfo]
#
# Keep this file ASCII-only (Windows PowerShell 5.1).
param(
    [ValidateSet('RelWithDebInfo', 'Release', 'Debug')]
    [string]$Config = 'RelWithDebInfo'
)

. (Join-Path $PSScriptRoot 'env.ps1')

$buildDir = Join-Path $env:DISTALINK_BUILD_ROOT "app_build\$Config"
$log = Join-Path $env:DISTALINK_BUILD_ROOT "app_build\$Config.log"
if (-not (Test-Path (Join-Path $buildDir 'build.ninja'))) {
    Write-Host 'No build folder yet: run scripts\build-app.ps1 first.'
    exit 1
}

# -k 0: keep going after an error, to see every problem in one run.
cmd /c "`"$env:DISTALINK_CMAKE`" --build `"$buildDir`" -- -k 0 > `"$log`" 2>&1"
$code = $LASTEXITCODE

Get-Content $log |
    Where-Object { $_ -match '(error|warning) (C|LNK|RC|D)\d+|fatal error|FAILED|LINK :' } |
    Select-Object -First 120
Write-Host "exit=$code (full log: $log)"
exit $code
