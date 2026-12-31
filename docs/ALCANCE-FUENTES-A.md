# Detección de tipografías sobre `a/` — resultado final

Fecha de la medición: 2026-12-23 (bench completo, 44 imágenes de `a/`,
también las de sus subcarpetas).
Salida completa: [`docs/bench-font-a.txt`](bench-font-a.txt).
Medición anterior solo con las 19 imágenes de la raíz de `a/`:
[`docs/bench-font-a-19.txt`](bench-font-a-19.txt).

## Cómo reproducirlo

```bash
export PATH="$PWD/.toolchain/qt/bin:$PWD/.toolchain/qt/Tools/mingw1310_64/bin:$PATH"
QT_QPA_PLATFORM=offscreen ./build/Koma.exe --download-fonts
QT_QPA_PLATFORM=offscreen ./build/Koma.exe --font-bench a/* > docs/bench-font-a.txt
```

Cada ruta del bench puede ser una imagen o una carpeta: de una carpeta se toman
todas las imágenes, también las de sus subcarpetas (por eso `a/*` incluye la
carpeta `a/[Libi-Dos] Gravity Fallsf`). El bench usa la misma biblioteca que la
ventana: fuentes del proyecto, fuentes instaladas y las carpetas de los
proveedores activos en `%APPDATA%/Koma/Koma/online-fonts/` (lo que marque
Ajustes → Tipografías).

## Tolerancia a los artefactos de OCR (cambios de esta medición)

El comparador (`plugins/font_matcher/FontMatcherPlugin.cpp`) ahora tolera de
forma general los espacios y signos que el OCR mete dentro del texto:

- **Normalización del texto antes de comparar** (`normalizeMatchText`): une
  espacios repetidos, quita el espacio antes de un signo de cierre (`. , ! ? ;
  : % ) ] }` y comilla recta de cierre, no el apóstrofo) o después de uno de
  apertura (`( [ { "`), como `patreon .com` → `patreon.com`, y unifica signos
  que el OCR confunde (comilla curva, espacio duro, punto medio `·` → `.`,
  guiones largos). No cambia letras ni mayúsculas.
- **Palabras partidas** (`looksLikeSplitOcrText`): si hay un fragmento de una
  letra que no es una palabra real (`A`, `I`) o varios fragmentos de una o dos
  letras seguidos (`FI N ISH ED`, `U ARE SOCH`), se repite la comparación
  completa con el texto unido (`FINISHED`, `UARESOCH`) y se queda la mejor
  nota; así la fuente correcta no se pierde si el texto con espacios la dejaba
  fuera de las primeras candidatas.
- **Reintento sin espacios más amplio**: el reintento con el texto pegado ya no
  se limita a las candidatas más anchas que el recorte ni a las 24 primeras;
  se prueba en las 48 mejores en los dos sentidos y solo suma si mejora.

Resultado de estos cambios sobre bloques con el mismo texto OCR (medición
anterior → nueva):

| Imagen | Texto | Antes | Ahora | Fuente nueva |
|---|---|---|---|---|
| OKF-6.jpg | `https://www·deviantart·com/harafung` | 56% | 60% (+4) | Sriracha — Regular |
| 30_STARBREAKER_EN_PAGE_030.png | `patreon .com/MrMelted` | 75% | 79% (+4) | Comic Mono — Normal |
| 18_STARBREAKER_EN_PAGE_018.png | `WAIT.` | 51% | 52% (+1) | Skatone — Regular |

Las filas con nota positiva son artefactos de espacio/signo que el comparador
ya absorbe; no hay bloques que bajaran de nota con el mismo texto. Además, en
`OKF-6.jpg` el bloque de la URL pasó de 56% a 60% (utilizable) y el bloque 1
de esa imagen cambió de muestra a otra de 69% (antes 67%); en total los
utilizables ≥60% impresos suben de 88 a 89 y la media de utilizables de 67,04%
a 67,14%. La fuente de `S ITALIAN DELI` cambia de Lalezar a Carter One con la
misma nota (64%).

