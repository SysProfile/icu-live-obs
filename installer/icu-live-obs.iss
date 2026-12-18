; SPDX-License-Identifier: GPL-2.0-or-later
; Copyright (C) 2026 SysProfile
;
; Instalador del plugin ICU.Live para OBS (Windows x64). Se compila con Inno Setup 6 después de build.ps1:
;   ISCC.exe /DAppVersion=1.0.0 installer\icu-live-obs.iss
; Deja el plugin en C:\ProgramData\obs-studio\plugins\icu-live, la carpeta de plugins que OBS 30 o posterior
; lee para todos los usuarios, y agrega «ICU.Live para OBS» a Agregar o quitar programas.

#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif

[Setup]
AppId={{5B7D2C4E-8F1A-4C3B-9E6D-1A2B3C4D5E6F}
AppName=ICU.Live para OBS
AppVersion={#AppVersion}
AppVerName=ICU.Live para OBS {#AppVersion}
AppPublisher=SysProfile
AppPublisherURL=https://github.com/SysProfile/icu-live-obs
AppSupportURL=https://github.com/SysProfile/icu-live-obs/issues
DefaultDirName={commonappdata}\obs-studio\plugins\icu-live
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir=..\build\installer
OutputBaseFilename=ICU.Live-OBS-{#AppVersion}-Instalador
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayName=ICU.Live para OBS
; Ícono de ICU.Live en el instalador y en Aplicaciones instaladas (Sergio, 18/12/2026)
SetupIconFile=icu-live.ico
UninstallDisplayIcon={app}\icu-live.ico
VersionInfoVersion={#AppVersion}
VersionInfoDescription=Instalador de ICU.Live para OBS

[Languages]
Name: "es"; MessagesFile: "compiler:Languages\Spanish.isl"

[Messages]
es.WelcomeLabel2=Este programa agrega a OBS Studio la fuente «ICU.Live», con los datos en vivo de tu canal (espectadores, chat, encuestas, metas…).%n%nCerrá OBS antes de seguir.
es.FinishedLabel=Listo. Abrí OBS Studio y, en Fuentes, tocá «+» y elegí «ICU.Live». Pegá la clave de la consulta que creás en el panel de ICU.Live (Integración > Conexión API).

[Files]
Source: "..\build\icu-live\bin\64bit\icu-live.dll"; DestDir: "{app}\bin\64bit"; Flags: ignoreversion
Source: "..\build\icu-live\data\templates\*.json"; DestDir: "{app}\data\templates"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "icu-live.ico"; DestDir: "{app}"; Flags: ignoreversion

[UninstallDelete]
Type: dirifempty; Name: "{app}\data\templates"
Type: dirifempty; Name: "{app}\data"
Type: dirifempty; Name: "{app}\bin\64bit"
Type: dirifempty; Name: "{app}\bin"
Type: dirifempty; Name: "{app}"

[Code]
function ObsRunning(): Boolean;
var
  Wmi, Res: Variant;
begin
  Result := False;
  try
    Wmi := CreateOleObject('WbemScripting.SWbemLocator');
    Res := Wmi.ConnectServer('.', 'root\CIMV2').ExecQuery('SELECT ProcessId FROM Win32_Process WHERE Name = ''obs64.exe''');
    Result := Res.Count > 0;
  except
  end;
end;

function ObsInstalled(): Boolean;
begin
  Result := RegKeyExists(HKLM64, 'SOFTWARE\OBS Studio') or RegKeyExists(HKLM32, 'SOFTWARE\OBS Studio') or
            DirExists(ExpandConstant('{commonpf64}\obs-studio'));
end;

function InitializeSetup(): Boolean;
begin
  Result := True;
  if not ObsInstalled() then
    if SuppressibleMsgBox('No encontramos OBS Studio en esta PC. El plugin funciona con OBS Studio 30 o posterior (obsproject.com).' + #13#10#13#10 +
         '¿Querés instalarlo igual?', mbConfirmation, MB_YESNO, IDYES) = IDNO then
    begin
      Result := False;
      exit;
    end;
  while ObsRunning() do
    if SuppressibleMsgBox('OBS Studio está abierto. Cerralo y tocá Reintentar.', mbError, MB_RETRYCANCEL, IDCANCEL) = IDCANCEL then
    begin
      Result := False;
      exit;
    end;
end;

function InitializeUninstall(): Boolean;
begin
  Result := True;
  while ObsRunning() do
    if SuppressibleMsgBox('OBS Studio está abierto. Cerralo y tocá Reintentar.', mbError, MB_RETRYCANCEL, IDCANCEL) = IDCANCEL then
    begin
      Result := False;
      exit;
    end;
end;
