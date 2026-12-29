/* Software rasterizer for CUI draw data.
 *
 * Implements exactly the same shading as the GPU shader (see
 * docs/rendering.md): signed distance rounded rectangles with borders,
 * gaussian shadows, alpha-texture text, images, solid geometry and ordered dither, blended
 * with premultiplied alpha. Rendering can be split over several threads by
 * horizontal bands. */
#include "../cui_internal.h"
#include "cui/cui_render.h"

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <pthread.h>
#  include <unistd.h>
#endif

/* The browser build has no threads (web/shim's pthread.h only has a pthread_create that
 * fails), so there the pool is left out and every rectangle is painted on the caller. */
#if defined(__wasm__) || defined(__EMSCRIPTEN__)
#  define CUI__SW_POOL 0
#else
#  define CUI__SW_POOL 1
#endif

#if defined(_M_X64) || defined(_M_AMD64) || defined(__SSE2__)
#  include <emmintrin.h>
#  define CUI__SW_SSE2 1
#else
#  define CUI__SW_SSE2 0
#endif

typedef struct cui__sw_tex {
    int w, h;
    cui_texture_format fmt;
    uint8_t *data;
    bool used;
} cui__sw_tex;

#define CUI__SW_TILE 64

typedef struct cui__sw_scroll_cache {
    bool valid;
    cui_id id;
    uint64_t last_frame;
    int x0, y0, x1, y1;
    int scroll_y_px;
    int64_t bmin;
    int bcount;
    uint64_t bg_hash;
    uint64_t *buckets;
    int cap;
} cui__sw_scroll_cache;

typedef struct cui__sw_item {
    int x0, y0, x1, y1;
    int cx0, cy0, cx1, cy1;
    const cui__sw_tex *tex;
    uint32_t idx_off;
    bool is_quad;
} cui__sw_item;

typedef struct cui__sw_job {
    const cui_draw_data *dd;
    struct cui_sw_renderer *r;
    uint8_t *pixels;
    int width, height, stride;
    cui_sw_format fmt;
    int x0, y0, x1, y1;   /* the part this job paints */
    const cui__sw_item *items;
    int item_count;
} cui__sw_job;

typedef struct cui__sw_pool_arg {
    struct cui__sw_pool *pool;
    int slot;
} cui__sw_pool_arg;

typedef struct cui__sw_pool {
#if defined(_WIN32)
    HANDLE work_ev[32], done_ev;
    HANDLE handles[32];
    volatile LONG next_strip;
    volatile LONG remaining;
    volatile LONG shutdown;
#elif CUI__SW_POOL
    pthread_mutex_t lock;
    pthread_cond_t work_cv[32], done_cv;
    int cond_count;
    pthread_t handles[32];
    int next_strip;
    uint64_t slot_gen[32];
    int remaining;
    bool shutdown;
#endif
    cui__sw_job base_job;
    int strip_h;
    int total_strips;
    cui__sw_pool_arg args[32];
    int workers;   /* threads running, 1..workers */
    int asked;     /* threads wanted when it was made */
} cui__sw_pool;

struct cui_sw_renderer {
    cui__sw_tex *tex;
    int tex_count, tex_cap;
    int threads;
    cui__sw_pool *pool;
    /* incremental: repaint only the tiles whose triangles changed since the last frame */
    bool incremental;
    const void *last_px; int last_w, last_h, last_stride; cui_sw_format last_fmt;
    uint64_t *tiles, *prev; int tiles_cap;
    uint8_t *force;                        /* tiles that sample a part of a texture that changed */
    int damage[4];                         /* x0, y0, x1, y1 of the last frame's repaint */
    /* texture parts written since the last frame: triangles sampling them are drawn again
     * (new glyphs go to unused parts, so text already on screen stays put) */
    struct { cui_texture t; int x0, y0, x1, y1; } changed[32];
    int nchanged; bool changed_overflow;
    cui__sw_item *items;
    int items_cap;
    uint64_t frame_seq;
    cui__sw_scroll_cache scroll_caches[CUI__MAX_SCROLL_BLITS];
};

static void cui__sw_add_damage(cui_sw_renderer *r, int x0, int y0, int x1, int y1) {
    if (x1 <= x0 || y1 <= y0) return;
    r->damage[0] = CUI_MIN(r->damage[0], x0);
    r->damage[1] = CUI_MIN(r->damage[1], y0);
    r->damage[2] = CUI_MAX(r->damage[2], x1);
    r->damage[3] = CUI_MAX(r->damage[3], y1);
}

static void cui__sw_pool_destroy(cui_sw_renderer *r);

static void cui__sw_note_change(cui_sw_renderer *r, cui_texture t, int x0, int y0, int x1, int y1) {
    for (int i = 0; i < r->nchanged; i++)
        if (r->changed[i].t == t) {
            if (x0 < r->changed[i].x0) r->changed[i].x0 = x0;
            if (y0 < r->changed[i].y0) r->changed[i].y0 = y0;
            if (x1 > r->changed[i].x1) r->changed[i].x1 = x1;
            if (y1 > r->changed[i].y1) r->changed[i].y1 = y1;
            return;
        }
    if (r->nchanged == 32) { r->changed_overflow = true; return; }
    r->changed[r->nchanged].t = t;
    r->changed[r->nchanged].x0 = x0; r->changed[r->nchanged].y0 = y0; r->changed[r->nchanged].x1 = x1; r->changed[r->nchanged].y1 = y1;
    r->nchanged++;
}

static void *cui__sw_xrealloc(void *p, size_t n) {
    void *q = realloc(p, n);
    if (!q && n) { fprintf(stderr, "cui: out of memory\n"); abort(); }
    return q;
}

static cui_texture cui__sw_tex_create(void *user, int w, int h, cui_texture_format fmt, const void *pixels) {
    cui_sw_renderer *r = user;
    int slot = -1;
    for (int i = 0; i < r->tex_count; i++) if (!r->tex[i].used) { slot = i; break; }
    if (slot < 0) {
        if (r->tex_count == r->tex_cap) {
            r->tex_cap = r->tex_cap ? r->tex_cap * 2 : 16;
            r->tex = cui__sw_xrealloc(r->tex, sizeof(cui__sw_tex) * (size_t)r->tex_cap);
        }
        slot = r->tex_count++;
    }
    cui__sw_tex *t = &r->tex[slot];
    if (w < 1 || h < 1) {   /* an empty texture would clamp sample coordinates to -1: make it one blank texel */
        w = h = 1;
        pixels = NULL;
    }
    cui__sw_note_change(r, (cui_texture)(slot + 1), 0, 0, w, h);
    t->w = w; t->h = h; t->fmt = fmt; t->used = true;
    size_t bytes = (size_t)w * (size_t)h * (size_t)fmt;
    t->data = cui__sw_xrealloc(NULL, bytes);
    if (pixels) memcpy(t->data, pixels, bytes);
    else memset(t->data, 0, bytes);
    return (cui_texture)(slot + 1);
}

static void cui__sw_tex_update(void *user, cui_texture tex, int x, int y, int w, int h, const void *pixels, int stride) {
    cui_sw_renderer *r = user;
    int slot = (int)tex - 1;
    if (slot < 0 || slot >= r->tex_count || !r->tex[slot].used) return;
    cui__sw_tex *t = &r->tex[slot];
    cui__sw_note_change(r, tex, x, y, x + w, y + h);
    int bpp = (int)t->fmt;
    int cx0 = x < 0 ? 0 : x, cx1 = x + w > t->w ? t->w : x + w;   /* clip to the texture: the rect may hang over an edge */
    if (cx1 <= cx0) return;
    const uint8_t *src = pixels;
    for (int row = 0; row < h; row++) {
        if (y + row < 0 || y + row >= t->h) continue;
        memcpy(t->data + ((size_t)(y + row) * (size_t)t->w + (size_t)cx0) * (size_t)bpp,
               src + (size_t)row * (size_t)stride + (size_t)(cx0 - x) * (size_t)bpp, (size_t)(cx1 - cx0) * (size_t)bpp);
    }
}

static void cui__sw_tex_destroy(void *user, cui_texture tex) {
    cui_sw_renderer *r = user;
    int slot = (int)tex - 1;
    if (slot < 0 || slot >= r->tex_count) return;
    free(r->tex[slot].data);
    r->tex[slot].data = NULL;
    r->tex[slot].used = false;
}

static int cui__cpu_count(void) {
#if defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return (int)si.dwNumberOfProcessors;
#elif defined(_SC_NPROCESSORS_ONLN)
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
#else
    return 1;
#endif
}

static void cui__shadow_lut_init(void);

cui_sw_renderer *cui_sw_create(void) {
    cui_sw_renderer *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    cui__shadow_lut_init();
    int n = cui__cpu_count();
    r->threads = n > 8 ? 8 : (n < 1 ? 1 : n);
    return r;
}

void cui_sw_destroy(cui_sw_renderer *r) {
    if (!r) return;
    cui__sw_pool_destroy(r);
    for (int i = 0; i < r->tex_count; i++) free(r->tex[i].data);
    free(r->tex);
    free(r->tiles);
    free(r->prev);
    free(r->force);
    free(r->items);
    for (int i = 0; i < CUI__MAX_SCROLL_BLITS; i++) free(r->scroll_caches[i].buckets);
    free(r);
}

void cui_sw_set_threads(cui_sw_renderer *r, int threads) {
    if (!r) return;
    int next = threads < 1 ? 1 : (threads > 32 ? 32 : threads);
    if (r->threads != next) {
        cui__sw_pool_destroy(r);
        r->threads = next;
    }
}
void cui_sw_set_incremental(cui_sw_renderer *r, bool on) {
    if (r) {
        r->incremental = on;
        r->last_px = NULL;
        for (int i = 0; i < CUI__MAX_SCROLL_BLITS; i++) r->scroll_caches[i].valid = false;
    }
}
bool cui_sw_last_damage(const cui_sw_renderer *r, int *x, int *y, int *w, int *h) {
    if (!r) return false;
    if (x) *x = r->damage[0];
    if (y) *y = r->damage[1];
    if (w) *w = r->damage[2] - r->damage[0];
    if (h) *h = r->damage[3] - r->damage[1];
    return r->damage[2] > r->damage[0] && r->damage[3] > r->damage[1];
}

cui_renderer_iface cui_sw_iface(cui_sw_renderer *r) {
    cui_renderer_iface i;
    memset(&i, 0, sizeof i);
    i.user = r;
    i.texture_create = cui__sw_tex_create;
    i.texture_update = cui__sw_tex_update;
    i.texture_destroy = cui__sw_tex_destroy;
    return i;
}

/* ---- shading ---- */

static inline float cui__sd_rrect(float px, float py, float hw, float hh, float tl, float tr, float br, float bl) {
    float r = px < 0 ? (py < 0 ? tl : bl) : (py < 0 ? tr : br);
    float m = hw < hh ? hw : hh;
    if (r > m) r = m;
    float qx = fabsf(px) - hw + r, qy = fabsf(py) - hh + r;
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    float inside = qx > qy ? qx : qy;
    if (inside > 0) inside = 0;
    return inside + sqrtf(ox * ox + oy * oy) - r;
}

