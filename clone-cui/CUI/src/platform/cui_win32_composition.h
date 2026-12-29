/* Private Win32 presenter for premultiplied software frames. */
#ifndef CUI__WIN32_COMPOSITION_H
#define CUI__WIN32_COMPOSITION_H

#include <stdbool.h>
#include <windows.h>

#ifndef WS_EX_NOREDIRECTIONBITMAP
#define WS_EX_NOREDIRECTIONBITMAP 0x00200000L
#endif

typedef struct cui__win32_comp cui__win32_comp;
cui__win32_comp *cui__win32_comp_create(HWND hwnd, int width, int height);
void cui__win32_comp_destroy(cui__win32_comp *c);
bool cui__win32_comp_blur(cui__win32_comp *c, bool enabled);
bool cui__win32_comp_blur_attached(const cui__win32_comp *c);
bool cui__win32_comp_update_blur(cui__win32_comp *c);   /* attach or resize blur after presenting the foreground */
bool cui__win32_comp_present(cui__win32_comp *c, const void *pixels, int width, int height,
                             int stride, int radius, bool round_top);

#endif