Los ejemplos `FI N ISH ED` (59%), `ESIST, LOUE` (27%), `SERIOLSLY?` (58%),
`THE ROG HEAD` (36%) y `U ARE SOCH` (33%) no suben con estos cambios: al
inspeccionar el recorte, `ESIST, LOUE` es un recorte de tres líneas manuscritas
superpuestas, `SERIOLSLY?`/`THE ROG HEAD`/`U ARE SOCH` tienen letras mal leídas
por el OCR y `FI N ISH ED` ya se compara también como `FINISHED` (59,5% con
Coconat: el cartel tiene más espaciado entre letras que cualquier fuente del
catálogo). Quedan como techo en la sección siguiente.

Comprobación de esta medición: la raíz compila, `--check-plugins` responde
`OK: base lista` y `test_core onlineFontsListAndCssParsing` da 3 passed / 0 failed.

## Fuentes de datos añadidas: FontSpace

- Proveedor nuevo `fontspace` (FontSpace, `https://www.fontspace.com`), 19
  proveedores en total. Aparece como casilla en Ajustes → Tipografías y entra
  activo en ajustes existentes con la migración `kProvidersVersion = 6`
  (`providersAddedInVersion6()`); también está en la lista por defecto.
- Lista curada `fontSpaceFonts()`: 78 familias de rótulo de cómic/manga.
  Descarga: `GET https://www.fontspace.com/get/family/<code>` (ZIP, con Referer).
- Descargado en esta máquina: **67 de las 78 familias = 173 archivos TTF/OTF**
  en `online-fonts/fontspace`. Fuentes en línea totales: 512 → **685**.
- Las 11 familias restantes devolvieron HTTP 429 de FontSpace (límite por
  ventana de tiempo). No es un fallo del código: los ZIP descargados llevan
  marcador `.done-fontspace-<code>` y una ejecución posterior de
  `Koma.exe --download-fonts` completa el resto. En esta medición no se
  reintentaron (siguen bloqueadas por 429); se usan las 173 disponibles.

## Resultado global

| Ámbito | Bloques | Media | ≥60% | ≥70% |
|---|---|---|---|---|
| Todos los bloques evaluados | 188 | 62% | 119 (63,3%) | 75 (39,9%) |
| **Utilizables (≥8 letras)** | **110** | **67%** | **88 (80,0%)** | **50 (45,5%)** |

`fiables` (≥0,60): 119 de 188 bloques. Las 44 imágenes de `a/`
(incluidas las 10 páginas `009`–`018` y las 15 páginas de
`[Libi-Dos] Gravity Fallsf`) producen los bloques de la tabla; solo los que
tienen recorte y texto válidos llegan al comparador, y los que tienen ≥8 letras
describen una tipografía.

## Resultado por imagen (bloques utilizables, ≥8 letras)

