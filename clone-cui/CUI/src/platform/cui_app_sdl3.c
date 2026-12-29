/* SDL3 backend: Wayland, X11, Windows, macOS, and everything else SDL3 runs
 * on. Select it with -DCUI_PLATFORM=sdl3. Ported from the SDL2 backend; what
 * SDL3 adds over it:
 *   - sizes in points on every system. SDL3 reports window sizes in pixels
 *     on Windows and X11, with the desktop's scale (150%) apart; CUI's points
 *     are window units divided by that scale, so the UI keeps its size
 *     (cui__sdl3_units);
 *   - software drawing at the display's own pixels on high-density displays;
 *   - the system's light or dark setting, and its changes;
 *   - redraws while the user drags the window's edge (Windows, macOS);
 *   - files dropped together arrive in one cui_input_file_drop, where they
 *     were dropped. */
#include "cui_platform.h"
#include <SDL3/SDL.h>
#define SDL_MAIN_HANDLED   /* declarations only: CUI does not take over main */
#include <SDL3/SDL_main.h>

typedef struct {
    SDL_Window *win;
    Uint32 wake_event;
    SDL_GLContext gl;
    SDL_Cursor *cursors[CUI_CURSOR_COUNT];
    cui_cursor cursor;
    /* SDL keeps no normal size and place for a maximized window: noted while it is normal.
     * The size is in points, the place in the desktop's units. */
    int normal_x, normal_y, normal_w, normal_h;
    bool normal_pos_known;
    bool was_maximized;   /* the state before a minimize, which SDL's restore forgets on X11, or a fullscreen */
    double hold_place_until;   /* after a restore from minimized: keep the window at its normal place */
    bool was_fullscreen;
    double settle_until;       /* after a fullscreen over a maximized window: a normal state on the way back is none */
    bool resized;              /* a resize that has not been drawn yet */
    /* files of one drop, handed to CUI together when the drop completes */
    char **drop;
    int drop_count, drop_cap;
    float drop_x, drop_y;
    bool drop_pos_known;
} cui__sdl3;

static cui__sdl3 *cui__s3(cui_app *app) { return app->plat; }

