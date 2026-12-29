#!/usr/bin/env python3
"""Descarga fuentes CJK (japones, coreano, chino simplificado) de Fontsource.

Complementa el catalogo para las imagenes de a/ja, a/ko y a/zh. Usa la API
publica de Fontsource y el CDN jsDelivr con el subconjunto de cada idioma.
El registro queda en tools/font_catalog/download_cjk_log.json.

Uso: python tools/fetch_fontsource_cjk.py [--max-families 28]
"""
from __future__ import annotations

import argparse
import concurrent.futures as cf
import json
import os
import re
import sys
import time
import urllib.parse
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(ROOT, "tools", "font_catalog", "fontsource_cjk")
LOG_PATH = os.path.join(ROOT, "tools", "font_catalog", "download_cjk_log.json")
UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) Koma-FontDetect/1.0"
SUBSETS = ("japanese", "korean", "chinese-simplified")


def norm(s: str) -> str:
    return re.sub(r"[^a-z0-9]", "", (s or "").lower())


def get_json(url: str):
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=60) as r:
        return json.loads(r.read().decode("utf-8"))


def download(url: str, target: str) -> tuple[bool, str]:
    if os.path.exists(target) and os.path.getsize(target) > 100_000:
        return True, "cache"
    try:
        req = urllib.request.Request(url, headers={"User-Agent": UA})
        with urllib.request.urlopen(req, timeout=120) as r:
            data = r.read()
        if len(data) < 100_000 or data[:4] not in (b"\x00\x01\x00\x00", b"OTTO", b"ttcf"):
            return False, "no-es-fuente"
        os.makedirs(os.path.dirname(target), exist_ok=True)
        tmp = target + ".part"
        with open(tmp, "wb") as f:
            f.write(data)
        os.replace(tmp, target)
        return True, "ok"
    except Exception as e:  # noqa: BLE001
        return False, f"{type(e).__name__}: {e}"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--max-families", type=int, default=28)
    ap.add_argument("--workers", type=int, default=6)
    args = ap.parse_args()
    os.makedirs(OUT_DIR, exist_ok=True)
    log = {"date": time.strftime("%Y-%m-%d %H:%M:%S"), "source": "Fontsource CJK", "status": "running",
           "families_requested": 0, "families_downloaded": 0, "files_downloaded": 0, "errors": []}
    try:
        catalog = get_json("https://api.fontsource.org/v1/fonts")
    except Exception as e:  # noqa: BLE001
        log["status"] = "bloqueado"
        log["errors"].append(f"API Fontsource: {type(e).__name__}: {e}")
        with open(LOG_PATH, "w", encoding="utf-8") as f:
            json.dump(log, f, indent=1, ensure_ascii=False)
        print("BLOQUEO:", log["errors"][-1])
        return 1

    prio = {"handwriting": 0, "display": 1, "serif": 2, "sans-serif": 3}
    cands = []
    for item in catalog:
        if not isinstance(item, dict):
            continue
        fid = item.get("id") or ""
        family = item.get("family") or ""
        subsets = item.get("subsets") or []
        hit = [s for s in SUBSETS if s in subsets]
        if not fid or not family or not hit:
            continue
        cat = item.get("category") or "other"
        cands.append((prio.get(cat, 9), family.lower(), hit[0], item))
    cands.sort(key=lambda x: (x[0], x[1]))
    selected = cands[: args.max_families]
    log["families_requested"] = len(selected)
    log["catalog_cjk_available"] = len(cands)

    jobs = []
    for _p, _n, subset, item in selected:
        fid = item["id"]
        family = item["family"]
        weights = [w for w in (item.get("weights") or []) if isinstance(w, int)]
        styles = item.get("styles") or ["normal"]
        style = "normal" if "normal" in styles else styles[0]
        chosen = [400] if 400 in weights else [weights[0] if weights else 400]
        if 700 in weights and subset in ("japanese", "korean", "chinese-simplified"):
            pass  # solo 400 para no duplicar peso en disco
        for w in chosen:
            url = (
                "https://cdn.jsdelivr.net/fontsource/fonts/"
                + urllib.parse.quote(fid)
                + f"@latest/{subset}-{w}-{style}.ttf"
            )
            name = f"{norm(family)}-{subset}-{w}.ttf"
            jobs.append((family, url, os.path.join(OUT_DIR, name)))

    families_done: set[str] = set()
    with cf.ThreadPoolExecutor(max_workers=args.workers) as ex:
        futs = {ex.submit(download, url, path): (family, url) for family, url, path in jobs}
        for fut in cf.as_completed(futs):
            family, url = futs[fut]
            ok, msg = fut.result()
            if ok:
                log["files_downloaded"] += 1
                families_done.add(family)
            elif len(log["errors"]) < 40:
                log["errors"].append({"family": family, "url": url, "error": msg})
    log["families_downloaded"] = len(families_done)
    log["status"] = "ok" if families_done else "sin-descargas"
    with open(LOG_PATH, "w", encoding="utf-8") as f:
        json.dump(log, f, indent=1, ensure_ascii=False)
    print(f"CJK: {len(families_done)} familias / {len(selected)} pedidas, {log['files_downloaded']} archivos, errores {len(log['errors'])}")
    if log["errors"]:
        print("  ejemplo error:", log["errors"][0])
    return 0


if __name__ == "__main__":
    sys.exit(main())
