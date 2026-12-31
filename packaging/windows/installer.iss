; DMC Native Reader for Windows: an installer for the current user, no admin
; rights. iscc /DVersion=1.1.0 /DStage=<folder with the files> /DOut=<folder>
#ifndef Version
  #error Version is missing
#endif

[Setup]
AppId={{7E0B7C36-3C0E-4D0B-9A43-6D3C2B1F5A11}
AppName=DMC Native Reader
AppVersion={#Version}
AppPublisher=VrUaCom
AppPublisherURL=https://github.com/VrUaCom/DMC-Native-Reader
DefaultDirName={autopf}\DMC Native Reader
DefaultGroupName=DMC Native Reader
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir={#Out}
OutputBaseFilename=DMC-Native-Reader-Windows-v{#Version}-setup
SetupIconFile=reader.ico
UninstallDisplayIcon={app}\DMC-Native-Reader.exe
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=yes
CloseApplications=yes

[Languages]
; The terms are shown and agreed to before anything is installed.
Name: "english"; MessagesFile: "compiler:Default.isl"; LicenseFile: "..\..\TERMS.md"
Name: "ukrainian"; MessagesFile: "compiler:Languages\Ukrainian.isl"; LicenseFile: "..\..\TERMS.uk.md"
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"; LicenseFile: "..\..\TERMS.md"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#Stage}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{group}\DMC Native Reader"; Filename: "{app}\DMC-Native-Reader.exe"
Name: "{autodesktop}\DMC Native Reader"; Filename: "{app}\DMC-Native-Reader.exe"; Tasks: desktopicon

; In "Open with" for the game's files; no file type loses the program it has now.
[Registry]
Root: HKA; Subkey: "Software\Classes\DMCNativeReader.Resource"; ValueType: string; ValueData: "DMC3 resource"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\DMCNativeReader.Resource\DefaultIcon"; ValueType: string; ValueData: "{app}\DMC-Native-Reader.exe,0"
Root: HKA; Subkey: "Software\Classes\DMCNativeReader.Resource\shell\open\command"; ValueType: string; ValueData: """{app}\DMC-Native-Reader.exe"" ""%1"""
Root: HKA; Subkey: "Software\Classes\.pac\OpenWithProgids"; ValueType: string; ValueName: "DMCNativeReader.Resource"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.mod\OpenWithProgids"; ValueType: string; ValueName: "DMCNativeReader.Resource"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.scm\OpenWithProgids"; ValueType: string; ValueName: "DMCNativeReader.Resource"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.ptx\OpenWithProgids"; ValueType: string; ValueName: "DMCNativeReader.Resource"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.dds\OpenWithProgids"; ValueType: string; ValueName: "DMCNativeReader.Resource"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.mot\OpenWithProgids"; ValueType: string; ValueName: "DMCNativeReader.Resource"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.lig\OpenWithProgids"; ValueType: string; ValueName: "DMCNativeReader.Resource"; Flags: uninsdeletevalue

[Run]
Filename: "{app}\DMC-Native-Reader.exe"; Description: "{cm:LaunchProgram,DMC Native Reader}"; Flags: nowait postinstall skipifsilent