double cui__plat_now(void) { return (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency(); }
const char *cui__plat_name(void) { return "sdl3"; }

/* SDL knows the setting once its video part is running; before that (while the app is
 * created, cui__plat_init applies it then) it is unknown. */
int cui__plat_system_dark(void) {
    if (!SDL_WasInit(SDL_INIT_VIDEO)) return -1;
    SDL_SystemTheme t = SDL_GetSystemTheme();
    return t == SDL_SYSTEM_THEME_DARK ? 1 : t == SDL_SYSTEM_THEME_LIGHT ? 0 : -1;
}

/* Window units per point. On Windows and X11 SDL3 counts window sizes and mouse
 * positions in pixels and gives the desktop's scale apart (1.5 at 150%); on macOS and
 * Wayland window units are already points (the pixel density is apart) and this is 1. */
static float cui__sdl3_units(cui__sdl3 *s) {
    float density = SDL_GetWindowPixelDensity(s->win);
    float display = SDL_GetWindowDisplayScale(s->win);
    float k = density > 0 && display > 0 ? display / density : 1.0f;
    return k > 0.25f && k < 8 ? k : 1.0f;
}
static int cui__sdl3_round(float v) { return (int)(v + (v < 0 ? -0.5f : 0.5f)); }

/* Window units per point as the frame is laid out (cui__plat_metrics): for input
 * positions and the IME rectangle. Mostly cui__sdl3_units, but a software window
 * that CUI_SCALE enlarges has fewer points than that gives. */
static float cui__sdl3_input_units(cui_app *app) {
    float w, h, scale;
    int fw, fh, ww, wh;
    cui__plat_metrics(app, &w, &h, &scale, &fw, &fh);
    SDL_GetWindowSize(cui__s3(app)->win, &ww, &wh);
    return w > 0 && ww > 0 ? (float)ww / w : cui__sdl3_units(cui__s3(app));
}

/* The app's minimum size, given in points, in the window units of the display the
 * window is on now: set again when it moves to a display of another scale. */
static void cui__sdl3_min_size(cui_app *app) {
    cui__sdl3 *s = cui__s3(app);
    float k = cui__sdl3_units(s);
    SDL_SetWindowMinimumSize(s->win, cui__sdl3_round((float)app->desc.min_width * k), cui__sdl3_round((float)app->desc.min_height * k));
}

static void cui__sdl3_set_cursor(void *user, cui_cursor c) {
    cui__sdl3 *s = cui__s3(user);
    if (c == s->cursor || (int)c < 0 || c >= CUI_CURSOR_COUNT) return;
    s->cursor = c;
    if (s->cursors[c]) SDL_SetCursor(s->cursors[c]);
}
static void cui__sdl3_set_clip(void *user, const char *utf8) { (void)user; SDL_SetClipboardText(utf8); }
static const char *cui__sdl3_get_clip(void *user) {
    cui_app *app = user;
    char *t = SDL_GetClipboardText();
    if (!t) return NULL;
    cui__app_set_clipboard_cache(app, t);
    SDL_free(t);
    return app->clipboard;
}

/* IME candidate window: CUI calls this every frame a text field has focus, with
 * the caret rectangle in window points, top-left origin, so the candidate list
 * opens at the caret instead of at a stale position. */
static void cui__sdl3_text_input_rect(void *user, cui_rect caret) {
    cui__sdl3 *s = cui__s3(user);
    float k = cui__sdl3_input_units(user);
    SDL_Rect r;
    r.x = cui__sdl3_round(caret.x * k);
    r.y = cui__sdl3_round(caret.y * k);
    r.w = cui__sdl3_round(caret.w * k);
    r.h = cui__sdl3_round(caret.h * k);
    if (r.w < 1) r.w = 1;
    if (r.h < 1) r.h = 1;
    SDL_SetTextInputArea(s->win, &r, 0);
    if (!SDL_TextInputActive(s->win)) SDL_StartTextInput(s->win);
}

/* Wayland tells a window nothing about where it is and lets it choose nothing. */
static bool cui__sdl3_positions(void) {
    const char *driver = SDL_GetCurrentVideoDriver();
    return !driver || strcmp(driver, "wayland") != 0;
}

/* True when the top edge of a window at x, y of width w is on a display. */
static bool cui__sdl3_on_screen(int x, int y, int w) {
    int n = 0;
    SDL_DisplayID *ids = SDL_GetDisplays(&n);
    bool on = false;
    for (int i = 0; ids && i < n && !on; i++) {
        SDL_Rect r;
        if (SDL_GetDisplayBounds(ids[i], &r) && x < r.x + r.w && x + w > r.x && y >= r.y && y < r.y + r.h) on = true;
    }
    SDL_free(ids);
    return on;
}

/* Draws the new size while the system holds the window in a resize loop of its own
 * (Windows, macOS), where the app's loop does not run: SDL lets an event watch draw
 * when the window is exposed. Elsewhere it draws a resize one frame early. */
static bool SDLCALL cui__sdl3_watch(void *user, SDL_Event *e) {
    cui_app *app = user;
    cui__sdl3 *s = cui__s3(app);
    if (e->type < SDL_EVENT_WINDOW_FIRST || e->type > SDL_EVENT_WINDOW_LAST) return true;
    if (!s || !s->win || e->window.windowID != SDL_GetWindowID(s->win)) return true;
    if (e->type == SDL_EVENT_WINDOW_RESIZED || e->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) s->resized = true;
    else if (e->type == SDL_EVENT_WINDOW_EXPOSED && s->resized && !app->in_frame) {
        s->resized = false;
        cui_request_redraw(app->ui);
        cui__app_live_frame(app);
    }
    return true;
}

bool cui__plat_init(cui_app *app) {
    /* The app ID becomes WM_CLASS (X11) and the app_id (Wayland). SDL3 reads the
     * hint in SDL_Init; an SDL_APP_ID the user set in the environment wins over it. */
    if (app->desc.app_id) SDL_SetHint(SDL_HINT_APP_ID, app->desc.app_id);
    SDL_SetMainReady();
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) return false;
    cui__sdl3 *s = calloc(1, sizeof *s);
    if (!s) { SDL_Quit(); return false; }
    s->wake_event = SDL_RegisterEvents(1);
    if (s->wake_event == 0) { free(s); SDL_Quit(); return false; }
    app->plat = s;
    SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN;
    if (!app->desc.fixed_size) flags |= SDL_WINDOW_RESIZABLE;
    const char *env = getenv("CUI_RENDERER");
    if (app->desc.renderer != CUI_RENDERER_SOFTWARE && !(env && strcmp(env, "software") == 0)) {
        flags |= SDL_WINDOW_OPENGL;
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    }
    const cui_window_placement *pl = app->desc.placement;
    int left = SDL_WINDOWPOS_CENTERED, top = SDL_WINDOWPOS_CENTERED;
    if (pl && pl->has_position && cui__sdl3_positions() && cui__sdl3_on_screen(pl->x, pl->y, app->desc.width)) {
        left = pl->x;
        top = pl->y;
        s->normal_x = left;
        s->normal_y = top;
        s->normal_pos_known = true;
    }
    s->normal_w = app->desc.width;
    s->normal_h = app->desc.height;
    for (int attempt = 0; attempt < 2 && !s->win; attempt++) {
        if (attempt == 1) {
            if (!(flags & SDL_WINDOW_OPENGL)) break;
            flags &= ~(SDL_WindowFlags)SDL_WINDOW_OPENGL;
        }
        SDL_PropertiesID props = SDL_CreateProperties();
        SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, app->title);
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER, left);
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, top);
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, app->desc.width);
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, app->desc.height);
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, (Sint64)flags);
        s->win = SDL_CreateWindowWithProperties(props);
        SDL_DestroyProperties(props);
    }
    if (!s->win) { free(s); app->plat = NULL; SDL_Quit(); return false; }
    /* The size was asked in points; the window wants its display's units (cui__sdl3_units),
     * known once it exists. Still hidden, so the change is not seen. */
    float k = cui__sdl3_units(s);
    if (k != 1.0f) {
        SDL_SetWindowSize(s->win, cui__sdl3_round((float)app->desc.width * k), cui__sdl3_round((float)app->desc.height * k));
        if (!s->normal_pos_known) SDL_SetWindowPosition(s->win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    }
    cui__sdl3_min_size(app);
    SDL_SystemCursor ids[CUI_CURSOR_COUNT] = { SDL_SYSTEM_CURSOR_DEFAULT, SDL_SYSTEM_CURSOR_POINTER, SDL_SYSTEM_CURSOR_TEXT,
                                              SDL_SYSTEM_CURSOR_EW_RESIZE, SDL_SYSTEM_CURSOR_NS_RESIZE, SDL_SYSTEM_CURSOR_MOVE,
                                              SDL_SYSTEM_CURSOR_NOT_ALLOWED };
    for (int i = 0; i < CUI_CURSOR_COUNT; i++) s->cursors[i] = SDL_CreateSystemCursor(ids[i]);
    /* Text input stays on while the window is open, not only while a text field has
     * focus: type-ahead in lists, trees and the file browser, the one-time code input,
     * the hex editor and the shortcut recorder read typed characters without being a
     * text field, and SDL delivers no SDL_EVENT_TEXT_INPUT while text input is off.
     * SDL3 leaves the candidate list to the system unless the app says it draws it
     * (SDL_HINT_IME_IMPLEMENTED_UI), so no hint is needed for it. */
    SDL_StartTextInput(s->win);
    SDL_SetEventEnabled(SDL_EVENT_DROP_FILE, true);
    SDL_AddEventWatch(cui__sdl3_watch, app);
    /* the system's setting was unknown while the app was created (CUI_THEME still wins) */
    if (app->desc.follow_system_theme && !getenv("CUI_THEME")) {
        int dark = cui__plat_system_dark();
        if (dark >= 0) cui_set_theme(app->ui, dark ? CUI_THEME_DARK : CUI_THEME_LIGHT);
    }
    cui_platform_iface pi;
    memset(&pi, 0, sizeof pi);
    pi.user = app;
    pi.set_cursor = cui__sdl3_set_cursor;
    pi.set_clipboard = cui__sdl3_set_clip;
    pi.get_clipboard = cui__sdl3_get_clip;
    pi.set_text_input_rect = cui__sdl3_text_input_rect;
    cui_set_platform(app->ui, &pi);
    return true;
}

