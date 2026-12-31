//! Port en Rust de tools/build_font_catalog.py
//! Uso: catalog [salida.json]
use rust_fonttools::common::*;
use serde_json::json;
use sha1::{Digest, Sha1};
use std::collections::{HashMap, HashSet};
use std::path::{Path, PathBuf};
use std::time::Instant;
use ttf_parser::{name_id, Face, PlatformId};

fn name_string(face: &Face, target_id: u16) -> String {
    // Preferencia parecida a PIL/FreeType: Windows Unicode (3,1), luego Windows, luego Unicode, luego Mac.
    let mut best: Option<(u8, String)> = None;
    for name in face.names() {
        if name.name_id != target_id {
            continue;
        }
        let prio = match name.platform_id {
            PlatformId::Windows => {
                if name.language_id == 0x0409 {
                    0
                } else {
                    1
                }
            }
            PlatformId::Unicode => 2,
            PlatformId::Macintosh => 3,
            _ => 4,
        };
        if let Some(s) = name.to_string() {
            if best.as_ref().map(|(p, _)| prio < *p).unwrap_or(true) {
                best = Some((prio, s));
            }
        }
    }
    best.map(|(_, s)| s).unwrap_or_default()
}

fn cmap_codepoints(face: &Face) -> HashSet<u32> {
    let mut set = HashSet::new();
    for sub in face.tables().cmap.into_iter().flat_map(|t| t.subtables) {
        if !sub.is_unicode() {
            continue;
        }
        sub.codepoints(|cp| {
            if cp <= 0x10FFFF {
                set.insert(cp);
            }
        });
    }
    // Solo el "mejor" cmap de fontTools; para cobertura la union de subtablas Unicode es equivalente en la practica.
    // Si hay format 4 y 12, la 12 ya incluye los mismos BMP y mas; la union no anade nada raro.
    set
}

fn bitmask_bytes(cps: &HashSet<u32>, lo: u32, hi: u32) -> String {
    let bytes = ((hi - lo + 1) as usize + 7) / 8;
    let mut out = vec![0u8; bytes];
    for &cp in cps {
        if cp >= lo && cp <= hi {
            let bit = (cp - lo) as usize;
            // to_bytes(big): bit 0 es el bit menos significativo del ultimo byte.
            let byte_index = bytes - 1 - bit / 8;
            out[byte_index] |= 1 << (bit % 8);
        }
    }
    out.iter().map(|b| format!("{b:02x}")).collect()
}

fn inspect(path: &Path) -> Option<CatalogEntry> {
    let data = std::fs::read(path).ok()?;
    let face = Face::parse(&data, 0).ok()?;
    let mut family = name_string(&face, name_id::FAMILY).trim().to_string();
    let mut style = name_string(&face, name_id::SUBFAMILY).trim().to_string();
    if family.is_empty() {
        // Algunos OTF solo traen typographic family (16/17).
        family = name_string(&face, name_id::TYPOGRAPHIC_FAMILY).trim().to_string();
        if style.is_empty() {
            style = name_string(&face, name_id::TYPOGRAPHIC_SUBFAMILY).trim().to_string();
        }
    }
    if family.is_empty() {
        return None;
    }

    let mut weight = 400u32;
    let mut width = 5u32;
    let mut panose_serif = 0u32;
    let mut cps = cmap_codepoints(&face);
    if cps.is_empty() {
        cps = (0x20..0x7Fu32).collect();
    }
    let mut has_os2 = false;
    if let Some(raw) = face.tables().os2 {
        let _ = raw;
    }
    if let Some(os2_data) = face.table_data(ttf_parser::Tag::from_bytes(b"OS/2")) {
        let d = os2_data;
        if d.len() >= 6 {
            weight = u16::from_be_bytes([d[4], d[5]]) as u32;
            if weight == 0 {
                weight = 400;
            }
        }
        if d.len() >= 8 {
            width = u16::from_be_bytes([d[6], d[7]]) as u32;
            if width == 0 {
                width = 5;
            }
        }
        if d.len() >= 42 {
            panose_serif = d[32 + 1] as u32;
        }
        has_os2 = true;
    }
    let _ = has_os2;

    let sha1_hex = {
        let mut h = Sha1::new();
        h.update(&data);
        h.finalize().iter().map(|b| format!("{b:02x}")).collect::<String>()
    };

    Some(CatalogEntry {
        path: path.to_string_lossy().to_string(),
        family,
        style,
        weight,
        width,
        panose_serif,
        sha1: sha1_hex,
        ascii: bitmask_bytes(&cps, 0x20, 0x7E),
        latin1: bitmask_bytes(&cps, 0xA0, 0x17F),
        cjk: cps.iter().any(|&cp| cp >= 0x2E80),
        source: String::new(),
    })
}

