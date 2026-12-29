/* Fullscreen on X11 with a window manager of the test's own, so it runs on a bare Xvfb and does
 * the same every time. It maps windows, honors _NET_WM_STATE, and does what real ones do that
 * the backend has to live with: like Xfwm it refuses fullscreen to a window whose hints fix its
 * size, like Openbox it drops the maximized state while a window is fullscreen and shows it as a
 * normal window of the maximized size for a moment on the way back. */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <cui/cui_app.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

enum { NET_WM_STATE, FULLSCREEN, MAX_HORZ, MAX_VERT, SUPPORTED, CHECK, ATOMS };

static struct {
    Display *dpy;
    Window root, check;
    Atom atoms[ATOMS];
    int screen_w, screen_h;
    Window win;
    bool fullscreen, maximized;
    int maximize_in;            /* pumps until the window is maximized again after fullscreen */
    XRectangle normal;
    int requests;               /* _NET_WM_STATE messages that name fullscreen */
} wm;

static int failures;
static bool redirect_refused;

static void expect(bool ok, const char *what) {
    printf("%s: %s\n", ok ? "ok" : "fail", what);
    if (!ok) failures++;
}

static int on_error(Display *dpy, XErrorEvent *error) {
    (void)dpy;
    if (error->error_code == BadAccess) redirect_refused = true;
    return 0;
}

/* ---- the window manager ---- */

static void wm_place(int x, int y, int w, int h) { XMoveResizeWindow(wm.dpy, wm.win, x, y, (unsigned)w, (unsigned)h); }

/* Writes the state to the window's property and gives the window the size that goes with it. */
static void wm_apply(void) {
    Atom state[3];
    int count = 0;
    if (wm.fullscreen) state[count++] = wm.atoms[FULLSCREEN];
    else if (wm.maximized && !wm.maximize_in) { state[count++] = wm.atoms[MAX_HORZ]; state[count++] = wm.atoms[MAX_VERT]; }
    XChangeProperty(wm.dpy, wm.win, wm.atoms[NET_WM_STATE], XA_ATOM, 32, PropModeReplace, (unsigned char *)state, count);
    if (wm.fullscreen) wm_place(0, 0, wm.screen_w, wm.screen_h);
    else if (wm.maximized) wm_place(0, 20, wm.screen_w, wm.screen_h - 20);
    else wm_place(wm.normal.x, wm.normal.y, wm.normal.width, wm.normal.height);
}

static bool wm_size_fixed(void) {
    XSizeHints hints = { 0 };
    long supplied;
    return XGetWMNormalHints(wm.dpy, wm.win, &hints, &supplied) && (hints.flags & PMaxSize) && hints.max_width < wm.screen_w;
}

static void wm_set(bool fullscreen, bool maximized) {
    if (fullscreen && !wm.fullscreen && wm_size_fixed()) return;
    wm.maximize_in = wm.fullscreen && !fullscreen && maximized ? 5 : 0;
    wm.fullscreen = fullscreen;
    wm.maximized = maximized;
    wm_apply();
}

static void wm_map(Window win) {
    XWindowAttributes at;
    Atom type;
    int format;
    unsigned long count = 0, after;
    unsigned char *data = NULL;
    wm.win = win;
    wm.fullscreen = wm.maximized = false;
    wm.maximize_in = 0;
    XGetWindowAttributes(wm.dpy, win, &at);
    wm.normal = (XRectangle){ (short)at.x, (short)at.y, (unsigned short)at.width, (unsigned short)at.height };
    /* the state a window asks for before it is mapped */
    bool fullscreen = false, maximized = false;
    if (XGetWindowProperty(wm.dpy, win, wm.atoms[NET_WM_STATE], 0, 8, False, XA_ATOM, &type, &format, &count, &after, &data) == Success && data) {
        for (unsigned long i = 0; i < count; i++) {
            if (((Atom *)data)[i] == wm.atoms[FULLSCREEN]) fullscreen = true;
            if (((Atom *)data)[i] == wm.atoms[MAX_HORZ]) maximized = true;
        }
        XFree(data);
    }
    XMapWindow(wm.dpy, win);
    if (fullscreen || maximized) wm_set(fullscreen, maximized);
}