| Imagen | Bloques evaluados | Utilizables | Media util. | ≥60% | ≥70% |
|---|---:|---:|---:|---:|---:|
<!-- por imagen: contado sobre el porcentaje redondeado que imprime el bench; los totales globales son los del bench -->
| 0009.jpg | 0 | 0 | – | 0 | 0 |
| 001.jpg | 8 | 7 | 77% | 7 | 7 |
| 009_1_8t_P.png | 5 | 5 | 62% | 3 | 0 |
| 010_1_9t_P.png | 3 | 3 | 72% | 3 | 2 |
| 011_1_10t_P.png | 3 | 3 | 62% | 3 | 0 |
| 012_1_11t_P.png | 3 | 3 | 64% | 2 | 0 |
| 013_1_12t_P.png | 6 | 5 | 64% | 4 | 2 |
| 014_1_13t_P.png | 5 | 5 | 69% | 4 | 2 |
| 015_1_14t_P.png | 4 | 3 | 69% | 3 | 1 |
| 016_1_15t_P.png | 8 | 7 | 67% | 7 | 1 |
| 017_1_16t_P.png | 6 | 5 | 60% | 4 | 0 |
| 018_2t_P.png | 3 | 2 | 62% | 1 | 0 |
| 02_0001b.jpg | 12 | 0 | – | 0 | 0 |
| 1.png | 0 | 0 | – | 0 | 0 |
| 14_STARBREAKER_EN_PAGE_014.png | 2 | 1 | 79% | 1 | 1 |
| 1822_2026_06_15_Wendys_Dream_1871_1885_by_AlavGTS_1345383663_4.webp | 9 | 4 | 54% | 2 | 1 |
| 18_STARBREAKER_EN_PAGE_018.png | 3 | 2 | 54% | 1 | 1 |
| 1902_2026_07_30_Wendys_Dream_1938_1947_by_AlavGTS_1362507911_2.webp | 2 | 2 | 65% | 1 | 1 |
| 1997_2026_09_23_Wendys_Dream_2018_2035_by_AlavGTS_1383946177_18.webp | 3 | 2 | 74% | 2 | 2 |
| 244.jpg | 2 | 2 | 69% | 2 | 1 |
| 30_STARBREAKER_EN_PAGE_030.png | 5 | 3 | 67% | 2 | 2 |
| 32_STARBREAKER_EN_PAGE_032.png | 5 | 3 | 75% | 3 | 3 |
| OKF-6.jpg | 2 | 2 | 64% | 2 | 0 |
| Screenshot 2026-12-09 055915.png | 0 | 0 | – | 0 | 0 |
| Screenshot 2026-12-09 064826.png | 1 | 0 | – | 0 | 0 |
| 01_sample_d888487d97ae384b624b329a7ec1276d.png | 7 | 4 | 76% | 3 | 3 |
| 02_sample_c7091ea4baba51c2a9c7f442cb9f5704.png | 11 | 3 | 32% | 0 | 0 |
| 03_sample_bf9f2e3ee73e648032a06dca37a77624.png | 2 | 1 | 87% | 1 | 1 |
| 04_sample_a89de66f66efce6a243e1fb78064f8ea.png | 2 | 2 | 72% | 2 | 1 |
| 05_sample_9e46d80c77055ea533c2d3c220f538a9.png | 3 | 3 | 80% | 3 | 3 |
| 06_sample_a792c8fa6feff5886d9bd84f0fd71327.png | 2 | 0 | – | 0 | 0 |
| 07_sample_c46efc971e103a212d35ef258d77a40d.png | 1 | 0 | – | 0 | 0 |
| 08_sample_6ffffe3ea2562fe1bc2957ad1210f209.png | 1 | 0 | – | 0 | 0 |
| 09_sample_a7554b02bd774cb363708eb99afb7789.png | 2 | 1 | 76% | 1 | 1 |
| 10_501651f214892e082b8e5648e0b3cdd0.png | 4 | 2 | 80% | 2 | 2 |
| 11_adfe062167d716ee9cfad01dc77509d3.png | 8 | 3 | 75% | 3 | 3 |
| 12_8181793413f0d8e6bd778113782e469f.png | 5 | 4 | 73% | 4 | 3 |
| 13_f080dd19f762c138588c8ee9abd61073.png | 1 | 0 | – | 0 | 0 |
| 14_sample_60246bb1e614cb3d5a09379bf2ad7b38.png | 2 | 1 | 31% | 0 | 0 |
| 15_sample_0494c2b0218c08a7a81ea46f930df3e5.png | 4 | 1 | 55% | 0 | 0 |
| image0.webp | 1 | 0 | – | 0 | 0 |
| images.jpg | 2 | 0 | – | 0 | 0 |
| my_mega_micro_life_8_6_by_boomgts_dhrlv31-fullview.jpg | 23 | 14 | 69% | 12 | 8 |
| ttkxwb26bt9e1.jpg | 7 | 2 | 64% | 1 | 0 |

## Aciertos con las fuentes FontSpace (medición anterior)

