# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 SysProfile
# Compila el plugin ICU.Live para OBS (Windows x64) sin la plantilla de CMake:
#   - encabezados de libobs: deps\obs-studio-<versión>\libobs (del código de OBS) y deps\gen\obsconfig.h
#   - deps\lib\obs.lib: generada desde el obs.dll instalado (dumpbin /exports + lib /def)
# Resultado: build\icu-live\bin\64bit\icu-live.dll y build\icu-live\data (se copia a C:\ProgramData\obs-studio\plugins)
param([switch]$Install)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -prerelease -products * -property installationPath
$libobs = (Get-ChildItem "$root\deps" -Directory -Filter 'obs-studio-*' | Select-Object -First 1).FullName + '\libobs'
$out = "$root\build\icu-live"
New-Item -ItemType Directory -Force "$out\bin\64bit", "$root\build\obj" | Out-Null

$cl = "cl /nologo /LD /O2 /MD /EHsc /std:c++17 /utf-8 /W3 /DUNICODE /D_UNICODE /I`"$libobs`" /I`"$root\deps\gen`"" +
  " /Fo`"$root\build\obj\\`" `"$root\src\icu-live-source.cpp`" `"$root\src\gt-import.cpp`"" +
  " /link /IMPLIB:`"$root\build\obj\icu-live.lib`" /OUT:`"$out\bin\64bit\icu-live.dll`" `"$root\deps\lib\obs.lib`" winhttp.lib d2d1.lib dwrite.lib windowscodecs.lib ole32.lib crypt32.lib shlwapi.lib xmllite.lib shell32.lib user32.lib advapi32.lib"
$cmd = "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && $cl"
# Por un .cmd: pasarle a cmd /c rutas con espacios entre comillas desde PowerShell las rompe
$bat = "$root\build\compile.cmd"
Set-Content -Encoding oem $bat "@echo off`r`n$cmd`r`n"
cmd /c $bat
if ($LASTEXITCODE -ne 0) { throw "No compiló" }
Remove-Item "$out\data" -Recurse -Force -ErrorAction SilentlyContinue
Copy-Item "$root\data" "$out\data" -Recurse
Get-ChildItem "$out\bin\64bit" -Exclude icu-live.dll | Remove-Item -Force
"Listo: $out"

if ($Install) {
  $dest = 'C:\ProgramData\obs-studio\plugins\icu-live'
  New-Item -ItemType Directory -Force $dest | Out-Null
  Copy-Item "$out\*" $dest -Recurse -Force
  "Instalado en $dest"
}
