#!/usr/bin/env python3
"""Deteccion de tipografias headless (sin GUI) sobre imagenes.

Combina y pondera varias fuentes:
  A) Similitud de glifos/plantillas: recorte de la linea de texto, binarizado
     por distancia al color de fondo, normalizado en altura y comparado con el
     texto renderizado de cada fuente del catalogo mediante NCC, Dice y
     perfiles de proyeccion (fila/columna).
  B) Caracteristicas tipograficas de imagen: aspecto/ancho, grosor de trazo
     (supervivencia a erosion), densidad de tinta, proporcion serif/sans por
     bandas superior/inferior y espaciado/huecos entre letras.
  C) Segundo motor local de plantillas: Koma.exe --font-match (C++/Qt, offscreen).
  D) API web de identificacion (WhatFontIs/WhatTheFont): se intenta y, sin
     clave, se documenta el bloqueo (docs/fonts-a/bloqueos.json).
  E) Modelo local preentrenado de fuentes: no existe offline; se indica.

Entradas:
  --run                 procesa todas las imagenes de --root (por defecto a/)
  --eval-reference      evalua sobre tools/font_reference/labels.json
  --catalog MODE        system | online | full  (tamano de catalogo)
  --weights A,B,C       pesos de glifos, caracteristicas tipograficas y Koma
  --use-koma            activa Koma.exe --font-match como fuente C
  --tag NAME            etiqueta de la iteracion para el historial de metricas

Salidas (docs/fonts-a/):
  resultados.json, resumen.md                 (--run)
  metricas_referencia_<tag>.json              (--eval-reference)
  metricas_historial.json                     (acumula iteraciones)

Uso:
  python tools/detect_fonts.py --run
  python tools/detect_fonts.py --eval-reference --tag it1 --catalog system --weights 1,0,0
"""
from __future__ import annotations

import argparse
import concurrent.futures as cf
import hashlib
import json
import math
import os
import re
import subprocess
import sys
import tempfile
import time

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KOMA_EXE = os.path.join(ROOT, "build", "Koma.exe")
QT_PLUGINS = os.path.join(ROOT, ".toolchain", "qt", "plugins")
CATALOG_INDEX = os.path.join(ROOT, "tools", "font_catalog", "catalog_index.json")
DOCS_DIR = os.path.join(ROOT, "docs", "fonts-a")
REF_DIR = os.path.join(ROOT, "tools", "font_reference")
OCR_CACHE_DIR = os.path.join(ROOT, "tools", "font_catalog", "ocr_cache")

H_NORM = 36
IMG_EXTS = {".jpg", ".jpeg", ".png", ".webp", ".bmp", ".tif", ".tiff", ".gif"}
OCR_LINE_RE = re.compile(r"^(\d+)\.\s+\[x=(-?\d+)\s+y=(-?\d+)\s+(\d+)x(\d+)\]\s+([HV])\s*(.*)$")
CONF_RE = re.compile(r"\s*\[confianza\s+(\d+)%\]\s*$")
KOMA_RE = re.compile(r"^\s{2}(.+?)\s+(\d+)%\s*(\(no fiable\))?\s*$")

# Estado por proceso trabajador.
_CAT: list[dict] = []
_CFG: dict = {}
_CJK_CMAP: dict[str, set[int]] = {}


def norm(s: str) -> str:
    return "".join(ch for ch in (s or "").lower() if ch.isalnum())


def normalize_text(t: str) -> str:
    repl = {
        "\u2018": "'", "\u2019": "'", "\u201c": '"', "\u201d": '"',
        "\u2013": "-", "\u2014": "-", "\u2026": "...", "\u00a0": " ",
        "\u3000": " ", "\u2212": "-",
    }
    for k, v in repl.items():
        t = t.replace(k, v)
    return re.sub(r"\s+", " ", t).strip()


# --------------------------------------------------------------------------
# Catalogo
# --------------------------------------------------------------------------
def load_catalog(mode: str) -> list[dict]:
    with open(CATALOG_INDEX, encoding="utf-8") as f:
        data = json.load(f)
    fonts = data["fonts"]
    if mode == "system":
        fonts = [e for e in fonts if e["source"] in ("assets", "windows")]
    elif mode == "online":
        fonts = [e for e in fonts if e["source"] in ("fontsource", "fontsource-cjk", "assets", "online-fonts")]
    out = []
    for e in fonts:
        e = dict(e)
        e["ascii_i"] = int(e["ascii"], 16)
        e["latin1_i"] = int(e["latin1"], 16)
        e["abs_path"] = e["path"] if os.path.isabs(e["path"]) else os.path.join(ROOT, e["path"])
        e["norm_family"] = norm(e["family"])
        out.append(e)
    return out


def cjk_cmap(path: str) -> set[int]:
    s = _CJK_CMAP.get(path)
    if s is None:
        try:
            from fontTools.ttLib import TTFont

            ft = TTFont(path, lazy=True, fontNumber=0)
            s = set((ft.getBestCmap() or {}).keys())
            ft.close()
        except Exception:
            s = set()
        _CJK_CMAP[path] = s
    return s


def text_chars_info(text: str) -> list[tuple[str, int]]:
    seen: set[int] = set()
    res: list[tuple[str, int]] = []
    for ch in text:
        if ch.isspace():
            continue
        cp = ord(ch)
        if cp in seen:
            continue
        seen.add(cp)
        if 0x20 <= cp <= 0x7E:
            res.append(("ascii", cp))
        elif 0xA0 <= cp <= 0x17F:
            res.append(("latin1", cp))
        elif cp >= 0x2E80:
            res.append(("other", cp))
        # Puntuacion tipografica fuera de Latin-1 (comillas, guiones): opcional.
    return res


def coverage_ok(entry: dict, chars: list[tuple[str, int]]) -> bool:
    if not chars:
        return True
    have = 0
    for kind, cp in chars:
        if kind == "ascii":
            have += (entry["ascii_i"] >> (cp - 0x20)) & 1
        elif kind == "latin1":
            have += (entry["latin1_i"] >> (cp - 0xA0)) & 1
        else:
            if entry.get("cjk") and cp in cjk_cmap(entry["abs_path"]):
                have += 1
    return have >= 0.8 * len(chars)


# --------------------------------------------------------------------------
# Cache de OCR en disco (permite reanudar y separar la fase de OCR)
# --------------------------------------------------------------------------
def _ocr_cache_file(rel: str) -> str:
    key = hashlib.sha1(rel.replace("\\", "/").encode("utf-8")).hexdigest()[:20]
    return os.path.join(OCR_CACHE_DIR, key + ".json")


def load_ocr_cache(rel: str, image_path: str) -> dict | None:
    try:
        st = os.stat(image_path)
        p = _ocr_cache_file(rel)
        if not os.path.exists(p):
            return None
        with open(p, encoding="utf-8") as f:
            d = json.load(f)
        if d.get("size") != st.st_size or abs(float(d.get("mtime", 0)) - st.st_mtime) > 2.0:
            return None
        return d.get("ocr")
    except Exception:
        return None


