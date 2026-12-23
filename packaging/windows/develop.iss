; SPDX-License-Identifier: GPL-3.0-or-later
[Setup]
AppId=CaillouMalade.Develop
AppName=Develop
AppVersion={#Version}
AppPublisher=CaillouMalade
AppPublisherURL=https://github.com/CaillouMalade/Develop
DefaultDirName={localappdata}\Programs\Develop
DisableDirPage=yes
UsePreviousAppDir=no
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
UninstallFilesDir={localappdata}\DevelopInstaller
UninstallDisplayIcon={app}\bin\Develop.exe
OutputDir={#Dest}
OutputBaseFilename=Develop-{#Version}-windows-x64-setup
Compression=lzma2
SolidCompression=yes
LicenseFile={#Payload}\LICENSE

[Files]
Source: "{#Payload}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{userprograms}\Develop"; Filename: "{app}\bin\Develop.exe"; WorkingDir: "{app}\bin"
