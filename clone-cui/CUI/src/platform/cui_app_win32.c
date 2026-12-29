/* Win32 backend (Windows 7 and later). Per-monitor DPI awareness, WGL
 * OpenGL 3.3 with a GDI software fallback, UTF-16 text input with the IME
 * placed at the caret, clipboard, dark title bars, a title bar drawn by the
 * app (cui_title_bar) and smooth live resizing. */
#include "cui_platform.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <imm.h>
#include <dwmapi.h>
#include "cui_win32_composition.h"

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif
#ifndef WM_MOUSEHWHEEL
#define WM_MOUSEHWHEEL 0x020E
#endif

typedef HGLRC (WINAPI *PFN_wglCreateContextAttribsARB)(HDC, HGLRC, const int *);
typedef BOOL (WINAPI *PFN_wglSwapIntervalEXT)(int);
typedef BOOL (WINAPI *PFN_SetProcessDpiAwarenessContext)(HANDLE);
typedef HRESULT (WINAPI *PFN_SetProcessDpiAwareness)(int);
typedef UINT (WINAPI *PFN_GetDpiForWindow)(HWND);
typedef BOOL (WINAPI *PFN_AdjustWindowRectExForDpi)(LPRECT, DWORD, BOOL, DWORD, UINT);
typedef int (WINAPI *PFN_GetSystemMetricsForDpi)(int, UINT);
typedef struct cui__win32_accent { int state, flags, color, animation; } cui__win32_accent;
typedef struct cui__win32_composition { int attribute; void *data; SIZE_T size; } cui__win32_composition;
typedef BOOL (WINAPI *PFN_SetWindowCompositionAttribute)(HWND, cui__win32_composition *);
typedef HANDLE (WINAPI *PFN_CreateWaitableTimerExW)(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);

#ifndef PFD_SUPPORT_COMPOSITION
#define PFD_SUPPORT_COMPOSITION 0x00008000
#endif

#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define CUI__DWMWA_SYSTEMBACKDROP_TYPE 38
#else
#define CUI__DWMWA_SYSTEMBACKDROP_TYPE DWMWA_SYSTEMBACKDROP_TYPE
#endif
#ifndef DWMWA_MICA_EFFECT
#define CUI__DWMWA_MICA_EFFECT 1029
#else
#define CUI__DWMWA_MICA_EFFECT DWMWA_MICA_EFFECT
#endif
/* Values of DWM_SYSTEMBACKDROP_TYPE on Windows 11 22H2 and later. */
#define CUI__DWMSBT_NONE 1
#define CUI__DWMSBT_MAINWINDOW 2
#define CUI__DWMSBT_TRANSIENTWINDOW 3
#define CUI__DWMSBT_TABBEDWINDOW 4

#define WGL_CONTEXT_MAJOR_VERSION_ARB_ 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB_ 0x2092
#define WGL_CONTEXT_PROFILE_MASK_ARB_ 0x9126
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB_ 0x0001

enum { CUI__WIN32_CORNER_DIP = 8, CUI__WIN32_MAX_CORNER = 64 };

typedef struct {
    HWND hwnd;
    cui__win32_comp *composition;
    bool composition_retry;   /* one automatic retry per run of failed presents */
    HDC hdc;
    HGLRC glrc;
    int width, height;     /* client pixels */
    float scale;
    bool tracking;
    WCHAR high_surrogate;
    RECT ime_caret;        /* the focused text field's caret in client pixels, where the IME opens */
    bool ime_caret_set;
    int sys_caret_h;       /* height of our hidden system caret, 0 while there is none */
    HCURSOR cursors[CUI_CURSOR_COUNT];
    cui_cursor cursor;
    bool in_size_move;
    double transition_until;   /* a DWM maximize, minimize or restore animation runs until then */
    bool swap_fast, vsync;     /* the swap interval is 0 for that animation; vsync as the app asked */
    bool legacy_mica;      /* the window has the Windows 11 21H2 Mica attribute set */
    PFN_wglSwapIntervalEXT set_swap_interval;
    BITMAPINFO bmi;
    HBITMAP alpha_bitmap;      /* 32-bpp DIB section used to present with alpha over a system backdrop */
    HDC alpha_dc;
    HGDIOBJ alpha_old;
    void *alpha_bits;
    int alpha_width, alpha_height;   /* the DIB's size in pixels; it is remade when the window changes size */
    uint8_t *scratch;          /* a GL frame read back for a layered window */
    size_t scratch_size;
    bool gl_composed;          /* the GL pixel format keeps alpha and composes with DWM */
    struct {
        int width, height, radius;
        bool updating;
        int inset[CUI__WIN32_MAX_CORNER];   /* how far each corner row is clipped at both ends */
    } shape;
    struct {
        bool on, leaving;          /* leaving: the placement below is already in its monitor's pixels */
        LONG_PTR style;            /* the style, placement and saved placement of the window underneath */
        WINDOWPLACEMENT placement;
        cui_window_placement saved;
    } full;
    HANDLE timer;          /* timed waits: high resolution where Windows has it (10 1803 and later) */
    int frame_dark;        /* the theme the system's frame was last set to: 1 dark, 0 light, -1 not yet */
} cui__win32;

static HMODULE cui__opengl32;
static PFN_GetDpiForWindow cui__GetDpiForWindow;
static PFN_AdjustWindowRectExForDpi cui__AdjustWindowRectExForDpi;
static PFN_GetSystemMetricsForDpi cui__GetSystemMetricsForDpi;

static cui__win32 *cui__w(cui_app *app) { return app->plat; }
static void cui__win32_alpha_dib_release(cui__win32 *w);
static uint8_t *cui__win32_scratch(cui__win32 *w, size_t size);
static bool cui__win32_alpha_dib(cui_app *app, int width, int height);
static bool cui__win32_present_layered(cui_app *app, const void *bgra, int width, int height, int stride);
static bool cui__win32_set_backdrop_frame(cui_app *app, bool layered, bool material);
static void *cui__win32_sw_surface(cui_app *app, int width, int height, int *stride);
static bool cui__win32_sw_surface_holds(cui_app *app, int width, int height);

double cui__plat_now(void) {
    static LARGE_INTEGER freq;
    LARGE_INTEGER c;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)freq.QuadPart;
}

const char *cui__plat_name(void) { return "win32"; }

int cui__plat_system_dark(void) {
    HKEY key;
    DWORD value = 1, size = sizeof value;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_READ, &key) != ERROR_SUCCESS)
        return -1;
    LONG r = RegQueryValueExW(key, L"AppsUseLightTheme", NULL, NULL, (LPBYTE)&value, &size);
    RegCloseKey(key);
    if (r != ERROR_SUCCESS) return -1;
    return value == 0 ? 1 : 0;
}

static void cui__win32_dpi_awareness(void) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    PFN_SetProcessDpiAwarenessContext ctx = user32 ? (PFN_SetProcessDpiAwarenessContext)(void *)GetProcAddress(user32, "SetProcessDpiAwarenessContext") : NULL;
    if (user32) {
        cui__GetDpiForWindow = (PFN_GetDpiForWindow)(void *)GetProcAddress(user32, "GetDpiForWindow");
        cui__AdjustWindowRectExForDpi = (PFN_AdjustWindowRectExForDpi)(void *)GetProcAddress(user32, "AdjustWindowRectExForDpi");
        cui__GetSystemMetricsForDpi = (PFN_GetSystemMetricsForDpi)(void *)GetProcAddress(user32, "GetSystemMetricsForDpi");
    }
    if (ctx && ctx((HANDLE)-4 /* PER_MONITOR_AWARE_V2 */)) return;
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    if (shcore) {
        PFN_SetProcessDpiAwareness f = (PFN_SetProcessDpiAwareness)(void *)GetProcAddress(shcore, "SetProcessDpiAwareness");
        bool ok = f && SUCCEEDED(f(2));
        FreeLibrary(shcore);
        if (ok) return;
    }
    SetProcessDPIAware();
}

static float cui__win32_window_scale(HWND hwnd) {
    const char *env = getenv("CUI_SCALE");
    if (env) { float s = (float)atof(env); if (s > 0.25f && s < 8) return s; }
    UINT dpi = 96;
    if (cui__GetDpiForWindow && hwnd) dpi = cui__GetDpiForWindow(hwnd);
    else {
        HDC dc = GetDC(NULL);
        dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(NULL, dc);
    }
    return dpi > 0 ? (float)dpi / 96.0f : 1.0f;
}

static void cui__win32_dark_titlebar(HWND hwnd, bool dark) {
    BOOL v = dark ? TRUE : FALSE;
    if (FAILED(DwmSetWindowAttribute(hwnd, 20, &v, sizeof v))) DwmSetWindowAttribute(hwnd, 19, &v, sizeof v);
}

/* An Acrylic accent, unlike the system backdrop types, can keep blurring when
 * unfocused. It uses the same layered presentation as translucency. */
static bool cui__win32_legacy_acrylic(HWND hwnd, bool enable, bool dark) {
    static PFN_SetWindowCompositionAttribute set;
    static bool tried;
    if (!tried) {
        tried = true;
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32)
            set = (PFN_SetWindowCompositionAttribute)(void *)GetProcAddress(user32, "SetWindowCompositionAttribute");
    }
    if (!set) return false;
    cui__win32_accent accent;
    memset(&accent, 0, sizeof accent);
    if (enable) {
        accent.state = 4;          /* ACCENT_ENABLE_ACRYLICBLURBEHIND */
        accent.color = dark ? 0x66000000 : 0x66FFFFFF;   /* ABGR: the theme's tint */
    }
    cui__win32_composition data;
    data.attribute = 19;           /* WCA_ACCENT_POLICY */
    data.data = &accent;
    data.size = sizeof accent;
    return set(hwnd, &data) != FALSE;
}

static bool cui__win32_set_material(cui__win32 *w, int type) {
    if (w->legacy_mica && type != CUI__DWMSBT_MAINWINDOW) {
        /* Reset the attribute itself: removing the glass margins does not disable Mica. */
        BOOL mica = FALSE;
        if (SUCCEEDED(DwmSetWindowAttribute(w->hwnd, CUI__DWMWA_MICA_EFFECT, &mica, sizeof mica)))
            w->legacy_mica = false;
    }
    if (SUCCEEDED(DwmSetWindowAttribute(w->hwnd, CUI__DWMWA_SYSTEMBACKDROP_TYPE, &type, sizeof type))) return true;
    if (type != CUI__DWMSBT_MAINWINDOW) return type == CUI__DWMSBT_NONE;
    BOOL mica = TRUE;   /* Windows 11 21H2, before SYSTEMBACKDROP_TYPE */
    w->legacy_mica = SUCCEEDED(DwmSetWindowAttribute(w->hwnd, CUI__DWMWA_MICA_EFFECT, &mica, sizeof mica));
    return w->legacy_mica;
}

static bool cui__win32_layered(HWND hwnd) { return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) != 0; }

static bool cui__win32_is_layered_backdrop(cui_window_backdrop backdrop) {
    return backdrop == CUI_BACKDROP_TRANSLUCENT || backdrop == CUI_BACKDROP_BLUR_ALWAYS;
}

static bool cui__win32_software_glass(const cui_app *app) {
    const cui__win32 *w = app->plat;
    return app->sw && w && !w->composition && app->backdrop.active != CUI_BACKDROP_NONE &&
           !cui__win32_is_layered_backdrop(app->backdrop.active);
}

