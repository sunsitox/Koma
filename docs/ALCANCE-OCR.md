# Alcance del motor de OCR

Estado: borrador revisado el 10 de diciembre de 2026. Actualizado el 28 de
diciembre de 2026.
Aplica al plugin `onnx_ocr` de Koma.

## Objetivo

Un motor preciso y versátil para páginas de manga y cómic. Debe ser «todo terreno»:
aguantar tipografías, tamaños y orientaciones distintas sin ajustes manuales.

## A. Texto que debe leer

| Punto | Estado actual | Prioridad |
|---|---|---|
| Diálogo en globo, horizontal | Funciona bien | Alta |
| Texto ladeado de 0 a 45 grados | Hay giro; la caja sigue recta | Alta |
| Texto vertical en chino y japonés | Funciona | Alta |
| Texto pequeño y pixelado | Hay segunda pasada; sin medir | Alta |
| Tipografías distintas: condensada, redonda, cómic | Sin tratar | Alta |
| Texto sobre dibujo, poco contraste o fondo oscuro | A medias | Alta |
| Texto curvo, que sigue la forma del globo | No existe | Media |
| Contorno, sombra o degradado | Sin tratar | Media |
| Texto muy espaciado o condensado | Sin tratar | Media |
| Manuscrito legible: rótulos dibujados a mano | Sin tratar | Media |
| Onomatopeyas | Depende de los dos anteriores | Baja |

Decisión: las onomatopeyas no urgen. Traducirlas obliga a redibujar el dibujo, y
muchas veces no hace falta. Si el motor las lee, bien; no se trabaja para ellas.

Decisión: el manuscrito libre ilegible no es parte del alcance. No se puede
resolver sin adivinar.

## B. Qué debe entregar

Hay dos modos válidos y deben convivir:

- Escaneo completo de la página: devuelve bloques, normalmente uno por línea, según
  lo que detecte.
- Selección manual de una zona: devuelve un solo texto, en una línea.

Decisión: el escaneo agrupa solas las líneas del mismo globo, si están cerca y
alineadas, en un bloque con las líneas dentro. El bloque se puede rellenar y
traducir de una vez, y el usuario puede separarlo si no le sirve. Una línea suelta
queda como un bloque de una sola línea.

Además:

1. Caja ajustada al texto, con polígono. Hoy el polígono se guarda, pero el motor
   solo escribe el rectángulo.
2. Orden de lectura correcto, para exportar y para traducir con contexto.
3. Sin duplicados, sin bloques vacíos y sin texto inventado.
4. Confianza por bloque, para que el usuario sepa qué revisar.
5. Releer una zona a mano. Ya existe al mover o cambiar el tamaño de un bloque.

## C. Idiomas

- OCR: inglés, español, japonés, chino, coreano y ruso.
- Detección automática por escritura: hangul, cirílico, CJK o latino.
- Varios idiomas en la misma página.
- Signos: comillas, apóstrofos, puntos suspensivos, signos invertidos del español y
  números.

Decisión: el idioma del OCR es independiente del idioma de traducción. Hoy la app
pasa al OCR el idioma del desplegable de traducción; eso hay que separarlo.

Decisión: el idioma de traducción lo fija el proveedor elegido, no el OCR. Se usan
las listas propias de Google, Edge, DeepL y LibreTranslate.

Faltan los modelos de coreano y de ruso. El de español ya funciona con el modelo
latino, pero no aparece en la lista.

Decisión: cada idioma usa un archivo de modelo aparte. Si el archivo está, el idioma
aparece en la lista; si no está, no aparece. Así el instalador puede dejar que el
usuario elija qué modelos copiar, sin cambiar el motor. Mientras el instalador no
tenga opciones, se copian todos.

## D. Uso en la app

1. Selector de idioma del OCR, aparte del de traducción.
2. Ajuste «rápido» o «preciso».
3. Barra de progreso y cancelar. Ya existe.
4. Caché en memoria de 8 páginas. Ya existe. No se guarda entre sesiones: el flujo
   es abrir una imagen, leer, guardar y seguir con otra.

## E. Rendimiento

- Reconocimiento de texto: debe ser rápido. Objetivo de 5 segundos por página, con
  un máximo de 10.
- Búsqueda de fuentes: puede tardar más. Se usa pocas veces.
- GPU: se aprovecha si el equipo tiene. Es opcional; el autor no puede probarlo.
- Cada modelo nuevo suma de 8 a 14 MB al instalador.

