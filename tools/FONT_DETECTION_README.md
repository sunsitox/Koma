# Deteccion de tipografias headless (`tools/detect_fonts.py`)

Pipeline por linea de comandos (sin GUI) que recorre `a/` de forma recursiva,
lee el texto de cada imagen, identifica la tipografia y mide el acierto sobre
un conjunto de referencia etiquetado.

## Requisitos

- Python 3.11+ con `Pillow`, `numpy` y `fontTools` (instalados en este equipo).
- `build/Koma.exe` compilado (se usa en modo `offscreen` solo para OCR y, de
  forma opcional, como segundo comparador `--font-match`).

## Comandos

```bash
# 1) Catalogos (solo si hay que regenerarlos)
python tools/fetch_fontsource_catalog.py --max-families 110   # Latin (Fontsource)
python tools/fetch_fontsource_cjk.py --max-families 28        # JP/KR/ZH (Fontsource)
python tools/build_font_catalog.py                            # indice deduplicado

# 2) Conjunto de referencia etiquetado (30 imagenes)
python tools/make_font_reference.py --count 30

# 3) Evaluar iteraciones sobre la referencia
python tools/detect_fonts.py --eval-reference --tag it1_sistema_glifos --catalog system --weights 1,0,0 --workers 4
python tools/detect_fonts.py --eval-reference --tag it2_full_glifos_typo --catalog full --weights 0.75,0.25,0 --workers 6
python tools/detect_fonts.py --eval-reference --tag it3_full_koma --catalog full --weights 0.65,0.20,0.15 --use-koma --workers 8 --koma-timeout 120

# 4) Sonda de fuentes externas (red, API web, modelo local)
python tools/probe_font_sources.py

# 5) Pasada final sobre todas las imagenes de a/ (recursivo)
#    Opcional: precalcular OCR en cache (reanudable) y luego emparejar
python tools/detect_fonts.py --ocr-only --workers 4 --root a
python tools/detect_fonts.py --run --catalog full --weights 0.75,0.25,0 --workers 8 --root a
```

El OCR de cada imagen se guarda en `tools/font_catalog/ocr_cache/` (clave por
ruta, tamano y fecha); las ejecuciones posteriores lo reutilizan y no repiten
`Koma.exe --ocr`.

## Pipeline

1. **OCR**: `Koma.exe --ocr <imagen> --lang auto` en segundo plano (offscreen).
   Si la imagen no abre en Koma (formatos raros), se convierte a PNG temporal y
   se reintenta. Se elige la region horizontal con mas letras/confianza.
2. **Recorte y mascara**: se amplia la caja OCR, se estima el color de fondo en
   el borde y se separa la tinta por distancia al fondo (umbral de Otsu). Quita
   motas, endereza la linea (barrido de -6 a +6 grados en pasos de 0.5) y
   normaliza la altura a 36 px.
3. **Catalogo**: 2.7k fuentes unicas de `assets/fonts`, `online-fonts` (20
   proveedores de Koma), `letras edicion manga-comics`, `C:/Windows/Fonts`,
   Fontsource Latin y Fontsource CJK. Se filtra por cobertura de los caracteres
   del texto OCR (mascaras ASCII/Latin-1 + cmap para CJK).
4. **Fase 1 (recall)**: se renderiza el texto en cada fuente candidata y se
   compara con NCC, tanto a su ancho natural como reescalado al ancho del
   recorte. Se conservan los 90 mejores.
5. **Fase 2 (refinado)**: para esos 90 se prueba escala horizontal (0.92-1.08),
   desplazamientos (+-2 px, +-1 px), Dice, perfiles de proyeccion de fila y
   columna, y caracteristicas tipograficas de imagen (aspecto, grosor por
   erosion, densidad, proporcion serif/sans por bandas y espaciado/huecos).
6. **Fusion ponderada**: `puntaje = 0.75 * glifos + 0.25 * tipografia` en la
   configuracion final (sin Koma). `glifos = 0.70*NCC + 0.15*Dice +
   0.15*perfil`; `tipografia` combina aspecto 0.30, grosor 0.20, serif 0.20,
   densidad 0.15 y huecos 0.15.
7. **Alternativas**: top-10 de familias distintas (mejor estilo por familia);
   `confidence = 100 * puntaje` y `margin = top1 - top2`.

## Fuentes de datos y pesos

| Fuente | Estado | Peso final | Evidencia |
|--------|--------|------------|-----------|
| A. Similitud de glifos/plantillas (NCC, Dice, perfiles) | Activa | 0.75 | it1/it2/it3 |
| B. Caracteristicas tipograficas de imagen | Activa | 0.25 | it2 |
| C. Koma `--font-match` (segundo motor local) | Probada, no usada al final | 0 | it3 baja top-1 de 90% a 83.3% y tarda ~25 s/imagen |
| D. API web (WhatFontIs/WhatTheFont) | Bloqueada | 0 | HTTP 409 "Include the API key in the JSON payload"; sin clave en el entorno (`docs/fonts-a/bloqueos.json`) |
| E. Modelo local preentrenado de fuentes | No existe offline | 0 | Solo hay ONNX de OCR (det/rec), que leen texto y no clasifican tipografia |
| F. Catalogos | Activos | - | Locales + Fontsource Latin (98 familias, 129 TTF) + Fontsource CJK (24 familias, 14 tras deduplicar) |

