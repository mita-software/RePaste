#ifndef AppVersion
  #define AppVersion "0.0.19"
#endif
#ifndef StageDir
  #error StageDir must be provided by scripts/build-installer.ps1
#endif
#ifndef InstallerDir
  #error InstallerDir must be provided by scripts/build-installer.ps1
#endif

[Setup]
AppId={{E536F59A-9A69-4CA7-A0DB-80E9C3A5B52C}
AppName=RePaste
AppVersion={#AppVersion}
AppPublisher=RePaste
DefaultDirName={localappdata}\Programs\RePaste
DisableDirPage=yes
UsePreviousAppDir=no
DefaultGroupName=RePaste
DisableProgramGroupPage=yes
DisableWelcomePage=yes
DisableReadyPage=yes
DisableStartupPrompt=yes
PrivilegesRequired=lowest
MinVersion=10.0.22000
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
AppMutex=Local\RePastePhase0Prototype
CloseApplications=no
RestartApplications=no
UninstallDisplayIcon={app}\RePaste.exe
SetupIconFile=..\src\RePaste.ico
OutputDir={#InstallerDir}
OutputBaseFilename=RePaste-Setup-x64
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; Flags: unchecked
Name: "startup"; Description: "Start RePaste with Windows"; Flags: unchecked

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{userprograms}\RePaste"; Filename: "{app}\RePaste.exe"; WorkingDir: "{app}"
Name: "{userdesktop}\RePaste"; Filename: "{app}\RePaste.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "RePaste"; ValueData: """{app}\RePaste.exe"""; Tasks: startup; Flags: uninsdeletevalue

[Run]
Filename: "{app}\RePaste.exe"; WorkingDir: "{app}"; Description: "Launch RePaste"; Flags: nowait postinstall skipifsilent

[Code]
const
  RunKey = 'Software\Microsoft\Windows\CurrentVersion\Run';
  RunName = 'RePaste';
  SettingsKey = 'Software\RePaste';

var
  TasksInitialized: Boolean;
  RemoveData: Boolean;

procedure CurPageChanged(CurPageID: Integer);
var
  Tasks: String;
begin
  if (CurPageID = wpSelectTasks) and not TasksInitialized then
  begin
    TasksInitialized := True;
    Tasks := '';
    if FileExists(ExpandConstant('{userdesktop}\RePaste.lnk')) then
      Tasks := 'desktopicon';
    if RegValueExists(HKCU, RunKey, RunName) then
    begin
      if Tasks <> '' then Tasks := Tasks + ',';
      Tasks := Tasks + 'startup';
    end;
    WizardSelectTasks(Tasks);
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if CompareText(ExpandConstant('{app}'),
     ExpandConstant('{localappdata}\Programs\RePaste')) <> 0 then
    Result := 'RePaste must be installed in its dedicated per-user folder.'
  else if CheckForMutexes('Local\RePastePhase0Prototype') then
    Result := 'Exit RePaste from its system tray, then retry installation.';
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
  begin
    if not WizardIsTaskSelected('desktopicon') then
      DeleteFile(ExpandConstant('{userdesktop}\RePaste.lnk'));
    if not WizardIsTaskSelected('startup') and not WizardSilent then
      if RegValueExists(HKCU, RunKey, RunName) then
        if not RegDeleteValue(HKCU, RunKey, RunName) then
          MsgBox('Could not remove the startup entry. Check Settings in RePaste.',
            mbError, MB_OK);
  end;
end;

function DeleteKnownDataFile(const Name: String): Boolean;
var
  Path: String;
begin
  Path := ExpandConstant('{localappdata}\RePaste\') + Name;
  Result := not FileExists(Path) or DeleteFile(Path);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Startup: String;
  DataOK: Boolean;
begin
  if CurUninstallStep = usUninstall then
  begin
    RemoveData := False;
    if not UninstallSilent then
      RemoveData := MsgBox(
        'Also delete local RePaste history, AI prompts, attachments, secrets and settings?' +
        #13#10#13#10 + 'Choose No to preserve your data. External backups will not be deleted.',
        mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES;
  end;
  if CurUninstallStep = usPostUninstall then
  begin
    { Remove an installed startup entry even if it was enabled in the app
      after installation. Do not touch an unrelated development path. }
    if RegQueryStringValue(HKCU, RunKey, RunName, Startup) then
      if CompareText(Startup, '"' + ExpandConstant('{app}\RePaste.exe') + '"') = 0 then
        RegDeleteValue(HKCU, RunKey, RunName);

    if RemoveData then
    begin
      DataOK := DeleteKnownDataFile('history.dpapi');
      if not DeleteKnownDataFile('history.dpapi.tmp') then DataOK := False;
      if not DeleteKnownDataFile('prompts.dpapi') then DataOK := False;
      if not DeleteKnownDataFile('prompts.dpapi.tmp') then DataOK := False;
      if not DeleteKnownDataFile('recent.dpapi') then DataOK := False;
      if not DeleteKnownDataFile('recent.dpapi.tmp') then DataOK := False;
      if not DeleteKnownDataFile('vault.dpapi') then DataOK := False;
      if not DeleteKnownDataFile('vault.dpapi.tmp') then DataOK := False;
      if not DeleteKnownDataFile('restore.undo.dpapi') then DataOK := False;
      if not DeleteKnownDataFile('restore.undo.dpapi.tmp') then DataOK := False;
      if RegKeyExists(HKCU, SettingsKey) then
        if not RegDeleteKeyIncludingSubkeys(HKCU, SettingsKey) then DataOK := False;
      { Do not recursively delete the user-data directory: it may contain
        user-saved backups or other files. Public emoji artwork is not secret. }
      if not DataOK then
        MsgBox('Some RePaste data or settings could not be deleted.', mbError, MB_OK);
    end;
  end;
end;
