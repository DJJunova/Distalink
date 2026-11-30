# Development helper: runs the freshly built Distalink.exe from the build folder
# with the interface taken from the repository and its data kept in a scratch
# folder, so a test never touches the real settings. Extra arguments go to the
# program (see the list at the top of app\src\main.cpp).
#
#   .\scripts\dev-run.ps1 [-Config RelWithDebInfo] [-Data <folder>] [-Wait] -- <program arguments>
#
# Keep this file ASCII-only (Windows PowerShell 5.1).
param(
    [ValidateSet('RelWithDebInfo', 'Release', 'Debug')]
    [string]$Config = 'RelWithDebInfo',
    [string]$Data = '',
    [switch]$Wait,
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$ProgramArgs
)

. (Join-Path $PSScriptRoot 'env.ps1') -NoMsvc

$exe = Join-Path $env:DISTALINK_BUILD_ROOT "app_build\$Config\Distalink.exe"
if (-not (Test-Path $exe)) {
    Write-Host 'Distalink.exe is not built yet: run scripts\build-app.ps1 first.'
    exit 1
}
if (-not $Data) { $Data = Join-Path $env:DISTALINK_BUILD_ROOT 'dev-data' }
New-Item -ItemType Directory -Force $Data | Out-Null

$env:DISTALINK_DATA_DIR = $Data
$env:DISTALINK_UI_DIR = Join-Path $env:DISTALINK_REPO 'ui'

$arguments = @()
if ($ProgramArgs) { $arguments = $ProgramArgs | Where-Object { $_ -ne '--' } }
if ($arguments.Count -gt 0) {
    $process = Start-Process -FilePath $exe -ArgumentList $arguments -PassThru
} else {
    $process = Start-Process -FilePath $exe -PassThru
}
if ($Wait) {
    $process.WaitForExit()
    Write-Host "exit=$($process.ExitCode)"
    $logDir = Join-Path $Data 'local\logs'
    $latest = Get-ChildItem $logDir -Filter '*.log' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 1
    if ($latest) { Get-Content $latest.FullName -Tail 60 }
}
