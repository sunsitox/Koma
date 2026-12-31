# rust_fonttools (experimento)

Port experimental a Rust de tres herramientas de `tools/`:

- `catalog`: genera el catálogo (`tools/build_font_catalog.py`).
- `reference`: genera imágenes de referencia (`tools/make_font_reference.py`). Salida por defecto en `tools/font_reference_rust/`.
- `detect`: evalúa la referencia (`tools/detect_fonts.py --eval-reference`). Solo la fase de glifos + tipografía (sin Koma ni API web).

No sustituye a los scripts de Python. Sirve para medir tiempos.

## Compilar y ejecutar

Se usa el toolchain local del repo (MSVC de Rust dentro de `.toolchain`):

```bash
export CARGO_HOME="$PWD/.toolchain/cargo" RUSTUP_HOME="$PWD/.toolchain/rustup"
export CARGO_TARGET_DIR="$PWD/.toolchain/rust-target"
export PATH="$PWD/.toolchain/cargo/bin:/c/Windows/system32:/c/Windows:/usr/bin"
cd tools/rust_fonttools && cargo build --release
```

Binarios en `.toolchain/rust-target/release/`:

```bash
catalog.exe tools/font_catalog/catalog_index.json
reference.exe --count 30
detect.exe --catalog full --workers 6 --out build/detect_rust.json
```

`detect.exe` lee `tools/font_reference/labels.json` (el conjunto de Python). `RUST_DETECT_TIMING=1` imprime tiempos por fase.
