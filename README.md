# pipoTempoIA

Lleva una canción con tempo variable a una rejilla fija al BPM elegido, sin cambiar el tono.
Librería `core/` (C++20, sin JUCE), CLI y pruebas, con detector de beats clásico y de IA. En `app/`, aplicación
independiente y plugins AU/VST3 (JUCE 8).

## Descargar e instalar

En [Releases](https://github.com/PitterQuenallata/PipoTempoIA/releases). Versión preliminar: la de Windows aún no se
ha probado en un equipo real.

| Sistema | Archivo | Incluye |
|---|---|---|
| Mac Apple Silicon, macOS 13.4 o posterior | `pipoTempoIA-<versión>-macos-arm64.dmg` | App, AU y VST3 |
| Windows 10/11 de 64 bits con AVX2 | `pipoTempoIA-Setup-<versión>-x64.exe` | App y VST3 |

- **Mac:** abre el DMG y luego «Instalar pipoTempoIA.pkg»; se puede elegir qué instalar. No está firmado con un
  certificado de Apple: la primera vez, *Ajustes del Sistema → Privacidad y seguridad → Abrir igualmente*.

  Otra forma, normalmente sin ese aviso: descargarlo desde Terminal y abrir después el PKG.

  ```sh
  curl -fL -o ~/Downloads/pipoTempoIA.dmg https://github.com/PitterQuenallata/PipoTempoIA/releases/download/v0.1.0/pipoTempoIA-0.1.0-macos-arm64.dmg && open ~/Downloads/pipoTempoIA.dmg
  ```
- **Windows:** abre el instalador; si aparece «editor desconocido», *Más información → Ejecutar de todas formas*.
  También hay un zip portable. La detección con IA necesita
  [Visual C++ Redistributable x64](https://aka.ms/vs/17/release/vc_redist.x64.exe).

**Licencia:** PolyForm Noncommercial 1.0.0 (`LICENSE.md`): se puede usar, modificar y compartir sin fines comerciales.
Las dependencias tienen las suyas (`THIRD_PARTY.md`).

## Compilar y probar

Requiere CMake >= 3.24, un compilador C++20 y git. La primera configuración descarga las dependencias,
ONNX Runtime (~10 MB) y el modelo Beat This! (83 MB), todo con hash fijo.
`-DPIPO_WITH_ONNX=OFF` compila solo el motor clásico; `-DPIPO_MODEL_FILE=ruta` usa un modelo local.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
ctest --test-dir build -j4 --output-on-failure
```

Con Visual Studio: añadir `--config Release` al compilar y `-C Release` a ctest (no probado aún en Windows).

## Aplicación y plugins

Opción `PIPO_BUILD_APP` (apagada por defecto). Bastan las Command Line Tools y Makefiles; la primera vez descarga
JUCE. Licencia de JUCE: ver `THIRD_PARTY.md`.

```sh
cmake -S . -B build-app -DCMAKE_BUILD_TYPE=Release -DPIPO_BUILD_APP=ON
cmake --build build-app -j4
ctest --test-dir build-app -j4 --output-on-failure
```

Resultado en `build-app/app/PipoTempoIA_artefacts/Release/` (`Standalone/`, `VST3/`, `AU/`), firmado ad-hoc, con
ONNX Runtime y el modelo dentro de cada paquete (unos 122 MB cada uno). macOS 13.4 o posterior, Apple Silicon.
Para usarlo en Logic o en otro DAW:

```sh
A=build-app/app/PipoTempoIA_artefacts/Release
cp -R $A/AU/pipoTempoIA.component ~/Library/Audio/Plug-Ins/Components/
cp -R $A/VST3/pipoTempoIA.vst3 ~/Library/Audio/Plug-Ins/VST3/
auval -v aufx Ptia Blkr
```

Para repartirlo, `scripts/package-macos.sh` deja en `dist/macos/` un DMG con el instalador (PKG) de la app y los
plugins. No está firmado con un certificado de Apple.

Es un efecto estéreo que trabaja con archivos: deja pasar el audio de la pista salvo mientras se escucha la vista
previa. Se abre una canción, se elige el BPM, se pulsa **Procesar** y el resultado se arrastra a una pista.

La rejilla manda: tras **Procesar** se trabaja en **Resultado**, con la regla fija y el metrónomo exacto sobre ella.
En **Canción original** el metrónomo sigue a la canción, porque todavía no está enderezada. Los números de compás son
siempre los del DAW con el archivo exportado (la entrada cuenta). La posición se ve como `compás.tiempo` (87.3); se
puede escribir para ir ahí.

- **Jalar audio**: arrastrar un golpe de la onda hasta una línea. *Jalar: compás / negra / corchea* dice hasta dónde
  llega: solo cambia el audio entre las dos líneas vecinas. Se pega a la línea (**Alt**: libre) y se ve cuánto va
  tarde o antes. **Alinear** hace lo mismo sin arrastrar: en una selección solo toca golpes claramente fuera
  para cómo toca esa canción (más que 9 de cada 10; mínimo 35 ms, máximo 100), deja los buenos y dice cuántos movió; si no hay un golpe claro, o habría que estirar demasiado, no
  hace nada (por encima del 15 % avisa). Pistas, acordes, letra y exportaciones le siguen. **Soltar** y Deshacer.
- **Franja de tempo y compás** (bajo los números): los cambios como en un DAW, y cada **sección** como un bloque
  («103 · más lento»). Arrastrar sus bordes los mueve compás a compás y muestra el tempo que tendría; arrastrar el
  medio la mueve. En *Tempo fijo* salen atenuadas: el audio va al tempo fijo hasta que se pulsa *Respetar*.
  **+ Marcador** (o doble clic en la franja) pone un tempo entero y un compás: el audio se ajusta a ese tempo; los
  golpes de la canción siguen siendo los mismos.
- **Elegir compases**: arrastrar por los números o la franja, **Mayús** + arrastrar en la onda, o un clic en un número.
  Sale una tira movible: *Escuchar · Alinear · Cambiar tempo… · Hacer sección*.
- **Botón derecho** (o Ctrl + clic) sobre un golpe, unos compases o una sección: lo mismo en un menú. Sobre un pulso
  está también *Este es el 1, de aquí en adelante*.
- **Teclado**: `,` `.` elegir compás (con Mayús, ampliar), Alt + flechas mover el borde de la sección, `q` alinear
  donde está el cursor, Mayús + F10 el menú, Escape cerrar.
- **Revisar** (panel inferior) lista lo que merece atención, por ejemplo «La canción se frena antes de volver», con
  **Escuchar** y **Respetar / Enderezar**. Recortar o repetir audio solo se propone ahí cuando las pruebas son claras
  (el resto, con *Ajustes avanzados* abiertos). En *Ajustes avanzados* está también **Marcar el 1 a mano**.
- **Ver pulsos** enseña y permite corregir cada pulso: arrastrar, doble clic añade, Supr borra, `1` marca el primer
  tiempo.
- Tras una corrección, el resultado se actualiza solo al cabo de un momento. Todo se puede deshacer.
- Vista **Resultado**: arrastrar en la onda elige audio (ajustado a la rejilla) para recortar, borrar, silenciar, subir o bajar
  volumen y fundidos. El archivo original nunca se modifica.
- Espacio: reproducir; `a`: cambiar Canción original/Resultado; `m`: metrónomo; Cmd/Ctrl+Z y Mayús+Cmd/Ctrl+Z.
- Los renders van a la carpeta de datos (`~/Library/Application Support/pipoTempoIA/renders`); los que se
  arrastran se conservan allí.

### Windows x64 (compilación cruzada desde macOS)

**Todavía no se ha probado en un Windows real:** solo se ha comprobado que compila, enlaza y empaqueta.

```sh
scripts/build-windows.sh   # deja el instalador y el zip portable en dist/windows/
```

Hace falta CMake, LLVM (`clang-cl`), `lld-link`, `makensis` y el CRT + SDK de Windows con la disposición de
[xwin](https://github.com/Jake-Shadle/xwin). Por defecto se buscan en las rutas de Homebrew y de `cargo-xwin`;
se cambian con `PIPO_LLVM_DIR`, `PIPO_LLD_LINK` y `PIPO_XWIN_DIR`. Aprovecha las descargas de `build-app/` y el
modelo de `build-fase7/` si existen; la primera vez descarga ONNX Runtime para Windows.

El resultado necesita Windows 10/11 con AVX2 y, para la IA, Microsoft Visual C++ Redistributable 2015-2022 (lo usa
`onnxruntime.dll`; el resto lleva el CRT dentro). Los binarios no están firmados. Antes de repartirlos hay que
resolver la licencia de JUCE (`THIRD_PARTY.md`).

### Compás, compases completos y acordes

- **Tema**: *Menú* ▸ *Tema* (Sistema, Claro u Oscuro). Es una preferencia de la persona, no del proyecto.
- **Compás**: 4/4, 3/4, 2/4 o 6/8, automático o a mano. Entre un compás y su mitad gana el que explica los primeros
  tiempos sin compases raros, salvo que los acentos apoyen claramente el largo; 6/8 exige que se oigan los dos grupos
  de tres. Si la duda es grande se muestra la alternativa. El BPM indica si es negra, negra con puntillo o corchea, y
  las negras por minuto que hay que poner en el DAW.
- **Completar compases**: si parece que un compás tiene pulsos de más o de menos se **propone**
  recortarlo o repetir audio parecido, igual en la canción y en las pistas, sin estirar. No se corta ni se repite nada
  hasta que se acepta cada propuesta, y todo se puede deshacer. El detector puede situar el compás
  raro unos compases antes o después: escúchalo y muévelo arrastrando su etiqueta o con *Mover…*.
  *Agrandar* y *Recortar* sirven también en cualquier pulso elegido. Si solo se contó mal (el compás dura lo que debe),
  la numeración se corrige sola, sin cortar audio, y queda en la lista. Las propuestas necesitan el modelo de IA.
- **Entrada**: *Sin entrada*, *1 compás* o *2 compases* de cuenta antes de la canción (entre paréntesis, los
  pulsos); las canciones nuevas empiezan con 2. La anacrusa queda dentro de la cuenta. Los clics suenan en la escucha
  y, si se pide, van al archivo.
- **Acordes**: línea bajo la onda, guitarra y piano, Do-Re-Mi o C-D-E, simplificados, transporte y cejilla (solo
  cambian lo que se ve). Se exportan como MIDI (tempo, compás y marcadores) y hoja TXT por compases. Son una
  estimación automática.

### Cambios de tempo y de compás

- **Los primeros tiempos mandan sobre el conteo.** Si entre primeros tiempos claros sobran o faltan pulsos y los
  compases de antes y de después van bien, ese pasaje se vuelve a contar sin cortar audio (un frenazo o un fallo de
  conteo), y lo que sigue conserva su línea de compás. Si no hay pruebas suficientes, se avisa en *Revisar*.
- En **Revisar**, cada frenazo, acelerón, cambio de tempo o compás distinto sale como una frase («En 3:20 la
  canción se frena»). **Enderezar** (por defecto) lo lleva todo al tempo destino;
  **Respetar** da al tramo su propio tempo entero (proporcional al destino; editable con *Tempo…*); **Por pasos**,
  un entero en cada compás. Un compás distinto se puede conservar o dejar a *Recortar* / *Agrandar*. Los tramos se
  añaden, se alargan, se mueven y se quitan en la franja de tempo; todo se deshace y se guarda. La deriva corriente (hasta un
  3 %) no es un tramo.
- Con tramos conservados el audio solo no cambia el tempo del DAW: junto a la zona de arrastre aparece qué poner en
  cada compás, **Guardar mapa de tempo…** escribe un MIDI con los eventos de tempo y compás y una tabla TXT, y
  *Guardar como…* los deja al lado del audio.

### Letra

- Si se quitan líneas por parecer repetidas, un botón lo dice y permite recuperarlas.
- Pestaña **Letra**. La primera vez: **Descargar IA de letra** (574 MB; se puede cancelar y continuar, se comprueba
  el SHA256 y se comparte entre todas las instancias) o elegir el archivo ya descargado. Es la única conexión a
  internet de la aplicación y solo ocurre al pulsar el botón. La canción no sale del ordenador.
- **Sacar la letra** tarda unos segundos (13–25 s por canción de 3–4 min en un M1 Pro) y usa alrededor de 1 GB
  mientras trabaja. Nunca se ejecuta sola. Está pensada para canciones en español.
- La IA se equivoca al cantar. Las palabras dudosas van subrayadas con puntos; se puede editar, partir, unir, borrar,
  mover en el tiempo y deshacer. **Pegar letra…** coloca el texto correcto sobre los tiempos oídos; lo que no casa
  queda «sin hora» hasta ponerlo a mano con **Aquí**.
- **Más ▾** exporta LRC y SRT (con los tiempos del resultado o del original), TXT y una hoja de acordes sobre la
  letra. El MIDI incluye la letra como eventos de letra. La letra y sus cambios se guardan con el proyecto.
- El modelo queda en `~/Library/Application Support/pipoTempoIA/models`; **Quitar la IA** lo borra.
- `-DPIPO_WITH_WHISPER=OFF` compila sin esta función. La prueba `app_lyr_real` se informa como omitida salvo que el
  modelo esté instalado o se indique con `PIPO_LYRICS_MODEL=ruta`.

Comprobaciones auxiliares: `build-app/app/tests/pipo_app_snapshots <carpeta>` dibuja la ventana en PNG;
`pipo_host_check <plugin> <cancion.wav> <ai|dsp>` carga un plugin compilado y comprueba con qué motor analiza.

Windows: compilado con clang-cl desde macOS; sin probar todavía en un equipo real ni con Visual Studio.

## Uso de la línea de órdenes

```sh
build/pipotempo analyze cancion.wav [--hint BPM] [--json]
build/pipotempo conform cancion.wav salida.wav --bpm 111 --click salida-con-clic.wav
```

| Opción | Efecto |
|---|---|
| `--engine auto\|ai\|dsp` | `ai`: la red decide pulso y compás y los onsets afinan la posición. `auto` (por defecto) la usa si encuentra el modelo |
| `--model RUTA` | modelo ONNX; por defecto `beat_this.onnx` junto al programa |
| `--bpm BPM` | BPM destino (elige también el nivel del pulso: p. ej. 75 o 150) |
| `--hint BPM` | BPM aproximado del original |
| `--beats-per-bar auto\|N` | beats por compás |
| `--downbeat-offset N` | corrección manual: el primer tiempo está N beats más tarde |
| `--click clic.wav` | salida con metrónomo (acento en el primer tiempo) para comprobar de oído |
| `--tightness 0..1` | 0 suaviza mucho el mapa; 1 sigue cada beat detectado. Por defecto 0.5 |
| `--float` | salida en 32 bits float (por defecto PCM 24 bits) |

- Solo WAV.
- Los "tramos dudosos" (tiempos del original) conviene revisarlos de oído con `--click`.
- La "verificación" de `conform` usa el mismo detector: orienta, no es una medida independiente.
- Con `--engine dsp` no se detecta el primer tiempo del compás: el primer beat va a la línea de compás.
- Para distribuir: el programa necesita a su lado la librería de ONNX Runtime y el modelo.