## F. Cómo saber si mejora

Sin una medida, cada cambio es a ciegas. Propuesta:

1. Una carpeta con imágenes de prueba y, para cada una, el texto correcto.
2. Un comando que compare y diga cuántas líneas salen bien, y cuáles fallan.
3. Nota separada por grupo: diálogo normal, texto pequeño, texto ladeado, texto
   vertical.
4. Criterio de aceptación: 95 % de líneas correctas en diálogo normal; 90 % en
   texto pequeño y ladeado.
5. Plan de mejora y estado medido (24-12-2026): ver `docs/PLAN-OCR-SELECCION.md`.

## G. Fuera de alcance

- Traducción. Es otro motor. Entra en el alcance de la aplicación, no en el del OCR.
- Manuscrito ilegible.
- Texto de menos de 6 píxeles de alto.
- Idiomas fuera de los seis.
- Archivos CBZ, CBR y PDF. El OCR trabaja con PNG, JPG y WebP.

## H. Decisiones tomadas

1. Escaneo: un bloque por globo, con las líneas dentro. La selección manual sigue
dando un solo texto.
2. Caché: solo en memoria, durante la sesión. No se guarda entre sesiones.
3. Coreano y ruso: modelo en un archivo aparte. El instalador decidirá qué copiar.

## I. Pendiente, fuera del OCR

- Opciones del instalador: el usuario elige qué plugins instala y qué partes de cada
  plugin mantiene. Afecta a qué modelos de OCR se copian.
- Recuperación tras un cierre inesperado: si la app se cierra sin guardar, al abrir
otra vez debe ofrecer el trabajo sin guardar. Esto es del documento, no del OCR: el
resultado del OCR ya está en el documento cuando termina la lectura.

## Estado y medidas

Medida de partida (10 de diciembre de 2026):

```
build/Koma.exe --ocr-score tests/ocr-corpus
TOTAL: 39/41 textos (95 %) con idioma auto
```

Detalle: página 1, 24/24; página 2, 11/11; página 3, 4/6. Los dos fallos son de
la página china (errores de carácter), no del inglés.

Medida final (10 de diciembre de 2026), con la regla de signos completa:

```
build/Koma.exe --ocr-score tests/ocr-corpus
TOTAL: 80/80 textos (100 %) con idioma auto
```

Detalle por imagen, con líneas y bloques que salen de la ventana:

```
ttkxwb26bt9e1.jpg          24/24  (25 líneas, 7 bloques)
a/244.jpg                  11/11  (11 líneas, 2 bloques)
a/1.png                     6/6   (15 líneas, 15 bloques)
a/1822_…_4.webp             9/9   (16 líneas, 7 bloques)
a/1997_…_18.webp           12/12  (12 líneas, 3 bloques)
a/1902_…_2.webp             7/7   (7 líneas, 2 bloques)
a/Screenshot … 055915.png   6/6   (6 líneas, 6 bloques)
a/Screenshot … 064826.png   5/5   (6 líneas, 6 bloques)
```

Ninguna imagen bajó: las que ya estaban completas siguen completas, y la captura
china que fallaba pasa de 4/5 a 5/5. Ningún texto esperado del corpus cambió en
esta medida.

Las tres páginas de cómic en inglés mejoraron de 3, 5 y 2 líneas a 16, 12 y 7, y
cada globo sale en un bloque con su texto completo.

El último texto que fallaba, en `Screenshot 2026-12-09 064826.png`, ya se
encuentra. El motor leía «弄坏的：不过算了。» y la imagen dice «弄坏的……不过算了。».

Comprobado en el modelo: `build/models/ppocrv5_dict.txt`, que es el diccionario
que carga `RecEngine` (18 383 entradas), **sí tiene** `…` en la línea 16 329. El
glifo está en el alfabeto, así que el modelo podría escribirlo, pero no lo hace:
con cuatro escalas de entrada y cuatro variantes de recorte para esa columna
devolvió `：`, `？`, `，` o un `8`, nunca puntos. Por eso el arreglo está en una
regla de signos que mide la tinta y la confianza, no en el alfabeto.

**Regla de signos** (`src/core/OcrSignRules.h`). Se aplica a cualquier línea en
chino o japonés con un solo signo de la familia `：:？?，,；;、8` y nunca en los
extremos de la línea. El signo pasa a «……» si se cumple una de las dos cosas:

- (a) su tinta cubre más de una celda de letra: ancho del signo ≥ 1,4 × ancho
  de letra;
- (b) el signo sale con poca confianza (≤ 0,80 y al menos 0,10 menos que sus dos
  vecinos) y su hueco es más ancho que una letra: ≥ 1,25 × ancho de letra.

La medida necesita al menos cuatro tramos de tinta separados en el recorte; con
un solo tramo la columna entera es un bloque y no hay celda que medir, así que
la regla no decide nada.

Cifras que separan el caso (medidas con el recorte real de cada línea):

| Línea | Signo | Confianza del signo | Vecinos | Ancho del signo | Ancho de letra | Cociente | Decisión |
|---|---|---|---|---|---|---|---|
| `弄坏的：不过算了。` | `：` | 0,599 | 0,977 | 55 px | 30 px | 1,83 | puntos suspensivos |
| `怎么样？被佳子` | `？` | 0,564 | 0,999 | 18 px | 27 px | 0,67 | se queda el `？` |
| `别说扶她了，我以前可是个纯爷们啊` | `，` | 0,513 | 0,998 | 1 tramo | 1 tramo | — | sin medida, no decide |

El `：` de la primera fila tiene casi tres veces más tinta que un `？` corriente
y más de la mitad que una letra: son los puntos, no un signo. Las filas segunda
y tercera salen con confianza parecida de baja y son las que impedían usar solo
la confianza: por eso la regla exige también el ancho. La frontera de 1,4 celdas
queda entre 0,67 y 1,83, con holgura por los dos lados. La referencia de signo
extrecho de la misma línea resultó no fiable en estos recortes (3 px, resto de
una unión de tinta), así que la comparación se hace contra el ancho de letra,
que sí se mide bien (30 y 27 px).

La rama (a) —cinco o más trazos estrechos y regulares— sigue en el motor, pero
en esta columna la tinta funde los puntos con el glifo vecino: la proyección por
columnas da tramos de `7, 22, 22, 23, 22, 22` px. La que resuelve el caso es la
rama (b), que usa la confianza por carácter que ahora emite `RecEngine`
(`charConfidences`, una por carácter de `text`).

Prueba unitaria: `pauseSignRuleUsesInkAndConfidence` en `tests/test_core.cpp`,
con los números de la tabla y con casos de activación y de no activación (signo
seguro, hueco de 1,07 y 1,33 celdas, una letra, y una línea sin anchura de
letra medible).

Agrupación en la ventana real (`--ui-blocks`) sobre la página de cómic
`a/en/ttkxwb26bt9e1.jpg`: los textos quedan en 7 bloques; cada globo, cartel o
rótulo es un bloque, con polígono escalonado en el globo de varias líneas y
polígono girado en el cartel «NICE TO MEET YOU». «Separar bloque en líneas»
sobre ese cartel lo divide en «NICE TO» y «MEET YOU», y el total pasa a 8
bloques. Ejemplo reproducible en `docs/capturas-ocr/comic-bloques.*` y
`ejemplo-ocr.*`.

Agrupación en chino y en coreano (`--ui-blocks` con idioma automático):
`a/zh/IMG_2361.webp` (un globo con dos líneas) queda en 1 bloque con el texto
`666就这啊。 这种话我出门就忘了。`; `a/ko/image0 (2).webp` (dos globos, el
segundo con cuatro líneas) queda en 2 bloques, con el globo de cuatro líneas
como un solo bloque y polígono escalonado. Ejemplos en
`docs/capturas-ocr/zh-*` y `ko-*`.

Última medida de tiempos con `--bench-ocr`, compilación final: página 1, 4,2 s;
página 2, 4,0 s; `Screenshot … 064826.png`, 3,2 s; página 3, 3,2 s. Todas por
debajo de 5 s.

Tiempos con `--bench-ocr`, mediana de cuatro pasadas (medida anterior a estos
cambios): página 1, 4,4 s (de 4,2 a
4,7); página 2, 3,8 s (de 3,6 a 4,2); página 3, 2,4 s (de 2,3 a 2,7). Todas por
debajo de 5 s en cada pasada, no solo de media.

Desglose en la página 1: carga 0,62 s, detección 2,56 s, preproceso 0,22 s,
reconocimiento 0,89 s. Antes el reconocimiento era 1,44 s en serie; ahora va
repartido entre hilos, con el mismo modelo en cada uno (una sesión de ONNX se
puede usar desde varios hilos).