| Imagen | Texto | Antes | Ahora |
|---|---|---|---|
| 001.jpg | AND HUMANS WERE ABLE | 71% Anime Ace 2.0 BB | 77% Bubble Sans X |
| 001.jpg | FULFILL THEIR | 70% Jua | 78% Expressway |
| 001.jpg | SUDDENLY | 76% Anime Ace | 79% Anime Ace |
| 1822_Wendys | REPAY ME? NO NEED FOR THAT. | 69% Anime Ace 2.0 BB | 77% Bubble Sans X |
| 1902_Wendys | COUNT THE BULGES AND STRETCHED | 72% Anime Ace | 77% Bubble Sans X |
| 244.jpg | RIGHT NOW, CHRISTIE? CAN YOU | 69% Komika Text Bold | 70% Bubble Sans |
| 30_STARBREAKER | BIRTHDAY | 45% Comic Neue Bold | 51% Takezo Black |
| 32_STARBREAKER | THE NICER IT FELT! | 73% Anime Ace | 77% QR Ames Beta |
| my_mega_micro | DEGRADING... | 38% Nanum Pen | 41% Manga Speak Bold |
| my_mega_micro | PUT ON ONE OF | 77% Comic Neue Bold | 78% Takezo Bold |

## Techo: bloques utilizables que siguen por debajo de 60%

Quedan 21 bloques utilizables por debajo de 60% en las 44 imágenes
(media global de utilizables 67%; 50 de 110 ≥70%):

| Imagen | Nota | Texto OCR | Motivo |
|---|---:|---|---|
| 02_sample_c7091ea4baba51c2a9c7f442cb9f5704.png | 27% | `ESIST, LOUE` | |
| 18_STARBREAKER_EN_PAGE_018.png | 30% | `I'M FLYING!?` | |
| 14_sample_60246bb1e614cb3d5a09379bf2ad7b38.png | 31% | `Look AT ME DiPPER!` | |
| 02_sample_c7091ea4baba51c2a9c7f442cb9f5704.png | 33% | `U ARE SOCH` | |
| 1822_2026_06_15_Wendys_Dream_1871_1885_by_AlavGTS_1345383663_4.webp | 36% | `THE ROG HEAD` | |
| 02_sample_c7091ea4baba51c2a9c7f442cb9f5704.png | 36% | `BEING SUCHA` | |
| 017_1_16t_P.png | 36% | `LETSSEEIFIT WORKS!` | |
| 1822_2026_06_15_Wendys_Dream_1871_1885_by_AlavGTS_1345383663_4.webp | 41% | `Morzaree` | |
| my_mega_micro_life_8_6_by_boomgts_dhrlv31-fullview.jpg | 41% | `DEGRADING...` | |
| 013_1_12t_P.png | 50% | `HIMEGA! DID YOUSLEEP WELL?~` | |
| 30_STARBREAKER_EN_PAGE_030.png | 51% | `BIRTHDAY` | |
| 1902_2026_07_30_Wendys_Dream_1938_1947_by_AlavGTS_1362507911_2.webp | 53% | `BEL WENT TO THE CLOSEST MIRROR TO BEGIN...` | |
| 01_sample_d888487d97ae384b624b329a7ec1276d.png | 55% | `i love you <3` | |
| 15_sample_0494c2b0218c08a7a81ea46f930df3e5.png | 55% | `hey sixen,` | |
| 009_1_8t_P.png | 56% | `REALLY? OMG!` | |
| 014_1_13t_P.png | 57% | `A BOX THAT CONTAINED THIS COLLAR` | |
| 009_1_8t_P.png | 57% | `I'LL JUST PLAY VIDEO GAMES AS` | |
| 018_2t_P.png | 58% | `WHATEVERJUST PLAY STHELSE` | |
| my_mega_micro_life_8_6_by_boomgts_dhrlv31-fullview.jpg | 58% | `MORE TOE WIGGLING!` | |
| 012_1_11t_P.png | 58% | `SERIOLSLY?` | |
| ttkxwb26bt9e1.jpg | 59% | `FI N ISH ED` | |

Causas comprobadas al inspeccionar los recortes (no se pueden arreglar de forma
general tocando el texto):

1. **OCR que lee mal las letras** (no es espaciado): `SERIOLSLY?` es
   «SERIOUSLY?» con una letra cambiada; `THE ROG HEAD`, `HIMEGA!`,
   `U ARE SOCH`, `WHA E` son lecturas erróneas de rótulos con contorno o
   manuscritos. El comparador dibuja el texto que recibe: si una letra no es la
   del cartel, esa letra no puede coincidir.
