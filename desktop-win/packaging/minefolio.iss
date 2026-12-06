#ifndef AppVersion
  #define AppVersion "1.6.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\build\Release"
#endif
#ifndef OutDir
  #define OutDir "..\dist"
#endif

[Setup]
AppId={{8F54A3E1-9F42-4B73-9C4D-1A8E3D2E5160}
AppName=Minefolio
AppVersion={#AppVersion}
AppPublisher=Minefolio
DefaultDirName={autopf}\Minefolio
DefaultGroupName=Minefolio
AllowNoIcons=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutDir}
OutputBaseFilename=minefolio-desktop-windows-x86_64-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
SetupIconFile=..\..\frontend\public\favicon.ico
UninstallDisplayIcon={app}\minefolio-desktop.exe

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "{#SourceDir}\minefolio-desktop.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\WebView2Loader.dll"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\Minefolio"; Filename: "{app}\minefolio-desktop.exe"
Name: "{group}\Uninstall Minefolio"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Minefolio"; Filename: "{app}\minefolio-desktop.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\minefolio-desktop.exe"; Description: "{cm:LaunchProgram,Minefolio}"; Flags: nowait postinstall skipifsilent
