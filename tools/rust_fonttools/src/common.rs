//! Utilidades compartidas por las tres herramientas en Rust.
use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

pub fn root_dir() -> PathBuf {
    // tools/rust_fonttools/src -> raiz del repo
    let exe = std::env::current_exe().unwrap_or_default();
    // Si se ejecuta desde target/release, subir hasta encontrar tools/font_catalog.
    let mut dir = exe.parent().map(|p| p.to_path_buf());
    while let Some(d) = dir {
        if d.join("tools").join("font_catalog").is_dir() {
            return d;
        }
        dir = d.parent().map(|p| p.to_path_buf());
    }
    std::env::current_dir().unwrap_or_default()
}

pub fn norm(s: &str) -> String {
    s.chars()
        .filter(|c| c.is_alphanumeric())
        .flat_map(|c| c.to_lowercase())
        .collect()
}

/// Fecha local "YYYY-MM-DD HH:MM:SS" aproximada (hora local de Windows via `cmd /c echo`).
pub fn now_string() -> String {
    if let Ok(out) = std::process::Command::new("cmd")
        .args(["/c", "echo", "%DATE% %TIME%"])
        .output()
    {
        let s = String::from_utf8_lossy(&out.stdout).trim().to_string();
        if !s.is_empty() && !s.contains('%') {
            return s;
        }
    }
    let secs = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    format!("ts={secs}")
}

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct CatalogEntry {
    pub path: String,
    pub family: String,
    pub style: String,
    pub weight: u32,
    pub width: u32,
    pub panose_serif: u32,
    pub sha1: String,
    pub ascii: String,
    pub latin1: String,
    pub cjk: bool,
    #[serde(default)]
    pub source: String,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct CatalogIndex {
    pub generated: String,
    pub total_files_seen: usize,
    pub total: usize,
    pub by_source: serde_json::Map<String, serde_json::Value>,
    pub fonts: Vec<CatalogEntry>,
}

pub fn load_catalog_index(root: &Path) -> CatalogIndex {
    let p = root.join("tools").join("font_catalog").join("catalog_index.json");
    let text = std::fs::read_to_string(&p).expect("no se pudo leer catalog_index.json");
    serde_json::from_str(&text).expect("catalog_index.json invalido")
}

/// Recorre un directorio de forma recursiva y devuelve ficheros con extension ttf/otf.
pub fn walk_fonts(dir: &Path, out: &mut Vec<PathBuf>) {
    let Ok(rd) = std::fs::read_dir(dir) else {
        return;
    };
    for entry in rd.flatten() {
        let p = entry.path();
        if p.is_dir() {
            walk_fonts(&p, out);
        } else if let Some(ext) = p.extension().and_then(|e| e.to_str()) {
            let ext = ext.to_ascii_lowercase();
            if ext == "ttf" || ext == "otf" {
                out.push(p);
            }
        }
    }
}

pub fn path_matches_root(path: &Path, root: &Path) -> bool {
    let p = path.to_string_lossy().replace('\\', "/");
    let r = root.to_string_lossy().replace('\\', "/");
    p.to_lowercase().starts_with(&r.to_lowercase())
}

/// Ruta relativa a la raiz con separador "/" (solo si esta dentro de la raiz).
pub fn relative_to_root(path: &Path, root: &Path) -> String {
    if path_matches_root(path, root) {
        if let Ok(rel) = path.strip_prefix(root) {
            return rel.to_string_lossy().replace('\\', "/");
        }
    }
    path.to_string_lossy().replace('\\', "/")
}
