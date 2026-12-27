#define AppName "AudioSwitch"
#define AppVersion "1.0.0"

[Setup]
AppId={{6F4C2D18-9A31-4E7B-B5D2-0C8E1F3A7B94}
AppName={#AppName}
AppVersion={#AppVersion}
DefaultDirName={commonpf32}\AudioSwitch
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\AudioSwitch.exe
SetupIconFile=AudioSwitch.ico
OutputDir=.
OutputBaseFilename=AudioSwitch_Setup
Compression=lzma
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=admin
UsedUserAreasWarning=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "startup"; Description: "Launch AudioSwitch at Windows startup"

[Files]
Source: "AudioSwitch.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "config.json"; DestDir: "{app}"; Flags: onlyifdoesntexist

[Icons]
Name: "{autoprograms}\AudioSwitch"; Filename: "{app}\AudioSwitch.exe"

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "AudioSwitch"; ValueData: """{app}\AudioSwitch.exe"""; Tasks: startup; Flags: uninsdeletevalue

[Run]
Filename: "{app}\AudioSwitch.exe"; Description: "Launch AudioSwitch now"; Flags: nowait postinstall skipifsilent
