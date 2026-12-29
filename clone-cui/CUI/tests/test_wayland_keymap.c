/* Wayland XKB keymap cache: verifies exact-byte lookup, identical-broadcast reuse,
 * two-entry LRU eviction, repeat-key cleanup, atomic state-creation failure,
 * oversize bypass and balanced refcounts without Wayland or xkbcommon headers. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

struct xkb_context { int id; };
struct xkb_keymap { int id; int refs; bool repeats_42; };
struct xkb_state { struct xkb_keymap *map; int live; };
enum { XKB_KEYMAP_FORMAT_TEXT_V1 = 1, XKB_KEYMAP_COMPILE_NO_FLAGS = 0 };

static struct {
    int compiles, state_creates, state_frees, fail_compile, fail_state;
    struct xkb_keymap maps[16];
    int map_used;
    struct xkb_state states[32];
    int state_used;
} xkb_stub;

static struct xkb_keymap *xkb_keymap_new_from_buffer(struct xkb_context *ctx, const char *buf,
        size_t len, int fmt, int flags) {
    CHECK(ctx != NULL && buf != NULL && len > 0 &&
          fmt == XKB_KEYMAP_FORMAT_TEXT_V1 && flags == XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (xkb_stub.fail_compile) return NULL;
    CHECK(xkb_stub.map_used < 16);
    if (xkb_stub.map_used >= 16) return NULL;
    struct xkb_keymap *m = &xkb_stub.maps[xkb_stub.map_used++];
    m->id = ++xkb_stub.compiles;
    m->refs = 1;
    m->repeats_42 = buf[0] != 'N';
    return m;
}

static struct xkb_keymap *xkb_keymap_ref(struct xkb_keymap *m) {
    CHECK(m != NULL && m->refs > 0);
    if (m) m->refs++;
    return m;
}

static void xkb_keymap_unref(struct xkb_keymap *m) {
    CHECK(m != NULL && m->refs > 0);
    if (m) m->refs--;
}

static struct xkb_state *xkb_state_new(struct xkb_keymap *m) {
    if (xkb_stub.fail_state) return NULL;
    CHECK(m != NULL && m->refs > 0 && xkb_stub.state_used < 32);
    if (!m || xkb_stub.state_used >= 32) return NULL;
    struct xkb_state *s = &xkb_stub.states[xkb_stub.state_used++];
    s->map = m;
    s->live = 1;
    xkb_stub.state_creates++;
    return s;
}

static void xkb_state_unref(struct xkb_state *s) {
    CHECK(s != NULL && s->live == 1);
    if (s) s->live = 0;
    xkb_stub.state_frees++;
}

static int xkb_keymap_key_repeats(struct xkb_keymap *m, uint32_t key) {
    return key == 42 ? (m->repeats_42 ? 1 : 0) : 1;
}

#include "../src/platform/cui_wayland_keymap.h"

static void exercise_keymap_cache(void) {
    struct xkb_context ctx = { 1 };
    cui__wl_keymap_cache cache = { { { 0 } }, 0 };
    struct xkb_keymap *cur_map = NULL;
    struct xkb_state *cur_state = NULL;
    uint32_t repeat_key = 42;
    const char *map_a = "R:layout-a";
    const char *map_b = "N:layout-b-norepeat";
    const char *map_c = "R:layout-c";
    const char *map_bad = "R:layout-invalid";

    /* 0) Empty or null inputs are ignored cleanly without compiling. */
    CHECK(!cui__wl_keymap_apply(&cache, NULL, &cur_map, &cur_state, &repeat_key, map_a, strlen(map_a)));
    CHECK(!cui__wl_keymap_apply(&cache, &ctx, &cur_map, &cur_state, &repeat_key, NULL, 10));
    CHECK(!cui__wl_keymap_apply(&cache, &ctx, &cur_map, &cur_state, &repeat_key, map_a, 0));
    CHECK(xkb_stub.compiles == 0 && cur_map == NULL && cur_state == NULL);

    /* 1) Initial compile populates slot 0 and creates state. */
    CHECK(cui__wl_keymap_apply(&cache, &ctx, &cur_map, &cur_state, &repeat_key, map_a, strlen(map_a)));
    CHECK(xkb_stub.compiles == 1 && xkb_stub.state_creates == 1 && repeat_key == 42);
    struct xkb_keymap *ma = cur_map;
    struct xkb_state *sa = cur_state;

    /* 2) Repeated identical broadcast hits cache, skips recompile and state churn. */
    CHECK(!cui__wl_keymap_apply(&cache, &ctx, &cur_map, &cur_state, &repeat_key, map_a, strlen(map_a)));
    CHECK(xkb_stub.compiles == 1 && xkb_stub.state_creates == 1 &&
          cur_map == ma && cur_state == sa && repeat_key == 42);

    /* 3) Changed map compiles once into slot 1, swaps state, clears non-repeating repeat_key. */
    CHECK(cui__wl_keymap_apply(&cache, &ctx, &cur_map, &cur_state, &repeat_key, map_b, strlen(map_b)));
    CHECK(xkb_stub.compiles == 2 && xkb_stub.state_creates == 2 && cur_map != ma && repeat_key == 0);
    struct xkb_keymap *mb = cur_map;

    /* 4) Alternating back to A and B hits cache both ways with 0 extra compiles. */
    repeat_key = 42;
    CHECK(cui__wl_keymap_apply(&cache, &ctx, &cur_map, &cur_state, &repeat_key, map_a, strlen(map_a)));
    CHECK(xkb_stub.compiles == 2 && cur_map == ma && repeat_key == 42);
    CHECK(cui__wl_keymap_apply(&cache, &ctx, &cur_map, &cur_state, &repeat_key, map_b, strlen(map_b)));
    CHECK(xkb_stub.compiles == 2 && cur_map == mb && repeat_key == 0);

    /* 5) State allocation failure preserves existing map and state atomically. */
    xkb_stub.fail_state = 1;
    struct xkb_state *before_fail = cur_state;
    CHECK(!cui__wl_keymap_apply(&cache, &ctx, &cur_map, &cur_state, &repeat_key, map_a, strlen(map_a)));
    CHECK(cur_map == mb && cur_state == before_fail && xkb_stub.compiles == 2);
    xkb_stub.fail_state = 0;

    /* 6) Compile failure preserves existing map, state and cached slots. */
    xkb_stub.fail_compile = 1;
    CHECK(!cui__wl_keymap_apply(&cache, &ctx, &cur_map, &cur_state, &repeat_key, map_bad, strlen(map_bad)));
    CHECK(cur_map == mb && cur_state == before_fail && xkb_stub.compiles == 2);
    xkb_stub.fail_compile = 0;

    /* 7) Third map evicts LRU slot (A), keeping currently active B cached. */
    CHECK(cui__wl_keymap_apply(&cache, &ctx, &cur_map, &cur_state, &repeat_key, map_c, strlen(map_c)));
    CHECK(xkb_stub.compiles == 3 && cur_map != ma && cur_map != mb);
    CHECK(cui__wl_keymap_apply(&cache, &ctx, &cur_map, &cur_state, &repeat_key, map_b, strlen(map_b)));
    CHECK(xkb_stub.compiles == 3 && cur_map == mb);

    /* 8) Oversize map (> 1 MiB) bypasses cache without crashing or evicting slots. */
    size_t big_len = CUI__WL_KEYMAP_CACHE_MAX + 16;
    char *big = malloc(big_len);
    CHECK(big != NULL);
    if (big) {
        memset(big, 'R', big_len);
        CHECK(cui__wl_keymap_apply(&cache, &ctx, &cur_map, &cur_state, &repeat_key, big, big_len));
        CHECK(xkb_stub.compiles == 4);
        free(big);
    }
    CHECK(cui__wl_keymap_apply(&cache, &ctx, &cur_map, &cur_state, &repeat_key, map_b, strlen(map_b)));
    CHECK(xkb_stub.compiles == 4 && cur_map == mb);

    /* 9) Teardown balances every keymap and state ref. */
    if (cur_state) xkb_state_unref(cur_state);
    if (cur_map) xkb_keymap_unref(cur_map);
    cui__wl_keymap_cache_free(&cache);
    for (int i = 0; i < xkb_stub.map_used; i++) CHECK(xkb_stub.maps[i].refs == 0);
    CHECK(xkb_stub.state_creates == xkb_stub.state_frees);
}

int main(void) {
    exercise_keymap_cache();
    printf("%s\n", g_fail ? "wayland_keymap: FAILED" : "wayland_keymap: all ok");
    return g_fail != 0;
}
