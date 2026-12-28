; Installateur de Vélin (Inno Setup 6). Compilé par packaging\build-release.ps1.
#ifndef SourceRoot
  #define SourceRoot AddBackslash(SourcePath) + ".."
#endif
#ifndef AppVersion
  #define AppVersion "1.2.0"
#endif
#ifndef ExePath
  #define ExePath SourceRoot + "\dist\Velin.exe"
#endif
#ifndef OutputDir
  #define OutputDir SourceRoot + "\dist"
#endif

[Setup]
AppId={{453800C9-010B-46A7-8D8E-CBAAAB6AE15E}
AppName=Vélin
AppVersion={#AppVersion}
AppVerName=Vélin {#AppVersion}
AppPublisher=Velin contributors
AppPublisherURL=https://github.com/Masafir/Velin
AppSupportURL=https://github.com/Masafir/Velin/issues
AppUpdatesURL=https://github.com/Masafir/Velin/releases
AppCopyright=Copyright (c) 2026 Velin contributors - MIT
DefaultDirName={localappdata}\Programs\Velin
DefaultGroupName=Velin
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible and not arm64
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir={#OutputDir}
OutputBaseFilename=Velin-{#AppVersion}-Setup
SetupIconFile={#SourceRoot}\assets\velin.ico
UninstallDisplayIcon={app}\Velin.exe
LicenseFile={#SourceRoot}\LICENSE
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
VersionInfoVersion={#AppVersion}.0
VersionInfoDescription=Velin - Installation pour le compte utilisateur
CloseApplications=yes
RestartApplications=no
SetupMutex=Local\Velin.Setup
DisableProgramGroupPage=yes
DisableWelcomePage=no
UninstallDisplayName=Vélin
ChangesAssociations=yes

[Languages]
Name: "french"; MessagesFile: "compiler:Languages\French.isl"

[Tasks]
Name: "openwith"; Description: "Proposer Vélin dans « Ouvrir avec » pour les EPUB, CBZ et PDF"
Name: "desktopicon"; Description: "Créer un raccourci sur le bureau"; Flags: unchecked

[Files]
Source: "{#ExePath}"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceRoot}\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceRoot}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{userprograms}\Vélin"; Filename: "{app}\Velin.exe"
Name: "{userdesktop}\Vélin"; Filename: "{app}\Velin.exe"; Tasks: desktopicon; Check: Fresh

[Registry]
; Date de la dernière recherche de mise à jour, écrite par l'application.
Root: HKCU; Subkey: "Software\Masafir"; Flags: dontcreatekey uninsdeletekeyifempty
Root: HKCU; Subkey: "Software\Masafir\Updates"; Flags: dontcreatekey uninsdeletekeyifempty
Root: HKCU; Subkey: "Software\Masafir\Updates\Velin"; Flags: dontcreatekey uninsdeletekey
; Proposé dans « Ouvrir avec », sans remplacer le lecteur par défaut.
Root: HKCU; Subkey: "Software\Classes\Velin.Book"; ValueType: string; ValueData: "Livre"; Tasks: openwith; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\Velin.Book\DefaultIcon"; ValueType: string; ValueData: """{app}\Velin.exe"",0"; Tasks: openwith
Root: HKCU; Subkey: "Software\Classes\Velin.Book\shell\open\command"; ValueType: string; ValueData: """{app}\Velin.exe"" ""%1"""; Tasks: openwith
Root: HKCU; Subkey: "Software\Classes\Applications\Velin.exe"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "Vélin"; Tasks: openwith; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\Applications\Velin.exe\shell\open\command"; ValueType: string; ValueData: """{app}\Velin.exe"" ""%1"""; Tasks: openwith
Root: HKCU; Subkey: "Software\Classes\.epub\OpenWithProgids"; ValueType: string; ValueName: "Velin.Book"; ValueData: ""; Tasks: openwith; Flags: uninsdeletevalue
Root: HKCU; Subkey: "Software\Classes\Applications\Velin.exe\SupportedTypes"; ValueType: string; ValueName: ".epub"; ValueData: ""; Tasks: openwith
Root: HKCU; Subkey: "Software\Classes\.cbz\OpenWithProgids"; ValueType: string; ValueName: "Velin.Book"; ValueData: ""; Tasks: openwith; Flags: uninsdeletevalue
Root: HKCU; Subkey: "Software\Classes\Applications\Velin.exe\SupportedTypes"; ValueType: string; ValueName: ".cbz"; ValueData: ""; Tasks: openwith
Root: HKCU; Subkey: "Software\Classes\.pdf\OpenWithProgids"; ValueType: string; ValueName: "Velin.Book"; ValueData: ""; Tasks: openwith; Flags: uninsdeletevalue
Root: HKCU; Subkey: "Software\Classes\Applications\Velin.exe\SupportedTypes"; ValueType: string; ValueName: ".pdf"; ValueData: ""; Tasks: openwith

[Run]
Filename: "{app}\Velin.exe"; Description: "Lancer Vélin"; Flags: nowait postinstall skipifsilent
Filename: "{app}\Velin.exe"; Flags: nowait skipifnotsilent; Check: Updating

[Code]
// Mise à jour lancée depuis l'application : elle se rouvre ensuite, et les choix faits depuis (raccourci, démarrage) sont gardés.
function Updating(): Boolean;
begin
  Result := ExpandConstant('{param:relaunch|0}') = '1';
end;

function Fresh(): Boolean;
begin
  Result := not Updating();
end;