De dónde salía el tiempo, antes de esto: la detección girada en idioma automático
costaba una segunda pasada completa (2,1 s en la página 1). Ahora solo corre si
la pasada directa ve columnas o la página sale vacía. Además, una página de
1920 px entraba en dos baldosas solapadas; con baldosas de 2048 entra en una. Y
el detector trabaja con seis hilos en lugar de dos.

Hecho:

- Comando `--ocr-score` y corpus en `tests/ocr-corpus`.
- `--lang` en `--ocr`, para probar cada idioma.
- Coreano y ruso con modelo propio; el idioma aparece solo si el modelo está.
- Selector «Idioma del OCR», separado del de traducción.
- Detección automática de escritura en modo automático.
- Polígono que sigue la inclinación de la línea.
- Agrupación de las líneas de un globo y acción «Separar bloque en líneas».
- Relectura con binarización y con el negativo cuando hay poco contraste.
- Rótulos curvos: la línea se parte en trozos y cada trozo se endereza aparte.
- El visor dibuja el polígono del bloque, no el rectángulo: la caja sigue la
  inclinación del rótulo.
- Polígono girado también al agrupar líneas ladeadas de un mismo globo.
- Comando `--ui-blocks <imagen> <salida.txt> [captura.png]`: escanea por la ruta
  real de la ventana, escribe bloque, rectángulo, polígono y texto, guarda una
  captura del visor y ejecuta «Separar bloque en líneas» sobre un bloque.
- Reconocimiento de líneas en paralelo, hasta cuatro hilos, compartiendo las
  sesiones de modelo en lugar de cargar copias.
- Baldosas en paralelo, con hasta tres sesiones.
- Intento de usar DirectML si el runtime lo trae. El runtime instalado es solo
  CPU, así que hoy no se activa y no se pudo probar.
- Detector: la sigmoide solo se aplica si el mapa trae valores fuera de [0,1]. Con
  un valor que se pasaba de 1 por redondeo, el fondo subía a 0.5 y toda la página
  quedaba como una sola mancha de texto que se comía las líneas.
- Detector: una banda fina y larga (5 o 6 px de alto, el renglón real mide 13) ya
  cuenta como línea. Antes se descartaba por baja y se perdían renglones de globo.
- Detector: una caja mayor que el 40 % de la página se vuelve a detectar dentro
  con umbral 0.5 y 0.7, que separa el texto del fondo.
- Chino y japonés: cada columna se lee a 48, 64 y 80 px de altura de entrada y se
  queda la lectura más segura que no pierda glifos.
- Corpus ampliado a 80 textos con las tres páginas de cómic de `a/` y las dos
  capturas del manhua chino.
- Dos textos del corpus estaban mal transcritos por mí y se corrigieron mirando
  la imagen: en `1902_…_2.webp` va «ABLE. STILL,» (punto, no coma) y en
  `Screenshot … 064826.png` va «弄坏的……不过算了.» (puntos suspensivos, no `？`).
- Columna china o japonesa: se lee también con un margen blanco alrededor. Sin
  ese margen el primer y el último glifo llegan cortados y `一` sale como `よ`.
  Se acepta la lectura con margen solo si no pierde glifos ni baja la media, y
  solo si cambia alguna letra (un signo nunca se cambia por este camino).
- Entre dos lecturas con las mismas letras y los mismos signos manda la
  confianza, así que la lectura con los espacios bien puestos gana. Si los
  signos cambian, se queda la que conserva más signos: así no se pierde un
  apóstrofo ni se cambia un punto por una coma.
- Caja alta: una sola minúscula entre mayúsculas («RIGHT NOw») se sube cuando el
  resto de la línea va en caja alta.

Pendiente:

- Falta ampliar el corpus con más páginas por idioma.

Capturas de ejemplo (actualizadas el 28 de diciembre de 2026):

- `docs/capturas-ocr/comic-ventana.png`: ventana real de Koma con la página de
  cómic `a/en/ttkxwb26bt9e1.jpg` abierta tras «Detectar texto». Se ven los 7
  bloques marcados sobre la página y en la lista «Blocks» (globos, el cartel
  «NICE TO MEET YOU», «Hmm?», «DOG!!» y una nota al margen).
- `docs/capturas-ocr/comic-bloques.png`: la misma página con los 7 bloques
  dibujados sobre el visor.