def save_ocr_cache(rel: str, image_path: str, ocr: dict) -> None:
    try:
        st = os.stat(image_path)
        os.makedirs(OCR_CACHE_DIR, exist_ok=True)
        p = _ocr_cache_file(rel)
        tmp = p + f".{os.getpid()}.tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump({"rel": rel, "size": st.st_size, "mtime": st.st_mtime, "ocr": ocr}, f, ensure_ascii=False)
        os.replace(tmp, p)
    except Exception:
        pass


# --------------------------------------------------------------------------
# OCR y comparador de Koma (subprocesos headless)
# --------------------------------------------------------------------------
def koma_env() -> dict:
    env = os.environ.copy()
    env["QT_PLUGIN_PATH"] = QT_PLUGINS
    env["QT_QPA_PLATFORM"] = "offscreen"
    env["QT_LOGGING_RULES"] = "*.debug=false"
    return env


def koma_ocr(image_path: str, timeout: int = 200) -> dict:
    try:
        p = subprocess.run(
            [KOMA_EXE, "--ocr", image_path, "--lang", "auto"],
            capture_output=True, text=True, encoding="utf-8", errors="replace",
            timeout=timeout, env=koma_env(), cwd=os.path.dirname(KOMA_EXE),
        )
    except subprocess.TimeoutExpired:
        return {"ok": False, "error": f"timeout OCR tras {timeout}s", "regions": []}
    except Exception as e:  # noqa: BLE001
        return {"ok": False, "error": f"{type(e).__name__}: {e}", "regions": []}
    out = p.stdout or ""
    regions = []
    for line in out.splitlines():
        m = OCR_LINE_RE.match(line.strip())
        if not m:
            continue
        idx, x, y, w, h, orient, rest = m.groups()
        rest = rest.strip()
        conf = 100
        cm = CONF_RE.search(rest)
        if cm:
            conf = int(cm.group(1))
            rest = rest[: cm.start()].strip()
        if rest == "(sin texto)":
            rest = ""
        regions.append({
            "index": int(idx), "x": int(x), "y": int(y), "w": int(w), "h": int(h),
            "vertical": orient == "V", "text": rest, "confidence": conf,
        })
    if p.returncode not in (0, 1) and not regions:
        err_lines = [ln for ln in (p.stderr or "").splitlines() if ln.strip()]
        msg = "; ".join(ln for ln in out.splitlines() if ln.startswith("Error")) or (err_lines[-1] if err_lines else f"exit {p.returncode}")
        return {"ok": False, "error": msg, "regions": []}
    return {"ok": True, "regions": regions, "engine": "onnx-ocr"}


def choose_region(regions: list[dict]) -> dict | None:
    def score(r: dict) -> float:
        letters = sum(ch.isalpha() for ch in r["text"])
        return letters * 3.0 + (r["confidence"] / 100.0) * 4.0 + len(r["text"]) * 0.15
    cands = [r for r in regions if r["text"] and sum(ch.isalnum() for ch in r["text"]) >= 2]
    if not cands:
        return None
    horiz = [r for r in cands if not r["vertical"]]
    pool = horiz if horiz else cands
    return max(pool, key=score)


def koma_match(image_path: str, box: list[int], text: str, timeout: int = 200) -> dict:
    try:
        p = subprocess.run(
            [KOMA_EXE, "--font-match", image_path, str(box[0]), str(box[1]),
             str(box[2]), str(box[3]), text],
            capture_output=True, text=True, encoding="utf-8", errors="replace",
            timeout=timeout, env=koma_env(), cwd=os.path.dirname(KOMA_EXE),
        )
    except Exception as e:  # noqa: BLE001
        return {"ok": False, "error": f"{type(e).__name__}: {e}", "candidates": []}
    cands = []
    reliable = False
    for line in (p.stdout or "").splitlines():
        m = KOMA_RE.match(line.rstrip())
        if not m:
            continue
        name, score, nf = m.groups()
        if " — " in name:
            fam, sty = name.split(" — ", 1)
        else:
            fam, sty = name, ""
        reliable = reliable or not nf
        cands.append({"family": fam.strip(), "style": sty.strip(), "score": int(score) / 100.0,
                      "reliable": not bool(nf)})
    return {"ok": bool(cands), "candidates": cands, "reliable": reliable,
            "error": "" if cands else "sin candidatos"}


# --------------------------------------------------------------------------
# Preprocesado de imagen y glifos
# --------------------------------------------------------------------------
def otsu_u8(vals: np.ndarray) -> int:
    hist = np.bincount(vals.ravel(), minlength=256).astype(np.float64)
    total = float(vals.size)
    if total <= 0:
        return 0
    sum_all = float(np.dot(np.arange(256), hist))
    wB = 0.0
    sumB = 0.0
    best = -1.0
    thr = 0
    for i in range(256):
        wB += hist[i]
        if wB == 0:
            continue
        wF = total - wB
        if wF == 0:
            break
        sumB += i * hist[i]
        mB = sumB / wB
        mF = (sum_all - sumB) / wF
        var = wB * wF * (mB - mF) ** 2
        if var > best:
            best = var
            thr = i
    return thr


def normalize_mask(arr01: np.ndarray, H: int = H_NORM) -> np.ndarray | None:
    h, w = arr01.shape
    if h < 2 or w < 2:
        return None
    nw = max(1, int(round(w * H / h)))
    if nw > 3000:
        nw = 3000
    im = Image.fromarray(np.clip(arr01 * 255.0, 0, 255).astype(np.uint8))
    im = im.resize((nw, H), Image.LANCZOS)
    out = np.asarray(im, dtype=np.float32) / 255.0
    cols = (out > 0.28).any(axis=0)
    if not cols.any():
        return None
    idx = np.where(cols)[0]
    out = out[:, idx[0]: idx[-1] + 1]
    return out


def resize_mask_width(m: np.ndarray, new_w: int) -> np.ndarray:
    if new_w == m.shape[1]:
        return m
    im = Image.fromarray(np.clip(m * 255.0, 0, 255).astype(np.uint8))
    im = im.resize((max(2, new_w), m.shape[0]), Image.LANCZOS)
    return np.asarray(im, dtype=np.float32) / 255.0


def _remove_specks(ink: np.ndarray) -> np.ndarray:
    """Apertura 3x3 con numpy: quita motas de 1 pixel y conserva trazos."""
    b = ink.copy()
    e = b[1:-1, 1:-1] & b[:-2, 1:-1] & b[2:, 1:-1] & b[1:-1, :-2] & b[1:-1, 2:]
    out = np.zeros_like(b)
    core = e
    out[1:-1, 1:-1] = core
    out[1:-1, :-2] |= core
    out[1:-1, 2:] |= core
    out[:-2, 1:-1] |= core
    out[2:, 1:-1] |= core
    out[:-2, :-2] |= core
    out[:-2, 2:] |= core
    out[2:, :-2] |= core
    out[2:, 2:] |= core
    return out if out.sum() > 0.5 * b.sum() else b


