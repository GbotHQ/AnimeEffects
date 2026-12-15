;Run this from folder where AnimeEffects is compiled, you should deploy into a folder called "AnimeEffectsWin"
;Structure should be: AnimeEffects/Compiled/AnimeEffectsWin

#define MyAppName "AnimeEffects"
#define MyAppVersion "1.7.1"
#define MyAppPublisher "AnimeEffectsDevs"
#define MyAppURL "https://animeeffectsdevs.github.io/"
#define MyAppExeName "AnimeEffects.exe"
#define MyAppAssocName MyAppName + " Project"
#define MyAppAssocExt ".anie"
#define MyAppAssocKey StringChange(MyAppAssocName, " ", "") + MyAppAssocExt

[Setup]
; NOTE: The value of AppId uniquely identifies this application. Do not use the same AppId value in installers for other applications.
; (To generate a new GUID, click Tools | Generate GUID inside the IDE.)
AppId={{3554C43A-AF65-4860-88B0-7BFCEB32AE72}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
;AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}
DefaultDirName={autopf}\{#MyAppName}
ChangesAssociations=yes
DisableProgramGroupPage=yes
LicenseFile=..\LICENSE
; Uncomment the following line to run in non administrative install mode (install for current user only.)
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputBaseFilename=AnimeEffectsWin
SetupIconFile=..\dist\AnimeEffects.ico
Compression=lzma
SolidCompression=yes
WizardStyle=modern
ArchitecturesInstallIn64BitMode=x64compatible

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked


[Files]
Source: "AnimeEffects-Win\*"; DestDir: "{app}"; Excludes: "AnieThumbnail.dll"; Flags: ignoreversion recursesubdirs createallsubdirs
; Explorer can hold the shell extension DLL while it is registered. restartreplace
; asks Inno Setup to schedule the swap on reboot when the file is locked.
Source: "AnimeEffects-Win\AnieThumbnail.dll"; DestDir: "{app}"; Flags: ignoreversion restartreplace
; NOTE: Don't use "Flags: ignoreversion" on any shared system files

[Registry]
Root: HKA; Subkey: "Software\Classes\{#MyAppAssocExt}\OpenWithProgids"; ValueType: string; ValueName: "{#MyAppAssocKey}"; ValueData: ""; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\{#MyAppAssocKey}"; ValueType: string; ValueName: ""; ValueData: "{#MyAppAssocName}"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\{#MyAppAssocKey}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\{#MyAppExeName},0"
Root: HKA; Subkey: "Software\Classes\{#MyAppAssocKey}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKA; Subkey: "Software\Classes\Applications\{#MyAppExeName}\SupportedTypes"; ValueType: string; ValueName: ".anie"; ValueData: ""

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\vc_redist.x64.exe"; Parameters: "/install /quiet /norestart"; StatusMsg: "Installing Visual C++ Redistributables..."; Flags: waituntilterminated; Check: FileExists(ExpandConstant('{app}\vc_redist.x64.exe'))
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent

[Code]
const
  SHCNE_ASSOCCHANGED = $08000000;
  SHCNF_IDLIST = $0000;

procedure SHChangeNotify(wEventId: LongWord; uFlags: LongWord; dwItem1, dwItem2: LongWord);
  external 'SHChangeNotify@shell32.dll stdcall';

function RunRegSvr32(const ADll: String; AUnregister: Boolean): Boolean;
var
  Params: String;
  ResultCode: Integer;
begin
  Params := '/s ';
  if AUnregister then
    Params := Params + '/u ';
  // A per-user install must register under HKCU (DllInstall('user')); an
  // all-users install registers the same DLL under HKCR. /n is required so
  // regsvr32 calls ONLY DllInstall: without it it also calls
  // DllRegisterServer/DllUnregisterServer and touches HKCR/HKLM.
  if not IsAdminInstallMode then
    Params := Params + '/n /i:user ';
  Params := Params + '"' + ADll + '"';
  Result := Exec(ExpandConstant('{win}\System32\regsvr32.exe'), Params, '',
                 SW_HIDE, ewWaitUntilTerminated, ResultCode) and (ResultCode = 0);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Provider: String;
begin
  if CurStep = ssPostInstall then
  begin
    Provider := ExpandConstant('{app}\AnieThumbnail.dll');
    if FileExists(Provider) then
    begin
      if not RunRegSvr32(Provider, False) then
        MsgBox('Registering the .anie Explorer thumbnail provider failed.' + #13#10 +
               'Explorer will not show thumbnails until AnieThumbnail.dll is registered.',
               mbError, MB_OK);
      SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, 0, 0);
    end;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Provider: String;
begin
  if CurUninstallStep = usUninstall then
  begin
    Provider := ExpandConstant('{app}\AnieThumbnail.dll');
    if FileExists(Provider) then
      RunRegSvr32(Provider, True);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, 0, 0);
  end;
end;
