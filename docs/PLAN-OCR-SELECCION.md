# Plan para mejorar la selección y el reconocimiento de texto (OCR)

Fecha: 24 de diciembre de 2026.
Ámbito: `plugins/onnx_ocr` de Koma.
No se toca `web/` ni el icono de Ko-fi.

## 1. Objetivo y criterios de aceptación

Que el OCR deje de fallar en páginas normales de manga y cómic, sin ajustes por
imagen. Todo cambio debe ser una regla general de píxeles o geometría.

| Medida | Objetivo |
|---|---|
| Corpus normal (`tests/ocr-corpus`) | 95 %; hoy 80/80 (100 %) y no debe bajar |
| Corpus difícil (`tests/ocr-corpus-dificiles`) | 90 %; hoy 70/111 (63,1 %) |
| Todas las imágenes de `a/` con referencia | ≥ 90 %; hoy 150/191 (78,5 %) |
| Selección | Cero texto inventado; imagen sin texto con 0 regiones; ninguna columna legible sin detectar (`60`, `さすが`) |
| Rendimiento | Objetivo 5 s por página, máximo 10 s en páginas normales |
| Ruido | `hdc2021-blur-example.jpg` y `wikimedia-test-ocr.jpg` (54 y 72 regiones) deben bajar a texto real o nada |

Reglas de trabajo:

1. Sin casos especiales por nombre de imagen. Nada de `if (file == ...)`.
2. No debilitar tests ni corpus; no borrar casos difíciles porque fallen.
3. Cada cambio que altere la salida sube `kPipelineVersion` (ahora 27).
4. Todos los cambios viven en la copia principal (raíz) del proyecto.
5. Se mide acierto, regiones y tiempo a la vez. Un arreglo que sube el acierto
   pero duplica el tiempo no entra.

## 2. Cómo se mide

```bash
export PATH="$PWD/.toolchain/qt/bin:$PWD/.toolchain/qt/Tools/mingw1310_64/bin:$PATH"
cmake --build build --target editor-trad plugin_onnx_ocr -j 4
export QT_QPA_PLATFORM=offscreen

# Corpus normal (80 textos)
./build/Koma.exe --ocr-score tests/ocr-corpus

# Corpus difícil (18 imágenes, 111 textos)
python tools/score_ocr_dificiles.py

# Todas las imágenes de a/ y subcarpetas (99 imágenes; genera informe completo)
python tools/score_ocr_all.py --jobs 2 --out docs/bench-ocr-a.txt
```

- `tools/score_ocr_dificiles.py` falla si falta una imagen del corpus.
- `tools/score_ocr_all.py` recorre `a/` en recursivo, guarda la salida de cada
  imagen y puntúa las que tienen texto esperado en los corpus. Las que no tienen
  referencia se revisan a mano.
- Línea base congelada: `docs/bench-ocr-a-antes.txt`.
- Para comparar una sola imagen: `./build/Koma.exe --ocr "a/ja/imsage.webp" --lang auto`.
  Con `ET_OCR_DEBUG=1` se ven lecturas por intento y `OCRLINE`.

## 3. Línea base medida (24-12-2026, antes de los cambios de hoy)

- 99 imágenes en `a/` y subcarpetas: 38 en `a/ocr-test`, 15 en
  `a/[Libi-Dos] Gravity Fallsf`, 24 en `a/en`, 7 en `a/ja`, 8 en `a/zh`,
  5 en `a/ko`, 1 en `a/sin-texto`, 1 en `a/unknown`. 25 tienen referencia
  (191 textos); 74 no tienen referencia.
- Acierto: **144/191 textos (75,4 %)**.
  - Corpus normal: 80/80 (100 %).
  - Corpus difícil: 64/111 (57,7 %).
