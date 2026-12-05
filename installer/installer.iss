; Script Inno Setup pour Distalink.
; Il n'est pas compile depuis ici : creer_installeur.bat le copie (en UTF-8 avec
; marque d'ordre des octets), avec l'application assemblee dans dist\Distalink,
; dans un dossier sans accents, puis appelle Inno Setup sur cette copie.
; Tous les chemins ci-dessous sont donc relatifs a ce dossier de preparation.

; Version lue dans app\CMakeLists.txt par creer_installeur.bat
#include "version.iss"

#define MyAppName "Distalink"
#define MyAppPublisher "Distalink"
#define MyAppExeName "Distalink.exe"
#define MyFirewallRule "Distalink"

[Setup]
; Identifiant unique de l'application : ne jamais le changer, il relie les mises a jour.
AppId={{6F0C8D1E-7B7A-4E55-9C9B-2D7A3E5F1A64}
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
DefaultDirName={code:PsrDefaultDir}
UsePreviousAppDir=no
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
; Droits administrateur : installation dans Program Files et regle de pare-feu
PrivilegesRequired=admin
; Architectures supportees
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Windows 10 version 1809 au minimum (WebView2, Direct3D 11.1)
MinVersion=10.0.17763
; L'application tient ce mutex tant qu'elle tourne : l'installeur demande de la fermer.
AppMutex=Distalink.Instance,PSRemote.Instance
CloseApplications=yes
RestartApplications=no

[Languages]
; Le texte "a lire avant d'installer" est affiche dans la langue choisie.
Name: "french"; MessagesFile: "compiler:Languages\French.isl"; InfoBeforeFile: "AVANT_INSTALLATION.txt"
Name: "english"; MessagesFile: "compiler:Default.isl"; InfoBeforeFile: "BEFORE_INSTALLING.txt"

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

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: checkablealone
Name: "firewall"; Description: "{cm:FirewallTask}"; GroupDescription: "{cm:NetworkGroup}"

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
; L'installation de PSRemote (ancien nom, jusqu'a la version 0.2) : la meme
; application, que celle-ci remplace. Seulement si c'est bien elle.
Type: filesandordirs; Name: "{autopf}\PSRemote"; Check: OldInstallPresent
Type: files; Name: "{autodesktop}\PSRemote.lnk"
Type: filesandordirs; Name: "{autoprograms}\PSRemote"

[Files]
; Tout le contenu de dist\Distalink (copie dans "app" par creer_installeur.bat),
; sans les symboles de debogage.
Source: "app\*"; DestDir: "{app}"; Excludes: "*.pdb"; Flags: ignoreversion recursesubdirs createallsubdirs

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
; Mise a jour lancee par Distalink lui-meme (en silencieux) : le module NVIDIA
; telecharge et verifie avec cette version (/MODULE=...) s'installe dans la foulee,
; sans autre demande d'autorisation, puis Distalink redemarre si on le lui a
; demande (/RELAUNCH=1), avec le compte de l'utilisateur.
Filename: "{code:UpdateModule}"; Parameters: "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART"; Flags: waituntilterminated; Check: UpdateModuleGiven
Filename: "{app}\{#MyAppExeName}"; Flags: nowait runasoriginaluser; Check: RelaunchAsked

[UninstallRun]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""{#MyFirewallRule}"""; Flags: runhidden; RunOnceId: "DistalinkFirewallRule"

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

// Le module NVIDIA telecharge avec la mise a jour. Seulement un installeur du
// module, sous le nom que lui donne chaque version, et seulement s'il a encore
// l'empreinte SHA-256 publiee avec lui (/MODULESHA256=...) : rien d'autre n'est
// lance avec les droits de l'installation.
function UpdateModule(Param: String): String;
begin
  Result := ExpandConstant('{param:MODULE|}');
end;

function UpdateModuleGiven: Boolean;
var
  Path, Name: String;
begin
  Path := ExpandConstant('{param:MODULE|}');
  Name := Lowercase(ExtractFileName(Path));
  Result := WizardSilent and (Path <> '') and FileExists(Path)
    and (Pos('distalink-nvidia-', Name) = 1)
    and (Copy(Name, Length(Name) - Length('-setup.exe') + 1, Length('-setup.exe')) = '-setup.exe')
    and (Lowercase(GetSHA256OfFile(Path)) = Lowercase(ExpandConstant('{param:MODULESHA256|-}')));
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