def deskew_mask(ink_u8: np.ndarray, max_angle: float = 6.0) -> tuple[np.ndarray, float]:
    """Endereza una linea de texto inclinada maximizando la energia de la proyeccion por filas."""
    im = Image.fromarray(ink_u8)

    def energy(img: Image.Image) -> float:
        a = np.asarray(img, dtype=np.float32)
        row = a.sum(axis=1)
        return float(np.dot(row, row))

    best_angle = 0.0
    best = energy(im)
    # Barrido fino (0.5 grados): en lineas muy anchas 1 grado ya deforma el aspecto.
    steps = int(round(max_angle / 0.5))
    for k in range(-steps, steps + 1):
        ang = k * 0.5
        if k == 0:
            continue
        r = im.rotate(float(ang), resample=Image.BILINEAR, expand=True, fillcolor=0)
        e = energy(r) * (1.0 - 0.0003 * abs(ang))
        if e > best:
            best = e
            best_angle = float(ang)
    if abs(best_angle) > 0.05:
        for delta in (-0.35, -0.25, -0.15, 0.15, 0.25, 0.35):
            a2 = best_angle + delta
            if abs(a2) > max_angle + 0.4:
                continue
            r = im.rotate(float(a2), resample=Image.BILINEAR, expand=True, fillcolor=0)
            e = energy(r) * (1.0 - 0.0003 * abs(a2))
            if e > best:
                best = e
                best_angle = float(a2)
    if abs(best_angle) > 0.1:
        im = im.rotate(best_angle, resample=Image.BICUBIC, expand=True, fillcolor=0)
    a = np.asarray(im, dtype=np.float32) / 255.0
    return a, best_angle


def extract_target(pil_img: Image.Image, box: list[int], pad_y_frac: float = 0.10) -> np.ndarray | None:
    x, y, w, h = box
    if w < 3 or h < 3:
        return None
    pad_x = max(2, int(round(w * 0.03)))
    pad_y = max(2, int(round(h * pad_y_frac)))
    X0 = max(0, x - pad_x)
    Y0 = max(0, y - pad_y)
    X1 = min(pil_img.width, x + w + pad_x)
    Y1 = min(pil_img.height, y + h + pad_y)
    if X1 - X0 < 4 or Y1 - Y0 < 4:
        return None
    crop = pil_img.crop((X0, Y0, X1, Y1)).convert("RGB")
    arr = np.asarray(crop, dtype=np.float32)
    border = np.concatenate([arr[0, :, :], arr[-1, :, :], arr[:, 0, :], arr[:, -1, :]], axis=0)
    bg = np.median(border, axis=0)
    diff = np.abs(arr - bg).max(axis=2)
    d8 = np.clip(diff, 0, 255).astype(np.uint8)
    thr = otsu_u8(d8)
    ink = d8 > max(int(thr), 28)
    frac = float(ink.mean())
    if frac < 0.004 or frac > 0.80:
        g = np.asarray(crop.convert("L"), dtype=np.uint8)
        t2 = otsu_u8(g)
        dark = g <= t2
        ink = dark if dark.mean() <= 0.5 else ~dark
        if ink.mean() < 0.003 or ink.mean() > 0.90:
            return None
    ink = _remove_specks(ink)
    rows = ink.sum(axis=1) >= 2
    cols = ink.sum(axis=0) >= 2
    ys = np.where(rows)[0]
    xs = np.where(cols)[0]
    if len(xs) == 0 or len(ys) == 0:
        ys = np.where(ink.any(axis=1))[0]
        xs = np.where(ink.any(axis=0))[0]
    if len(xs) == 0 or len(ys) == 0:
        return None
    sub_u8 = (ink[ys[0]: ys[-1] + 1, xs[0]: xs[-1] + 1].astype(np.uint8)) * 255
    if _CFG.get("deskew", True):
        a2, _angle = deskew_mask(sub_u8)
        rows2 = (a2 > 0.30).sum(axis=1) >= 2
        cols2 = (a2 > 0.30).sum(axis=0) >= 2
        if rows2.any() and cols2.any():
            r2 = np.where(rows2)[0]
            c2 = np.where(cols2)[0]
            a2 = a2[r2[0]: r2[-1] + 1, c2[0]: c2[-1] + 1]
        return normalize_mask(a2)
    return normalize_mask(sub_u8.astype(np.float32) / 255.0)


def render_candidate(path: str, text: str) -> np.ndarray | None:
    try:
        font = ImageFont.truetype(path, 64)
        bbox = font.getbbox(text)
        if not bbox:
            return None
        w = int(bbox[2] - bbox[0])
        h = int(bbox[3] - bbox[1])
        if w <= 0 or h <= 0:
            return None
        canvas = Image.new("L", (w + 12, h + 12), 0)
        ImageDraw.Draw(canvas).text((6 - bbox[0], 6 - bbox[1]), text, font=font, fill=255)
        arr = np.asarray(canvas, dtype=np.float32)
        ys, xs = np.where(arr > 24)
        if len(xs) == 0:
            return None
        sub = arr[ys.min(): ys.max() + 1, xs.min(): xs.max() + 1].astype(np.float32) / 255.0
        return normalize_mask(sub)
    except Exception:
        return None


# --------------------------------------------------------------------------
# Similitud y caracteristicas
# --------------------------------------------------------------------------
def ncc_aligned(a: np.ndarray, b: np.ndarray) -> float:
    ha, wa = a.shape
    wb = b.shape[1]
    W = wa if wa >= wb else wb
    A = np.zeros((ha, W), dtype=np.float32)
    A[:, :wa] = a
    B = np.zeros((ha, W), dtype=np.float32)
    B[:, :wb] = b
    A -= A.mean()
    B -= B.mean()
    den = float(np.sqrt(float((A * A).sum()) * float((B * B).sum())))
    if den < 1e-6:
        return 0.0
    return float((A * B).sum() / den)