- Selección: 1 220 regiones en total; la única imagen sin regiones es
  `a/ko/sin-texto/image.webp` (lleva un SFX coreano con brillo azul,
  caligráfico e ilegible; cuenta como `@sin-texto` y no debe devolver texto
  inventado). Hay imágenes con decenas de regiones
  basura: `wikimedia-test-ocr.jpg` 72, `hdc2021-blur-example.jpg` 54,
  `016_1_15t_P.png` 50, `014_1_13t_P.png` 43.
- Tiempo (con `--jobs 2`): 2 363 s en total, mediana 16,5 s/imagen. Las más
  lentas: `hdc2021-blur-example.jpg` 83,7 s, `wikimedia-test-ocr.jpg` 83,2 s,
  `014_1_13t_P.png` 81,6 s, `015_1_14t_P.png` 79,9 s,
  `filedone-phone-photo.jpg` 75,1 s, `016_1_15t_P.png` 72,0 s.

Detalle del corpus difícil (base → hoy):

| Imagen | Base | Hoy | Cambio |
|---|---|---|---|
| `a/ja/imsage.webp` | 0/3 | 3/3 | +3 (columnas giradas tapadas) |
| `a/ja/corocoro_15-05.webp` | 11/21 | 11/21 | igual |
| `a/ja/imasge.webp` | 4/16 | 4/16 | igual |
| `a/ja/lastp.webp` | 0/6 | 0/6 | igual |
| `a/zh/Screenshot_2026-10-24 ...` | 2/9 | 2/9 | igual |
| `a/ja/Captura_de_tela_2026-12-14_164857.webp` | 0/4 | 0/4 | igual |
| `a/ja/coming_off.webp` | 0/1 | 0/1 | igual |
| Resto (12 imágenes) | 47/51 | 47/51 | igual |
| **Total** | **64/111** | **67/111** | **+3** |

Fallos por imagen en `corocoro_15-05.webp` (11/21): `げバアアアン`,
`たねポケモンを`, `2枚まで選んで、`, `やるじゃん`, `半田っち！`, `いけ、`,
`さすが`, `ハブネーク！`, `ドクムラール!!`, `60`.

## 4. Diagnóstico

### 4.1 Selección

1. **Columna girada tapada por una caja grande (corregido hoy).** En
   `imsage.webp` una caja horizontal SFX de 217×106 tapaba tres columnas giradas
   (x≈263-308) y el filtro «covered» las descartaba. Regla nueva: una caja
   horizontal con `otherArea > area * 4` no tapa columnas giradas. Resultado:
   0/3 → 3/3. Archivo: `plugins/onnx_ocr/OnnxOcrPlugin.cpp` (filtro «covered»,
   línea ~2740).
2. **Filtro de «marca diminuta de dos caracteres».** `60` en `corocoro` se lee
   al 100 % (`OCRLINE 18x [416x940 29x17] conf=1.00 raw=[60]`) y se borra por
   `letters+digits <= 2 && cropRect.height() <= 18 && cropRect.width() <= 48`.
   «HP 90» sí pasa. Regla a cambiar: dos cifras con confianza alta no son una
   marca.
3. **Columnas cortas o estrechas sin detectar.** `さすが` (~x315-332, y800-835)
   no aparece en `corocoro`. `ゲバアアアン` (SFX con relleno blanco) tampoco:
   `lightFillBinary` solo se usa en `refineOverviewRegions` para páginas
   >16 MP.
4. **Orientación.** `rotated-180.png` sale al revés y devuelve basura. No hay
   detección de giro de 180° de la página.
5. **Ruido con escrituras no soportadas o desenfoque.** `hdc2021-blur-example.jpg`
   (54 regiones, 83,7 s) y `wikimedia-test-ocr.jpg` (72 regiones, 83,2 s)
   devuelven texto inventado con confianza alta. No existe un filtro
   «¿esto es texto?» ni de escritura fuera de los modelos.
