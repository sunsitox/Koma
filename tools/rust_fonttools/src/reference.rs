//! Port experimental en Rust de tools/make_font_reference.py
//! Genera un conjunto de referencia equivalente (no identico pixel a pixel al de PIL)
//! en tools/font_reference_rust/ para medir el coste de renderizado.
//! Uso: reference [--count 30] [--seed 7] [--out tools/font_reference_rust]
use ab_glyph::{Font, FontVec, PxScale, ScaleFont};
use rust_fonttools::common::*;
use serde_json::json;
use std::path::PathBuf;
use std::time::Instant;

const PHRASES: [&str; 10] = [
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
];

struct Rng(u64);
impl Rng {
    fn next(&mut self) -> u64 {
        let mut x = self.0;
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        self.0 = x;
        x
    }
    fn f64(&mut self) -> f64 {
        (self.next() >> 11) as f64 / (1u64 << 53) as f64
    }
    fn range(&mut self, lo: f64, hi: f64) -> f64 {
        lo + (hi - lo) * self.f64()
    }
    fn below(&mut self, n: usize) -> usize {
        (self.next() % n as u64) as usize
    }
    fn pick<'a, T>(&mut self, v: &'a [T]) -> &'a T {
        &v[self.below(v.len())]
    }
    fn shuffle<T>(&mut self, v: &mut [T]) {
        for i in (1..v.len()).rev() {
            let j = self.below(i + 1);
            v.swap(i, j);
        }
    }
}

fn covers(e: &CatalogEntry, text: &str) -> bool {
    let ascii = hex(&e.ascii);
    let latin = hex(&e.latin1);
    let bit = |bytes: &[u8], b: u32| -> bool {
        let tb = (bytes.len() * 8) as u32;
        if b >= tb {
            return false;
        }
        let bi = bytes.len() - 1 - (b / 8) as usize;
        ((bytes[bi] >> (b % 8)) & 1) == 1
    };
    let mut seen = std::collections::HashSet::new();
    for ch in text.chars() {
        if ch.is_whitespace() || !seen.insert(ch) {
            continue;
        }
        let cp = ch as u32;
        if (0x20..=0x7E).contains(&cp) {
            if !bit(&ascii, cp - 0x20) {
                return false;
            }
        } else if (0xA0..=0x17F).contains(&cp) {
            if !bit(&latin, cp - 0xA0) {
                return false;
            }
        } else if cp >= 0x2E80 {
            return false;
        }
    }
    true
}

fn hex(s: &str) -> Vec<u8> {
    (0..s.len() / 2)
        .map(|i| u8::from_str_radix(&s[i * 2..i * 2 + 2], 16).unwrap_or(0))
        .collect()
}

