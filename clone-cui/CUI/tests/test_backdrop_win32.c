/* Win32 window backdrops: the DWM material behind the window and the per-pixel
 * alpha that lets it show through. The translucent mode changes only the
 * background alpha; the components stay opaque. Check the native window's
 * caption style, layered bounds, corner region and resize hit targets too.
 *   cui_test_backdrop_win32
 * The backdrop type is read back with DwmGetWindowAttribute; a system without it
 * reports -1 and the material checks allow that. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwmapi.h>
#include <objbase.h>
#include <cui/cui_app.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void expect(bool ok, const char *what) {
    printf("%s: %s\n", ok ? "ok" : "fail", what);
    if (!ok) failures++;
}

static int cui__backdrop_type(HWND hwnd) {
    int value = -1;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, 38 /* DWMWA_SYSTEMBACKDROP_TYPE */, &value, sizeof value))) return value;
    return -1;
}

static int cui__legacy_mica(HWND hwnd) {
    BOOL value = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, 1029 /* legacy Mica */, &value, sizeof value))) return value != FALSE;
    return -1;
}

static bool cui__is_layered(HWND hwnd) { return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) != 0; }
static bool cui__is_composed(HWND hwnd) { return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & 0x00200000L) != 0; }

static bool cui__step(cui_app *app) {
    if (!cui_app_frame(app)) return false;
    cui_ctx *ui = cui_app_ui(app);
    cui_label(ui, "backdrop test");
    cui_request_wakeup(ui, 0.02f);
    return true;
}

static void cui__settle(cui_app *app) {
    int n = 0;
    while (n++ < 10 && cui__step(app)) {}
}

/* The alpha of the frame's top-left background pixel, or -1 when it cannot be read. */
static int cui__frame_alpha(cui_app *app) {
    cui_vec2 size = cui_app_size(app);
    int w = (int)(size.x * cui_dpi_scale(cui_app_ui(app)) + 0.5f);
    int h = (int)(size.y * cui_dpi_scale(cui_app_ui(app)) + 0.5f);
    if (w <= 0 || h <= 0) return -1;
    uint8_t *pixels = malloc((size_t)w * (size_t)h * 4);
    if (!pixels) return -1;
    int alpha = cui_app_screenshot(app, pixels, w, h) ? pixels[3] : -1;
    free(pixels);
    return alpha;
}

static RECT cui__client_in_screen(HWND hwnd) {
    RECT r = {0};
    GetClientRect(hwnd, &r);
    MapWindowPoints(hwnd, NULL, (POINT *)&r, 2);
    return r;
}

static LRESULT cui__backdrop_hit(HWND hwnd, LONG x, LONG y) {
    return SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM((SHORT)x, (SHORT)y));
}

static void cui__check_layered_frame(HWND hwnd) {
    RECT client = cui__client_in_screen(hwnd), outer;
    expect(GetWindowRect(hwnd, &outer) && EqualRect(&client, &outer), "layered content fills the entire window");
    LONG x = (client.left + client.right) / 2, y = (client.top + client.bottom) / 2;
    expect(cui__backdrop_hit(hwnd, x, y) == HTCLIENT, "layered content hits as client");
    expect(cui__backdrop_hit(hwnd, x, client.top) == HTTOP &&
           cui__backdrop_hit(hwnd, x, client.bottom - 1) == HTBOTTOM &&
           cui__backdrop_hit(hwnd, client.left, y) == HTLEFT &&
           cui__backdrop_hit(hwnd, client.right - 1, y) == HTRIGHT, "all four layered edges still resize");

    HRGN clip = CreateRectRgn(0, 0, 0, 0);
    LONG w = client.right - client.left, h = client.bottom - client.top;
    expect(clip && GetWindowRgn(hwnd, clip) == COMPLEXREGION &&
           !PtInRegion(clip, 0, 0) && !PtInRegion(clip, w - 1, 0) &&
           !PtInRegion(clip, 0, h - 1) && !PtInRegion(clip, w - 1, h - 1) &&
           PtInRegion(clip, w / 2, 0) && PtInRegion(clip, w - 1, h / 2), "layered corners are clipped but the region reaches the straight edges");
    if (clip) DeleteObject(clip);
}

