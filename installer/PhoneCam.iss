; PhoneCam.iss - Inno Setup script for the PhoneCam Windows installer.
; Produces a single PhoneCam-Setup.exe that installs the virtual camera,
; registers it with Windows, adds a firewall rule, and creates shortcuts.
;
; Build:  "C:\Program Files (x86)\Inno Setup 6\ISCC.exe" installer\PhoneCam.iss
; (Paths below are relative to this .iss file's folder.)

#define AppName "PhoneCam Virtual Camera"
#define AppVersion "1.0.0"
#define AppPublisher "ScSyn"
#define ReleaseDir "..\desktop\windows\build\Release"

[Setup]
AppId={{7C2E9B84-3D5A-4F71-9E2C-A1B2C3D4E5F6}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher={#AppPublisher}
DefaultDirName={autopf}\PhoneCam
DefaultGroupName=PhoneCam
DisableProgramGroupPage=yes
UninstallDisplayName={#AppName}
UninstallDisplayIcon={app}\phonecam-receiver.exe
OutputDir=..\dist
OutputBaseFilename=PhoneCam-Setup
Compression=lzma2/max
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
WizardStyle=modern

[Files]
Source: "{#ReleaseDir}\phonecam-receiver.exe";        DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\phonecam-mf-source.dll";        DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\phonecam-camera-verifier.exe";  DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\av*.dll";                       DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\sw*.dll";                       DestDir: "{app}"; Flags: ignoreversion
Source: "Launch-PhoneCam.ps1";                         DestDir: "{app}"; Flags: ignoreversion
; App-local VC++ runtime so the FFmpeg DLLs load without the redistributable.
Source: "vcredist\*.dll";                              DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist

[Icons]
Name: "{group}\Start PhoneCam"; Filename: "powershell.exe"; \
  Parameters: "-ExecutionPolicy Bypass -File ""{app}\Launch-PhoneCam.ps1"""; \
  WorkingDir: "{app}"; IconFilename: "{app}\phonecam-receiver.exe"; \
  Comment: "Stream your phone into the PhoneCam Virtual Camera"
Name: "{group}\Uninstall PhoneCam"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Start PhoneCam"; Filename: "powershell.exe"; \
  Parameters: "-ExecutionPolicy Bypass -File ""{app}\Launch-PhoneCam.ps1"""; \
  WorkingDir: "{app}"; IconFilename: "{app}\phonecam-receiver.exe"; Tasks: desktopicon

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"

[Run]
; Allow the receiver through the Windows firewall (all profiles).
Filename: "netsh"; \
  Parameters: "advfirewall firewall add rule name=""PhoneCam Receiver"" dir=in action=allow program=""{app}\phonecam-receiver.exe"" enable=yes profile=any"; \
  Flags: runhidden; StatusMsg: "Configuring firewall..."
; Register the Media Foundation virtual camera (already elevated).
Filename: "{app}\phonecam-receiver.exe"; Parameters: "--install-virtual-camera"; \
  Flags: runhidden waituntilterminated; StatusMsg: "Registering PhoneCam Virtual Camera..."

[UninstallRun]
; Unregister the virtual camera before files are removed.
Filename: "{app}\phonecam-receiver.exe"; Parameters: "--remove-virtual-camera"; \
  Flags: runhidden waituntilterminated; RunOnceId: "RemoveVCam"
Filename: "netsh"; \
  Parameters: "advfirewall firewall delete rule name=""PhoneCam Receiver"""; \
  Flags: runhidden; RunOnceId: "RemoveFwRule"

[UninstallDelete]
Type: filesandordirs; Name: "{commonappdata}\PhoneCam"