2. **Palabras pegadas sin espacio** (`LETSSEEIFIT WORKS!`, `BEING SUCHA`,
   `YOU SLEEP` → `YOUSLEEP`, `WHATEVERJUST`): el OCR no separa palabras y la
   fuente candidata se dibuja con otro reparto de huecos. Separar por el hueco
   real de la tinta exige un diccionario o un alineado de huecos que este pase
   no hace; queda como mejora de OCR.
3. **Recortes que mezclan varias líneas o cortan la palabra** (`ESIST, LOUE`
   abarca tres líneas manuscritas superpuestas; `Look AT ME DiPPER!` corta el
   globo): el recorte no contiene una sola línea limpia.
4. **Manuscrita fina de ~24 px o relleno sobre degradado** (`DEGRADING...`,
   `I'M FLYING!?`, `BIRTHDAY`, `BEL WENT TO THE CLOSEST MIRROR...`): quedan
   pocos píxeles de forma por letra y el contorno/relleno tapa el trazo.
5. **Rótulos de una o dos palabras**: pocos glifos para separar familias
   parecidas.
6. **`FI N ISH ED` (59%)**: el reintento con el texto unido ya da 59,5% con
   Coconat; el cartel tiene un espaciado entre letras más ancho que el de la
   fuente y no hay en el catálogo una familia que lo reproduzca mejor. El OCR
   partido ya no es el límite.

Más fuentes solo pueden subir la nota máxima por bloque, y ya se añadieron 173
fuentes de FontSpace; lo que queda bajo es techo del OCR/recorte o de la
biblioteca.

## Plan de mejora

1. Completar las 11 familias de FontSpace restantes cuando expire el 429
   (`Koma.exe --download-fonts`) y repetir el bench.
2. Mejorar el OCR de rótulos: corrección con diccionario/confianza y separación
   de palabras pegadas antes de comparar.
3. Probar un preprocesado de contorno más fino para rótulos de ~24 px con
   relleno.

## Evidencia de UI: FontSpace en Ajustes → Tipografías

Comando reproducible (abre el diálogo real de Ajustes por el mismo camino que el
usuario, va a la pestaña Tipografías, desplaza hasta FontSpace, cambia la casilla,
pulsa Aceptar y comprueba que el cambio persiste y se restaura):

```bash
QT_QPA_PLATFORM=offscreen ./build/Koma.exe --font-provider-check docs/capturas-fontspace
```

Resultado de la comprobación (log completo en
[`docs/evidencia-fontspace.txt`](evidencia-fontspace.txt)):

```
FONTSPACE_UI_INICIAL: activo=0 total=13
FONTSPACE_UI_PESTANA: pestana=4/5 titulo="Typography"
FONTSPACE_UI: encontrada=1 visible=1 habilitada=1 marcable=1 texto="FontSpace" antes=0 despues=1 estado=OK
FONTSPACE_PERSISTE_CAMBIO: esperado=1 guardado=1 -> OK
FONTSPACE_PERSISTE_REINICIO: OK
FONTSPACE_REABIERTO: visible=1 marcada=1 -> OK
FONTSPACE_RESTAURADO: activo=0 -> OK
FONTSPACE_UI_RESULTADO: OK
```

Capturas del diálogo Ajustes → Tipografías desplazado hasta la sección de sitios
(actualizadas el 28 de diciembre de 2026):

- `docs/capturas-fontspace/ajustes-tipografias-fontspace.png`: FontSpace desmarcada (13 de 19 activos).
- `docs/capturas-fontspace/ajustes-tipografias-fontspace-cambiada.png`: FontSpace marcada tras pulsar la casilla (14 de 19 activos).
- `docs/capturas-fontspace/ajustes-tipografias-fontspace-reabierto.png`: diálogo reabierto; FontSpace sigue marcada (persistió).

La casilla es visible y accesible desplazando la pestaña; no está cortada ni
oculta (queda la última de la lista de 19 proveedores). La comprobación busca la
pestaña por título («Typography»), porque el orden de pestañas puede cambiar
entre versiones.

