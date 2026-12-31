//! Port experimental en Rust del nucleo de tools/detect_fonts.py (--eval-reference).
//! No usa Koma ni API web; mide la fase de glifos y tipografia (pesos 0.65/0.20).
//! Uso: detect [--catalog full|system|online] [--workers N] [--limit N]
use ab_glyph::{Font, FontVec, PxScale, ScaleFont};
use rust_fonttools::common::*;
use serde_json::json;
use std::collections::{BinaryHeap, HashMap, HashSet};
use std::time::Instant;

const H_NORM: usize = 36;

#[derive(Clone)]
struct Image {
    w: usize,
    h: usize,
    c: usize,
    data: Vec<u8>,
}

impl Image {
    fn rgb(&self, x: usize, y: usize) -> [f32; 3] {
        let i = (y * self.w + x) * self.c;
        [self.data[i] as f32, self.data[i + 1] as f32, self.data[i + 2] as f32]
    }
    fn gray_l(&self, x: usize, y: usize) -> u8 {
        let p = self.rgb(x, y);
        (((p[0] as u32) * 19595 + (p[1] as u32) * 38469 + (p[2] as u32) * 7472) >> 16) as u8
    }
}

#[derive(Clone)]
struct Mask {
    w: usize,
    h: usize,
    data: Vec<f32>,
}
impl Mask {
    fn at(&self, x: usize, y: usize) -> f32 {
        self.data[y * self.w + x]
    }
}

fn median(mut v: Vec<f32>) -> f32 {
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    let n = v.len();
    if n == 0 {
        return 0.0;
    }
    if n % 2 == 1 {
        v[n / 2]
    } else {
        0.5 * (v[n / 2 - 1] + v[n / 2])
    }
}

fn otsu_u8(vals: &[u8]) -> u8 {
    let mut hist = [0f64; 256];
    for &v in vals {
        hist[v as usize] += 1.0;
    }
    let total: f64 = vals.len() as f64;
    if total <= 0.0 {
        return 0;
    }
    let sum_all: f64 = (0..256).map(|i| i as f64 * hist[i]).sum();
    let (mut wb, mut sumb, mut best, mut thr) = (0.0f64, 0.0f64, -1.0f64, 0u8);
    for i in 0..256 {
        wb += hist[i];
        if wb == 0.0 {
            continue;
        }
        let wf = total - wb;
        if wf == 0.0 {
            break;
        }
        sumb += i as f64 * hist[i];
        let mb = sumb / wb;
        let mf = (sum_all - sumb) / wf;
        let var = wb * wf * (mb - mf) * (mb - mf);
        if var > best {
            best = var;
            thr = i as u8;
        }
    }
    thr
}

// ---------------- Resampling (Lanczos3 y rotacion) ----------------
fn lanczos3(x: f64) -> f64 {
    if x.abs() < 1e-12 {
        return 1.0;
    }
    if x.abs() >= 3.0 {
        return 0.0;
    }
    let pix = std::f64::consts::PI * x;
    (pix.sin() / pix) * ((pix / 3.0).sin() / (pix / 3.0))
}

/// Pesos de Lanczos por pixel de salida (se calculan una vez por eje).
fn lanczos_weights(src_len: usize, dst_len: usize) -> Vec<Vec<(usize, f64)>> {
    let scale = src_len as f64 / dst_len as f64;
    let support = 3.0;
    let mut all = Vec::with_capacity(dst_len);
    for o in 0..dst_len {
        let center = (o as f64 + 0.5) * scale - 0.5;
        let left = ((center - support * scale).floor() as i64).max(0) as usize;
        let right = ((center + support * scale).ceil() as i64).min(src_len as i64 - 1).max(0) as usize;
        let mut w: Vec<(usize, f64)> = (left..=right)
            .map(|i| (i, lanczos3((i as f64 - center) / scale)))
            .collect();
        let wsum: f64 = w.iter().map(|(_, v)| v).sum();
        if wsum.abs() > 1e-12 {
            for item in &mut w {
                item.1 /= wsum;
            }
        } else {
            w.clear();
        }
        all.push(w);
    }
    all
}

/// Redimensiona una mascara [0,1] con Lanczos por separado; imita a PIL:
/// convierte a uint8 (truncado), interpola y vuelve a [0,1].
fn resize_mask(m: &Mask, new_w: usize, new_h: usize) -> Mask {
    let horiz_w = lanczos_weights(m.w, new_w);
    let mut horiz = vec![0f32; new_w * m.h];
    let src_u8: Vec<f32> = m.data.iter().map(|&v| (v * 255.0).clamp(0.0, 255.0) as u8 as f32).collect();
    for y in 0..m.h {
        let row = &src_u8[y * m.w..(y + 1) * m.w];
        for (x, ws) in horiz_w.iter().enumerate() {
            let mut acc = 0.0f32;
            for &(i, w) in ws {
                acc += w as f32 * row[i];
            }
            horiz[y * new_w + x] = acc;
        }
    }
    // vertical
    let vert_w = lanczos_weights(m.h, new_h);
    let mut out = vec![0f32; new_w * new_h];
    for x in 0..new_w {
        for (oy, ws) in vert_w.iter().enumerate() {
            let mut acc = 0.0f32;
            for &(i, w) in ws {
                acc += w as f32 * horiz[i * new_w + x];
            }
            out[oy * new_w + x] = (acc.round().clamp(0.0, 255.0) / 255.0) as f32;
        }
    }
    Mask { w: new_w, h: new_h, data: out }
}

fn resize_mask_width(m: &Mask, new_w: usize) -> Mask {
    if new_w == m.w {
        return m.clone();
    }
    let nw = new_w.max(2);
    resize_mask(m, nw, m.h)
}