6. **Recorte de columna girada (`columnCropRect`).** Se queda con el tramo de
   tinta más cercano al centro de la caja. En `いけ、` la columna deja dos
   tramos de tinta y el recorte de 9 px parte el glifo: sale `もと`.
   - Probado unir tramos vecinos con `joinGap = max(4, box.width()/2)`: arregla
     `いけ、`, pero junta columnas vecinas y baja `corocoro` de 11 a 8 aciertos
     (`マグマ団の`→`マグ`, `ベンチに`→`ペンチに`, etc.). Revertido.
   - Probado unir solo los tramos cuyo centro cae dentro de la caja (±2 px):
     sigue cambiando el recorte de columnas que funcionaban (`出すんだ！`→
     `出す！`, `アクア団の`→`アクアの`, `そしてこれが`→`そしてこ`) y baja a 9.
     Revertido. Queda pendiente una regla más fina.

### 4.2 Reconocimiento

1. **Columnas verticales estrechas (≤ 22 px): se pierden glifos.**
   `たねポケモンを`→`たねケンを`, `ハブネーク！`→`ハブネク。`,
   `2枚まで選んで、`→`2枚まてんて`, `やるじゃん`→`やるじん`,
   `半田っち！`→`半田ち。`. `ドクムラール!!` y `ゲバアアアン` no se leen.
   - En un montaje con PIL, 2×/3× Lanczos leyó `たねポケモンを` y
     `ハブネークー`.
   - El preescalado global dentro de `RecEngine` (Qt) no reprodujo la ganancia
     y causó regresiones (`マナフ`→`マナブ`, `無視`→`无视`). Revertido.
   - Un reintento 3× con `Qt::SmoothTransformation` en `readOne` dio
     `たねモンを` (tampoco sirve) y se retiró. Hay que probar un remuestreo
     equivalente a Lanczos.
   - La confianza sola no decide: `無视` salió al 94 % y `無視` al 84 %.
2. **Letra fina y pequeña.** `Captura_de_tela_2026-12-14_164857.webp` 0/4:
   las columnas se seleccionan bien, pero el modelo no lee la letra fina a
   48 px. Probado 2×/3×/4×, enfoque y binarizado en montaje: basura.
3. **Caligrafía de color sobre fondo oscuro.** `coming_off.webp` 0/1 y
   `lastp.webp` 0/6; la máscara de color y la detección no dan texto utilizable.
4. **Columnas largas.** `imasge.webp` 4/16 (faltan 12 textos verticales largos).
   Falta separar cuánto es selección (columnas y bordes) y cuánto lectura.
5. **Techos asumidos** (según `docs/ALCANCE-OCR.md`): manuscrito libre ilegible
   y onomatopeyas muy estilizadas no son prioridad; si no hay ganancia
   medible, se documenta el techo con evidencia.

### 4.3 Rendimiento

- Mediana 16,5 s/imagen; páginas de 800×920 tardan 17-23 s y páginas de
  23-52 MP tardan 30-84 s. El objetivo es 5 s (máximo 10 s).
- Causas: el modelo se ejecuta a 48 px de altura por línea; cada línea con
  confianza baja repite a 64 y 72 px, `readEnhanced` y el modelo `ja` en auto;
  las páginas grandes se procesan a resolución completa y `splitColumns` recorre
  las cajas con bucles anidados.

## 5. Plan por fases

### Fase 0 — Hecho hoy

- Rutas de `tests/ocr-corpus/casos.txt` y `tests/ocr-corpus-dificiles/casos.txt`
  corregidas a `../../a/<subcarpeta>/...` (estaban rotas tras organizar `a/`).
- `tools/score_ocr_dificiles.py`: falla si falta una imagen; `@sin-texto` solo
  vale con 0 texto reconocido.
- `tools/score_ocr_all.py`: medidor recursivo de todo `a/`, con progreso,
  `--filter`, `--jobs`, `--out`.
- Línea base en `docs/bench-ocr-a-antes.txt`.
- Filtro «covered» de columnas giradas: `imsage.webp` 0/3 → 3/3.
- `kPipelineVersion` 25 → 26.
- Experimentos descartados y revertidos: preescalado en `RecEngine`, unión de
  tramos en `columnCropRect`, reintento 3× Smooth en `readOne`.