- `docs/capturas-ocr/comic-bloques.png.separado.png`: tras «Separar bloque en
  líneas» sobre el cartel «NICE TO MEET YOU» (8 bloques: «NICE TO» y
  «MEET YOU»).
- `docs/capturas-ocr/comic-bloques.txt` y `comic-bloques.txt.separado.txt`:
  volcado de bloques correspondiente.
- `docs/capturas-ocr/zh-ventana.png`: ventana real con el globo chino
  `a/zh/IMG_2361.webp` abierto tras «Detectar texto» (1 bloque).
- `docs/capturas-ocr/zh-bloques.png` y `zh-bloques.txt`: la misma imagen con el
  bloque dibujado sobre el visor y su volcado.
- `docs/capturas-ocr/ko-ventana.png`: ventana real con la página coreana
  `a/ko/image0 (2).webp` abierto tras «Detectar texto» (2 bloques; el globo de
  cuatro líneas es un solo bloque).
- `docs/capturas-ocr/ko-bloques.png` y `ko-bloques.txt`: la misma página con los
  bloques dibujados sobre el visor y su volcado.
- `docs/capturas-ocr/ejemplo-ocr.png`: bloques detectados sobre la imagen
  sintética `a/ocr-test/clean-printed-paragraph.png`.
- `docs/capturas-ocr/ejemplo-ocr.png.separado.png`: la misma vista tras «Separar
  bloque en líneas».
- `docs/capturas-ocr/ejemplo-ocr.txt` y `ejemplo-ocr.txt.separado.txt`: volcado
  de bloques correspondiente.

## Imágenes difíciles nuevas (23 de diciembre de 2026)

Se añadieron 17 imágenes a `a/` con contextos difíciles: texto curvo o muy pegado,
columnas muy juntas, tipografías gruesas de color y páginas en coreano, japonés y
chino. Cambios generales (no por imagen) en `plugins/onnx_ocr/OnnxOcrPlugin.cpp`:

- Columnas verticales: ya no se descartan cajas altas y estrechas del detector
  directo; el mínimo de columna baja a alto ≥ 18 y ancho ≥ 6. Las columnas ya no
  pasan por el recorte de filas `textCropRect` (cortaba radicales: `别`→`易`).
- Fusión de columnas duplicadas: el solape se mide por par (antes con un valor
  global que juntaba columnas lejanas).
- Orden de lectura en vertical: la tolerancia de alineación es proporcional al
  ancho de la columna; con 20 px fijos, columnas de 14–20 px salían desordenadas.
- Coreano en modo automático: se acepta la lectura con hangul frente a una base
  latina dudosa (letras ≤ 3, CJK, dígitos o confianza < 0,78) con umbral
  `min(mejor − 0,1; 0,5)` y reintento a 64 px si la confianza < 0,75. Se conservan
  frases cortas de una letra CJK o hangul con signo (`왜??`, `何？`).
- Chino y japonés: reintento a 64 y 72 px y con margen blanco si la confianza es
  baja, sin perder glifos ni puntos suspensivos.
- Máscaras nuevas: tinta de color (`coloredInkBinary`, fondo por color dominante
  y recorte a la banda central de filas) y tinta neutra (`neutralInkBinary`).
- Columna vertical sin CJK o con confianza < 0,8 se relee como japonés y se queda
  si aparece CJK y sube ≥ 0,04.
- Filtro final: una columna vertical no se borra por un fragmento horizontal.
  Si solo una es vertical y el solape supera el 60 %, se elimina el fragmento.
- Puntuación final: si la máscara limpia da las mismas letras con `。` donde el
  recorte original dio `！`, se queda el `。` (si la confianza no cae más de 0,02).

Ronda final (misma fecha), en `plugins/onnx_ocr/OnnxOcrPlugin.cpp`:

- Imágenes pequeñas: subida 2× para la detección cuando el lado menor < 128 y el
  mayor ≤ 1600 (`02.webp` pasa de 0 regiones a leer `太不要脸了。`).
- Páginas oscuras: segunda pasada de detección con máscara de color
  (`coloredDetectionMask`); añade la columna roja de `lastp.webp` y el título de
  `IMG_9369.webp`.
- Léxico de palabras frecuentes (`data/lexicon_ja.txt`, `lexicon_ko.txt`,
  `lexicon_zh.txt`, origen hermitdave/FrequencyWords, MIT) sobre lecturas
  alternativas del CTC (`recognizeAlternatives`, 4 hypotheses): elige la lectura
  que mejor se segmenta en palabras (corrige `可？`→`何？`) y prefiere `。` sobre
  `！` y `…` sobre `：` con las mismas letras (corrige `不：不要走！`→`不…不要走。`).