static inline float cui__erf(float x) {
    /* Abramowitz-Stegun 7.1.26 */
    float s = x < 0 ? -1.0f : 1.0f;
    x = fabsf(x);
    float t = 1.0f / (1.0f + 0.3275911f * x);
    float y = 1.0f - (((((1.061405429f * t - 1.453152027f) * t) + 1.421413741f) * t - 0.284496736f) * t + 0.254829592f) * t * expf(-x * x);
    return s * y;
}

static inline float cui__sat(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }

#if defined(_MSC_VER)
#define CUI__HOT_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define CUI__HOT_INLINE inline __attribute__((always_inline))
#else
#define CUI__HOT_INLINE inline
#endif

/* The 8x8 Bayer threshold of the cell at (u, v), from the bits of x ^ y and y: the same
 * arithmetic as the shader, so both renderers light the same cells. */
static inline float cui__sw_bayer(float u, float v) {
    unsigned x = (unsigned)(int)floorf(u) & 7u, y = (unsigned)(int)floorf(v) & 7u, a = x ^ y;
    unsigned m = ((a & 1u) << 5) | ((y & 1u) << 4) | ((a & 2u) << 2) | ((y & 2u) << 1) | ((a & 4u) >> 1) | ((y & 4u) >> 2);
    return ((float)m + 0.5f) / 64.0f;
}

/* Shadow falloff 0.5 * (1 - erf(z)) over the z a shadow uses (-4 to 2.8, outside it the
 * value is 1 or ignored), as a table read with linear interpolation: within 2e-6 of the
 * formula, so at most a rare one-step difference in a pixel, at a fraction of the cost. */
#define CUI__SHADOW_N 1024
#define CUI__SHADOW_Z0 (-4.0f)
#define CUI__SHADOW_Z1 2.8f
static float cui__shadow_lut[CUI__SHADOW_N + 2];
static void cui__shadow_lut_init(void) {
    if (cui__shadow_lut[0] != 0) return;
    for (int i = CUI__SHADOW_N + 1; i >= 0; i--) {   /* entry 0 last: it marks the table done */
        float z = CUI__SHADOW_Z0 + (CUI__SHADOW_Z1 - CUI__SHADOW_Z0) * (float)i / CUI__SHADOW_N;
        cui__shadow_lut[i] = 0.5f * (1.0f - cui__erf(z));
    }
}
static inline float cui__shadow_falloff(float z) {
    if (z <= CUI__SHADOW_Z0) return 1.0f;
    float f = (z - CUI__SHADOW_Z0) * ((float)CUI__SHADOW_N / (CUI__SHADOW_Z1 - CUI__SHADOW_Z0));
    int i = (int)f;
    if (i >= CUI__SHADOW_N) return cui__shadow_lut[CUI__SHADOW_N];
    float t = f - (float)i;
    return cui__shadow_lut[i] + (cui__shadow_lut[i + 1] - cui__shadow_lut[i]) * t;
}

typedef struct { float r, g, b, a; } cui__px;  /* premultiplied */

static float cui__sample_r8(const cui__sw_tex *t, float u, float v) {
    float x = u * (float)t->w - 0.5f, y = v * (float)t->h - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - (float)x0, fy = y - (float)y0;
    int x1 = x0 + 1, y1 = y0 + 1;
    x0 = CUI_CLAMP(x0, 0, t->w - 1); y0 = CUI_CLAMP(y0, 0, t->h - 1);
    x1 = CUI_CLAMP(x1, 0, t->w - 1); y1 = CUI_CLAMP(y1, 0, t->h - 1);
    const uint8_t *d = t->data;
    float a = d[y0 * t->w + x0], b = d[y0 * t->w + x1], c = d[y1 * t->w + x0], e = d[y1 * t->w + x1];
    return ((a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + e * fx) * fy) / 255.0f;
}