fn normalize_mask(arr01: &Mask, h_target: usize) -> Option<Mask> {
    let (h, w) = (arr01.h, arr01.w);
    if h < 2 || w < 2 {
        return None;
    }
    let mut nw = ((w as f64 * h_target as f64 / h as f64).round() as usize).max(1);
    if nw > 3000 {
        nw = 3000;
    }
    let out = resize_mask(arr01, nw, h_target);
    let cols: Vec<usize> = (0..nw).filter(|&x| (0..h_target).any(|y| out.at(x, y) > 0.28)).collect();
    if cols.is_empty() {
        return None;
    }
    let (x0, x1) = (cols[0], *cols.last().unwrap());
    let mut data = Vec::with_capacity((x1 - x0 + 1) * h_target);
    for y in 0..h_target {
        for x in x0..=x1 {
            data.push(out.at(x, y));
        }
    }
    Some(Mask { w: x1 - x0 + 1, h: h_target, data })
}

/// Rotacion tipo PIL: grados en sentido antihorario, expandir lienzo, relleno 0.
fn rotate(m: &Mask, angle_deg: f64, bicubic: bool) -> Mask {
    let th = angle_deg.to_radians();
    let (c, s) = (th.cos().abs(), th.sin().abs());
    let w = m.w as f64;
    let h = m.h as f64;
    let out_w = (w * c + h * s).ceil() as usize;
    let out_h = (w * s + h * c).ceil() as usize;
    let mut out = vec![0f32; out_w * out_h];
    let ang = -th; // inversa
    let (ca, sa) = (ang.cos(), ang.sin());
    let cx = w / 2.0;
    let cy = h / 2.0;
    let ocx = out_w as f64 / 2.0;
    let ocy = out_h as f64 / 2.0;
    let sample = |x: f64, y: f64, data: &Vec<f32>, ww: usize, hh: usize| -> f64 {
        if x < 0.0 || y < 0.0 || x > (ww - 1) as f64 || y > (hh - 1) as f64 {
            return 0.0;
        }
        let x0 = x.floor() as usize;
        let y0 = y.floor() as usize;
        let fx = x - x0 as f64;
        let fy = y - y0 as f64;
        let x1 = (x0 + 1).min(ww - 1);
        let y1 = (y0 + 1).min(hh - 1);
        let v00 = data[y0 * ww + x0] as f64;
        let v10 = data[y0 * ww + x1] as f64;
        let v01 = data[y1 * ww + x0] as f64;
        let v11 = data[y1 * ww + x1] as f64;
        (v00 * (1.0 - fx) + v10 * fx) * (1.0 - fy) + (v01 * (1.0 - fx) + v11 * fx) * fy
    };
    let cubic = |t: f64| -> f64 {
        let a = -0.5;
        let t = t.abs();
        if t < 1.0 {
            ((a + 2.0) * t - (a + 3.0)) * t * t + 1.0
        } else if t < 2.0 {
            (((t - 5.0) * t + 8.0) * t - 4.0) * a
        } else {
            0.0
        }
    };
    for oy in 0..out_h {
        for ox in 0..out_w {
            let dx = ox as f64 + 0.5 - ocx;
            let dy = oy as f64 + 0.5 - ocy;
            // inverse of counterclockwise rotation
            let rx = dx * ca - dy * sa + cx - 0.5;
            let ry = dx * sa + dy * ca + cy - 0.5;
            let val = if bicubic {
                let mut acc = 0.0;
                for j in -1..=2 {
                    for i in -1..=2 {
                        let px = rx.floor() as i64 + i as i64;
                        let py = ry.floor() as i64 + j as i64;
                        let wx = cubic(rx - px as f64);
                        let wy = cubic(ry - py as f64);
                        if px >= 0 && py >= 0 && (px as usize) < m.w && (py as usize) < m.h {
                            acc += wx * wy * m.data[py as usize * m.w + px as usize] as f64;
                        }
                    }
                }
                acc
            } else {
                sample(rx, ry, &m.data, m.w, m.h)
            };
            out[oy * out_w + ox] = val.clamp(0.0, 1.0) as f32;
        }
    }
    Mask { w: out_w, h: out_h, data: out }
}

// ---------------- Preprocesado ----------------
fn remove_specks(ink: &Mask) -> Mask {
    let (h, w) = (ink.h, ink.w);
    let b: Vec<bool> = ink.data.iter().map(|&v| v > 0.5).collect();
    let mut core = vec![false; h * w];
    for y in 1..h.saturating_sub(1) {
        for x in 1..w.saturating_sub(1) {
            let i = y * w + x;
            core[i] = b[i] && b[i - w] && b[i + w] && b[i - 1] && b[i + 1];
        }
    }
    let mut out = vec![false; h * w];
    for y in 0..h {
        for x in 0..w {
            if !core[y * w + x] {
                continue;
            }
            for dy in -1i64..=1 {
                for dx in -1i64..=1 {
                    let nx = x as i64 + dx;
                    let ny = y as i64 + dy;
                    if nx >= 0 && ny >= 0 && (nx as usize) < w && (ny as usize) < h {
                        out[ny as usize * w + nx as usize] = true;
                    }
                }
            }
        }
    }
    let sum_out: usize = out.iter().filter(|&&v| v).count();
    let sum_b: usize = b.iter().filter(|&&v| v).count();
    if (sum_out as f64) > 0.5 * sum_b as f64 {
        Mask { w, h, data: out.iter().map(|&v| if v { 1.0 } else { 0.0 }).collect() }
    } else {
        ink.clone()
    }
}