static void cui__check_composed_frame(HWND hwnd, bool custom) {
    RECT client = cui__client_in_screen(hwnd), outer;
    expect(cui__is_composed(hwnd) && !cui__is_layered(hwnd), "DirectComposition stays non-layered");
    if (GetWindowRect(hwnd, &outer)) {
        if (custom) {
            LONG x = (outer.left + outer.right) / 2, y = (outer.top + outer.bottom) / 2;
            expect(cui__backdrop_hit(hwnd, outer.left + 1, y) == HTLEFT &&
                   cui__backdrop_hit(hwnd, outer.right - 2, y) == HTRIGHT &&
                   cui__backdrop_hit(hwnd, x, outer.top + 1) == HTTOP &&
                   cui__backdrop_hit(hwnd, x, outer.bottom - 2) == HTBOTTOM &&
                   cui__backdrop_hit(hwnd, outer.left + 1, outer.top + 1) == HTTOPLEFT &&
                   cui__backdrop_hit(hwnd, outer.right - 2, outer.top + 1) == HTTOPRIGHT &&
                   cui__backdrop_hit(hwnd, outer.left + 1, outer.bottom - 2) == HTBOTTOMLEFT &&
                   cui__backdrop_hit(hwnd, outer.right - 2, outer.bottom - 2) == HTBOTTOMRIGHT,
                   "all composed custom-caption edges and corners resize");
            expect(client.top - outer.top < client.left - outer.left, "the custom caption does not reserve a system title bar");
        } else {
            expect((GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION) == WS_CAPTION &&
                   client.top - outer.top > client.left - outer.left,
                   "the composed window keeps its native caption and frame");
        }
    } else {
        expect(false, "read the composed outer window bounds");
    }
    HRGN clip = CreateRectRgn(0, 0, 0, 0);
    expect(clip && GetWindowRgn(hwnd, clip) == ERROR, "the composed presenter does not install a layered region");
    if (clip) DeleteObject(clip);
}

static void cui__check_opaque(cui_app *app, HWND hwnd) {
    expect(cui_app_backdrop(app) == CUI_BACKDROP_NONE, "opaque mode is the active backdrop");
    expect(!cui__is_layered(hwnd), "opaque mode is not layered");
    int type = cui__backdrop_type(hwnd);
    /* AUTO is also opaque in the client when no material was enabled. */
    expect(type == -1 || type == 0 || type == 1, "opaque mode leaves the DWM material off");
    expect(cui__frame_alpha(app) == 255, "opaque mode clears to alpha 255");
}

/* If Acrylic and then its frame rollback both fail, the layered window
 * can still present per-pixel alpha instead of going blank. */
static void cui__check_always_fallback(cui_app *app, HWND hwnd) {
    if (cui_app_backdrop(app) != CUI_BACKDROP_TRANSLUCENT) {
        cui__check_opaque(app, hwnd);
        return;
    }
    expect(cui__is_layered(hwnd), "always-on blur recovery keeps per-pixel layered presentation");
    expect(cui__frame_alpha(app) == cui_app_backdrop_opacity(app), "layered recovery uses the stored translucent opacity");
    cui__check_layered_frame(hwnd);
}

static void cui__check_material(cui_app *app, HWND hwnd, cui_window_backdrop role, int expected_type) {
    bool exact = cui_app_set_backdrop(app, role);
    cui__settle(app);
    printf("role %d: exact=%u, DWM type=%d\n", (int)role, (unsigned)exact, cui__backdrop_type(hwnd));
    if (!exact) {
        cui__check_opaque(app, hwnd);
        return;
    }
    expect(cui_app_backdrop(app) == role, "the requested material is active");
    expect(!cui__is_layered(hwnd), "a DWM material is not layered");
    int type = cui__backdrop_type(hwnd);
    expect(type == -1 || type == expected_type, "the DWM backdrop type matches the requested role");
    expect(cui__frame_alpha(app) == 0, "the material clears the frame background to alpha 0");
    expect((GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION) == WS_CAPTION, "a system title bar stays on a DWM material");
}

/* Translucency needs no DWM material. Test it independently, including fallback
 * with a renderer that does not support alpha. */
