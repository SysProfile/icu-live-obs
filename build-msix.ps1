# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 SysProfile
# Arma el paquete MSIX de la Microsoft Store: la app ICU.Live para OBS con el plugin adentro (como ScoreCatch, la Store
# firma el paquete al publicarlo y lo actualiza sola). Pasos:
#   1) build.ps1: compila el plugin                               -> build\icu-live
#   2) dotnet publish de la app (Release, win-x64, .NET incluido)  -> build\msix\layout
#   3) el plugin y su versión                                     -> layout\plugin\icu-live, layout\plugin\version.txt
#   4) manifiesto (app\msix) + logos                              -> layout
#   5) makeappx                                                   -> build\msix\ICU.Live.OBS_X.Y.Z.0_x64.msix
# Uso:  .\build-msix.ps1            arma el .msix para subir en Partner Center (Paquetes)
#       .\build-msix.ps1 -Register  además lo registra en esta PC sin la Store (requiere el Modo desarrollador)
param([switch]$Register)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$makeappx = "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.26100.0\x64\makeappx.exe"
if (-not (Test-Path $makeappx)) { throw "Falta makeappx.exe del Windows SDK 10.0.26100: $makeappx" }

# La versión es una sola: la del .csproj, y el plugin tiene que decir la misma
$ver = ([xml](Get-Content "$root\app\IcuLiveObs.csproj" -Raw)).Project.PropertyGroup.Version | Where-Object { $_ } | Select-Object -First 1
$src = Get-Content "$root\src\icu-live-source.cpp" -Raw
if ($src -notmatch '#define ICU_PLUGIN_VERSION "([^"]+)"' -or $Matches[1] -ne $ver) { throw "La versión del plugin ($($Matches[1])) no es la de la app ($ver)" }
. "$root\app\msix\identity.ps1"

"=== 1/5  Plugin ==="
& "$root\build.ps1"

"=== 2/5  App (dotnet publish) ==="
$out = "$root\build\msix"
$layout = "$out\layout"
if (Test-Path $layout) { Remove-Item $layout -Recurse -Force }
dotnet publish "$root\app\IcuLiveObs.csproj" -c Release -r win-x64 --self-contained true -p:Platform=x64 -o $layout -nologo -v q
if ($LASTEXITCODE -ne 0) { throw "No se pudo publicar la app" }

"=== 3/5  Plugin dentro del paquete ==="
New-Item -ItemType Directory -Force "$layout\plugin" | Out-Null
Copy-Item "$root\build\icu-live" "$layout\plugin\icu-live" -Recurse
[IO.File]::WriteAllText("$layout\plugin\version.txt", $ver, (New-Object Text.UTF8Encoding $false))

"=== 4/5  Manifiesto y logos ==="
Copy-Item "$root\app\msix\Assets" "$layout\Assets" -Recurse
$m = (Get-Content "$root\app\msix\AppxManifest.template.xml" -Raw -Encoding UTF8).Replace('{{NAME}}', $MsixName).Replace('{{PUBLISHER}}', $MsixPublisher).Replace('{{PUBLISHER_DISPLAY}}', $MsixPublisherDisplay).Replace('{{VERSION}}', "$ver.0")
[IO.File]::WriteAllText("$layout\AppxManifest.xml", $m, (New-Object Text.UTF8Encoding $false))

"=== 5/5  Paquete (makeappx) ==="
$msix = "$out\ICU.Live.OBS_$ver.0_x64.msix"
& $makeappx pack /o /h SHA256 /d $layout /p $msix | Out-Null
if ($LASTEXITCODE -ne 0) { throw "makeappx falló" }
"Listo: $msix  (se sube en Partner Center; la Store lo firma)"

if ($Register) {
  # Prueba sin la Store: registra la carpeta (no hace falta firmar). Se quita con Remove-AppxPackage.
  Get-AppxPackage -Name $MsixName | Remove-AppxPackage
  Add-AppxPackage -Register "$layout\AppxManifest.xml"
  "Registrado en esta PC: buscá «ICU.Live para OBS» en Inicio"
}
