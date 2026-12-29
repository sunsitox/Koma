#include <cui/cui.h>
#include <cui/cui_app.h>
#include <cui/cui_icons.h>
static void frame(cui_ctx *ui, void *user) {
    (void)user;
    cui_column(ui, .pad=0, .gap=0, .width=CUI_FILL, .height=CUI_FILL) {
        cui_row(ui, .pad=0, .gap=0, .width=CUI_FILL, .height=CUI_FILL) {
            cui_box(ui, .width=48, .height=CUI_FILL, .bg=CUI_COLOR_SURFACE) {
                cui_text(ui, "LEFT", .size=12);
            }
            cui_box(ui, .width=CUI_GROW(1), .height=CUI_FILL, .bg=CUI_COLOR_BACKGROUND) {
                cui_text(ui, "CENTER", .size=12);
            }
            cui_box(ui, .width=240, .height=CUI_FILL, .bg=CUI_COLOR_SURFACE) {
                cui_text(ui, "RIGHT", .size=12);
            }
        }
    }
}
int main(int argc, char **argv) {
    (void)argc;(void)argv;
    cui_app_desc cfg = {.title="test", .width=1100, .height=700};
    return cui_app_run(&cfg, frame, NULL);
}