Arranque: `Koma.exe --check-plugins` → `OK: base lista`.

## Estado de los tests (medición del 22 de diciembre de 2026)

- `onlineFontsListAndCssParsing`: **PASA** en ejecución aislada y con la suite
  completa: `3 passed, 0 failed`. Incluye las comprobaciones nuevas del
  proveedor: `ids.contains("fontspace")` y `checkSlugList(et::fontSpaceFonts())`.
  No es un fallo real de integración del parser ni preexistente: pasa antes y
  después de los cambios de proveedor.
- Suite completa: `54 passed, 3 failed, 6 skipped`. Los 3 fallos son ajenos a
  los proveedores de fuentes y al comparador:
  `tiltedBlockKeepsAngleAndDeskewsCrop` (geometría del recorte inclinado),
  `fontLibraryRejectsMissingFolderAndDisables` (espera la familia «Unmasked BB»
  en una biblioteca temporal) y `ocrInsertsWordSpaces` (espacios del OCR:
  `NOT WEARING ONE OE THOSE`). El proyecto no es un repositorio git, no hay
  commit de línea base; ya fallaban en las ejecuciones anteriores a FontSpace
  con el mismo resultado (54/3/6).

## Recorte completo de rótulos grandes (2026-12-29)

Causa de los resultados sin parecido en las páginas grandes
`a/Starbreaker in - The Perfect Fit 1..4.png` (6444x8970): la caja que devuelve
el detector es una banda fina (cerca de la mitad del alto de la letra) y, en
letra grande, el margen fijo de 15 px de `textCropRect` no alcanzaba: el bloque
recortaba por arriba, abajo y en los extremos. El comparador recibía letras
mutiladas (y, al tocar el borde, invertía la tinta y solo veía las
contraformas), por eso proponía tipografías que no se parecían. En líneas
ladeadas, `fittedLineQuad` y la franja del OCR también calculaban el grosor a
partir de esa banda fina y recortaban el trazo.

Cambios en `plugins/onnx_ocr/OnnxOcrPlugin.cpp`:
- `textCropRect`: en cajas de más de 20 px el margen crece con la caja
  (`0.8 * alto`, máx. 200 px) y el recorte se ajusta también en horizontal a la
  tinta de la banda elegida. La letra pequeña conserva su recorte calibrado.
- `fittedLineQuad` y la franja orientada del OCR piden una franja generosa
  (alto suficiente para la letra y margen a los lados); `textCropRect` se queda
  con la banda de tinta central.

Bench de tipografías (`--font-bench`) sobre las cuatro páginas nuevas:

| Página | Bloques | Media | Fiables (≥60%) | Utilizables ≥8 letras |
|---|---:|---:|---:|---:|
| 1 (antes) | 10 | 35% | 1 | 3 bloques, media 33% |
| 1 (después) | 7 | 64% | 5 | 2 bloques, media 81% |
| 2 (después) | 9 | 64% | 5 | 3 bloques, media 79% |
| 3 (después) | 3 | 68% | 3 | 3 bloques, media 68% |
| 4 (después) | 7 | 77% | 6 | 2 bloques, media 82% |

Ejemplos de la página 1 (antes → después): `GOODNESS MY DISGUISE` 31% → 69%,
`COSTUME AND THRIFT` 36% → 82%, `STORE IN HELL TOOK` 26% → 78%,
`SCOURING EVERY` 28% → 75%, `PIECES ARE TINY` 33% → 65% y `MOST OF THESE`
26% → 81%. Los rótulos pasan de fuentes sin relación (DK Drop Dead Gorgeous,
CCKillJoy) a rotulación cercana (CCVictorySpeechLower, CCSamaritanLower,
Wild Words, Atama...).

Comprobación: `--ocr-score tests/ocr-corpus` 80/80 (100 %) y
`--ocr-score tests/ocr-corpus-lang/en --lang en` 20/20 (100 %).

Queda por debajo el rótulo de color sobre dibujo (`SLEEPING`, 35%) y el logotipo
del título (`LOSTR`, 23%): no son letra negra sobre fondo liso y su máscara de
tinta no está resuelta.