fn deskew_mask(ink_u8: &Mask) -> (Mask, f64) {
    let energy = |m: &Mask| -> f64 {
        let mut e = 0.0;
        for y in 0..m.h {
            let mut rs = 0.0;
            for x in 0..m.w {
                rs += m.at(x, y) as f64;
            }
            e += rs * rs;
        }
        e
    };
    let mut best_angle = 0.0f64;
    let mut best = energy(ink_u8);
    let steps = (6.0f64 / 0.5).round() as i32;
    for k in -steps..=steps {
        if k == 0 {
            continue;
        }
        let ang = k as f64 * 0.5;
        let r = rotate(ink_u8, ang, false);
        let e = energy(&r) * (1.0 - 0.0003 * ang.abs());
        if e > best {
            best = e;
            best_angle = ang;
        }
    }
    if best_angle.abs() > 0.05 {
        for delta in [-0.35, -0.25, -0.15, 0.15, 0.25, 0.35] {
            let a2 = best_angle + delta;
            if a2.abs() > 6.4 {
                continue;
            }
            let r = rotate(ink_u8, a2, false);
            let e = energy(&r) * (1.0 - 0.0003 * a2.abs());
            if e > best {
                best = e;
                best_angle = a2;
            }
        }
    }
    let img = if best_angle.abs() > 0.1 {
        rotate(ink_u8, best_angle, true)
    } else {
        ink_u8.clone()
    };
    (img, best_angle)
}

fn extract_target(img: &Image, bbox: [i64; 4], deskew: bool) -> Option<Mask> {
    let [x, y, w, h] = bbox;
    if w < 3 || h < 3 {
        return None;
    }
    let pad_x = ((w as f64 * 0.03).round() as i64).max(2);
    let pad_y = ((h as f64 * 0.10).round() as i64).max(2);
    let x0 = (x - pad_x).max(0);
    let y0 = (y - pad_y).max(0);
    let x1 = (x + w + pad_x).min(img.w as i64);
    let y1 = (y + h + pad_y).min(img.h as i64);
    let (cw, ch) = (x1 - x0, y1 - y0);
    if cw < 4 || ch < 4 {
        return None;
    }
    let cw = cw as usize;
    let ch = ch as usize;
    let x0 = x0 as usize;
    let y0 = y0 as usize;

    // media de los 4 bordes (sin esquinas repetidas: PIL concatena filas y columnas completas)
    let mut border = [Vec::new(), Vec::new(), Vec::new()];
    let mut push = |px: [f32; 3], b: &mut [Vec<f32>; 3]| {
        for c in 0..3 {
            b[c].push(px[c]);
        }
    };
    for c in 0..cw {
        push(img.rgb(x0 + c, y0), &mut border);
        push(img.rgb(x0 + c, y0 + ch - 1), &mut border);
    }
    for r in 0..ch {
        push(img.rgb(x0, y0 + r), &mut border);
        push(img.rgb(x0 + cw - 1, y0 + r), &mut border);
    }
    let bg = [median(border[0].clone()), median(border[1].clone()), median(border[2].clone())];

    let mut d8 = vec![0u8; cw * ch];
    for yy in 0..ch {
        for xx in 0..cw {
            let p = img.rgb(x0 + xx, y0 + yy);
            let diff = (0..3).map(|c| (p[c] - bg[c]).abs()).fold(0.0f32, f32::max);
            d8[yy * cw + xx] = diff.clamp(0.0, 255.0) as u8;
        }
    }
    let thr = otsu_u8(&d8) as u8;
    let t = thr.max(28);
    let mut ink: Vec<f32> = d8.iter().map(|&v| if v > t { 1.0 } else { 0.0 }).collect();
    let frac = ink.iter().sum::<f32>() / (cw * ch) as f32;
    if frac < 0.004 || frac > 0.80 {
        let mut g = vec![0u8; cw * ch];
        for yy in 0..ch {
            for xx in 0..cw {
                g[yy * cw + xx] = img.gray_l(x0 + xx, y0 + yy);
            }
        }
        let t2 = otsu_u8(&g);
        let dark: Vec<f32> = g.iter().map(|&v| if v <= t2 { 1.0 } else { 0.0 }).collect();
        let dm: f32 = dark.iter().sum::<f32>() / (cw * ch) as f32;
        ink = if dm <= 0.5 { dark } else { dark.iter().map(|&v| 1.0 - v).collect() };
        let m: f32 = ink.iter().sum::<f32>() / (cw * ch) as f32;
        if m < 0.003 || m > 0.90 {
            return None;
        }
    }
    let mut ink_m = Mask { w: cw, h: ch, data: ink };
    ink_m = remove_specks(&ink_m);

    let rows_ok: Vec<usize> = (0..ch)
        .filter(|&yy| (0..cw).map(|xx| ink_m.at(xx, yy)).sum::<f32>() >= 2.0)
        .collect();
    let cols_ok: Vec<usize> = (0..cw)
        .filter(|&xx| (0..ch).map(|yy| ink_m.at(xx, yy)).sum::<f32>() >= 2.0)
        .collect();
    let (ys, xs) = if rows_ok.is_empty() || cols_ok.is_empty() {
        let ys: Vec<usize> = (0..ch).filter(|&yy| (0..cw).any(|xx| ink_m.at(xx, yy) > 0.5)).collect();
        let xs: Vec<usize> = (0..cw).filter(|&xx| (0..ch).any(|yy| ink_m.at(xx, yy) > 0.5)).collect();
        (ys, xs)
    } else {
        (rows_ok, cols_ok)
    };
    if ys.is_empty() || xs.is_empty() {
        return None;
    }
    let (y_a, y_b) = (ys[0], *ys.last().unwrap());
    let (x_a, x_b) = (xs[0], *xs.last().unwrap());
    let mut sub = Mask { w: x_b - x_a + 1, h: y_b - y_a + 1, data: Vec::new() };
    for yy in y_a..=y_b {
        for xx in x_a..=x_b {
            sub.data.push(ink_m.at(xx, yy));
        }
    }
    if deskew {
        let (a2, _angle) = deskew_mask(&sub);
        let rows2: Vec<usize> = (0..a2.h)
            .filter(|&yy| (0..a2.w).filter(|&xx| a2.at(xx, yy) > 0.30).count() >= 2)
            .collect();
        let cols2: Vec<usize> = (0..a2.w)
            .filter(|&xx| (0..a2.h).filter(|&yy| a2.at(xx, yy) > 0.30).count() >= 2)
            .collect();
        let cropped = if !rows2.is_empty() && !cols2.is_empty() {
            let (ra, rb) = (rows2[0], *rows2.last().unwrap());
            let (ca, cb) = (cols2[0], *cols2.last().unwrap());
            let mut m = Mask { w: cb - ca + 1, h: rb - ra + 1, data: Vec::new() };
            for yy in ra..=rb {
                for xx in ca..=cb {
                    m.data.push(a2.at(xx, yy));
                }
            }
            m
        } else {
            a2
        };
        return normalize_mask(&cropped, H_NORM);
    }
    normalize_mask(&sub, H_NORM)
}

