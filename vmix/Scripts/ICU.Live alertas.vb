' ICU.Live: alertas de producción en vMix
' En vMix: Settings > Scripting > Add, pegar todo este texto, Save y Start.
' Cada 10 segundos lee las alertas de producción de ICU.Live (las de Control del vivo: caída o suba de espectadores,
' chat que se dispara o se apaga, nuevo pico, cambio de puesto) y, cuando aparece una nueva, pone su texto en un título
' y lo muestra unos segundos en un Overlay. La consulta tiene que tener tildado «Espectadores».

Dim apiUrl As String = "https://cdn.icu.live/v1/channel?key=TU_CLAVE&format=vmix"
Dim titleInput As String = "ICU.Live Alerta"   ' nombre del título en vMix (viene en el paquete; sirve cualquier título de texto)
Dim titleField As String = "Message.Text"       ' campo de texto del título (en el título: Edit > el nombre del campo)
Dim overlay As Integer = 1                       ' Overlay donde se muestra (1 a 4)
Dim showSeconds As Integer = 6                   ' segundos al aire
Dim everySeconds As Integer = 10                 ' cada cuánto consulta (6 pedidos por minuto)
' Solo estas alertas, separadas por coma (vacío = todas):
' VIEWERS_DROP, VIEWERS_RISE, CHAT_RISE, CHAT_DROP, DAY_PEAK, PROGRAM_PEAK, RANK_UP, RANK_DOWN
Dim onlyTypes As String = ""

Dim seen As String = "|"
Dim first As Boolean = True
Dim wc As New System.Net.WebClient()
wc.Encoding = System.Text.Encoding.UTF8
Dim re As New System.Text.RegularExpressions.Regex("""production_alerts_\d+_type""\s*:\s*""([A-Z_]+)"".*?""production_alerts_\d+_text""\s*:\s*""((?:[^""\\]|\\.)*)""")
Do While True
  Try
    Dim json As String = wc.DownloadString(apiUrl)
    Dim current As String = "|"
    If json.Length > 0 Then
      For Each m As System.Text.RegularExpressions.Match In re.Matches(json)
        Dim alertType As String = m.Groups(1).Value
        current &= alertType & "|"
        ' Solo las que aparecen ahora: al arrancar no se repite lo que ya estaba
        If Not first AndAlso seen.IndexOf("|" & alertType & "|") < 0 AndAlso (onlyTypes = "" OrElse ("," & onlyTypes.Replace(" ", "") & ",").Contains("," & alertType & ",")) Then
          Dim message As String = System.Text.RegularExpressions.Regex.Unescape(m.Groups(2).Value)
          API.Function("SetText", Input:=titleInput, SelectedName:=titleField, Value:=message)
          API.Function("OverlayInput" & overlay & "In", Input:=titleInput)
          Sleep(showSeconds * 1000)
          API.Function("OverlayInput" & overlay & "Out", Input:=titleInput)
        End If
      Next
    End If
    seen = current
    first = False
  Catch ex As Exception
    ' Sin conexión o clave mal puesta: se vuelve a probar en la próxima vuelta
  End Try
  Sleep(everySeconds * 1000)
Loop
