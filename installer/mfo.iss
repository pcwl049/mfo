; MFO per-user Windows installer. Build via build.ps1.
#ifndef AppVersion
  #error "AppVersion must come from the project's CMakeLists.txt."
#endif
#ifndef ReleaseDir
  #error "Missing ReleaseDir."
#endif
#ifndef RedistDir
  #error "Missing RedistDir."
#endif
#ifdef IsolatedTest
  #define ProductId "MFO.pcwl049.InstallerTest"
  #define ProductName "MFO Installer Test"
  #define ProductFolder "MFO Installer Test"
  #define OutputSuffix "-TEST"
#else
  #define ProductId "MFO.pcwl049.Desktop"
  #define ProductName "风弦 MFO"
  #define ProductFolder "MFO"
  #define OutputSuffix ""
#endif

[Setup]
AppId={#ProductId}
AppName={#ProductName}
AppVersion={#AppVersion}
AppPublisher=pcwl049
VersionInfoVersion={#AppVersion}.0
VersionInfoProductName={#ProductName}
VersionInfoDescription={#ProductName} Setup
DefaultDirName={code:DefaultInstallDir}
DefaultGroupName={#ProductName}
AllowNoIcons=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
UsePreviousAppDir=yes
DisableProgramGroupPage=yes
WizardStyle=modern
SetupIconFile=..\resources\mfo.ico
UninstallDisplayIcon={app}\mfo.exe
OutputBaseFilename=MFO-Setup-{#AppVersion}-x64{#OutputSuffix}
Compression=lzma2
SolidCompression=yes
CloseApplications=yes
CloseApplicationsFilter=mfo.exe,mfo-backend.exe,mfo-modules.exe
RestartApplications=no
SetupMutex={#ProductId}.Setup

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "chinesesimplified"; MessagesFile: "languages\ChineseSimplified.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Dirs]
; Inno removes this directory on uninstall only if empty.
Name: "{app}\modules"

[Files]
Source: "{#ReleaseDir}\mfo.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\mfo-backend.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\mfo-modules.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\themes\*"; DestDir: "{app}\themes"; Flags: ignoreversion recursesubdirs
Source: "{#ReleaseDir}\assets\*"; DestDir: "{app}\assets"; Flags: ignoreversion recursesubdirs
Source: "{#ReleaseDir}\licenses\*"; DestDir: "{app}\licenses"; Flags: ignoreversion recursesubdirs
Source: "notices\*"; DestDir: "{app}\licenses\third-party"; Flags: ignoreversion
Source: "..\resources\mfo.ico"; DestDir: "{app}\resources"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion
; These files install alongside our executables, never into System32.
Source: "{#RedistDir}\msvcp140*.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#RedistDir}\vcruntime140*.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#RedistDir}\concrt140.dll"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist
Source: "{#RedistDir}\vccorlib140.dll"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist

[Icons]
#ifdef IsolatedTest
Name: "{app}\test-shortcuts\Start Menu\{#ProductName}"; Filename: "{app}\mfo.exe"; WorkingDir: "{app}"
Name: "{app}\test-shortcuts\Desktop\{#ProductName}"; Filename: "{app}\mfo.exe"; WorkingDir: "{app}"; Tasks: desktopicon
#else
Name: "{group}\{#ProductName}"; Filename: "{app}\mfo.exe"; WorkingDir: "{app}"
Name: "{userdesktop}\{#ProductName}"; Filename: "{app}\mfo.exe"; WorkingDir: "{app}"; Tasks: desktopicon

#endif

[Run]
Filename: "{app}\mfo.exe"; WorkingDir: "{app}"; Description: "{cm:LaunchProgram,{#ProductName}}"; Flags: postinstall nowait skipifsilent; Check: OfferLaunch
Filename: "{app}\mfo.exe"; WorkingDir: "{app}"; Flags: nowait; Check: RelaunchAfterUpdate

[Code]
var
  ExistingUpdate: Boolean;

function WindowsDriveType(Root: String): Integer;
  external 'GetDriveTypeW@kernel32.dll stdcall';

function DefaultInstallDir(Param: String): String;
var
  SystemDrive, Root: String;
  Letter: Integer;
begin
  SystemDrive := ExtractFileDrive(ExpandConstant('{win}'));
  if (CompareText(SystemDrive, 'E:') <> 0) and (WindowsDriveType('E:\') = 3) then
  begin
    Result := 'E:\Program Files\{#ProductFolder}';
    Exit;
  end;
  for Letter := Ord('D') to Ord('Z') do
  begin
    Root := Chr(Letter) + ':\';
    if (CompareText(ExtractFileDrive(Root), SystemDrive) <> 0) and
       (WindowsDriveType(Root) = 3) then
    begin
      Result := Root + 'Program Files\{#ProductFolder}';
      Exit;
    end;
  end;
  { With no eligible fixed drive, Setup must not silently choose C:. }
  if CompareText(SystemDrive, 'E:') = 0 then
    Result := 'D:\Program Files\{#ProductFolder}'
  else
    Result := 'E:\Program Files\{#ProductFolder}';
end;

function HasSwitch(const Value: String): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), Value) = 0 then
    begin
      Result := True;
      Exit;
    end;
end;

function InitializeSetup(): Boolean;
begin
  ExistingUpdate := HasSwitch('/UPDATE') and RegKeyExists(HKCU64,
    'Software\Microsoft\Windows\CurrentVersion\Uninstall\{#ProductId}_is1');
  Result := True;
end;

function OfferLaunch(): Boolean;
begin
  Result := (not ExistingUpdate) and (not HasSwitch('/NOAPPSTART'));
end;

function RelaunchAfterUpdate(): Boolean;
begin
  Result := ExistingUpdate and (not HasSwitch('/NOAPPSTART'));
end;