// ---------------- Renderizado de texto con ab_glyph ----------------
fn render_candidate(path: &str, text: &str) -> Option<Mask> {
    let data = std::fs::read(path).ok()?;
    let font = FontVec::try_from_vec(data).ok()?;
    let scale = PxScale::from(64.0);
    let scaled = font.as_scaled(scale);
    let mut glyph_ids = Vec::new();
    let mut prev = None;
    for ch in text.chars() {
        let gid = font.glyph_id(ch);
        let mut adv_extra = 0.0f32;
        if let Some(p) = prev {
            adv_extra = scaled.kern(p, gid);
        }
        glyph_ids.push((gid, adv_extra));
        prev = Some(gid);
    }
    // Posiciones y caja
    let mut x = 0.0f32;
    let mut glyphs = Vec::new();
    let (mut min_x, mut min_y, mut max_x, mut max_y) = (f32::MAX, f32::MAX, f32::MIN, f32::MIN);
    let mut any = false;
    for (gid, kern) in glyph_ids {
        x += kern;
        let g = gid.with_scale_and_position(scale, ab_glyph::point(x, 0.0));
        if let Some(og) = font.outline_glyph(g) {
            let b = og.px_bounds();
            if b.width() > 0.0 && b.height() > 0.0 {
                min_x = min_x.min(b.min.x);
                min_y = min_y.min(b.min.y);
                max_x = max_x.max(b.max.x);
                max_y = max_y.max(b.max.y);
                any = true;
            }
            glyphs.push(og);
        }
        x += scaled.h_advance(gid);
    }
    if !any {
        return None;
    }
    let w = (max_x - min_x).round() as i64;
    let h = (max_y - min_y).round() as i64;
    if w <= 0 || h <= 0 {
        return None;
    }
    let cw = (w + 12) as usize;
    let ch = (h + 12) as usize;
    let mut canvas = vec![0f32; cw * ch];
    let off_x = 6.0 - min_x;
    let off_y = 6.0 - min_y;
    for og in glyphs {
        let b = og.px_bounds();
        let bx = b.min.x + off_x;
        let by = b.min.y + off_y;
        og.draw(|gx, gy, cov| {
            let px = (bx + gx as f32).floor() as i64;
            let py = (by + gy as f32).floor() as i64;
            if px >= 0 && py >= 0 && (px as usize) < cw && (py as usize) < ch {
                let i = py as usize * cw + px as usize;
                if cov > canvas[i] {
                    canvas[i] = cov;
                }
            }
        });
    }
    // umbral > 24/255 y recorte
    let mut ys = Vec::new();
    let mut xs = Vec::new();
    for yy in 0..ch {
        for xx in 0..cw {
            if canvas[yy * cw + xx] * 255.0 > 24.0 {
                ys.push(yy);
                xs.push(xx);
            }
        }
    }
    if xs.is_empty() {
        return None;
    }
    let (y_a, y_b) = (*ys.iter().min().unwrap(), *ys.iter().max().unwrap());
    let (x_a, x_b) = (*xs.iter().min().unwrap(), *xs.iter().max().unwrap());
    let mut sub = Mask { w: x_b - x_a + 1, h: y_b - y_a + 1, data: Vec::new() };
    for yy in y_a..=y_b {
        for xx in x_a..=x_b {
            sub.data.push(canvas[yy * cw + xx]);
        }
    }
    normalize_mask(&sub, H_NORM)
}

// ---------------- Similitud y caracteristicas ----------------
fn ncc_aligned(a: &Mask, b: &Mask) -> f64 {
    let ha = a.h;
    let wa = a.w;
    let wb = b.w;
    let w = wa.max(wb);
    let mut av = vec![0f64; ha * w];
    let mut bv = vec![0f64; ha * w];
    for y in 0..ha {
        for x in 0..wa {
            av[y * w + x] = a.at(x, y) as f64;
        }
        for x in 0..wb {
            bv[y * w + x] = b.at(x, y) as f64;
        }
    }
    let n = (ha * w) as f64;
    let ma = av.iter().sum::<f64>() / n;
    let mb = bv.iter().sum::<f64>() / n;
    let mut num = 0.0;
    let mut da = 0.0;
    let mut db = 0.0;
    for i in 0..av.len() {
        let (x, y) = (av[i] - ma, bv[i] - mb);
        num += x * y;
        da += x * x;
        db += y * y;
    }
    let den = (da * db).sqrt();
    if den < 1e-6 {
        0.0
    } else {
        num / den
    }
}