static void wm_pump(void) {
    if (wm.maximize_in && --wm.maximize_in == 0) wm_apply();
    XSync(wm.dpy, False);
    while (XPending(wm.dpy)) {
        XEvent e;
        XNextEvent(wm.dpy, &e);
        if (e.type == MapRequest) wm_map(e.xmaprequest.window);
        else if (e.type == ConfigureRequest) {
            XWindowChanges c = { .x = e.xconfigurerequest.x, .y = e.xconfigurerequest.y,
                                 .width = e.xconfigurerequest.width, .height = e.xconfigurerequest.height };
            XConfigureWindow(wm.dpy, e.xconfigurerequest.window, (unsigned)e.xconfigurerequest.value_mask & (CWX | CWY | CWWidth | CWHeight), &c);
        } else if (e.type == ClientMessage && e.xclient.message_type == wm.atoms[NET_WM_STATE] && e.xclient.window == wm.win) {
            bool add = e.xclient.data.l[0] == 1;
            if ((Atom)e.xclient.data.l[1] == wm.atoms[FULLSCREEN]) { wm.requests++; wm_set(add, wm.maximized); }
            else if ((Atom)e.xclient.data.l[1] == wm.atoms[MAX_HORZ]) wm_set(wm.fullscreen, add);
        }
    }
    XSync(wm.dpy, False);
}

static void wm_supports_fullscreen(bool yes) {
    Atom list[] = { wm.atoms[NET_WM_STATE], wm.atoms[MAX_HORZ], wm.atoms[MAX_VERT], wm.atoms[FULLSCREEN] };
    XChangeProperty(wm.dpy, wm.root, wm.atoms[SUPPORTED], XA_ATOM, 32, PropModeReplace, (unsigned char *)list, yes ? 4 : 3);
    XSync(wm.dpy, False);
}

static bool wm_start(void) {
    static char *names[ATOMS] = { "_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN", "_NET_WM_STATE_MAXIMIZED_HORZ",
                                  "_NET_WM_STATE_MAXIMIZED_VERT", "_NET_SUPPORTED", "_NET_SUPPORTING_WM_CHECK" };
    wm.dpy = getenv("DISPLAY") ? XOpenDisplay(NULL) : NULL;
    if (!wm.dpy) return false;
    wm.root = DefaultRootWindow(wm.dpy);
    wm.screen_w = DisplayWidth(wm.dpy, DefaultScreen(wm.dpy));
    wm.screen_h = DisplayHeight(wm.dpy, DefaultScreen(wm.dpy));
    XSetErrorHandler(on_error);
    XSelectInput(wm.dpy, wm.root, SubstructureRedirectMask | SubstructureNotifyMask);
    XSync(wm.dpy, False);
    if (redirect_refused) return false;   /* a window manager runs here */
    XInternAtoms(wm.dpy, names, ATOMS, False, wm.atoms);
    wm.check = XCreateSimpleWindow(wm.dpy, wm.root, -10, -10, 1, 1, 0, 0, 0);
    XChangeProperty(wm.dpy, wm.root, wm.atoms[CHECK], XA_WINDOW, 32, PropModeReplace, (unsigned char *)&wm.check, 1);
    wm_supports_fullscreen(true);
    return true;
}

/* ---- the checks ---- */

/* Draws frames while the window manager works, for longer than the backend takes to settle. */
static void settle(cui_app *app) {
    double until = cui_time(cui_app_ui(app)) + 0.7;
    while (cui_time(cui_app_ui(app)) < until && cui_app_frame(app)) wm_pump();
}

static bool is_size(cui_app *app, int w, int h) {
    cui_vec2 size = cui_app_size(app);
    return (int)size.x == w && (int)size.y == h;
}

/** The saved placement is that of the window as it was opened, whatever happened since. */
static bool saves(cui_app *app, cui_window_state state) {
    cui_window_placement p;
    if (!cui_app_placement(app, &p)) return false;
    printf("  placement %d,%d %dx%d state %d\n", p.x, p.y, p.width, p.height, (int)p.state);
    return p.x == 90 && p.y == 70 && p.width == 400 && p.height == 300 && p.state == state;
}

static cui_app *open_app(cui_window_state state, bool fixed, bool fullscreen) {
    cui_window_placement at = { .x = 90, .y = 70, .width = 400, .height = 300, .has_position = true, .state = state };
    cui_app *app = cui_app_create(&(cui_app_desc){ .title = "X11 fullscreen", .placement = &at, .fixed_size = fixed,
                                                   .fullscreen = fullscreen, .continuous = true, .renderer = CUI_RENDERER_SOFTWARE });
    expect(app != NULL, "create the app");
    if (app) settle(app);
    return app;
}

