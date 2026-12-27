; Trình cài đặt FMusic BASS Edition (Inno Setup 6). Build: ISCC.exe /DMyAppVersion=1.4.0 Installer\FMusic-BASS.iss
#ifndef MyAppVersion
  #define MyAppVersion "1.4.0"
#endif

[Setup]
AppId={{B455A495-3B4E-42FA-9EA6-E8275BA64B06}
AppName=FMusic BASS
AppVersion={#MyAppVersion}
AppPublisher=FMusic
DefaultDirName={autopf}\FMusic BASS
DefaultGroupName=FMusic BASS
DisableProgramGroupPage=yes
OutputDir=..\installer-out
OutputBaseFilename=FMusic-BASS-Setup-{#MyAppVersion}
SetupIconFile=..\windows\icon\fmusic.ico
UninstallDisplayIcon={app}\FMusic.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
CloseApplications=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "..\windows\dist-bass\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\FMusic BASS"; Filename: "{app}\FMusic.exe"
Name: "{autodesktop}\FMusic BASS"; Filename: "{app}\FMusic.exe"; Tasks: desktopicon

[Registry]
Root: HKA; Subkey: "Software\Classes\Applications\FMusic.exe"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "FMusic BASS"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Applications\FMusic.exe\shell\open\command"; ValueType: string; ValueData: """{app}\FMusic.exe"" ""%1"""; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Applications\FMusic.exe\SupportedTypes"; ValueType: string; ValueName: ".mp3"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\FMusic.exe\SupportedTypes"; ValueType: string; ValueName: ".flac"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\FMusic.exe\SupportedTypes"; ValueType: string; ValueName: ".m4a"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\FMusic.exe\SupportedTypes"; ValueType: string; ValueName: ".wav"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\FMusic.exe\SupportedTypes"; ValueType: string; ValueName: ".ogg"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\FMusic.exe\SupportedTypes"; ValueType: string; ValueName: ".opus"; ValueData: ""

[Run]
Filename: "{app}\FMusic.exe"; Description: "{cm:LaunchProgram,FMusic BASS}"; Flags: nowait postinstall skipifsilent
