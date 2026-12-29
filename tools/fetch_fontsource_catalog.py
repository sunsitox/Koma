#!/usr/bin/env python3
"""Descarga un catalogo amplio de fuentes Latinas desde Fontsource.

Fuente: API publica https://api.fontsource.org/v1/fonts y CDN jsDelivr
(https://cdn.jsdelivr.net/fontsource/fonts/<id>@latest/latin-<peso>-<estilo>.ttf).
Solo se descargan fuentes que no esten ya en el catalogo local (sistema,
assets, online-fonts o letras edicion manga-comics). El resultado se guarda en
tools/font_catalog/fontsource/ y el registro en download_log.json.

Uso:
    python tools/fetch_fontsource_catalog.py [--max-families 100]
"""
from __future__ import annotations

import argparse
import concurrent.futures as cf
import glob
import json
import os
import re
import sys
import time
import urllib.parse
import urllib.request

from PIL import ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(ROOT, "tools", "font_catalog", "fontsource")
LOG_PATH = os.path.join(ROOT, "tools", "font_catalog", "download_log.json")
UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) Koma-FontDetect/1.0"


def norm(s: str) -> str:
    return re.sub(r"[^a-z0-9]", "", (s or "").lower())


def local_families() -> set[str]:
    dirs = [
        os.path.join(ROOT, "assets", "fonts"),
        os.path.join(ROOT, "letras edicion manga-comics"),
        os.path.join(os.environ.get("APPDATA", ""), "Koma", "Koma", "online-fonts"),
        "C:/Windows/Fonts",
    ]
    fams: set[str] = set()
    for d in dirs:
        if not os.path.isdir(d):
            continue
        for ext in ("ttf", "otf", "TTF", "OTF"):
            for p in glob.glob(os.path.join(d, "**", "*." + ext), recursive=True):
                try:
                    fam, _style = ImageFont.truetype(p, 16).getname()
                    if fam:
                        fams.add(norm(fam))
                except Exception:
                    pass
    return fams


def get_json(url: str):
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=40) as r:
        return json.loads(r.read().decode("utf-8"))


def download(url: str, target: str) -> tuple[bool, str]:
    if os.path.exists(target) and os.path.getsize(target) > 4096:
        return True, "cache"
    try:
        req = urllib.request.Request(url, headers={"User-Agent": UA})
        with urllib.request.urlopen(req, timeout=40) as r:
            data = r.read()
        if len(data) < 4096 or not (data[:4] in (b"\x00\x01\x00\x00", b"OTTO", b"ttcf")):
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
    ap.add_argument("--max-families", type=int, default=110)
    ap.add_argument("--workers", type=int, default=8)
    args = ap.parse_args()

    os.makedirs(OUT_DIR, exist_ok=True)
    log = {
        "date": time.strftime("%Y-%m-%d %H:%M:%S"),
        "source": "Fontsource (api.fontsource.org + cdn.jsdelivr.net)",
        "license": "cada fuente conserva su licencia (OFL/Apache/UFL); ver API",
        "status": "running",
        "families_requested": 0,
        "families_downloaded": 0,
        "files_downloaded": 0,
        "errors": [],
        "missing": [],
    }

    try:
        catalog = get_json("https://api.fontsource.org/v1/fonts")
    except Exception as e:  # noqa: BLE001
        log["status"] = "bloqueado"
        log["errors"].append(f"API Fontsource: {type(e).__name__}: {e}")
        with open(LOG_PATH, "w", encoding="utf-8") as f:
            json.dump(log, f, indent=1, ensure_ascii=False)
        print("BLOQUEO:", log["errors"][-1])
        return 1

    have = local_families()
    prio = {"handwriting": 0, "display": 1, "serif": 2, "sans-serif": 3, "monospace": 4}
    cands = []
    for item in catalog:
        if not isinstance(item, dict):
            continue
        fid = item.get("id") or ""
        family = item.get("family") or ""
        subsets = item.get("subsets") or []
        if "latin" not in subsets or not fid or not family:
            continue
        if norm(family) in have:
            continue
        cat = item.get("category") or "other"
        cands.append((prio.get(cat, 5), family.lower(), item))
    cands.sort(key=lambda x: (x[0], x[1]))

    selected = cands[: args.max_families]
    log["families_requested"] = len(selected)
    log["catalog_total_latin"] = len(cands) + len(have)
    log["already_local_families"] = len(have)

    jobs = []
    for _p, _n, item in selected:
        fid = item["id"]
        family = item["family"]
        weights = [w for w in (item.get("weights") or []) if isinstance(w, int)]
        styles = item.get("styles") or ["normal"]
        style = "normal" if "normal" in styles else styles[0]
        chosen = []
        for want in (400, 700):
            if want in weights:
                chosen.append(want)
        if not chosen:
            chosen = [weights[0] if weights else 400]
        for w in chosen:
            url = (
                "https://cdn.jsdelivr.net/fontsource/fonts/"
                + urllib.parse.quote(fid)
                + f"@latest/latin-{w}-{style}.ttf"
            )
            name = f"{norm(family)}-{w}-{style}.ttf"
            jobs.append((family, url, os.path.join(OUT_DIR, name)))

    done_families: dict[str, int] = {}
    with cf.ThreadPoolExecutor(max_workers=args.workers) as ex:
        futs = {
            ex.submit(download, url, path): (family, url, path)
            for family, url, path in jobs
        }
        for fut in cf.as_completed(futs):
            family, url, path = futs[fut]
            ok, msg = fut.result()
            if ok:
                log["files_downloaded"] += 1
                done_families[family] = done_families.get(family, 0) + 1
            else:
                if len(log["errors"]) < 40:
                    log["errors"].append({"family": family, "url": url, "error": msg})

    log["families_downloaded"] = len(done_families)
    log["missing"] = [
        item["family"] for _p, _n, item in selected if item["family"] not in done_families
    ]
    log["status"] = "ok" if done_families else "sin-descargas"
    log["files_on_disk"] = len(glob.glob(os.path.join(OUT_DIR, "*.ttf")))
    with open(LOG_PATH, "w", encoding="utf-8") as f:
        json.dump(log, f, indent=1, ensure_ascii=False)
    print(
        f"Fontsource: familias {log['families_downloaded']} descargadas / "
        f"{log['families_requested']} pedidas, {log['files_downloaded']} archivos nuevos, "
        f"{log['files_on_disk']} en disco, errores {len(log['errors'])}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