static cui__px cui__sample_rgba(const cui__sw_tex *t, float u, float v) {
    float x = u * (float)t->w - 0.5f, y = v * (float)t->h - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - (float)x0, fy = y - (float)y0;
    int xs[2] = { x0, x0 + 1 }, ys[2] = { y0, y0 + 1 };
    for (int i = 0; i < 2; i++) {
        xs[i] = CUI_CLAMP(xs[i], 0, t->w - 1);
        ys[i] = CUI_CLAMP(ys[i], 0, t->h - 1);
    }
    float w[4] = { (1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy };
    cui__px o = { 0, 0, 0, 0 };
    for (int k = 0; k < 4; k++) {
        const uint8_t *p = t->data + ((size_t)ys[k >> 1] * (size_t)t->w + (size_t)xs[k & 1]) * 4;
        float a = p[3] / 255.0f;
        o.r += w[k] * p[0] / 255.0f * a;
        o.g += w[k] * p[1] / 255.0f * a;
        o.b += w[k] * p[2] / 255.0f * a;
        o.a += w[k] * a;
    }
    return o;
}

static inline uint8_t cui__blend_ch(float s, uint8_t d, float ia) {
    return (uint8_t)(cui__sat(s + (d / 255.0f) * ia) * 255.0f + 0.5f);
}

/* inlined: it runs once per drawn pixel that is not a plain fill */
static CUI__HOT_INLINE void cui__blend(uint8_t *p, cui__px s, bool bgra) {
    if (s.a <= 0.0005f) return;
    if (s.a >= 0.9995f) {
        int ri = bgra ? 2 : 0, bi = bgra ? 0 : 2;
        p[ri] = (uint8_t)(cui__sat(s.r) * 255.0f + 0.5f); p[1] = (uint8_t)(cui__sat(s.g) * 255.0f + 0.5f);
        p[bi] = (uint8_t)(cui__sat(s.b) * 255.0f + 0.5f); p[3] = 255;
        return;
    }
    float ia = 1.0f - s.a;
    int ri = bgra ? 2 : 0, bi = bgra ? 0 : 2;
    p[ri] = cui__blend_ch(s.r, p[ri], ia);
    p[1] = cui__blend_ch(s.g, p[1], ia);
    p[bi] = cui__blend_ch(s.b, p[bi], ia);
    p[3] = cui__blend_ch(s.a, p[3], ia);
}

static CUI__HOT_INLINE void cui__fill32_fast(uint8_t *p, int n, uint32_t col32) {
#if CUI__SW_SSE2
    if (n >= 4) {
        __m128i v = _mm_set1_epi32((int)col32);
        while (n >= 4) {
            _mm_storeu_si128((__m128i *)(void *)p, v);
            p += 16;
            n -= 4;
        }
    }
#endif
    for (int k = 0; k < n; k++) memcpy(p + (size_t)k * 4, &col32, 4);   /* any alignment, and the buffer may be bytes */
}

/* One color over a run of pixels. A long run looks each channel up in a table built from the
 * same arithmetic as cui__blend (with one color, a channel's result depends only on the byte
 * underneath), so the output is identical. The table is built once per quad. */
typedef struct { cui__px o; bool ok; uint8_t t[4][256]; } cui__blend_lut;
static void cui__blend_run(uint8_t *p, int n, cui__px o, bool bgra, cui__blend_lut *lut) {
    if (o.a <= 0.0005f) return;
    if (n < 96 || o.a >= 0.9995f) { for (int k = 0; k < n; k++) cui__blend(p + (size_t)k * 4, o, bgra); return; }
    int ri = bgra ? 2 : 0, bi = bgra ? 0 : 2;
    if (!lut->ok || memcmp(&lut->o, &o, sizeof o) != 0) {
        float ia = 1.0f - o.a;
        for (int v = 0; v < 256; v++) {
            lut->t[ri][v] = cui__blend_ch(o.r, (uint8_t)v, ia);
            lut->t[1][v] = cui__blend_ch(o.g, (uint8_t)v, ia);
            lut->t[bi][v] = cui__blend_ch(o.b, (uint8_t)v, ia);
            lut->t[3][v] = cui__blend_ch(o.a, (uint8_t)v, ia);
        }
        lut->o = o; lut->ok = true;
    }
    for (int k = 0; k < n; k++, p += 4) {
        p[0] = lut->t[0][p[0]]; p[1] = lut->t[1][p[1]]; p[2] = lut->t[2][p[2]]; p[3] = lut->t[3][p[3]];
    }
}

static void cui__raster_tri(const cui__sw_job *job, const cui_vertex *a, const cui_vertex *b, const cui_vertex *c,
                            const cui__sw_tex *tex, int cx0, int cy0, int cx1, int cy1) {
    float area = (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
    if (fabsf(area) < 1e-8f) return;
    float minx = CUI_MIN(a->x, CUI_MIN(b->x, c->x)), maxx = CUI_MAX(a->x, CUI_MAX(b->x, c->x));
    float miny = CUI_MIN(a->y, CUI_MIN(b->y, c->y)), maxy = CUI_MAX(a->y, CUI_MAX(b->y, c->y));
    int x0 = CUI_MAX(cx0, (int)floorf(minx)), x1 = CUI_MIN(cx1, (int)ceilf(maxx));
    int y0 = CUI_MAX(cy0, (int)floorf(miny)), y1 = CUI_MIN(cy1, (int)ceilf(maxy));
    if (x0 >= x1 || y0 >= y1) return;
    float inv = 1.0f / area;
    /* top-left fill rule: a pixel on an edge shared by two triangles is
     * drawn by exactly one of them, so translucent meshes have no seams */
    float sgn = area > 0 ? 1.0f : -1.0f;
    const cui_vertex *ev[3][2] = { { b, c }, { c, a }, { a, b } };
    bool tl[3];
    for (int e = 0; e < 3; e++) {
        float dx = (ev[e][1]->x - ev[e][0]->x) * sgn, dy = (ev[e][1]->y - ev[e][0]->y) * sgn;
        tl[e] = dy < 0 || (dy == 0 && dx > 0);
    }
    int mode = (int)(a->mode + 0.5f);
    bool bgra = job->fmt == CUI_SW_BGRA;
    /* flat attributes come from the first vertex */
    float hw = a->hw, hh = a->hh, rtl = a->r_tl, rtr = a->r_tr, rbr = a->r_br, rbl = a->r_bl, bw = a->border;
    float bcr = a->border_color.r / 255.0f, bcg = a->border_color.g / 255.0f, bcb = a->border_color.b / 255.0f, bca = a->border_color.a / 255.0f;
    bool flat_color = memcmp(&a->color, &b->color, 4) == 0 && memcmp(&a->color, &c->color, 4) == 0;
    const cui_vertex *tv[3] = { a, b, c };
    for (int y = y0; y < y1; y++) {
        float py = (float)y + 0.5f;
        uint8_t *row = job->pixels + (size_t)y * (size_t)job->stride;
        /* horizontal span of the triangle on this row */
        float sx0 = 1e30f, sx1 = -1e30f;
        for (int e = 0; e < 3; e++) {
            const cui_vertex *p0 = tv[e], *p1 = tv[(e + 1) % 3];
            float ya = p0->y, yb = p1->y;
            if ((py < ya && py < yb) || (py > ya && py > yb)) continue;
            float xi = (yb == ya) ? p0->x : p0->x + (p1->x - p0->x) * (py - ya) / (yb - ya);
            if (yb == ya) { sx0 = CUI_MIN(sx0, CUI_MIN(p0->x, p1->x)); sx1 = CUI_MAX(sx1, CUI_MAX(p0->x, p1->x)); continue; }
            sx0 = CUI_MIN(sx0, xi); sx1 = CUI_MAX(sx1, xi);
        }
        if (sx1 < sx0) continue;
        int rx0 = CUI_MAX(x0, (int)floorf(sx0) - 1), rx1 = CUI_MIN(x1, (int)ceilf(sx1) + 1);
        for (int x = rx0; x < rx1; x++) {
            float px = (float)x + 0.5f;
            float e0 = (b->x - px) * (c->y - py) - (b->y - py) * (c->x - px);
            float e1 = (c->x - px) * (a->y - py) - (c->y - py) * (a->x - px);
            float e2 = (a->x - px) * (b->y - py) - (a->y - py) * (b->x - px);
            float w0 = e0 * inv, w1 = e1 * inv, w2 = e2 * inv;
            if (w0 < 0 || w1 < 0 || w2 < 0) continue;
            if ((w0 == 0 && !tl[0]) || (w1 == 0 && !tl[1]) || (w2 == 0 && !tl[2])) continue;
            float cr, cg, cb, ca;
            if (flat_color) {
                cr = a->color.r / 255.0f; cg = a->color.g / 255.0f; cb = a->color.b / 255.0f; ca = a->color.a / 255.0f;
            } else {
                cr = (a->color.r * w0 + b->color.r * w1 + c->color.r * w2) / 255.0f;
                cg = (a->color.g * w0 + b->color.g * w1 + c->color.g * w2) / 255.0f;
                cb = (a->color.b * w0 + b->color.b * w1 + c->color.b * w2) / 255.0f;
                ca = (a->color.a * w0 + b->color.a * w1 + c->color.a * w2) / 255.0f;
            }
            cui__px o;
            if (mode == CUI_SHADE_SOLID) {
                o.r = cr * ca; o.g = cg * ca; o.b = cb * ca; o.a = ca;
            } else if (mode == CUI_SHADE_TEXT) {
                float u = a->u * w0 + b->u * w1 + c->u * w2, v = a->v * w0 + b->v * w1 + c->v * w2;
                float cov = tex && tex->fmt == CUI_TEXTURE_R8 ? cui__sample_r8(tex, u, v) : 1.0f;
                float al = ca * cov;
                o.r = cr * al; o.g = cg * al; o.b = cb * al; o.a = al;
            } else {
                float lx = a->lx * w0 + b->lx * w1 + c->lx * w2, ly = a->ly * w0 + b->ly * w1 + c->ly * w2;
                float d = cui__sd_rrect(lx, ly, hw, hh, rtl, rtr, rbr, rbl);
                if (mode == CUI_SHADE_RRECT) {
                    float outer = cui__sat(0.5f - d);
                    if (outer <= 0) continue;
                    float inner = bw > 0 ? cui__sat(0.5f - (d + bw)) : outer;
                    float fa = ca * inner, ba = bca * (outer - inner);
                    o.r = cr * fa + bcr * ba; o.g = cg * fa + bcg * ba; o.b = cb * fa + bcb * ba; o.a = fa + ba;
                } else if (mode == CUI_SHADE_SHADOW) {
                    float sigma = bw > 0.01f ? bw : 0.01f;
                    float z = d / (sigma * 1.41421356f);
                    if (z > CUI__SHADOW_Z1) continue;
                    float al = ca * cui__shadow_falloff(z);
                    o.r = cr * al; o.g = cg * al; o.b = cb * al; o.a = al;
                } else if (mode == CUI_SHADE_DITHER) {
                    /* color alpha is the density, border the floor, border color the dot */
                    float cov = cui__sat(0.5f - d);
                    if (cov <= 0) continue;
                    float t = cui__sw_bayer(a->u * w0 + b->u * w1 + c->u * w2, a->v * w0 + b->v * w1 + c->v * w2);
                    if (t < bw || t >= ca) continue;
                    float k = bca * cov;
                    o.r = bcr * k; o.g = bcg * k; o.b = bcb * k; o.a = k;
                } else { /* image */
                    float cov = cui__sat(0.5f - d);
                    if (cov <= 0) continue;
                    float u = a->u * w0 + b->u * w1 + c->u * w2, v = a->v * w0 + b->v * w1 + c->v * w2;
                    cui__px t = tex && tex->fmt == CUI_TEXTURE_RGBA8 ? cui__sample_rgba(tex, u, v) : (cui__px){ 1, 1, 1, 1 };
                    float k = ca * cov;
                    o.r = t.r * cr * k; o.g = t.g * cg * k; o.b = t.b * cb * k; o.a = t.a * k;
                }
            }
            cui__blend(row + (size_t)x * 4, o, bgra);
        }
    }
}


/* Fast path for axis aligned quads (almost everything CUI draws): no
 * barycentrics, linear local coordinates and early outs for the interior of
 * rounded rectangles. Returns false when the quad does not qualify. */
static bool cui__raster_quad(const cui__sw_job *job, const cui_vertex *v0, const cui_vertex *v1, const cui_vertex *v2,
                             const cui_vertex *v3, const cui__sw_tex *tex, int cx0, int cy0, int cx1, int cy1) {
    if (v0->y != v1->y || v1->x != v2->x || v2->y != v3->y || v3->x != v0->x) return false;
    if (v0->x >= v1->x || v0->y >= v3->y) return false;
    if (memcmp(&v0->color, &v1->color, 4) != 0 || memcmp(&v2->color, &v3->color, 4) != 0) return false;
    int mode = (int)(v0->mode + 0.5f);
    if (mode == CUI_SHADE_DITHER) return false;   /* the triangle path has the cell lookup */
    float qx0 = v0->x, qy0 = v0->y, qx1 = v1->x, qy1 = v3->y;
    int x0 = CUI_MAX(cx0, (int)ceilf(qx0 - 0.5f)), x1 = CUI_MIN(cx1, (int)ceilf(qx1 - 0.5f));
    int y0 = CUI_MAX(cy0, (int)ceilf(qy0 - 0.5f)), y1 = CUI_MIN(cy1, (int)ceilf(qy1 - 0.5f));
    if (x0 >= x1 || y0 >= y1) return true;
    bool bgra = job->fmt == CUI_SW_BGRA;
    int ri = bgra ? 2 : 0, bi = bgra ? 0 : 2;
    float qh = qy1 - qy0, qw = qx1 - qx0;
    bool gradient = memcmp(&v0->color, &v3->color, 4) != 0;
    float hw = v0->hw, hh = v0->hh, bw = v0->border;
    float rmax = CUI_MAX(CUI_MAX(v0->r_tl, v0->r_tr), CUI_MAX(v0->r_br, v0->r_bl));
    rmax = CUI_MIN(rmax, CUI_MIN(hw, hh));
    float bcr = v0->border_color.r / 255.0f, bcg = v0->border_color.g / 255.0f, bcb = v0->border_color.b / 255.0f, bca = v0->border_color.a / 255.0f;
    float du = (v1->u - v0->u) / qw, dv = (v3->v - v0->v) / qh;
    bool text_exact = mode == CUI_SHADE_TEXT && tex && fabsf(du * (float)tex->w - 1.0f) < 0.001f && fabsf(dv * (float)tex->h - 1.0f) < 0.001f;
    cui__blend_lut lut;
    lut.ok = false;
    float lx_off = v0->lx + 0.5f - qx0;
    for (int y = y0; y < y1; y++) {
        float py = (float)y + 0.5f;
        float ty = (py - qy0) / qh;
        float cr, cg, cb, ca;
        if (gradient) {
            cr = (v0->color.r + (v3->color.r - v0->color.r) * ty) / 255.0f;
            cg = (v0->color.g + (v3->color.g - v0->color.g) * ty) / 255.0f;
            cb = (v0->color.b + (v3->color.b - v0->color.b) * ty) / 255.0f;
            ca = (v0->color.a + (v3->color.a - v0->color.a) * ty) / 255.0f;
        } else {
            cr = v0->color.r / 255.0f; cg = v0->color.g / 255.0f; cb = v0->color.b / 255.0f; ca = v0->color.a / 255.0f;
        }
        uint8_t opaque[4];
        opaque[ri] = (uint8_t)(cr * 255.0f + 0.5f); opaque[1] = (uint8_t)(cg * 255.0f + 0.5f);
        opaque[bi] = (uint8_t)(cb * 255.0f + 0.5f); opaque[3] = 255;
        float ly = v0->ly + (py - qy0);
        float ay = fabsf(ly);
        uint8_t *row = job->pixels + (size_t)y * (size_t)job->stride;
        if (mode == CUI_SHADE_TEXT) {
            float vv = v0->v + (py - qy0) * dv;
            int tyi = (int)(vv * (float)(tex ? tex->h : 1));
            for (int x = x0; x < x1; x++) {
                float px = (float)x + 0.5f;
                float cov;
                if (!tex || tex->fmt != CUI_TEXTURE_R8) cov = 1.0f;
                else if (text_exact) {
                    int txi = (int)((v0->u + (px - qx0) * du) * (float)tex->w);
                    if (txi < 0 || txi >= tex->w || tyi < 0 || tyi >= tex->h) continue;
                    uint8_t t = tex->data[(size_t)tyi * (size_t)tex->w + (size_t)txi];
                    if (!t) continue;
                    cov = t / 255.0f;
                } else cov = cui__sample_r8(tex, v0->u + (px - qx0) * du, vv);
                float al = ca * cov;
                cui__px o = { cr * al, cg * al, cb * al, al };
                cui__blend(row + (size_t)x * 4, o, bgra);
            }
            continue;
        }
        /* The inside of a rounded rectangle (or all of a solid) is one color: find it with the
         * same test the loop below uses (it is one interval, found by walking in from both ends)
         * and do it in one go: fill it when opaque, skip it when clear (a border-only box),
         * blend one color over it otherwise. The loop does the edges. */
        int sx0 = x1, sx1 = x1;
        if (mode == CUI_SHADE_SOLID || mode == CUI_SHADE_RRECT || mode == CUI_SHADE_SHADOW) {
            if (mode == CUI_SHADE_SOLID) { sx0 = x0; sx1 = x1; }
            else {
                /* a rounded rectangle: inside its border; a shadow: four blur widths inside the
                 * shape, where erf is exactly -1 in float and the shadow is the plain color */
                float inset = mode == CUI_SHADE_SHADOW ? 4.0f * 1.41421356f * (bw > 0.01f ? bw : 0.01f) : bw + 0.5f;
                if (ay <= hh - inset) {
                    float lim = (ay <= hh - inset - rmax) ? (hw - inset) : (hw - inset - rmax);
                    if (lim >= 0.0f) {
                        int a = CUI_MAX(x0, (int)ceilf(-lim - lx_off));
                        int b = CUI_MIN(x1, (int)floorf(lim - lx_off) + 1);
                        while (a < b && fabsf((float)a + lx_off) > lim) a++;
                        while (b > a && fabsf((float)(b - 1) + lx_off) > lim) b--;
                        if (a < b) { sx0 = a; sx1 = b; }
                    }
                }
            }
            if (sx0 < sx1) {
                uint8_t *p = row + (size_t)sx0 * 4;
                int n = sx1 - sx0;
                uint32_t col32;
                memcpy(&col32, opaque, 4);
                if (ca >= 0.999f && mode != CUI_SHADE_SHADOW) {
                    cui__fill32_fast(p, n, col32);
                } else if (ca > 0.0005f) cui__blend_run(p, n, (cui__px){ cr * ca, cg * ca, cb * ca, ca }, bgra, &lut);
            }
        }
        for (int x = x0; x < x1; x++) {
            if (x == sx0) { x = sx1 - 1; continue; }   /* filled above */
            float px = (float)x + 0.5f;
            float lx = v0->lx + (px - qx0);
            cui__px o;
            if (mode == CUI_SHADE_SOLID) {
                if (ca >= 0.999f) { memcpy(row + (size_t)x * 4, opaque, 4); continue; }
                o.r = cr * ca; o.g = cg * ca; o.b = cb * ca; o.a = ca;
            } else if (mode == CUI_SHADE_RRECT) {
                float ax = fabsf(lx);
                float inset = bw + 0.5f;
                bool deep = (ax <= hw - inset - rmax && ay <= hh - inset) || (ax <= hw - inset && ay <= hh - inset - rmax);
                if (deep) {
                    if (ca >= 0.999f) { memcpy(row + (size_t)x * 4, opaque, 4); continue; }
                    if (ca <= 0.0005f) continue;
                    o.r = cr * ca; o.g = cg * ca; o.b = cb * ca; o.a = ca;
                } else {
                    float d = cui__sd_rrect(lx, ly, hw, hh, v0->r_tl, v0->r_tr, v0->r_br, v0->r_bl);
                    float outer = cui__sat(0.5f - d);
                    if (outer <= 0) continue;
                    float inner = bw > 0 ? cui__sat(0.5f - (d + bw)) : outer;
                    float fa = ca * inner, ba = bca * (outer - inner);
                    o.r = cr * fa + bcr * ba; o.g = cg * fa + bcg * ba; o.b = cb * fa + bcb * ba; o.a = fa + ba;
                }
            } else if (mode == CUI_SHADE_SHADOW) {
                float d = cui__sd_rrect(lx, ly, hw, hh, v0->r_tl, v0->r_tr, v0->r_br, v0->r_bl);
                float sigma = bw > 0.01f ? bw : 0.01f;
                float z = d / (sigma * 1.41421356f);
                if (z > 2.8f) continue;
                float al = ca * cui__shadow_falloff(z);
                o.r = cr * al; o.g = cg * al; o.b = cb * al; o.a = al;
            } else {
                float d = cui__sd_rrect(lx, ly, hw, hh, v0->r_tl, v0->r_tr, v0->r_br, v0->r_bl);
                float cov = cui__sat(0.5f - d);
                if (cov <= 0) continue;
                float u = v0->u + (px - qx0) * du, vv = v0->v + (py - qy0) * dv;
                cui__px t = tex && tex->fmt == CUI_TEXTURE_RGBA8 ? cui__sample_rgba(tex, u, vv) : (cui__px){ 1, 1, 1, 1 };
                float k = ca * cov;
                o.r = t.r * cr * k; o.g = t.g * cg * k; o.b = t.b * cb * k; o.a = t.a * k;
            }
            cui__blend(row + (size_t)x * 4, o, bgra);
        }
    }
    return true;
}

static void cui__sw_run(cui__sw_job *job) {
    const cui_draw_data *dd = job->dd;
    if (job->items) {
        int jx0 = job->x0, jy0 = job->y0, jx1 = job->x1, jy1 = job->y1;
        for (int i = 0; i < job->item_count; i++) {
            const cui__sw_item *it = &job->items[i];
            if (it->y1 <= jy0 || it->y0 >= jy1 || it->x1 <= jx0 || it->x0 >= jx1) continue;
            int bx0 = CUI_MAX(it->cx0, jx0), by0 = CUI_MAX(it->cy0, jy0);
            int bx1 = CUI_MIN(it->cx1, jx1), by1 = CUI_MIN(it->cy1, jy1);
            if (bx0 >= bx1 || by0 >= by1) continue;
            const uint32_t *ix = dd->indices + it->idx_off;
            if (it->is_quad) {
                const cui_vertex *q = &dd->vertices[ix[0]];
                if (cui__raster_quad(job, &q[0], &q[1], &q[2], &q[3], it->tex, bx0, by0, bx1, by1)) continue;
                cui__raster_tri(job, &dd->vertices[ix[0]], &dd->vertices[ix[1]], &dd->vertices[ix[2]], it->tex, bx0, by0, bx1, by1);
                cui__raster_tri(job, &dd->vertices[ix[3]], &dd->vertices[ix[4]], &dd->vertices[ix[5]], it->tex, bx0, by0, bx1, by1);
                continue;
            }
            cui__raster_tri(job, &dd->vertices[ix[0]], &dd->vertices[ix[1]], &dd->vertices[ix[2]], it->tex, bx0, by0, bx1, by1);
        }
        return;
    }
    cui_sw_renderer *r = job->r;
    for (int ci = 0; ci < dd->command_count; ci++) {
        const cui_draw_cmd *cmd = &dd->commands[ci];
        int cx0 = CUI_MAX(job->x0, (int)floorf(cmd->clip.x));
        int cy0 = CUI_MAX(job->y0, (int)floorf(cmd->clip.y));
        int cx1 = CUI_MIN(job->x1, (int)ceilf(cmd->clip.x + cmd->clip.w));
        int cy1 = CUI_MIN(job->y1, (int)ceilf(cmd->clip.y + cmd->clip.h));
        if (cx0 >= cx1 || cy0 >= cy1) continue;
        cui_texture tid = cmd->texture ? cmd->texture : dd->font_atlas;
        int slot = (int)tid - 1;
        const cui__sw_tex *tex = (slot >= 0 && slot < r->tex_count && r->tex[slot].used) ? &r->tex[slot] : NULL;
        for (uint32_t k = 0; k + 2 < cmd->index_count; k += 3) {
            const uint32_t *ix = dd->indices + cmd->index_offset + k;
            if (k + 5 < cmd->index_count && ix[3] == ix[0] && ix[4] == ix[2] && ix[1] == ix[0] + 1 && ix[2] == ix[0] + 2 && ix[5] == ix[0] + 3) {
                const cui_vertex *q = &dd->vertices[ix[0]];
                if (q[0].y == q[1].y && q[1].x == q[2].x && q[2].y == q[3].y && q[3].x == q[0].x && q[0].x < q[1].x && q[0].y < q[3].y) {
                    if (q[1].x <= (float)cx0 || q[0].x >= (float)cx1 || q[3].y <= (float)cy0 || q[0].y >= (float)cy1) { k += 3; continue; }
                }
                if (cui__raster_quad(job, &q[0], &q[1], &q[2], &q[3], tex, cx0, cy0, cx1, cy1)) { k += 3; continue; }
            }
            cui__raster_tri(job, &dd->vertices[ix[0]], &dd->vertices[ix[1]], &dd->vertices[ix[2]], tex, cx0, cy0, cx1, cy1);
        }
    }
}

#if CUI__SW_POOL
static void cui__sw_run_strips(cui__sw_pool *pool, const cui__sw_job *base, int strip_h, int total_strips) {
    cui__sw_job job = *base;
    int base_y0 = base->y0, base_y1 = base->y1;
    for (;;) {
#if defined(_WIN32)
        int idx = (int)(InterlockedIncrement(&pool->next_strip) - 1);
#else
        int idx = __sync_fetch_and_add(&pool->next_strip, 1);
#endif
        if (idx >= total_strips) break;
        job.y0 = base_y0 + idx * strip_h;
        job.y1 = CUI_MIN(base_y1, job.y0 + strip_h);
        if (job.y0 < job.y1) cui__sw_run(&job);
    }
}

static void cui__sw_pool_worker(cui__sw_pool *pool, int slot) {
#if defined(_WIN32)
    for (;;) {
        WaitForSingleObject(pool->work_ev[slot], INFINITE);
        if (InterlockedCompareExchange(&pool->shutdown, 0, 0) != 0) break;
        cui__sw_job base = pool->base_job;
        int strip_h = pool->strip_h;
        int total_strips = pool->total_strips;
        cui__sw_run_strips(pool, &base, strip_h, total_strips);
        if (InterlockedDecrement(&pool->remaining) == 0) SetEvent(pool->done_ev);
    }
#else
    uint64_t seen = 0;
    for (;;) {
        pthread_mutex_lock(&pool->lock);
        while (!pool->shutdown && pool->slot_gen[slot] == seen)
            pthread_cond_wait(&pool->work_cv[slot], &pool->lock);
        if (pool->shutdown) { pthread_mutex_unlock(&pool->lock); break; }
        seen = pool->slot_gen[slot];
        cui__sw_job base = pool->base_job;
        int strip_h = pool->strip_h;
        int total_strips = pool->total_strips;
        pthread_mutex_unlock(&pool->lock);
        cui__sw_run_strips(pool, &base, strip_h, total_strips);
        pthread_mutex_lock(&pool->lock);
        if (--pool->remaining == 0) pthread_cond_signal(&pool->done_cv);
        pthread_mutex_unlock(&pool->lock);
    }
#endif
}

#if defined(_WIN32)
static DWORD WINAPI cui__sw_thread(LPVOID p) {
    cui__sw_pool_arg *a = p;
    cui__sw_pool_worker(a->pool, a->slot);
    return 0;
}
#else
static void *cui__sw_thread(void *p) {
    cui__sw_pool_arg *a = p;
    cui__sw_pool_worker(a->pool, a->slot);
    return NULL;
}
#endif

static void cui__sw_pool_destroy(cui_sw_renderer *r) {
    cui__sw_pool *pool = r ? r->pool : NULL;
    if (!pool) return;
#if defined(_WIN32)
    InterlockedExchange(&pool->shutdown, 1);
    for (int i = 1; i <= pool->workers; i++) SetEvent(pool->work_ev[i]);
    if (pool->workers > 0) {
        WaitForMultipleObjects((DWORD)pool->workers, pool->handles + 1, TRUE, INFINITE);
        for (int i = 1; i <= pool->workers; i++) CloseHandle(pool->handles[i]);
    }
    for (int i = 1; i < 32; i++) {
        if (pool->work_ev[i]) CloseHandle(pool->work_ev[i]);
    }
    if (pool->done_ev) CloseHandle(pool->done_ev);
#else
    pthread_mutex_lock(&pool->lock);
    pool->shutdown = true;
    for (int i = 1; i <= pool->workers; i++) pthread_cond_signal(&pool->work_cv[i]);
    pthread_mutex_unlock(&pool->lock);
    for (int i = 1; i <= pool->workers; i++) pthread_join(pool->handles[i], NULL);
    for (int i = 1; i <= pool->cond_count; i++) pthread_cond_destroy(&pool->work_cv[i]);
    pthread_cond_destroy(&pool->done_cv);
    pthread_mutex_destroy(&pool->lock);
#endif
    free(pool);
    r->pool = NULL;
}

static cui__sw_pool *cui__sw_pool_ensure(cui_sw_renderer *r, int want_workers) {
    if (r->pool && r->pool->asked >= want_workers) return r->pool;   /* also when fewer threads could be made: no retry every frame */
    cui__sw_pool_destroy(r);
    if (want_workers < 1) return NULL;
    if (want_workers > 31) want_workers = 31;
    cui__sw_pool *pool = calloc(1, sizeof *pool);
    if (!pool) return NULL;
    pool->asked = want_workers;
#if defined(_WIN32)
    pool->done_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!pool->done_ev) { free(pool); return NULL; }
    for (int i = 1; i <= want_workers; i++) {
        pool->work_ev[i] = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (!pool->work_ev[i]) break;
        pool->args[i].pool = pool;
        pool->args[i].slot = i;
        HANDLE h = CreateThread(NULL, 0, cui__sw_thread, &pool->args[i], 0, NULL);
        if (!h) {
            CloseHandle(pool->work_ev[i]);
            pool->work_ev[i] = NULL;
            break;
        }
        pool->handles[i] = h;
        pool->workers = i;
    }
#else
    if (pthread_mutex_init(&pool->lock, NULL) != 0) { free(pool); return NULL; }
    while (pool->cond_count < want_workers && pthread_cond_init(&pool->work_cv[pool->cond_count + 1], NULL) == 0) pool->cond_count++;
    want_workers = pool->cond_count;
    if (pthread_cond_init(&pool->done_cv, NULL) != 0) {
        for (int i = 1; i <= pool->cond_count; i++) pthread_cond_destroy(&pool->work_cv[i]);
        pthread_mutex_destroy(&pool->lock); free(pool); return NULL;
    }
    for (int i = 1; i <= want_workers; i++) {
        pool->args[i].pool = pool;
        pool->args[i].slot = i;
        if (pthread_create(&pool->handles[i], NULL, cui__sw_thread, &pool->args[i]) != 0) break;
        pool->workers = i;
    }
#endif
    r->pool = pool;   /* kept even with no workers: the caller then paints alone */
    return pool;
}

/* hands the strips of one rectangle to nworkers workers and paints its share on the caller */
static void cui__sw_pool_paint(cui__sw_pool *pool, const cui__sw_job *base_job, int nworkers, int strip_h, int total_strips) {
#if defined(_WIN32)
    pool->base_job = *base_job;
    pool->strip_h = strip_h;
    pool->total_strips = total_strips;
    pool->next_strip = 0;
    InterlockedExchange(&pool->remaining, nworkers);
    for (int i = 1; i <= nworkers; i++) SetEvent(pool->work_ev[i]);
    cui__sw_run_strips(pool, base_job, strip_h, total_strips);
    WaitForSingleObject(pool->done_ev, INFINITE);
#else
    pthread_mutex_lock(&pool->lock);
    pool->base_job = *base_job;
    pool->strip_h = strip_h;
    pool->total_strips = total_strips;
    pool->next_strip = 0;
    for (int i = 1; i <= nworkers; i++) {
        pool->slot_gen[i]++;
        pthread_cond_signal(&pool->work_cv[i]);
    }
    pool->remaining = nworkers;
    pthread_mutex_unlock(&pool->lock);
    cui__sw_run_strips(pool, base_job, strip_h, total_strips);
    pthread_mutex_lock(&pool->lock);
    while (pool->remaining > 0) pthread_cond_wait(&pool->done_cv, &pool->lock);
    pthread_mutex_unlock(&pool->lock);
#endif
}
#else
static void cui__sw_pool_destroy(cui_sw_renderer *r) { (void)r; }
static cui__sw_pool *cui__sw_pool_ensure(cui_sw_renderer *r, int want_workers) { (void)r; (void)want_workers; return NULL; }
static void cui__sw_pool_paint(cui__sw_pool *pool, const cui__sw_job *base_job, int nworkers, int strip_h, int total_strips) {
    cui__sw_job job = *base_job;
    (void)pool; (void)nworkers; (void)strip_h; (void)total_strips;
    cui__sw_run(&job);
}
#endif

/* paints one rectangle of the frame, split in bands over persistent threads */
static void cui__sw_paint_rect(cui_sw_renderer *r, const cui_draw_data *dd, void *pixels, int width, int height, int stride, cui_sw_format fmt,
                               int x0, int y0, int x1, int y1) {
    cui_color cc = dd->clear_color;
    /* The destination is premultiplied, so a translucent clear is too. */
    uint8_t a = cc.a;
    uint8_t cr = (uint8_t)((cc.r * a + 127) / 255);
    uint8_t cg = (uint8_t)((cc.g * a + 127) / 255);
    uint8_t cb = (uint8_t)((cc.b * a + 127) / 255);
    uint8_t c4[4] = { cr, cg, cb, a };
    if (fmt == CUI_SW_BGRA) { c4[0] = cb; c4[2] = cr; }
    uint32_t col32;
    memcpy(&col32, c4, 4);
    for (int y = y0; y < y1; y++) {
        uint8_t *row = (uint8_t *)pixels + (size_t)y * (size_t)stride + (size_t)x0 * 4;
        cui__fill32_fast(row, x1 - x0, col32);
    }
    int h = y1 - y0;
    size_t area = (size_t)(x1 - x0) * (size_t)h;
    int threads = r->threads;
    if (h < 48 || dd->index_count < 120 || area < 65536) {
        threads = 1;
    } else {
        int by_area = (int)((area + 49151) / 65536);
        if (by_area < 1) by_area = 1;
        if (threads > by_area) threads = by_area;
        if (threads > h / 24) threads = CUI_MAX(1, h / 24);
    }
    if (threads <= 1) {
        cui__sw_job job = { dd, r, pixels, width, height, stride, fmt, x0, y0, x1, y1, NULL, 0 };
        cui__sw_run(&job);
        return;
    }
    /* Pre-cull primitives intersecting [x0..x1, y0..y1] once so worker bands do not rescan dead geometry */
    int item_count = 0;
    bool items_oom = false;
    for (int ci = 0; ci < dd->command_count; ci++) {
        const cui_draw_cmd *cmd = &dd->commands[ci];
        int cx0 = CUI_MAX(x0, (int)floorf(cmd->clip.x));
        int cy0 = CUI_MAX(y0, (int)floorf(cmd->clip.y));
        int cx1 = CUI_MIN(x1, (int)ceilf(cmd->clip.x + cmd->clip.w));
        int cy1 = CUI_MIN(y1, (int)ceilf(cmd->clip.y + cmd->clip.h));
        if (cx0 >= cx1 || cy0 >= cy1) continue;
        cui_texture tid = cmd->texture ? cmd->texture : dd->font_atlas;
        int slot = (int)tid - 1;
        const cui__sw_tex *tex = (slot >= 0 && slot < r->tex_count && r->tex[slot].used) ? &r->tex[slot] : NULL;
        for (uint32_t k = 0; k + 2 < cmd->index_count; k += 3) {
            const uint32_t *ix = dd->indices + cmd->index_offset + k;
            bool is_quad = (k + 5 < cmd->index_count && ix[3] == ix[0] && ix[4] == ix[2] &&
                            ix[1] == ix[0] + 1 && ix[2] == ix[0] + 2 && ix[5] == ix[0] + 3);
            int px0, py0, px1, py1;
            if (is_quad) {
                const cui_vertex *q = &dd->vertices[ix[0]];
                if (q[0].y == q[1].y && q[1].x == q[2].x && q[2].y == q[3].y && q[3].x == q[0].x && q[0].x < q[1].x && q[0].y < q[3].y) {
                    px0 = (int)floorf(q[0].x); py0 = (int)floorf(q[0].y);
                    px1 = (int)ceilf(q[1].x);  py1 = (int)ceilf(q[3].y);
                } else {
                    float fx0 = CUI_MIN(CUI_MIN(q[0].x, q[1].x), CUI_MIN(q[2].x, q[3].x));
                    float fx1 = CUI_MAX(CUI_MAX(q[0].x, q[1].x), CUI_MAX(q[2].x, q[3].x));
                    float fy0 = CUI_MIN(CUI_MIN(q[0].y, q[1].y), CUI_MIN(q[2].y, q[3].y));
                    float fy1 = CUI_MAX(CUI_MAX(q[0].y, q[1].y), CUI_MAX(q[2].y, q[3].y));
                    px0 = (int)floorf(fx0); py0 = (int)floorf(fy0);
                    px1 = (int)ceilf(fx1);  py1 = (int)ceilf(fy1);
                }
            } else {
                const cui_vertex *ta = &dd->vertices[ix[0]], *tb = &dd->vertices[ix[1]], *tc = &dd->vertices[ix[2]];
                float fx0 = CUI_MIN(ta->x, CUI_MIN(tb->x, tc->x)), fx1 = CUI_MAX(ta->x, CUI_MAX(tb->x, tc->x));
                float fy0 = CUI_MIN(ta->y, CUI_MIN(tb->y, tc->y)), fy1 = CUI_MAX(ta->y, CUI_MAX(tb->y, tc->y));
                px0 = (int)floorf(fx0); py0 = (int)floorf(fy0);
                px1 = (int)ceilf(fx1);  py1 = (int)ceilf(fy1);
            }
            if (px1 <= cx0 || px0 >= cx1 || py1 <= cy0 || py0 >= cy1) {
                if (is_quad) k += 3;
                continue;
            }
            if (item_count >= r->items_cap) {
                int ncap = r->items_cap ? r->items_cap * 2 : 512;
                cui__sw_item *np = realloc(r->items, (size_t)ncap * sizeof(cui__sw_item));
                if (!np) { items_oom = true; break; }
                r->items = np;
                r->items_cap = ncap;
            }
            r->items[item_count++] = (cui__sw_item){
                CUI_MAX(px0, cx0), CUI_MAX(py0, cy0), CUI_MIN(px1, cx1), CUI_MIN(py1, cy1),
                cx0, cy0, cx1, cy1, tex, cmd->index_offset + k, is_quad
            };
            if (is_quad) k += 3;
        }
        if (items_oom) break;
    }
    if (items_oom) {
        cui__sw_job job = { dd, r, pixels, width, height, stride, fmt, x0, y0, x1, y1, NULL, 0 };
        cui__sw_run(&job);
        return;
    }
    if (item_count == 0) return;

    int max_workers = r->threads > 1 ? r->threads - 1 : 0;
    cui__sw_pool *pool = cui__sw_pool_ensure(r, max_workers);
    if (!pool || pool->workers <= 0 || item_count < 16) {
        cui__sw_job job = { dd, r, pixels, width, height, stride, fmt, x0, y0, x1, y1, r->items, item_count };
        cui__sw_run(&job);
        return;
    }
    int strip_h = CUI_MAX(16, CUI_MIN(32, h / (threads * 2)));
    int total_strips = (h + strip_h - 1) / strip_h;
    if (threads > total_strips) threads = total_strips;
    if (threads > pool->workers + 1) threads = pool->workers + 1;
    cui__sw_job base_job = { dd, r, pixels, width, height, stride, fmt, x0, y0, x1, y1, r->items, item_count };
    if (threads <= 1) {
        cui__sw_run(&base_job);
        return;
    }
    cui__sw_pool_paint(pool, &base_job, threads - 1, strip_h, total_strips);
}

static inline uint64_t cui__sw_mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h * 0xFF51AFD7ED558CCDull;
}
static uint64_t cui__sw_hash_bytes(const void *p, size_t n, uint64_t h) {
    const uint8_t *b = p;
    while (n >= 8) { uint64_t v; memcpy(&v, b, 8); h = cui__sw_mix(h, v); b += 8; n -= 8; }
    while (n--) h = cui__sw_mix(h, *b++);
    return h;
}
static inline uint64_t cui__sw_pack2f(float a, float b) {
    uint64_t v;
    float f[2] = { a, b };
    memcpy(&v, f, 8);
    return v;
}
static inline uint64_t cui__sw_word(const unsigned char *p, size_t i) {
    uint64_t v;
    memcpy(&v, p + 8 * i, 8);
    return v;
}
static uint64_t cui__sw_hash_quad(const cui_vertex q[4], uint64_t seed) {
    if (q[0].y == q[1].y && q[1].x == q[2].x && q[2].y == q[3].y && q[3].x == q[0].x) {
        int mode = (int)(q[0].mode + 0.5f);
        if (mode == CUI_SHADE_TEXT && memcmp(&q[0].color, &q[1].color, 4) == 0 &&
            memcmp(&q[0].color, &q[2].color, 4) == 0 && memcmp(&q[0].color, &q[3].color, 4) == 0) {
            uint64_t c0 = 0;
            memcpy(&c0, &q[0].color, 4);
            uint64_t h = cui__sw_mix(seed, cui__sw_pack2f(q[0].x, q[0].y));
            h = cui__sw_mix(h, cui__sw_pack2f(q[2].x, q[2].y));
            for (int i = 0; i < 4; i++) h = cui__sw_mix(h, cui__sw_pack2f(q[i].u, q[i].v));   /* the quad path reads q[1].u and q[3].v, the triangle path all four */
            return cui__sw_mix(h, c0 | (0x54ull << 32));
        }
        if (mode == CUI_SHADE_SOLID && memcmp(&q[0].color, &q[1].color, 4) == 0 &&
            memcmp(&q[2].color, &q[3].color, 4) == 0) {
            uint32_t ca = 0, cb = 0;
            memcpy(&ca, &q[0].color, 4);
            memcpy(&cb, &q[3].color, 4);
            uint64_t h = cui__sw_mix(seed ^ 0x53ull, cui__sw_pack2f(q[0].x, q[0].y));
            h = cui__sw_mix(h, cui__sw_pack2f(q[2].x, q[2].y));
            return cui__sw_mix(h, (uint64_t)ca | ((uint64_t)cb << 32));
        }
    }
    const unsigned char *u = (const unsigned char *)q;
    size_t nwords = (4 * sizeof(cui_vertex)) / 8;
    uint64_t h0 = seed, h1 = seed ^ 0x9E3779B97F4A7C15ull;
    uint64_t h2 = seed ^ 0xBF58476D1CE4E5B9ull, h3 = seed ^ 0x94D049BB133111EBull;
    size_t tail = nwords & 3u;
    size_t base = nwords - tail;
    for (size_t i = 0; i < base; i += 4) {
        h0 = cui__sw_mix(h0, cui__sw_word(u, i + 0));
        h1 = cui__sw_mix(h1, cui__sw_word(u, i + 1));
        h2 = cui__sw_mix(h2, cui__sw_word(u, i + 2));
        h3 = cui__sw_mix(h3, cui__sw_word(u, i + 3));
    }
    uint64_t h = cui__sw_mix(cui__sw_mix(h0, h1), cui__sw_mix(h2, h3));
    for (size_t j = 0; j < tail; j++) h = cui__sw_mix(h, cui__sw_word(u, base + j));
    return h;
}

