#define MyAppName "PLAYLINK Receiver"
#define MyAppVersion "0.5.0"
#define MyAppPublisher "PLAYLINK"
#define StageDir "stage"

[Setup]
AppId={{7A1C7C91-7A1E-4C43-9E91-5F1A2B3C4D5E}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\PLAYLINK Receiver
DefaultGroupName=PLAYLINK Receiver
OutputDir=output
OutputBaseFilename=PLAYLINK-Receiver-Setup-{#MyAppVersion}-x64
ArchitecturesInstallIn64BitMode=x64compatible
ArchitecturesAllowed=x64compatible
PrivilegesRequired=admin
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\PlaylinkReceiver.exe

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Additional shortcuts:"; Flags: unchecked

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\PLAYLINK Receiver"; Filename: "{app}\PlaylinkReceiver.exe"
Name: "{autodesktop}\PLAYLINK Receiver"; Filename: "{app}\PlaylinkReceiver.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\PlaylinkReceiver.exe"; Description: "Launch PLAYLINK Receiver"; Flags: postinstall nowait skipifsilent
