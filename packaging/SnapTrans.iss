; Inno Setup script for SnapTrans (Windows). Version injected by CI: /DMyAppVersion=x.y.z
#ifndef MyAppVersion
  #define MyAppVersion "1.0.0"
#endif
[Setup]
AppId={{8F3B2C4A-9D1E-4A6B-8C2D-5E7F0A1B3C4D}
AppName=SnapTrans
AppVersion={#MyAppVersion}
DefaultDirName={autopf}\SnapTrans
DefaultGroupName=SnapTrans
PrivilegesRequired=lowest
OutputBaseFilename=SnapTrans-{#MyAppVersion}-windows-x64-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式"; Flags: unchecked
[Files]
Source: "..\dist\windows\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion
[Icons]
Name: "{group}\SnapTrans"; Filename: "{app}\SnapTrans.exe"
Name: "{autodesktop}\SnapTrans"; Filename: "{app}\SnapTrans.exe"; Tasks: desktopicon
[Run]
Filename: "{app}\SnapTrans.exe"; Description: "启动 SnapTrans"; Flags: nowait postinstall skipifsilent
