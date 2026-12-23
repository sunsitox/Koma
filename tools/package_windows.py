#!/usr/bin/env python3
"""Ensambla un paquete portable de Windows para Koma.

Copia desde la carpeta de compilación solo lo que necesita el ejecutable en otro equipo: el
binario, las DLL de Qt y del compilador, el runtime de ONNX, el plugin de
plataforma, los plugins propios y los modelos. No incluye `test_core.exe`,
archivos de CMake ni el toolchain.

Uso:
    py -3 tools/package_windows.py
"""

from __future__ import annotations

import argparse
import os
import shutil
import sys
from pathlib import Path

VERSION = "0.2.1"
NAME = f"Koma-{VERSION}-win64"

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
DIST = ROOT / "dist" / NAME

FILES = [
    "Koma.exe",
    "onnxruntime.dll",
    "Qt6Core.dll",
    "Qt6Gui.dll",
    "Qt6Widgets.dll",
    "Qt6Network.dll",
    "Qt6Svg.dll",
    "libgcc_s_seh-1.dll",
    "libstdc++-6.dll",
    "libwinpthread-1.dll",
]

# El runtime de Visual C++ que necesita onnxruntime.dll. Windows 10/11 no lo
# trae de serie en un equipo limpio (ni en Windows Sandbox): va junto al .exe.
MSVC_RUNTIME_DLLS = [
    "msvcp140.dll",
    "msvcp140_1.dll",
    "vcruntime140.dll",
    "vcruntime140_1.dll",
]

# Carpetas de plugins de Qt y propios, más los modelos y diccionarios.
DIRECTORIES = [
    "platforms",
    "imageformats",
    "styles",
    "tls",
    "networkinformation",
    "iconengines",
    "generic",
    "plugins",
    "models",
    "licenses",
    "translations",
]

EXTRA_FILES = [("README.md", "README.md")]


def fail(message: str) -> None:
    print(f"[error] {message}", file=sys.stderr)
    raise SystemExit(1)


def main() -> int:
    global BUILD
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", default="build", help="Carpeta de compilación dentro del proyecto")
    args = parser.parse_args()
    BUILD = (ROOT / args.build_dir).resolve()
    if not BUILD.is_relative_to(ROOT):
        fail("la compilación debe estar dentro del proyecto")
    if not (BUILD / "Koma.exe").is_file():
        fail(f"falta {args.build_dir}/Koma.exe; compila antes (cmake --build {args.build_dir}).")

    missing = [name for name in FILES if not (BUILD / name).is_file()]
    missing += [name for name in DIRECTORIES if not (BUILD / name).is_dir()]
    if missing:
        fail(
            f"faltan archivos en {args.build_dir}/: " + ", ".join(missing)
            + ". Ejecuta py -3 tools/fetch_ocr_deps.py y vuelve a compilar."
        )

    if DIST.exists():
        shutil.rmtree(DIST)
    DIST.mkdir(parents=True)

    for name in FILES:
        shutil.copy2(BUILD / name, DIST / name)

    runtime_sources = [
        BUILD,
        ROOT / ".deps" / "msvc",
        Path(os.environ.get("WINDIR", r"C:\Windows")) / "System32",
    ]
    for name in MSVC_RUNTIME_DLLS:
        source = next((folder / name for folder in runtime_sources if (folder / name).is_file()), None)
        if source is None:
            fail(
                f"falta {name}: instala Visual C++ Redistributable 2015-2022 x64 "
                f"o copia las DLL MSVC en .deps/msvc/"
            )
        shutil.copy2(source, DIST / name)

    for name in DIRECTORIES:
        shutil.copytree(BUILD / name, DIST / name)

    for source, target in EXTRA_FILES:
        file = ROOT / source
        if file.is_file():
            shutil.copy2(file, DIST / target)

    total = sum(path.stat().st_size for path in DIST.rglob("*") if path.is_file())
    print(f"[ok  ] paquete: {DIST}")
    print(f"[ok  ] contenido: {total / (1024 * 1024):.1f} MiB")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
