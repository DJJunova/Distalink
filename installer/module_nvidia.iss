; Script Inno Setup du module NVIDIA de PSRemote (DLSS, RTX Video Super Resolution
; pilote par l'application, RTX Video HDR).
;
; Ce module n'est pas un logiciel libre : il contient des composants NVIDIA. Il se
; distribue donc a part de PSRemote (GNU AGPL) et s'installe dans le dossier
; "nvidia" d'un PSRemote deja installe, ou PSRemote le trouve au lancement.
;
; Il n'est pas compile depuis ici : creer_installeur.bat le copie (en UTF-8 avec
; marque d'ordre des octets) avec le dossier dist\PSRemote\nvidia dans un dossier
; sans accents, puis appelle Inno Setup sur cette copie.

; Version lue dans app\CMakeLists.txt par creer_installeur.bat
#include "version.iss"

#define MyAppName "PSRemote - Module NVIDIA"

[Setup]
; Identifiant propre au module (celui de PSRemote est 6F0C8D1E-...) : ne jamais le changer.
AppId={{A4DE90FE-1750-4FFE-B284-AC9881AAE5CA}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher=PSRemote
VersionInfoVersion={#MyAppVersion4}
; Le dossier de PSRemote, lu dans son entree de desinstallation (voir [Code]).
DefaultDirName={code:PsrInstallDir}
UsePreviousAppDir=no
DisableDirPage=yes
DirExistsWarning=no
DisableProgramGroupPage=yes
; Le desinstalleur du module reste avec lui, dans le dossier nvidia.
UninstallFilesDir={app}\nvidia
UninstallDisplayName={#MyAppName}
UninstallDisplayIcon={app}\PSRemote.exe
SetupIconFile=PSRemote.ico
LicenseFile=MODULE_LICENSE.txt
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern dynamic
DisableWelcomePage=no
OutputDir=installer_output
OutputBaseFilename=PSRemote_Module_NVIDIA_Setup
; Le dossier de PSRemote est dans Program Files.
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
; PSRemote charge le module : il doit etre ferme pendant l'installation.
AppMutex=PSRemote.Instance
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "french"; MessagesFile: "compiler:Languages\French.isl"; InfoBeforeFile: "MODULE_AVANT_INSTALLATION.txt"
Name: "english"; MessagesFile: "compiler:Default.isl"; InfoBeforeFile: "MODULE_BEFORE_INSTALLING.txt"

[CustomMessages]
french.PsrMissing=PSRemote n'est pas installé sur ce PC. Installe d'abord PSRemote, puis ce module.
english.PsrMissing=PSRemote is not installed on this PC. Install PSRemote first, then this module.

[InstallDelete]
; Les bibliotheques d'une version precedente du module sont remplacees en bloc.
Type: files; Name: "{app}\nvidia\*.dll"

[Files]
Source: "nvidia\*"; DestDir: "{app}\nvidia"; Flags: ignoreversion

[UninstallDelete]
Type: dirifempty; Name: "{app}\nvidia"

[Code]
const
  PsrUninstallKey = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{6F0C8D1E-7B7A-4E55-9C9B-2D7A3E5F1A64}_is1';

// Le dossier ou PSRemote est installe, d'apres son entree de desinstallation.
function PsrFindDir(var Dir: String): Boolean;
begin
  Result := RegQueryStringValue(HKLM64, PsrUninstallKey, 'InstallLocation', Dir);
  if not Result then
    Result := RegQueryStringValue(HKLM32, PsrUninstallKey, 'InstallLocation', Dir);
  if Result then
  begin
    Dir := RemoveBackslashUnlessRoot(Dir);
    Result := (Dir <> '') and FileExists(AddBackslash(Dir) + 'PSRemote.exe');
  end;
end;

function InitializeSetup(): Boolean;
var
  Dir: String;
begin
  Result := PsrFindDir(Dir);
  if not Result then
    SuppressibleMsgBox(CustomMessage('PsrMissing'), mbError, MB_OK, IDOK);
end;

function PsrInstallDir(Param: String): String;
var
  Dir: String;
begin
  if PsrFindDir(Dir) then
    Result := Dir
  else
    Result := ExpandConstant('{autopf}\PSRemote');
end;
