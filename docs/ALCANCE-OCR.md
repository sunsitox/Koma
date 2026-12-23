# Alcance del motor de OCR

Estado: borrador revisado el 10 de diciembre de 2026.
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

Agrupación en la ventana real (`--ui-blocks`): la página 1 pasa de 25 líneas a 7
bloques (un globo por bloque, y el cartel «NICE TO MEET YOU» en uno, con polígono
girado de cuatro esquinas); la página 2, de 11 líneas a 2 bloques (los dos
bocadillos); las columnas chinas quedan sueltas, sin agrupar. «Separar bloque en
líneas» sobre el cartel deja 8 bloques, con «NICE TO» y «MEET YOU» en dos líneas.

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

- La página 3 no está revisada palabra por palabra; falta una página por idioma.
- La captura y el volcado de la comprobación están en `docs/capturas-ocr`
  (`pagina1.txt`, `pagina1.png`, `pagina1.png.separado.png`, y lo mismo para las
  páginas 2 y 3).

## Orden de trabajo propuesto

1. Medida: corpus y comando de comparación (grupo F).
2. Geometría y entrega: polígono, orden de lectura, unión y separación de bloques
   (grupo B).
3. Idiomas: modelos de coreano y ruso, selector propio, detección automática
   (grupo C).
4. Cobertura: texto curvo, contraste, tipografías (grupo A).
5. Rendimiento: paralelo y GPU (grupo E).