def refined_compare(a: np.ndarray, b: np.ndarray) -> tuple[float, float, float]:
    """Compara con tolerancia de ancho (escala horizontal) y pequenos desplazamientos.

    Devuelve (mejor_ncc, mejor_dice, mejor_escala).
    """
    ha, wa = a.shape
    wb = b.shape[1]
    A = a > 0.35
    best = -2.0
    best_dice = 0.0
    best_sx = 1.0
    for sx in (0.92, 0.95, 0.98, 1.0, 1.02, 1.05, 1.08):
        nw = max(2, int(round(wb * sx)))
        bs = resize_mask_width(b, nw)
        B = bs > 0.35
        for dy in (-1, 0, 1):
            for dx in (-2, -1, 0, 1, 2):
                W = max(wa, dx + bs.shape[1]) - min(0, dx)
                H = ha + 2
                ax = -min(0, dx)
                bx = ax + dx
                X = np.zeros((H, W), dtype=np.float32)
                Y = np.zeros((H, W), dtype=np.float32)
                X[1: 1 + ha, ax: ax + wa] = a
                Y[1 + dy: 1 + dy + ha, bx: bx + bs.shape[1]] = bs
                Xm = X - X.mean()
                Ym = Y - Y.mean()
                den = float(np.sqrt(float((Xm * Xm).sum()) * float((Ym * Ym).sum())))
                if den < 1e-6:
                    continue
                v = float((Xm * Ym).sum() / den)
                if v > best:
                    best = v
                    best_sx = sx
                    Xb = np.zeros((H, W), dtype=bool)
                    Yb = np.zeros((H, W), dtype=bool)
                    Xb[1: 1 + ha, ax: ax + wa] = A
                    Yb[1 + dy: 1 + dy + ha, bx: bx + bs.shape[1]] = B
                    inter = float((Xb & Yb).sum())
                    tot = float(Xb.sum() + Yb.sum())
                    best_dice = (2.0 * inter / tot) if tot > 0 else 0.0
    return best, best_dice, best_sx


def row_profile(m: np.ndarray) -> np.ndarray:
    r = m.mean(axis=1).astype(np.float64)
    r = r - r.mean()
    n = float(np.linalg.norm(r))
    return r / n if n > 1e-6 else r


def col_profile(m: np.ndarray, bins: int = 48) -> np.ndarray:
    c = m.sum(axis=0).astype(np.float64)
    if c.size == 0:
        return np.zeros(bins)
    c2 = np.interp(np.linspace(0, 1, bins), np.linspace(0, 1, c.size), c)
    c2 = c2 - c2.mean()
    n = float(np.linalg.norm(c2))
    return c2 / n if n > 1e-6 else c2


def mask_features(m: np.ndarray) -> dict | None:
    b = m > 0.35
    h, w = b.shape
    ink = float(b.sum())
    if ink < 1.0:
        return None
    dens = ink / float(h * w)
    if h >= 3 and w >= 3:
        core = b[1:-1, 1:-1]
        e = core & b[:-2, 1:-1] & b[2:, 1:-1] & b[1:-1, :-2] & b[1:-1, 2:]
        weight = float(e.sum()) / ink
    else:
        weight = 0.0
    rows = b.sum(axis=1) / float(max(1, w))

    def band(a0: float, a1: float) -> float:
        i0 = int(a0 * h)
        i1 = max(i0 + 1, int(a1 * h))
        i1 = min(i1, h)
        return float(rows[i0:i1].mean()) if i1 > i0 else 0.0

    top = band(0.0, 0.16)
    bot = band(0.84, 1.0)
    inn = 0.5 * (band(0.22, 0.34) + band(0.66, 0.78))
    serif = (top + bot) / (2.0 * inn + 1e-3)
    cols = b.sum(axis=0)
    gaps = float((cols == 0).mean()) if w > 0 else 0.0
    return {"aspect": w / float(h), "dens": dens, "weight": weight, "serif": serif, "gaps": gaps}


def typo_similarity(ft: dict, fc: dict) -> float:
    aspect = math.exp(-abs(math.log(max(1e-3, fc["aspect"]) / max(1e-3, ft["aspect"]))) * 1.2)
    weight = math.exp(-abs(fc["weight"] - ft["weight"]) * 8.0)
    dens = math.exp(-abs(fc["dens"] - ft["dens"]) * 8.0)
    serif = math.exp(-abs(math.log((fc["serif"] + 0.05) / (ft["serif"] + 0.05))) * 0.9)
    gaps = math.exp(-abs(fc["gaps"] - ft["gaps"]) * 4.0)
    return 0.30 * aspect + 0.20 * weight + 0.15 * dens + 0.20 * serif + 0.15 * gaps


# --------------------------------------------------------------------------
# Nucleo de comparacion
# --------------------------------------------------------------------------
def match_text(pil_img: Image.Image, box: list[int], text: str, image_path: str | None) -> dict:
    text = normalize_text(text)
    if not text:
        return {"ok": False, "error": "texto vacio", "alternatives": []}
    target = extract_target(pil_img, box)
    if target is None:
        return {"ok": False, "error": "no se pudo aislar tinta en el recorte", "alternatives": []}
    t_ft = mask_features(target)
    if t_ft is None:
        return {"ok": False, "error": "recorte sin tinta suficiente", "alternatives": []}
    t_rp = row_profile(target)
    t_cp = col_profile(target)
    chars = text_chars_info(text)
    cands = [e for e in _CAT if coverage_ok(e, chars)]
    if not cands:
        cjk = [e for e in _CAT if e.get("cjk")]
        cands = cjk if cjk else _CAT[:250]

    w_glyph, w_typo, w_koma = _CFG["w_glyph"], _CFG["w_typo"], _CFG["w_koma"]
    use_koma = _CFG["use_koma"] and w_koma > 0 and image_path is not None
    koma_proc = None
    koma_map: dict[str, float] = {}
    koma_error = ""
    if use_koma:
        # Lanza Koma en segundo plano para solaparlo con la fase Python.
        try:
            koma_proc = subprocess.Popen(
                [KOMA_EXE, "--font-match", image_path, str(int(box[0])), str(int(box[1])),
                 str(int(box[2])), str(int(box[3])), text],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                encoding="utf-8", errors="replace", env=koma_env(), cwd=os.path.dirname(KOMA_EXE),
            )
        except Exception as e:  # noqa: BLE001
            koma_error = f"{type(e).__name__}: {e}"
            koma_proc = None

    # Fase 1: NCC rapido sobre todo el catalogo filtrado. Se prueba el ancho
    # propio de la fuente y el ancho reescalado al del recorte (tolerancia a
    # diferencias de tracking/hinting) para no perder al candidato correcto.
    stage1 = []
    total_cands = len(cands)
    wt = target.shape[1]
    for e in cands:
        m = render_candidate(e["abs_path"], text)
        if m is None:
            continue
        ncc = ncc_aligned(target, m)
        if abs(m.shape[1] - wt) > 1:
            mw = resize_mask_width(m, wt)
            ncc_w = ncc_aligned(target, mw)
            if ncc_w > ncc:
                ncc = ncc_w
        stage1.append((ncc, e, m))
    if not stage1:
        if koma_proc is not None:
            try:
                koma_proc.kill()
            except Exception:
                pass
        return {"ok": False, "error": "ninguna fuente pudo renderizar el texto", "alternatives": []}
    stage1.sort(key=lambda t: -t[0])

    if koma_proc is not None:
        try:
            out, err = koma_proc.communicate(timeout=_CFG["koma_timeout"])
            for line in (out or "").splitlines():
                mm = KOMA_RE.match(line.rstrip())
                if not mm:
                    continue
                name, score, _nf = mm.groups()
                fam = name.split(" — ")[0].strip()
                nf = norm(fam)
                koma_map[nf] = max(koma_map.get(nf, 0.0), int(score) / 100.0)
            if not koma_map:
                koma_error = "sin candidatos de Koma"
        except Exception as e:  # noqa: BLE001
            koma_error = f"Koma: {type(e).__name__}: {e}"
            try:
                koma_proc.kill()
            except Exception:
                pass

    weights_sum = w_glyph + w_typo + (w_koma if use_koma else 0.0)
    if weights_sum <= 0:
        weights_sum = 1.0
        w_glyph = 1.0

    # Fase 2: refinado de los mejores candidatos.
    top_n = min(_CFG["refine_top"], len(stage1))
    final = []
    for ncc1, e, m in stage1[:top_n]:
        ncc_b, dice, sx = refined_compare(target, m)
        c_rp = row_profile(m)
        c_cp = col_profile(m)
        prof = max(0.0, min(1.0, 0.5 * (float(np.dot(t_rp, c_rp)) + float(np.dot(t_cp, c_cp)))))
        s_glyph = 0.70 * max(0.0, ncc_b) + 0.15 * dice + 0.15 * prof
        c_ft = mask_features(m)
        s_typo = typo_similarity(t_ft, c_ft) if c_ft is not None else 0.0
        s_koma = koma_map.get(e["norm_family"], 0.0)
        score = (w_glyph * s_glyph + w_typo * s_typo + (w_koma * s_koma if use_koma else 0.0)) / weights_sum
        final.append({
            "font": f"{e['family']} — {e['style']}" if e["style"] and e["style"].lower() != "regular" else e["family"],
            "family": e["family"], "style": e["style"], "source": e["source"],
            "path": e["path"],
            "score": round(float(score), 4),
            "confidence": int(round(max(0.0, min(1.0, score)) * 100)),
            "breakdown": {
                "ncc": round(max(0.0, ncc_b), 4),
                "ncc_fase1": round(max(0.0, ncc1), 4),
                "dice": round(dice, 4),
                "perfil": round(prof, 4),
                "escala_ancho": round(sx, 3),
                "glifos": round(s_glyph, 4),
                "tipografia": round(s_typo, 4),
                "koma": round(s_koma, 4),
            },
        })
    final.sort(key=lambda r: -r["score"])
    for r in final:
        r["family_norm"] = norm(r["family"])
    # Alternativas: mejor estilo por familia, sin repetir familia.
    top = []
    seen_fam: set[str] = set()
    for r in final:
        if r["family_norm"] in seen_fam:
            continue
        seen_fam.add(r["family_norm"])
        top.append(r)
        if len(top) >= _CFG["top_k_report"]:
            break
    return {
        "ok": True,
        "text": text,
        "candidates_evaluated": total_cands,
        "candidates_rendered": len(stage1),
        "alternatives": top,
        "koma_used": bool(koma_map),
        "koma_error": koma_error,
        "koma_candidates": len(koma_map),
        "weights": {"glifos": w_glyph, "tipografia": w_typo, "koma": (w_koma if use_koma else 0.0)},
    }


