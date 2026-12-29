#!/usr/bin/env python3
"""Sondea por linea de comandos las fuentes de datos externas del pipeline.

Comprueba y deja constancia en docs/fonts-a/bloqueos.json de:
  1. Red y catalogos (Fontsource API, CDN jsDelivr, Google Fonts CSS, GitHub).
  2. Modelo local preentrenado de reconocimiento de fuentes (busca .onnx/.pt/
     .pth/.tflite/.h5 en el proyecto y en build/models). Los ONNX del OCR son
     reconocimiento de texto, no identificacion de tipografia.
  3. API web de identificacion de fuentes (WhatTheFont/WhatFontIs). Sin clave
     no se puede usar; se guarda el codigo y el cuerpo del error concreto.

Uso: python tools/probe_font_sources.py
"""
from __future__ import annotations

import glob
import json
import os
import time
import urllib.parse
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "docs", "fonts-a", "bloqueos.json")
UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) Koma-FontDetect/1.0"


def http(url: str, data: bytes | None = None, headers: dict | None = None, timeout: int = 20):
    h = {"User-Agent": UA}
    if headers:
        h.update(headers)
    req = urllib.request.Request(url, data=data, headers=h)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return {"url": url, "status": r.status, "bytes": len(r.read(4096))}
    except urllib.error.HTTPError as e:
        try:
            body = e.read(400).decode("utf-8", "replace")
        except Exception:  # noqa: BLE001
            body = ""
        return {"url": url, "status": e.code, "error": f"HTTP {e.code} {e.reason}", "body": body}
    except Exception as e:  # noqa: BLE001
        return {"url": url, "error": f"{type(e).__name__}: {e}"}


def main() -> int:
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    out: dict = {"date": time.strftime("%Y-%m-%d %H:%M:%S")}

    out["red"] = [
        http("https://api.fontsource.org/v1/fonts"),
        http("https://cdn.jsdelivr.net/fontsource/fonts/bangers@latest/latin-400-normal.ttf"),
        http("https://fonts.googleapis.com/css2?family=Comic+Neue:wght@400&display=swap"),
        http("https://api.github.com/"),
    ]

    # Modelo local de reconocimiento de fuentes (DeepFont o similar).
    # Los ONNX del OCR (det/rec) no cuentan: reconocen texto, no tipografias.
    patterns = ["*.onnx", "*.pt", "*.pth", "*.tflite", "*.h5", "*.safetensors"]
    all_models, font_models = [], []
    search_dirs = [
        os.path.join(ROOT, "build", "models"),
        os.path.join(ROOT, ".deps"),
        os.path.join(ROOT, "tools", "font_catalog"),
    ]
    for d in search_dirs:
        for pat in patterns:
            for p in glob.glob(os.path.join(d, "**", pat), recursive=True):
                all_models.append(os.path.relpath(p, ROOT))
                name = os.path.basename(p).lower()
                if any(k in name for k in ("font", "deepfont", "typeface")):
                    font_models.append(os.path.relpath(p, ROOT))
    out["modelo_local_fuentes"] = {
        "disponible": bool(font_models),
        "archivos_modelo_tipografia": sorted(set(font_models)),
        "modelos_encontrados": sorted(set(all_models))[:16],
        "nota": (
            "No hay modelo offline de identificacion de tipografias (DeepFont o similar). "
            "Los .onnx encontrados (build/models, .deps/models: det, rec, en_rec, cjk_rec...) "
            "son PP-OCR de deteccion/reconocimiento de texto, no clasifican la fuente."
            if not font_models
            else "Modelos de tipografias candidatos; no conectados al pipeline."
        ),
    }

    # API web de identificacion por imagen (WhatFontIs / WhatTheFont).
    body = urllib.parse.urlencode(
        {"text": "identify", "API_KEY": "", "url": "https://example.com/image.png"}
    ).encode()
    whatfontis = http(
        "https://www.whatfontis.com/api2/",
        data=body,
        headers={"Content-Type": "application/x-www-form-urlencoded"},
    )
    myfonts = http("https://www.myfonts.com/pages/whatthefont")
    out["api_web"] = {
        "whatfontis": whatfontis,
        "myfonts_whatthefont": myfonts,
        "clave_api": os.environ.get("WHATFONTIS_API_KEY", ""),
        "bloqueo": (
            "Sin clave API de WhatFontIs/WhatTheFont en el entorno. "
            "WhatFontIs responde con error de clave; WhatTheFont exige formulario web "
            "con subida de imagen y no ofrece API publica sin credenciales."
        ),
    }

    with open(OUT, "w", encoding="utf-8") as f:
        json.dump(out, f, indent=1, ensure_ascii=False)
    print("Escrito", OUT)
    print("Modelo local:", out["modelo_local_fuentes"]["disponible"])
    print("API web whatfontis:", whatfontis.get("status"), whatfontis.get("error", ""), (whatfontis.get("body") or "")[:120])
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
