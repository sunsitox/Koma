#include <cui/cui.h>
#include <cui/cui_app.h>
#include <cui/cui_icons.h>
#include <stdio.h>
#include <string.h>

/* tool visibility */
static bool open_sel = true;
static bool open_rect = true;
static bool open_lazo = true;
static bool open_texto = true;
static bool open_mano = true;
static bool open_zoom = true;

/* panel visibility */
static bool open_bloques = true;
static bool open_detalle = true;
static bool open_tipos = true;
static bool open_capas = true;

/* collapse state */
static bool collapse_bloques = false;
static bool collapse_detalle = false;
static bool collapse_tipos = false;
static bool collapse_capas = false;

/* tab selection for right panel group */
static int right_tab = 0;

static void header_row(cui_ctx *ui, const char *title, bool *collapsed) {
    cui_row(ui, .pad = 4, .gap = 4, .width = CUI_FILL, .bg = CUI_COLOR_SURFACE) {
        if (cui_icon_button(ui, *collapsed ? CUI_ICON_CHEVRON_RIGHT : CUI_ICON_CHEVRON_DOWN, .size = CUI_SIZE_SM)) {
            *collapsed = !*collapsed;
        }
        cui_text(ui, title, .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
    }
}

static void frame(cui_ctx *ui, void *user) {
    (void)user;
    cui_column(ui, .pad = 0, .gap = 0, .width = CUI_FILL, .height = CUI_FILL) {
        /* top action bar */
        cui_row(ui, .pad = 6, .gap = 6, .width = CUI_FILL, .bg = CUI_COLOR_SURFACE) {
            cui_button(ui, "Abrir imagen...", .icon = CUI_ICON_FOLDER_OPEN, .tooltip = "Abrir imagen");
            cui_button(ui, "Detectar texto", .icon = CUI_ICON_SEARCH, .variant = CUI_BUTTON_PRIMARY);
            cui_button(ui, "Traducir todo", .icon = CUI_ICON_TYPE);
            cui_spacer(ui);
            cui_icon_button(ui, CUI_ICON_SETTINGS, .tooltip = "Configuracion", .size = CUI_SIZE_SM);
        }
        /* menu bar */
        cui_menu_bar_begin(ui, "menubar", NULL);
        if (cui_menu_bar_menu_begin(ui, "Archivo", NULL)) {
            if (cui_menu_item(ui, "Abrir imagen...", .icon = CUI_ICON_FOLDER_OPEN)) { }
            cui_menu_bar_menu_end(ui);
        }
        if (cui_menu_bar_menu_begin(ui, "Ver", NULL)) {
            if (cui_menu_item(ui, "Seleccion", .checked = open_sel)) open_sel = !open_sel;
            if (cui_menu_item(ui, "Rectangulo", .checked = open_rect)) open_rect = !open_rect;
            if (cui_menu_item(ui, "Lazo", .checked = open_lazo)) open_lazo = !open_lazo;
            if (cui_menu_item(ui, "Texto", .checked = open_texto)) open_texto = !open_texto;
            if (cui_menu_item(ui, "Mano", .checked = open_mano)) open_mano = !open_mano;
            if (cui_menu_item(ui, "Zoom", .checked = open_zoom)) open_zoom = !open_zoom;
            if (cui_menu_item(ui, "Bloques", .checked = open_bloques)) open_bloques = !open_bloques;
            if (cui_menu_item(ui, "Detalle", .checked = open_detalle)) open_detalle = !open_detalle;
            if (cui_menu_item(ui, "Tipografias", .checked = open_tipos)) open_tipos = !open_tipos;
            if (cui_menu_item(ui, "Capas", .checked = open_capas)) open_capas = !open_capas;
            cui_menu_bar_menu_end(ui);
        }
        cui_menu_bar_end(ui);

        /* main body: left tool rail | canvas | right panels */
        cui_row(ui, .pad = 0, .gap = 0, .width = CUI_FILL, .height = CUI_FILL) {
            /* left tool rail (narrow, icons only, like Photoshop) */
            if (open_sel || open_rect || open_lazo || open_texto || open_mano || open_zoom) {
                cui_column(ui, .pad = 4, .gap = 2, .width = 48, .bg = CUI_COLOR_SURFACE) {
                    if (open_sel) {
                        cui_icon_button(ui, CUI_ICON_MOVE, .tooltip = "Seleccion (V)", .selected = true, .size = CUI_SIZE_SM);
                    }
                    if (open_rect) {
                        cui_menu(ui, "", .icon = CUI_ICON_BOX, .placement = CUI_PLACE_RIGHT_START) {
                            cui_menu_item(ui, "Rectangulo", .icon = CUI_ICON_BOX);
                            cui_menu_item(ui, "Elipse", .icon = CUI_ICON_CIRCLE);
                            cui_menu_item(ui, "Poligono", .icon = CUI_ICON_CIRCLE_DOT);
                        }
                    }
                    if (open_lazo) {
                        cui_icon_button(ui, CUI_ICON_CHEVRON_RIGHT, .tooltip = "Lazo (L)", .size = CUI_SIZE_SM);
                    }
                    if (open_texto) {
                        cui_icon_button(ui, CUI_ICON_TYPE, .tooltip = "Texto (T)", .size = CUI_SIZE_SM);
                    }
                    if (open_mano) {
                        cui_icon_button(ui, CUI_ICON_MOVE, .tooltip = "Mano (H)", .size = CUI_SIZE_SM);
                    }
                    if (open_zoom) {
                        cui_icon_button(ui, CUI_ICON_SEARCH, .tooltip = "Zoom (Z)", .size = CUI_SIZE_SM);
                    }
                }
            }

            /* canvas (main area) */
            cui_box(ui, .width = CUI_GROW(1), .max_width = 700, .height = CUI_FILL, .bg = CUI_COLOR_BACKGROUND) {
                cui_column(ui, .gap = 4, .align = CUI_ALIGN_CENTER, .width = CUI_FILL, .height = CUI_FILL) {
                    cui_text(ui, "Area de imagen (placeholder)", .size = 16, .color = CUI_COLOR_TEXT_SECONDARY);
                    cui_text(ui, "Arrastra una imagen o usa \"Abrir imagen...\"", .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
                }
            }

            /* right panels (collapsible, stacked vertically, like Photoshop) */
            cui_column(ui, .pad = 6, .gap = 4, .width = 280, .bg = CUI_COLOR_SURFACE) {
                if (open_bloques) {
                    header_row(ui, "Bloques", &collapse_bloques);
                    if (!collapse_bloques) {
                        cui_column(ui, .pad = 6, .gap = 4, .width = CUI_FILL) {
                            cui_text(ui, "Bloques detectados: 3", .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
                            cui_text(ui, "- Hola mundo", .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
                            cui_text(ui, "- Texto de ejemplo", .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
                        }
                    }
                    cui_separator(ui);
                }
                if (open_detalle) {
                    header_row(ui, "Detalle", &collapse_detalle);
                    if (!collapse_detalle) {
                        cui_column(ui, .pad = 6, .gap = 4, .width = CUI_FILL) {
                            cui_text(ui, "Original: Hola mundo", .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
                            cui_text(ui, "Traduccion: Hello world", .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
                            cui_text(ui, "Fuente: Arial 12", .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
                        }
                    }
                    cui_separator(ui);
                }
                if (open_tipos) {
                    header_row(ui, "Tipografias", &collapse_tipos);
                    if (!collapse_tipos) {
                        cui_column(ui, .pad = 6, .gap = 4, .width = CUI_FILL) {
                            cui_text(ui, "- Arial", .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
                            cui_text(ui, "- Noto Sans", .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
                            cui_text(ui, "- Source Han Sans", .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
                        }
                    }
                    cui_separator(ui);
                }
                if (open_capas) {
                    header_row(ui, "Capas", &collapse_capas);
                    if (!collapse_capas) {
                        cui_column(ui, .pad = 6, .gap = 4, .width = CUI_FILL) {
                            cui_text(ui, "Capa 1 (fondo)", .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
                            cui_text(ui, "Capa 2 (texto)", .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
                            cui_text(ui, "Capa 3 (seleccion)", .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
                        }
                    }
                }
            }
        }

        /* status bar */
        cui_status_bar_begin(ui, "status", NULL);
        cui_status_bar_text(ui, "Listo");
        cui_status_bar_spacer(ui);
        cui_status_bar_text(ui, "Bloques: 3");
        cui_status_bar_text(ui, "Zoom: 100%");
        cui_status_bar_end(ui);
    }
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    cui_app_desc cfg = {
        .title = "Koma CUI (clon)",
        .width = 1100,
        .height = 700,
    };
    return cui_app_run(&cfg, frame, NULL);
}
