#!/usr/bin/env python3
"""Construye el indice del catalogo de fuentes que usa detect_fonts.py.

Recorre las fuentes locales y descargadas:
  - tools/font_catalog/fontsource  (descargadas de Fontsource)
  - assets/fonts                   (catalogo incluido en el proyecto)
  - %APPDATA%/Koma/Koma/online-fonts (20 proveedores de Koma)
  - letras edicion manga-comics    (libreria del usuario)
  - C:/Windows/Fonts               (fuentes del sistema)

Deduplica por familia+estilo (gana la fuente de mayor prioridad) y guarda por
fuente: ruta, familia, estilo, peso, ancho, serif (PANOSE), mascaras de
cobertura ASCII y Latin-1 y marca de CJK. Resultado:
tools/font_catalog/catalog_index.json

Uso: python tools/build_font_catalog.py
"""
from __future__ import annotations

import base64
import glob
import hashlib
import json
import os
import sys
import time
from multiprocessing import Pool

from PIL import ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "tools", "font_catalog", "catalog_index.json")

SOURCES = [
    ("fontsource", os.path.join(ROOT, "tools", "font_catalog", "fontsource")),
    ("fontsource-cjk", os.path.join(ROOT, "tools", "font_catalog", "fontsource_cjk")),
    ("assets", os.path.join(ROOT, "assets", "fonts")),
    ("online-fonts", os.path.join(os.environ.get("APPDATA", ""), "Koma", "Koma", "online-fonts")),
    ("manga-comics", os.path.join(ROOT, "letras edicion manga-comics")),
    ("windows", "C:/Windows/Fonts"),
]


def norm(s: str) -> str:
    return "".join(ch for ch in (s or "").lower() if ch.isalnum())


def bitmask(cps: set[int], lo: int, hi: int) -> int:
    v = 0
    for cp in cps:
        if lo <= cp <= hi:
            v |= 1 << (cp - lo)
    return v


def inspect(path: str) -> dict | None:
    try:
        f = ImageFont.truetype(path, 24)
        family, style = f.getname()
    except Exception:
        return None
    family = (family or "").strip()
    style = (style or "").strip()
    if not family:
        return None
    weight, width, panose_serif = 400, 5, 0
    cps: set[int] = set()
    try:
        with open(path, "rb") as fh:
            sha1 = hashlib.sha1(fh.read()).hexdigest()
    except Exception:
        sha1 = ""
    try:
        from fontTools.ttLib import TTFont

        ft = TTFont(path, lazy=True, fontNumber=0)
        os2 = ft.get("OS/2")
        if os2 is not None:
            weight = int(getattr(os2, "usWeightClass", 400) or 400)
            width = int(getattr(os2, "usWidthClass", 5) or 5)
            try:
                panose_serif = int(os2.panose.bSerifStyle)
            except Exception:
                panose_serif = 0
        cmap = ft.getBestCmap() or {}
        cps = set(cmap.keys())
        ft.close()
    except Exception:
        # Si fontTools falla, se conserva la fuente y se asume ASCII basico.
        cps = set(range(0x20, 0x7F))
    return {
        "path": os.path.abspath(path),
        "family": family,
        "style": style,
        "weight": weight,
        "width": width,
        "panose_serif": panose_serif,
        "sha1": sha1,
        "ascii": bitmask(cps, 0x20, 0x7E).to_bytes(12, "big").hex(),
        "latin1": bitmask(cps, 0xA0, 0x17F).to_bytes(28, "big").hex(),
        "cjk": any(cp >= 0x2E80 for cp in cps),
    }


def main() -> int:
    t0 = time.time()
    files: list[tuple[str, str]] = []
    for src, d in SOURCES:
        if not os.path.isdir(d):
            continue
        for ext in ("ttf", "otf", "TTF", "OTF"):
            for p in glob.glob(os.path.join(d, "**", "*." + ext), recursive=True):
                files.append((src, p))
    # Rutas unicas (Windows no distingue mayusculas en el sistema de archivos).
    seen_paths = set()
    uniq: list[tuple[str, str]] = []
    for src, p in files:
        key = os.path.normcase(os.path.realpath(p))
        if key in seen_paths:
            continue
        seen_paths.add(key)
        uniq.append((src, p))

    with Pool(processes=min(8, os.cpu_count() or 4)) as pool:
        infos = pool.map(inspect, [p for _s, p in uniq], chunksize=16)

    chosen: dict[str, dict] = {}
    seen_sha1: set[str] = set()
    counts = {src: 0 for src, _d in SOURCES}
    for (src, p), info in zip(uniq, infos):
        if info is None:
            continue
        key = norm(info["family"]) + "|" + norm(info["style"] or "regular")
        if key in chosen:
            continue
        if info.get("sha1") and info["sha1"] in seen_sha1:
            continue  # mismo archivo duplicado con otro nombre en otro directorio
        info["source"] = src
        if info.get("sha1"):
            seen_sha1.add(info["sha1"])
        chosen[key] = info
        counts[src] += 1

    entries = sorted(chosen.values(), key=lambda e: (e["family"].lower(), e["style"].lower()))
    for e in entries:
        e["path"] = os.path.relpath(e["path"], ROOT).replace("\\", "/") if e["path"].lower().startswith(ROOT.lower()) else e["path"]
    payload = {
        "generated": time.strftime("%Y-%m-%d %H:%M:%S"),
        "total_files_seen": len(uniq),
        "total": len(entries),
        "by_source": counts,
        "fonts": entries,
    }
    with open(OUT, "w", encoding="utf-8") as f:
        json.dump(payload, f, ensure_ascii=False)
    print(f"Catalogo: {len(entries)} fuentes unicas de {len(uniq)} archivos ({round(time.time()-t0,1)}s)")
    print("Por origen:", counts)
    return 0


if __name__ == "__main__":
    sys.exit(main())