static void enter_and_leave(void) {
    cui_app *app = open_app(CUI_WINDOW_NORMAL, false, false);
    if (!app) return;
    cui_app_fullscreen(app);
    settle(app);
    expect(cui_app_window_state(app) == CUI_WINDOW_FULLSCREEN && is_size(app, wm.screen_w, wm.screen_h), "fullscreen covers the screen");
    expect(saves(app, CUI_WINDOW_NORMAL), "fullscreen: the placement is the window's");
    wm.requests = 0;
    cui_app_fullscreen(app);
    settle(app);
    expect(wm.requests == 0 && cui_app_window_state(app) == CUI_WINDOW_FULLSCREEN, "a second call asks for nothing");
    cui_app_restore(app);
    settle(app);
    expect(cui_app_window_state(app) == CUI_WINDOW_NORMAL && is_size(app, 400, 300) && saves(app, CUI_WINDOW_NORMAL), "restore brings the window back");

    cui_app_fullscreen(app);
    settle(app);
    wm_set(false, false);   /* as a key of the window manager's does */
    settle(app);
    expect(cui_app_window_state(app) == CUI_WINDOW_NORMAL && is_size(app, 400, 300), "ended by the window manager: normal again");

    cui_app_maximize(app);
    settle(app);
    cui_app_fullscreen(app);
    settle(app);
    expect(cui_app_window_state(app) == CUI_WINDOW_FULLSCREEN && saves(app, CUI_WINDOW_MAXIMIZED), "fullscreen from maximized is saved as maximized");
    cui_app_restore(app);
    settle(app);
    expect(cui_app_window_state(app) == CUI_WINDOW_MAXIMIZED && saves(app, CUI_WINDOW_MAXIMIZED), "restore goes back to maximized, with its normal place");
    cui_app_destroy(app);
}

static void open_fullscreen(void) {
    cui_app *app = open_app(CUI_WINDOW_MAXIMIZED, false, true);
    if (!app) return;
    expect(cui_app_window_state(app) == CUI_WINDOW_FULLSCREEN && is_size(app, wm.screen_w, wm.screen_h), "cui_app_desc.fullscreen opens fullscreen");
    expect(saves(app, CUI_WINDOW_MAXIMIZED), "over a maximized window");
    cui_app_restore(app);
    settle(app);
    expect(cui_app_window_state(app) == CUI_WINDOW_MAXIMIZED, "and restores to it");
    cui_app_destroy(app);
}

static void fixed_size(void) {
    for (int from_start = 0; from_start < 2; from_start++) {
        cui_app *app = open_app(CUI_WINDOW_NORMAL, true, from_start);
        if (!app) return;
        if (!from_start) {
            expect(wm_size_fixed(), "a fixed-size window has a largest size");
            cui_app_fullscreen(app);
            settle(app);
        }
        expect(cui_app_window_state(app) == CUI_WINDOW_FULLSCREEN && is_size(app, wm.screen_w, wm.screen_h), "a fixed-size window goes fullscreen");
        cui_app_restore(app);
        settle(app);
        expect(is_size(app, 400, 300) && wm_size_fixed(), "and is fixed again after it");
        cui_app_destroy(app);
    }
}

static void not_supported(void) {
    wm_supports_fullscreen(false);
    cui_app *app = open_app(CUI_WINDOW_NORMAL, true, true);
    if (!app) return;
    wm.requests = 0;
    cui_app_fullscreen(app);
    settle(app);
    expect(wm.requests == 0 && cui_app_window_state(app) == CUI_WINDOW_NORMAL && is_size(app, 400, 300) && wm_size_fixed(),
           "a window manager without fullscreen: nothing changes");
    cui_app_destroy(app);
    wm_supports_fullscreen(true);
}

/* Not about fullscreen: an app's own calls on the window need the backend's connection. */
static void native_display(void) {
    cui_app *app = open_app(CUI_WINDOW_NORMAL, false, false);
    if (!app) return;
    Display *dpy = cui_app_native_display(app);
    XWindowAttributes at;
    expect(dpy && dpy != wm.dpy && XGetWindowAttributes(dpy, (Window)(uintptr_t)cui_app_native_window(app), &at) &&
           at.width == 400 && (at.your_event_mask & KeyPressMask), "the window and its display answer an Xlib call");
    cui_app_destroy(app);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!wm_start()) {
        printf("skip: no X11 display without a window manager\n");
        return 77;
    }
    enter_and_leave();
    open_fullscreen();
    fixed_size();
    not_supported();
    native_display();
    XCloseDisplay(wm.dpy);
    printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
