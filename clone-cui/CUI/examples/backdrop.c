/* Window backdrops: the platform's window, sidebar and popover materials, a
 * blur that follows focus, one that stays when unfocused, and a translucent
 * background. Press 1-7 or click a button to switch. CUI_BACKDROP=... picks
 * one at startup (window, sidebar, popover, blur, blur-always, translucent,
 * none; the Windows names mica, mica-alt, acrylic, acrylic-legacy and
 * transparent are accepted too).
 *
 * On supported Win32 software windows all modes keep the native frame.
 * Press D to switch themes or T to switch title bars on Win32. Set
 * CUI_CUSTOM_TITLE_BAR=1 to start with the app-drawn title bar.
 * Alt+F4 also closes the window when a layered fallback has no caption. */
#include <cui/cui.h>
#include <cui/cui_app.h>

#include <stdlib.h>
#include <string.h>

static const char *backdrop_name(cui_window_backdrop backdrop) {
    switch (backdrop) {
    case CUI_BACKDROP_WINDOW: return "Window";
    case CUI_BACKDROP_SIDEBAR: return "Sidebar";
    case CUI_BACKDROP_POPOVER: return "Popover";
    case CUI_BACKDROP_BLUR: return "Blur";
    case CUI_BACKDROP_BLUR_ALWAYS: return "Blur (always)";
    case CUI_BACKDROP_TRANSLUCENT: return "Translucent";
    default: return "Opaque";
    }
}

static cui_button_variant mode_variant(cui_window_backdrop current, cui_window_backdrop mode) {
    return current == mode ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
}

static cui_window_backdrop backdrop_from_env(void) {
    const char *v = getenv("CUI_BACKDROP");
    if (!v) return CUI_BACKDROP_WINDOW;
    if (!strcmp(v, "window") || !strcmp(v, "mica")) return CUI_BACKDROP_WINDOW;
    if (!strcmp(v, "sidebar") || !strcmp(v, "mica-alt")) return CUI_BACKDROP_SIDEBAR;
    if (!strcmp(v, "popover") || !strcmp(v, "acrylic")) return CUI_BACKDROP_POPOVER;
    if (!strcmp(v, "blur")) return CUI_BACKDROP_BLUR;
    if (!strcmp(v, "blur-always") || !strcmp(v, "acrylic-legacy")) return CUI_BACKDROP_BLUR_ALWAYS;
    if (!strcmp(v, "translucent") || !strcmp(v, "transparent")) return CUI_BACKDROP_TRANSLUCENT;
    if (!strcmp(v, "none")) return CUI_BACKDROP_NONE;
    return CUI_BACKDROP_WINDOW;
}

