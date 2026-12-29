/* cui_app for the browser: a demo app's main() calls cui_app_run, which only
 * records the frame callback. The page then drives it through web_host.c.
 * Each example is built with -Dmain=web_app_main. */
#include <cui/cui_app.h>
#include <string.h>
#include "web_host.h"

#define EXPORT(name) __attribute__((export_name(#name)))

static cui_app_desc app_desc;
static void (*app_frame)(cui_ctx *ui, void *user);
static void *app_user;

int web_app_main(void);
EXPORT(web_boot) int web_boot(void) { return web_app_main(); }

int cui_app_run(const cui_app_desc *desc, void (*frame)(cui_ctx *ui, void *user), void *user) {
    if (desc) app_desc = *desc;
    app_frame = frame;
    app_user = user;
    return 0;
}

int cui_app_run_with_backdrop(const cui_app_desc *desc, cui_window_backdrop backdrop, uint8_t opacity,
                              void (*frame)(cui_ctx *ui, void *user), void *user) {
    (void)backdrop; (void)opacity;
    return cui_app_run(desc, frame, user);
}

int web_content_count(void) { return app_frame ? 1 : 0; }
const char *web_content_name(int i) { (void)i; return app_desc.title ? app_desc.title : "CUI"; }
float web_content_width(int i) { (void)i; return app_desc.width ? (float)app_desc.width : 1080.0f; }
float web_content_height(int i) { (void)i; return app_desc.height ? (float)app_desc.height : 720.0f; }
int web_content_accent(int i) { (void)i; return (int)app_desc.accent; }
int web_content_theme(int i) { (void)i; return app_desc.theme == CUI_THEME_DARK ? 1 : 0; }
int web_content_warmup(int i) { (void)i; return 0; }
void web_content_input(int i, cui_ctx *ui, int f) { (void)i; (void)ui; (void)f; }
void web_content_build(int i, cui_ctx *ui, int f) {
    (void)i; (void)f;
    if (app_frame) app_frame(ui, app_user);
}

/* The rest of the app API, for code that calls it. */
cui_app *cui_app_create(const cui_app_desc *desc) { (void)desc; return NULL; }
cui_app *cui_app_create_with_backdrop(const cui_app_desc *desc, cui_window_backdrop backdrop, uint8_t opacity) {
    (void)backdrop; (void)opacity;
    return cui_app_create(desc);
}
void cui_app_destroy(cui_app *app) { (void)app; }
/** The browser drives its own frame loop. */
void cui_app_wake(cui_app *app) { (void)app; }
bool cui_app_frame(cui_app *app) { (void)app; return false; }
cui_ctx *cui_app_ui(cui_app *app) { (void)app; return NULL; }
/** Ignore live frame registration because the browser owns the resize loop. */
void cui_app_set_live_frame(cui_app *app, void (*frame)(cui_ctx *ui, void *user), void *user) { (void)app; (void)frame; (void)user; }
void cui_app_quit(cui_app *app) { (void)app; }
/** Ignore interception settings in the web host, which has no native close event. */
void cui_app_set_intercept_close(cui_app *app, bool intercept) { (void)app; (void)intercept; }
/** Report no pending native close request in the web host. */
bool cui_app_close_requested(cui_app *app) { (void)app; return false; }
void cui_app_set_title(cui_app *app, const char *title) { (void)app; (void)title; }
bool cui_app_set_custom_title_bar(cui_app *app, bool custom) { (void)app; (void)custom; return false; }
bool cui_app_custom_title_bar(cui_app *app) { (void)app; return false; }
void cui_app_follow_system_theme(cui_app *app, bool follow) { (void)app; (void)follow; }
bool cui_app_set_backdrop(cui_app *app, cui_window_backdrop backdrop) { (void)app; return app_frame && backdrop == CUI_BACKDROP_NONE; }
cui_window_backdrop cui_app_backdrop(cui_app *app) { (void)app; return CUI_BACKDROP_NONE; }
void cui_app_set_backdrop_opacity(cui_app *app, uint8_t opacity) { (void)app; (void)opacity; }
uint8_t cui_app_backdrop_opacity(cui_app *app) { (void)app; return 0; }
void cui_app_set_size(cui_app *app, int width, int height) { (void)app; (void)width; (void)height; }
cui_vec2 cui_app_size(cui_app *app) { (void)app; return (cui_vec2){ web_content_width(0), web_content_height(0) }; }
/* The page owns the window: nothing maximizes, minimizes, moves or restores it, or makes it fullscreen. */
void cui_app_maximize(cui_app *app) { (void)app; }
void cui_app_fullscreen(cui_app *app) { (void)app; }
void cui_app_minimize(cui_app *app) { (void)app; }
void cui_app_restore(cui_app *app) { (void)app; }
cui_window_state cui_app_window_state(cui_app *app) { (void)app; return CUI_WINDOW_NORMAL; }
void cui_app_set_position(cui_app *app, int x, int y) { (void)app; (void)x; (void)y; }
bool cui_app_placement(cui_app *app, cui_window_placement *out) { (void)app; (void)out; return false; }
bool cui_app_is_software(cui_app *app) { (void)app; return true; }
void cui_app_set_sw_threads(cui_app *app, int threads) { (void)app; (void)threads; }
void *cui_app_native_window(cui_app *app) { (void)app; return NULL; }
void *cui_app_native_display(cui_app *app) { (void)app; return NULL; }
const char *cui_app_backend(cui_app *app) { (void)app; return "web"; }
bool cui_app_file_dialog(cui_app *app, const cui_file_dialog_opts *opts, char *out, size_t cap) { (void)app; (void)opts; (void)out; (void)cap; return false; }
bool cui_app_open_url(const char *url) { (void)url; return false; }
bool cui_app_screenshot(cui_app *app, void *rgba, int width, int height) { (void)app; (void)rgba; (void)width; (void)height; return false; }