static inline bool cui__sw_prim_is_quad(const cui_draw_cmd *cmd, uint32_t k, const uint32_t *ix) {
    return k + 5 < cmd->index_count && ix[3] == ix[0] && ix[4] == ix[2] &&
           ix[1] == ix[0] + 1 && ix[2] == ix[0] + 2 && ix[5] == ix[0] + 3;
}

static void cui__sw_prim_bounds(const cui_vertex *verts, const uint32_t *ix, bool is_quad, float *fx0, float *fy0, float *fx1, float *fy1) {
    int count = is_quad ? 4 : 3;
    const cui_vertex *v0 = &verts[ix[0]];
    float x0 = v0->x, x1 = v0->x, y0 = v0->y, y1 = v0->y;
    for (int i = 1; i < count; i++) {
        const cui_vertex *v = is_quad ? &v0[i] : &verts[ix[i]];
        if (v->x < x0) x0 = v->x;
        if (v->x > x1) x1 = v->x;
        if (v->y < y0) y0 = v->y;
        if (v->y > y1) y1 = v->y;
    }
    *fx0 = x0; *fy0 = y0; *fx1 = x1; *fy1 = y1;
}

static uint64_t cui__sw_hash_prim(const cui_vertex *verts, const uint32_t *ix, bool is_quad, uint64_t seed) {
    if (is_quad) return cui__sw_hash_quad(&verts[ix[0]], seed);
    uint64_t h = cui__sw_hash_bytes(&verts[ix[0]], sizeof verts[0], seed);
    h = cui__sw_hash_bytes(&verts[ix[1]], sizeof verts[0], h);
    return cui__sw_hash_bytes(&verts[ix[2]], sizeof verts[0], h);
}