int main(void) {
    cui_window_backdrop requested = backdrop_from_env();
    const char *title_bar = getenv("CUI_CUSTOM_TITLE_BAR");
    cui_app *app = cui_app_create_with_backdrop(&(cui_app_desc){
        .title = "CUI backdrop",
        .width = 540,
        .height = 420,
        .follow_system_theme = true,
        .custom_title_bar = title_bar && !strcmp(title_bar, "1"),
    }, requested, 191);
    if (!app) return 1;
    bool win32 = !strcmp(cui_app_backend(app), "win32");
    bool caption_unavailable = false;
    float opacity = 191;
    while (cui_app_frame(app)) {
        cui_ctx *ui = cui_app_ui(app);
        cui_window_backdrop current = cui_app_backdrop(app);   /* can change after the first visible present */
        bool custom = cui_app_custom_title_bar(app);
        if (custom) cui_title_bar(ui, "title", .title = "CUI backdrop") {}
        bool dark = cui_get_theme_mode(ui) == CUI_THEME_DARK;
        bool toggle_theme = cui_key_pressed(ui, CUI_KEY_D);
        bool toggle_caption = win32 && cui_key_pressed(ui, CUI_KEY_T);
        int next = -1;   /* no selection this frame */
        if (cui_key_pressed(ui, CUI_KEY_1)) next = CUI_BACKDROP_WINDOW;
        if (cui_key_pressed(ui, CUI_KEY_2)) next = CUI_BACKDROP_SIDEBAR;
        if (cui_key_pressed(ui, CUI_KEY_3)) next = CUI_BACKDROP_POPOVER;
        if (cui_key_pressed(ui, CUI_KEY_4)) next = CUI_BACKDROP_TRANSLUCENT;
        if (cui_key_pressed(ui, CUI_KEY_5)) next = CUI_BACKDROP_NONE;
        if (cui_key_pressed(ui, CUI_KEY_6)) next = CUI_BACKDROP_BLUR_ALWAYS;
        if (cui_key_pressed(ui, CUI_KEY_7)) next = CUI_BACKDROP_BLUR;

        cui_column(ui, .pad = 24, .gap = 12, .width = CUI_FILL) {
            cui_heading(ui, "Window backdrop", 2);
            cui_secondary(ui, "The platform material shows through the window's background.");
            cui_row(ui, .gap = 8) {
                if (cui_button(ui, "Window", .variant = mode_variant(current, CUI_BACKDROP_WINDOW)))
                    next = CUI_BACKDROP_WINDOW;
                if (cui_button(ui, "Sidebar", .variant = mode_variant(current, CUI_BACKDROP_SIDEBAR)))
                    next = CUI_BACKDROP_SIDEBAR;
                if (cui_button(ui, "Popover", .variant = mode_variant(current, CUI_BACKDROP_POPOVER)))
                    next = CUI_BACKDROP_POPOVER;
            }
            cui_row(ui, .gap = 8) {
                if (cui_button(ui, "Blur", .variant = mode_variant(current, CUI_BACKDROP_BLUR)))
                    next = CUI_BACKDROP_BLUR;
                if (cui_button(ui, "Blur (always)", .variant = mode_variant(current, CUI_BACKDROP_BLUR_ALWAYS)))
                    next = CUI_BACKDROP_BLUR_ALWAYS;
                if (cui_button(ui, "Translucent", .variant = mode_variant(current, CUI_BACKDROP_TRANSLUCENT)))
                    next = CUI_BACKDROP_TRANSLUCENT;
            }
            cui_row(ui, .gap = 8) {
                if (cui_button(ui, "Opaque", .variant = mode_variant(current, CUI_BACKDROP_NONE)))
                    next = CUI_BACKDROP_NONE;
                if (cui_button(ui, "Dark theme", .selected = dark, .tooltip = "Toggle light or dark theme", .shortcut = "D"))
                    toggle_theme = true;
                if (win32 && cui_button(ui, "Custom title bar", .selected = custom, .tooltip = "Toggle native or custom title bar", .shortcut = "T"))
                    toggle_caption = true;
            }
            cui_textf(ui, "Current: %s (press 1-7)", backdrop_name(current));
            if (caption_unavailable) cui_secondary(ui, "The native title bar is unavailable in this mode.");
            if (requested != current)
                cui_textf(ui, "Requested: %s (not active)", backdrop_name(requested));
            if (current == CUI_BACKDROP_TRANSLUCENT) {
                cui_slider(ui, "Opacity", &opacity, 0, 255, .format = "%.0f");
                cui_app_set_backdrop_opacity(app, (uint8_t)opacity);
            }
            if (!custom && (current == CUI_BACKDROP_TRANSLUCENT || current == CUI_BACKDROP_BLUR_ALWAYS))
                cui_secondary(ui, "Alt+F4 closes the window, including when a fallback has no system title bar.");
        }
        if (toggle_theme) {
            cui_app_follow_system_theme(app, false);
            cui_set_theme(ui, dark ? CUI_THEME_LIGHT : CUI_THEME_DARK);
        }
        if (next >= 0) {
            requested = (cui_window_backdrop)next;
            (void)cui_app_set_backdrop(app, requested);
            caption_unavailable = false;
        }
        if (toggle_caption) {
            caption_unavailable = !cui_app_set_custom_title_bar(app, !custom);
            if (caption_unavailable) cui_request_redraw(ui);
        }
    }
    cui_app_destroy(app);
    return 0;
}
