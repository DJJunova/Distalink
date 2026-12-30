; Script Inno Setup pour Distalink.
; Il n'est pas compile depuis ici : creer_installeur.bat copie l'application
; assemblee (dist\Distalink) dans un dossier sans accents, scripts\stage-installer.ps1
; y prepare ce script, ses textes et version.iss, puis Inno Setup compile cette copie.
; Tous les chemins ci-dessous sont donc relatifs a ce dossier de preparation.
;
; Un seul installeur : le programme (GNU AGPL) et, en composants facultatifs, les
; technologies de NVIDIA (DLSS, RTX Video), d'AMD (FSR) et d'Intel (XeSS). Ce sont
; des oeuvres distinctes, sous la licence de leur editeur, chacune dans son dossier
; (nvidia, upscalers) ; le programme fonctionne sans elles et son code source ne
; les contient pas. Un installeur fait sans leurs kits n'a pas ces composants.

; Version, et technologies presentes dans cette fabrication (WithNvidia, NvidiaList,
; WithFsr, WithXess, WithTechnologies, UpscalerComponents) : ecrit par stage-installer.ps1.
#include "version.iss"

#define MyAppName "Distalink"
#define MyAppPublisher "Distalink"
#define MyAppExeName "Distalink.exe"
#define MyFirewallRule "Distalink"