### Fase 1 — Selección (1-2 semanas)

| # | Acción | Regla general | Prueba |
|---|---|---|---|
| 1.1 | Levantar el filtro de dos cifras | Dos dígitos con confianza ≥ 0,90 y caja ≤ 48×22 no se descartan; una letra sola sí | `60` en `corocoro`; `44` basura de `imsage` no debe entrar; normal 80/80 |
| 1.2 | Detectar columnas cortas | Bajar el mínimo de tinta/área para componentes verticales con contraste local suficiente (no por imagen) | `さすが` en `corocoro`; 0 regiones falsas en `sin-texto` |
| 1.3 | Giro de 180° | Si la confianza media de la página es baja, probar también la imagen girada 180° y quedarse con la lectura mejor | `rotated-180.png`; sin cambiar páginas ya correctas |
| 1.4 | Filtro de basura y escritura no soportada | Rechazar bloque si combina confianza baja, texto sin sentido y escritura fuera de los modelos; detectar antes de leer | `hdc2021-blur-example.jpg` y `wikimedia-test-ocr.jpg`: de 54/72 regiones a texto real o 0; no perder `signboard` ni `icord` |
| 1.5 | Recorte de columna girada | Unir tramos de tinta solo dentro de la caja de la columna (± margen corto) y validar que el ancho final no supere ~1,25× el de la caja; si no, dejar el recorte actual | `いけ、` → `いけ`; `corocoro` ≥ 12/21 sin bajar ninguna otra; `imsage` sigue 3/3 |
| 1.6 | Duplicados y solapamientos | Quitar cajas con IoU > 0,6 y texto contenido; descartar textos de 1 carácter sin dígito ni CJK | `о о` de `corocoro`; recuento de regiones por página |
| 1.7 | SFX con relleno blanco | Usar `lightFillBinary` en todas las páginas, no solo > 16 MP | `ゲバアアアン` en `corocoro`; `ズバアアン` en `imagme` |

Cierre de fase: normal 80/80, difícil ≥ 80/111, y 0 regresiones en las 99
imágenes de `a/`.

### Fase 2 — Reconocimiento (2-3 semanas)

| # | Acción | Regla general | Prueba |
|---|---|---|---|
| 2.1 | Columnas verticales estrechas | Reintento con remuestreo tipo Lanczos (no Smooth) y margen blanco cuando la columna mide ≤ 22 px y la lectura es floja; aceptar solo si añade glifos sin perder los que ya había y no baja la confianza más de 0,10 | `corocoro`: `たねポケモンを`, `ハブネーク！`; `2枚まで`; normal 80/80 y `imasge` sin bajadas |
| 2.2 | Kana pequeño y signos | Reglas de contexto para `っ`/`つ`, `ゃ`/`や`, `ー` perdido y comas; reintento con margen si la línea es corta | `やるじゃん`, `半田っち！`, `2枚まで選んで、` |
| 2.3 | Letra fina | Margen blanco, binarizado adaptativo y/o entrada de 64-72 px con realce; si no hay ganancia, documentar techo | `Captura_de_tela_2026-12-14_164857.webp` (objetivo ≥ 2/4) |
| 2.4 | Caligrafía de color | Máscara de color (rojo) + normalización de fondo oscuro antes de recortar y leer | `coming_off.webp`, `lastp.webp` (objetivo ≥ 50 %) |
| 2.5 | Columnas largas | Revisar cortes en bordes y unión de líneas; separar selección de lectura | `imasge.webp` (objetivo ≥ 10/16) |
| 2.6 | Onomatopeyas estilizadas | Baja prioridad; no bloquear el cierre | `ドクムラール!!`, `ズバアアン` |

Cierre de fase: normal 80/80, difícil ≥ 100/111 (90 %) sin contar los techos
documentados con evidencia, todas las imágenes de `a/` ≥ 90 %.