/// Dibuja texto en un lienzo RGB; devuelve (ancho, alto, datos) ya recortado a la tinta.
fn render_text(path: &str, text: &str, size: f32, fg: [u8; 3], bg: [u8; 3], stroke_width: i32, stroke_fill: [u8; 3]) -> Option<(usize, usize, Vec<u8>, [i64; 4])> {
    let data = std::fs::read(path).ok()?;
    let font = FontVec::try_from_vec(data).ok()?;
    let scale = PxScale::from(size);
    let scaled = font.as_scaled(scale);
    let mut glyphs = Vec::new();
    let mut x = 0.0f32;
    let mut prev = None;
    let (mut min_x, mut min_y, mut max_x, mut max_y) = (f32::MAX, f32::MAX, f32::MIN, f32::MIN);
    for ch in text.chars() {
        let gid = font.glyph_id(ch);
        if let Some(p) = prev {
            x += scaled.kern(p, gid);
        }
        let g = gid.with_scale_and_position(scale, ab_glyph::point(x, 0.0));
        if let Some(og) = font.outline_glyph(g) {
            let b = og.px_bounds();
            if b.width() > 0.0 && b.height() > 0.0 {
                min_x = min_x.min(b.min.x);
                min_y = min_y.min(b.min.y);
                max_x = max_x.max(b.max.x);
                max_y = max_y.max(b.max.y);
            }
            glyphs.push(og);
        }
        x += scaled.h_advance(gid);
        prev = Some(gid);
    }
    if glyphs.is_empty() || max_x <= min_x || max_y <= min_y {
        return None;
    }
    let pad = 28.0f32;
    let tw = (max_x - min_x).round() as i64;
    let th = (max_y - min_y).round() as i64;
    if tw <= 10 || th <= 8 {
        return None;
    }
    let w = (tw as f32 + 2.0 * pad) as usize;
    let h = (th as f32 + 2.0 * pad) as usize;
    let mut canvas = vec![bg; w * h];
    let off_x = pad - min_x;
    let off_y = pad - min_y;
    // contorno aproximado: dibujar el glifo en un anillo de offsets
    let mut draw_glyph = |canvas: &mut Vec<[u8; 3]>| {
        for og in &glyphs {
            let b = og.px_bounds();
            og.draw(|gx, gy, cov| {
                let px = (b.min.x + off_x + gx as f32).round() as i64;
                let py = (b.min.y + off_y + gy as f32).round() as i64;
                if px >= 0 && py >= 0 && (px as usize) < w && (py as usize) < h {
                    let i = py as usize * w + px as usize;
                    let a = cov.clamp(0.0, 1.0);
                    for c in 0..3 {
                        canvas[i][c] = (canvas[i][c] as f32 * (1.0 - a) + fg[c] as f32 * a).round() as u8;
                    }
                }
            });
        }
    };
    if stroke_width > 0 {
        for dy in -stroke_width..=stroke_width {
            for dx in -stroke_width..=stroke_width {
                if dx == 0 && dy == 0 {
                    continue;
                }
                if dx * dx + dy * dy > stroke_width * stroke_width + 1 {
                    continue;
                }
                for og in &glyphs {
                    let b = og.px_bounds();
                    og.draw(|gx, gy, cov| {
                        let px = (b.min.x + off_x + gx as f32).round() as i64 + dx as i64;
                        let py = (b.min.y + off_y + gy as f32).round() as i64 + dy as i64;
                        if px >= 0 && py >= 0 && (px as usize) < w && (py as usize) < h {
                            let i = py as usize * w + px as usize;
                            let a = cov.clamp(0.0, 1.0);
                            for c in 0..3 {
                                canvas[i][c] = (canvas[i][c] as f32 * (1.0 - a) + stroke_fill[c] as f32 * a).round() as u8;
                            }
                        }
                    });
                }
            }
        }
    }
    draw_glyph(&mut canvas);
    Some((w, h, canvas.iter().flatten().copied().collect(), [0, 0, w as i64, h as i64]))
}

/// Rotacion bilineal con lienzo expandido y relleno del color de fondo.
fn rotate_rgb(w: usize, h: usize, data: &[u8], bg: [u8; 3], angle_deg: f64) -> (usize, usize, Vec<u8>) {
    let th = angle_deg.to_radians();
    let (c, s) = (th.cos().abs(), th.sin().abs());
    let ow = (w as f64 * c + h as f64 * s).ceil() as usize;
    let oh = (w as f64 * s + h as f64 * c).ceil() as usize;
    let (ca, sa) = (th.cos(), th.sin());
    let (cx, cy) = (w as f64 / 2.0, h as f64 / 2.0);
    let (ocx, ocy) = (ow as f64 / 2.0, oh as f64 / 2.0);
    let mut out = vec![0u8; ow * oh * 3];
    for oy in 0..oh {
        for ox in 0..ow {
            let dx = ox as f64 + 0.5 - ocx;
            let dy = oy as f64 + 0.5 - ocy;
            let rx = dx * ca + dy * sa + cx - 0.5;
            let ry = -dx * sa + dy * ca + cy - 0.5;
            let i = (oy * ow + ox) * 3;
            if rx < 0.0 || ry < 0.0 || rx > (w - 1) as f64 || ry > (h - 1) as f64 {
                out[i..i + 3].copy_from_slice(&bg);
                continue;
            }
            let x0 = rx.floor() as usize;
            let y0 = ry.floor() as usize;
            let fx = rx - x0 as f64;
            let fy = ry - y0 as f64;
            let x1 = (x0 + 1).min(w - 1);
            let y1 = (y0 + 1).min(h - 1);
            for ch in 0..3 {
                let v = |xx: usize, yy: usize| data[(yy * w + xx) * 3 + ch] as f64;
                let v00 = v(x0, y0);
                let v10 = v(x1, y0);
                let v01 = v(x0, y1);
                let v11 = v(x1, y1);
                let val = (v00 * (1.0 - fx) + v10 * fx) * (1.0 - fy) + (v01 * (1.0 - fx) + v11 * fx) * fy;
                out[i + ch] = val.round().clamp(0.0, 255.0) as u8;
            }
        }
    }
    (ow, oh, out)
}