fn refined_compare(a: &Mask, b: &Mask) -> (f64, f64, f64) {
    let ha = a.h;
    let wa = a.w;
    let wb = b.w;
    let a_bin: Vec<bool> = a.data.iter().map(|&v| v > 0.35).collect();
    let mut best = -2.0;
    let mut best_dice = 0.0;
    let mut best_sx = 1.0;
    for sx in [0.92, 0.95, 0.98, 1.0, 1.02, 1.05, 1.08] {
        let nw = ((wb as f64 * sx).round() as usize).max(2);
        let bs = resize_mask_width(b, nw);
        let b_bin: Vec<bool> = bs.data.iter().map(|&v| v > 0.35).collect();
        for dy in [-1i64, 0, 1] {
            for dx in [-2i64, -1, 0, 1, 2] {
                let bsw = bs.w as i64;
                let w = (wa as i64).max(dx + bsw) - 0.min(dx);
                if w <= 0 {
                    continue;
                }
                let w = w as usize;
                let h = ha + 2;
                let ax = (-0.min(dx)) as usize;
                let bx = ax as i64 + dx;
                let bx = if bx < 0 { 0 } else { bx as usize };
                let mut xv = vec![0f64; w * h];
                let mut yv = vec![0f64; w * h];
                let mut xb = vec![false; w * h];
                let mut yb = vec![false; w * h];
                for y in 0..ha {
                    for x in 0..wa {
                        let i = (1 + y) * w + ax + x;
                        xv[i] = a.at(x, y) as f64;
                        xb[i] = a_bin[y * wa + x];
                    }
                }
                let oy = 1 + dy;
                for y in 0..ha {
                    let yy = oy + y as i64;
                    if yy < 0 || yy >= h as i64 {
                        continue;
                    }
                    for x in 0..bs.w {
                        let xx = bx + x;
                        if xx >= w {
                            continue;
                        }
                        let i = yy as usize * w + xx;
                        yv[i] = bs.at(x, y) as f64;
                        yb[i] = b_bin[y * bs.w + x];
                    }
                }
                let n = (w * h) as f64;
                let mx = xv.iter().sum::<f64>() / n;
                let my = yv.iter().sum::<f64>() / n;
                let (mut num, mut da, mut db) = (0.0, 0.0, 0.0);
                for i in 0..xv.len() {
                    let (p, q) = (xv[i] - mx, yv[i] - my);
                    num += p * q;
                    da += p * p;
                    db += q * q;
                }
                let den = (da * db).sqrt();
                if den < 1e-6 {
                    continue;
                }
                let v = num / den;
                if v > best {
                    best = v;
                    best_sx = sx;
                    let inter: usize = xb.iter().zip(yb.iter()).filter(|(p, q)| **p && **q).count();
                    let tot = xb.iter().filter(|&&v| v).count() + yb.iter().filter(|&&v| v).count();
                    best_dice = if tot > 0 { 2.0 * inter as f64 / tot as f64 } else { 0.0 };
                }
            }
        }
    }
    (best, best_dice, best_sx)
}

fn row_profile(m: &Mask) -> Vec<f64> {
    let mut r: Vec<f64> = (0..m.h)
        .map(|y| (0..m.w).map(|x| m.at(x, y) as f64).sum::<f64>() / m.w as f64)
        .collect();
    let mean = r.iter().sum::<f64>() / r.len() as f64;
    for v in &mut r {
        *v -= mean;
    }
    let n = r.iter().map(|v| v * v).sum::<f64>().sqrt();
    if n > 1e-6 {
        for v in &mut r {
            *v /= n;
        }
    }
    r
}

fn interp_lin(x: f64, xs: &[f64], ys: &[f64]) -> f64 {
    if x <= xs[0] {
        return ys[0];
    }
    if x >= *xs.last().unwrap() {
        return *ys.last().unwrap();
    }
    for i in 1..xs.len() {
        if x <= xs[i] {
            let t = (x - xs[i - 1]) / (xs[i] - xs[i - 1]);
            return ys[i - 1] + t * (ys[i] - ys[i - 1]);
        }
    }
    *ys.last().unwrap()
}

fn col_profile(m: &Mask, bins: usize) -> Vec<f64> {
    let c: Vec<f64> = (0..m.w)
        .map(|x| (0..m.h).map(|y| m.at(x, y) as f64).sum::<f64>())
        .collect();
    if c.is_empty() {
        return vec![0.0; bins];
    }
    let sx: Vec<f64> = (0..c.len()).map(|i| if c.len() == 1 { 0.0 } else { i as f64 / (c.len() - 1) as f64 }).collect();
    let dx: Vec<f64> = (0..bins).map(|i| if bins == 1 { 0.0 } else { i as f64 / (bins - 1) as f64 }).collect();
    let mut c2: Vec<f64> = dx.iter().map(|&x| interp_lin(x, &sx, &c)).collect();
    let mean = c2.iter().sum::<f64>() / bins as f64;
    for v in &mut c2 {
        *v -= mean;
    }
    let n = c2.iter().map(|v| v * v).sum::<f64>().sqrt();
    if n > 1e-6 {
        for v in &mut c2 {
            *v /= n;
        }
    }
    c2
}

#[derive(Clone)]
struct Features {
    aspect: f64,
    dens: f64,
    weight: f64,
    serif: f64,
    gaps: f64,
}

fn mask_features(m: &Mask) -> Option<Features> {
    let (h, w) = (m.h, m.w);
    let b: Vec<bool> = m.data.iter().map(|&v| v > 0.35).collect();
    let ink: f64 = b.iter().filter(|&&v| v).count() as f64;
    if ink < 1.0 {
        return None;
    }
    let dens = ink / (h * w) as f64;
    let weight = if h >= 3 && w >= 3 {
        let mut e = 0usize;
        for y in 1..h - 1 {
            for x in 1..w - 1 {
                let i = y * w + x;
                if b[i] && b[i - w] && b[i + w] && b[i - 1] && b[i + 1] {
                    e += 1;
                }
            }
        }
        e as f64 / ink
    } else {
        0.0
    };
    let rows: Vec<f64> = (0..h)
        .map(|y| b[y * w..(y + 1) * w].iter().filter(|&&v| v).count() as f64 / w.max(1) as f64)
        .collect();
    let band = |a0: f64, a1: f64| -> f64 {
        let i0 = (a0 * h as f64) as usize;
        let mut i1 = ((a1 * h as f64) as usize).max(i0 + 1);
        if i1 > h {
            i1 = h;
        }
        if i1 > i0 {
            rows[i0..i1].iter().sum::<f64>() / (i1 - i0) as f64
        } else {
            0.0
        }
    };
    let top = band(0.0, 0.16);
    let bot = band(0.84, 1.0);
    let inn = 0.5 * (band(0.22, 0.34) + band(0.66, 0.78));
    let serif = (top + bot) / (2.0 * inn + 1e-3);
    let cols: Vec<usize> = (0..w)
        .map(|x| (0..h).filter(|&y| b[y * w + x]).count())
        .collect();
    let gaps = if w > 0 {
        cols.iter().filter(|&&c| c == 0).count() as f64 / w as f64
    } else {
        0.0
    };
    Some(Features { aspect: w as f64 / h as f64, dens, weight, serif, gaps })
}

