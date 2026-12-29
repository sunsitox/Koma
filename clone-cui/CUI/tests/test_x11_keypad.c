/* Keypad keys on X11 follow Num Lock: with it on, keypad 4 types a 4 and is no arrow key,
 * and a release ends the key its press began, though Shift or Num Lock changed between them. */
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <cui/cui_app.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

/** Report one check and retain failures for the exit status. */
static void expect(bool ok, const char *what) {
    printf("%s: %s\n", ok ? "ok" : "fail", what);
    if (!ok) failures++;
}

/** Send one key event to the app's window from another connection, then let the app read it. */
static bool send_key(cui_app *app, Display *display, unsigned keycode, unsigned state, bool down) {
    XEvent event = { 0 };
    event.xkey.type = down ? KeyPress : KeyRelease;
    event.xkey.display = display;
    event.xkey.window = (Window)(uintptr_t)cui_app_native_window(app);
    event.xkey.root = DefaultRootWindow(display);
    event.xkey.keycode = keycode;
    event.xkey.state = state;
    event.xkey.same_screen = True;
    bool sent = XSendEvent(display, event.xkey.window, False, NoEventMask, &event) != 0;
    XSync(display, False);
    return sent && cui_app_frame(app);
}

int main(void) {
    if (!getenv("DISPLAY")) return 77;
    Display *display = XOpenDisplay(NULL);
    if (!display) return 77;
    unsigned keycode = XKeysymToKeycode(display, XK_KP_Left);
    unsigned num_lock = XkbKeysymToModifiers(display, XK_Num_Lock);
    if (!keycode || !num_lock) {
        printf("skip: the server's keymap has no keypad 4 or no Num Lock\n");
        XCloseDisplay(display);
        return 77;
    }
    cui_app_desc desc = { .title = "Keypad", .hidden = true, .renderer = CUI_RENDERER_SOFTWARE };
    cui_app *app = cui_app_create(&desc);
    expect(app != NULL, "create the app");
    if (!app) return 1;
    cui_ctx *ui = cui_app_ui(app);
    expect(cui_app_frame(app), "draw the first frame");

    expect(send_key(app, display, keycode, num_lock, true) && !cui_key_down(ui, CUI_KEY_LEFT),
           "keypad 4 with Num Lock on is no Left key");
    expect(send_key(app, display, keycode, num_lock, false) && !cui_key_down(ui, CUI_KEY_LEFT), "and its release is none");

    expect(send_key(app, display, keycode, 0, true) && cui_key_down(ui, CUI_KEY_LEFT), "keypad 4 with Num Lock off is Left");
    expect(send_key(app, display, keycode, 0, false) && !cui_key_down(ui, CUI_KEY_LEFT), "and its release ends it");

    expect(send_key(app, display, keycode, 0, true) && cui_key_down(ui, CUI_KEY_LEFT), "Left again");
    expect(send_key(app, display, keycode, num_lock, false) && !cui_key_down(ui, CUI_KEY_LEFT),
           "Num Lock turned on while it is held: the release still ends Left");

    expect(send_key(app, display, keycode, num_lock | ShiftMask, true) && cui_key_down(ui, CUI_KEY_LEFT),
           "Shift with Num Lock on makes keypad 4 Left");
    expect(send_key(app, display, keycode, num_lock, false) && !cui_key_down(ui, CUI_KEY_LEFT),
           "Shift let go first: the release still ends Left");

    cui_app_destroy(app);
    XCloseDisplay(display);
    printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