## Metrica de acierto

Conjunto de referencia: 30 imagenes renderizadas con PIL a partir de 30 fuentes
al azar del catalogo (semilla 7), con texto, rotacion leve, desenfoque, ruido,
JPEG y variantes de texto claro sobre fondo oscuro. La etiqueta es la familia
real. Se mide top-1 y top-5 (familia correcta entre las alternativas). El
detalle por imagen queda en `docs/fonts-a/metricas_referencia_<tag>.json` y el
historial en `docs/fonts-a/metricas_historial.json`.

| Iteracion | Catalogo | Pesos (glifos, tipografia, Koma) | Top-1 | Top-5 | Tiempo |
|-----------|----------|----------------------------------|-------|-------|--------|
| it1_sistema_glifos | system (512) | 1 / 0 / 0 | 3.3% | 3.3% | 16.5 s |
| it2_full_glifos_typo | full (2708) | 0.75 / 0.25 / 0 | 90.0% | 90.0% | 96.3 s |
| it3_full_koma | full (2708) | 0.65 / 0.20 / 0.15 | 83.3% | 90.0% | 488.9 s |

Hallazgos de las iteraciones:
- Sin catalogo completo no hay acierto posible: la mayoria de las fuentes de la
  referencia no estan en las fuentes del sistema.
- El enderezado de linea fue clave: 1 grado de inclinacion en lineas anchas
  deforma el aspecto y hacia caer el NCC del 0.9 al 0.2.
- La tolerancia de ancho (NCC reescalado y busqueda de escala en la fase 2)
  recupero las fuentes correctas que quedaban fuera del top-90.
- Koma `--font-match` acierta a veces el top-1 pero es lento (~25 s/imagen) y
  baja el top-1 global; se deja como fuente opcional (`--use-koma`).

Techo observado en la referencia (27/30 = 90%): los 3 fallos son
 1. `ProximaNovaSoftW03-Bold` (sans geometrica) confundida con `Jost*`/`Dubai`/`Raleway`,
    practicamente indistinguibles a 36 px;
 2. `Faster One` (fuente display con rayado interno) destruida por JPEG y a 36 px;
 3. `Buddy Champion 3D Italic` (fondo oscuro) devuelve su hermana `Buddy Champion Italic`
    con otro nombre de familia.

## Salidas

- `docs/fonts-a/resultados.json`: por imagen (99), ruta, estado, texto OCR, caja,
  tipografia detectada, confianza, margen, top-10 alternativas con puntaje y
  desglose (ncc, dice, perfil, escala, glifos, tipografia, koma).
- `docs/fonts-a/resumen.md`: tabla legible por imagen, metodologia, metricas e
  historial de iteraciones.
- `docs/fonts-a/metricas_referencia_*.json`, `metricas_historial.json`,
  `bloqueos.json`.
- `tools/font_reference/`: imagenes y `labels.json` del conjunto etiquetado.
- `tools/font_catalog/`: `catalog_index.json`, `download_log.json`,
  `download_cjk_log.json` y las fuentes descargadas.

## Resultado real (corrida final sobre `a/`)

- Imágenes encontradas/procesadas: **99/99** (recursivo, `a/` completo).
- Con detección tipográfica: **98**.
- Sin texto utilizable: **1** (`a/ko/sin-texto/image.webp`).
- Errores: **0** (los fallos quedan registrados por imagen; no detienen el lote).
- Corrida final tras ampliar catálogo CJK (24 -> 108 familias): **357.3 s** (OCR cache previo 800.2 s, 99/99).
- Catálogo: **2799** fuentes (fontsource 105, fontsource-cjk 98, assets 80, online-fonts 445, manga-comics 1639, windows 432).
- Score top-1 (glifos 0.75 + tipografía 0.25): min 0.1129, mediana 0.4966, promedio 0.500, máx 0.8538.
- Porcentaje aceptable (umbral score top-1 >= 0.20): **91/99 = 91.9%**. Umbral 0.25: 89/99 = 89.9%. Umbral 0.30: 80/99 = 80.8%.
- Casos bajo 0.20 (7): `ja/0009.jpg` 0.1129, `zh/Screenshot 2026-12-09 055915.png` 0.1681, `ja/Captura_de_tela_2026-12-14_164857.webp` 0.1552, `ja/imasge.webp` 0.1794, `ocr-test/rotated-90-degrees.png` 0.1915, `[Libi-Dos] Gravity Fallsf/12_...png` 0.1966, `zh/lastp.webp` 0.1997.
- Mejora clave: ampliar catálogo CJK (Fontsource 24 -> 108 familias) subió `ko/Screenshot_20260718_182844_Drive.webp` de 0.1732 a 0.2358 (ahora aceptable).
- Salidas: `docs/fonts-a/resultados.json`, `docs/fonts-a/resumen.md`.

Nota: en imágenes reales no hay verdad de terreno manual; el porcentaje "aceptable" usa el score de coincidencia de glifos+tipografía. La referencia sintética etiquetada (30 casos, semilla 7) midió 90% top-1 / 90% top-5 (iteración 2, configuración final).