fn typo_similarity(ft: &Features, fc: &Features) -> f64 {
    let aspect = (-(((fc.aspect.max(1e-3) / ft.aspect.max(1e-3)).ln()).abs()) * 1.2).exp();
    let weight = (-((fc.weight - ft.weight).abs()) * 8.0).exp();
    let dens = (-((fc.dens - ft.dens).abs()) * 8.0).exp();
    let serif = (-(((fc.serif + 0.05) / (ft.serif + 0.05)).ln()).abs() * 0.9).exp();
    let gaps = (-((fc.gaps - ft.gaps).abs()) * 4.0).exp();
    0.30 * aspect + 0.20 * weight + 0.15 * dens + 0.20 * serif + 0.15 * gaps
}

fn normalize_text(t: &str) -> String {
    let mut s: String = t
        .chars()
        .map(|c| match c {
            '\u{2018}' | '\u{2019}' => '\'',
            '\u{201c}' | '\u{201d}' => '"',
            '\u{2013}' | '\u{2014}' | '\u{2212}' => '-',
            '\u{a0}' | '\u{3000}' => ' ',
            _ => c,
        })
        .collect();
    s = s.replace('\u{2026}', "...");
    let mut out = String::new();
    let mut prev_space = false;
    for c in s.chars() {
        if c.is_whitespace() {
            if !out.is_empty() && !prev_space {
                out.push(' ');
                prev_space = true;
            }
        } else {
            out.push(c);
            prev_space = false;
        }
    }
    out.trim_end().to_string()
}

struct Cand {
    family: String,
    style: String,
    source: String,
    path: String,
    ascii_bytes: Vec<u8>,
    latin1_bytes: Vec<u8>,
    cjk: bool,
    abs_path: String,
    norm_family: String,
}

fn hex_bytes(s: &str) -> Vec<u8> {
    (0..s.len() / 2)
        .map(|i| u8::from_str_radix(&s[i * 2..i * 2 + 2], 16).unwrap_or(0))
        .collect()
}

/// Igual que `(mask >> bit) & 1` sobre el entero big-endian de Python.
fn mask_bit(bytes: &[u8], bit: u32) -> i32 {
    let total_bits = (bytes.len() * 8) as u32;
    if bit >= total_bits {
        return 0;
    }
    let byte_index = bytes.len() - 1 - (bit / 8) as usize;
    ((bytes[byte_index] >> (bit % 8)) & 1) as i32
}

fn text_chars_info(text: &str) -> Vec<(u8, u32)> {
    let mut seen = HashSet::new();
    let mut res = Vec::new();
    for ch in text.chars() {
        if ch.is_whitespace() {
            continue;
        }
        let cp = ch as u32;
        if !seen.insert(cp) {
            continue;
        }
        if (0x20..=0x7E).contains(&cp) {
            res.push((0, cp));
        } else if (0xA0..=0x17F).contains(&cp) {
            res.push((1, cp));
        } else if cp >= 0x2E80 {
            res.push((2, cp));
        }
    }
    res
}

fn coverage_ok(e: &Cand, chars: &[(u8, u32)], cjk_cache: &mut HashMap<String, HashSet<u32>>) -> bool {
    if chars.is_empty() {
        return true;
    }
    let mut have = 0;
    for &(kind, cp) in chars {
        match kind {
            0 => have += mask_bit(&e.ascii_bytes, cp - 0x20),
            1 => have += mask_bit(&e.latin1_bytes, cp - 0xA0),
            _ => {
                if e.cjk {
                    let set = cjk_cache.entry(e.abs_path.clone()).or_insert_with(|| {
                        std::fs::read(&e.abs_path)
                            .ok()
                            .and_then(|d| ttf_parser::Face::parse(&d, 0).ok().map(|f| {
                                let mut s = HashSet::new();
                                for sub in f.tables().cmap.into_iter().flat_map(|t| t.subtables) {
                                    if sub.is_unicode() {
                                        sub.codepoints(|cp| {
                                            if cp <= 0x10FFFF {
                                                s.insert(cp);
                                            }
                                        });
                                    }
                                }
                                s
                            }))
                            .unwrap_or_default()
                    });
                    if set.contains(&cp) {
                        have += 1;
                    }
                }
            }
        }
    }
    have as f64 >= 0.8 * chars.len() as f64
}

struct MatchResult {
    alternatives: Vec<(String, String, f64)>, // family, style, score
}

