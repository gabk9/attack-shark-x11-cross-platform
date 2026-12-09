#ifndef AppVersion
  #define AppVersion "1.0.2"
#endif

#define AppName "Attack Shark X11"
#define AppPublisher "Attack Shark X11 Cross-Platform contributors"
#define RepoRoot AddBackslash(SourcePath) + "..\.."

[Setup]
AppId={{E0E2F657-5D52-4E1D-9F89-5AC12E19321E}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher={#AppPublisher}
AppPublisherURL=https://github.com/gabk9/attack-shark-x11-cross-platform
DefaultDirName={localappdata}\Programs\Attack Shark X11
DefaultGroupName={#AppName}
UninstallDisplayIcon={app}\attack-shark-x11.exe
SetupIconFile={#RepoRoot}\packaging\windows\icons\shark.ico
OutputDir={#RepoRoot}\dist\windows
OutputBaseFilename=AttackSharkX11-{#AppVersion}-Setup
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Additional shortcuts:"

[Files]
Source: "{#RepoRoot}\dist\windows\portable\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\attack-shark-x11.exe"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\attack-shark-x11.exe"; Tasks: desktopicon