# --------------------------------------------------------------------------
# Trabajadores
# --------------------------------------------------------------------------
def init_worker(cfg: dict) -> None:
    global _CAT, _CFG
    _CFG = cfg
    _CAT = load_catalog(cfg["catalog"])


def _ocr_with_fallback(image_path: str, pil_img: Image.Image) -> tuple[dict, str, str | None]:
    """Ejecuta OCR; si la imagen no se puede abrir en Koma, prueba con PNG temporal.

    Devuelve (resultado_ocr, ruta_para_ocr, ruta_temporal_a_borrar).
    """
    res = koma_ocr(image_path)
    ext = os.path.splitext(image_path)[1].lower()
    need_retry = (not res.get("ok")) or (not res.get("regions"))
    if need_retry and ext not in (".jpg", ".jpeg", ".png"):
        try:
            fd, tmp = tempfile.mkstemp(suffix=".png", prefix="koma_fd_")
            os.close(fd)
            pil_img.save(tmp, "PNG")
            res2 = koma_ocr(tmp)
            if res2.get("ok") and res2.get("regions"):
                return res2, tmp, tmp
            if res2.get("ok"):
                res = res2
            else:
                res = {**res2, "error": f"{res.get('error','')} | PNG: {res2.get('error','')}"}
            return res, tmp, tmp
        except Exception as e:  # noqa: BLE001
            res = {**res, "error": f"{res.get('error','')} | conversion PNG: {e}"}
    return res, image_path, None


def process_image(task: dict) -> dict:
    rel = task["rel"]
    image_path = task["abs"]
    out = {
        "file": rel.replace("\\", "/"),
        "status": "error",
        "selected_text": "",
        "box": None,
        "detected": None,
        "alternatives": [],
        "error": "",
        "metadata": {},
    }
    t0 = time.time()
    tmp_png: str | None = None
    try:
        try:
            pil_img = Image.open(image_path)
            pil_img.load()
            pil_img = pil_img.convert("RGB")
            out["metadata"]["size"] = [pil_img.width, pil_img.height]
        except Exception as e:  # noqa: BLE001
            out["error"] = f"No se pudo abrir la imagen: {type(e).__name__}: {e}"
            return out
        ocr = load_ocr_cache(rel, image_path)
        if ocr is not None:
            ocr_path, tmp_png = image_path, None
            out["metadata"]["ocr_cache"] = True
        else:
            ocr, ocr_path, tmp_png = _ocr_with_fallback(image_path, pil_img)
            out["metadata"]["ocr_cache"] = False
            if ocr.get("ok"):
                save_ocr_cache(rel, image_path, ocr)
        out["metadata"]["ocr_engine"] = ocr.get("engine", "")
        out["metadata"]["ocr_regions"] = len(ocr.get("regions", []))
        out["metadata"]["ocr_text_regions"] = sum(1 for r in ocr.get("regions", []) if r.get("text"))
        if not ocr.get("ok"):
            out["status"] = "error_ocr"
            out["error"] = ocr.get("error", "OCR fallo")
            return out
        regions = ocr.get("regions", [])
        if not regions:
            out["status"] = "sin_texto"
            out["error"] = ""
            return out
        # Probar regiones en orden de utilidad hasta que una de recorte valido.
        def rscore(r: dict) -> float:
            letters = sum(ch.isalpha() for ch in r["text"])
            return letters * 3.0 + (r["confidence"] / 100.0) * 4.0 + len(r["text"]) * 0.15

        cand_regions = [r for r in regions if r["text"] and sum(ch.isalnum() for ch in r["text"]) >= 2]
        if not cand_regions:
            out["status"] = "sin_texto"
            out["error"] = "hay regiones pero ninguna con texto reconocido"
            return out
        horiz = [r for r in cand_regions if not r["vertical"]]
        pool = sorted(horiz if horiz else cand_regions, key=rscore, reverse=True)
        match = None
        region = None
        for r in pool[:6]:
            box = [max(0, r["x"] - 2), max(0, r["y"] - 2), r["w"] + 4, r["h"] + 4]
            match = match_text(pil_img, box, r["text"], ocr_path)
            if match.get("ok"):
                region = r
                break
        if match is None or not match.get("ok") or region is None:
            out["status"] = "sin_recorte_util"
            out["error"] = (match or {}).get("error", "sin region util")
            return out
        out["selected_text"] = match["text"]
        out["box"] = [region["x"], region["y"], region["w"], region["h"]]
        out["metadata"]["vertical"] = bool(region["vertical"])
        out["metadata"]["ocr_confidence"] = region["confidence"]
        out["metadata"]["candidates_evaluated"] = match["candidates_evaluated"]
        out["metadata"]["candidates_rendered"] = match["candidates_rendered"]
        out["metadata"]["weights"] = match["weights"]
        out["metadata"]["koma_used"] = match["koma_used"]
        if match.get("koma_error"):
            out["metadata"]["koma_error"] = match["koma_error"]
        alts = match["alternatives"]
        out["alternatives"] = [
            {k: v for k, v in a.items() if k in ("font", "family", "style", "source", "score", "confidence", "breakdown")}
            for a in alts
        ]
        if alts:
            top = alts[0]
            margin = top["score"] - (alts[1]["score"] if len(alts) > 1 else 0.0)
            out["detected"] = {
                "font": top["font"],
                "family": top["family"],
                "style": top["style"],
                "confidence": top["confidence"],
                "score": top["score"],
                "margin": round(margin, 4),
                "breakdown": top["breakdown"],
            }
            out["status"] = "ok"
        else:
            out["status"] = "sin_resultado"
            out["error"] = "comparador sin alternativas"
        if region["vertical"]:
            out["metadata"]["nota_vertical"] = "region vertical: la comparacion horizontal es aproximada"
        return out
    except Exception as e:  # noqa: BLE001
        out["status"] = "error"
        out["error"] = f"{type(e).__name__}: {e}"
        return out
    finally:
        if tmp_png:
            try:
                os.remove(tmp_png)
            except OSError:
                pass
        out["elapsed_s"] = round(time.time() - t0, 1)


