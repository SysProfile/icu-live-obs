# ICU.Live: alertas de producción para Bitfocus Companion (y Stream Deck)
# Cada 10 segundos lee las alertas de producción de ICU.Live (Control del vivo) y, cuando aparece una nueva, aprieta
# el botón de Companion que le corresponde (por su HTTP: Companion 3 o posterior, «HTTP Remote Control» activado).
# En ese botón se arma lo que se quiera: un título en vMix, una escena en OBS, una luz, un aviso en el Stream Deck…
# La consulta de ICU.Live tiene que tener tildado «Espectadores».
# Uso: clic derecho > Ejecutar con PowerShell (o: powershell -ExecutionPolicy Bypass -File icu-live-companion.ps1)

$ApiUrl = 'https://cdn.icu.live/v1/channel?key=TU_CLAVE&format=vmix'
$Companion = 'http://127.0.0.1:8000'   # dónde corre Companion
$EverySeconds = 10                      # cada cuánto consulta (6 pedidos por minuto)
# Botón de cada alerta: 'página/fila/columna' (vacío = no hace nada)
$Buttons = @{
  VIEWERS_DROP = '1/1/0'   # caída fuerte de espectadores
  VIEWERS_RISE = '1/1/1'   # suba fuerte de espectadores
  CHAT_RISE    = '1/1/2'   # el chat se dispara
  CHAT_DROP    = '1/1/3'   # el chat se apaga
  PROGRAM_PEAK = '1/2/0'   # nuevo pico del programa
  DAY_PEAK     = '1/2/1'   # nuevo pico del día
  RANK_UP      = '1/2/2'   # sube de puesto
  RANK_DOWN    = '1/2/3'   # baja de puesto
}

$seen = $null
while ($true) {
  try {
    $data = Invoke-RestMethod -Uri $ApiUrl -TimeoutSec 8
    # Una sola fila con las alertas numeradas: production_alerts_1_type, production_alerts_1_text…
    $row = @($data)[0]
    $alerts = @(1..10 | ForEach-Object {
      $type = $row."production_alerts_$($_)_type"
      if ($type) { [pscustomobject]@{ type = $type; text = $row."production_alerts_$($_)_text" } }
    })
    $current = @($alerts | ForEach-Object { $_.type })
    if ($null -ne $seen) {
      foreach ($a in $alerts) {
        # Solo las que aparecen ahora: al arrancar no se repite lo que ya estaba
        if ($seen -contains $a.type) { continue }
        Write-Host ('{0:HH:mm:ss}  {1}' -f (Get-Date), $a.text)
        $b = $Buttons[$a.type]
        if ($b) {
          try { Invoke-RestMethod -Method Post -Uri "$Companion/api/location/$b/press" -TimeoutSec 5 | Out-Null }
          catch { Write-Host "  No se pudo apretar el botón $b de Companion: $($_.Exception.Message)" }
        }
      }
    }
    $seen = $current
  } catch {
    Write-Host ('{0:HH:mm:ss}  Sin datos de ICU.Live: {1}' -f (Get-Date), $_.Exception.Message)
  }
  Start-Sleep -Seconds $EverySeconds
}
