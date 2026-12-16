; Installeur Windows de BAL — La Boîte A Live (Inno Setup 6)
; Compilation :  ISCC.exe /DAppVersion=1.0.0 /DBuildDir="..\..\build\BAL_artefacts\Release" BAL.iss

#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif
#ifndef BuildDir
  #define BuildDir "..\..\build\BAL_artefacts\Release"
#endif
#define AppExe "La Boite A Live.exe"

[Setup]
AppId={{6E0B5C1A-3F4D-4B6E-9A51-BA1B0A11FE01}
AppName=La Boîte A Live (BAL)
AppVersion={#AppVersion}
AppVerName=La Boîte A Live {#AppVersion}
AppPublisher=BAL Audio
DefaultDirName={autopf}\BAL
DefaultGroupName=La Boîte A Live
OutputDir=..\..\dist
OutputBaseFilename=BAL-{#AppVersion}-Windows-x64-Setup
SetupIconFile=..\..\Resources\icon.ico
UninstallDisplayIcon={app}\{#AppExe}
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=yes
PrivilegesRequiredOverridesAllowed=dialog
DisableProgramGroupPage=yes
MinVersion=10.0

[Languages]
Name: "french"; MessagesFile: "compiler:Languages\French.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "assoc"; Description: "Ouvrir les sessions .bal avec BAL"; GroupDescription: "Associations :"
Name: "firewall"; Description: "Télécommande (téléphone / tablette) : autoriser BAL dans le pare-feu Windows"; GroupDescription: "Réseau :"

[Files]
Source: "{#BuildDir}\{#AppExe}"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\..\README.md"; DestDir: "{app}"; DestName: "LISEZMOI.md"; Flags: ignoreversion
Source: "..\..\Examples\Demo_Concert.bal"; DestDir: "{userdocs}\BAL"; Flags: onlyifdoesntexist skipifsourcedoesntexist

[Icons]
Name: "{autoprograms}\La Boîte A Live"; Filename: "{app}\{#AppExe}"
Name: "{autodesktop}\La Boîte A Live"; Filename: "{app}\{#AppExe}"; Tasks: desktopicon

[Registry]
Root: HKA; Subkey: "Software\Classes\.bal"; ValueType: string; ValueName: ""; ValueData: "BAL.Session"; Flags: uninsdeletevalue; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\BAL.Session"; ValueType: string; ValueName: ""; ValueData: "Session BAL"; Flags: uninsdeletekey; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\BAL.Session\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\{#AppExe},0"; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\BAL.Session\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExe}"" ""%1"""; Tasks: assoc

[Run]
Filename: "netsh"; Parameters: "advfirewall firewall delete rule name=""BAL - La Boite A Live"""; Flags: runhidden shellexec waituntilterminated; Verb: "runas"; Tasks: firewall
Filename: "netsh"; Parameters: "advfirewall firewall add rule name=""BAL - La Boite A Live"" dir=in action=allow program=""{app}\{#AppExe}"" enable=yes profile=any"; Flags: runhidden shellexec waituntilterminated; Verb: "runas"; Tasks: firewall
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,La Boîte A Live}"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "netsh"; Parameters: "advfirewall firewall delete rule name=""BAL - La Boite A Live"""; Flags: runhidden shellexec waituntilterminated; Verb: "runas"; RunOnceId: "BALFirewall"