void cui__plat_show(cui_app *app) {
    cui__sdl3 *s = cui__s3(app);
    SDL_ShowWindow(s->win);
    /* X11: SDL learns the frame's size once the window is mapped, and only then places the
     * content where it was asked to; a maximized window gets its normal place first */
    const cui_window_placement *pl = app->desc.placement;
    if (s->normal_pos_known) SDL_SetWindowPosition(s->win, s->normal_x, s->normal_y);
    else if (cui__sdl3_positions()) {
        /* the place the system chose, before a maximize hides it until the window is restored */
        SDL_SyncWindow(s->win);
        SDL_GetWindowPosition(s->win, &s->normal_x, &s->normal_y);
        s->normal_pos_known = true;
    }
    if (pl && pl->state == CUI_WINDOW_MAXIMIZED) cui__plat_maximize(app);
    if (app->desc.fullscreen) cui__plat_set_fullscreen(app, true);
}

static void cui__sdl3_drop_clear(cui__sdl3 *s) {
    for (int i = 0; i < s->drop_count; i++) SDL_free(s->drop[i]);
    s->drop_count = 0;
    s->drop_pos_known = false;
}

void cui__plat_shutdown(cui_app *app) {
    cui__sdl3 *s = cui__s3(app);
    if (!s) return;
    SDL_RemoveEventWatch(cui__sdl3_watch, app);
    cui__sdl3_drop_clear(s);
    free(s->drop);
    for (int i = 0; i < CUI_CURSOR_COUNT; i++) if (s->cursors[i]) SDL_DestroyCursor(s->cursors[i]);
    if (s->gl) SDL_GL_DestroyContext(s->gl);
    SDL_StopTextInput(s->win);
    SDL_DestroyWindow(s->win);
    free(s);
    app->plat = NULL;
    SDL_Quit();
}

