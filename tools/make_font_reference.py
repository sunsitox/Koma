#!/usr/bin/env python3
"""Genera un conjunto de referencia etiquetado para medir el acierto.

Toma fuentes del catalogo (tools/font_catalog/catalog_index.json), reserva 30
familias al azar (semilla fija) y renderiza imagenes tipo comic con PIL:
texto oscuro sobre fondo claro (con rotaciones, desenfoque y JPEG) y texto
claro con contorno sobre fondo oscuro. Cada imagen guarda su etiqueta real
(familia, estilo, ruta de la fuente, texto y caja) en labels.json.

Uso: python tools/make_font_reference.py [--count 30]
"""
from __future__ import annotations

import argparse
import json
import os
import random
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CATALOG = os.path.join(ROOT, "tools", "font_catalog", "catalog_index.json")
OUT_DIR = os.path.join(ROOT, "tools", "font_reference")
IMG_DIR = os.path.join(OUT_DIR, "images")

PHRASES = [
    "I CAN'T BELIEVE IT!",
    "WAIT FOR ME...",
    "WHAT IS GOING ON?",
    "WE HAVE TO HURRY!",
    "THIS IS THE END.",
    "NO WAY!",
    "LOOK OUT BELOW!",
    "I WILL FIND YOU.",
    "THEY ARE COMING!",
    "DON'T LET GO!",
]


def norm(s: str) -> str:
    return "".join(ch for ch in (s or "").lower() if ch.isalnum())


def covers(entry: dict, text: str) -> bool:
    ascii_i = int(entry["ascii"], 16)
    latin_i = int(entry["latin1"], 16)
    for ch in set(text):
        if ch.isspace():
            continue
        cp = ord(ch)
        if 0x20 <= cp <= 0x7E:
            if not ((ascii_i >> (cp - 0x20)) & 1):
                return False
        elif 0xA0 <= cp <= 0x17F:
            if not ((latin_i >> (cp - 0xA0)) & 1):
                return False
        elif cp >= 0x2E80:
            return False
    return True


def make_variant(font_path: str, family: str, style: str, text: str, variant: int, rng: random.Random):
    size = rng.choice([44, 48, 52, 56, 60, 64])
    font = ImageFont.truetype(font_path, size)
    bbox = font.getbbox(text)
    tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
    if tw <= 10 or th <= 8:
        return None
    pad = 28
    W, H = tw + 2 * pad, th + 2 * pad
    dark_bg = variant >= 20
    if dark_bg:
        bg = rng.choice([(22, 24, 32), (40, 18, 18), (15, 35, 30), (30, 24, 48)])
        fg = rng.choice([(252, 248, 230), (255, 230, 90), (245, 245, 255)])
        stroke_fill = (8, 8, 8)
        stroke_width = 2
    else:
        bg = rng.choice([(250, 250, 248), (245, 238, 220), (232, 240, 250), (255, 255, 255)])
        fg = rng.choice([(10, 10, 10), (20, 16, 24), (30, 10, 10)])
        stroke_fill = (250, 250, 250)
        stroke_width = 1 if variant % 4 == 0 else 0

    img = Image.new("RGB", (W, H), bg)
    draw = ImageDraw.Draw(img)
    draw.text((pad - bbox[0], pad - bbox[1]), text, font=font, fill=fg,
              stroke_width=stroke_width, stroke_fill=stroke_fill)

    angle = rng.uniform(-4.0, 4.0)
    if abs(angle) > 0.6:
        img = img.rotate(angle, resample=Image.BICUBIC, expand=True, fillcolor=bg)
    if variant % 5 == 0:
        img = img.filter(ImageFilter.GaussianBlur(radius=0.6))
    if variant % 3 == 0:
        arr = np.asarray(img, dtype=np.float32)
        noise = np.random.default_rng(rng.randrange(1 << 30)).normal(0, 6.0, arr.shape)
        img = Image.fromarray(np.clip(arr + noise, 0, 255).astype(np.uint8))

    # Caja = pixeles que difieren del fondo (tras rotar/desenfocar).
    arr = np.asarray(img, dtype=np.float32)
    bgc = np.array(bg, dtype=np.float32)
    mask = np.abs(arr - bgc).max(axis=2) > 35
    # Ignora motas de ruido: una fila/columna cuenta solo con >=2 pixeles de tinta.
    rows = mask.sum(axis=1) >= 2
    cols = mask.sum(axis=0) >= 2
    if not rows.any() or not cols.any():
        return None
    ys = np.where(rows)[0]
    xs = np.where(cols)[0]
    x0, x1, y0, y1 = xs[0], xs[-1] + 1, ys[0], ys[-1] + 1
    if (x1 - x0) * (y1 - y0) < 400:
        return None
    box = [int(x0), int(y0), int(x1 - x0), int(y1 - y0)]

    ext = "jpg" if variant % 2 == 0 else "png"
    return img, box, ext


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--count", type=int, default=30)
    ap.add_argument("--seed", type=int, default=7)
    args = ap.parse_args()

    os.makedirs(IMG_DIR, exist_ok=True)
    with open(CATALOG, encoding="utf-8") as f:
        cat = json.load(f)
    fonts = cat["fonts"]

    rng = random.Random(args.seed)
    ptr = 0
    npr = len(PHRASES)
    labels = []
    # Baraja determinista de fuentes con cobertura ASCII.
    order = list(range(len(fonts)))
    rng.shuffle(order)
    for idx in order:
        if len(labels) >= args.count:
            break
        e = fonts[idx]
        text = PHRASES[len(labels) % npr]
        if not covers(e, text):
            continue
        path = e["path"] if os.path.isabs(e["path"]) else os.path.join(ROOT, e["path"])
        variant = len(labels)
        try:
            made = make_variant(path, e["family"], e["style"], text, variant, rng)
        except Exception:
            made = None
        if made is None:
            continue
        img, box, ext = made
        name = f"ref_{len(labels):03d}.{ext}"
        target = os.path.join(IMG_DIR, name)
        if ext == "jpg":
            img.save(target, quality=rng.choice([78, 85, 92]))
        else:
            img.save(target)
        labels.append({
            "file": "images/" + name,
            "family": e["family"],
            "style": e["style"],
            "font_path": e["path"],
            "source": e["source"],
            "text": text,
            "box": box,
            "dark_bg": variant >= 20,
            "size": [img.width, img.height],
        })
        ptr += 1

    with open(os.path.join(OUT_DIR, "labels.json"), "w", encoding="utf-8") as f:
        json.dump({"seed": args.seed, "count": len(labels), "items": labels}, f, indent=1, ensure_ascii=False)
    print(f"Referencia: {len(labels)} imagenes etiquetadas en tools/font_reference/")
    for it in labels[:4]:
        print(" ", it["file"], "|", it["family"], "|", it["text"])
    return 0


if __name__ == "__main__":
    sys.exit(main())