static void cui__check_translucent(cui_app *app, HWND hwnd) {
    RECT before = cui__client_in_screen(hwnd);
    cui_app_set_backdrop_opacity(app, 191);   /* store it before switching to translucent */
    expect(cui_app_backdrop_opacity(app) == 191, "report the opacity stored before switching to translucent");
    cui_ctx *ui = cui_app_ui(app);
    expect(cui__step(app), "begin a UI frame before changing the backdrop");
    bool exact = false;
    cui_id after_switch = 0;
    cui_column(ui) {
        exact = cui_app_set_backdrop(app, CUI_BACKDROP_TRANSLUCENT);
        after_switch = cui_make_id(ui, "after switch");
        cui_button(ui, "after switch");
    }
    expect(cui__step(app), "finish the frame containing the backdrop change");
    expect(cui_get_rect(ui, after_switch).w > 0, "widgets built after a backdrop switch are laid out in the same frame");
    cui__settle(app);
    if (!exact) {
        expect(!cui_app_is_software(app), "software can apply translucency without a DWM material");
        cui__check_opaque(app, hwnd);
        return;
    }
    expect(cui_app_backdrop(app) == CUI_BACKDROP_TRANSLUCENT, "the translucent mode is the active backdrop");
    if (cui__is_composed(hwnd)) cui__check_composed_frame(hwnd, false);
    else {
        expect(cui__is_layered(hwnd), "fallback translucency uses a layered window for its per-pixel alpha");
        cui__check_layered_frame(hwnd);
    }
    RECT in = cui__client_in_screen(hwnd);
    expect(EqualRect(&before, &in), "entering translucent mode preserves the content size and position");
    int type = cui__backdrop_type(hwnd);
    printf("translucent DWM backdrop type: %d\n", type);
    expect(type == -1 || type == 1, "the translucent mode leaves the DWM material off");
    int alpha = cui__frame_alpha(app);
    printf("background alpha at 191: %d\n", alpha);
    expect(alpha == 191, "opacity 191 gives the background alpha 191");

    cui_app_set_backdrop_opacity(app, 255);
    expect(cui_app_backdrop_opacity(app) == 255, "report the updated opacity");
    cui__settle(app);
    alpha = cui__frame_alpha(app);
    printf("background alpha at 255: %d\n", alpha);
    expect(alpha == 255, "opacity 255 leaves the background opaque");

    expect(cui_app_set_backdrop(app, CUI_BACKDROP_NONE), "switching to opaque succeeds");
    cui__settle(app);
    cui__check_opaque(app, hwnd);
    in = cui__client_in_screen(hwnd);
    expect(EqualRect(&before, &in), "returning to the native frame preserves the content size and position");
    HRGN clip = CreateRectRgn(0, 0, 0, 0);
    expect(clip && GetWindowRgn(hwnd, clip) == ERROR, "returning to the native frame removes the layered corner region");
    if (clip) DeleteObject(clip);
}

static void cui__check_work_area(HWND hwnd) {
    MONITORINFO mi = { .cbSize = sizeof mi };
    RECT in = cui__client_in_screen(hwnd);
    expect(IsZoomed(hwnd) && GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi) &&
           EqualRect(&in, &mi.rcWork), "maximized content fills the work area without covering the taskbar");
    expect(cui__backdrop_hit(hwnd, (in.left + in.right) / 2, in.top) == HTCLIENT, "maximized top edge does not resize");
    if (cui__is_layered(hwnd)) {
        HRGN clip = CreateRectRgn(0, 0, 0, 0);
        expect(clip && GetWindowRgn(hwnd, clip) != COMPLEXREGION, "maximized layered windows are not clipped to rounded corners");
        if (clip) DeleteObject(clip);
    }
}

static void cui__check_frame_theme(cui_app *app, HWND hwnd) {
    const DWORD dark_caption = 20;   /* DWMWA_USE_IMMERSIVE_DARK_MODE */
    BOOL dark;
    if (FAILED(DwmGetWindowAttribute(hwnd, dark_caption, &dark, sizeof dark))) {
        puts("native caption theme readback: not exercised (attribute unavailable)");
        return;
    }
    cui_ctx *ui = cui_app_ui(app);
    cui_theme_mode initial = cui_get_theme_mode(ui);
    cui_set_theme(ui, CUI_THEME_DARK);
    cui__settle(app);
    expect(SUCCEEDED(DwmGetWindowAttribute(hwnd, dark_caption, &dark, sizeof dark)) && dark,
           "the native caption follows the app's dark theme");
    cui_set_theme(ui, CUI_THEME_LIGHT);
    cui__settle(app);
    expect(SUCCEEDED(DwmGetWindowAttribute(hwnd, dark_caption, &dark, sizeof dark)) && !dark,
           "the native caption follows the app's light theme");
    cui_set_theme(ui, initial);
    cui__settle(app);
}