def process_reference(task: dict) -> dict:
    item = task["item"]
    path = os.path.join(REF_DIR, item["file"])
    out = {
        "file": item["file"],
        "family_ref": item["family"],
        "style_ref": item.get("style", ""),
        "text_ref": item["text"],
        "selected_text": "",
        "status": "error",
        "error": "",
        "alternatives": [],
    }
    try:
        pil_img = Image.open(path)
        pil_img.load()
        pil_img = pil_img.convert("RGB")
        match = match_text(pil_img, item["box"], item["text"], path if _CFG["use_koma"] else None)
        if not match.get("ok"):
            out["error"] = match.get("error", "sin resultado")
            return out
        out["selected_text"] = match["text"]
        out["status"] = "ok"
        out["alternatives"] = [
            {k: v for k, v in a.items() if k in ("font", "family", "style", "score", "confidence", "breakdown")}
            for a in match["alternatives"]
        ]
        return out
    except Exception as e:  # noqa: BLE001
        out["error"] = f"{type(e).__name__}: {e}"
        return out


def process_task(task: dict) -> dict:
    if task["kind"] == "ref":
        return process_reference(task)
    return process_image(task)


# --------------------------------------------------------------------------
# Orquestacion
# --------------------------------------------------------------------------
def discover_images(root: str) -> list[str]:
    found = []
    for dirpath, _dirnames, filenames in os.walk(root):
        for fn in filenames:
            if os.path.splitext(fn)[1].lower() in IMG_EXTS:
                p = os.path.join(dirpath, fn)
                found.append(os.path.relpath(p, ROOT))
    found.sort()
    return found


def ocr_cache_task(rel: str) -> tuple[str, str]:
    image_path = os.path.join(ROOT, rel)
    if load_ocr_cache(rel, image_path) is not None:
        return rel, "cache"
    try:
        pil_img = Image.open(image_path)
        pil_img.load()
        pil_img = pil_img.convert("RGB")
    except Exception as e:  # noqa: BLE001
        return rel, f"error imagen: {type(e).__name__}: {e}"
    ocr, _ocr_path, tmp_png = _ocr_with_fallback(image_path, pil_img)
    if tmp_png:
        try:
            os.remove(tmp_png)
        except OSError:
            pass
    if not ocr.get("ok"):
        return rel, f"error OCR: {ocr.get('error', '?')}"
    save_ocr_cache(rel, image_path, ocr)
    return rel, "ok"


def run_ocr_only(root_arg: str, workers: int) -> int:
    root = root_arg if os.path.isabs(root_arg) else os.path.join(ROOT, root_arg)
    rels = [r.replace("\\", "/") for r in discover_images(root)]
    print(f"OCR de {len(rels)} imagenes con {workers} hilos (cache en tools/font_catalog/ocr_cache)", flush=True)
    t0 = time.time()
    done = 0
    problems = []
    with cf.ThreadPoolExecutor(max_workers=workers) as ex:
        futs = {ex.submit(ocr_cache_task, rel): rel for rel in rels}
        for fut in cf.as_completed(futs):
            done += 1
            rel, status = fut.result()
            if status not in ("ok", "cache"):
                problems.append((rel, status))
            if done % 5 == 0 or done == len(rels):
                print(f"  {done}/{len(rels)}  ({round(time.time() - t0, 1)}s)", flush=True)
    print(f"OCR terminado en {round(time.time() - t0, 1)}s; problemas: {len(problems)}", flush=True)
    for rel, st in problems[:20]:
        print("  PROBLEMA:", rel, st, flush=True)
    return 0


def run_pool(tasks: list[dict], cfg: dict, workers: int, progress_every: int = 10) -> list[dict]:
    results = []
    with cf.ProcessPoolExecutor(max_workers=workers, initializer=init_worker, initargs=(cfg,)) as ex:
        futures = {ex.submit(process_task, t): t for t in tasks}
        done = 0
        for fut in cf.as_completed(futures):
            done += 1
            try:
                results.append(fut.result())
            except Exception as e:  # noqa: BLE001
                t = futures[fut]
                key = t.get("rel") or t.get("item", {}).get("file", "?")
                results.append({"file": key, "status": "error", "error": f"worker: {type(e).__name__}: {e}", "alternatives": []})
            if done % progress_every == 0 or done == len(tasks):
                print(f"  {done}/{len(tasks)}", flush=True)
    order = {(t.get("rel") or t.get("item", {}).get("file")): i for i, t in enumerate(tasks)}
    results.sort(key=lambda r: order.get(r.get("file"), 1 << 30))
    return results