fn match_text(img: &Image, bbox: [i64; 4], text: &str, cats: &[Cand], deskew: bool, refine_top: usize) -> Option<MatchResult> {
    let text = normalize_text(text);
    if text.is_empty() {
        return None;
    }
    let target = extract_target(img, bbox, deskew)?;
    let t_ft = mask_features(&target)?;
    let t_rp = row_profile(&target);
    let t_cp = col_profile(&target, 48);
    let chars = text_chars_info(&text);
    let mut cjk_cache = HashMap::new();
    let mut cands: Vec<&Cand> = cats.iter().filter(|e| coverage_ok(e, &chars, &mut cjk_cache)).collect();
    if cands.is_empty() {
        let cjk: Vec<&Cand> = cats.iter().filter(|e| e.cjk).collect();
        cands = if !cjk.is_empty() { cjk } else { cats.iter().take(250).collect() };
    }

    let timing = std::env::var("RUST_DETECT_TIMING").is_ok();
    let t_start = Instant::now();
    let wt = target.w;
    // Solo se guardan las mascaras del top (refine_top): menos memoria que
    // conservar las 2700 mascaras como hace Python.
    struct HeapEntry(f64, usize, Mask);
    impl PartialEq for HeapEntry {
        fn eq(&self, other: &Self) -> bool { self.0 == other.0 }
    }
    impl Eq for HeapEntry {}
    impl PartialOrd for HeapEntry {
        fn partial_cmp(&self, other: &Self) -> Option<std::cmp::Ordering> {
            self.0.partial_cmp(&other.0)
        }
    }
    impl Ord for HeapEntry {
        fn cmp(&self, other: &Self) -> std::cmp::Ordering {
            self.0.partial_cmp(&other.0).unwrap_or(std::cmp::Ordering::Equal)
        }
    }
    let mut stage1: BinaryHeap<std::cmp::Reverse<HeapEntry>> = BinaryHeap::new();
    let mut t_render = 0.0f64;
    let mut t_ncc = 0.0f64;
    for (idx, e) in cands.iter().enumerate() {
        let tr = Instant::now();
        let Some(m) = render_candidate(&e.abs_path, &text) else { continue };
        t_render += tr.elapsed().as_secs_f64();
        let tn = Instant::now();
        let mut ncc = ncc_aligned(&target, &m);
        if (m.w as i64 - wt as i64).abs() > 1 {
            let mw = resize_mask_width(&m, wt);
            let ncc_w = ncc_aligned(&target, &mw);
            if ncc_w > ncc {
                ncc = ncc_w;
            }
        }
        t_ncc += tn.elapsed().as_secs_f64();
        if stage1.len() < refine_top {
            stage1.push(std::cmp::Reverse(HeapEntry(ncc, idx, m)));
        } else if let Some(worst) = stage1.peek() {
            if ncc > worst.0.0 {
                stage1.pop();
                stage1.push(std::cmp::Reverse(HeapEntry(ncc, idx, m)));
            }
        }
    }
    if timing {
        eprintln!("timing: render={:.2}s ncc={:.2}s", t_render, t_ncc);
    }
    if stage1.is_empty() {
        return None;
    }
    let mut stage1: Vec<(f64, usize, Mask)> = stage1
        .into_iter()
        .map(|std::cmp::Reverse(e)| (e.0, e.1, e.2))
        .collect();
    stage1.sort_by(|a, b| b.0.partial_cmp(&a.0).unwrap());
    let t_stage1 = t_start.elapsed().as_secs_f64();

    let mut final_res: Vec<(String, String, f64)> = Vec::new();
    for (ncc1, idx, m) in stage1.iter() {
        let e = cands[*idx];
        let (ncc_b, dice, _sx) = refined_compare(&target, m);
        let c_rp = row_profile(m);
        let c_cp = col_profile(m, 48);
        let dot = |a: &[f64], b: &[f64]| a.iter().zip(b.iter()).map(|(x, y)| x * y).sum::<f64>();
        let prof = (0.5 * (dot(&t_rp, &c_rp) + dot(&t_cp, &c_cp))).clamp(0.0, 1.0);
        let s_glyph = 0.70 * ncc_b.max(0.0) + 0.15 * dice + 0.15 * prof;
        let s_typo = mask_features(m).map(|c_ft| typo_similarity(&t_ft, &c_ft)).unwrap_or(0.0);
        let score = (0.65 * s_glyph + 0.20 * s_typo) / 0.85;
        let _ = ncc1;
        final_res.push((e.family.clone(), e.style.clone(), score));
    }
    if timing {
        eprintln!(
            "timing: cands={} fase1={:.2}s fase2={:.2}s",
            stage1.len(),
            t_stage1,
            t_start.elapsed().as_secs_f64() - t_stage1
        );
    }
    final_res.sort_by(|a, b| b.2.partial_cmp(&a.2).unwrap());
    // mejor estilo por familia, hasta 10
    let mut seen = HashSet::new();
    let mut top = Vec::new();
    for r in final_res {
        let k = norm(&r.0);
        if seen.insert(k) {
            top.push(r);
            if top.len() >= 10 {
                break;
            }
        }
    }
    Some(MatchResult { alternatives: top })
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let mut catalog_mode = "full".to_string();
    let mut workers = 6usize;
    let mut limit = 0usize;
    let mut deskew_on = true;
    let mut refine_top = 90usize;
    let mut out_path: Option<String> = None;
    let mut i = 1;
    while i < args.len() {
        match args[i].as_str() {
            "--catalog" => {
                catalog_mode = args[i + 1].clone();
                i += 1;
            }
            "--workers" => {
                workers = args[i + 1].parse().unwrap();
                i += 1;
            }
            "--limit" => {
                limit = args[i + 1].parse().unwrap();
                i += 1;
            }
            "--refine-top" => {
                refine_top = args[i + 1].parse().unwrap();
                i += 1;
            }
            "--no-deskew" => deskew_on = false,
            "--out" => {
                out_path = Some(args[i + 1].clone());
                i += 1;
            }
            _ => {}
        }
        i += 1;
    }
    let root = root_dir();
    let index = load_catalog_index(&root);
    let cats: Vec<Cand> = index
        .fonts
        .iter()
        .filter(|e| match catalog_mode.as_str() {
            "system" => e.source == "assets" || e.source == "windows",
            "online" => ["fontsource", "fontsource-cjk", "assets", "online-fonts"].contains(&e.source.as_str()),
            _ => true,
        })
        .map(|e| Cand {
            family: e.family.clone(),
            style: e.style.clone(),
            source: e.source.clone(),
            path: e.path.clone(),
            ascii_bytes: hex_bytes(&e.ascii),
            latin1_bytes: hex_bytes(&e.latin1),
            cjk: e.cjk,
            abs_path: if std::path::Path::new(&e.path).is_absolute() {
                e.path.clone()
            } else {
                root.join(&e.path).to_string_lossy().to_string()
            },
            norm_family: norm(&e.family),
        })
        .collect();

    let ref_dir = root.join("tools").join("font_reference");
    let labels: serde_json::Value =
        serde_json::from_str(&std::fs::read_to_string(ref_dir.join("labels.json")).unwrap()).unwrap();
    let items = labels["items"].as_array().unwrap().clone();
    let items: Vec<&serde_json::Value> = if limit > 0 { items.iter().take(limit).collect() } else { items.iter().collect() };

    let t0 = Instant::now();
    let results: Vec<serde_json::Value> = {
        let results = std::sync::Mutex::new(vec![None; items.len()]);
        let next = std::sync::atomic::AtomicUsize::new(0);
        let items_ref = &items;
        let cats_ref = &cats;
        let ref_dir_ref = &ref_dir;
        let res = &results;
        std::thread::scope(|s| {
            for _ in 0..workers.max(1) {
                let next = &next;
                s.spawn(move || loop {
                    let idx = next.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
                    if idx >= items_ref.len() {
                        break;
                    }
                    let item = items_ref[idx];
                    let path = ref_dir_ref.join(item["file"].as_str().unwrap());
                    let entry = (|| -> serde_json::Value {
                        let img = match image::open(&path) {
                            Ok(im) => {
                                let rgb = im.to_rgb8();
                                Image { w: rgb.width() as usize, h: rgb.height() as usize, c: 3, data: rgb.into_raw() }
                            }
                            Err(e) => { return json!({"error": format!("open: {e}")}); }
                        };
                        let b = &item["box"];
                        let bbox = [b[0].as_i64().unwrap(), b[1].as_i64().unwrap(), b[2].as_i64().unwrap(), b[3].as_i64().unwrap()];
                        let text = item["text"].as_str().unwrap_or("");
                        match match_text(&img, bbox, text, cats_ref, deskew_on, refine_top) {
                            Some(m) => {
                                let alts: Vec<serde_json::Value> = m
                                    .alternatives
                                    .iter()
                                    .map(|(f, st, sc)| json!({"family": f, "style": st, "score": sc}))
                                    .collect();
                                json!({"alts": alts})
                            }
                            None => json!({"error": "sin resultado"}),
                        }
                    })();
                    res.lock().unwrap()[idx] = Some(entry);
                });
            }
        });
        results.into_inner().unwrap().into_iter().map(|r| r.unwrap_or(json!({"error": "vacio"}))).collect()
    };
    let elapsed = t0.elapsed().as_secs_f64();

    let (mut top1, mut top5, mut top10, mut ok) = (0, 0, 0, 0);
    let mut detail = Vec::new();
    let mut failures = Vec::new();
    for (item, res) in items.iter().zip(results.iter()) {
        let reference = norm(item["family"].as_str().unwrap_or(""));
        let alts = res["alts"].as_array();
        if let Some(alts) = alts {
            ok += 1;
            let fams: Vec<String> = alts.iter().map(|a| norm(a["family"].as_str().unwrap_or(""))).collect();
            let h1 = fams.first().map(|f| *f == reference).unwrap_or(false);
            let h5 = fams.iter().take(5).any(|f| *f == reference);
            let h10 = fams.iter().take(10).any(|f| *f == reference);
            top1 += h1 as i32;
            top5 += h5 as i32;
            top10 += h10 as i32;
            if !h5 {
                failures.push(format!("{} | ref: {} | top1: {}", item["file"].as_str().unwrap_or(""), item["family"].as_str().unwrap_or(""), alts.first().map(|a| a["family"].as_str().unwrap_or("")).unwrap_or("")));
            }
            detail.push(json!({
                "file": item["file"], "family_ref": item["family"],
                "top1": alts.first().map(|a| a["family"].clone()).unwrap_or(json!("")),
                "top1_score": alts.first().map(|a| a["score"].clone()).unwrap_or(json!(0.0)),
                "hit_top1": h1, "hit_top5": h5,
                "top5": alts.iter().take(5).map(|a| json!({"family": a["family"], "score": a["score"]})).collect::<Vec<_>>(),
            }));
        } else {
            detail.push(json!({"file": item["file"], "family_ref": item["family"], "error": res["error"]}));
        }
    }
    let n = items.len();
    let summary = json!({
        "tag": "rust",
        "catalog": catalog_mode,
        "catalog_size": cats.len(),
        "n": n,
        "ok": ok,
        "top1_hits": top1,
        "top5_hits": top5,
        "top10_hits": top10,
        "top1_acc": (1000.0 * top1 as f64 / n.max(1) as f64).round() / 10.0,
        "top5_acc": (1000.0 * top5 as f64 / n.max(1) as f64).round() / 10.0,
        "top10_acc": (1000.0 * top10 as f64 / n.max(1) as f64).round() / 10.0,
        "elapsed_s": (elapsed * 10.0).round() / 10.0,
        "workers": workers,
        "detail": detail,
    });
    if let Some(p) = out_path {
        std::fs::write(p, serde_json::to_string_pretty(&summary).unwrap()).unwrap();
    }
    println!(
        "[rust] top-1 {:.1}%  top-5 {:.1}%  top-10 {:.1}%  ({}/{} ok, {:.1}s, catalogo {}, {} hilos)",
        summary["top1_acc"].as_f64().unwrap(),
        summary["top5_acc"].as_f64().unwrap(),
        summary["top10_acc"].as_f64().unwrap(),
        ok, n, elapsed, cats.len(), workers
    );
    for f in failures {
        println!("  FALLO top5: {f}");
    }
}
