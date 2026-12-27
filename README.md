# ICU.Live para OBS

Plugin de OBS Studio que agrega la fuente **ICU.Live**: una placa armada por elementos (rectángulos, formas, textos e imágenes, emojis de color incluidos) que se llena con los datos en vivo de la API de ICU.Live (`https://cdn.icu.live/v1/<parte>?format=vmix`, con la clave en la cabecera `X-API-Key`).

<table>
<tr>
<td><img src="docs/img/canal.png" width="420" alt="Plantilla Canal"><br>Canal</td>
<td><img src="docs/img/chat-3-columnas.png" width="420" alt="Chat con foto en 3 columnas"><br>Chat con foto: 3 columnas</td>
</tr>
<tr>
<td><img src="docs/img/encuesta-barras.png" width="420" alt="Encuesta con barras"><br>Encuesta con barras</td>
<td><img src="docs/img/meta-barra.png" width="420" alt="Meta con barra"><br>Meta con barra</td>
</tr>
</table>

Las imágenes de este README son ejemplos con datos ficticios.

## Descargar e instalar

Necesita OBS Studio 30 o posterior. Instalalo con OBS cerrado; después, en **Fuentes**, «+», aparece **ICU.Live**.

| Sistema | Descarga | Requisitos |
|---|---|---|
| Windows | [Microsoft Store](https://apps.microsoft.com/detail/9pnzh8h7hwpm) | Windows 10 u 11, de 64 bits |
| Mac | [ICU.Live-OBS-Mac.pkg](https://cdn.icu.live/portal/obs/ICU.Live-OBS-Mac.pkg) | macOS 13 o posterior, procesador Apple (M1 en adelante) |
| Debian, Ubuntu y derivados | [obs-icu-live_amd64.deb](https://cdn.icu.live/portal/obs/obs-icu-live_amd64.deb) | x86_64 |
| Fedora y openSUSE | [obs-icu-live.x86_64.rpm](https://cdn.icu.live/portal/obs/obs-icu-live.x86_64.rpm) | x86_64 |
| Arch y derivados | [obs-icu-live-x86_64.pkg.tar.zst](https://cdn.icu.live/portal/obs/obs-icu-live-x86_64.pkg.tar.zst) | x86_64 |

### Windows

Abrí la app **ICU.Live para OBS** y pegá la clave de la consulta: la valida y copia el plugin en OBS. Las versiones nuevas
llegan por la tienda.

### Mac

Abrí el `.pkg` con doble clic. Está firmado por SysProfile y validado por Apple, y se instala solo para tu usuario, sin pedir
la contraseña. Para actualizar, bajá e instalá el nuevo encima. Para desinstalar, borrá `icu-live.plugin` de
`~/Library/Application Support/obs-studio/plugins`.

### Linux

Desde la carpeta donde bajaste el paquete (instala también lo que falte, incluido OBS):

```bash
sudo apt install ./obs-icu-live_amd64.deb                                # Debian y Ubuntu
sudo dnf install ./obs-icu-live.x86_64.rpm                               # Fedora
sudo zypper install --allow-unsigned-rpm ./obs-icu-live.x86_64.rpm       # openSUSE
sudo pacman -U obs-icu-live-x86_64.pkg.tar.zst                           # Arch
```

Para actualizar, instalá el nuevo encima. Se desinstala como cualquier paquete (`sudo apt remove obs-icu-live`). Ubuntu 22.04
trae un OBS anterior al 30: primero hay que instalar el del repositorio oficial de OBS. No sirve para el OBS de Flatpak ni el
de Snap, que no leen los plugins del sistema: si usás uno de esos, el paquete te instala además el OBS de tu distribución. Si
antes copiaste el plugin a mano, borrá `~/.config/obs-studio/plugins/icu-live`.

Al desinstalar, en Mac y Linux quedan la clave y las imágenes del chat guardadas. Para borrar la clave, usá antes «Quitar la
clave de este canal», en las propiedades de la fuente. Las imágenes están en `~/Library/Caches/ICU.Live` (Mac) y
`~/.cache/icu-live` (Linux).

## Uso

1. Agregar una fuente **ICU.Live** a la escena.
2. Cargar la **clave de la consulta** (se crea en el panel, Integración > Acceso remoto para aplicaciones). Se carga una
   sola vez por computadora y la usan todas las fuentes: en Windows, en la app **ICU.Live para OBS**; en Mac y Linux, en
   «Clave nueva», en las propiedades de cualquier fuente ICU.Live. Con más de un canal, cada fuente elige el suyo.
   - La clave no queda en la fuente: si compartís o exportás la colección de escenas, no va con ella. En otra computadora
     (o con otro usuario) hay que cargarla de nuevo.
   - Se guarda cifrada para tu usuario en Windows (DPAPI) y en el Llavero en Mac. En Linux queda sin cifrar en
     `~/.config/ICU.Live/obs/keys.json`, que solo puede leer tu usuario. En ningún caso está protegida de otros programas
     que corran con tu mismo usuario.
   - Viaja en la cabecera `X-API-Key`, no en la URL, solo hacia `https://cdn.icu.live` y sin seguir redirecciones.
3. Elegir el **tipo**:
   - **Tarjeta**: una placa armada. Se elige una **plantilla** (Canal, Chat, Encuesta, Meta, Destacado y las demás
     de la lista) y se puede editar su **diseño** (JSON). Abrir Propiedades no pisa lo editado; solo elegir otra
     plantilla lo reemplaza. Todas las plantillas tienen además un **Estilo** (letra, tamaño, sombra, animación y
     colores; ver abajo).
   - **Elemento suelto**: un solo texto, sin JSON. «Agregar dato» suma al texto un campo de la API
     (espectadores, puesto, último mensaje…) y se pueden escribir textos fijos alrededor, por ejemplo
     `👀 {channel.viewers:n}`. Se eligen letra, color, fondo (transparente = sin fondo), alineación, ancho, alto,
     margen, si parte en renglones y «Mostrar solo si».
     Con **Chat: Listado** en «Agregar dato» el elemento es la lista del chat, con foto, autor y mensaje. Al estirarlo
     en la vista previa (o con ancho y alto) entran más mensajes; la letra queda siempre del tamaño elegido. El fondo
     es de un color con su opacidad, y con 0 % queda transparente. Muestra como mucho los mensajes que manda la
     consulta («Mensajes del chat» en Acceso remoto, hasta 50).
     Hay más elementos gráficos en la misma lista, que se estiran igual: encuesta en curso y última encuesta (con
     barras), meta, mensaje destacado, último Super Chat, sorteo, ronda de likes, segmento, medidor y ánimo del chat,
     los que más comentan, búsqueda en el chat, programación y ranking. Cada uno se ve solo cuando hay algo para
     mostrar, y la consulta tiene que tener tildado ese dato en Acceso remoto.
   - **Vista de la web**: se pega el enlace de una vista armada en el panel (Integración > Placas de OBS y conductor) y
     la placa se dibuja como en la web: elementos, posiciones, colores, títulos y animación. No hace falta clave:
     el enlace da acceso solo a lo que muestra esa vista. Si la vista se cambia en el panel, la fuente la actualiza
     sola. La pantalla del conductor no se puede usar en OBS.

### Chat con foto: cantidad, columnas y sentido

La plantilla **Chat con foto (cantidad, columnas y sentido)** muestra los últimos mensajes con la foto, el autor y el
texto, y se arma con estas opciones (al cambiarlas se vuelve a armar el diseño JSON):

- **Mensajes**: de 1 a 12.
- **Columnas**: de 1 a 4. Con 3 mensajes y 3 columnas queda una sola fila a lo ancho de la pantalla.
- **Sentido**: el más nuevo abajo (los anteriores suben), arriba (bajan), a la izquierda o a la derecha (corren
  hacia el otro lado).
- **Ubicación**: abajo o arriba de la pantalla.

Un mensaje largo pasa a dos renglones (tres con 3 o 4 columnas) en lugar de achicarse en uno solo.

<table>
<tr>
<td><img src="docs/img/chat-4-columna.png" width="420" alt="4 mensajes en una columna"><br>4 mensajes, 1 columna, el más nuevo abajo</td>
<td><img src="docs/img/chat-6-columna.png" width="420" alt="6 mensajes en una columna"><br>6 mensajes, 1 columna</td>
</tr>
<tr>
<td><img src="docs/img/chat-3-columnas.png" width="420" alt="3 mensajes en 3 columnas"><br>3 mensajes, 3 columnas, el más nuevo a la izquierda</td>
<td><img src="docs/img/chat-2-columnas-arriba.png" width="420" alt="4 mensajes en 2 columnas arriba"><br>4 mensajes, 2 columnas, arriba de la pantalla</td>
</tr>
</table>

### Estilo (todas las plantillas)

En una **Tarjeta**, debajo de la plantilla, se cambia el aspecto de cualquier plantilla (también de la
«Personalizada» y de un título GT importado) sin tocar el JSON:

- **Letra**: cualquier fuente instalada. Si se elige negrita, todos los textos van en negrita.
- **Tamaño**: de 50 % a 200 % para todos los textos (si un texto no entra en su caja, se achica solo).
- **Sombra en los textos**.
- **Animación**: la de la plantilla, sin animación, aparece de a poco, sube, baja, entra por la izquierda o por la
  derecha, crece o rebota.
- **Colores** (con transparencia), por papel: **Fondo** (las cajas), **Acento** (barras y rayas), **Títulos**
  (títulos, autores del chat y números destacados), **Texto**, **Texto secundario** (aclaraciones) y **Fondo de
  barras** (la parte vacía de las barras de progreso y de las encuestas). Cada color de la paleta de ICU.Live que usa
  la plantilla pasa al que se eligió; los demás colores quedan como están.

<table>
<tr>
<td><img src="docs/img/canal.png" width="420" alt="Canal con el estilo de fábrica"><br>Canal, estilo de fábrica</td>
<td><img src="docs/img/canal-estilo.png" width="420" alt="Canal con Georgia y amarillo"><br>Georgia, títulos y acento amarillos, fondo gris</td>
</tr>
<tr>
<td><img src="docs/img/encuesta-barras.png" width="420" alt="Encuesta con el estilo de fábrica"><br>Encuesta con barras, estilo de fábrica</td>
<td><img src="docs/img/encuesta-barras-estilo.png" width="420" alt="Encuesta con acento rojo"><br>Acento y títulos rojos, fondo azul</td>
</tr>
<tr>
<td colspan="2"><img src="docs/img/estilo-georgia-amarillo.png" width="420" alt="Chat con Georgia, títulos amarillos y sombra"><br>Chat con foto: Georgia, títulos amarillos y sombra</td>
</tr>
</table>

### Importar un título GT de vMix

En una **Tarjeta**, «Importar título GT de vMix (.gtzip)» convierte el título al diseño (reemplaza el que había) y
abajo dice qué se importó y qué quedó afuera.

- Se importan rectángulos, elipses y triángulos (colores lisos o degradados, bordes, recortes), textos (letra,
  tamaño, negrita, color, alineación) e imágenes. Las imágenes del .gtzip quedan en
  la carpeta `images` de la configuración del plugin (en Windows, `%APPDATA%\obs-studio\plugin_config\icu-live\images`) y el diseño las usa como `"src": "local:<archivo>"`.
- Un texto cuyo nombre es una columna de la API (como en los títulos GT del portal: `viewers`,
  `messages_1_text`, `poll_options_1_pct`…) queda conectado a ese dato, y el texto fijo de la muestra se conserva
  (`27647 espectadores` → `{channel.viewers:n} espectadores`). También se puede nombrar el texto en vMix como
  `parte.campo` (`channel.viewers`). Los demás textos quedan fijos y se editan en el diseño.
- No se importan las animaciones, los efectos (sesgado, sombras), las máscaras ni el desplazamiento de los tickers
  (el ticker queda como texto quieto). Los formatos propios de vMix, como el reloj `{0:HH:mm}`, quedan como texto.

Los cambios se aplican al tocar **Aceptar**. Si un texto no entra en su caja, la letra se achica hasta que entre
(nunca se corta). Los emojis salen en color; en Windows las banderas no, porque no las trae.

## Títulos GT para vMix

Los mismos diseños de las plantillas, como títulos GT de vMix (probados en vMix 30). Cada campo del título se llama
igual que la columna de `https://cdn.icu.live/v1/<parte>?key=<clave>&format=vmix` que muestra, así que al conectarlo a
un Data Source JSON vMix los une solo.

**Producción de ejemplo:** [`vmix/ICU.Live-vMix-titulos-GT.zip`](vmix/ICU.Live-vMix-titulos-GT.zip) trae
[`ICU.Live.vmix`](vmix/ICU.Live.vmix) lista para abrir, con los 19 títulos, sus Data Sources ya creados y el script de
alertas de producción:

1. Descomprimí todo en una misma carpeta.
2. Abrí `ICU.Live.vmix` con el Bloc de notas, reemplazá `TU_CLAVE` por la clave de tu consulta y guardá.
3. En vMix, **Open** y elegí `ICU.Live.vmix`. Reemplaza la producción abierta: guardala antes.
4. Para las alertas, en **Settings › Scripting** elegí «ICU.Live alertas» y tocá **Start**.

En el portal de ICU.Live (https://cdn.icu.live), con tu consulta elegida, **Bajar los títulos para vMix** trae lo mismo
con tu clave ya puesta. Los pasos con imágenes, también para sumar un título a otra producción, están en el
[manual](https://monitor.icu.live/manual/#v-vmix-titulo).

![vMix con la producción de ejemplo de ICU.Live](docs/img/vmix/paso_principal.jpg)

- La columna `<campo>_show` trae el texto listo («27.647 espectadores», o vacío si no hay dato).
- Las barras son texto: la columna `<campo>_bar` trae un bloque █ por cada 1 %. Las barras altas repiten el campo como
  `_bar_2`, `_bar_3`…, que también son columnas.
- vMix no puede ocultar una parte del título según un dato: un campo vacío no muestra nada (por ejemplo, la cuarta
  opción de una encuesta de tres).
- Las imágenes son capturas de vMix con datos de ejemplo.

<table>
<tr>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Canal.png" alt="ICU.Live Canal"><br><b>ICU.Live Canal</b>. Estado, programa, espectadores, puesto y me gusta.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Canal.gtzip">ICU_Live_Canal.gtzip</a></td>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Chat.png" alt="ICU.Live Chat"><br><b>ICU.Live Chat</b>. El último mensaje del chat.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Chat.gtzip">ICU_Live_Chat.gtzip</a></td>
</tr>
<tr>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Chat_Lista.png" alt="Chat (últimos 4 mensajes)"><br><b>Chat (últimos 4 mensajes)</b>. Los últimos 4 mensajes con la foto de cada autor; el más nuevo abajo.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Chat_Lista.gtzip">ICU_Live_Chat_Lista.gtzip</a></td>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Chat_Columnas.png" alt="Chat en 3 columnas"><br><b>Chat en 3 columnas</b>. Los últimos 5 mensajes en filas, con foto, autor y texto.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Chat_Columnas.gtzip">ICU_Live_Chat_Columnas.gtzip</a></td>
</tr>
<tr>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Destacado.png" alt="ICU.Live Destacado"><br><b>ICU.Live Destacado</b>. El mensaje destacado desde las Herramientas del vivo, con autor y monto.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Destacado.gtzip">ICU_Live_Destacado.gtzip</a></td>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Destacado_Foto.png" alt="Destacado con foto"><br><b>Destacado con foto</b>. El mensaje destacado con la foto del autor.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Destacado_Foto.gtzip">ICU_Live_Destacado_Foto.gtzip</a></td>
</tr>
<tr>
<td width="50%"><img src="docs/img/vmix/ICU_Live_SuperChat.png" alt="Alerta de Super Chat"><br><b>Alerta de Super Chat</b>. El último Super Chat: autor, monto, moneda y mensaje.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_SuperChat.gtzip">ICU_Live_SuperChat.gtzip</a></td>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Encuesta.png" alt="ICU.Live Encuesta"><br><b>ICU.Live Encuesta</b>. La encuesta en curso: el porcentaje de cada opción y los votos.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Encuesta.gtzip">ICU_Live_Encuesta.gtzip</a></td>
</tr>
<tr>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Encuesta_Barras.png" alt="Encuesta con barras"><br><b>Encuesta con barras</b>. La encuesta en curso con una barra por opción.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Encuesta_Barras.gtzip">ICU_Live_Encuesta_Barras.gtzip</a></td>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Encuesta_Resultado.png" alt="Resultado de la encuesta"><br><b>Resultado de la encuesta</b>. El resultado de la última encuesta, con barras y la opción ganadora.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Encuesta_Resultado.gtzip">ICU_Live_Encuesta_Resultado.gtzip</a></td>
</tr>
<tr>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Meta.png" alt="ICU.Live Meta"><br><b>ICU.Live Meta</b>. La meta del vivo: cuánto va, el objetivo y el porcentaje.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Meta.gtzip">ICU_Live_Meta.gtzip</a></td>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Meta_Barra.png" alt="Meta con barra"><br><b>Meta con barra</b>. La meta del vivo con una barra de avance.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Meta_Barra.gtzip">ICU_Live_Meta_Barra.gtzip</a></td>
</tr>
<tr>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Likes_Ronda.png" alt="Ronda de likes"><br><b>Ronda de likes</b>. Ronda de likes: la pregunta y los likes sumados.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Likes_Ronda.gtzip">ICU_Live_Likes_Ronda.gtzip</a></td>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Medidor_Chat.png" alt="Medidor del chat"><br><b>Medidor del chat</b>. Mensajes por minuto, con barra y el promedio de los últimos 10 minutos.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Medidor_Chat.gtzip">ICU_Live_Medidor_Chat.gtzip</a></td>
</tr>
<tr>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Animo.png" alt="Ánimo del chat"><br><b>Ánimo del chat</b>. Ánimo del chat: positivo, negativo, neutro e indefinido.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Animo.gtzip">ICU_Live_Animo.gtzip</a></td>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Segmento.png" alt="Zócalo del segmento"><br><b>Zócalo del segmento</b>. Zócalo del segmento al aire y desde qué hora.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Segmento.gtzip">ICU_Live_Segmento.gtzip</a></td>
</tr>
<tr>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Sorteo.png" alt="Sorteo (ganador)"><br><b>Sorteo (ganador)</b>. Sorteo: término, participantes y ganadores.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Sorteo.gtzip">ICU_Live_Sorteo.gtzip</a></td>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Ranking.png" alt="Ranking en vivo"><br><b>Ranking en vivo</b>. Ranking en vivo: los 5 canales con más espectadores y tu puesto.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Ranking.gtzip">ICU_Live_Ranking.gtzip</a></td>
</tr>
<tr>
<td width="50%"><img src="docs/img/vmix/ICU_Live_Alerta.png" alt="Alerta de producción"><br><b>Alerta de producción</b>. El texto de la alerta; lo llena el script.<br>⬇️ <a href="https://github.com/SysProfile/icu-live-obs/raw/master/vmix/ICU_Live_Alerta.gtzip">ICU_Live_Alerta.gtzip</a></td>
<td width="50%"></td>
</tr>
</table>

## Diseño

```json
{
  "width": 1920, "height": 1080,
  "show_if": "polls.poll_active",
  "elements": [
    { "type": "rect", "x": 60, "y": 800, "w": 900, "h": 220, "color": "#E60A1410" },
    { "type": "text", "x": 90, "y": 920, "w": 520, "h": 80, "text": "{channel.viewers:n} espectadores",
      "font": "Segoe UI", "size": 56, "bold": true, "color": "#FFFFFFFF", "align": "left", "wrap": false }
  ]
}
```

- Cada texto usa marcadores `{parte.campo}` y puede mezclar partes: `{chat.messages_1_author}: {chat.messages_1_text}`.
  Las partes son las de la API (`channel`, `chat`, `polls`, `tools`, `schedule`, `participation`, `ranking`) y los campos son
  las columnas del formato `vmix` (se ven en el portal, cdn.icu.live).
- `:n` separa los miles con punto (`27.647`).
- Si todos los marcadores de un texto vienen vacíos, el texto no se muestra.
- **Formas** (las crea el importador): `{"type": "shape", "kind": "rect|ellipse|triangle", "color", "gradient":
  [{"pos": 0, "color"}, …], "gx0", "gy0", "gx1", "gy1", "stroke", "stroke_width", "crop_l", "crop_t", "crop_r",
  "crop_b"}`; el degradado va de (gx0, gy0) a (gx1, gy1) en fracciones de la caja, y el recorte deja ver solo esa
  parte.
- Textos: `"valign": "top|center|bottom"`. Imágenes: `"fit": "contain"` las muestra enteras en vez de recortarlas.
- `show_if` (en la placa o en un elemento): se muestra solo si ese campo trae algo distinto de vacío, `0` o `false`.
- Colores `#AARRGGBB` (o `#RRGGBB`).
- **Barras**: un `rect` con `"fill": "parte.campo"` cambia su ancho según el valor (`fill_max` es el 100 %, 100 por
  defecto; `"fill_dir": "y"` la hace vertical, creciendo desde abajo). Llega al valor nuevo en medio segundo.
- **Imágenes**: `{"type": "image", "x", "y", "w", "h", "src": "{chat.messages_1_photo}", "round": true}`. Se
  recortan para llenar la caja sin deformarse; `round` las hace círculo. Solo https, sin mandar la clave,
  y nunca hacia direcciones IP ni nombres de la red local. Ojo: una imagen tomada de un campo hace que OBS la pida
  a ese servidor (que ve tu IP); no uses como `src` campos que escribe el público, como el texto del chat.
- **Repetidor**: `{"type": "repeat", "count": 4, "dx": 0, "dy": -112, "elements": [...]}` copia sus elementos
  `count` veces, corridos `dx`/`dy`; adentro, `{#}` se cambia por 1, 2, 3… (por ejemplo
  `{chat.messages_{#}_text}` y `"show_if": "chat.messages_{#}_active"`).
- **Tiempo real**: mientras la fuente se ve en algún lado, el plugin abre una sola conexión WebSocket por clave y el
  servidor le manda solo las partes que usa la placa, cada vez que cambian (el chat y la encuesta al instante; los
  números con cada medición). Las fuentes que comparten clave comparten la conexión. La clave necesita el formato
  JSON habilitado en «Acceso remoto»; si no lo tiene, o si la conexión se corta, consulta por HTTP cada «Si se corta
  el tiempo real, consultar cada» segundos (3 por defecto) hasta reconectar. Ante errores espera cada vez más (5 s, 10 s… hasta 60 s, o lo que
  diga Retry-After); con la clave mala, cada 30 s. El Estado dice «Conectado en tiempo real» o «Conectado».
- **Animación de entrada**: `"anim": "fade|slide|drop|left|right|pop|bounce"` en un texto o una imagen la hace entrar
  así cada vez que cambia lo que muestra (un mensaje nuevo, un número nuevo). En un repetidor se anima solo la
  primera copia (el mensaje nuevo); las demás solo corren.
- **Grupos**: `"group": "chat"` en uno o varios elementos crea el atajo «mostrar u ocultar «chat»».
- **Emojis de YouTube**: los que en el texto del chat salen como `:face-green-smiling:` se dibujan con su imagen, del
  alto de la letra (los toma del campo `messages_N_emojis`; las imágenes se bajan una vez y quedan en memoria).
- Si no llegan datos durante «Ocultar si no llegan datos en» (60 s por defecto, 0 = nunca), la placa se oculta en
  vez de quedar con números viejos. Una clave mala también la oculta.
- Si el diseño JSON tiene un error, sigue al aire el anterior y el Estado lo avisa.
- **Fundidos**: la placa y cada elemento aparecen y desaparecen de a poco (cuando llegan o dejan de llegar datos,
  cuando un `show_if` cambia o cuando un texto queda vacío: se desvanece con lo último que mostraba). La duración es
  la propiedad «Fundido al aparecer y desaparecer» (300 ms por defecto, 0 = sin fundido).

Plantillas: Canal, Chat, Encuesta, Meta y Destacado tienen el mismo diseño que los títulos GT de vMix del portal.
Además están «Chat con foto (cantidad, columnas y sentido)», «Chat en 3 columnas (foto, autor y mensaje)», «Encuesta con
barras», «Meta con barra», «Destacado con foto» y «Ánimo del chat» (`chat_lista`, `chat_columnas`,
`encuesta_barras`, `meta_barra`, `destacado_foto`, `animo`). El ánimo (`participation.mood_positive_pct`,
`_negative_pct`, `_neutral_pct`, `_undefined_pct`) se cuenta desde que empezó el programa de la grilla o, sin
programa, desde que empezó la transmisión.

Desde la 1.2.0 hay plantillas para lo que pasa en el vivo: «Sorteo (ganador)», «Ronda de likes», «Alerta de Super
Chat», «Zócalo del segmento», «Medidor del chat», «Resultado de la encuesta» y «Ranking en vivo» (`sorteo`,
`likes_ronda`, `superchat`, `segmento`, `medidor_chat`, `encuesta_resultado`, `ranking`). El medidor usa
`tools.chat_meter_level` (0 a 100, con el promedio de los últimos 10 minutos en la mitad). El ranking sale de la parte
`ranking` (cdn.icu.live/v1/ranking): `ranking.channels_1_channel`, `_viewers`, `_share`… y `ranking.mine_position`.
Las mismas vistas se pueden armar en «Placas de OBS y conductor» de icu.live y traer con «Vista de la web».

En el modo «Elemento suelto» se puede poner un **Título** chico encima del dato y elegir la **Animación** con que
entra cada valor nuevo.

## Atajos (teclado y Stream Deck)

En OBS, Configuración → Atajos, cada fuente ICU.Live tiene:

- «ICU.Live: mostrar u ocultar la placa» (con fundido);
- «ICU.Live: congelar o seguir los datos» (deja lo que muestra hasta volver a pulsarlo);
- «ICU.Live: mostrar u ocultar «nombre»» por cada `group` del diseño.

Se les asigna una tecla. En el Stream Deck, la acción «Tecla de acceso rápido» (Hotkey) manda esa misma tecla; con el
plugin de OBS del Stream Deck también se puede usar su acción de atajos.

## Compilar (Windows x64)

Necesita Visual Studio (C++) y OBS instalado. `deps/` no va al repositorio:

- `deps/obs-studio-<versión>/libobs`: encabezados del código de OBS (github.com/obsproject/obs-studio, la etiqueta
  de la versión).
- `deps/gen/obsconfig.h`: `#define OBS_RELEASE_CANDIDATE 0` y `#define OBS_BETA 0`.
- `deps/lib/obs.lib`: generada desde `obs.dll` con `dumpbin /exports` y `lib /def`.

```powershell
.\build.ps1            # deja build\icu-live (bin\64bit\icu-live.dll y data)
.\build.ps1 -Install   # además lo copia a C:\ProgramData\obs-studio\plugins\icu-live
```

El paquete de la Microsoft Store (la app con el plugin adentro) se arma con `build-msix.ps1`, que explica los pasos en su
encabezado. Necesita además el SDK de .NET y el de Windows.

`tools/render-test.cpp` dibuja una placa sin abrir OBS, para comparar los tres sistemas (en su encabezado dice cómo se usa).

`tools/gt-test.cpp` prueba el importador sin OBS (`gt-test <título.gtzip> <salida.json>`): se compila con
`src/gt-import.cpp`, `/DGT_TEST`, `obs.lib`, `shlwapi.lib` y `xmllite.lib`, y deja las imágenes en la carpeta de la
variable `GT_TEST_IMAGES`.

## Compilar en Mac y Linux

El mismo plugin, con las mismas plantillas y la importación de títulos GT. Lo propio de cada sistema está en
`src/posix.cpp` (red y claves), `src/gfx-coretext.cpp` (dibujo en Mac) y `src/gfx-cairo.cpp` (dibujo en Linux).
Se compila con `build.sh`, que explica qué necesita en su encabezado; `package-mac.sh` arma el instalador de Mac, firmado y
validado por Apple, y `package-linux.sh`, los paquetes `.deb`, `.rpm` y `.pkg.tar.zst`.

```bash
./build.sh             # deja build/icu-live.plugin (Mac) o build/linux/icu-live (Linux)
./build.sh --install   # además lo copia a la carpeta de plugins de tu usuario
```

- **La letra** de las plantillas (Segoe UI) es de Windows: en Mac se usa la del sistema y en Linux Open Sans, Noto Sans o
  DejaVu Sans, la que haya.
- Probado con OBS 33 en macOS 27 (Apple Silicon) y con OBS 30 a 33 en Ubuntu 24.04, Debian 13, Fedora 45 y
  Arch. En openSUSE Tumbleweed (OBS 33) se comprobó que se instala y que OBS lo carga.

## Licencia

GPL-2.0 o posterior (usa libobs). Ver [LICENSE](LICENSE).

Copyright (C) 2026 SysProfile.
