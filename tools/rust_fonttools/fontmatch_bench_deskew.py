#!/usr/bin/env python3
"""Mide Koma.exe --font-match con el recorte enderezado (como hace la app con
el poligono del OCR), no con la caja alineada de la imagen rotada.

Uso: python tools/rust_fonttools/fontmatch_bench_deskew.py [--jobs 2] [--out x.json]
"""
import argparse
import concurrent.futures as cf
import json
import os
import re
import subprocess
import sys
import tempfile
import time

import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE = os.path.join(ROOT, "build", "Koma.exe")
REF = os.path.join(ROOT, "tools", "font_reference")
CAND_RE = re.compile(r"^\s{2}(.+?)\s+(\d+)%\s*(\(no fiable\))?\s*$")


def norm(s):
    return "".join(ch for ch in (s or "").lower() if ch.isalnum())


def name_variants(family, style):
    """Nombres validos de una fuente: el catalogo a veces mete el estilo en la
    familia (Takezo/Tilt) y Qt lo separa (Takezo Tilt). Cuenta como acierto si
    el nombre de la candidata equivale a la familia, a familia+estilo, o si
    ambos nombres completos coinciden."""
    rf, rs = norm(family), norm(style)
    return {rf, rf + rs, norm(family + " " + style)}


def is_hit(cand_name, item):
    variants = name_variants(item["family"], item.get("style", ""))
    parts = cand_name.split(" — ", 1)
    cf = norm(parts[0])
    cs = norm(parts[1]) if len(parts) > 1 else ""
    return cf in variants or (cf + cs) in variants


def deskew_crop(path, box, max_angle=6.0):
    img = Image.open(path).convert("RGB")
    x, y, w, h = box
    pad = 4
    X0, Y0 = max(0, x - pad), max(0, y - pad)
    X1, Y1 = min(img.width, x + w + pad), min(img.height, y + h + pad)
    crop = img.crop((X0, Y0, X1, Y1))
    arr = np.asarray(crop, dtype=np.float32)
    border = np.concatenate([arr[0], arr[-1], arr[:, 0], arr[:, -1]], axis=0)
    bg = np.median(border, axis=0)
    d = np.abs(arr - bg).max(axis=2)
    rows = (d > 35).sum(axis=1).astype(np.float32)
    best_a, best_e = 0.0, float(np.dot(rows, rows))
    steps = int(round(max_angle / 0.5))
    for k in range(-steps, steps + 1):
        if k == 0:
            continue
        a = k * 0.5
        r = crop.rotate(a, resample=Image.BILINEAR, expand=True,
                        fillcolor=tuple(int(v) for v in bg))
        ra = np.asarray(r, dtype=np.float32)
        rd = np.abs(ra - bg).max(2)
        rr = (rd > 35).sum(axis=1).astype(np.float32)
        e = float(np.dot(rr, rr))
        if e > best_e:
            best_e, best_a = e, a
    if abs(best_a) > 0.1:
        crop = crop.rotate(best_a, resample=Image.BICUBIC, expand=True,
                           fillcolor=tuple(int(v) for v in bg))
    return crop, best_a


def run_one(item):
    t0 = time.time()
    image_path = os.path.join(REF, item["file"])
    crop, angle = deskew_crop(image_path, item["box"])
    fd, tmp = tempfile.mkstemp(suffix=".png", prefix="fmb_")
    os.close(fd)
    try:
        crop.save(tmp, "PNG")
        # Sin QT_QPA_PLATFORM=offscreen: la plataforma offscreen rasteriza las
        # fuentes distinto y da resultados que no son los de la app.
        env = os.environ.copy()
        p = subprocess.run(
            [EXE, "--font-match", tmp, "0", "0", str(crop.width), str(crop.height), item["text"]],
            capture_output=True, text=True, encoding="utf-8", errors="replace",
            cwd=os.path.dirname(EXE), env=env, timeout=600,
        )
    finally:
        try:
            os.remove(tmp)
        except OSError:
            pass
    cands = []
    for line in (p.stdout or "").splitlines():
        m = CAND_RE.match(line.rstrip())
        if m:
            cands.append({"name": m.group(1).strip(), "score": int(m.group(2)) / 100.0,
                          "reliable": not m.group(3)})
    hits = [is_hit(c["name"], item) for c in cands]
    return {
        "file": item["file"], "family_ref": item["family"], "style_ref": item.get("style", ""),
        "text": item["text"],
        "angle": angle,
        "top1": cands[0]["name"] if cands else "",
        "score": cands[0]["score"] if cands else 0.0,
        "hit_top1": bool(hits) and hits[0],
        "hit_top5": any(hits[:5]),
        "hit_top10": any(hits[:10]),
        "rank": (hits.index(True) + 1) if True in hits else 0,
        "elapsed_s": round(time.time() - t0, 1),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--limit", type=int, default=0)
    ap.add_argument("--only", default="")
    ap.add_argument("--out", default="")
    args = ap.parse_args()
    with open(os.path.join(REF, "labels.json"), encoding="utf-8") as f:
        items = json.load(f)["items"]
    if args.only:
        keys = [k.strip() for k in args.only.split(",") if k.strip()]
        items = [it for it in items if any(k in it["file"] for k in keys)]
    if args.limit:
        items = items[: args.limit]
    t0 = time.time()
    results = [None] * len(items)
    with cf.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as ex:
        futs = {ex.submit(run_one, it): i for i, it in enumerate(items)}
        for fut in cf.as_completed(futs):
            i = futs[fut]
            try:
                results[i] = fut.result()
            except Exception as e:  # noqa: BLE001
                results[i] = {"file": items[i]["file"], "family_ref": items[i]["family"],
                              "hit_top1": False, "error": str(e)}
    n = len(results)
    top1 = sum(1 for r in results if r.get("hit_top1"))
    top5 = sum(1 for r in results if r.get("hit_top5"))
    top10 = sum(1 for r in results if r.get("hit_top10"))
    summary = {
        "n": n, "top1": top1, "top5": top5, "top10": top10,
        "top1_acc": round(100.0 * top1 / max(1, n), 1),
        "top5_acc": round(100.0 * top5 / max(1, n), 1),
        "top10_acc": round(100.0 * top10 / max(1, n), 1),
        "elapsed_s": round(time.time() - t0, 1),
        "detail": results,
    }
    print(f"n={n} top1={summary['top1_acc']}% top5={summary['top5_acc']}% "
          f"top10={summary['top10_acc']}% ({summary['elapsed_s']}s)")
    for r in results:
        if not r.get("hit_top1"):
            print(f"  FALLO {r['file']} | ref: {r['family_ref']} | top1: {r.get('top1','')} "
                  f"({r.get('score', 0):.2f}) | rank: {r.get('rank', 0)} | ang: {r.get('angle', 0)}")
    if args.out:
        with open(args.out, "w", encoding="utf-8") as f:
            json.dump(summary, f, ensure_ascii=False, indent=1)


if __name__ == "__main__":
    sys.exit(main())