bool cui__plat_gl_create(cui_app *app, bool vsync) {
    cui__sdl3 *s = cui__s3(app);
    if (!(SDL_GetWindowFlags(s->win) & SDL_WINDOW_OPENGL)) return false;
    s->gl = SDL_GL_CreateContext(s->win);
    if (!s->gl) return false;
    SDL_GL_MakeCurrent(s->win, s->gl);
    SDL_GL_SetSwapInterval(vsync ? 1 : 0);
    return true;
}

void *cui__plat_gl_proc(const char *name) {
    union { SDL_FunctionPointer fn; void *p; } u;   /* (a cast between function and data pointers is not C99) */
    u.fn = SDL_GL_GetProcAddress(name);
    return u.p;
}
void cui__plat_gl_swap(cui_app *app) { SDL_GL_SwapWindow(cui__s3(app)->win); }

void cui__plat_present(cui_app *app, const void *bgra, int w, int h, int stride) {
    cui__sdl3 *s = cui__s3(app);
    SDL_Surface *dst = SDL_GetWindowSurface(s->win);   /* (at the window's pixel size) */
    if (!dst) return;
    SDL_Surface *src = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_ARGB8888, (void *)bgra, stride);
    if (src) {
        SDL_SetSurfaceBlendMode(src, SDL_BLENDMODE_NONE);   /* a copy: the window is opaque */
        SDL_BlitSurface(src, NULL, dst, NULL);
        SDL_DestroySurface(src);
    }
    SDL_UpdateWindowSurface(s->win);
}

void cui__plat_metrics(cui_app *app, float *w, float *h, float *scale, int *fb_w, int *fb_h) {
    cui__sdl3 *s = cui__s3(app);
    int ww, wh, pw, ph;
    SDL_GetWindowSize(s->win, &ww, &wh);
    SDL_GetWindowSizeInPixels(s->win, &pw, &ph);
    float k = cui__sdl3_units(s);
    float lw = (float)ww / k, lh = (float)wh / k;   /* points */
    float sc = lw > 0 ? (float)pw / lw : 1.0f;
    const char *env = getenv("CUI_SCALE");
    if (env && sc == 1.0f) { float e = (float)atof(env); if (e > 0.25f && e < 8) { sc = e; } }
    *scale = sc;
    if (s->gl) {
        *w = lw;
        *h = lh;
        *fb_w = (int)(lw * sc + 0.5f);
        *fb_h = (int)(lh * sc + 0.5f);
    } else {   /* the window surface has the window's pixels */
        *fb_w = pw;
        *fb_h = ph;
        *w = (float)pw / sc;
        *h = (float)ph / sc;
    }
}