/* each tile's hash: everything drawn over it, in order, with its clip and texture;
 * force marks tiles with a triangle sampling a texture part written since last frame */
static void cui__sw_tile_hashes(cui_sw_renderer *r, const cui_draw_data *dd, uint64_t *tiles, uint8_t *force, int width, int height, int tw, int th) {
    uint64_t seed = cui__sw_hash_bytes(&dd->clear_color, sizeof dd->clear_color, 1469598103934665603ull);
    for (int i = 0; i < tw * th; i++) { tiles[i] = seed; force[i] = 0; }
    for (int ci = 0; ci < dd->command_count; ci++) {
        const cui_draw_cmd *cmd = &dd->commands[ci];
        float clx0 = CUI_MAX(0.0f, cmd->clip.x), cly0 = CUI_MAX(0.0f, cmd->clip.y);
        float clx1 = CUI_MIN((float)width, cmd->clip.x + cmd->clip.w);
        float cly1 = CUI_MIN((float)height, cmd->clip.y + cmd->clip.h);
        if (clx1 <= clx0 || cly1 <= cly0) continue;
        cui_texture tid = cmd->texture ? cmd->texture : dd->font_atlas;
        uint64_t ch = cui__sw_hash_bytes(&cmd->clip, sizeof cmd->clip, (uint64_t)tid + 7);
        int cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;
        float tw_px = 1, th_px = 1;
        bool tex_changed = false;
        for (int k = 0; k < r->nchanged; k++)
            if (r->changed[k].t == tid) {
                int slot = (int)tid - 1;
                if (slot >= 0 && slot < r->tex_count && r->tex[slot].used) { tw_px = (float)r->tex[slot].w; th_px = (float)r->tex[slot].h; }
                cx0 = r->changed[k].x0; cy0 = r->changed[k].y0; cx1 = r->changed[k].x1; cy1 = r->changed[k].y1;
                tex_changed = true;
                break;
            }
        for (uint32_t k = 0; k + 2 < cmd->index_count; k += 3) {
            const uint32_t *ix = dd->indices + cmd->index_offset + k;
            bool is_quad = cui__sw_prim_is_quad(cmd, k, ix);
            float x0, y0, x1, y1;
            cui__sw_prim_bounds(dd->vertices, ix, is_quad, &x0, &y0, &x1, &y1);
            x0 = CUI_MAX(x0, clx0); y0 = CUI_MAX(y0, cly0);
            x1 = CUI_MIN(x1, clx1); y1 = CUI_MIN(y1, cly1);
            if (x1 > x0 && y1 > y0) {
                uint64_t h = cui__sw_hash_prim(dd->vertices, ix, is_quad, ch);
                bool forced = false;
                if (tex_changed) {
                    int vc = is_quad ? 4 : 3;
                    const cui_vertex *v0 = &dd->vertices[ix[0]];
                    float u0 = v0->u, u1 = v0->u, v0t = v0->v, v1t = v0->v;
                    for (int vi = 1; vi < vc; vi++) {
                        const cui_vertex *v = is_quad ? &v0[vi] : &dd->vertices[ix[vi]];
                        if (v->u < u0) u0 = v->u;
                        if (v->u > u1) u1 = v->u;
                        if (v->v < v0t) v0t = v->v;
                        if (v->v > v1t) v1t = v->v;
                    }
                    u0 *= tw_px; u1 *= tw_px; v0t *= th_px; v1t *= th_px;
                    forced = u1 >= (float)cx0 - 1 && u0 <= (float)cx1 + 1 && v1t >= (float)cy0 - 1 && v0t <= (float)cy1 + 1;
                }
                int tx0 = CUI_MAX(0, (int)floorf(x0 - 1) / CUI__SW_TILE), ty0 = CUI_MAX(0, (int)floorf(y0 - 1) / CUI__SW_TILE);
                int tx1 = CUI_MIN(tw - 1, (int)ceilf(x1 + 1) / CUI__SW_TILE), ty1 = CUI_MIN(th - 1, (int)ceilf(y1 + 1) / CUI__SW_TILE);
                for (int ty = ty0; ty <= ty1; ty++)
                    for (int tx = tx0; tx <= tx1; tx++) {
                        tiles[ty * tw + tx] = cui__sw_mix(tiles[ty * tw + tx], h);
                        if (forced) force[ty * tw + tx] = 1;
                    }
            }
            if (is_quad) k += 3;
        }
    }
}

