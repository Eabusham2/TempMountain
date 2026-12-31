; Installer. Build with: ISCC /DAppVersion=1.0.0 /DExe=<path to TempMountain.exe> /DOut=<folder> TempMountain.iss
[Setup]
AppId={{8DCA799F-39F7-40AE-9A63-6210E3352D1D}
AppName=TempMountain
AppVersion={#AppVersion}
AppVerName=TempMountain {#AppVersion}
AppPublisher=Eabusham2
AppPublisherURL=https://github.com/Eabusham2/TempMountain
AppSupportURL=https://github.com/Eabusham2/TempMountain/issues
AppUpdatesURL=https://github.com/Eabusham2/TempMountain/releases
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\TempMountain
DisableProgramGroupPage=yes
DisableDirPage=auto
LicenseFile=..\LICENSE
PrivilegesRequired=admin
MinVersion=10.0.17763
#if Ver >= 0x06030000
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
#else
ArchitecturesAllowed=x64
ArchitecturesInstallIn64BitMode=x64
#endif
SetupIconFile=..\src\app.ico
UninstallDisplayIcon={app}\TempMountain.exe
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
; An open TempMountain saves its data and closes before its file is replaced.
CloseApplications=force
RestartApplications=no
OutputDir={#Out}
OutputBaseFilename=TempMountain-{#AppVersion}-windows-x64-setup

[Tasks]
Name: desktopicon; Description: "Add a desktop shortcut"; Flags: unchecked

[Files]
Source: "{#Exe}"; DestDir: "{app}"; DestName: "TempMountain.exe"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "..\THIRD-PARTY.txt"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\TempMountain"; Filename: "{app}\TempMountain.exe"
Name: "{autodesktop}\TempMountain"; Filename: "{app}\TempMountain.exe"; Tasks: desktopicon

[Run]
; Through the shell, so it runs as the person who started Setup.
Filename: "{app}\TempMountain.exe"; Description: "Open TempMountain"; Flags: nowait postinstall skipifsilent shellexec

[Code]
// Asks an open TempMountain to close, which saves its data, then makes sure.
procedure CurUninstallStepChanged(Step: TUninstallStep);
var
  Code: Integer;
begin
  if Step = usUninstall then
  begin
    Exec(ExpandConstant('{sys}\taskkill.exe'), '/im TempMountain.exe', '', SW_HIDE, ewWaitUntilTerminated, Code);
    if Code = 0 then Sleep(1500);
    Exec(ExpandConstant('{sys}\taskkill.exe'), '/f /im TempMountain.exe', '', SW_HIDE, ewWaitUntilTerminated, Code);
    if Code = 0 then Sleep(500);
  end;
end;