void cui__plat_set_title(cui_app *app, const char *title) { SDL_SetWindowTitle(cui__s3(app)->win, title); }
void cui__plat_set_size(cui_app *app, int w, int h) {
    cui__sdl3 *s = cui__s3(app);
    float k = cui__sdl3_units(s);
    SDL_SetWindowSize(s->win, cui__sdl3_round((float)w * k), cui__sdl3_round((float)h * k));
}
void *cui__plat_native(cui_app *app) { return cui__s3(app)->win; }
void *cui__plat_native_display(cui_app *app) { (void)app; return NULL; }

static cui_key cui__sdl3_key(SDL_Keycode k) {
    if (k >= SDLK_A && k <= SDLK_Z) return (cui_key)(CUI_KEY_A + (k - SDLK_A));
    if (k >= SDLK_0 && k <= SDLK_9) return (cui_key)(CUI_KEY_0 + (k - SDLK_0));
    if (k >= SDLK_F1 && k <= SDLK_F12) return (cui_key)(CUI_KEY_F1 + (k - SDLK_F1));
    switch (k) {
    case SDLK_TAB: return CUI_KEY_TAB;
    case SDLK_RETURN: case SDLK_KP_ENTER: return CUI_KEY_ENTER;
    case SDLK_ESCAPE: return CUI_KEY_ESCAPE;
    case SDLK_BACKSPACE: return CUI_KEY_BACKSPACE;
    case SDLK_DELETE: return CUI_KEY_DELETE;
    case SDLK_SPACE: return CUI_KEY_SPACE;
    case SDLK_LEFT: return CUI_KEY_LEFT;
    case SDLK_RIGHT: return CUI_KEY_RIGHT;
    case SDLK_UP: return CUI_KEY_UP;
    case SDLK_DOWN: return CUI_KEY_DOWN;
    case SDLK_HOME: return CUI_KEY_HOME;
    case SDLK_END: return CUI_KEY_END;
    case SDLK_PAGEUP: return CUI_KEY_PAGE_UP;
    case SDLK_PAGEDOWN: return CUI_KEY_PAGE_DOWN;
    case SDLK_MINUS: return CUI_KEY_MINUS;
    case SDLK_EQUALS: return CUI_KEY_EQUAL;
    case SDLK_COMMA: return CUI_KEY_COMMA;
    case SDLK_PERIOD: return CUI_KEY_PERIOD;
    case SDLK_SLASH: return CUI_KEY_SLASH;
    case SDLK_LEFTBRACKET: return CUI_KEY_LEFT_BRACKET;
    case SDLK_RIGHTBRACKET: return CUI_KEY_RIGHT_BRACKET;
    case SDLK_SEMICOLON: return CUI_KEY_SEMICOLON;
    case SDLK_APOSTROPHE: return CUI_KEY_APOSTROPHE;
    case SDLK_BACKSLASH: return CUI_KEY_BACKSLASH;
    case SDLK_GRAVE: return CUI_KEY_GRAVE;
    default: return CUI_KEY_NONE;
    }
}

static int cui__sdl3_mods(SDL_Keymod m) {
    int r = 0;
    if (m & SDL_KMOD_SHIFT) r |= CUI_MOD_SHIFT;
    if (m & SDL_KMOD_CTRL) r |= CUI_MOD_CTRL;
    if (m & SDL_KMOD_ALT) r |= CUI_MOD_ALT;
    if (m & SDL_KMOD_GUI) r |= CUI_MOD_SUPER;
    return r;
}

static void cui__sdl3_drop_add(cui__sdl3 *s, const char *path) {
    if (!path) return;
    if (s->drop_count == s->drop_cap) {
        int cap = s->drop_cap ? s->drop_cap * 2 : 8;
        char **grown = realloc(s->drop, (size_t)cap * sizeof *grown);
        if (!grown) return;
        s->drop = grown;
        s->drop_cap = cap;
    }
    char *copy = SDL_strdup(path);   /* SDL's string lives until the next event */
    if (copy) s->drop[s->drop_count++] = copy;
}

static void cui__sdl3_drop_flush(cui_app *app) {
    cui__sdl3 *s = cui__s3(app);
    if (s->drop_count) {
        float x = s->drop_x, y = s->drop_y;
        if (!s->drop_pos_known) SDL_GetMouseState(&x, &y);   /* systems that report no drop position */
        float k = cui__sdl3_input_units(app);
        cui_input_file_drop(app->ui, (const char *const *)s->drop, s->drop_count, x / k, y / k);
    }
    cui__sdl3_drop_clear(s);
}