static cui_window_backdrop cui__win32_set_backdrop(cui_app *app, cui_window_backdrop backdrop) {
    cui__win32 *w = cui__w(app);
    if (w->composition) {
        int type = CUI__DWMSBT_NONE;
        if (backdrop == CUI_BACKDROP_WINDOW) type = CUI__DWMSBT_MAINWINDOW;
        else if (backdrop == CUI_BACKDROP_SIDEBAR) type = CUI__DWMSBT_TABBEDWINDOW;
        else if (backdrop == CUI_BACKDROP_POPOVER || backdrop == CUI_BACKDROP_BLUR) type = CUI__DWMSBT_TRANSIENTWINDOW;
        bool always = backdrop == CUI_BACKDROP_BLUR_ALWAYS;
        if (!always) (void)cui__win32_comp_blur(w->composition, false);
        if (SUCCEEDED(DwmSetWindowAttribute(w->hwnd, CUI__DWMWA_SYSTEMBACKDROP_TYPE, &type, sizeof type))) {
            if (!always) return backdrop;
            if (cui__win32_comp_blur(w->composition, true)) {
                if (cui__win32_comp_blur_attached(w->composition)) return backdrop;
                app->backdrop.pending = backdrop;
                return CUI_BACKDROP_NONE;
            }
        }
        if (always) (void)cui__win32_comp_blur(w->composition, false);
        type = CUI__DWMSBT_NONE;
        DwmSetWindowAttribute(w->hwnd, CUI__DWMWA_SYSTEMBACKDROP_TYPE, &type, sizeof type);
        return CUI_BACKDROP_NONE;
    }
    /* An opaque swapchain or GL format cannot preserve the frame's alpha. */
    if (app->gpu || (app->gl && !w->gl_composed)) backdrop = CUI_BACKDROP_NONE;
    if (backdrop == app->backdrop.active) return backdrop;

    HWND hwnd = w->hwnd;
    bool always = backdrop == CUI_BACKDROP_BLUR_ALWAYS;
    bool dark = cui_get_theme_mode(app->ui) == CUI_THEME_DARK;
    MARGINS margins = {0};
    bool layered = cui__win32_is_layered_backdrop(backdrop);
    if (!cui__win32_set_backdrop_frame(app, layered, backdrop != CUI_BACKDROP_NONE && !layered))
        return app->backdrop.active;   /* the previous material is still installed */
    if (app->backdrop.active == CUI_BACKDROP_BLUR_ALWAYS && !always)
        (void)cui__win32_legacy_acrylic(hwnd, false, dark);
    cui__win32_dark_titlebar(hwnd, dark);
    w->frame_dark = dark;

    int type = CUI__DWMSBT_NONE;
    if (backdrop == CUI_BACKDROP_WINDOW) type = CUI__DWMSBT_MAINWINDOW;
    else if (backdrop == CUI_BACKDROP_SIDEBAR) type = CUI__DWMSBT_TABBEDWINDOW;
    else if (backdrop == CUI_BACKDROP_POPOVER || backdrop == CUI_BACKDROP_BLUR) type = CUI__DWMSBT_TRANSIENTWINDOW;
    if (backdrop != CUI_BACKDROP_NONE)
        margins.cxLeftWidth = margins.cxRightWidth = margins.cyTopHeight = margins.cyBottomHeight = -1;
    HRESULT extended = DwmExtendFrameIntoClientArea(hwnd, &margins);
    if ((type != CUI__DWMSBT_NONE && FAILED(extended)) || !cui__win32_set_material(w, type)) goto opaque;
    if (always && !cui__win32_legacy_acrylic(hwnd, true, dark)) goto opaque;
    return backdrop;

opaque:
    /* Clear any partially applied material. If the frame rollback leaves a
     * layered HWND, keep presenting with per-pixel alpha instead of GDI or a swap. */
    if (always) (void)cui__win32_legacy_acrylic(hwnd, false, dark);
    margins = (MARGINS){0};
    (void)cui__win32_set_material(w, CUI__DWMSBT_NONE);
    DwmExtendFrameIntoClientArea(hwnd, &margins);
    if (!cui__win32_set_backdrop_frame(app, false, false) && cui__win32_layered(hwnd))
        return CUI_BACKDROP_TRANSLUCENT;
    return CUI_BACKDROP_NONE;
}

/* The system's title bar and frame follow the app's theme: also when the app switches it with
 * cui_set_theme, which no window message reports, so the loop checks before each wait. */
static void cui__win32_sync_frame_theme(cui_app *app) {
    cui__win32 *w = cui__w(app);
    int dark = cui_get_theme_mode(app->ui) == CUI_THEME_DARK;
    if (!w || !w->hwnd || dark == w->frame_dark) return;
    w->frame_dark = dark;
    cui__win32_dark_titlebar(w->hwnd, dark != 0);
    if (!w->composition && app->backdrop.active == CUI_BACKDROP_BLUR_ALWAYS)
        (void)cui__win32_legacy_acrylic(w->hwnd, true, dark != 0);
}

static int cui__win32_mods(void) {
    int m = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000) m |= CUI_MOD_SHIFT;
    if (GetKeyState(VK_CONTROL) & 0x8000) m |= CUI_MOD_CTRL;
    if (GetKeyState(VK_MENU) & 0x8000) m |= CUI_MOD_ALT;
    if ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) m |= CUI_MOD_SUPER;
    return m;
}

static cui_key cui__win32_key(WPARAM vk) {
    if (vk >= 'A' && vk <= 'Z') return (cui_key)(CUI_KEY_A + (int)(vk - 'A'));
    if (vk >= '0' && vk <= '9') return (cui_key)(CUI_KEY_0 + (int)(vk - '0'));
    if (vk >= VK_F1 && vk <= VK_F12) return (cui_key)(CUI_KEY_F1 + (int)(vk - VK_F1));
    switch (vk) {
    case VK_TAB: return CUI_KEY_TAB;
    case VK_RETURN: return CUI_KEY_ENTER;
    case VK_ESCAPE: return CUI_KEY_ESCAPE;
    case VK_BACK: return CUI_KEY_BACKSPACE;
    case VK_DELETE: return CUI_KEY_DELETE;
    case VK_SPACE: return CUI_KEY_SPACE;
    case VK_LEFT: return CUI_KEY_LEFT;
    case VK_RIGHT: return CUI_KEY_RIGHT;
    case VK_UP: return CUI_KEY_UP;
    case VK_DOWN: return CUI_KEY_DOWN;
    case VK_HOME: return CUI_KEY_HOME;
    case VK_END: return CUI_KEY_END;
    case VK_PRIOR: return CUI_KEY_PAGE_UP;
    case VK_NEXT: return CUI_KEY_PAGE_DOWN;
    case VK_OEM_MINUS: return CUI_KEY_MINUS;
    case VK_OEM_PLUS: return CUI_KEY_EQUAL;
    case VK_OEM_COMMA: return CUI_KEY_COMMA;
    case VK_OEM_PERIOD: return CUI_KEY_PERIOD;
    case VK_OEM_2: return CUI_KEY_SLASH;
    case VK_OEM_4: return CUI_KEY_LEFT_BRACKET;
    case VK_OEM_6: return CUI_KEY_RIGHT_BRACKET;
    case VK_OEM_1: return CUI_KEY_SEMICOLON;
    case VK_OEM_7: return CUI_KEY_APOSTROPHE;
    case VK_OEM_5: return CUI_KEY_BACKSLASH;
    case VK_OEM_3: return CUI_KEY_GRAVE;
    default: return CUI_KEY_NONE;
    }
}

static void cui__win32_set_cursor(void *user, cui_cursor c) {
    cui_app *app = user;
    cui__win32 *w = cui__w(app);
    if ((int)c < 0 || c >= CUI_CURSOR_COUNT) return;
    w->cursor = c;
    POINT p;
    GetCursorPos(&p);
    ScreenToClient(w->hwnd, &p);
    if (p.x >= 0 && p.y >= 0 && p.x < w->width && p.y < w->height) SetCursor(w->cursors[c]);
}

static void cui__win32_set_clip(void *user, const char *utf8) {
    cui_app *app = user;
    cui__win32 *w = cui__w(app);
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (n <= 0 || !OpenClipboard(w->hwnd)) return;
    EmptyClipboard();
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)n * sizeof(WCHAR));
    if (mem) {
        WCHAR *dst = GlobalLock(mem);
        MultiByteToWideChar(CP_UTF8, 0, utf8, -1, dst, n);
        GlobalUnlock(mem);
        if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
    }
    CloseClipboard();
}

static const char *cui__win32_get_clip(void *user) {
    cui_app *app = user;
    cui__win32 *w = cui__w(app);
    if (!OpenClipboard(w->hwnd)) return NULL;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const char *result = NULL;
    if (h) {
        const WCHAR *src = GlobalLock(h);
        if (src) {
            int n = WideCharToMultiByte(CP_UTF8, 0, src, -1, NULL, 0, NULL, NULL);
            if (n > 0) {
                char *buf = malloc((size_t)n);
                if (buf) {
                    WideCharToMultiByte(CP_UTF8, 0, src, -1, buf, n, NULL, NULL);
                    /* drop carriage returns */
                    char *o = buf;
                    for (char *p = buf; *p; p++) if (*p != '\r') *o++ = *p;
                    *o = 0;
                    cui__app_set_clipboard_cache(app, buf);
                    free(buf);
                    result = app->clipboard;
                }
            }
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return result;
}

/* Tells the input method where the caret is: the composition window starts at
 * the caret and the candidate list opens under the line without covering it.
 * IMEs differ in what they read, so each form is set. Chinese IMEs running
 * through TSF take the candidate position, Japanese and Korean IMEs the
 * excluded rectangle, and older IMEs, magnifiers and screen readers follow the
 * system caret, which stays hidden: CUI draws its own. */
static void cui__win32_place_ime(cui__win32 *w) {
    if (!w->ime_caret_set) return;
    RECT c = w->ime_caret;
    if (GetFocus() == w->hwnd) {
        int h = (int)(c.bottom - c.top);
        if (w->sys_caret_h != h) {
            if (w->sys_caret_h) DestroyCaret();
            w->sys_caret_h = CreateCaret(w->hwnd, NULL, 1, h) ? h : 0;
        }
        if (w->sys_caret_h) SetCaretPos(c.left, c.top);
    }
    HIMC imc = ImmGetContext(w->hwnd);
    if (!imc) return;   /* no IME for this window or this keyboard layout */
    COMPOSITIONFORM comp;
    memset(&comp, 0, sizeof comp);
    comp.dwStyle = CFS_POINT;
    comp.ptCurrentPos.x = c.left;
    comp.ptCurrentPos.y = c.top;
    ImmSetCompositionWindow(imc, &comp);
    CANDIDATEFORM cand;
    memset(&cand, 0, sizeof cand);
    cand.dwIndex = 0;
    cand.dwStyle = CFS_CANDIDATEPOS;
    cand.ptCurrentPos.x = c.left;
    cand.ptCurrentPos.y = c.bottom;
    ImmSetCandidateWindow(imc, &cand);
    cand.dwStyle = CFS_EXCLUDE;
    cand.ptCurrentPos.y = c.top;
    cand.rcArea = c;
    ImmSetCandidateWindow(imc, &cand);
    ImmReleaseContext(w->hwnd, imc);
}

/* CUI calls this every frame a text field has focus, with the caret in window
 * points; the IME is told only when the caret moved. */
static void cui__win32_text_input_rect(void *user, cui_rect caret) {
    cui_app *app = user;
    cui__win32 *w = cui__w(app);
    float s = w->scale;
    RECT r;
    r.left = (LONG)floorf(caret.x * s);
    r.top = (LONG)floorf(caret.y * s);
    r.right = r.left + CUI_MAX(1, (LONG)ceilf(caret.w * s));
    r.bottom = r.top + CUI_MAX(1, (LONG)ceilf(caret.h * s));
    if (w->ime_caret_set && EqualRect(&r, &w->ime_caret)) return;
    w->ime_caret = r;
    w->ime_caret_set = true;
    cui__win32_place_ime(w);
}

/* A system metric at a DPI; 0 is the system DPI, for Windows before 10 1607. */
static int cui__win32_metric(int metric, UINT dpi) {
    return cui__GetSystemMetricsForDpi && dpi ? cui__GetSystemMetricsForDpi(metric, dpi) : GetSystemMetrics(metric);
}

static UINT cui__win32_dpi(HWND hwnd) { return cui__GetDpiForWindow ? cui__GetDpiForWindow(hwnd) : 0; }

/* The frame around the content at a DPI (0: the system DPI); left and top are negative or zero.
 * With a title bar drawn by the app the window keeps the sizing border on its sides and its
 * bottom, and the top, where the system's title bar was, is content. */
static RECT cui__win32_frame_at(bool title_bar, DWORD style, UINT dpi) {
    RECT r = { 0, 0, 0, 0 };
    if (title_bar) {
        bool sizable = (style & WS_THICKFRAME) != 0;
        int pad = cui__win32_metric(SM_CXPADDEDBORDER, dpi);
        r.right = cui__win32_metric(sizable ? SM_CXSIZEFRAME : SM_CXFIXEDFRAME, dpi) + pad;
        r.left = -r.right;
        r.bottom = cui__win32_metric(sizable ? SM_CYSIZEFRAME : SM_CYFIXEDFRAME, dpi) + pad;
    } else if (cui__AdjustWindowRectExForDpi && dpi) {
        cui__AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    } else {
        AdjustWindowRectEx(&r, style, FALSE, 0);
    }
    return r;
}

static int cui__win32_visible_border(HWND hwnd) {
    UINT border = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, 37 /* DWMWA_VISIBLE_FRAME_BORDER_THICKNESS */, &border, sizeof border)))
        return (int)border;
    return 1;
}

