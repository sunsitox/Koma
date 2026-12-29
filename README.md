# Koma

[English](#english) · [Español](#español)

---

## English

Koma is a Windows desktop application that helps prepare the text of an image
for translation. It reads the text with a local OCR, keeps every text block at
its place in the image, and lets you correct the source text, translate it and
export the result.

Koma does not edit the image. It does not remove the original text, rebuild the
background or create layers in other programs.

### Examples

Real Koma windows after **Detect text**. From left to right: English, Chinese
and Korean pages.

| English page | Chinese page | Korean page |
|---|---|---|
| ![Koma window with an English comic page](docs/capturas-ocr/comic-ventana.png) | ![Koma window with a Chinese speech bubble](docs/capturas-ocr/zh-ventana.png) | ![Koma window with a Korean comic page](docs/capturas-ocr/ko-ventana.png) |
| ![Detected blocks on the English page](docs/capturas-ocr/comic-bloques.png) | ![Detected blocks on the Chinese bubble](docs/capturas-ocr/zh-bloques.png) | ![Detected blocks on the Korean page](docs/capturas-ocr/ko-bloques.png) |

More captures (the split-block view and a printed paragraph example) are in
`docs/capturas-ocr/` and [docs/ALCANCE-OCR.md](docs/ALCANCE-OCR.md).

### Features

**Read text**

- Local OCR with PP-OCRv5 and ONNX Runtime. No internet needed.
- OCR languages: automatic, English, Spanish, Japanese, Chinese, Korean and
  Russian.
- Optional extra OCR readings per line (1, 2 or 3 in **Settings → OCR**). When
  more than one is chosen, **Other OCR readings** appears under the
  transcription and one click replaces the text.
- Automatic detection of text regions on the whole page, with a polygon that
  follows the slant of the line.
- Lines of the same balloon are grouped into one block. **Split block into
  lines** separates them again and gives each new line its own OCR readings
  (according to the OCR option chosen in Settings).
- Manual regions (rectangle or lasso), **Read** to read a block again, reading
  order, and confidence per block.
- **Undo and Redo** for block changes (move, resize, rotate, add, remove, split,
  text, status and scene), and **Merge with next block** (`Ctrl+Shift+M`).
- Settings → OCR can hide blocks below a confidence threshold; hidden blocks
  are not deleted.
- Settings → General offers a light or dark interface style.

**Correct and translate**

- Editable source text, translation, position and size, and a **Reviewed** mark
  per block.
- Translation providers without an API key: Google Translate (free), DeepL
  (free) and Microsoft Edge (free). LibreTranslate works with your own server
  or API key.
- Translate the whole page or only the selected block. The OCR language and the
  translation language are separate settings.
- The API key is stored encrypted with the Windows store (DPAPI).

**Fonts**

- Font suggestions from the fonts installed on the system and from the bundled
  comic font catalog (OFL or Apache licenses; each license file is in
  `assets/fonts`).
- Optional online font sites, enabled per site in **Settings → Typography**:
  Google Fonts, Fontsource, Fontshare, Open Font Library, FontPicnic, Velvetyne,
  Collletttivo, Font Squirrel, The League of Moveable Type, indestructible type,
  DaFont, 1001 Fonts and GitHub (open fonts). Only Google Fonts, Fontsource and
  Font Squirrel are enabled by default; enable the rest when you want them.
  Fonts are downloaded only when you
  ask; Koma does not redistribute them. The license belongs to each font or
  site, so check it before commercial use.
- Each suggested font row can install the font on Windows; user-installed
  fonts can be removed from the same menu. System fonts are protected.

**Save and export**

- Koma project files (`.koma.json`) with the image, the regions and your edits.
- UTF-8 TXT report with each text and its coordinates in the image.
- Interface in English and Spanish, and a single main window (no console
  window).
- Console modes for automation and checks: `--ocr`, `--ocr-alternatives`,
  `--ocr-score`, `--download-fonts`, `--check-plugins`,
  `--translation-check`, `--ui-blocks`, `--font-bench` and others.

### Current limitations

1. **It does not touch the image.** Koma never removes the original text and
   never rebuilds the drawing, so you finish the work in another program.
2. **One image at a time.** PNG, JPG, BMP, GIF and WebP only. No CBZ, CBR or PDF.
3. **WebP depends on Windows.** This Qt build has no WebP decoder of its own, so
   Koma uses the Windows codec (WIC).
4. **No curved text or handwriting.** Slanted text works up to about 45 degrees.
   Small or very low contrast text is not guaranteed.
5. **Punctuation is a weak point.** The OCR model sometimes writes `：` instead
   of `……`; a general rule fixes it only when there is clear evidence.
6. **Font suggestions are guesses.** The list is ordered by shape; it is not an
   identification and it can come back empty. Online fonts need internet.
7. **Free translation has limits.** Free providers can cut or queue requests;
   keys, quotas and terms are outside Koma.
8. **Windows only.** OCR models are not in the repository:
   `tools/fetch_ocr_deps.py` downloads them (tens of MB).

### Requirements

- Windows 10 or 11 (x64).
- [Python 3](https://www.python.org/) to run the setup scripts.
- [7-Zip](https://www.7-zip.org/) only for `bootstrap_toolchain.py`.
- [Inno Setup 6](https://jrsoftware.org/isinfo.php) only to build the installer.
- Visual C++ Redistributable 2015–2022 (x64) installed, so its DLLs can be
  bundled with the package (ONNX Runtime needs them).
- Internet access to download the portable Qt toolchain and the OCR files.

### Build

Download the portable Qt 6 toolchain (Qt, MinGW, CMake and Ninja) into
`.toolchain/`:

```bash
py -3 tools/bootstrap_toolchain.py
```

Download ONNX Runtime and the PP-OCR models into `.deps/`:

```bash
py -3 tools/fetch_ocr_deps.py
```

Configure and build:

```bash
export PATH="$PWD/.toolchain/qt/bin:$PWD/.toolchain/qt:$PWD/.toolchain/qt/Tools/mingw1310_64/bin:$PATH"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_CXX_COMPILER=g++ -DCMAKE_PREFIX_PATH="$PWD/.toolchain/qt"
cmake --build build -j 4
```

The application is `build/Koma.exe`. You can also point CMake to your own Qt 6
installation (Qt 6.5 or newer, CMake 3.21 or newer, a C++20 compiler).

### Run and check

```bash
build/Koma.exe                                  # main window
build/Koma.exe --ocr tests/ocr-corpus-lang/en/en-limpio.png --lang en --ocr-alternatives 3
build/Koma.exe --check-plugins
build/Koma.exe --translation-check es
```

Run the tests with:

```bash
ctest --test-dir build -R core --output-on-failure
```

The language OCR corpora (`tests/ocr-corpus-lang/` and
`tests/ocr-corpus-lang-holdout/`) are included. The real-page corpus
(`tests/ocr-corpus/casos.txt`) and three tests that use `244.jpg` need your own
copy of the images listed in `casos.txt` inside `a/` (ignored by Git); copy them
there before running the full suite. The suite also uses the fonts installed on
the system, so another machine can give different scores.

### Installer

```bash
py -3 tools/make_installer.py
```

This builds the portable package with `tools/package_windows.py` and then the
installer with Inno Setup 6. The result is in `dist/` (ignored by Git). The
installer installs for the current user, creates Start Menu and optional
desktop shortcuts, and lets you choose plugins and OCR language models.

### Project layout

```
src/core/         Document, types, line detector, image loader, plugin manager
src/app/          Main window, image view, settings, online fonts, main.cpp
plugins/          OCR, translation, font matcher and TXT exporter plugins
assets/           App icon and bundled comic font catalog with licenses
translations/     English and Spanish Qt translation sources
tests/            QtTest suite and OCR test corpora
tools/            Setup, packaging and helper scripts
installer/        Inno Setup script
docs/             OCR scope notes and sample captures
web/              Static landing page
```

`.toolchain/`, `.deps/`, `build/`, `dist/`, `a/` and local user fonts are not
in the repository; see `.gitignore`.

### Privacy and licenses

- OCR runs on your machine. An image is only sent to a translation server when
  you translate with an online provider. Online font downloads contact the
  selected font sites.
- Koma uses Qt 6 (LGPLv3/GPLv3), ONNX Runtime (MIT) and PP-OCR models
  (Apache-2.0). Bundled fonts keep their OFL/Apache license files in
  `assets/fonts/`.
- Check the license of every font, image and translation before you use it in
  your work. Translating a work does not grant rights to that work.

---

## Español

Koma es una aplicación de escritorio para Windows que ayuda a preparar el texto
de una imagen para su traducción. Lee el texto con un OCR local, mantiene cada
bloque en su sitio dentro de la imagen y te deja corregir el texto de origen,
traducirlo y exportar el resultado.

Koma no edita la imagen. No borra el texto original, no reconstruye el fondo y no
crea capas en otros programas.

### Ejemplos

Ventanas reales de Koma tras pulsar **Detectar texto**. De izquierda a derecha:
páginas en inglés, chino y coreano.

| Página en inglés | Página en chino | Página en coreano |
|---|---|---|
| ![Ventana de Koma con una página de cómic en inglés](docs/capturas-ocr/comic-ventana.png) | ![Ventana de Koma con un globo en chino](docs/capturas-ocr/zh-ventana.png) | ![Ventana de Koma con una página de cómic en coreano](docs/capturas-ocr/ko-ventana.png) |
| ![Bloques detectados en la página en inglés](docs/capturas-ocr/comic-bloques.png) | ![Bloques detectados en el globo en chino](docs/capturas-ocr/zh-bloques.png) | ![Bloques detectados en la página en coreano](docs/capturas-ocr/ko-bloques.png) |

Hay más capturas (la vista tras separar un bloque y un ejemplo de párrafo
impreso) en `docs/capturas-ocr/` y en [docs/ALCANCE-OCR.md](docs/ALCANCE-OCR.md).

### Funciones

**Leer texto**

- OCR local con PP-OCRv5 y ONNX Runtime. No necesita internet.
- Idiomas del OCR: automático, inglés, español, japonés, chino, coreano y ruso.
- Lecturas alternativas opcionales por línea (1, 2 o 3 en **Ajustes → OCR**).
  Con más de una, aparece **Otras lecturas del OCR** bajo la transcripción y un
  clic cambia el texto.
- Detección automática de las regiones de texto de toda la página, con un
  polígono que sigue la inclinación de la línea.
- Las líneas del mismo globo se agrupan en un bloque. **Separar bloque en
  líneas** las vuelve a separar y da a cada línea nueva sus propias lecturas
  del OCR (según la opción marcada en Ajustes).
- Regiones manuales (rectángulo o lazo), **Leer** para releer un bloque, orden
  de lectura y confianza por bloque.
- **Deshacer y Rehacer** para los cambios de bloques (mover, redimensionar,
  girar, añadir, eliminar, separar, texto, estado y escena) y **Unir con el
  bloque siguiente** (`Ctrl+Shift+M`).
- Ajustes → OCR puede ocultar los bloques por debajo de un umbral de
  confianza; los bloques ocultos no se borran.
- Ajustes → General permite elegir el estilo claro u oscuro de la interfaz.

**Corregir y traducir**

- Texto de origen, traducción, posición y tamaño editables, y marca **Revisado**
  por bloque.
- Motores de traducción sin clave de API: Google Translate (free), DeepL (free)
  y Microsoft Edge (free). LibreTranslate funciona con tu servidor o clave.
- Traduce toda la página o solo el bloque seleccionado. El idioma del OCR y el
  de la traducción son ajustes separados.
- La clave de API se guarda cifrada con el almacén de Windows (DPAPI).

**Tipografías**

- Sugerencias con las fuentes instaladas en el sistema y con el catálogo de
  tipografías de cómic incluido (licencias OFL o Apache; cada archivo de
  licencia está en `assets/fonts`).
- Sitios de tipografías en línea opcionales, activables por sitio en
  **Ajustes → Tipografías**: Google Fonts, Fontsource, Fontshare, Open Font
  Library, FontPicnic, Velvetyne, Collletttivo, Font Squirrel, The League of
  Moveable Type, indestructible type, DaFont, 1001 Fonts y GitHub (fuentes
  abiertas). De fábrica solo vienen marcados Google Fonts, Fontsource y Font
  Squirrel; activa los demás cuando los quieras. Las fuentes solo se descargan
  cuando lo pides; Koma no las
  redistribuye. La licencia es de cada fuente o sitio: revísala antes de un uso
  comercial.
- Cada fila de fuente sugerida permite instalar la fuente en Windows; las
  fuentes instaladas por el usuario se pueden quitar desde el mismo menú. Las
  fuentes del sistema están protegidas.

**Guardar y exportar**

- Proyectos de Koma (`.koma.json`) con la imagen, las regiones y tus
  correcciones.
- Informe TXT en UTF-8 con cada texto y sus coordenadas en la imagen.
- Interfaz en inglés y español, y una sola ventana principal (sin consola).
- Modos de consola para automatizar y comprobar: `--ocr`, `--ocr-alternatives`,
  `--ocr-score`, `--download-fonts`, `--check-plugins`,
  `--translation-check`, `--ui-blocks`, `--font-bench` y otros.

### Limitaciones actuales

1. **No toca la imagen.** Koma nunca borra el texto original ni reconstruye el
   dibujo; ese trabajo termina en otro programa.
2. **Una imagen a la vez.** Solo PNG, JPG, BMP, GIF y WebP. No hay CBZ, CBR ni
   PDF.
3. **WebP depende de Windows.** Esta versión de Qt no trae decodificador de WebP,
   así que Koma usa el códec del sistema (WIC).
4. **No hay texto curvo ni manuscrito.** El texto ladeado funciona hasta unos 45
   grados. El texto pequeño o de muy poco contraste no está garantizado.
5. **La puntuación es un punto débil.** El modelo a veces escribe `：` en lugar
   de `……`; una regla general lo corrige solo cuando hay una prueba clara.
6. **Las tipografías son una aproximación.** La lista va ordenada por parecido
   de forma; no es una identificación y puede salir vacía. Las fuentes en línea
   necesitan internet.
7. **La traducción gratuita tiene límites.** Los motores gratuitos pueden cortar
   o poner en cola las peticiones; las claves, cuotas y condiciones quedan fuera
   de Koma.
8. **Solo Windows.** Los modelos del OCR no van en el repositorio:
   `tools/fetch_ocr_deps.py` los descarga (decenas de MB).

### Requisitos

- Windows 10 u 11 (x64).
- [Python 3](https://www.python.org/) para ejecutar los scripts de preparación.
- [7-Zip](https://www.7-zip.org/) solo para `bootstrap_toolchain.py`.
- [Inno Setup 6](https://jrsoftware.org/isinfo.php) solo para crear el instalador.
- Visual C++ Redistributable 2015–2022 (x64) instalado, para incluir sus DLL en
  el paquete (ONNX Runtime las necesita).
- Internet para descargar la cadena de herramientas Qt portable y los archivos
  del OCR.

### Compilar

Descarga la cadena de herramientas Qt 6 portable (Qt, MinGW, CMake y Ninja) en
`.toolchain/`:

```bash
py -3 tools/bootstrap_toolchain.py
```

Descarga ONNX Runtime y los modelos PP-OCR en `.deps/`:

```bash
py -3 tools/fetch_ocr_deps.py
```

Configura y compila:

```bash
export PATH="$PWD/.toolchain/qt/bin:$PWD/.toolchain/qt:$PWD/.toolchain/qt/Tools/mingw1310_64/bin:$PATH"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_CXX_COMPILER=g++ -DCMAKE_PREFIX_PATH="$PWD/.toolchain/qt"
cmake --build build -j 4
```

La aplicación es `build/Koma.exe`. También puedes usar tu propia instalación de
Qt 6 (Qt 6.5 o posterior, CMake 3.21 o posterior, compilador C++20).

### Ejecutar y comprobar

```bash
build/Koma.exe                                  # ventana principal
build/Koma.exe --ocr tests/ocr-corpus-lang/en/en-limpio.png --lang en --ocr-alternatives 3
build/Koma.exe --check-plugins
build/Koma.exe --translation-check es
```

Ejecuta las pruebas con:

```bash
ctest --test-dir build -R core --output-on-failure
```

Los corpus de OCR por idioma (`tests/ocr-corpus-lang/` y
`tests/ocr-corpus-lang-holdout/`) van incluidos. El corpus de páginas reales
(`tests/ocr-corpus/casos.txt`) y tres pruebas que usan `244.jpg` necesitan tu
propia copia de las imágenes que nombra `casos.txt` dentro de `a/` (ignorada por
Git); cópialas ahí antes de ejecutar la suite completa. La suite también usa las
fuentes instaladas en el sistema, así que otro equipo puede dar otras notas.

### Instalador

```bash
py -3 tools/make_installer.py
```

Primero arma el paquete portable con `tools/package_windows.py` y después
compila el instalador con Inno Setup 6. El resultado queda en `dist/` (ignorada
por Git). El instalador instala para el usuario actual, crea accesos en el menú
Inicio y, si lo marcas, en el escritorio, y deja elegir plugins y modelos de
idioma del OCR.

### Estructura del proyecto

```
src/core/         Documento, tipos, detector de líneas, cargador de imágenes y plugins
src/app/          Ventana principal, visor, ajustes, fuentes en línea y main.cpp
plugins/          Plugins de OCR, traducción, comparador de tipografías y exportador TXT
assets/           Icono de la app y catálogo de tipografías de cómic con sus licencias
translations/     Traducciones de Qt en inglés y español
tests/            Suite QtTest y corpus de prueba del OCR
tools/            Scripts de preparación, empaquetado y ayuda
installer/        Script de Inno Setup
docs/             Notas del alcance del OCR y capturas de ejemplo
web/              Página estática de presentación
```

`.toolchain/`, `.deps/`, `build/`, `dist/`, `a/` y las fuentes locales del
usuario no están en el repositorio; mira `.gitignore`.

### Privacidad y licencias

- El OCR se ejecuta en tu equipo. Una imagen solo se envía a un servidor de
  traducción cuando traduces con un motor en línea. Las descargas de fuentes en
  línea contactan con los sitios que elijas.
- Koma usa Qt 6 (LGPLv3/GPLv3), ONNX Runtime (MIT) y modelos PP-OCR
  (Apache-2.0). Las fuentes incluidas conservan sus archivos de licencia
  OFL/Apache en `assets/fonts/`.
- Revisa la licencia de cada fuente, imagen y traducción antes de usarla en tu
  trabajo. Traducir una obra no te concede derechos sobre ella.