/** Dispatch SDL3 input, window events and quit requests to the app. */
static void cui__sdl3_event(cui_app *app, SDL_Event *e) {
    cui_ctx *ui = app->ui;
    cui__sdl3 *s = cui__s3(app);
    float k = cui__sdl3_input_units(app);
    if (e->type >= SDL_EVENT_WINDOW_FIRST && e->type <= SDL_EVENT_WINDOW_LAST) {
        if (e->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) cui__app_request_close(app);
        else if (e->type == SDL_EVENT_WINDOW_MOUSE_LEAVE) cui_input_mouse_leave(ui);
        else if (e->type == SDL_EVENT_WINDOW_FOCUS_GAINED) cui_input_focus(ui, true);
        else if (e->type == SDL_EVENT_WINDOW_FOCUS_LOST) cui_input_focus(ui, false);
        else if (e->type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) cui__sdl3_min_size(app);
        cui_request_redraw(ui);
        return;
    }
    switch (e->type) {
    case SDL_EVENT_QUIT: cui__app_request_close(app); break;
    case SDL_EVENT_SYSTEM_THEME_CHANGED:
        if (app->desc.follow_system_theme) {
            int dark = cui__plat_system_dark();
            if (dark >= 0) cui_set_theme(ui, dark ? CUI_THEME_DARK : CUI_THEME_LIGHT);
        }
        break;
    case SDL_EVENT_MOUSE_MOTION: cui_input_mouse_move(ui, e->motion.x / k, e->motion.y / k); break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: {
        cui_mouse_button b = e->button.button == SDL_BUTTON_LEFT ? CUI_MOUSE_LEFT : e->button.button == SDL_BUTTON_RIGHT ? CUI_MOUSE_RIGHT : CUI_MOUSE_MIDDLE;
        cui_input_mouse_move(ui, e->button.x / k, e->button.y / k);
        cui_input_mouse_button(ui, b, e->type == SDL_EVENT_MOUSE_BUTTON_DOWN);
        break;
    }
    case SDL_EVENT_MOUSE_WHEEL: cui_input_scroll(ui, -e->wheel.x, e->wheel.y); break;
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: {
        cui_key key = cui__sdl3_key(e->key.key);
        cui_input_key(ui, key, e->type == SDL_EVENT_KEY_DOWN, cui__sdl3_mods(e->key.mod));
        break;
    }
    case SDL_EVENT_TEXT_INPUT: cui_input_text(ui, e->text.text); break;
    case SDL_EVENT_DROP_BEGIN: cui__sdl3_drop_clear(s); break;
    case SDL_EVENT_DROP_POSITION:
        s->drop_x = e->drop.x;
        s->drop_y = e->drop.y;
        s->drop_pos_known = true;
        break;
    case SDL_EVENT_DROP_FILE:
        if (e->drop.x != 0 || e->drop.y != 0) {
            s->drop_x = e->drop.x;
            s->drop_y = e->drop.y;
            s->drop_pos_known = true;
        }
        cui__sdl3_drop_add(s, e->drop.data);
        break;
    case SDL_EVENT_DROP_COMPLETE: cui__sdl3_drop_flush(app); break;
    default: break;
    }
}

void cui__plat_wake(cui_app *app) {
    SDL_Event event = { .type = cui__s3(app)->wake_event };
    SDL_PushEvent(&event);
}

void cui__plat_wait(cui_app *app, double timeout) {
    SDL_Event e;
    if (timeout != 0) {
        Sint32 ms = timeout < 0 ? -1 : (Sint32)(timeout * 1000.0 + 0.5);
        if (ms < 0 ? SDL_WaitEvent(&e) : SDL_WaitEventTimeout(&e, ms)) cui__sdl3_event(app, &e);
    }
    while (SDL_PollEvent(&e)) cui__sdl3_event(app, &e);
    /* after the whole batch, so a state change that came with a resize is already seen */
    cui__sdl3 *s = cui__s3(app);
    s->resized = false;   /* the frame that follows draws it */
    SDL_WindowFlags flags = SDL_GetWindowFlags(s->win);
    if (s->was_fullscreen && !(flags & SDL_WINDOW_FULLSCREEN) && s->was_maximized) s->settle_until = cui__plat_now() + 0.5;
    s->was_fullscreen = (flags & SDL_WINDOW_FULLSCREEN) != 0;
    if (!(flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN))) s->was_maximized = (flags & SDL_WINDOW_MAXIMIZED) != 0;
    if (!(flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIDDEN)) && cui__plat_now() >= s->settle_until) {
        int ww, wh;
        float k = cui__sdl3_units(s);
        SDL_GetWindowSize(s->win, &ww, &wh);
        s->normal_w = cui__sdl3_round((float)ww / k);
        s->normal_h = cui__sdl3_round((float)wh / k);
        if (s->hold_place_until > cui__plat_now()) {
            /* SDL 3 on KWin X11 puts a window it restores from minimized a title bar lower */
            int x, y;
            SDL_GetWindowPosition(s->win, &x, &y);
            if (x != s->normal_x || y != s->normal_y) SDL_SetWindowPosition(s->win, s->normal_x, s->normal_y);
        } else if (cui__sdl3_positions()) {
            SDL_GetWindowPosition(s->win, &s->normal_x, &s->normal_y);
            s->normal_pos_known = true;
        }
    }
}