### Fase 3 — Rendimiento (transversal, en paralelo)

1. Perfilar por etapa (detectar, refinar, leer, agrupar) con `bench-ocr-a.txt`.
2. No repetir pasadas cuando la primera lectura es segura: 64/72 px, `enhanced`
   y modelo `ja` solo con confianza baja o texto que lo justifique.
3. Inferencia por lotes y modelo cuantizado int8 si mantiene acierto; GPU
   opcional según el equipo.
4. Páginas > 16 MP: detectar a escala reducida y leer solo los recortes
   originales; optimizar `splitColumns`.
5. Medir siempre tiempo junto al acierto. Objetivo: mediana ≤ 5 s y p90 ≤ 10 s
   en páginas ≤ 8 MP; páginas grandes ≥ 3× más rápidas que hoy.

### Fase 4 — Entrega y UI (según `docs/ALCANCE-OCR.md`)

- Idioma del OCR separado del de traducción.
- Modo rápido / preciso.
- Polígono por bloque (hoy solo rectángulo).
- Agrupar líneas del mismo globo en un bloque.
- Progreso y cancelar; caché en memoria (ya existen).
- No tocar `web/` ni el icono de Ko-fi.

## 6. Criterios de aceptación finales

1. Corpus normal: 80/80 (100 %) estable.
2. Corpus difícil: de 67/111 a ≥ 100/111 (90 %), con techos documentados.
3. Todas las imágenes de `a/` con referencia: de 147/191 a ≥ 172/191 (90 %);
   ninguna imagen con referencia baja respecto a la línea base.
4. Selección: 0 regiones en `sin-texto`; `60` y `さすが` detectados; `rotated-180`
   legible; regiones basura de `hdc2021`/`wikimedia` ≤ 10 % de lo actual.
5. Rendimiento: mediana ≤ 5 s por página normal, p90 ≤ 10 s.
6. `kPipelineVersion` actualizada tras cada cambio que altere la salida.

## 7. Riesgos

- Los reintentos y el reescalado suben el tiempo: medir acierto y tiempo juntos.
- La confianza del modelo no basta para elegir entre dos lecturas (p. ej.
  `無视` 94 % frente a `無視` 84 %): preferir reglas de glifos y geometría, y
  aceptar un reintento solo si conserva o añade glifos.
- Los cambios de recorte mueven muchas columnas a la vez: probar siempre
  `corocoro`, `imsage`, el corpus normal y el difícil.
- Solo 25 de las 99 imágenes tienen referencia: revisar a mano las 74 restantes
  por muestras y añadir casos a los corpus cuando aparezcan fallos nuevos, sin
  quitar los existentes.

## 8. Estado de la prueba con todas las imágenes de `a/` (v26)

- Antes: 144/191 textos (75,4 %), 99 imágenes, 1 220 regiones, 2 363 s, mediana
  16,5 s/imagen (`docs/bench-ocr-a-antes.txt`).
- Después (tras el filtro «covered»): **147/191 textos (77,0 %)**, 99 imágenes,
  1 222 regiones, 1 178 s con `--jobs 2`, mediana 7,8 s/imagen, p90 28,5 s,
  la más lenta 42,4 s (`docs/bench-ocr-a.txt`).
  - Corpus normal: 80/80 (100 %). Corpus difícil: 67/111 (60,4 %);
    `imsage.webp` 3/3.
  - Único cambio de regiones frente a la base: `a/ja/imsage.webp` 3 → 5
    (las tres columnas recuperadas más dos regiones SFX). El resto de las 98
    imágenes da el mismo número de regiones.
  - Los tiempos absolutos no se comparan con la base porque la base se midió con
    más carga en el equipo; el tiempo final es el de referencia.
- Tarea siguiente: abrir la fase 1 con el filtro de dos cifras (`60`) y medir
  cada cambio contra `docs/bench-ocr-a-antes.txt`.