def eval_reference(cfg: dict, args) -> int:
    labels_path = os.path.join(REF_DIR, "labels.json")
    with open(labels_path, encoding="utf-8") as f:
        labels = json.load(f)
    tasks = [{"kind": "ref", "item": it} for it in labels["items"]]
    workers = min(args.workers, max(1, len(tasks)))
    print(f"Evaluando referencia: {len(tasks)} imagenes, catalogo={cfg['catalog']}, pesos={cfg['w_glyph']},{cfg['w_typo']},{cfg['w_koma']}, koma={cfg['use_koma']}")
    t0 = time.time()
    results = run_pool(tasks, cfg, workers, progress_every=5)
    n = len(results)
    ok = [r for r in results if r["status"] == "ok"]
    top1_hits = 0
    top5_hits = 0
    top10_hits = 0
    detail = []
    for r in results:
        ref = norm(r.get("family_ref", ""))
        alts = r.get("alternatives", [])
        fams = [norm(a["family"]) for a in alts]
        hit1 = bool(alts) and fams[0] == ref
        hit5 = ref in fams[:5]
        hit10 = ref in fams[:10]
        top1_hits += int(hit1)
        top5_hits += int(hit5)
        top10_hits += int(hit10)
        detail.append({
            "file": r["file"],
            "family_ref": r.get("family_ref", ""),
            "status": r["status"],
            "error": r.get("error", ""),
            "text": r.get("selected_text", ""),
            "top1": alts[0]["family"] if alts else "",
            "top1_score": alts[0]["score"] if alts else 0.0,
            "hit_top1": hit1,
            "hit_top5": hit5,
            "top5": [{"family": a["family"], "score": a["score"], "confidence": a["confidence"]} for a in alts[:5]],
        })
    metrics = {
        "tag": args.tag,
        "date": time.strftime("%Y-%m-%d %H:%M:%S"),
        "config": {
            "catalog": cfg["catalog"],
            "catalog_size": len(load_catalog(cfg["catalog"])),
            "weights": {"glifos": cfg["w_glyph"], "tipografia": cfg["w_typo"], "koma": cfg["w_koma"] if cfg["use_koma"] else 0.0},
            "use_koma": cfg["use_koma"],
            "refine_top": cfg["refine_top"],
            "deskew": cfg.get("deskew", True),
        },
        "n": n,
        "ok": len(ok),
        "top1_hits": top1_hits,
        "top5_hits": top5_hits,
        "top10_hits": top10_hits,
        "top1_acc": round(100.0 * top1_hits / max(1, n), 1),
        "top5_acc": round(100.0 * top5_hits / max(1, n), 1),
        "top10_acc": round(100.0 * top10_hits / max(1, n), 1),
        "elapsed_s": round(time.time() - t0, 1),
        "detail": detail,
    }
    os.makedirs(DOCS_DIR, exist_ok=True)
    tag = args.tag or "sin_tag"
    with open(os.path.join(DOCS_DIR, f"metricas_referencia_{tag}.json"), "w", encoding="utf-8") as f:
        json.dump(metrics, f, indent=1, ensure_ascii=False)
    hist_path = os.path.join(DOCS_DIR, "metricas_historial.json")
    hist = []
    if os.path.exists(hist_path):
        try:
            with open(hist_path, encoding="utf-8") as f:
                hist = json.load(f)
        except Exception:
            hist = []
    hist = [h for h in hist if h.get("tag") != tag]
    hist.append({k: metrics[k] for k in ("tag", "date", "config", "n", "ok", "top1_hits", "top5_hits", "top10_hits", "top1_acc", "top5_acc", "top10_acc", "elapsed_s")})
    hist.sort(key=lambda h: h["date"])
    with open(hist_path, "w", encoding="utf-8") as f:
        json.dump(hist, f, indent=1, ensure_ascii=False)
    print(f"[{tag}] top-1 {metrics['top1_acc']}%  top-5 {metrics['top5_acc']}%  top-10 {metrics['top10_acc']}%  ({len(ok)}/{n} ok, {metrics['elapsed_s']}s)")
    for d in detail:
        if not d["hit_top5"]:
            print("  FALLO top5:", d["file"], "| ref:", d["family_ref"], "| top1:", d["top1"], "|", d["top5"][:3])
    return 0


def write_summary_md(payload: dict, out_md: str) -> None:
    lines = []
    lines.append("# Deteccion de tipografias en `a/` (headless)")
    lines.append("")
    lines.append(f"Generado: {payload['generated']}")
    lines.append("")
    lines.append("## Cobertura")
    lines.append("")
    lines.append(f"- Imagenes encontradas (recursivo): **{payload['total_found']}**")
    lines.append(f"- Imagenes procesadas: **{payload['total_processed']}**")
    lines.append(f"- Con tipografia detectada: **{payload['with_detection']}**")
    lines.append(f"- Sin texto: **{payload['without_text']}**")
    lines.append(f"- Con error: **{payload['errors']}**")
    lines.append(f"- Catalogo usado: **{payload['catalog_size']} fuentes** ({payload['catalog_mode']})")
    lines.append(f"- Pesos: glifos {payload['weights']['glifos']}, tipografia {payload['weights']['tipografia']}, Koma {payload['weights']['koma']}")
    lines.append("")
    lines.append("## Fuentes de datos")
    lines.append("")
    for s in payload["sources"]:
        lines.append(f"- {s}")
    lines.append("")
    lines.append("## Resultado por imagen")
    lines.append("")
    lines.append("| # | Imagen | Texto OCR | Tipografia detectada | Conf. | Margen | Alternativas top-5 (familia: puntaje) |")
    lines.append("|---|--------|-----------|----------------------|-------|--------|----------------------------------------|")
    for i, r in enumerate(payload["results"], 1):
        img = r["file"].replace("|", "/")
        text = (r.get("selected_text") or "").replace("|", "/")
        if len(text) > 42:
            text = text[:39] + "..."
        det = r.get("detected")
        if det:
            font = det["font"].replace("|", "/")
            conf = f"{det['confidence']}%"
            margin = f"{det['margin']:.3f}"
        else:
            font = f"— ({r['status']})"
            conf = "—"
            margin = "—"
        alts = r.get("alternatives", [])[:5]
        alt_txt = "; ".join(f"{a['family']} {a['confidence']}%" for a in alts) if alts else "—"
        if r.get("error"):
            alt_txt = (alt_txt + " | error: " + r["error"].replace("|", "/")) if alts else "error: " + r["error"].replace("|", "/")
        lines.append(f"| {i} | `{img}` | {text or '—'} | {font} | {conf} | {margin} | {alt_txt} |")
    lines.append("")
    lines.append("## Metricas de ajuste (conjunto de referencia etiquetado)")
    lines.append("")
    hist = payload.get("metrics_history", [])
    if hist:
        lines.append("| Iteracion | Catalogo (tam.) | Pesos (glifos, tipografia, Koma) | Top-1 | Top-5 | Top-10 |")
        lines.append("|-----------|-----------------|-----------------------------------|-------|-------|--------|")
        for h in hist:
            c = h["config"]
            w = c["weights"]
            lines.append(f"| {h['tag']} | {c['catalog']} ({c['catalog_size']}) | {w['glifos']}, {w['tipografia']}, {w['koma']} | {h['top1_acc']}% | {h['top5_acc']}% | {h['top10_acc']}% |")
    else:
        lines.append("Sin metricas de referencia registradas.")
    lines.append("")
    lines.append("## Bloqueos y fuentes no disponibles")
    lines.append("")
    for b in payload.get("blockers", []):
        lines.append(f"- {b}")
    lines.append("")
    lines.append("## Notas")
    lines.append("")
    for n in payload.get("notes", []):
        lines.append(f"- {n}")
    lines.append("")
    with open(out_md, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))