bool cui__plat_present_part(cui_app *app, const void *bgra, int w, int h, int stride, int x, int y, int pw, int ph) {
    (void)app; (void)bgra; (void)w; (void)h; (void)stride; (void)x; (void)y; (void)pw; (void)ph;
    return false;   /* the whole buffer is shown each time */
}
double cui__plat_refresh_hz(cui_app *app) {
    const SDL_DisplayMode *m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(cui__s3(app)->win));
    return m ? m->refresh_rate : 0;
}

void cui__plat_gl_release(cui_app *app) { (void)app; }   /* not used: these keep OpenGL */

void cui__plat_maximize(cui_app *app) {
    cui__sdl3 *s = cui__s3(app);
    if (!s || !s->win) return;
    SDL_MaximizeWindow(s->win);
    s->was_maximized = true;   /* also for a minimize before the next frame confirms it */
}

void cui__plat_minimize(cui_app *app) { SDL_MinimizeWindow(cui__s3(app)->win); }

void cui__plat_set_fullscreen(cui_app *app, bool on) { SDL_SetWindowFullscreen(cui__s3(app)->win, on); }
bool cui__plat_is_fullscreen(cui_app *app) { return (SDL_GetWindowFlags(cui__s3(app)->win) & SDL_WINDOW_FULLSCREEN) != 0; }

void cui__plat_restore(cui_app *app) {
    cui__sdl3 *s = cui__s3(app);
    bool minimized = (SDL_GetWindowFlags(s->win) & SDL_WINDOW_MINIMIZED) != 0;
    SDL_RestoreWindow(s->win);
    if (!minimized) s->was_maximized = false;   /* normal now, also for a minimize before the next frame */
    if (cui__plat_is_fullscreen(app)) return;   /* it comes back fullscreen */
    if (minimized && s->was_maximized) SDL_MaximizeWindow(s->win);
    else if (minimized && s->normal_pos_known && cui__sdl3_positions()) s->hold_place_until = cui__plat_now() + 0.5;
}

cui_window_state cui__plat_window_state(cui_app *app) {
    SDL_WindowFlags flags = SDL_GetWindowFlags(cui__s3(app)->win);
    return (flags & SDL_WINDOW_MINIMIZED) ? CUI_WINDOW_MINIMIZED : (flags & SDL_WINDOW_MAXIMIZED) ? CUI_WINDOW_MAXIMIZED : CUI_WINDOW_NORMAL;
}

void cui__plat_set_position(cui_app *app, int x, int y) {
    cui__sdl3 *s = cui__s3(app);
    if (!cui__sdl3_positions()) return;
    s->hold_place_until = 0;   /* the new place replaces the one a restore holds */
    SDL_SetWindowPosition(s->win, x, y);
}

void cui__plat_placement(cui_app *app, cui_window_placement *out) {
    cui__sdl3 *s = cui__s3(app);
    out->x = s->normal_x;
    out->y = s->normal_y;
    out->width = s->normal_w;
    out->height = s->normal_h;
    out->has_position = s->normal_pos_known;
    SDL_WindowFlags flags = SDL_GetWindowFlags(s->win);
    bool maximized = (flags & SDL_WINDOW_MAXIMIZED) || ((flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN)) && s->was_maximized);
    out->state = maximized ? CUI_WINDOW_MAXIMIZED : CUI_WINDOW_NORMAL;
}