static void cui__check_caption_round_trip(cui_app *app, HWND hwnd, bool starts_custom) {
    RECT before = {0}, after = {0};
    GetWindowRect(hwnd, &before);
    RECT client = cui__client_in_screen(hwnd);
    cui_window_backdrop role = cui_app_backdrop(app);
    expect(cui_app_custom_title_bar(app) == starts_custom, "report the title bar selected at startup");
    cui_ctx *ui = cui_app_ui(app);
    cui_row(ui) {
        expect(cui_app_set_custom_title_bar(app, !starts_custom), "switch the title bar inside an open UI scope");
        int w = client.right - client.left, h = client.bottom - client.top;
        uint8_t *pixels = malloc((size_t)w * (size_t)h * 4);
        expect(pixels && !cui_app_screenshot(app, pixels, w, h), "reject a screenshot of the invalidated viewport");
        free(pixels);
        cui_label(ui, "the current UI scope can still be built");
    }
    expect(cui_app_custom_title_bar(app) == !starts_custom, "report the switched title bar");
    cui__settle(app);
    RECT switched = cui__client_in_screen(hwnd);
    expect(starts_custom ? switched.top > client.top : switched.top < client.top,
           "the native title bar takes client height; the custom title bar returns it");
    expect(GetWindowRect(hwnd, &after) && EqualRect(&before, &after) &&
           cui_app_native_window(app) == hwnd && cui_app_backdrop(app) == role,
           "switching the title bar preserves outer bounds, HWND, and backdrop");
    if (cui__is_composed(hwnd)) cui__check_composed_frame(hwnd, !starts_custom);
    expect(cui_app_set_custom_title_bar(app, starts_custom) && cui_app_custom_title_bar(app) == starts_custom,
           "restore and report the original title bar");
    cui__settle(app);
    RECT restored = cui__client_in_screen(hwnd);
    expect(EqualRect(&client, &restored), "restoring the title bar restores client geometry");
}

static void cui__check_custom_backdrops(void) {
    cui_app *app = cui_app_create_with_backdrop(&(cui_app_desc){
        .title = "CUI custom backdrop test", .width = 420, .height = 300, .custom_title_bar = true,
    }, CUI_BACKDROP_BLUR, 191);
    expect(app != NULL, "create a backdrop with a custom title bar");
    if (!app) return;
    HWND hwnd = cui_app_native_window(app);
    cui__settle(app);
    RECT before = cui__client_in_screen(hwnd);
    bool blur = cui_app_backdrop(app) == CUI_BACKDROP_BLUR;
    bool composed = cui__is_composed(hwnd);
    if (composed) cui__check_composed_frame(hwnd, true);
    cui__check_caption_round_trip(app, hwnd, true);
    if (blur) {
        if (!composed)
            expect((GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION) != WS_CAPTION, "DWM glass cannot draw a duplicate caption on a custom bar");
        cui_app_maximize(app);
        cui__settle(app);
        cui__check_work_area(hwnd);
        expect(cui_app_set_custom_title_bar(app, 0), "restore the native title bar while maximized");
        cui__settle(app);
        MONITORINFO mi = { .cbSize = sizeof mi };
        RECT native = cui__client_in_screen(hwnd);
        expect(IsZoomed(hwnd) && GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi) &&
               native.left == mi.rcWork.left && native.right == mi.rcWork.right &&
               native.top > mi.rcWork.top && native.bottom == mi.rcWork.bottom,
               "maximized native caption reserves space inside the work area");
        expect(cui_app_set_custom_title_bar(app, 1), "restore the custom title bar while maximized");
        cui__settle(app);
        cui__check_work_area(hwnd);
    } else {
        puts("custom caption on DWM glass: not exercised (blur unavailable)");
        cui_app_maximize(app);
        cui__settle(app);
    }
    if (cui_app_set_backdrop(app, CUI_BACKDROP_TRANSLUCENT)) {
        cui__settle(app);
        cui__check_work_area(hwnd);
        cui_app_restore(app);
        cui__settle(app);
        if (composed) cui__check_composed_frame(hwnd, true);
        else cui__check_layered_frame(hwnd);
        RECT in = cui__client_in_screen(hwnd);
        expect(EqualRect(&before, &in), "switching backdrops while maximized preserves the restore rectangle");
        cui_app_maximize(app);
        cui__settle(app);
        cui__check_work_area(hwnd);
    } else {
        puts("layered custom frame: not exercised (translucency unavailable)");
        cui_app_restore(app);
        cui__settle(app);
    }
    if (blur) {
        expect(cui_app_set_backdrop(app, CUI_BACKDROP_BLUR), "switch back to glass at runtime");
        if (!composed)
            expect((GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION) != WS_CAPTION, "a custom title bar stays captionless after changing roles");
        cui__settle(app);
        cui__check_work_area(hwnd);
    }
    cui_app_destroy(app);
}