/* The window's style, or while it is fullscreen the style it goes back to. */
static LONG_PTR cui__win32_window_style(cui__win32 *w) {
    return w->full.on ? w->full.style : GetWindowLongPtrW(w->hwnd, GWL_STYLE);
}

/* The frame around the window's content at its DPI, in the normal state. */
static RECT cui__win32_frame(cui_app *app, HWND hwnd) {
    if (cui__win32_layered(hwnd)) return (RECT){0};
    RECT r = cui__win32_frame_at(app->title_bar, (DWORD)GetWindowLongW(hwnd, GWL_STYLE), cui__win32_dpi(hwnd));
    if (app->title_bar && cui__w(app)->composition) r.top = -cui__win32_visible_border(hwnd);
    return r;
}

static bool cui__win32_set_style(HWND hwnd, int index, LONG_PTR value) {
    SetLastError(0);   /* zero can be the previous style, not an error */
    return SetWindowLongPtrW(hwnd, index, value) != 0 || GetLastError() == 0;
}

/* SetWindowRgn sends position messages synchronously. Don't let a frame drawn
 * from one of those messages try to install the region again. */
static bool cui__win32_set_region(cui__win32 *w, HRGN region) {
    if (w->shape.updating) return false;
    w->shape.updating = true;
    bool applied = SetWindowRgn(w->hwnd, region, FALSE) != 0;
    w->shape.updating = false;
    return applied;
}

/* Full-window glass can paint a duplicate caption even after WM_NCCALCSIZE
 * removed it. Keep WS_DLGFRAME for sizing, but drop the WS_BORDER half of
 * WS_CAPTION. A composition window does not extend its glass this way. */
static LONG_PTR cui__win32_caption_style(LONG_PTR style, bool custom, bool glass) {
    return custom && glass ? style & ~(LONG_PTR)WS_BORDER : style | WS_CAPTION;
}

/* A backdrop change moves the content rectangle: from an ordinary window with
 * frame bands to one that fills its bounds, or back. Relying on WM_NCCALCSIZE
 * leaves DWM recomposing from stale pixels, which flashes and can show stale
 * bars; resize the window instead, keeping the style's sizing metrics and
 * adjusting the outer size by the frame difference that style implies. */

static bool cui__win32_set_backdrop_frame(cui_app *app, bool layered, bool material) {
    cui__win32 *w = cui__w(app);
    HWND hwnd = w->hwnd;
    LONG_PTR style = cui__win32_window_style(w);
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    LONG_PTR wanted_style = app->title_bar ? cui__win32_caption_style(style, true, material) : style;
    LONG_PTR wanted_ex = layered ? ex | WS_EX_LAYERED : ex & ~(LONG_PTR)WS_EX_LAYERED;
    if (wanted_style == style && wanted_ex == ex) return true;
    if (w->full.on) {   /* the frame is the window's underneath: change it there */
        cui__plat_set_fullscreen(app, false);
        bool changed = cui__win32_set_backdrop_frame(app, layered, material);
        cui__plat_set_fullscreen(app, true);
        return changed;
    }

    /* DWM recomposes from the old client image. Replay a completed software
     * picture if it still fits; GL already has a front image. Neither path
     * should end or redraw the caller's open UI frame. */
    int width = w->width, height = w->height;
    if (!app->discard_frame && app->sw_pixels && width == app->sw_w && height == app->sw_h)
        cui__plat_present(app, app->sw_pixels, width, height, width * 4);
    else if (!app->discard_frame && !app->sw_pixels && app->presented_once && cui__win32_sw_surface_holds(app, width, height))
        cui__plat_present(app, w->alpha_bits, width, height, width * 4);   /* the renderer drew into the DIB */
    RECT before = cui__win32_frame(app, hwnd), outer;
    if (!GetWindowRect(hwnd, &outer)) return false;
    WINDOWPLACEMENT saved = { .length = sizeof saved };
    bool has_restore_rect = IsZoomed(hwnd) || IsIconic(hwnd);
    if (has_restore_rect && !GetWindowPlacement(hwnd, &saved)) return false;
    if (wanted_style != style && !cui__win32_set_style(hwnd, GWL_STYLE, wanted_style)) return false;
    if (wanted_ex != ex && !cui__win32_set_style(hwnd, GWL_EXSTYLE, wanted_ex)) {
        if (wanted_style != style) (void)cui__win32_set_style(hwnd, GWL_STYLE, style);
        return false;
    }

    /* Keep the client size and position when the surrounding frame comes or goes.
     * If maximized or minimized, adjust the rectangle the window restores to. */
    RECT after = cui__win32_frame(app, hwnd);
    RECT target = has_restore_rect ? saved.rcNormalPosition : outer;
    target.left += after.left - before.left;
    target.top += after.top - before.top;
    target.right += after.right - before.right;
    target.bottom += after.bottom - before.bottom;
    UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED;
    bool placement_changed = false;
    if (has_restore_rect) {
        flags |= SWP_NOMOVE | SWP_NOSIZE;
        if (!EqualRect(&target, &saved.rcNormalPosition)) {
            WINDOWPLACEMENT placement = saved;
            placement.rcNormalPosition = target;
            if (!SetWindowPlacement(hwnd, &placement)) goto rollback;
            placement_changed = true;
        }
    }
    if (!layered && w->shape.radius) {
        if (!cui__win32_set_region(w, NULL)) goto rollback;
        w->shape.radius = 0;
    }
    if (!SetWindowPos(hwnd, NULL, target.left, target.top, target.right - target.left, target.bottom - target.top, flags))
        goto rollback;
    if (width != w->width || height != w->height) app->discard_frame = true;
    return true;

rollback:
    /* Best effort if the HWND was destroyed during the transition. */
    if (wanted_style != style) (void)cui__win32_set_style(hwnd, GWL_STYLE, style);
    if (wanted_ex != ex) (void)cui__win32_set_style(hwnd, GWL_EXSTYLE, ex);
    if (placement_changed) (void)SetWindowPlacement(hwnd, &saved);
    (void)SetWindowPos(hwnd, NULL, outer.left, outer.top, outer.right - outer.left, outer.bottom - outer.top, flags);
    if (width != w->width || height != w->height) app->discard_frame = true;
    return false;
}

static bool cui__win32_set_custom_title_bar(cui_app *app, bool custom) {
    cui__win32 *w = cui__w(app);
    HWND hwnd = w->hwnd;
    bool layered = cui__win32_layered(hwnd);
    if (!custom && layered) return false;
    if (custom == app->title_bar) return true;

    LONG_PTR style = cui__win32_window_style(w);
    bool glass = !w->composition && !layered && app->backdrop.active != CUI_BACKDROP_NONE;
    LONG_PTR wanted = cui__win32_caption_style(style, custom, glass);
    if (w->full.on) {   /* no caption shows now: the window goes back to the new one */
        w->full.style = wanted;
        app->title_bar = custom;
        return true;
    }
    if (wanted != style && !cui__win32_set_style(hwnd, GWL_STYLE, wanted)) return false;

    /* Keep the same outer rectangle and window state; only the client/caption
     * boundary changes. WM_NCCALCSIZE reads title_bar synchronously. */
    int width = w->width, height = w->height;
    app->title_bar = custom;
    UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED;
    if (SetWindowPos(hwnd, NULL, 0, 0, 0, 0, flags)) {
        /* The caller may still be inside a UI scope. Let it finish, but don't
         * present the frame from the old viewport (also on GDI and OpenGL). */
        if (width != w->width || height != w->height) app->discard_frame = true;
        return true;
    }

    app->title_bar = !custom;
    if (wanted != style) (void)cui__win32_set_style(hwnd, GWL_STYLE, style);
    (void)SetWindowPos(hwnd, NULL, 0, 0, 0, 0, flags);
    if (width != w->width || height != w->height) app->discard_frame = true;
    return false;
}

/* A layered window has no visible native frame. Keep Windows' resize commands,
 * but put their hit targets just inside the content rather than in a wide band. */
static LRESULT cui__win32_layered_hit(HWND hwnd, POINT p) {
    RECT r;
    GetClientRect(hwnd, &r);
    if (!PtInRect(&r, p)) return HTNOWHERE;
    if (IsZoomed(hwnd) || !(GetWindowLongW(hwnd, GWL_STYLE) & WS_THICKFRAME)) return HTCLIENT;
    UINT dpi = cui__win32_dpi(hwnd);
    int x = cui__win32_metric(SM_CXSIZEFRAME, dpi), y = cui__win32_metric(SM_CYSIZEFRAME, dpi);
    int col = p.x < x ? 0 : p.x >= r.right - x ? 2 : 1;
    int row = p.y < y ? 0 : p.y >= r.bottom - y ? 2 : 1;
    static const LRESULT hit[3][3] = {
        { HTTOPLEFT, HTTOP, HTTOPRIGHT }, { HTLEFT, HTCLIENT, HTRIGHT }, { HTBOTTOMLEFT, HTBOTTOM, HTBOTTOMRIGHT }
    };
    return hit[row][col];
}