fn main() {
    let t0 = Instant::now();
    let root = root_dir();
    let out_path = std::env::args()
        .nth(1)
        .map(PathBuf::from)
        .unwrap_or_else(|| root.join("tools").join("font_catalog").join("catalog_index.json"));

    let appdata = std::env::var("APPDATA").unwrap_or_default();
    let sources: Vec<(&str, PathBuf)> = vec![
        ("fontsource", root.join("tools").join("font_catalog").join("fontsource")),
        ("fontsource-cjk", root.join("tools").join("font_catalog").join("fontsource_cjk")),
        ("assets", root.join("assets").join("fonts")),
        (
            "online-fonts",
            PathBuf::from(&appdata).join("Koma").join("Koma").join("online-fonts"),
        ),
        ("manga-comics", root.join("letras edicion manga-comics")),
        ("windows", PathBuf::from("C:/Windows/Fonts")),
    ];

    let mut files: Vec<(&str, PathBuf)> = Vec::new();
    for (src, d) in &sources {
        if !d.is_dir() {
            continue;
        }
        let mut found = Vec::new();
        walk_fonts(d, &mut found);
        found.sort();
        for p in found {
            files.push((src, p));
        }
    }
    // Deduplicar rutas (Windows no distingue mayusculas).
    let mut seen_paths: HashSet<String> = HashSet::new();
    let mut uniq: Vec<(&str, PathBuf)> = Vec::new();
    for (src, p) in files {
        let key = std::fs::canonicalize(&p)
            .unwrap_or_else(|_| p.clone())
            .to_string_lossy()
            .to_lowercase();
        if seen_paths.insert(key) {
            uniq.push((src, p));
        }
    }

    // Inspeccionar en paralelo (hilos; ttf-parser no retiene estado global).
    let workers = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(4).min(8);
    let infos: Vec<Option<CatalogEntry>> = {
        let results = std::sync::Mutex::new(vec![None; uniq.len()]);
        let next = std::sync::atomic::AtomicUsize::new(0);
        let paths: Vec<PathBuf> = uniq.iter().map(|(_, p)| p.clone()).collect();
        std::thread::scope(|s| {
            for _ in 0..workers {
                let paths = &paths;
                let next = &next;
                let results = &results;
                s.spawn(move || loop {
                    let i = next.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
                    if i >= paths.len() {
                        break;
                    }
                    let info = inspect(&paths[i]);
                    results.lock().unwrap()[i] = info;
                });
            }
        });
        results.into_inner().unwrap()
    };

    let mut chosen: HashMap<String, CatalogEntry> = HashMap::new();
    let mut seen_sha1: HashSet<String> = HashSet::new();
    let mut counts: serde_json::Map<String, serde_json::Value> = serde_json::Map::new();
    for (src, _) in &sources {
        counts.insert((*src).to_string(), json!(0));
    }
    for ((src, _), info) in uniq.iter().zip(infos.into_iter()) {
        let Some(mut info) = info else { continue };
        let key = format!(
            "{}|{}",
            norm(&info.family),
            norm(if info.style.is_empty() { "regular" } else { &info.style })
        );
        if chosen.contains_key(&key) {
            continue;
        }
        if !info.sha1.is_empty() && seen_sha1.contains(&info.sha1) {
            continue;
        }
        let abs = std::fs::canonicalize(&info.path).unwrap_or_else(|_| PathBuf::from(&info.path));
        info.path = relative_to_root(&abs, &root);
        info.source = (*src).to_string();
        if !info.sha1.is_empty() {
            seen_sha1.insert(info.sha1.clone());
        }
        let c = counts.entry((*src).to_string()).or_insert_with(|| json!(0));
        *c = json!(c.as_u64().unwrap_or(0) + 1);
        chosen.insert(key, info);
    }

    let mut entries: Vec<CatalogEntry> = chosen.into_values().collect();
    entries.sort_by(|a, b| {
        (a.family.to_lowercase(), a.style.to_lowercase())
            .cmp(&(b.family.to_lowercase(), b.style.to_lowercase()))
    });
    let total = entries.len();
    let payload = json!({
        "generated": now_string(),
        "total_files_seen": uniq.len(),
        "total": total,
        "by_source": counts,
        "fonts": entries,
    });
    std::fs::write(&out_path, serde_json::to_string(&payload).unwrap()).expect("no se pudo escribir el catalogo");
    let el = t0.elapsed().as_secs_f64();
    println!(
        "Catalogo: {} fuentes unicas de {} archivos ({:.1}s)",
        total,
        uniq.len(),
        el
    );
    println!("Por origen: {:?}", payload["by_source"]);
}
