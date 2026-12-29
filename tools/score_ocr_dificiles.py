#!/usr/bin/env python3
"""Mide el OCR sobre el conjunto nuevo de imágenes difíciles.

Lee tests/ocr-corpus-dificiles/casos.txt, ejecuta Koma --ocr por imagen y
muestra el acierto por imagen y global. Una línea `@sin-texto` vale cuando la
imagen no devuelve texto reconocido.

Uso:
    python tools/score_ocr_dificiles.py
    python tools/score_ocr_dificiles.py --koma build/Koma.exe
"""
import argparse
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CASES_DEFAULT = os.path.join(ROOT, "tests", "ocr-corpus-dificiles", "casos.txt")
LINE_RE = re.compile(
    r"^\d+\.\s+\[[^\]]*\]\s+[VH]\s+(.*?)\s+\[confianza\s+(\d+)%\]"
)


def normalize(text: str) -> str:
    text = " ".join(text.split())
    for a, b in (("\u2019", "'"), ("\u2018", "'"), ("\u201c", '"'), ("\u201d", '"')):
        text = text.replace(a, b)
    return text


def useful(text: str) -> str:
    """Letras y cifras: los signos y espacios no cuentan para el texto útil."""
    return "".join(ch for ch in normalize(text).lower() if ch.isalnum())


def load_cases(path: str):
    images = []
    expected = {}
    with open(path, "r", encoding="utf-8") as handle:
        for raw in handle:
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            sep = line.find("|")
            if sep < 0:
                sep = line.find("\t")
            if sep <= 0:
                continue
            image = line[:sep].strip()
            text = line[sep + 1 :].strip()
            if not image or not text:
                continue
            if image not in expected:
                images.append(image)
                expected[image] = []
            expected[image].append(text)
    return images, expected


def ocr_regions(koma: str, image_path: str, lang: str):
    env = dict(os.environ)
    env["QT_QPA_PLATFORM"] = "offscreen"
    proc = subprocess.run(
        [koma, "--ocr", image_path, "--lang", lang],
        cwd=ROOT,
        env=env,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    regions = []
    for raw in proc.stdout.splitlines():
        match = LINE_RE.match(raw.strip())
        if match:
            regions.append((match.group(1).strip(), int(match.group(2))))
    return regions


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--koma", default=os.path.join("build", "Koma.exe"))
    parser.add_argument("--cases", default=CASES_DEFAULT)
    parser.add_argument("--lang", default="auto")
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args()

    koma = args.koma
    if not os.path.isabs(koma):
        koma = os.path.join(ROOT, koma)
    if not os.path.exists(koma):
        print(f"ERROR: no existe {koma}", file=sys.stderr)
        return 2
    cases_dir = os.path.dirname(os.path.abspath(args.cases))
    images, expected = load_cases(args.cases)
    total = 0
    found = 0
    details = []
    missing_images = 0
    for image in images:
        wanted = expected[image]
        image_path = os.path.normpath(os.path.join(cases_dir, image))
        if not os.path.isfile(image_path):
            print(f"ERROR: falta la imagen {image} ({image_path})", file=sys.stderr)
            missing_images += 1
            total += len(wanted)
            continue
        regions = ocr_regions(koma, image_path, args.lang)
        haystack = "\n".join(useful(r[0]) for r in regions)
        hits = 0
        missing = []
        if "@sin-texto" in wanted:
            total += 1
            # Texto utilizable solo si llega con confianza >= 70 %; una lectura
            # dudosa no cuenta como texto encontrado.
            ok = all(conf < 70 for _, conf in regions)
            if ok:
                hits += 1
            else:
                missing.append("@sin-texto (se esperaba sin texto fiable)")
        for text in wanted:
            if text == "@sin-texto":
                continue
            total += 1
            norm = useful(text)
            if norm and norm in haystack:
                hits += 1
            else:
                missing.append(text)
        found += hits
        details.append(
            {
                "image": image,
                "hits": hits,
                "total": len(wanted),
                "regions": len(regions),
                "missing": missing,
            }
        )
        print(f"{os.path.basename(image)}: {hits}/{len(wanted)} ({len(regions)} regiones)")
        for text in missing:
            print(f"  FALTA: {text}")
    pct = (found * 100.0 / total) if total else 0.0
    print(f"TOTAL DIFICILES: {found}/{total} textos ({pct:.1f} %) con idioma {args.lang}")
    if args.json:
        import json

        print(json.dumps({"found": found, "total": total, "pct": pct, "details": details},
                         ensure_ascii=False, indent=2))
    if missing_images:
        print(f"ERROR: {missing_images} imagen(es) del corpus no existen", file=sys.stderr)
        return 2
    return 0 if pct >= 60.0 else 1


if __name__ == "__main__":
    sys.exit(main())