fn blur_rgb(w: usize, h: usize, data: &[u8], radius: f64) -> Vec<u8> {
    if radius <= 0.0 {
        return data.to_vec();
    }
    let r = (radius * 2.0).ceil() as i32;
    let mut k = Vec::new();
    let mut ksum = 0.0;
    for i in -r..=r {
        let x = i as f64 / (radius * 2.0);
        let v = (-0.5 * x * x).exp();
        k.push(v);
        ksum += v;
    }
    let k: Vec<f64> = k.iter().map(|v| v / ksum).collect();
    let mut tmp = vec![0f64; w * h * 3];
    for y in 0..h {
        for x in 0..w {
            for ch in 0..3 {
                let mut acc = 0.0;
                for (j, kv) in k.iter().enumerate() {
                    let xx = (x as i32 + j as i32 - r).clamp(0, w as i32 - 1) as usize;
                    acc += kv * data[(y * w + xx) * 3 + ch] as f64;
                }
                tmp[(y * w + x) * 3 + ch] = acc;
            }
        }
    }
    let mut out = vec![0u8; w * h * 3];
    for y in 0..h {
        for x in 0..w {
            for ch in 0..3 {
                let mut acc = 0.0;
                for (j, kv) in k.iter().enumerate() {
                    let yy = (y as i32 + j as i32 - r).clamp(0, h as i32 - 1) as usize;
                    acc += kv * tmp[(yy * w + x) * 3 + ch];
                }
                out[(y * w + x) * 3 + ch] = acc.round().clamp(0.0, 255.0) as u8;
            }
        }
    }
    out
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let mut count = 30usize;
    let mut seed = 7u64;
    let mut out_dir: Option<PathBuf> = None;
    let mut i = 1;
    while i < args.len() {
        match args[i].as_str() {
            "--count" => {
                count = args[i + 1].parse().unwrap();
                i += 1;
            }
            "--seed" => {
                seed = args[i + 1].parse().unwrap();
                i += 1;
            }
            "--out" => {
                out_dir = Some(PathBuf::from(&args[i + 1]));
                i += 1;
            }
            _ => {}
        }
        i += 1;
    }
    let t0 = Instant::now();
    let root = root_dir();
    let out_dir = out_dir.unwrap_or_else(|| root.join("tools").join("font_reference_rust"));
    let img_dir = out_dir.join("images");
    std::fs::create_dir_all(&img_dir).unwrap();
    let index = load_catalog_index(&root);
    let fonts = &index.fonts;
    let mut rng = Rng(seed.wrapping_mul(0x9E3779B97F4A7C15) | 1);
    let mut order: Vec<usize> = (0..fonts.len()).collect();
    rng.shuffle(&mut order);
    let mut labels = Vec::new();
    for idx in order {
        if labels.len() >= count {
            break;
        }
        let e = &fonts[idx];
        let text = PHRASES[labels.len() % PHRASES.len()];
        if !covers(e, text) {
            continue;
        }
        let path = if std::path::Path::new(&e.path).is_absolute() {
            PathBuf::from(&e.path)
        } else {
            root.join(&e.path)
        };
        let variant = labels.len();
        let size = *rng.pick(&[44.0f32, 48.0, 52.0, 56.0, 60.0, 64.0]) as f32;
        let dark_bg = variant >= 20;
        let (bg, fg, stroke_fill, stroke_width) = if dark_bg {
            (
                *rng.pick(&[[22u8, 24, 32], [40, 18, 18], [15, 35, 30], [30, 24, 48]]),
                *rng.pick(&[[252u8, 248, 230], [255, 230, 90], [245, 245, 255]]),
                [8u8, 8, 8],
                2i32,
            )
        } else {
            (
                *rng.pick(&[[250u8, 250, 248], [245, 238, 220], [232, 240, 250], [255, 255, 255]]),
                *rng.pick(&[[10u8, 10, 10], [20, 16, 24], [30, 10, 10]]),
                [250u8, 250, 250],
                if variant % 4 == 0 { 1 } else { 0 },
            )
        };
        let path_str = path.to_string_lossy().to_string();
        let Some((mut w, mut h, mut data, _)) = render_text(&path_str, text, size, fg, bg, stroke_width, stroke_fill) else {
            continue;
        };
        let angle = rng.range(-4.0, 4.0);
        if angle.abs() > 0.6 {
            let (nw, nh, nd) = rotate_rgb(w, h, &data, bg, angle);
            w = nw;
            h = nh;
            data = nd;
        }
        if variant % 5 == 0 {
            data = blur_rgb(w, h, &data, 0.6);
        }
        if variant % 3 == 0 {
            // ruido gaussiano aproximado (suma de 4 uniformes), sigma 6
            for px in data.chunks_exact_mut(3) {
                let g = (rng.f64() + rng.f64() + rng.f64() + rng.f64() - 2.0) * (6.0 * 4.0f64).sqrt() / 2.0f64.sqrt();
                for c in 0..3 {
                    px[c] = (px[c] as f64 + g).round().clamp(0.0, 255.0) as u8;
                }
            }
        }
        // Caja = pixeles que difieren del fondo mas de 35.
        let mut rows = vec![0usize; h];
        let mut cols = vec![0usize; w];
        for yy in 0..h {
            for xx in 0..w {
                let i = (yy * w + xx) * 3;
                let diff = (0..3).map(|c| (data[i + c] as i32 - bg[c] as i32).abs()).max().unwrap_or(0);
                if diff > 35 {
                    rows[yy] += 1;
                    cols[xx] += 1;
                }
            }
        }
        let ys: Vec<usize> = (0..h).filter(|&y| rows[y] >= 2).collect();
        let xs: Vec<usize> = (0..w).filter(|&x| cols[x] >= 2).collect();
        if ys.is_empty() || xs.is_empty() {
            continue;
        }
        let (x0, x1) = (xs[0], *xs.last().unwrap() + 1);
        let (y0, y1) = (ys[0], *ys.last().unwrap() + 1);
        if (x1 - x0) * (y1 - y0) < 400 {
            continue;
        }
        let boxv = [x0 as i64, y0 as i64, (x1 - x0) as i64, (y1 - y0) as i64];
        let ext = if variant % 2 == 0 { "jpg" } else { "png" };
        let name = format!("ref_{:03}.{}", labels.len(), ext);
        let target = img_dir.join(&name);
        let img = image::RgbImage::from_raw(w as u32, h as u32, data).unwrap();
        if ext == "jpg" {
            let q = *rng.pick(&[78u8, 85, 92]);
            let file = std::fs::File::create(&target).unwrap();
            let mut enc = image::codecs::jpeg::JpegEncoder::new_with_quality(std::io::BufWriter::new(file), q);
            enc.encode_image(&img).unwrap();
        } else {
            img.save(&target).unwrap();
        }
        labels.push(json!({
            "file": format!("images/{name}"),
            "family": e.family,
            "style": e.style,
            "font_path": e.path,
            "source": e.source,
            "text": text,
            "box": boxv,
            "dark_bg": dark_bg,
            "size": [w, h],
        }));
    }
    let payload = json!({"seed": seed, "count": labels.len(), "items": labels});
    std::fs::write(out_dir.join("labels.json"), serde_json::to_string_pretty(&payload).unwrap()).unwrap();
    println!(
        "Referencia Rust: {} imagenes etiquetadas en {} ({:.1}s)",
        labels.len(),
        out_dir.display(),
        t0.elapsed().as_secs_f64()
    );
}