[Setup]
; Identifiant unique de l'application : ne jamais le changer, il relie les mises a jour.
#ifndef TestInstall
AppId={{6F0C8D1E-7B7A-4E55-9C9B-2D7A3E5F1A64}
#else
; (essai de l'installeur : une installation a part, sans droits d'administrateur,
; qui ne touche pas a celle de l'utilisateur ; voir scripts\test-installer.ps1)
AppId={{0E6C1B5D-52B5-4E0B-9C0E-6B9B0C5A7D11}
#endif
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
VersionInfoVersion={#MyAppVersion4}
; Le dossier de l'installation precedente quand il y en a une (voir PsrDefaultDir) :
; une mise a jour, y compris celle que Distalink lance lui-meme, remplace la copie
; installee la ou l'utilisateur l'a mise, au lieu d'en creer une seconde.
; Jusqu'a la version 0.2, le programme s'appelait PSRemote et s'installait dans
; {autopf}\PSRemote : une mise a jour de celle-la va dans le dossier du nouveau nom,
; et l'ancien dossier est retire (voir [InstallDelete]).
#ifndef TestInstall
DefaultDirName={code:PsrDefaultDir}
UsePreviousAppDir=no
#else
DefaultDirName={localappdata}\DistalinkInstallTest
#endif
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
; Icone de l'installeur et de la desinstallation
SetupIconFile=Distalink.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
UninstallDisplayName={#MyAppName}
; Compression maximale
Compression=lzma2/ultra64
SolidCompression=yes
; Interface moderne
WizardStyle=modern dynamic
; Affiche la page d'accueil (masquee par defaut depuis Inno 6)
DisableWelcomePage=no
; Nom du fichier installeur genere
OutputDir=installer_output
OutputBaseFilename=Distalink_Setup
#ifndef TestInstall
; Droits administrateur : installation dans Program Files et regle de pare-feu
PrivilegesRequired=admin
; L'application tient ce mutex tant qu'elle tourne : l'installeur demande de la fermer.
AppMutex=Distalink.Instance,PSRemote.Instance
CloseApplications=yes
#else
PrivilegesRequired=lowest
CloseApplications=no
#endif
; Architectures supportees
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Windows 10 version 1809 au minimum (WebView2, Direct3D 11.1)
MinVersion=10.0.17763
RestartApplications=no

[Languages]
; Le texte "a lire avant d'installer" est affiche dans la langue choisie ; la page
; des licences des technologies aussi, quand l'installeur en contient.
#ifdef WithTechnologies
Name: "french"; MessagesFile: "compiler:Languages\French.isl"; InfoBeforeFile: "AVANT_INSTALLATION.txt"; LicenseFile: "LICENCES_FR.txt"
Name: "english"; MessagesFile: "compiler:Default.isl"; InfoBeforeFile: "BEFORE_INSTALLING.txt"; LicenseFile: "LICENSES_EN.txt"
#else
Name: "french"; MessagesFile: "compiler:Languages\French.isl"; InfoBeforeFile: "AVANT_INSTALLATION.txt"
Name: "english"; MessagesFile: "compiler:Default.isl"; InfoBeforeFile: "BEFORE_INSTALLING.txt"
#endif

[CustomMessages]
french.NetworkGroup=Réseau :
english.NetworkGroup=Network:
french.FirewallTask=Autoriser Distalink à recevoir les réponses de la console sur le réseau local (règle du pare-feu Windows, recommandé)
english.FirewallTask=Allow Distalink to receive the console's answers on the local network (Windows Firewall rule, recommended)
french.FirewallStatus=Ajout de la règle de pare-feu...
english.FirewallStatus=Adding the firewall rule...
french.WebView2Missing=Distalink a besoin du composant Microsoft Edge WebView2 pour afficher son interface, et il n'a pas été trouvé sur ce PC.%n%nOuvrir la page de téléchargement de Microsoft ?
english.WebView2Missing=Distalink needs the Microsoft Edge WebView2 component to show its interface, and it was not found on this PC.%n%nOpen Microsoft's download page?
french.RemoveData=Supprimer aussi tes réglages, tes consoles appairées, ta connexion PlayStation Network et ton compte Microsoft (Xbox) ?%n%nChoisis Non pour les retrouver si tu réinstalles Distalink.
english.RemoveData=Also delete your settings, paired consoles, PlayStation Network sign-in and Microsoft (Xbox) account?%n%nChoose No to find them again if you reinstall Distalink.
french.TypeFull=Tout installer
english.TypeFull=Install everything
french.TypeCustom=Choisir les technologies
english.TypeCustom=Choose the technologies
french.ComponentMain=Distalink
english.ComponentMain=Distalink
#ifdef WithNvidia
; (NvidiaList : ce que cette fabrication contient de NVIDIA, selon les kits presents)
french.ComponentNvidia=Technologies NVIDIA : {#NvidiaList} (cartes RTX)
english.ComponentNvidia=NVIDIA technologies: {#NvidiaList} (RTX cards)
#endif
french.ComponentFsr=AMD FSR (FSR 4 sur les Radeon qui l'ont, FSR 3.1 sur les autres cartes)
english.ComponentFsr=AMD FSR (FSR 4 on the Radeon cards that have it, FSR 3.1 on other cards)
french.ComponentXess=Intel XeSS (toutes les marques de cartes)
english.ComponentXess=Intel XeSS (graphics cards of any make)

#ifdef WithTechnologies
[Types]
Name: "full"; Description: "{cm:TypeFull}"
Name: "custom"; Description: "{cm:TypeCustom}"; Flags: iscustom

[Components]
; Une mise a jour silencieuse garde le choix fait a l'installation ; celle d'une
; version d'avant ces composants installe tout.
Name: "main"; Description: "{cm:ComponentMain}"; Types: full custom; Flags: fixed
#ifdef WithNvidia
Name: "nvidia"; Description: "{cm:ComponentNvidia}"; Types: full
#endif
#ifdef WithFsr
Name: "fsr"; Description: "{cm:ComponentFsr}"; Types: full
#endif
#ifdef WithXess
Name: "xess"; Description: "{cm:ComponentXess}"; Types: full
#endif
#endif

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: checkablealone
#ifndef TestInstall
Name: "firewall"; Description: "{cm:FirewallTask}"; GroupDescription: "{cm:NetworkGroup}"
#endif

[InstallDelete]
; L'interface et les licences sont remplacees en bloc : un fichier retire d'une
; version a l'autre ne doit pas rester ([Files] ne fait qu'ajouter ou remplacer).
; Liste fermee : jamais les donnees de l'utilisateur (elles sont dans AppData).
; (Jusqu'a la version 0.4, ui\assets\home tenait une photo de manette, retiree
; depuis : elle part avec le reste.)
Type: filesandordirs; Name: "{app}\ui"
Type: filesandordirs; Name: "{app}\licenses"
; Jusqu'a la version 0.1, les bibliotheques NVIDIA etaient a cote du programme ;
; elles sont maintenant dans le dossier nvidia, avec le module qui s'en sert.
Type: files; Name: "{app}\nvngx_*.dll"
; Les technologies sont remplacees en bloc elles aussi, et retirees quand leur
; composant est decoche (ou absent de cet installeur). Jusqu'a la version 0.6, les
; technologies NVIDIA s'installaient a part, avec leur propre desinstalleur dans
; le dossier nvidia : il part avec elles (son entree de desinstallation aussi, voir
; [Registry]).
Type: filesandordirs; Name: "{app}\nvidia"
Type: filesandordirs; Name: "{app}\upscalers"
#ifndef TestInstall
; L'installation de PSRemote (ancien nom, jusqu'a la version 0.2) : la meme
; application, que celle-ci remplace. Seulement si c'est bien elle.
Type: filesandordirs; Name: "{autopf}\PSRemote"; Check: OldInstallPresent
Type: files; Name: "{autodesktop}\PSRemote.lnk"
Type: filesandordirs; Name: "{autoprograms}\PSRemote"
#endif

#ifndef TestInstall
[Registry]
; L'entree de desinstallation de l'ancien installeur a part des technologies NVIDIA
; (jusqu'a la version 0.6) : elles font maintenant partie de cette installation.
Root: HKLM; Subkey: "Software\Microsoft\Windows\CurrentVersion\Uninstall\{{A4DE90FE-1750-4FFE-B284-AC9881AAE5CA}_is1"; Flags: deletekey dontcreatekey
#endif

[Files]
; Tout le contenu de dist\Distalink (copie dans "app" par creer_installeur.bat),
; sans les symboles de debogage ni les dossiers des technologies, qui suivent.
#ifdef WithTechnologies
Source: "app\*"; DestDir: "{app}"; Excludes: "*.pdb,\nvidia,\nvidia\*,\upscalers,\upscalers\*"; Components: main; Flags: ignoreversion recursesubdirs createallsubdirs
#else
Source: "app\*"; DestDir: "{app}"; Excludes: "*.pdb"; Flags: ignoreversion recursesubdirs createallsubdirs
#endif
#ifdef WithNvidia
; NVIDIA : le module qui s'en sert, les bibliotheques de NVIDIA et leurs licences.
Source: "app\nvidia\*"; DestDir: "{app}\nvidia"; Excludes: "*.pdb"; Components: nvidia; Flags: ignoreversion
#endif
#ifdef UpscalerComponents
; Le module qui pilote FSR et XeSS, installe avec l'un ou l'autre.
Source: "app\upscalers\distalink_upscalers.dll"; DestDir: "{app}\upscalers"; Components: {#UpscalerComponents}; Flags: ignoreversion
Source: "app\upscalers\LICENSE.txt"; DestDir: "{app}\upscalers"; Components: {#UpscalerComponents}; Flags: ignoreversion
#endif
#ifdef WithFsr
; AMD : ses bibliotheques signees, telles quelles, et sa licence.
Source: "app\upscalers\amd_fidelityfx_*.dll"; DestDir: "{app}\upscalers"; Components: fsr; Flags: ignoreversion
Source: "app\upscalers\AMD-FSR-LICENSE.txt"; DestDir: "{app}\upscalers"; Components: fsr; Flags: ignoreversion
#endif
#ifdef WithXess
; Intel : sa bibliotheque signee, telle quelle, sa licence et ses notices.
Source: "app\upscalers\libxess.dll"; DestDir: "{app}\upscalers"; Components: xess; Flags: ignoreversion
Source: "app\upscalers\INTEL-XeSS-*.txt"; DestDir: "{app}\upscalers"; Components: xess; Flags: ignoreversion
#endif

#ifndef TestInstall
[Icons]
; Raccourci menu Demarrer
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
; Raccourci pour desinstaller
Name: "{group}\{cm:UninstallProgram,{#MyAppName}}"; Filename: "{uninstallexe}"
; Raccourci bureau
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
; La regle de pare-feu de l'ancien nom pointait vers l'ancien dossier.
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""PSRemote"""; Flags: runhidden
; Regle de pare-feu : uniquement des paquets UDP venant du reseau local vers
; Distalink.exe. C'est ce qui laisse passer la reponse d'une console a la recherche
; automatique, y compris sur un reseau que Windows classe "public". L'ancienne
; regle est retiree d'abord pour ne jamais en empiler deux.
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""{#MyFirewallRule}"""; Flags: runhidden; Tasks: firewall
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""{#MyFirewallRule}"" dir=in action=allow program=""{app}\{#MyAppExeName}"" protocol=UDP remoteip=localsubnet profile=any"; StatusMsg: "{cm:FirewallStatus}"; Flags: runhidden; Tasks: firewall
; Option pour lancer l'application apres installation, avec le compte de
; l'utilisateur (et non le jeton administrateur de l'installeur).
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent runasoriginaluser
; Mise a jour lancee par Distalink lui-meme (en silencieux) : Distalink redemarre
; si on le lui a demande (/RELAUNCH=1), avec le compte de l'utilisateur.
Filename: "{app}\{#MyAppExeName}"; Flags: nowait runasoriginaluser; Check: RelaunchAsked

[UninstallRun]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""{#MyFirewallRule}"""; Flags: runhidden; RunOnceId: "DistalinkFirewallRule"
#endif

; Les bibliotheques de NVIDIA que Distalink a telechargees chez NVIDIA (VFG a la demande
; de l'utilisateur, DLSS 5 d'elle-meme ; plus de 200 Mo chacune) : elles ne servent qu'a
; Distalink et partent avec lui, meme si les reglages sont gardes. (Pas
; avec l'installeur d'essai : elles sont celles de la copie installee.)
#ifndef TestInstall
[UninstallDelete]
Type: filesandordirs; Name: "{localappdata}\Distalink\nvidia-vfx-*"
Type: filesandordirs; Name: "{localappdata}\Distalink\nvidia-dlss5"
#endif

[Code]
const
  WebView2ClientKey = 'Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}';
  PsrUninstallKey = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{6F0C8D1E-7B7A-4E55-9C9B-2D7A3E5F1A64}_is1';
  PsrRunKey = 'Software\Microsoft\Windows\CurrentVersion\Run';

// Le dossier ou installer : celui de l'installation precedente (lu dans son entree
// de desinstallation), sauf le dossier de l'ancien nom PSRemote ; sinon le dossier
// habituel.
function PsrDefaultDir(Param: String): String;
var
  Dir: String;
begin
  Result := ExpandConstant('{autopf}\{#MyAppName}');
  if not RegQueryStringValue(HKLM64, PsrUninstallKey, 'InstallLocation', Dir) then
    if not RegQueryStringValue(HKLM32, PsrUninstallKey, 'InstallLocation', Dir) then
      Dir := '';
  Dir := RemoveBackslashUnlessRoot(Dir);
  if (Dir <> '') and (CompareText(ExtractFileName(Dir), 'PSRemote') <> 0) and DirExists(Dir) then
    Result := Dir;
end;

// Mise a jour automatique : Distalink demande a etre relance une fois installe.
function RelaunchAsked: Boolean;
begin
  Result := WizardSilent and (ExpandConstant('{param:RELAUNCH|0}') = '1');
end;

// PSRemote.exe dans {autopf}\PSRemote : l'installation de l'ancien nom.
function OldInstallPresent: Boolean;
begin
  Result := FileExists(ExpandConstant('{autopf}\PSRemote\PSRemote.exe'));
end;

function WebView2VersionIn(RootKey: Integer; const SubKey: String): Boolean;
var
  Version: String;
begin
  Result := RegQueryStringValue(RootKey, SubKey, 'pv', Version) and (Version <> '') and (Version <> '0.0.0.0');
end;

// Le composant WebView2 est fourni avec Windows 11 et avec Microsoft Edge ;
// il peut manquer sur un Windows 10 tres depouille.
function WebView2Installed: Boolean;
begin
  Result := WebView2VersionIn(HKLM32, 'SOFTWARE\' + WebView2ClientKey)
    or WebView2VersionIn(HKLM64, 'SOFTWARE\' + WebView2ClientKey)
    or WebView2VersionIn(HKCU, 'Software\' + WebView2ClientKey);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  ErrorCode: Integer;
begin
  if (CurStep = ssPostInstall) and (not WizardSilent) and (not WebView2Installed) then
  begin
    if MsgBox(CustomMessage('WebView2Missing'), mbConfirmation, MB_YESNO) = IDYES then
      ShellExec('open', 'https://developer.microsoft.com/microsoft-edge/webview2/', '', '', SW_SHOWNORMAL, ewNoWait, ErrorCode);
  end;
end;

// A la desinstallation, les donnees personnelles ne partent que sur demande.
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  RunValue: String;
begin
  // Le lancement avec Windows (ecrit par Distalink pour l'utilisateur) pointerait
  // vers un programme qui n'existe plus. Seulement s'il vise cette installation :
  // celui d'une copie portable ailleurs reste.
  if (CurUninstallStep = usPostUninstall) and RegQueryStringValue(HKCU, PsrRunKey, 'Distalink', RunValue)
    and (Pos(Lowercase(AddBackslash(ExpandConstant('{app}'))), Lowercase(RunValue)) > 0) then
    RegDeleteValue(HKCU, PsrRunKey, 'Distalink');
  if (CurUninstallStep = usPostUninstall) and (not UninstallSilent) then
  begin
    if MsgBox(CustomMessage('RemoveData'), mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
    begin
      DelTree(ExpandConstant('{userappdata}\Distalink'), True, True, True);
      DelTree(ExpandConstant('{localappdata}\Distalink'), True, True, True);
    end;
  end;
end;
