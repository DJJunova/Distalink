@echo off
setlocal EnableExtensions EnableDelayedExpansion
set "PSR_CHECK="
set "PSR_NO_PAUSE="
set "PSR_NO_TECH="
for %%A in (%*) do (
    if /I "%%~A"=="--check" set "PSR_CHECK=1"
    if /I "%%~A"=="--sans-pause" set "PSR_NO_PAUSE=1"
    if /I "%%~A"=="--sans-technos" set "PSR_NO_TECH=1"
    if /I "%%~A"=="--sans-nvidia" set "PSR_NO_TECH=1"
)
if defined PSR_CHECK set "PSR_NO_PAUSE=1"
REM Relance sous cmd /k si double-clic (evite la fermeture instantanee en cas d'erreur)
if not defined PSR_NO_PAUSE if not defined _PSR_BUILD_NESTED (
    set "_PSR_BUILD_NESTED=1"
    cd /d "%~dp0"
    cmd.exe /k ""%~f0" %*"
    exit /b
)
cd /d "%~dp0"
chcp 65001 >nul
REM Script pour creer l'installeur de Distalink : un seul fichier, avec le programme
REM et, en composants facultatifs, les technologies de NVIDIA (DLSS, RTX Video),
REM d'AMD (FSR) et d'Intel (XeSS) dont les kits sont dans third_party. Ces
REM technologies ne font pas partie du code source : chacune reste sous la licence
REM de son editeur, dans son propre dossier a cote du programme.
REM Etape 1: Compile l'application (coeur protocole avec GCC, programme avec MSVC)
REM Etape 2: Cree l'installeur avec Inno Setup
REM
REM Options:
REM   --check         verifie les outils et les fichiers, sans rien compiler ni copier
REM   --sans-pause    n'attend aucune touche et n'ouvre pas de dossier (automatisation)
REM   --sans-technos  le programme seul, tel que le donne le code source : ni NVIDIA,
REM                   ni FSR, ni XeSS, meme quand leurs kits sont la
REM                   (--sans-nvidia, l'ancien nom de cette option, fait de meme)

echo ======================================================================
echo   CREATION DE L'INSTALLEUR DISTALINK
echo ======================================================================
echo.
echo Dossier de travail: %CD%
echo.

REM ======================================================================
REM INNO SETUP
REM ======================================================================
set "ISCC_PATH="

REM Chercher Inno Setup dans les emplacements standards
if exist "%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe" (
    set "ISCC_PATH=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
)
if exist "%ProgramFiles%\Inno Setup 6\ISCC.exe" (
    set "ISCC_PATH=%ProgramFiles%\Inno Setup 6\ISCC.exe"
)

if "%ISCC_PATH%"=="" (
    echo ======================================================================
    echo   INNO SETUP NON TROUVE
    echo ======================================================================
    echo.
    echo Inno Setup 6 n'est pas installe sur votre ordinateur.
    echo.
    echo Pour l'installer:
    echo   1. Allez sur: https://jrsoftware.org/isdl.php
    echo   2. Telechargez "Inno Setup 6"
    echo   3. Installez-le avec les options par defaut
    echo   4. Relancez ce script
    echo.
    if defined PSR_NO_PAUSE exit /b 1
    echo Appuyez sur une touche pour ouvrir la page de telechargement...
    pause >nul
    start https://jrsoftware.org/isdl.php
    exit /b 1
)

echo [OK] Inno Setup trouve: %ISCC_PATH%

REM ======================================================================
REM OUTILS DE COMPILATION
REM ======================================================================
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo ======================================================================
    echo   ERREUR: Visual Studio Build Tools 2022 introuvable
    echo ======================================================================
    echo.
    echo Installez "Build Tools pour Visual Studio 2022" avec la charge
    echo "Developpement Desktop en C++" : https://visualstudio.microsoft.com/fr/downloads/
    echo.
    call :pause_if
    exit /b 1
)
set "VS_PATH="
for /f "usebackq delims=" %%V in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS_PATH=%%V"
if not defined VS_PATH (
    echo ======================================================================
    echo   ERREUR: aucun compilateur MSVC x64 dans Visual Studio
    echo ======================================================================
    echo.
    echo Ajoutez la charge "Developpement Desktop en C++" avec Visual Studio Installer.
    echo.
    call :pause_if
    exit /b 1
)
echo [OK] Visual Studio trouve: %VS_PATH%

set "MINGW_DIR=%DISTALINK_MINGW%"
if not defined MINGW_DIR set "MINGW_DIR=C:\msys64\ucrt64"
if not exist "%MINGW_DIR%\bin\gcc.exe" (
    echo ======================================================================
    echo   ERREUR: GCC introuvable dans %MINGW_DIR%
    echo ======================================================================
    echo.
    echo Le coeur protocole se compile avec GCC. Installez MSYS2 dans C:\msys64
    echo depuis https://www.msys2.org puis, dans le terminal "MSYS2 UCRT64":
    echo   pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-pkgconf
    echo.
    call :pause_if
    exit /b 1
)
echo [OK] GCC trouve: %MINGW_DIR%\bin\gcc.exe

where git >nul 2>nul
if errorlevel 1 (
    echo ======================================================================
    echo   ERREUR: git introuvable dans le PATH
    echo ======================================================================
    echo.
    echo Installez Git pour Windows : https://git-scm.com/download/win
    echo.
    call :pause_if
    exit /b 1
)
echo [OK] git trouve

REM ======================================================================
REM SOURCES ET DOSSIERS
REM ======================================================================
for %%F in (app\CMakeLists.txt core\CMakeLists.txt scripts\build.ps1 scripts\build-core.ps1 scripts\build-app.ps1 scripts\fetch-deps.ps1 scripts\stage-installer.ps1 installer\installer.iss installer\AVANT_INSTALLATION.txt installer\BEFORE_INSTALLING.txt installer\LICENCES_EN_TETE.txt installer\LICENSES_HEADER.txt nvidia\LICENSE.txt upscalers\LICENSE.txt app\res\Distalink.ico ui\index.html ui\data\settings.schema.json LICENSE) do if not exist "%%F" (
    echo ======================================================================
    echo   ERREUR: fichier du projet introuvable: %%F
    echo ======================================================================
    call :pause_if
    exit /b 1
)
echo [OK] Sources du projet presentes

REM Tout ce qui est compile ou prepare vit dans un dossier sans accents, hors du
REM projet (meme dossier que scripts\env.ps1). Inno Setup y travaille aussi.
set "PSR_BUILD_ROOT=%DISTALINK_BUILD_ROOT%"
if not defined PSR_BUILD_ROOT set "PSR_BUILD_ROOT=%SystemDrive%\DistalinkBuild"
set "STAGE=%PSR_BUILD_ROOT%\installer"
echo [OK] Dossier de compilation: %PSR_BUILD_ROOT%

REM ======================================================================
REM EXTRACTION DE LA VERSION
REM ======================================================================
set "APP_VERSION="
for /f "tokens=3" %%V in ('findstr /C:"project(Distalink VERSION" "app\CMakeLists.txt"') do set "APP_VERSION=%%V"
if not defined APP_VERSION (
    echo ======================================================================
    echo   ERREUR: version introuvable dans app\CMakeLists.txt
    echo   La ligne attendue ressemble a: project^(Distalink VERSION 0.1.0 ...^)
    echo ======================================================================
    call :pause_if
    exit /b 1
)
set "APP_VERSION_4=%APP_VERSION%.0"
echo [OK] Version detectee: %APP_VERSION%
echo [OK] Version Windows (4 parties): %APP_VERSION_4%
echo.

if defined PSR_CHECK (
    echo [OK] Verification seule terminee : aucun build, copie, nettoyage ou telechargement.
    exit /b 0
)

REM L'installeur remplace Distalink.exe dans dist : il ne doit pas etre en cours d'execution.
tasklist /FI "IMAGENAME eq Distalink.exe" 2>nul | find /I "Distalink.exe" >nul
if not errorlevel 1 (
    echo ======================================================================
    echo   ERREUR: Distalink est en cours d'execution
    echo ======================================================================
    echo.
    echo Fermez Distalink puis relancez ce script.
    echo.
    call :pause_if
    exit /b 1
)

REM Journal de cette creation (les etapes et leur resultat)
if not exist "%~dp0build_logs" mkdir "%~dp0build_logs"
set "STAMP=inconnu"
for /f "delims=" %%T in ('powershell.exe -NoProfile -NonInteractive -Command "Get-Date -Format yyyyMMdd_HHmmss"') do set "STAMP=%%T"
set "LOG=%~dp0build_logs\creer_installeur_%STAMP%.log"
>"%LOG%" echo Creation de l'installeur Distalink %APP_VERSION% - %DATE% %TIME%
>>"%LOG%" echo Inno Setup: %ISCC_PATH%
>>"%LOG%" echo Visual Studio: %VS_PATH%
>>"%LOG%" echo GCC: %MINGW_DIR%\bin\gcc.exe
>>"%LOG%" echo Dossier de compilation: %PSR_BUILD_ROOT%

REM ======================================================================
REM ETAPE 1: Compiler l'application
REM ======================================================================
echo ======================================================================
echo   ETAPE 1/2: Compilation de Distalink
echo ======================================================================
echo.
echo La premiere compilation telecharge et compile les bibliotheques
echo (FFmpeg, SDL, OpenSSL...) : comptez vingt a quarante minutes.
echo Les suivantes prennent une a deux minutes.
echo.
>>"%LOG%" echo [%TIME%] Etape 1: compilation (scripts\build.ps1)
set "PSR_BUILD_ARGS="
if defined PSR_NO_TECH set "PSR_BUILD_ARGS=-NoNvidia -NoUpscalers"
if defined PSR_NO_TECH >>"%LOG%" echo Option --sans-technos : le programme seul, sans NVIDIA, FSR ni XeSS

powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\build.ps1" %PSR_BUILD_ARGS%
if errorlevel 1 (
    >>"%LOG%" echo [%TIME%] ECHEC de la compilation
    echo.
    echo ======================================================================
    echo   ERREUR: la compilation a echoue
    echo   Le message d'erreur est juste au-dessus.
    echo ======================================================================
    echo.
    call :pause_if
    exit /b 1
)
>>"%LOG%" echo [%TIME%] Compilation terminee

REM Verifier que l'application assemblee est complete avant de l'empaqueter.
set "MISSING="
for %%F in (Distalink.exe distalink_core.dll vcruntime140.dll msvcp140.dll LICENSE.txt ui\index.html ui\js\main.js ui\data\settings.schema.json) do if not exist "%~dp0dist\Distalink\%%F" (
    echo MANQUANT: dist\Distalink\%%F
    set "MISSING=1"
)
if defined MISSING (
    >>"%LOG%" echo [%TIME%] ECHEC: application incomplete dans dist\Distalink
    echo ======================================================================
    echo   ERREUR: application incomplete, voir la liste ci-dessus
    echo ======================================================================
    call :pause_if
    exit /b 1
)
REM Pas de bloc entre parentheses ici : une parenthese dans un message le fermerait.
set "PSR_NVIDIA="
set "PSR_UPSCALERS="
if exist "%~dp0dist\Distalink\nvidia\distalink_nvidia.dll" set "PSR_NVIDIA=1"
if exist "%~dp0dist\Distalink\upscalers\distalink_upscalers.dll" set "PSR_UPSCALERS=1"
if not defined PSR_NO_TECH goto :tech_check
if defined PSR_NVIDIA goto :tech_leak
if defined PSR_UPSCALERS goto :tech_leak
if exist "%~dp0dist\Distalink\nvidia" goto :tech_leak
if exist "%~dp0dist\Distalink\upscalers" goto :tech_leak
if exist "%~dp0dist\Distalink\nvngx_*.dll" goto :tech_leak
echo [OK] Le programme seul : aucune technologie de NVIDIA, d'AMD ou d'Intel.
>>"%LOG%" echo Le programme seul, sans NVIDIA, FSR ni XeSS
goto :tech_done
:tech_leak
>>"%LOG%" echo [%TIME%] ECHEC: technologies presentes malgre --sans-technos
echo ======================================================================
echo   ERREUR: des composants de NVIDIA, d'AMD ou d'Intel sont dans
echo   dist\Distalink alors que --sans-technos est demande.
echo   L'installeur n'est pas cree.
echo ======================================================================
call :pause_if
exit /b 1
:tech_check
if defined PSR_NVIDIA goto :nvidia_present
echo [INFO] Technologies NVIDIA absentes : RTX Video Super Resolution passera par
echo        le pilote seulement, sans DLSS. Voir third_party\nvidia\LISEZMOI.txt
>>"%LOG%" echo Technologies NVIDIA absentes
goto :nvidia_done
:nvidia_present
if exist "%~dp0dist\Distalink\nvidia\nvngx_vsr.dll" echo [OK] RTX Video Super Resolution inclus : nvidia\nvngx_vsr.dll
if exist "%~dp0dist\Distalink\nvidia\nvngx_truehdr.dll" echo [OK] RTX Video HDR inclus : nvidia\nvngx_truehdr.dll
if exist "%~dp0dist\Distalink\nvidia\nvngx_dlss.dll" echo [OK] DLSS inclus : nvidia\nvngx_dlss.dll
>>"%LOG%" echo Technologies NVIDIA incluses
:nvidia_done
if defined PSR_UPSCALERS goto :upscalers_present
echo [INFO] FSR et XeSS absents. Voir third_party\upscalers\LISEZMOI.txt
>>"%LOG%" echo FSR et XeSS absents
goto :tech_done
:upscalers_present
if exist "%~dp0dist\Distalink\upscalers\amd_fidelityfx_upscaler_dx12.dll" echo [OK] AMD FSR inclus : upscalers\amd_fidelityfx_upscaler_dx12.dll
if exist "%~dp0dist\Distalink\upscalers\libxess.dll" echo [OK] Intel XeSS inclus : upscalers\libxess.dll
>>"%LOG%" echo FSR et / ou XeSS inclus
:tech_done
echo.

REM ======================================================================
REM ETAPE 2: Creer l'installeur avec Inno Setup
REM ======================================================================
echo ======================================================================
echo   ETAPE 2/2: Creation de l'installeur
echo ======================================================================
echo.
>>"%LOG%" echo [%TIME%] Etape 2: preparation et Inno Setup

REM Le dossier de preparation est vide puis rempli : ce doit etre un vrai dossier local.
call :verify_stage_paths
if errorlevel 1 (
    call :pause_if
    exit /b 1
)
if exist "%STAGE%" (
    rmdir /s /q "%STAGE%"
    if exist "%STAGE%" (
        echo ERREUR: impossible de vider %STAGE%. Fermez ses fichiers ouverts et relancez.
        call :pause_if
        exit /b 1
    )
)
mkdir "%STAGE%\installer_output"
if errorlevel 1 (
    echo ERREUR: impossible de creer %STAGE%
    call :pause_if
    exit /b 1
)

REM Copier l'application vers un chemin sans accents (sans les symboles de debogage)
echo Copie de l'application vers un chemin sans accents...
REM (ni ce qu'une copie portable lancee depuis dist y a laisse : portable.txt et data)
robocopy "%~dp0dist\Distalink" "%STAGE%\app" /MIR /XF *.pdb portable.txt /XD "%~dp0dist\Distalink\data" /NFL /NDL /NJH /NJS /NP >nul
if !ERRORLEVEL! GEQ 8 (
    echo ======================================================================
    echo   ERREUR: copie de dist\Distalink vers %STAGE%\app impossible
    echo ======================================================================
    call :pause_if
    exit /b 1
)

REM Le script Inno Setup, ses textes (en UTF-8 avec marque d'ordre des octets, pour
REM que les accents arrivent intacts), la page des licences des technologies
REM presentes et version.iss, qui dit lesquelles : scripts\stage-installer.ps1.
copy /y "%~dp0app\res\Distalink.ico" "%STAGE%\" >nul
if errorlevel 1 (
    echo ERREUR: copie de l'icone impossible.
    call :pause_if
    exit /b 1
)
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "%~dp0scripts\stage-installer.ps1" -Stage "%STAGE%" -Version "%APP_VERSION%" -Version4 "%APP_VERSION_4%"
if errorlevel 1 (
    echo ERREUR: preparation des fichiers Inno Setup impossible.
    call :pause_if
    exit /b 1
)

REM Creer le dossier de sortie dans le dossier du projet
if not exist "%~dp0installer_output" mkdir "%~dp0installer_output"

echo Compilation de l'installeur avec Inno Setup...
echo.

"%ISCC_PATH%" "%STAGE%\installer.iss"

if %ERRORLEVEL% NEQ 0 (
    >>"%LOG%" echo [%TIME%] ECHEC d'Inno Setup
    echo.
    echo ======================================================================
    echo   ERREUR: La creation de l'installeur a echoue
    echo ======================================================================
    echo.
    call :pause_if
    exit /b 1
)

REM Copier l'installeur genere vers le dossier du projet
copy /y "%STAGE%\installer_output\Distalink_Setup.exe" "%~dp0installer_output\" >nul
if errorlevel 1 (
    >>"%LOG%" echo [%TIME%] ECHEC: copie finale impossible
    echo ERREUR: copie finale de l'installeur impossible. Aucun succes ne peut etre confirme.
    call :pause_if
    exit /b 1
)
REM Jusqu'a la version 0.6, le module NVIDIA avait son propre installeur. Il n'existe
REM plus : celui d'une ancienne fabrication ne doit pas rester a cote du nouveau.
if exist "%~dp0installer_output\Distalink_Module_NVIDIA_Setup.exe" del /q "%~dp0installer_output\Distalink_Module_NVIDIA_Setup.exe"
for %%S in ("%~dp0installer_output\Distalink_Setup.exe") do set "SETUP_SIZE=%%~zS"
>>"%LOG%" echo [%TIME%] Installeur cree: installer_output\Distalink_Setup.exe (%SETUP_SIZE% octets)

echo.
echo ======================================================================
echo   SUCCES : INSTALLEUR CREE
echo ======================================================================
echo.
echo Votre installeur est pret:
echo.
echo   installer_output\Distalink_Setup.exe   (%SETUP_SIZE% octets, version %APP_VERSION%)
echo.
echo Journal: build_logs\creer_installeur_%STAMP%.log
echo.
if defined PSR_NO_PAUSE exit /b 0
echo Appuyez sur une touche pour ouvrir le dossier...
pause >nul
explorer "%~dp0installer_output"
echo.
echo Script termine. Appuyez sur une touche pour fermer cette fenetre...
pause >nul
exit /b 0

:pause_if
if not defined PSR_NO_PAUSE pause
exit /b 0

:verify_stage_paths
REM Refuser les jonctions/liens avant rmdir ou robocopy /MIR : aucun parcours hors du dossier de preparation.
set "PSR_VERIFY_ROOT=%PSR_BUILD_ROOT%"
powershell.exe -NoProfile -NonInteractive -Command "$ErrorActionPreference='Stop'; $root=$env:PSR_VERIFY_ROOT; $targets=@($root,(Join-Path $root 'installer'),(Join-Path $root 'installer\app'),(Join-Path $root 'installer\installer_output')); foreach($target in $targets) { if(Test-Path -LiteralPath $target) { $item=Get-Item -LiteralPath $target -Force; if(-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw ('Cible de preparation non reguliere: '+$target) } } }"
if errorlevel 1 (
    echo ERREUR: dossier de preparation non regulier. %PSR_BUILD_ROOT%\installer doit etre un vrai dossier local.
    exit /b 1
)
exit /b 0