static bool cui__win32_pointer_over(HWND hwnd) {
    POINT p;
    return GetCursorPos(&p) && WindowFromPoint(p) == hwnd;
}

/* The pointer at the point of a non-client message, which is in screen pixels. */
static void cui__win32_nc_pointer(cui_app *app, HWND hwnd, LPARAM lp) {
    POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    ScreenToClient(hwnd, &p);
    cui_input_mouse_move(app->ui, (float)p.x / cui__w(app)->scale, (float)p.y / cui__w(app)->scale);
}

/* The messages that differ when Windows doesn't draw the title bar. Returns
 * true with *out set when it handled msg. */
static bool cui__win32_frame_message(cui_app *app, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT *out) {
    cui__win32 *w = cui__w(app);
    if (!w || w->scale <= 0) return false;
    bool layered = (msg == WM_NCCALCSIZE || msg == WM_NCHITTEST) && cui__win32_layered(hwnd);
    if (!app->title_bar && !layered) return false;
    switch (msg) {
    case WM_NCACTIVATE:
        if (!wp || !cui__win32_software_glass(app)) return false;
        *out = DefWindowProcW(hwnd, msg, wp, lp);
        /* Activation can overwrite the top edge while the next frame is
         * still pending. Restore the last complete image without drawing. */
        if (app->presented_once && app->sw_pixels && w->hdc &&
            w->width == app->sw_w && w->height == app->sw_h && !IsIconic(hwnd))
            cui__plat_present(app, app->sw_pixels, app->sw_w, app->sw_h, app->sw_w * 4);
        return true;
    case WM_WINDOWPOSCHANGING: {
        WINDOWPOS *p = (WINDOWPOS *)lp;
        if (!IsZoomed(hwnd) || (p->flags & (SWP_NOMOVE | SWP_NOSIZE)) ||
            (GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) return false;
        /* Without WS_CAPTION, Windows can maximize to the full monitor instead
         * of keeping the taskbar clear. Fit the proposed bounds to its work area. */
        RECT target = { p->x, p->y, p->x + p->cx, p->y + p->cy };
        MONITORINFO mi = { .cbSize = sizeof mi };
        if (GetMonitorInfoW(MonitorFromRect(&target, MONITOR_DEFAULTTONEAREST), &mi)) {
            RECT f = cui__win32_frame(app, hwnd);
            p->x = mi.rcWork.left + f.left;
            p->y = mi.rcWork.top - f.bottom;
            p->cx = mi.rcWork.right + f.right - p->x;
            p->cy = mi.rcWork.bottom + f.bottom - p->y;
        }
        return false;   /* DefWindowProc still validates the size */
    }
    case WM_NCCALCSIZE: {
        RECT *r = wp ? &((NCCALCSIZE_PARAMS *)lp)->rgrc[0] : (RECT *)lp;
        if (w->full.on) {
            /* all content */
        } else if (layered) {
            if (IsZoomed(hwnd)) {
                /* Maximized outer bounds still include the resize frame that hangs
                 * off-screen. Use the work area, not that frame, for content. */
                MONITORINFO mi = { .cbSize = sizeof mi };
                RECT work;
                if (GetMonitorInfoW(MonitorFromRect(r, MONITOR_DEFAULTTONEAREST), &mi) && IntersectRect(&work, r, &mi.rcWork))
                    *r = work;
            }
        } else {
            RECT f = cui__win32_frame(app, hwnd);
            r->left -= f.left;
            r->right -= f.right;
            r->bottom -= f.bottom;
            r->top += IsZoomed(hwnd) ? f.bottom : -f.top;   /* maximized, the border hangs off the screen */
        }
        *out = 0;
        return true;
    }
    case WM_NCHITTEST: {
        if (w->full.on) { *out = HTCLIENT; return true; }   /* the app's bar neither moves the window nor offers snap layouts */
        POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (w->composition && !IsZoomed(hwnd) && (GetWindowLongW(hwnd, GWL_STYLE) & WS_THICKFRAME)) {
            RECT r;
            UINT dpi = cui__win32_dpi(hwnd);
            int pad = cui__win32_metric(SM_CXPADDEDBORDER, dpi);
            int x = cui__win32_metric(SM_CXSIZEFRAME, dpi) + pad;
            int y = cui__win32_metric(SM_CYSIZEFRAME, dpi) + pad;
            if (GetWindowRect(hwnd, &r) && PtInRect(&r, p)) {
                int col = p.x < r.left + x ? 0 : p.x >= r.right - x ? 2 : 1;
                int row = p.y < r.top + y ? 0 : p.y >= r.bottom - y ? 2 : 1;
                static const LRESULT hit[3][3] = {
                    { HTTOPLEFT, HTTOP, HTTOPRIGHT }, { HTLEFT, HTCLIENT, HTRIGHT },
                    { HTBOTTOMLEFT, HTBOTTOM, HTBOTTOMRIGHT }
                };
                if (row != 1 || col != 1) { *out = hit[row][col]; return true; }
            }
        }
        ScreenToClient(hwnd, &p);
        *out = layered ? cui__win32_layered_hit(hwnd, p) : DefWindowProcW(hwnd, msg, wp, lp);
        if (*out != HTCLIENT || !app->title_bar) return true;
        /* The top edge sizes the window, as the border above the system's title bar does. */
        if (!layered && !IsZoomed(hwnd) && (GetWindowLongW(hwnd, GWL_STYLE) & WS_THICKFRAME) &&
            p.y < cui__win32_metric(SM_CYSIZEFRAME, cui__win32_dpi(hwnd))) {
            *out = HTTOP;
            return true;
        }
        cui_title_bar_hit hit = cui_title_bar_hit_test(app->ui, (float)p.x / w->scale, (float)p.y / w->scale);
        *out = hit == CUI_TITLE_BAR_CAPTION ? HTCAPTION : hit == CUI_TITLE_BAR_MAXIMIZE ? HTMAXBUTTON : HTCLIENT;
        return true;
    }
    /* Over the maximize button Windows 11 shows its snap layouts, and the pointer arrives as
     * non-client messages. They go to the button as ordinary input; DefWindowProc, which would
     * draw a classic button there, does not see them. */
    case WM_NCMOUSEMOVE: {
        if (wp != HTMAXBUTTON) {
            if (app->ui->mouse_inside) cui_input_mouse_leave(app->ui);   /* over the caption or the border */
            return false;
        }
        TRACKMOUSEEVENT tme = { sizeof tme, TME_LEAVE | TME_NONCLIENT, hwnd, 0 };
        TrackMouseEvent(&tme);
        cui__win32_nc_pointer(app, hwnd, lp);
        *out = 0;
        return true;
    }
    case WM_NCLBUTTONDOWN: case WM_NCLBUTTONDBLCLK: case WM_NCLBUTTONUP:
        if (wp != HTMAXBUTTON) return false;
        cui__win32_nc_pointer(app, hwnd, lp);
        cui_input_mouse_button(app->ui, CUI_MOUSE_LEFT, msg != WM_NCLBUTTONUP);
        if (msg != WM_NCLBUTTONUP) SetCapture(hwnd);   /* the release arrives as WM_LBUTTONUP */
        *out = 0;
        return true;
    case WM_NCMOUSELEAVE:
        if (!cui__win32_pointer_over(hwnd)) cui_input_mouse_leave(app->ui);
        return false;
    case WM_MOUSELEAVE:
        if (!cui__win32_pointer_over(hwnd)) return false;
        w->tracking = false;   /* onto the maximize button or the caption: their messages say so */
        *out = 0;
        return true;
    default:
        return false;
    }
}

/* Maximize, minimize and restore play a DWM animation that holds the swap chain: a vsync swap
 * inside it blocks the message loop for the whole animation, about a second. Present without
 * vsync while it runs, so frames keep coming and DWM animates the latest one; the first swap
 * after it puts vsync back (cui__plat_gl_swap). Reported in issue 117. */
static void cui__win32_transition(cui_app *app) {
    cui__win32 *w = cui__w(app);
    if (!w || !w->vsync || !w->set_swap_interval) return;
    w->transition_until = cui__plat_now() + 0.32;
    if (!w->swap_fast) { w->set_swap_interval(0); w->swap_fast = true; app->present_fast = true; }
}

/* Puts the window over the whole of the monitor it is on. */
static void cui__win32_cover_monitor(HWND hwnd) {
    MONITORINFO mi = { .cbSize = sizeof mi };
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) return;
    RECT r = mi.rcMonitor;
    SetWindowPos(hwnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
}

/** Dispatch Win32 window messages and let the app handle WM_CLOSE. */
static LRESULT CALLBACK cui__win32_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    cui_app *app = (cui_app *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!app) {
        if (msg == WM_NCCREATE) {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    cui__win32 *w = cui__w(app);
    cui_ctx *ui = app->ui;
    float s = w ? w->scale : 1.0f;
    LRESULT frame_result;
    if (cui__win32_frame_message(app, hwnd, msg, wp, lp, &frame_result)) return frame_result;
    switch (msg) {
    case WM_CLOSE:
        cui__app_request_close(app);
        return 0;
    case WM_SIZE:
        if (w) {
            w->width = LOWORD(lp);
            w->height = HIWORD(lp);
            if (wp == SIZE_MINIMIZED && app->title_bar) cui_input_mouse_leave(ui);   /* minimized under the pointer, from the app's minimize button */
            cui_request_redraw(ui);
            if (!app->in_frame && w->in_size_move && w->width > 0 && w->height > 0) cui__app_live_frame(app);
        }
        return 0;
    case WM_ENTERSIZEMOVE: if (w) w->in_size_move = true; return 0;
    case WM_SYSCOMMAND: {   /* the title bar's buttons and double-click, the taskbar */
        UINT cmd = (UINT)wp & 0xFFF0;
        if (w && w->full.on && (cmd == SC_MAXIMIZE || cmd == SC_MOVE || cmd == SC_SIZE)) return 0;   /* from the Alt+Space menu */
        if (cmd == SC_MAXIMIZE || cmd == SC_MINIMIZE || cmd == SC_RESTORE) cui__win32_transition(app);
        break;   /* DefWindowProc runs the command */
    }
    case WM_EXITSIZEMOVE: if (w) w->in_size_move = false; return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        if (w && w->composition) app->force_present = true;   /* also after showing an already drawn hidden window */
        if (!app->in_frame && w && w->in_size_move) cui__app_live_frame(app);
        cui_request_redraw(ui);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_DPICHANGED: {
        if (w) w->scale = (float)HIWORD(wp) / 96.0f;
        RECT *r = (RECT *)lp;
        if (w && w->full.on) cui__win32_cover_monitor(hwnd);
        else if (!w || !w->full.leaving)
            SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        cui_request_redraw(ui);
        return 0;
    }
    case WM_DISPLAYCHANGE:   /* another resolution, or a monitor less */
        if (w && w->full.on && !IsIconic(hwnd)) cui__win32_cover_monitor(hwnd);
        break;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        if (w && w->full.on) return 0;   /* the monitor's size, also below the app's smallest */
        if (app->title_bar || cui__win32_layered(hwnd)) {
            float tsc = w && w->scale > 0 ? w->scale : cui__win32_window_scale(hwnd);
            RECT f = cui__win32_frame(app, hwnd);
            mm->ptMinTrackSize.x = (LONG)(app->desc.min_width * tsc) + (f.right - f.left);
            mm->ptMinTrackSize.y = (LONG)(app->desc.min_height * tsc) + (f.bottom - f.top);
            return 0;
        }
        float sc = w ? w->scale : cui__win32_window_scale(hwnd);
        RECT r = { 0, 0, (LONG)(app->desc.min_width * sc), (LONG)(app->desc.min_height * sc) };
        AdjustWindowRectEx(&r, (DWORD)GetWindowLongW(hwnd, GWL_STYLE), FALSE, 0);
        mm->ptMinTrackSize.x = r.right - r.left;
        mm->ptMinTrackSize.y = r.bottom - r.top;
        return 0;
    }
    case WM_MOUSEMOVE:
        if (w && !w->tracking) {
            TRACKMOUSEEVENT tme = { sizeof tme, TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            w->tracking = true;
        }
        cui_input_mouse_move(ui, (float)GET_X_LPARAM(lp) / s, (float)GET_Y_LPARAM(lp) / s);
        return 0;
    case WM_MOUSELEAVE:
        if (w) w->tracking = false;
        cui_input_mouse_leave(ui);
        return 0;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN:
    case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP: {
        bool down = msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN;
        cui_mouse_button b = (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP) ? CUI_MOUSE_LEFT
                           : (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) ? CUI_MOUSE_RIGHT : CUI_MOUSE_MIDDLE;
        cui_input_mouse_move(ui, (float)GET_X_LPARAM(lp) / s, (float)GET_Y_LPARAM(lp) / s);
        cui_input_mouse_button(ui, b, down);
        if (down) SetCapture(hwnd);
        else if (!(wp & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON))) ReleaseCapture();
        return 0;
    }
    case WM_MOUSEWHEEL:
        cui_input_scroll(ui, 0, (float)GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA);
        return 0;
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wp;
        UINT n = DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0);
        if (n > 64) n = 64;
        POINT pt = { 0, 0 };
        DragQueryPoint(drop, &pt);
        char *paths[64] = { 0 };   /* zeroed: MinGW cannot tell that only the first `got` are read */
        int got = 0;
        for (UINT i = 0; i < n; i++) {
            UINT len = DragQueryFileW(drop, i, NULL, 0);
            WCHAR *wbuf = (WCHAR *)malloc(sizeof(WCHAR) * (len + 1));
            if (!wbuf) continue;
            DragQueryFileW(drop, i, wbuf, len + 1);
            int u = WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, NULL, 0, NULL, NULL);
            char *ubuf = u > 0 ? (char *)malloc((size_t)u) : NULL;
            if (ubuf) { WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, ubuf, u, NULL, NULL); paths[got++] = ubuf; }
            free(wbuf);
        }
        DragFinish(drop);
        cui_input_file_drop(ui, (const char *const *)paths, got, (float)pt.x / s, (float)pt.y / s);
        for (int i = 0; i < got; i++) free(paths[i]);
        SetForegroundWindow(hwnd);
        return 0;
    }
    case WM_MOUSEHWHEEL:
        cui_input_scroll(ui, -(float)GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA, 0);
        return 0;
    case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_KEYUP: case WM_SYSKEYUP: {
        bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        cui_key k = cui__win32_key(wp);
        if (k) cui_input_key(ui, k, down, cui__win32_mods());
        else if (wp == VK_SHIFT || wp == VK_CONTROL || wp == VK_MENU || wp == VK_LWIN || wp == VK_RWIN)
            cui_input_key(ui, CUI_KEY_NONE, down, cui__win32_mods());   /* a modifier on its own: releasing Ctrl after a shortcut must register */
        if (msg == WM_SYSKEYDOWN && wp == VK_F4) break;
        if (msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP) return 0;
        return 0;
    }
    case WM_CHAR: {
        WCHAR c = (WCHAR)wp;
        if (c >= 0xD800 && c <= 0xDBFF) { if (w) w->high_surrogate = c; return 0; }
        uint32_t cp = c;
        if (c >= 0xDC00 && c <= 0xDFFF) {
            if (!w || !w->high_surrogate) return 0;
            cp = 0x10000 + (((uint32_t)w->high_surrogate - 0xD800) << 10) + ((uint32_t)c - 0xDC00);
            w->high_surrogate = 0;
        }
        char buf[8];
        int n = cui__utf8_encode(cp, buf);
        buf[n] = 0;
        cui_input_text(ui, buf);
        return 0;
    }
    /* Text committed in an IME arrives as WM_CHAR, one UTF-16 unit at a time:
     * DefWindowProcW turns the result string of WM_IME_COMPOSITION into
     * WM_IME_CHAR and those into WM_CHAR, so neither is read here. */
    case WM_IME_STARTCOMPOSITION:
        if (w) cui__win32_place_ime(w);
        break;
    case WM_SETFOCUS: case WM_KILLFOCUS: {
        bool focused = msg == WM_SETFOCUS;
        if (focused) {
            if (w) cui__win32_place_ime(w);
        } else if (w && w->sys_caret_h) {
            DestroyCaret();
            w->sys_caret_h = 0;
        }
        cui_input_focus(ui, focused);
        if (app->title_bar && cui__win32_software_glass(app)) {
            /* DWM recomposes the glass as focus changes. Present the whole
             * surface again even if the app drew exactly the same pixels. */
            app->force_present = true;
            cui_request_redraw(ui);
        }
        return 0;
    }
    case WM_SETCURSOR:
        if (w && LOWORD(lp) == HTCLIENT) { SetCursor(w->cursors[w->cursor]); return TRUE; }
        break;
    case WM_SETTINGCHANGE:
        if (app->desc.follow_system_theme && lp && lstrcmpW((LPCWSTR)lp, L"ImmersiveColorSet") == 0) {
            int dark = cui__plat_system_dark();
            if (dark >= 0) {
                cui_set_theme(ui, dark ? CUI_THEME_DARK : CUI_THEME_LIGHT);
                cui__win32_sync_frame_theme(app);
            }
        }
        break;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* NOREDIRECTIONBITMAP is a creation-time choice. Don't opt ordinary windows
 * or apps that explicitly requested GL or a GPU renderer into this presenter. */