static bool cui__sw_cmd_clip(const cui_draw_cmd *cmd, int sx0, int sy0, int sx1, int sy1, float *cx0, float *cy0, float *cx1, float *cy1) {
    if (cmd->index_count == 0) return false;
    float x0 = (float)CUI_MAX(sx0, (int)floorf(cmd->clip.x));
    float y0 = (float)CUI_MAX(sy0, (int)floorf(cmd->clip.y));
    float x1 = (float)CUI_MIN(sx1, (int)ceilf(cmd->clip.x + cmd->clip.w));
    float y1 = (float)CUI_MIN(sy1, (int)ceilf(cmd->clip.y + cmd->clip.h));
    if (x1 <= x0 || y1 <= y0) return false;
    *cx0 = x0; *cy0 = y0; *cx1 = x1; *cy1 = y1;
    return true;
}

static bool cui__sw_cmd_range_overlaps_empty(const cui_draw_data *dd, int first, int last, int sx0, int sy0, int sx1, int sy1) {
    for (int ci = first; ci < last; ci++) {
        const cui_draw_cmd *cmd = &dd->commands[ci];
        float cx0, cy0, cx1, cy1;
        if (!cui__sw_cmd_clip(cmd, sx0, sy0, sx1, sy1, &cx0, &cy0, &cx1, &cy1)) continue;
        for (uint32_t k = 0; k + 2 < cmd->index_count; k += 3) {
            const uint32_t *ix = dd->indices + cmd->index_offset + k;
            float fx0, fy0, fx1, fy1;
            cui__sw_prim_bounds(dd->vertices, ix, false, &fx0, &fy0, &fx1, &fy1);
            if (fx1 > cx0 && fx0 < cx1 && fy1 > cy0 && fy0 < cy1) return false;
        }
    }
    return true;
}

/* Verify that commands strictly before cmd_first paint only uniform opaque/clear background
 * across (sx0..sx1, sy0..sy1), trimming rounded-card corners safely when possible. */