- Tabla de ortografía japonesa (`data/kanji_ja.txt`, formas simplificadas →
  shinjitai) y partícula `ダ/タ`→`だ/た` tras `ん` en líneas con hiragana:
  `手强いんタ`→`手強いんだ`, `出すんダ`→`出すんだ`.
- Segunda opinión con el modelo PP-OCRv4 legacy ya presente (`rec.onnx` +
  `ppocr_keys_v1.txt`) solo si el léxico no baja la cobertura: mantiene `無視？`
  (evita `無视`) y corrige `难防`→`难吃` en `IMG_9369.webp`.
- Uno o dos glifos perdidos por columna: `…` y vocal larga `ー` se recuperan de
  las alternativas (`マリニエル`→`マリニエール`); `何？` en `imsage.webp`.

Medición reproducible del conjunto nuevo (referencia versionada
`tests/ocr-corpus-dificiles/casos.txt`, 111 textos esperados; acierto por texto:
las letras/cifras normalizadas deben aparecer en alguna región; `@sin-texto` pasa
si todas las regiones tienen confianza < 70 %):

```
python tools/score_ocr_dificiles.py
```

Resultado final en la raíz: **68/111 textos (61,3 %)**, código de salida 0.
Detalle por imagen:

| Imagen | Acierto | Regiones |
|---|---|---|
| `02.webp` | 1/1 | 5 |
| `03.jpg` | 16/16 | 17 |
| `Captura_de_tela_2026-12-14_164857.webp` | 0/4 | 2 |
| `IMG_2361.webp` | 2/2 | 2 |
| `IMG_9369.webp` | 10/11 | 12 |
| `Screenshot_2026-10-24_212312.webp` | 3/9 | 9 |
| `Screenshot_20260718_182844_Drive.webp` | 4/5 | 5 |
| `Screenshot_20261011_205704.webp` | 3/4 | 5 |
| `coming_off.webp` | 0/1 | 1 |
| `corocoro_15-05.webp` | 11/21 | 19 |
| `image.webp` | 1/1 (`@sin-texto`) | 0 |
| `image0 (2).webp` | 5/5 | 5 |
| `imagme.webp` | 4/5 | 5 |
| `imasge.webp` | 4/16 | 16 |
| `imsage.webp` | 3/3 | 3 |
| `lastp.webp` | 0/6 | 4 |
| `signboard.webp` | 1/1 (`@sin-texto`) | 2 |

Contribución medida de las fuentes de datos nuevas (misma orden, con el archivo o
la fuente desactivados):

| Fuente | Sin ella | Con ella | Efecto |
|---|---|---|---|
| Léxico ja/ko/zh + tabla `kanji_ja` (léxicos retirados de `build/models`) | 66/111 (59,5 %) | 68/111 (61,3 %) | +2 en `corocoro` (`手強いんだ`, `無視？`) |
| PP-OCRv4 legacy `rec.onnx` (`ET_OCR_NO_LEGACY=1`) | 66/111 (59,5 %) | 68/111 (61,3 %) | +1 en `IMG_9369` (`难吃`) |

Techo duro cuantificado tras intentarlo: `Captura` (texto gris fino de 14 px:
subida 2×/3× y binarización no mejoran; 0/4), `coming_off` (rótulo rojo casi
ilegible: máscara dilatada/cerrada da 0 regiones; 0/1), `signboard` (caligrafía
decorativa), `lastp` (rótulo rojo y texto pequeño; 0/6), columnas de `imasge`
cortadas en el borde superior y `미친놈` coreano (las alternativas del modelo no
producen la palabra; 4/5).

Corpus existente: `--ocr-score tests/ocr-corpus` = 80/80 (100 %) en la raíz;
`--check-plugins` OK; `test_core onlineFontsListAndCssParsing` verde.

## Orden de trabajo propuesto

1. Medida: corpus y comando de comparación (grupo F).
2. Geometría y entrega: polígono, orden de lectura, unión y separación de bloques
   (grupo B).
3. Idiomas: modelos de coreano y ruso, selector propio, detección automática
   (grupo C).
4. Cobertura: texto curvo, contraste, tipografías (grupo A).
5. Rendimiento: paralelo y GPU (grupo E).