def run_all(cfg: dict, args) -> int:
    root = os.path.join(ROOT, args.root) if not os.path.isabs(args.root) else args.root
    rels = [r.replace("\\", "/") for r in discover_images(root)]
    total_found = len(rels)
    print(f"Imagenes encontradas en {args.root}: {total_found}")
    tasks = [{"kind": "image", "rel": rel, "abs": os.path.join(ROOT, rel)} for rel in rels]
    workers = max(1, min(args.workers, total_found or 1))
    t0 = time.time()
    results = run_pool(tasks, cfg, workers, progress_every=10)
    elapsed = round(time.time() - t0, 1)

    total_processed = len(results)
    with_det = sum(1 for r in results if r.get("status") == "ok" and r.get("detected"))
    without_text = sum(1 for r in results if r.get("status") == "sin_texto")
    errors = sum(1 for r in results if r.get("status") not in ("ok", "sin_texto"))

    # Historial de metricas
    hist_path = os.path.join(DOCS_DIR, "metricas_historial.json")
    hist = []
    if os.path.exists(hist_path):
        try:
            with open(hist_path, encoding="utf-8") as f:
                hist = json.load(f)
        except Exception:
            hist = []

    blocker_path = os.path.join(DOCS_DIR, "bloqueos.json")
    blockers = []
    if os.path.exists(blocker_path):
        try:
            with open(blocker_path, encoding="utf-8") as f:
                bj = json.load(f)
            ml = bj.get("modelo_local_fuentes", {})
            blockers.append("API web de identificacion (WhatFontIs/WhatTheFont): " + bj.get("api_web", {}).get("bloqueo", "sin clave"))
            blockers.append("Modelo local preentrenado de tipografias: " + ml.get("nota", "no disponible"))
        except Exception:
            pass
    blockers.append("Fuente de catalogo usada: local + Fontsource (tools/font_catalog/download_log.json).")

    payload = {
        "generated": time.strftime("%Y-%m-%d %H:%M:%S"),
        "root": args.root,
        "total_found": total_found,
        "total_processed": total_processed,
        "with_detection": with_det,
        "without_text": without_text,
        "errors": errors,
        "catalog_mode": cfg["catalog"],
        "catalog_size": len(load_catalog(cfg["catalog"])),
        "weights": {"glifos": cfg["w_glyph"], "tipografia": cfg["w_typo"], "koma": cfg["w_koma"] if cfg["use_koma"] else 0.0},
        "use_koma": cfg["use_koma"],
        "elapsed_s": elapsed,
        "sources": [
            "A) Similitud de glifos/plantillas (NCC + Dice + perfiles de proyeccion) en Python/PIL.",
            f"B) Caracteristicas tipograficas de imagen (aspecto, grosor, densidad, serif/sans, espaciado), peso {cfg['w_typo']}.",
            "C) Motor local Koma --font-match (plantillas C++/Qt offscreen)" + (f", peso {cfg['w_koma']}." if cfg["use_koma"] else " (no activado en esta corrida)."),
            "D) API web WhatFontIs/WhatTheFont: sin clave; bloqueo documentado en bloqueos.json.",
            "E) Modelo local preentrenado de fuentes: no existe offline; modelos ONNX presentes son OCR de texto.",
            "F) Catalogo: assets/fonts, online-fonts (20 proveedores), letras edicion manga-comics, C:/Windows/Fonts y Fontsource (descargado).",
        ],
        "blockers": blockers,
        "notes": [
            "La confianza es el puntaje fusionado 0-100 del mejor candidato; el margen es top1-top2.",
            "Las alternativas se calculan sobre el catalogo filtrado por cobertura de caracteres del texto OCR.",
            "La metrica de acierto se mide en el conjunto etiquetado tools/font_reference (ver metricas_historial.json).",
        ],
        "metrics_history": hist,
        "results": results,
    }
    os.makedirs(DOCS_DIR, exist_ok=True)
    out_json = os.path.join(ROOT, args.out_json)
    out_md = os.path.join(ROOT, args.out_md)
    with open(out_json, "w", encoding="utf-8") as f:
        json.dump(payload, f, indent=1, ensure_ascii=False)
    write_summary_md(payload, out_md)
    print(f"Listo en {elapsed}s: {total_processed}/{total_found} procesadas, {with_det} con deteccion, {without_text} sin texto, {errors} errores")
    print("Escrito:", os.path.relpath(out_json, ROOT), "y", os.path.relpath(out_md, ROOT))
    return 0


def build_cfg(args) -> dict:
    wg, wt, wk = [float(x) for x in args.weights.split(",")]
    return {
        "catalog": args.catalog,
        "w_glyph": wg,
        "w_typo": wt,
        "w_koma": wk,
        "use_koma": bool(args.use_koma) and wk > 0,
        "refine_top": args.refine_top,
        "top_k_report": max(5, args.top_k),
        "koma_timeout": args.koma_timeout,
        "deskew": not bool(args.no_deskew),
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Deteccion de tipografias headless")
    ap.add_argument("--run", action="store_true", help="procesa todas las imagenes de --root")
    ap.add_argument("--ocr-only", action="store_true", help="solo ejecuta OCR y llena la cache")
    ap.add_argument("--eval-reference", action="store_true", help="evalua tools/font_reference")
    ap.add_argument("--root", default="a")
    ap.add_argument("--catalog", choices=["system", "online", "full"], default="full")
    ap.add_argument("--weights", default="0.65,0.20,0.15", help="pesos glifos,tipografia,koma")
    ap.add_argument("--use-koma", action="store_true")
    ap.add_argument("--refine-top", type=int, default=90)
    ap.add_argument("--top-k", type=int, default=10)
    ap.add_argument("--workers", type=int, default=6)
    ap.add_argument("--koma-timeout", type=int, default=200)
    ap.add_argument("--no-deskew", action="store_true", help="desactiva el enderezado de linea")
    ap.add_argument("--tag", default="")
    ap.add_argument("--out-json", default="docs/fonts-a/resultados.json")
    ap.add_argument("--out-md", default="docs/fonts-a/resumen.md")
    args = ap.parse_args()
    if not args.run and not args.eval_reference and not args.ocr_only:
        ap.print_help()
        return 2
    if args.ocr_only:
        return run_ocr_only(args.root, max(1, args.workers))
    cfg = build_cfg(args)
    if args.eval_reference:
        return eval_reference(cfg, args)
    return run_all(cfg, args)


if __name__ == "__main__":
    sys.exit(main())