static bool cui__sw_clip_uniform_bg(const cui_draw_data *dd, int cmd_first, int *sx0, int *sy0, int *sx1, int *sy1, uint64_t *out_bg_hash) {
    uint64_t bh = cui__sw_hash_bytes(&dd->clear_color, sizeof dd->clear_color, 1469598103934665603ull);
    for (int ci = 0; ci < cmd_first; ci++) {
        const cui_draw_cmd *cmd = &dd->commands[ci];
        float cx0, cy0, cx1, cy1;
        if (!cui__sw_cmd_clip(cmd, *sx0, *sy0, *sx1, *sy1, &cx0, &cy0, &cx1, &cy1)) continue;
        for (uint32_t k = 0; k + 2 < cmd->index_count; k += 3) {
            const uint32_t *ix = dd->indices + cmd->index_offset + k;
            bool is_quad = cui__sw_prim_is_quad(cmd, k, ix);
            float fx0, fy0, fx1, fy1;
            cui__sw_prim_bounds(dd->vertices, ix, is_quad, &fx0, &fy0, &fx1, &fy1);
            if (fx1 <= cx0 || fx0 >= cx1 || fy1 <= cy0 || fy0 >= cy1) {
                if (is_quad) k += 3;
                continue;
            }
            if (!is_quad) return false;
            const cui_vertex *q = &dd->vertices[ix[0]];
            if (!(q[0].y == q[1].y && q[1].x == q[2].x && q[2].y == q[3].y && q[3].x == q[0].x && q[0].x < q[1].x && q[0].y < q[3].y))
                return false;
            int mode = (int)(q[0].mode + 0.5f);
            if (mode != CUI_SHADE_SOLID && mode != CUI_SHADE_RRECT) return false;
            for (int vi = 1; vi < 4; vi++)
                if (memcmp(&q[0].color, &q[vi].color, 4) != 0) return false;
            /* Partial-rect hairlines (<=2px adjacent edge from fractional rounding) trim safely. */
            if (!(fx0 <= cx0 + 2.0f && fx1 >= cx1 - 2.0f && fy0 <= cy0 + 2.0f && fy1 >= cy1 - 2.0f)) return false;
            if (fx0 > cx0) { *sx0 = (int)ceilf(fx0); if (*sx0 >= *sx1) return false; }
            if (fx1 < cx1) { *sx1 = (int)floorf(fx1); if (*sx1 <= *sx0) return false; }
            if (fy0 > cy0) { *sy0 = (int)ceilf(fy0); if (*sy0 >= *sy1) return false; }
            if (fy1 < cy1) { *sy1 = (int)floorf(fy1); if (*sy1 <= *sy0) return false; }
            if (cmd->clip.x > (float)*sx0 || cmd->clip.x + cmd->clip.w < (float)*sx1 ||
                cmd->clip.y > (float)*sy0 || cmd->clip.y + cmd->clip.h < (float)*sy1) return false;
            if (mode == CUI_SHADE_RRECT) {
                float rmax = CUI_MAX(CUI_MAX(q[0].r_tl, q[0].r_tr), CUI_MAX(q[0].r_br, q[0].r_bl));
                float inset = q[0].border > 0.0f ? q[0].border + 1.0f : 1.0f;
                float qcx = q[0].x - q[0].lx, qcy = q[0].y - q[0].ly;
                float bx = CUI_MAX(fabsf(((float)*sx0 + 0.5f) - qcx), fabsf(((float)*sx1 - 0.5f) - qcx));
                float by = CUI_MAX(fabsf(((float)*sy0 + 0.5f) - qcy), fabsf(((float)*sy1 - 0.5f) - qcy));
                bool deep = (bx <= q[0].hw - inset - rmax && by <= q[0].hh - inset) ||
                            (bx <= q[0].hw - inset && by <= q[0].hh - inset - rmax);
                if (!deep) {
                    if (bx <= q[0].hw - inset && by <= q[0].hh - inset) {
                        int flat_y0 = (int)ceilf(qcy - (q[0].hh - inset - rmax));
                        int flat_y1 = (int)floorf(qcy + (q[0].hh - inset - rmax));
                        if (*sy0 < flat_y0) *sy0 = flat_y0;
                        if (*sy1 > flat_y1) *sy1 = flat_y1;
                        if (*sy1 - *sy0 <= 64) return false;
                    } else {
                        return false;
                    }
                }
            }
            if (!cui__sw_cmd_clip(cmd, *sx0, *sy0, *sx1, *sy1, &cx0, &cy0, &cx1, &cy1)) return false;
            uint32_t col32 = 0;
            memcpy(&col32, &q[0].color, 4);
            bh = cui__sw_mix(bh, col32);
            k += 3;
        }
    }
    if (out_bg_hash) *out_bg_hash = bh;
    return true;
}

static cui__sw_scroll_cache *cui__sw_find_scroll_cache(cui_sw_renderer *r, cui_id id) {
    for (int i = 0; i < CUI__MAX_SCROLL_BLITS; i++) {
        if (r->scroll_caches[i].valid && r->scroll_caches[i].id == id) return &r->scroll_caches[i];
    }
    for (int i = 0; i < CUI__MAX_SCROLL_BLITS; i++) {
        if (!r->scroll_caches[i].valid) return &r->scroll_caches[i];
    }
    for (int i = 0; i < CUI__MAX_SCROLL_BLITS; i++) {
        if (r->scroll_caches[i].last_frame != r->frame_seq) return &r->scroll_caches[i];
    }
    return NULL;
}

static bool cui__sw_try_scroll_blit(
    cui_sw_renderer *r,
    cui__sw_scroll_cache *sc,
    const cui_draw_data *dd,
    const cui_scroll_blit *sb,
    void *pixels, int width, int height, int stride, cui_sw_format fmt,
    int out_box[4]
) {
    int sx0 = CUI_MAX(0, sb->x0), sy0 = CUI_MAX(0, sb->y0);
    int sx1 = CUI_MIN(width, sb->x1), sy1 = CUI_MIN(height, sb->y1);
    int vw = sx1 - sx0, vh = sy1 - sy0;
    if (vw <= 32 || vh <= 64 || sb->dy_px <= -(vh - 32) || sb->dy_px >= (vh - 32)) { sc->valid = false; return false; }
    if (sb->cmd_first < 0 || sb->cmd_last > dd->command_count || sb->cmd_first >= sb->cmd_last) { sc->valid = false; return false; }
    uint64_t bg_hash = 0;
    if (!cui__sw_clip_uniform_bg(dd, sb->cmd_first, &sx0, &sy0, &sx1, &sy1, &bg_hash)) { sc->valid = false; return false; }
    vw = sx1 - sx0;
    vh = sy1 - sy0;
    if (vw <= 32 || vh <= 64 || sb->dy_px <= -(vh - 32) || sb->dy_px >= (vh - 32)) { sc->valid = false; return false; }
    if (!cui__sw_cmd_range_overlaps_empty(dd, sb->cmd_last, dd->command_count, sx0, sy0, sx1, sy1)) { sc->valid = false; return false; }

    int64_t sy0_s = (int64_t)sb->scroll_y_px;
    int64_t sy1_s = sy0_s + (int64_t)vh - 1;
    int64_t bmin = (sy0_s - (sy0_s < 0 ? 31 : 0)) / 32;
    int64_t bmax = (sy1_s - (sy1_s < 0 ? 31 : 0)) / 32;
    int64_t bcount64 = bmax - bmin + 1;
    if (bcount64 <= 0 || bcount64 > 256) { sc->valid = false; return false; }
    int bcount = (int)bcount64;

    uint64_t cur_buckets[256];
    uint64_t bseed = 1469598103934665603ull;
    for (int i = 0; i < bcount; i++) cur_buckets[i] = bseed;

    static const uint32_t seq_ix[3] = { 0, 1, 2 };
    double dy_shift = (double)sb->scroll_y_px;
    for (int ci = sb->cmd_first; ci < sb->cmd_last; ci++) {
        const cui_draw_cmd *cmd = &dd->commands[ci];
        float clx0 = CUI_MAX((float)sx0, cmd->clip.x), cly0 = CUI_MAX((float)sy0, cmd->clip.y);
        float clx1 = CUI_MIN((float)sx1, cmd->clip.x + cmd->clip.w), cly1 = CUI_MIN((float)sy1, cmd->clip.y + cmd->clip.h);
        if (clx1 <= clx0 || cly1 <= cly0) continue;
        cui_texture tid = cmd->texture ? cmd->texture : dd->font_atlas;
        uint64_t cmask = (cmd->clip.y > (float)sy0 ? 1ull : 0ull) | (cmd->clip.y + cmd->clip.h < (float)sy1 ? 2ull : 0ull);
        double ky0 = (cmask & 1ull) ? (double)llround(((double)cly0 - (double)sy0 + dy_shift) * 65536.0) : 0.0;
        double ky1 = (cmask & 2ull) ? (double)llround(((double)cly1 - (double)sy0 + dy_shift) * 65536.0) : 0.0;
        double ckey[4] = { (double)clx0, (double)clx1, ky0, ky1 };
        uint64_t ch = cui__sw_hash_bytes(ckey, sizeof ckey, ((uint64_t)tid * 0xFF51AFD7ED558CCDull) ^ cmask);
        for (uint32_t k = 0; k + 2 < cmd->index_count; k += 3) {
            const uint32_t *ix = dd->indices + cmd->index_offset + k;
            bool is_quad = cui__sw_prim_is_quad(cmd, k, ix);
            float x0, y0, x1, y1;
            cui__sw_prim_bounds(dd->vertices, ix, is_quad, &x0, &y0, &x1, &y1);
            float vx0 = CUI_MAX(x0, clx0), vx1 = CUI_MIN(x1, clx1);
            float vy0 = CUI_MAX(y0, cly0), vy1 = CUI_MIN(y1, cly1);
            if (vx1 > vx0 && vy1 > vy0) {
                const cui_vertex *v0 = &dd->vertices[ix[0]];
                cui_vertex pv[4];
                int vc = is_quad ? 4 : 3;
                uint64_t ph = ch;
                for (int vi = 0; vi < vc; vi++) {
                    pv[vi] = is_quad ? v0[vi] : dd->vertices[ix[vi]];
                    ph = cui__sw_mix(ph, (uint64_t)llround(((double)pv[vi].y + dy_shift) * 65536.0));
                    pv[vi].y = 0.0f;
                }
                uint64_t h = cui__sw_hash_prim(pv, seq_ix, is_quad, ph);
                int64_t qb0 = (int64_t)floor(((double)vy0 - (double)sy0 + dy_shift - 1.0) / 32.0);
                int64_t qb1 = (int64_t)floor(((double)vy1 - (double)sy0 + dy_shift + 1.0) / 32.0);
                if (qb0 < bmin) qb0 = bmin;
                if (qb1 > bmax) qb1 = bmax;
                for (int64_t b = qb0; b <= qb1; b++)
                    cur_buckets[(int)(b - bmin)] = cui__sw_mix(cur_buckets[(int)(b - bmin)], h);
            }
            if (is_quad) k += 3;
        }
    }

    bool can_blit = sc->valid &&
                    sb->dy_px != 0 &&
                    sc->id == sb->id &&
                    sc->last_frame == r->frame_seq - 1 &&
                    (int64_t)sc->scroll_y_px == (int64_t)sb->scroll_y_px - (int64_t)sb->dy_px &&
                    sc->bg_hash == bg_hash &&
                    sc->x0 == sx0 && sc->y0 == sy0 && sc->x1 == sx1 && sc->y1 == sy1;
    bool blitted = false;
    if (can_blit) {
        int dy = sb->dy_px;
        size_t row_bytes = (size_t)vw * 4;
        if (dy > 0) {
            for (int y = sy0; y < sy1 - dy; y++) {
                uint8_t *dst = (uint8_t *)pixels + (size_t)y * (size_t)stride + (size_t)sx0 * 4;
                const uint8_t *src = (const uint8_t *)pixels + (size_t)(y + dy) * (size_t)stride + (size_t)sx0 * 4;
                memmove(dst, src, row_bytes);
            }
        } else {
            int ady = -dy;
            for (int y = sy1 - 1; y >= sy0 + ady; y--) {
                uint8_t *dst = (uint8_t *)pixels + (size_t)y * (size_t)stride + (size_t)sx0 * 4;
                const uint8_t *src = (const uint8_t *)pixels + (size_t)(y - ady) * (size_t)stride + (size_t)sx0 * 4;
                memmove(dst, src, row_bytes);
            }
        }

        uint8_t dirty[256];
        memset(dirty, 0, (size_t)bcount);
        for (int bi = 0; bi < bcount; bi++) {
            int64_t b = bmin + bi;
            int64_t bs0 = (int64_t)sy0 + b * 32 - (int64_t)sb->scroll_y_px;
            int64_t bs1 = bs0 + 32;
            bool in_prev = (dy > 0)
                ? (b >= sc->bmin && b < sc->bmin + (int64_t)sc->bcount - 1)
                : (b >= sc->bmin + 1 && b < sc->bmin + (int64_t)sc->bcount);
            bool exposed = (dy > 0) ? (bs1 > (int64_t)sy1 - dy - 2) : (bs0 < (int64_t)sy0 - dy + 2);
            if (exposed || !in_prev || cur_buckets[bi] != sc->buckets[(int)(b - sc->bmin)]) dirty[bi] = 1;
        }
        int bi = 0;
        while (bi < bcount) {
            if (!dirty[bi]) { bi++; continue; }
            int bj = bi;
            while (bj + 1 < bcount && (dirty[bj + 1] || (bj + 2 < bcount && dirty[bj + 2]))) bj++;
            int ry0 = CUI_MAX(sy0, (int)((int64_t)sy0 + (bmin + bi) * 32 - (int64_t)sb->scroll_y_px - 2));
            int ry1 = CUI_MIN(sy1, (int)((int64_t)sy0 + (bmin + bj + 1) * 32 - (int64_t)sb->scroll_y_px + 2));
            if (ry1 > ry0) cui__sw_paint_rect(r, dd, pixels, width, height, stride, fmt, sx0, ry0, sx1, ry1);
            bi = bj + 1;
        }

        out_box[0] = sx0; out_box[1] = sy0; out_box[2] = sx1; out_box[3] = sy1;
        cui__sw_add_damage(r, sx0, sy0, sx1, sy1);
        blitted = true;
    }

    if (bcount > sc->cap) {
        uint64_t *nb = realloc(sc->buckets, (size_t)bcount * sizeof(uint64_t));
        if (!nb) { sc->valid = false; return blitted; }
        sc->buckets = nb;
        sc->cap = bcount;
    }
    sc->valid = true;
    sc->id = sb->id;
    sc->last_frame = r->frame_seq;
    sc->x0 = sx0; sc->y0 = sy0; sc->x1 = sx1; sc->y1 = sy1;
    sc->scroll_y_px = sb->scroll_y_px;
    sc->bmin = bmin; sc->bcount = bcount;
    sc->bg_hash = bg_hash;
    memcpy(sc->buckets, cur_buckets, (size_t)bcount * sizeof(uint64_t));
    return blitted;
}