## 9. Avance del 25-12-2026 (fase 1 parcial, `kPipelineVersion` 27)

Cambios aplicados:

- **Dos cifras seguras (1.1).** El filtro de «marca diminuta de dos
  caracteres» no descarta dos cifras sin letras con confianza ≥ 0,90 y caja de
  hasta 22 px de alto. Además, la cifra horizontal ya no se borra por caer
  dentro de la caja de un SFX vertical: `60` en `corocoro` (100 %), +1 acierto.
  `44` de `imsage` no entra (caja 228×42, 80 %).
- **Recorte de columna con hueco de 1-2 px (1.5).** `columnCropRect` une dos
  tramos de tinta separados por 1-2 columnas si todas tienen algo de tinta y el
  tramo unido no supera el ancho de la caja + 2 px. `いけ、` pasa a `いけ。`
  (confianza 86 %), +1 acierto. `ハンテル`, `何？` y el resto no cambian.
- **Reintento Lanczos en columnas estrechas (adelanto de 2.1).** En columnas
  verticales CJK de 6 a 28 px de ancho se reintenta con reescalado Lanczos
  (`RecEngine::recognizeLanczos`), con margen blanco del 12 % y con ese margen
  ampliado 1,5×, a 48 px de altura. Se acepta solo si añade glifos CJK (sin
  contar la raya «ー», que convertía `ハンテル` en `ハンテール`) y la confianza
  no baja más de 0,10. `たねポケモンを` (0,58 → 0,90), +1 acierto;
  `2枚まてんて` → `2枚まて選んて` (sigue sin ser acierto). Mejora 4 líneas de
  `a/ja/0009.jpg` sin cambiar su número de regiones.
- Experimentos probados y descartados (revertidos): pasar `lightFillBinary` a
  todas las páginas (solo saca trozos sueltos; no encuentra `ゲバアアアン` ni
  `ズバアアン`); umbral del detector 0,10 (no aparecen `さすが` ni
  `ゲバアアアン`); alturas 64/72/96 en las columnas estrechas (el modelo
  devuelve vacío); factores 2×/3× y sin margen (sin ganancia nueva).

Resultado medido:

| Medida | Antes (v26) | Ahora (v27) |
|---|---|---|
| Corpus normal | 80/80 (100 %) | 80/80 (100 %) |
| Corpus difícil | 67/111 (60,4 %) | 70/111 (63,1 %) |
| `a/` con referencia | 147/191 (77,0 %) | 150/191 (78,5 %) |
| Regiones en `a/` | 1 222 | 1 223 (solo `corocoro` 19 → 20) |
| `corocoro_15-05.webp` | 11/21 | 14/21 |
| `imsage.webp` | 3/3 | 3/3 |

- Cambios en `a/` frente a v26: `corocoro` (19 → 20 regiones, 11 → 14
  aciertos: `60`, `たねポケモンを`, `いけ、`) y 4 líneas de `a/ja/0009.jpg`
  (mejores lecturas, mismas regiones). El resto de las 97 imágenes da el mismo
  texto y las mismas regiones; `imsage` vuelve a `何？` (78 %).
- Medición completa: `docs/bench-ocr-a.txt` (99 imágenes, 1 223 regiones,
  150/191 = 78,5 %, 1 571 s con `--jobs 2`; la máquina estaba más cargada que
  en la medición de v26: `hdc2021` 54,3 s frente a 46,1 s). `corocoro` tarda
  ~10 s sin carga.
- Fallos que quedan en `corocoro` (14/21): `ゲバアアアン`, `2枚まで選んで、`,
  `やるじゃん`, `半田っち！`, `ハブネーク！`, `さすが`, `ドクムラール!!`.
- Siguiente: 2.2 (kana pequeño y signos: `ゃ`, `っ`, `ー`, `、`), 2.5
  (`imasge`), 1.2/1.3/1.4/1.6/1.7. Para 70 % del corpus difícil (78/111)
  faltan 8 aciertos.
