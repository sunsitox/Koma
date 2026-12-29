#!/usr/bin/env python3
"""Ejecuta Koma --ocr sobre todas las imagenes de una carpeta (recursivo).

Guarda la salida completa de cada imagen y, cuando hay texto esperado en los
corpus de `tests/`, calcula el acierto con la misma regla que `--ocr-score`.
Las imagenes sin referencia se listan igual: sirven para revisar seleccion y
lectura, y para detectar regiones vacias o textos absurdos.

Uso:
    python tools/score_ocr_all.py
    python tools/score_ocr_all.py --koma build/Koma.exe --out docs/bench-ocr-a.txt
"""
import argparse
import concurrent.futures
import os
import re
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LINE_RE = re.compile(
    r"^\d+\.\s+\[x=(-?\d+) y=(-?\d+) (\d+)x(\d+)\]\s+([VH])\s+(.*?)\s+\[confianza\s+(\d+)%\]$"
)
IMAGE_EXT = (".png", ".jpg", ".jpeg", ".webp")


def normalize(text: str) -> str:
    text = " ".join(text.split())
    for a, b in (("\u2019", "'"), ("\u2018", "'"), ("\u201c", '"'), ("\u201d", '"')):
        text = text.replace(a, b)
    return text


def useful(text: str) -> str:
    return "".join(ch for ch in normalize(text).lower() if ch.isalnum())


def load_expected():
    """Devuelve {ruta_absoluta: [textos esperados]} de todos los casos.txt."""
    expected = {}
    for folder in ("tests/ocr-corpus", "tests/ocr-corpus-dificiles"):
        casos = os.path.join(ROOT, folder, "casos.txt")
        if not os.path.isfile(casos):
            continue
        with open(casos, "r", encoding="utf-8") as handle:
            for raw in handle:
                line = raw.strip()
                if not line or line.startswith("#"):
                    continue
                sep = line.find("|")
                if sep <= 0:
                    continue
                image = line[:sep].strip()
                text = line[sep + 1 :].strip()
                if not image or not text:
                    continue
                path = os.path.normcase(
                    os.path.normpath(os.path.join(os.path.dirname(casos), image))
                )
                expected.setdefault(path, []).append(text)
    return expected