/** Paints the entire screenshot without changing the window's incremental render state. */
void cui__sw_render_screenshot(cui_sw_renderer *r, const cui_draw_data *dd, void *rgba, int stride) {
    int width = dd->width_px, height = dd->height_px;
    if (!r || width <= 0 || height <= 0) return;
    cui__sw_paint_rect(r, dd, rgba, width, height, stride, CUI_SW_RGBA, 0, 0, width, height);
}

void cui_sw_render(cui_sw_renderer *r, const cui_draw_data *dd, void *pixels, int width, int height, int stride, cui_sw_format fmt) {
    if (!r || !dd || !pixels) return;
    if (!r->incremental) {
        r->nchanged = 0; r->changed_overflow = false;
        for (int i = 0; i < CUI__MAX_SCROLL_BLITS; i++) r->scroll_caches[i].valid = false;
        cui__sw_paint_rect(r, dd, pixels, width, height, stride, fmt, 0, 0, width, height);
        r->damage[0] = width; r->damage[1] = height; r->damage[2] = 0; r->damage[3] = 0;
        cui__sw_add_damage(r, 0, 0, width, height);
        return;
    }
    int tw = (width + CUI__SW_TILE - 1) / CUI__SW_TILE, th = (height + CUI__SW_TILE - 1) / CUI__SW_TILE;
    if (tw * th > r->tiles_cap) {
        free(r->tiles); free(r->prev); free(r->force);
        r->tiles_cap = tw * th;
        r->tiles = malloc(sizeof(uint64_t) * (size_t)r->tiles_cap);
        r->prev = malloc(sizeof(uint64_t) * (size_t)r->tiles_cap);
        r->force = malloc((size_t)r->tiles_cap);
        r->last_px = NULL;
        if (!r->tiles || !r->prev || !r->force) {
            free(r->tiles); free(r->prev); free(r->force); r->tiles = r->prev = NULL; r->force = NULL; r->tiles_cap = 0;
            r->incremental = false; cui_sw_render(r, dd, pixels, width, height, stride, fmt); return;
        }
    }
    r->frame_seq++;
    cui__sw_tile_hashes(r, dd, r->tiles, r->force, width, height, tw, th);
    bool full = pixels != r->last_px || width != r->last_w || height != r->last_h || stride != r->last_stride || fmt != r->last_fmt || r->changed_overflow;
    bool had_tex_change = r->nchanged > 0 || r->changed_overflow;
    r->last_px = pixels; r->last_w = width; r->last_h = height; r->last_stride = stride; r->last_fmt = fmt;
    r->nchanged = 0; r->changed_overflow = false;
    r->damage[0] = width; r->damage[1] = height; r->damage[2] = 0; r->damage[3] = 0;
    if (full) {
        for (int i = 0; i < CUI__MAX_SCROLL_BLITS; i++) r->scroll_caches[i].valid = false;
        cui__sw_paint_rect(r, dd, pixels, width, height, stride, fmt, 0, 0, width, height);
        cui__sw_add_damage(r, 0, 0, width, height);
    } else {
        if (!had_tex_change && dd->scroll_blits && dd->scroll_blit_count > 0) {
            int hn = CUI_MIN(dd->scroll_blit_count, CUI__MAX_SCROLL_BLITS);
            bool overlap[CUI__MAX_SCROLL_BLITS] = { false };
            for (int a = 0; a < hn; a++) {
                const cui_scroll_blit *ha = &dd->scroll_blits[a];
                for (int b = a + 1; b < hn; b++) {
                    const cui_scroll_blit *hb = &dd->scroll_blits[b];
                    if (ha->x0 < hb->x1 && ha->x1 > hb->x0 && ha->y0 < hb->y1 && ha->y1 > hb->y0)
                        overlap[a] = overlap[b] = true;
                }
            }
            int blit_boxes[CUI__MAX_SCROLL_BLITS][4] = { { 0 } };
            int bn = 0;
            for (int s = 0; s < hn; s++) {
                if (overlap[s]) continue;
                const cui_scroll_blit *sb = &dd->scroll_blits[s];
                cui__sw_scroll_cache *sc = cui__sw_find_scroll_cache(r, sb->id);
                if (sc && cui__sw_try_scroll_blit(r, sc, dd, sb, pixels, width, height, stride, fmt, blit_boxes[bn]))
                    bn++;
            }
            for (int i = 0; i < bn; i++) {
                int bx0 = blit_boxes[i][0], by0 = blit_boxes[i][1];
                int bx1 = blit_boxes[i][2], by1 = blit_boxes[i][3];
                int tx0 = bx0 / CUI__SW_TILE, tx1 = (bx1 - 1) / CUI__SW_TILE;
                int ty0 = by0 / CUI__SW_TILE, ty1 = (by1 - 1) / CUI__SW_TILE;
                int mx0 = tx0 * CUI__SW_TILE, my0 = ty0 * CUI__SW_TILE;
                int mx1 = CUI_MIN(width, (tx1 + 1) * CUI__SW_TILE);
                int my1 = CUI_MIN(height, (ty1 + 1) * CUI__SW_TILE);
                int fringe[4][4] = {
                    { mx0, my0, bx0, my1 }, { bx1, my0, mx1, my1 },
                    { bx0, my0, bx1, by0 }, { bx0, by1, bx1, my1 }
                };
                for (int fi = 0; fi < 4; fi++) {
                    if (fringe[fi][2] > fringe[fi][0] && fringe[fi][3] > fringe[fi][1]) {
                        cui__sw_paint_rect(r, dd, pixels, width, height, stride, fmt, fringe[fi][0], fringe[fi][1], fringe[fi][2], fringe[fi][3]);
                        cui__sw_add_damage(r, fringe[fi][0], fringe[fi][1], fringe[fi][2], fringe[fi][3]);
                    }
                }
                for (int ty = ty0; ty <= ty1; ty++) {
                    for (int tx = tx0; tx <= tx1; tx++) {
                        r->prev[ty * tw + tx] = r->tiles[ty * tw + tx];
                        r->force[ty * tw + tx] = 0;
                    }
                }
            }
        }
        /* Caches not refreshed on this exact render stay expired for future frames. */
        for (int i = 0; i < CUI__MAX_SCROLL_BLITS; i++) {
            if (r->scroll_caches[i].last_frame != r->frame_seq) r->scroll_caches[i].valid = false;
        }
        /* one span of changed tiles per tile row; rows with overlapping spans are joined */
        int rx0 = 0, rx1 = 0, ry0 = -1, ry1 = 0, dirty_tiles = 0;
        for (int ty = 0; ty <= th; ty++) {
            int a = -1, b = -1;
            if (ty < th) for (int tx = 0; tx < tw; tx++) if (r->tiles[ty * tw + tx] != r->prev[ty * tw + tx] || r->force[ty * tw + tx]) { if (a < 0) a = tx; b = tx; dirty_tiles++; }
            if (a >= 0 && ry0 >= 0 && a <= rx1 && b >= rx0 - 1) { rx0 = CUI_MIN(rx0, a); rx1 = CUI_MAX(rx1, b); ry1 = ty; continue; }
            if (ry0 >= 0) {   /* paint the rectangle so far */
                int x0 = rx0 * CUI__SW_TILE, y0 = ry0 * CUI__SW_TILE, x1 = CUI_MIN(width, (rx1 + 1) * CUI__SW_TILE), y1 = CUI_MIN(height, (ry1 + 1) * CUI__SW_TILE);
                cui__sw_paint_rect(r, dd, pixels, width, height, stride, fmt, x0, y0, x1, y1);
                cui__sw_add_damage(r, x0, y0, x1, y1);
                ry0 = -1;
            }
            if (a >= 0) { rx0 = a; rx1 = b; ry0 = ry1 = ty; }
        }
        (void)dirty_tiles;
    }
    uint64_t *t = r->prev; r->prev = r->tiles; r->tiles = t;
}

/* ---- PNG writer ---- */

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4996)
#endif
#include "../../third_party/stb_image_write.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

bool cui_write_png(const char *path, const void *rgba, int width, int height, int stride) {
    return stbi_write_png(path, width, height, 4, rgba, stride) != 0;
}