static bool cui__check_startup_blur(void) {
    cui_app *app = cui_app_create_with_backdrop(&(cui_app_desc){
        .title = "CUI startup blur test", .width = 420, .height = 300,
    }, CUI_BACKDROP_BLUR_ALWAYS, 0);
    expect(app != NULL, "create a visible window with always-on blur at startup");
    if (!app) return false;
    HWND hwnd = cui_app_native_window(app);
    bool composed = cui__is_composed(hwnd);
    cui_window_backdrop startup = cui_app_backdrop(app);
    if (composed) expect(startup == CUI_BACKDROP_NONE, "staged startup blur is not reported as applied");
    cui__settle(app);
    expect(IsWindowVisible(hwnd) && cui_app_native_window(app) == hwnd, "present on the original visible window");
    bool active = cui_app_backdrop(app) == CUI_BACKDROP_BLUR_ALWAYS;
    if (active) {
        expect(composed || startup == CUI_BACKDROP_BLUR_ALWAYS, "startup blur activates without mode toggling");
        expect(cui__frame_alpha(app) == 0, "the shown blur window renders with a clear background");
        if (composed) cui__check_composed_frame(hwnd, false);
    } else {
        expect(startup != CUI_BACKDROP_BLUR_ALWAYS, "startup blur does not disappear after showing the window");
        puts("startup blur: not exercised (unavailable)");
        cui__check_always_fallback(app, hwnd);
    }
    cui_app_destroy(app);
    return composed && active;
}