def run_one(koma: str, path: str, lang: str):
    env = dict(os.environ)
    env["QT_QPA_PLATFORM"] = "offscreen"
    started = time.perf_counter()
    try:
        proc = subprocess.run(
            [koma, "--ocr", path, "--lang", lang],
            cwd=ROOT,
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=240,
        )
        elapsed = time.perf_counter() - started
        stdout = proc.stdout
        stderr = proc.stderr
        code = proc.returncode
    except subprocess.TimeoutExpired:
        elapsed = time.perf_counter() - started
        stdout, stderr, code = "", "TIEMPO AGOTADO (240 s)", -1
    regions = []
    other = []
    for raw in stdout.splitlines():
        line = raw.strip()
        match = LINE_RE.match(line)
        if match:
            regions.append(
                {
                    "x": int(match.group(1)),
                    "y": int(match.group(2)),
                    "w": int(match.group(3)),
                    "h": int(match.group(4)),
                    "dir": match.group(5),
                    "text": match.group(6).strip(),
                    "conf": int(match.group(7)),
                }
            )
        elif line:
            other.append(line)
    return {
        "path": path,
        "elapsed": elapsed,
        "code": code,
        "regions": regions,
        "other": other,
        "stderr": stderr.strip(),
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--koma", default=os.path.join("build", "Koma.exe"))
    parser.add_argument("--root", default="a")
    parser.add_argument("--lang", default="auto")
    parser.add_argument("--out", default=os.path.join("docs", "bench-ocr-a.txt"))
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--filter", default="", help="subcadena de ruta a incluir")
    args = parser.parse_args()

    koma = args.koma
    if not os.path.isabs(koma):
        koma = os.path.join(ROOT, koma)
    if not os.path.isfile(koma):
        print(f"ERROR: no existe {koma}", file=sys.stderr)
        return 2

    root = os.path.join(ROOT, args.root)
    images = []
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames.sort()
        for name in sorted(filenames):
            if name.lower().endswith(IMAGE_EXT):
                path = os.path.join(dirpath, name)
                rel = os.path.relpath(path, ROOT).replace("\\", "/")
                if args.filter and args.filter not in rel:
                    continue
                images.append(path)
    images.sort(key=lambda p: os.path.relpath(p, ROOT).replace("\\", "/").lower())

    expected = load_expected()
    results = [None] * len(images)
    # Las imagenes grandes primero: asi no quedan dos de 52 MP al final
    # compitiendo por memoria RAM con el resto.
    order = sorted(
        range(len(images)), key=lambda index: os.path.getsize(images[index]), reverse=True
    )
    done = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        futures = {
            pool.submit(run_one, koma, images[index], args.lang): index for index in order
        }
        for future in concurrent.futures.as_completed(futures):
            index = futures[future]
            results[index] = future.result()
            done += 1
            rel = os.path.relpath(images[index], ROOT).replace("\\", "/")
            result = results[index]
            print(
                f"[{done}/{len(images)}] {rel}  {result['elapsed']:.1f}s"
                f"  regiones={len(result['regions'])}"
                f"  codigo={result['code']}",
                flush=True,
            )

    lines = []
    total_ref_images = 0
    total_expected = 0
    total_hits = 0
    no_ref = 0
    empty_ref = 0
    slowest = []
    for path, result in zip(images, results):
        rel = os.path.relpath(path, ROOT).replace("\\", "/")
        key = os.path.normcase(os.path.normpath(path))
        wanted = expected.get(key)
        regions = result["regions"]
        lines.append(
            f"=== {rel}  tiempo={result['elapsed']:.2f}s  regiones={len(regions)}"
            f"  codigo={result['code']}"
        )
        if wanted:
            total_ref_images += 1
            haystack = "\n".join(useful(region["text"]) for region in regions)
            hits = 0
            missing = []
            for text in wanted:
                total_expected += 1
                if text == "@sin-texto":
                    ok = all(region["conf"] < 70 for region in regions)
                    if ok:
                        hits += 1
                    else:
                        missing.append("@sin-texto (se esperaba sin texto fiable)")
                elif useful(text) and useful(text) in haystack:
                    hits += 1
                else:
                    missing.append(text)
            total_hits += hits
            if not regions:
                empty_ref += 1
            lines.append(f"    esperado: {hits}/{len(wanted)}")
            for text in missing:
                lines.append(f"    FALTA: {text}")
        else:
            no_ref += 1
        for index, region in enumerate(regions, 1):
            lines.append(
                f"    {index}. [{region['x']},{region['y']} {region['w']}x{region['h']}]"
                f" {region['dir']} {region['text']} [{region['conf']}%]"
            )
        for text in result["other"]:
            if not text.startswith(("TOTAL:", "Aviso:")):
                lines.append(f"    {text}")
        if result["stderr"]:
            for text in result["stderr"].splitlines():
                lines.append(f"    STDERR: {text}")
        slowest.append((result["elapsed"], rel))
        if result["code"] != 0:
            print(f"AVISO: {rel} termino con codigo {result['code']}")

    pct = (total_hits * 100.0 / total_expected) if total_expected else 0.0
    slowest.sort(reverse=True)
    summary = [
        f"IMAGENES: {len(images)} (con referencia: {total_ref_images}, sin referencia: {no_ref})",
        f"REFERENCIA: {total_hits}/{total_expected} textos ({pct:.1f} %) con idioma {args.lang}",
        f"IMAGENES CON REFERENCIA Y 0 REGIONES: {empty_ref}",
        f"MAS LENTAS: " + ", ".join(f"{rel} {sec:.1f}s" for sec, rel in slowest[:5]),
    ]
    report = os.path.join(ROOT, args.out)
    os.makedirs(os.path.dirname(report), exist_ok=True)
    with open(report, "w", encoding="utf-8", newline="\n") as handle:
        handle.write("\n".join(lines + [""] + summary) + "\n")
    for text in summary:
        print(text)
    print(f"Informe: {os.path.relpath(report, ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