static bool cui__win32_wants_composition(const cui_app *app) {
    const char *renderer = getenv("CUI_RENDERER");
    return app->backdrop.opt_in && app->desc.renderer != CUI_RENDERER_GPU &&
        (!renderer || (strcmp(renderer, "gpu") && strcmp(renderer, "d3d12"))) &&
        ((renderer && !strcmp(renderer, "software")) ||
         (app->desc.renderer != CUI_RENDERER_OPENGL && (!renderer || strcmp(renderer, "opengl"))));
}

bool cui__plat_init(cui_app *app) {
    cui__win32_dpi_awareness();
    cui__win32 *w = calloc(1, sizeof *w);
    if (!w) return false;
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    /* No CS_OWNDC: WS_EX_LAYERED (the translucent and always-on blur modes) does not
     * work with it. The window keeps one DC, which is enough for GDI and WGL. */
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = cui__win32_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    if (!wc.hIcon) wc.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    wc.lpszClassName = L"CUIWindow";
    RegisterClassExW(&wc);
    DWORD style = WS_OVERLAPPEDWINDOW;
    if (app->desc.fixed_size) style &= ~(DWORD)(WS_THICKFRAME | WS_MAXIMIZEBOX);
    float scale = cui__win32_window_scale(NULL);
    app->title_bar = app->desc.custom_title_bar;   /* from the first WM_NCCALCSIZE on */
    RECT f = cui__win32_frame_at(app->title_bar, style, 0);
    RECT r = { f.left, f.top, (LONG)(app->desc.width * scale) + f.right, (LONG)(app->desc.height * scale) + f.bottom };
    WCHAR title[256];
    MultiByteToWideChar(CP_UTF8, 0, app->title, -1, title, 256);
    app->plat = w;
    if (app->title_bar) w->scale = scale;   /* the first WM_NCCALCSIZE comes inside CreateWindowExW */
    const cui_window_placement *pl = app->desc.placement;
    int left = CW_USEDEFAULT, top = CW_USEDEFAULT;
    if (pl && pl->has_position) {
        /* only a place whose title bar is on a monitor: one that was unplugged leaves it to Windows */
        RECT caption = { pl->x + r.left, pl->y + r.top, pl->x + r.right, pl->y };
        if (app->title_bar) caption.bottom = pl->y + GetSystemMetrics(SM_CYCAPTION);   /* the bar is the content's top */
        if (MonitorFromRect(&caption, MONITOR_DEFAULTTONULL)) { left = caption.left; top = caption.top; }
    }
    if (cui__win32_wants_composition(app)) {
        w->hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, wc.lpszClassName, title, style, left, top,
                                  r.right - r.left, r.bottom - r.top, NULL, NULL, inst, app);
        if (w->hwnd) {
            RECT cr = {0};
            int type;
            /* Preserve the old path on systems without Windows 11's material API. */
            if (SUCCEEDED(DwmGetWindowAttribute(w->hwnd, CUI__DWMWA_SYSTEMBACKDROP_TYPE, &type, sizeof type)) &&
                GetClientRect(w->hwnd, &cr) && cr.right > 0 && cr.bottom > 0)
                w->composition = cui__win32_comp_create(w->hwnd, cr.right, cr.bottom);
            if (!w->composition) {
                SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, 0);
                DestroyWindow(w->hwnd);
                w->hwnd = NULL;
            } else if (app->title_bar) {
                SetWindowPos(w->hwnd, NULL, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            }
        }
    }
    if (!w->hwnd)
        w->hwnd = CreateWindowExW(0, wc.lpszClassName, title, style, left, top, r.right - r.left, r.bottom - r.top,
                                  NULL, NULL, inst, app);
    if (!w->hwnd) { free(w); app->plat = NULL; return false; }
    app->backdrop.software_presenter = w->composition != NULL;
    DragAcceptFiles(w->hwnd, TRUE);   /* files dropped from Explorer arrive as WM_DROPFILES */
    w->scale = cui__win32_window_scale(w->hwnd);
    RECT cr, outer;
    if (app->title_bar) {
        /* the frame without the caption was estimated from system metrics: measure the content
         * the window got and correct the outer size by the difference */
        if (GetClientRect(w->hwnd, &cr) && GetWindowRect(w->hwnd, &outer)) {
            int dx = (int)(app->desc.width * w->scale) - cr.right;
            int dy = (int)(app->desc.height * w->scale) - cr.bottom;
            if (dx || dy)
                SetWindowPos(w->hwnd, NULL, 0, 0, outer.right - outer.left + dx, outer.bottom - outer.top + dy,
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    } else if (w->scale != scale) {
        /* the frame at the DPI of the monitor the window opened on, which a saved place can make
         * another than the primary one */
        RECT fr = cui__win32_frame(app, w->hwnd);
        int fw = (int)(app->desc.width * w->scale) + (fr.right - fr.left);
        int fh = (int)(app->desc.height * w->scale) + (fr.bottom - fr.top);
        SetWindowPos(w->hwnd, NULL, 0, 0, fw, fh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    /* the frame was measured at the primary monitor's DPI: place the content exactly */
    if (left != CW_USEDEFAULT) cui__plat_set_position(app, pl->x, pl->y);
    GetClientRect(w->hwnd, &cr);
    w->width = cr.right; w->height = cr.bottom;
    w->hdc = GetDC(w->hwnd);
    LPCWSTR ids[CUI_CURSOR_COUNT] = { (LPCWSTR)IDC_ARROW, (LPCWSTR)IDC_HAND, (LPCWSTR)IDC_IBEAM, (LPCWSTR)IDC_SIZEWE,
                                      (LPCWSTR)IDC_SIZENS, (LPCWSTR)IDC_SIZEALL, (LPCWSTR)IDC_NO };
    for (int i = 0; i < CUI_CURSOR_COUNT; i++) w->cursors[i] = LoadCursorW(NULL, ids[i]);
    w->frame_dark = -1;
    cui__win32_sync_frame_theme(app);
    cui_platform_iface pi;
    memset(&pi, 0, sizeof pi);
    pi.user = app;
    pi.set_clipboard = cui__win32_set_clip;
    pi.get_clipboard = cui__win32_get_clip;
    pi.set_cursor = cui__win32_set_cursor;
    pi.set_text_input_rect = cui__win32_text_input_rect;
    pi.window_frame = cui__app_window_frame;
    pi.window_button = cui__app_window_button;
    cui_set_platform(app->ui, &pi);
    app->backdrop.apply = cui__win32_set_backdrop;
    app->set_custom_title_bar = cui__win32_set_custom_title_bar;
    app->sw_surface = cui__win32_sw_surface;
    return true;
}

void cui__plat_show(cui_app *app) {
    cui__win32 *w = cui__w(app);
    const cui_window_placement *pl = app->desc.placement;
    bool maximized = pl && pl->state == CUI_WINDOW_MAXIMIZED;
    if (app->desc.fullscreen) {
        cui__plat_set_fullscreen(app, true);
        if (maximized) {   /* still hidden, the window underneath was not */
            w->full.saved.state = CUI_WINDOW_MAXIMIZED;
            w->full.placement.showCmd = SW_SHOWMAXIMIZED;
        }
        ShowWindow(w->hwnd, SW_SHOW);
    } else {
        ShowWindow(w->hwnd, maximized ? SW_SHOWMAXIMIZED : SW_SHOWDEFAULT);
    }
    UpdateWindow(w->hwnd);
}

void cui__plat_shutdown(cui_app *app) {
    cui__win32 *w = cui__w(app);
    if (!w) return;
    SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, 0);   /* teardown can pump dispatcher messages */
    if (w->glrc) { wglMakeCurrent(NULL, NULL); wglDeleteContext(w->glrc); }
    cui__win32_comp_destroy(w->composition);
    cui__win32_alpha_dib_release(w);
    free(w->scratch);
    w->scratch = NULL;
    if (w->hdc) ReleaseDC(w->hwnd, w->hdc);
    if (w->timer) CloseHandle(w->timer);
    DestroyWindow(w->hwnd);
    free(w);
    app->plat = NULL;
}

void *cui__plat_gl_proc(const char *name) {
    void *p = (void *)wglGetProcAddress(name);
    if (p == NULL || p == (void *)1 || p == (void *)2 || p == (void *)3 || p == (void *)-1) {
        if (!cui__opengl32) cui__opengl32 = LoadLibraryW(L"opengl32.dll");
        p = cui__opengl32 ? (void *)GetProcAddress(cui__opengl32, name) : NULL;
    }
    return p;
}

bool cui__plat_gl_create(cui_app *app, bool vsync) {
    cui__win32 *w = cui__w(app);
    PIXELFORMATDESCRIPTOR pfd;
    memset(&pfd, 0, sizeof pfd);
    pfd.nSize = sizeof pfd;
    pfd.nVersion = 1;
    /* Composition keeps the frame's alpha, so a system backdrop shows through the
     * OpenGL surface as it does through the software one. */
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER | PFD_SUPPORT_COMPOSITION;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cAlphaBits = 8;
    pfd.iLayerType = PFD_MAIN_PLANE;
    int pf = ChoosePixelFormat(w->hdc, &pfd);
    if (!pf) return false;
    /* A backdrop needs the frame's alpha. Check the format before SetPixelFormat
     * commits it: a format that cannot compose would leave the software fallback
     * presenting through GDI on a window whose format does not support GDI.
     * With no backdrop yet, remember the answer for a later set_backdrop. */
    PIXELFORMATDESCRIPTOR chosen;
    w->gl_composed = DescribePixelFormat(w->hdc, pf, sizeof chosen, &chosen) &&
                     (chosen.dwFlags & PFD_SUPPORT_COMPOSITION) && chosen.cAlphaBits > 0;
    if (app->backdrop.initial != CUI_BACKDROP_NONE && !w->gl_composed) return false;
    if (!SetPixelFormat(w->hdc, pf, &pfd)) return false;
    HGLRC legacy = wglCreateContext(w->hdc);
    if (!legacy) return false;
    wglMakeCurrent(w->hdc, legacy);
    PFN_wglCreateContextAttribsARB create = (PFN_wglCreateContextAttribsARB)(void *)wglGetProcAddress("wglCreateContextAttribsARB");
    if (!create) { wglMakeCurrent(NULL, NULL); wglDeleteContext(legacy); return false; }
    int attrs[] = { WGL_CONTEXT_MAJOR_VERSION_ARB_, 3, WGL_CONTEXT_MINOR_VERSION_ARB_, 3,
                    WGL_CONTEXT_PROFILE_MASK_ARB_, WGL_CONTEXT_CORE_PROFILE_BIT_ARB_, 0 };
    HGLRC ctx = create(w->hdc, NULL, attrs);
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(legacy);
    if (!ctx) return false;
    if (!wglMakeCurrent(w->hdc, ctx)) { wglDeleteContext(ctx); return false; }
    w->glrc = ctx;
    PFN_wglSwapIntervalEXT swap = (PFN_wglSwapIntervalEXT)(void *)wglGetProcAddress("wglSwapIntervalEXT");
    if (swap) swap(vsync ? 1 : 0);
    w->set_swap_interval = swap;
    w->vsync = vsync;
    return true;
}

void cui__plat_gl_swap(cui_app *app) {
    cui__win32 *w = cui__w(app);
    if (w->swap_fast && cui__plat_now() >= w->transition_until) {   /* the window animation is over */
        w->set_swap_interval(1);
        w->swap_fast = false;
        app->present_fast = false;
        cui_request_redraw(app->ui);
    }
    if (cui__win32_is_layered_backdrop(app->backdrop.active)) {
        /* A layered window cannot show the swap chain directly: read the frame
         * back, swap RGBA to BGRA, and hand it to UpdateLayeredWindow in place
         * of the swap. The frame is already premultiplied. */
        const cui_draw_data *dd = cui_get_draw_data(app->ui);
        int width = dd->width_px, height = dd->height_px;
        uint8_t *pixels = width > 0 && height > 0 ? cui__win32_scratch(w, (size_t)width * (size_t)height * 4) : NULL;
        if (pixels) {
            cui_gl_read_pixels(app->gl, width, height, pixels);
            uint8_t *p = pixels;
            for (size_t i = 0, n = (size_t)width * (size_t)height; i < n; i++, p += 4) {
                uint8_t r = p[0];
                p[0] = p[2];
                p[2] = r;
            }
            if (cui__win32_present_layered(app, pixels, width, height, width * 4)) return;
            if (cui__win32_present_layered(app, pixels, width, height, width * 4)) return;   /* one retry after a style change */
        }
    }
    SwapBuffers(w->hdc);
}

/* A system backdrop needs premultiplied BGRA, including the alpha that
 * SetDIBitsToDevice drops. Keep it in a 32-bit DIB section for presentation. */
static void cui__win32_alpha_dib_release(cui__win32 *w) {
    if (w->alpha_dc) {
        if (w->alpha_old) SelectObject(w->alpha_dc, w->alpha_old);
        DeleteDC(w->alpha_dc);
        w->alpha_dc = NULL;
        w->alpha_old = NULL;
    }
    if (w->alpha_bitmap) { DeleteObject(w->alpha_bitmap); w->alpha_bitmap = NULL; }
    w->alpha_bits = NULL;
    w->alpha_width = w->alpha_height = 0;
}

static bool cui__win32_alpha_dib(cui_app *app, int width, int height) {
    cui__win32 *w = cui__w(app);
    if (w->alpha_dc && w->alpha_bits && w->alpha_width == width && w->alpha_height == height) return true;
    cui__win32_alpha_dib_release(w);   /* a resize needs a surface of the new size */
    BITMAPINFO *bmi = &w->bmi;
    memset(bmi, 0, sizeof *bmi);
    bmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi->bmiHeader.biWidth = width;
    bmi->bmiHeader.biHeight = -height;   /* top down */
    bmi->bmiHeader.biPlanes = 1;
    bmi->bmiHeader.biBitCount = 32;
    bmi->bmiHeader.biCompression = BI_RGB;
    w->alpha_bitmap = CreateDIBSection(w->hdc, bmi, DIB_RGB_COLORS, &w->alpha_bits, NULL, 0);
    if (!w->alpha_bitmap) return false;
    w->alpha_dc = CreateCompatibleDC(w->hdc);
    if (!w->alpha_dc) { DeleteObject(w->alpha_bitmap); w->alpha_bitmap = NULL; w->alpha_bits = NULL; return false; }
    w->alpha_old = SelectObject(w->alpha_dc, w->alpha_bitmap);
    if (!w->alpha_old || w->alpha_old == HGDI_ERROR) {
        DeleteDC(w->alpha_dc);
        w->alpha_dc = NULL;
        DeleteObject(w->alpha_bitmap);
        w->alpha_bitmap = NULL;
        w->alpha_bits = NULL;
        return false;
    }
    w->alpha_width = width;
    w->alpha_height = height;
    return true;
}

static void cui__win32_present_alpha(cui_app *app, const void *bgra, int width, int height, int stride) {
    cui__win32 *w = cui__w(app);
    if (!cui__win32_alpha_dib(app, width, height)) return;
    memcpy(w->alpha_bits, bgra, (size_t)stride * (size_t)height);
    /* Replace the glass frame, including transparent pixels, in one copy. A
     * clear followed by a blend lets DWM pick up the blank frame in between. */
    BitBlt(w->hdc, 0, 0, width, height, w->alpha_dc, 0, 0, SRCCOPY);
    GdiFlush();   /* complete the copy before the next frame writes alpha_bits */
}

static uint8_t *cui__win32_scratch(cui__win32 *w, size_t size) {
    if (w->scratch_size < size) {
        free(w->scratch);
        w->scratch = malloc(size);
        w->scratch_size = w->scratch ? size : 0;
    }
    return w->scratch;
}

static bool cui__win32_layered_geometry(cui__win32 *w, int *ox, int *oy, int *ww, int *wh) {
    RECT wr;
    POINT client = { 0, 0 };
    if (!GetWindowRect(w->hwnd, &wr) || !ClientToScreen(w->hwnd, &client)) return false;
    *ox = client.x - wr.left;
    *oy = client.y - wr.top;
    *ww = wr.right - wr.left;
    *wh = wr.bottom - wr.top;
    return *ww > 0 && *wh > 0;
}

/* Source-over a premultiplied pixel on a layered DIB pixel. */
static void cui__win32_blend_pixel(uint32_t *dst, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    uint32_t inv = 255 - a;
    uint32_t d = *dst;
    uint32_t dr = r + (((d >> 16) & 0xFF) * inv) / 255;
    uint32_t dg = g + (((d >> 8) & 0xFF) * inv) / 255;
    uint32_t db = b + ((d & 0xFF) * inv) / 255;
    uint32_t da = a + (((d >> 24) & 0xFF) * inv) / 255;
    *dst = (da << 24) | (dr << 16) | (dg << 8) | db;
}

/* Clip the HWND itself, not just the bitmap: the blur behind a layered window
 * can cover pixels even where its bitmap is transparent. Use the same row
 * insets for the window region and the one-pixel outline. */
static void cui__win32_layered_shape(cui__win32 *w, int width, int height, bool maximized) {
    if (w->shape.updating) return;
    int radius = maximized ? 0 : CUI_MIN((int)lroundf(CUI__WIN32_CORNER_DIP * w->scale), CUI__WIN32_MAX_CORNER);
    radius = CUI_MIN(radius, (CUI_MIN(width, height) - 1) / 2);
    if (radius == w->shape.radius && (!radius || (width == w->shape.width && height == w->shape.height))) return;
    if (!radius) {
        if (cui__win32_set_region(w, NULL)) w->shape.radius = 0;
        return;
    }

    struct {
        RGNDATAHEADER header;
        RECT runs[2 * CUI__WIN32_MAX_CORNER + 1];
    } region;
    for (int y = 0; y < radius; y++) {
        float dy = (float)radius - (float)y - 0.5f;
        int x = (int)ceilf((float)radius - sqrtf((float)(radius * radius) - dy * dy) - 0.5f);
        region.runs[y] = (RECT){ x, y, width - x, y + 1 };
        region.runs[2 * radius - y] = (RECT){ x, height - 1 - y, width - x, height - y };
    }
    region.runs[radius] = (RECT){ 0, radius, width, height - radius };
    DWORD count = (DWORD)(2 * radius + 1);
    DWORD bytes = count * sizeof(RECT);
    region.header = (RGNDATAHEADER){ sizeof region.header, RDH_RECTANGLES, count, bytes, { 0, 0, width, height } };
    HRGN clip = ExtCreateRegion(NULL, sizeof region.header + bytes, (const RGNDATA *)&region);
    if (!clip) return;
    if (!cui__win32_set_region(w, clip)) { DeleteObject(clip); return; }
    w->shape.width = width;
    w->shape.height = height;
    w->shape.radius = radius;
    for (int y = 0; y < radius; y++) w->shape.inset[y] = region.runs[y].left;
}

static int cui__win32_layered_inset(const cui__win32 *w, int y, int height) {
    int dist = CUI_MIN(y, height - 1 - y);
    return dist < w->shape.radius ? w->shape.inset[dist] : 0;
}

static void cui__win32_layered_outline(cui_app *app, uint32_t *bits, int width, int height) {
    cui__win32 *w = cui__w(app);
    cui_color line = app->ui->theme.colors[CUI_TOKEN_BORDER];
    uint32_t a = 0x60, r = line.r * a / 255, g = line.g * a / 255, b = line.b * a / 255;
    int half = (width + 1) / 2;
    for (int y = 0; y < height; y++) {
        int x = cui__win32_layered_inset(w, y, height), end = half;
        if (y > 0 && y < height - 1) {
            int adjacent = CUI_MAX(cui__win32_layered_inset(w, y - 1, height), cui__win32_layered_inset(w, y + 1, height));
            end = CUI_MIN(half, CUI_MAX(x + 1, adjacent));
        }
        uint32_t *row = bits + (size_t)y * (size_t)width;
        for (; x < end; x++) {
            int opposite = width - 1 - x;
            cui__win32_blend_pixel(&row[x], r, g, b, a);
            if (opposite != x) cui__win32_blend_pixel(&row[opposite], r, g, b, a);
        }
    }
}

/* A layered window has no painted non-client area or system shadow. The frame
 * is drawn edge-to-edge, with just a thin outline in the normal state. */
static bool cui__win32_present_layered(cui_app *app, const void *bgra, int width, int height, int stride) {
    cui__win32 *w = cui__w(app);
    int ox, oy, ww, wh;
    if (IsIconic(w->hwnd) || !cui__win32_layered_geometry(w, &ox, &oy, &ww, &wh)) return false;
    bool maximized = IsZoomed(w->hwnd) || w->full.on;   /* square corners, no outline */
    cui__win32_layered_shape(w, ww, wh, maximized);
    if (!cui__win32_alpha_dib(app, ww, wh)) return false;
    uint32_t *bits = w->alpha_bits;
    if (ox || oy || width != ww || height != wh)
        memset(bits, 0, (size_t)ww * (size_t)wh * 4);   /* margins off the work area, or a stale frame during live resize */
    int sx = ox < 0 ? -ox : 0, sy = oy < 0 ? -oy : 0;
    int dx = ox < 0 ? 0 : ox, dy = oy < 0 ? 0 : oy;
    int cw = width - sx, ch = height - sy;
    if (cw > ww - dx) cw = ww - dx;
    if (ch > wh - dy) ch = wh - dy;
    if (cw > 0 && ch > 0) {
        for (int y = 0; y < ch; y++) {
            uint32_t *row = bits + (size_t)(dy + y) * (size_t)ww + dx;
            memcpy(row, (const uint8_t *)bgra + (size_t)(sy + y) * (size_t)stride + (size_t)sx * 4, (size_t)cw * 4);
            /* Alpha zero passes mouse input through a layered window. Keep the
             * clear client pixels clickable without filling the margins. */
            for (int x = 0; x < cw; x++) if ((row[x] >> 24) == 0) row[x] = 0x01000000;
        }
    }
    if (!maximized) cui__win32_layered_outline(app, bits, ww, wh);
    POINT src = { 0, 0 };
    SIZE size = { ww, wh };
    BLENDFUNCTION blend;
    blend.BlendOp = AC_SRC_OVER;
    blend.BlendFlags = 0;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    return UpdateLayeredWindow(w->hwnd, NULL, NULL, &size, w->alpha_dc, &src, 0, &blend, ULW_ALPHA) != FALSE;
}

void cui__plat_present(cui_app *app, const void *bgra, int width, int height, int stride) {
    cui__win32 *w = cui__w(app);
    if (w->composition) {
        if (width != w->width || height != w->height || IsIconic(w->hwnd)) return;
        UINT dpi = cui__win32_dpi(w->hwnd);
        int radius = MulDiv(CUI__WIN32_CORNER_DIP, dpi ? (int)dpi : 96, 96) - cui__win32_visible_border(w->hwnd);
        if (IsZoomed(w->hwnd) || w->full.on) radius = 0;
        if (!cui__win32_comp_present(w->composition, bgra, width, height, stride,
                                     CUI_MAX(0, CUI_MIN(radius, CUI__WIN32_MAX_CORNER)), app->title_bar)) {
            app->force_present = true;
            if (!w->composition_retry) cui_request_redraw(app->ui);
            w->composition_retry = true;
            return;
        }
        w->composition_retry = false;
        if (!cui__win32_comp_update_blur(w->composition)) {
            (void)cui_app_set_backdrop(app, CUI_BACKDROP_NONE);
        } else if (app->backdrop.pending == CUI_BACKDROP_BLUR_ALWAYS && cui__win32_comp_blur_attached(w->composition)) {
            app->backdrop.pending = CUI_BACKDROP_NONE;
            cui__app_set_applied_backdrop(app, CUI_BACKDROP_BLUR_ALWAYS);
        }
        return;
    }
    if (cui__win32_is_layered_backdrop(app->backdrop.active)) {
        if (!cui__win32_present_layered(app, bgra, width, height, stride))
            (void)cui__win32_present_layered(app, bgra, width, height, stride);   /* one retry: the first frame can race the style change */
        return;
    }
    if (app->backdrop.active != CUI_BACKDROP_NONE) {   /* a DWM material shows through the frame's alpha */
        cui__win32_present_alpha(app, bgra, width, height, stride);
        return;
    }
    if (cui__win32_alpha_dib(app, width, height)) {
        if (bgra != w->alpha_bits) {
            if (stride == width * 4) memcpy(w->alpha_bits, bgra, (size_t)stride * (size_t)height);
            else {
                const uint8_t *src = bgra;
                uint8_t *dst = w->alpha_bits;
                for (int y = 0; y < height; y++) memcpy(dst + (size_t)y * (size_t)width * 4, src + (size_t)y * (size_t)stride, (size_t)width * 4);
            }
        }
        BitBlt(w->hdc, 0, 0, width, height, w->alpha_dc, 0, 0, SRCCOPY);
        GdiFlush();   /* GDI may batch the copy; the next frame draws straight into alpha_bits */
        return;
    }
    BITMAPINFO *bmi = &w->bmi;
    memset(bmi, 0, sizeof *bmi);
    bmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi->bmiHeader.biWidth = stride / 4;
    bmi->bmiHeader.biHeight = -height;   /* top down */
    bmi->bmiHeader.biPlanes = 1;
    bmi->bmiHeader.biBitCount = 32;
    bmi->bmiHeader.biCompression = BI_RGB;
    SetDIBitsToDevice(w->hdc, 0, 0, (DWORD)width, (DWORD)height, 0, 0, 0, (UINT)height, bgra, bmi, DIB_RGB_COLORS);
}

void cui__plat_metrics(cui_app *app, float *wpt, float *hpt, float *scale, int *fb_w, int *fb_h) {
    cui__win32 *w = cui__w(app);
    *scale = w->scale;
    *fb_w = w->width; *fb_h = w->height;
    *wpt = (float)w->width / w->scale;
    *hpt = (float)w->height / w->scale;
}

void cui__plat_set_title(cui_app *app, const char *title) {
    WCHAR buf[512];
    MultiByteToWideChar(CP_UTF8, 0, title, -1, buf, 512);
    SetWindowTextW(cui__w(app)->hwnd, buf);
}

void cui__plat_set_size(cui_app *app, int width, int height) {
    cui__win32 *w = cui__w(app);
    if (app->title_bar || cui__win32_layered(w->hwnd)) {
        RECT f = cui__win32_frame(app, w->hwnd);
        int fw = (int)(width * w->scale) + (f.right - f.left), fh = (int)(height * w->scale) + (f.bottom - f.top);
        SetWindowPos(w->hwnd, NULL, 0, 0, fw, fh, SWP_NOMOVE | SWP_NOZORDER);
        return;
    }
    RECT r = { 0, 0, (LONG)(width * w->scale), (LONG)(height * w->scale) };
    AdjustWindowRectEx(&r, (DWORD)GetWindowLongW(w->hwnd, GWL_STYLE), FALSE, 0);
    SetWindowPos(w->hwnd, NULL, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
}

void *cui__plat_native(cui_app *app) { return cui__w(app)->hwnd; }
void *cui__plat_native_display(cui_app *app) { (void)app; return NULL; }

void cui__plat_wake(cui_app *app) {
    PostMessageW(cui__w(app)->hwnd, WM_NULL, 0, 0);
}

void cui__plat_wait(cui_app *app, double timeout) {
    cui__win32_sync_frame_theme(app);
    if (timeout != 0) {
        /* QS_ALLINPUT without QS_RAWINPUT: CUI does not register for raw input, and Wine
         * leaves that bit set, which made every wait return at once */
        DWORD mask = QS_KEY | QS_MOUSE | QS_POSTMESSAGE | QS_TIMER | QS_PAINT | QS_SENDMESSAGE | QS_HOTKEY | QS_ALLPOSTMESSAGE;
        cui__win32 *w = cui__w(app);
        if (timeout > 0 && !w->timer) {
            /* a plain timed wait rounds up to the 15.6 ms system tick, which turns 60 Hz pacing into 30 to 50 */
            PFN_CreateWaitableTimerExW cwt = (PFN_CreateWaitableTimerExW)(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateWaitableTimerExW");
            if (cwt) w->timer = cwt(NULL, NULL, 0x2 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
            if (!w->timer) w->timer = CreateWaitableTimerW(NULL, TRUE, NULL);
        }
        LARGE_INTEGER due;
        due.QuadPart = -(LONGLONG)(timeout * 1e7);   /* relative, in 100 ns */
        if (timeout > 0 && w->timer && SetWaitableTimer(w->timer, &due, 0, NULL, NULL, FALSE))
            MsgWaitForMultipleObjectsEx(1, &w->timer, INFINITE, mask, MWMO_INPUTAVAILABLE);
        else
            MsgWaitForMultipleObjectsEx(0, NULL, timeout < 0 ? INFINITE : (DWORD)(timeout * 1000.0 + 0.5), mask, MWMO_INPUTAVAILABLE);
    }
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) { app->running = false; break; }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

static void *cui__win32_sw_surface(cui_app *app, int width, int height, int *stride) {
    cui__win32 *w = app ? cui__w(app) : NULL;
    if (!w || w->composition || app->backdrop.active != CUI_BACKDROP_NONE || width <= 0 || height <= 0)
        return NULL;
    if (!cui__win32_alpha_dib(app, width, height)) return NULL;
    if (stride) *stride = width * 4;
    return w->alpha_bits;
}

/* True when the software renderer draws into the DIB section, which then holds the last
 * complete frame: the window is opaque, software rendered, and the DIB has its size. */
static bool cui__win32_sw_surface_holds(cui_app *app, int width, int height) {
    cui__win32 *w = cui__w(app);
    return w && app->software && !app->gl && !app->gpu && !w->composition && app->backdrop.active == CUI_BACKDROP_NONE &&
           w->alpha_dc && w->alpha_bits && w->alpha_width == width && w->alpha_height == height;
}

bool cui__plat_present_part(cui_app *app, const void *bgra, int width, int height, int stride, int x, int y, int pw, int ph) {
    cui__win32 *w = cui__w(app);
    if (!w || w->composition || cui__win32_is_layered_backdrop(app->backdrop.active)) return false;
    if (x < 0) { pw += x; x = 0; }
    if (y < 0) { ph += y; y = 0; }
    if (x + pw > width) pw = width - x;
    if (y + ph > height) ph = height - y;
    if (pw <= 0 || ph <= 0) return true;
    if (!w->alpha_dc || !w->alpha_bits || w->alpha_width != width || w->alpha_height != height) return false;
    if (bgra != w->alpha_bits) {
        const uint8_t *src = bgra;
        uint8_t *dst = w->alpha_bits;
        size_t row_bytes = (size_t)pw * 4;
        size_t dst_stride = (size_t)width * 4;
        for (int r = 0; r < ph; r++) {
            size_t sy = (size_t)(y + r);
            memcpy(dst + sy * dst_stride + (size_t)x * 4, src + sy * (size_t)stride + (size_t)x * 4, row_bytes);
        }
    }
    BitBlt(w->hdc, x, y, pw, ph, w->alpha_dc, x, y, SRCCOPY);
    GdiFlush();   /* as in cui__plat_present: the next frame writes alpha_bits */
    return true;
}

double cui__plat_refresh_hz(cui_app *app) {
    return GetDeviceCaps(cui__w(app)->hdc, VREFRESH);   /* 0 or 1 means the hardware default: unknown */
}

void cui__plat_gl_release(cui_app *app) {
    cui__win32 *w = cui__w(app);
    if (w->glrc) { wglMakeCurrent(NULL, NULL); wglDeleteContext(w->glrc); w->glrc = NULL; }
}

void cui__plat_maximize(cui_app *app) {
    cui__win32 *w = cui__w(app);
    if (w && w->hwnd) { cui__win32_transition(app); ShowWindow(w->hwnd, SW_SHOWMAXIMIZED); }
}

void cui__plat_minimize(cui_app *app) { cui__win32_transition(app); ShowWindow(cui__w(app)->hwnd, SW_MINIMIZE); }
void cui__plat_restore(cui_app *app) { cui__win32_transition(app); ShowWindow(cui__w(app)->hwnd, SW_RESTORE); }

cui_window_state cui__plat_window_state(cui_app *app) {
    HWND hwnd = cui__w(app)->hwnd;
    return IsIconic(hwnd) ? CUI_WINDOW_MINIMIZED : IsZoomed(hwnd) ? CUI_WINDOW_MAXIMIZED : CUI_WINDOW_NORMAL;
}

/* Window placements are in workspace coordinates: screen coordinates less the taskbars along
 * the top and the left of the window's monitor. This is that offset for a monitor. */
static POINT cui__win32_work_offset(HMONITOR monitor) {
    POINT o = { 0, 0 };
    MONITORINFO mi;
    mi.cbSize = sizeof mi;
    if (GetMonitorInfoW(monitor, &mi)) {
        o.x = mi.rcWork.left - mi.rcMonitor.left;
        o.y = mi.rcWork.top - mi.rcMonitor.top;
    }
    return o;
}

typedef struct cui__win32_workspace_search {
    RECT workspace;     /* the rectangle in workspace coordinates */
    POINT offset;
    bool found;
} cui__win32_workspace_search;

/* Takes the monitor that a workspace rectangle lands on when converted with that monitor's own
 * offset: the monitor itself cannot be read from workspace coordinates. */
static BOOL CALLBACK cui__win32_workspace_monitor(HMONITOR monitor, HDC dc, LPRECT bounds, LPARAM data) {
    (void)dc; (void)bounds;
    cui__win32_workspace_search *search = (cui__win32_workspace_search *)data;
    POINT o = cui__win32_work_offset(monitor);
    RECT screen = search->workspace;
    OffsetRect(&screen, o.x, o.y);
    if (MonitorFromRect(&screen, MONITOR_DEFAULTTONEAREST) != monitor) return TRUE;
    search->offset = o;
    search->found = true;
    return FALSE;
}

/* The offset from workspace to screen coordinates for a rectangle in workspace coordinates. */
static POINT cui__win32_workspace_offset(const RECT *workspace) {
    cui__win32_workspace_search search;
    memset(&search, 0, sizeof search);
    search.workspace = *workspace;
    EnumDisplayMonitors(NULL, NULL, cui__win32_workspace_monitor, (LPARAM)&search);
    return search.found ? search.offset : cui__win32_work_offset(MonitorFromRect(workspace, MONITOR_DEFAULTTONEAREST));
}

void cui__plat_set_position(cui_app *app, int x, int y) {
    HWND hwnd = cui__w(app)->hwnd;
    RECT f = cui__win32_frame(app, hwnd);
    if (!IsIconic(hwnd) && !IsZoomed(hwnd)) {
        SetWindowPos(hwnd, NULL, x + f.left, y + f.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }
    /* move the normal rectangle: the window keeps its state and goes there when restored */
    WINDOWPLACEMENT wp;
    wp.length = sizeof wp;
    if (!GetWindowPlacement(hwnd, &wp)) return;
    RECT r = wp.rcNormalPosition;
    RECT moved = { x + f.left, y + f.top, x + f.left + (r.right - r.left), y + f.top + (r.bottom - r.top) };
    POINT o = cui__win32_work_offset(MonitorFromRect(&moved, MONITOR_DEFAULTTONEAREST));
    OffsetRect(&moved, -o.x, -o.y);
    wp.rcNormalPosition = moved;
    wp.showCmd = IsIconic(hwnd) ? SW_SHOWMINNOACTIVE : SW_SHOWMAXIMIZED;
    SetWindowPlacement(hwnd, &wp);
}

/* What fullscreen takes from the window's style. WS_MAXIMIZE goes too: a maximized window would be
 * fitted to the work area again. The system menu and the minimize box stay, for the taskbar. */
#define CUI__WIN32_FRAME_STYLE ((LONG_PTR)(WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZEBOX))

/* Fullscreen is a window without a frame that covers its monitor; Windows then keeps the taskbar
 * behind it. The display's mode stays. */
void cui__plat_set_fullscreen(cui_app *app, bool on) {
    cui__win32 *w = cui__w(app);
    HWND hwnd = w->hwnd;
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if (on) {
        WINDOWPLACEMENT placement = { .length = sizeof placement };
        if (!GetWindowPlacement(hwnd, &placement)) return;
        cui__plat_placement(app, &w->full.saved);
        placement.flags = 0;
        placement.showCmd = IsZoomed(hwnd) ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
        w->full.placement = placement;
        w->full.style = style;
        w->full.on = true;   /* the messages below ask for it */
        cui__win32_transition(app);
        (void)cui__win32_set_style(hwnd, GWL_STYLE, style & ~(CUI__WIN32_FRAME_STYLE | (LONG_PTR)WS_MAXIMIZE));
        cui__win32_cover_monitor(hwnd);
    } else {
        w->full.on = false;
        w->full.leaving = true;
        cui__win32_transition(app);
        (void)cui__win32_set_style(hwnd, GWL_STYLE, (style & ~CUI__WIN32_FRAME_STYLE) | (w->full.style & CUI__WIN32_FRAME_STYLE));
        if (!IsWindowVisible(hwnd)) w->full.placement.showCmd = SW_HIDE;
        SetWindowPlacement(hwnd, &w->full.placement);
        SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        w->full.leaving = false;
    }
    app->force_present = true;
    cui_request_redraw(app->ui);
}

bool cui__plat_is_fullscreen(cui_app *app) { return cui__w(app)->full.on; }

void cui__plat_placement(cui_app *app, cui_window_placement *out) {
    cui__win32 *w = cui__w(app);
    if (w->full.on) { *out = w->full.saved; return; }
    /* the normal rectangle, which also outlasts a snap to half the screen, as Windows' own
     * windows remember it */
    WINDOWPLACEMENT wp;
    wp.length = sizeof wp;
    if (!GetWindowPlacement(w->hwnd, &wp)) return;
    RECT r = wp.rcNormalPosition, f = cui__win32_frame(app, w->hwnd);
    POINT o = cui__win32_workspace_offset(&r);
    out->x = r.left + o.x - f.left;
    out->y = r.top + o.y - f.top;
    out->width = (int)((float)(r.right - r.left - (f.right - f.left)) / w->scale + 0.5f);
    out->height = (int)((float)(r.bottom - r.top - (f.bottom - f.top)) / w->scale + 0.5f);
    out->has_position = true;
    bool maximized = IsZoomed(w->hwnd) || (IsIconic(w->hwnd) && (wp.flags & WPF_RESTORETOMAXIMIZED));
    out->state = maximized ? CUI_WINDOW_MAXIMIZED : CUI_WINDOW_NORMAL;
}