/* CTest sets CUI_SCREENSHOT_FRAMES=1 and sends the picture to NUL. */
static void cui__check_screenshot_budget(void) {
    cui_app *app = cui_app_create(&(cui_app_desc){ .width = 420, .height = 300, .hidden = true });
    expect(app != NULL, "create a window for screenshot capture");
    if (!app) return;
    if (cui__step(app)) {
        expect(cui_app_set_custom_title_bar(app, true), "change the caption in the first frame");
        bool next = cui__step(app);
        expect(next, "a discarded frame does not use up the screenshot frame budget");
        if (next) expect(!cui_app_frame(app), "capture and stop after the first valid frame");
    } else expect(false, "begin the first screenshot frame");
    cui_app_destroy(app);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc == 2 && strcmp(argv[1], "--screenshot-budget") == 0) {
        cui__check_screenshot_budget();
        printf("%d failures\n", failures);
        return failures ? 1 : 0;
    }
    if (argc == 2 && (strcmp(argv[1], "--startup-blur") == 0 || strcmp(argv[1], "--startup-blur-mta") == 0)) {
        bool mta = strcmp(argv[1], "--startup-blur-mta") == 0;
        bool initialized = mta && SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));
        if (mta) expect(initialized, "initialize MTA on the window thread");
        if (cui__check_startup_blur())
            expect(cui__check_startup_blur(), "composed blur works again after destroying the first window on this thread");
        if (initialized) CoUninitialize();
        printf("%d failures\n", failures);
        return failures ? 1 : 0;
    }
    expect(!cui_app_set_backdrop(NULL, CUI_BACKDROP_NONE), "setting a role with no running app fails");
    expect(!cui_app_set_custom_title_bar(NULL, true) && !cui_app_custom_title_bar(NULL) && cui_app_backdrop_opacity(NULL) == 0,
           "there is no custom title bar or opacity without a running app");
    cui_app *app = cui_app_create_with_backdrop(&(cui_app_desc){
        .title = "CUI backdrop test", .width = 420, .height = 300, .hidden = true,
    }, CUI_BACKDROP_WINDOW, 0);
    if (!app) { printf("fail: create a window with a window material\n"); return 1; }
    HWND hwnd = cui_app_native_window(app);
    cui__settle(app);
    bool composed = cui__is_composed(hwnd);
    printf("renderer: %s; DirectComposition: %s\n", cui_app_is_software(app) ? "software" : "gpu/opengl",
           composed ? "active" : "not exercised (fallback)");
    if (composed) cui__check_composed_frame(hwnd, false);
    cui__check_frame_theme(app, hwnd);
    cui_window_backdrop initial = cui_app_backdrop(app);
    expect(initial == CUI_BACKDROP_WINDOW || initial == CUI_BACKDROP_NONE, "startup reports the applied role or opaque fallback");
    expect(!cui_app_set_backdrop(NULL, (cui_window_backdrop)INT32_MAX), "an unknown role is rejected through the current-app shorthand");
    expect(cui_app_backdrop(NULL) == initial, "an unknown role leaves the active role alone");
    if (initial == CUI_BACKDROP_WINDOW) {
        int type = cui__backdrop_type(hwnd);
        expect(type == -1 || type == 2, "the startup window material is Mica");
        expect(cui__frame_alpha(app) == 0, "startup Mica clears to alpha 0");
    } else {
        cui__check_opaque(app, hwnd);
    }
    int mica = cui__legacy_mica(hwnd);
    expect(cui_app_set_backdrop(app, CUI_BACKDROP_NONE), "switching from the window material to opaque succeeds");
    cui__settle(app);
    cui__check_opaque(app, hwnd);
    if (mica == 1) expect(cui__legacy_mica(hwnd) == 0, "leaving Mica clears the legacy attribute");
    else printf("legacy Mica readback: not exercised\n");

    cui__check_material(app, hwnd, CUI_BACKDROP_SIDEBAR, 4);
    cui__check_material(app, hwnd, CUI_BACKDROP_BLUR, 3);
    cui__check_material(app, hwnd, CUI_BACKDROP_POPOVER, 3);

    RECT before_blur = cui__client_in_screen(hwnd);
    bool immediate = cui_app_set_backdrop(app, CUI_BACKDROP_BLUR_ALWAYS);
    if (composed) {
        expect(!immediate && cui_app_backdrop(app) == CUI_BACKDROP_NONE, "blur is not applied on the hidden composed window");
        expect(cui_app_set_backdrop(app, CUI_BACKDROP_NONE), "cancel staged blur by requesting the current role");
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        cui__settle(app);
        cui__check_opaque(app, hwnd);
        /* Stage blur on an already drawn hidden window, then show it again. */
        ShowWindow(hwnd, SW_HIDE);
        expect(!cui_app_set_backdrop(app, CUI_BACKDROP_BLUR_ALWAYS) && cui_app_backdrop(app) == CUI_BACKDROP_NONE,
               "blur waits for a visible present even after a previous show");
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    }
    cui__settle(app);
    bool always_applied = cui_app_backdrop(app) == CUI_BACKDROP_BLUR_ALWAYS;
    expect(!immediate || always_applied, "a blur applied immediately stays active");
    if (always_applied) {
        expect(cui_app_backdrop(app) == CUI_BACKDROP_BLUR_ALWAYS, "the always-on blur is active");
        int type = cui__backdrop_type(hwnd);
        expect(type == -1 || type == 1, "the always-on blur leaves the DWM material off");
        if (composed) cui__check_caption_round_trip(app, hwnd, false);
        else {
            expect(cui_app_set_custom_title_bar(app, 0) == 0, "a layered window cannot switch to a native title bar");
            expect(cui__is_layered(hwnd), "fallback always-on blur uses a layered window for its per-pixel alpha");
            cui__check_layered_frame(hwnd);
        }
        expect(cui__frame_alpha(app) == 0, "the always-on blur clears the frame background to alpha 0");
        RECT in = cui__client_in_screen(hwnd);
        expect(EqualRect(&before_blur, &in), "switching to always-on blur preserves the content size and position");
    } else {
        cui__check_always_fallback(app, hwnd);
    }

    /* The DIB that carries the frame's alpha is remade when the window grows;
     * before that it kept its first size and the next frame overran it. */
    cui_vec2 before = cui_app_size(app);
    cui_app_set_size(app, (int)before.x + 80, (int)before.y + 120);
    cui__settle(app);
    cui_vec2 grown = cui_app_size(app);
    printf("size before growing: %.0fx%.0f, after: %.0fx%.0f\n", before.x, before.y, grown.x, grown.y);
    expect(grown.x > before.x || grown.y > before.y, "the alpha surface follows a larger window");

    cui__check_translucent(app, hwnd);
    if (composed) {
        expect(cui_app_native_window(app) == hwnd && cui__is_composed(hwnd), "mode switches keep the composed HWND");
        if (always_applied) {
            expect(cui_app_set_backdrop(app, CUI_BACKDROP_BLUR_ALWAYS), "the host backdrop can be enabled again");
            cui__settle(app);
            expect(cui_app_set_backdrop(app, CUI_BACKDROP_NONE), "the host backdrop can be disabled again");
            cui__settle(app);
            cui__check_opaque(app, hwnd);
        }
    }

    cui_app_destroy(app);
    cui__check_custom_backdrops();
    printf("%d failures\n", failures);
    return failures ? 1 : 0;
}
