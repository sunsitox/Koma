# Custom components

When the built-in components are not enough, you can build your own with the same tools they use: boxes, a canvas with a 2D drawing API, per component state and springs.

## Compose first

Most "custom" components are compositions. A settings row:

```c
static bool setting_row(cui_ctx *ui, const char *title, const char *desc, bool *value) {
    bool changed = false;
    cui_push_id(ui, title);
    cui_row(ui, .gap = 16, .pad_y = 12) {
        cui_column(ui, .width = CUI_FILL, .gap = 2) {
            cui_label(ui, title);
            cui_text(ui, desc, .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
        }
        changed = cui_switch(ui, "##toggle", value);
    }
    cui_pop_id(ui);
    return changed;
}
```

## Canvas

`cui_canvas` reserves a box, reports interaction and calls your paint function with the final rectangle after layout.

```c
typedef struct { float level; } meter_data;

static void paint_meter(cui_ctx *ui, cui_rect r, void *user) {
    meter_data *d = user;
    cui_draw_rect(ui, r, CUI_CORNERS(r.h / 2), CUI_COLOR_SURFACE_MUTED);
    cui_rect fill = { r.x, r.y, r.w * d->level, r.h };
    cui_draw_rect(ui, fill, CUI_CORNERS(r.h / 2), CUI_COLOR_ACCENT);
}

meter_data d = { cui_animate(ui, cui_make_id(ui, "level"), level) };   /* smoothed */
cui_canvas_result c = cui_canvas(ui, "meter", CUI_FILL, CUI_PX(8), paint_meter, &d, sizeof d);
if (c.pressed) level = c.mouse.x / c.rect.w;
```

The user data is shallow-copied (pass `sizeof`), because painting happens at the end of the frame. If it contains pointers to temporary data, use `cui_frame_strdup` or `cui_frame_alloc` to keep the pointed-to data alive through paint. A zero or unrepresentable allocation size returns `NULL` without consuming frame memory. `cui_canvas_result` has `rect`, `hovered`, `pressed`, `clicked` and `mouse`. `rect` is where the canvas was in the previous frame's layout, in window points, and `mouse` is the pointer relative to its top-left corner. The paint callback gets this frame's final rectangle, which differs from `rect` when the canvas moved or resized; for hits kept in window coordinates, use `cui_mouse_pos`. The canvas clips to its rectangle.

### Keyboard focus

Pass `cui_canvas_ex` the option `.focusable = true` to make the canvas a
Tab stop. Enter and Space activate it like a button. Set
`.component_input = true` as well to route keys and committed text through
[your app's input handler](integration.md#component-input).

```c
const cui_canvas_opts opts = { .focusable = true, .component_input = true };
cui_canvas_ex(ui, "map", CUI_FILL, CUI_PX(240), paint_map, &data, sizeof data, &opts);
if (focus_map) cui_request_component_focus(ui, cui_last_id(ui));
```

The focus request takes effect at the end of the frame if the target canvas
was submitted and enabled. Use `cui_focus_visible(ui, id)` in the painter to
decide when to draw a focus ring. A painter can also use `cui_set_cursor` for
a resize grip or other hit area. CUI starts each frame with the arrow cursor,
so request the cursor each frame it applies.

### Wheel input

A canvas that zooms, pans or scrolls its own drawing takes the wheel in two steps: the paint function marks the part that takes it with `cui_wheel_region`, and the build code takes the wheel aimed there with `cui_wheel_take`. Over the region the wheel stops at the canvas instead of scrolling an enclosing scroll area or the page; everywhere else it scrolls as before.

```c
typedef struct { cui_id wheel; float zoom; } map_data;

static void paint_map(cui_ctx *ui, cui_rect r, void *user) {
    map_data *d = user;
    cui_wheel_region(ui, d->wheel, r);              /* the whole canvas takes the wheel */
    /* ... draw at d->zoom ... */
}

cui_id wheel_id = cui_make_id(ui, "map wheel");
cui_vec2 wheel;
if (cui_wheel_take(ui, wheel_id, &wheel)) zoom *= powf(1.15f, wheel.y);   /* +y is up: zoom in */
map_data d = { wheel_id, zoom };                /* after the take: the canvas copies d */
cui_canvas(ui, "map", CUI_FILL, CUI_PX(240), paint_map, &d, sizeof d);
```

The delta is in lines with +y up, as `cui_input_scroll` gives it; a trackpad sends fractions and an x part too. Take the wheel before `cui_canvas`, as above: the canvas copies its user data, so a zoom changed after the call reaches the paint function only on the next frame. Taking it consumes it, so take it once per frame, in the scope the canvas was built in: a canvas built inside a disabled scope marks no region, and `cui_wheel_take` returns false inside a disabled scope, so the wheel scrolls the page and the canvas does not zoom or pan. On the one frame a canvas turns disabled, a wheel already aimed at its region by the previous frame is dropped: neither the canvas nor the page moves. The paint function sees `cui_is_disabled` of the scope the canvas was built in, so it can draw itself dimmed. Like every hit area, the region is the one painted on the previous frame, so a canvas starts taking the wheel one frame after it first appears. Give the region an id of its own, not the canvas's: the region keeps scroll state under that id, the way a scroll area does.

## Drawing API

All coordinates are in points; CUI handles the display scale.

| Function | |
|---|---|
| `cui_draw_rect(ui, r, radius, color)` | Filled rectangle with per corner radii (`CUI_CORNERS(8)` or `(cui_corners){ tl, tr, br, bl }`) |
| `cui_draw_rect_border(ui, r, radius, fill, border, width)` | Fill and border in one shape |
| `cui_draw_rect_gradient(ui, r, radius, top, bottom)` | Vertical gradient |
| `cui_draw_shadow(ui, r, radius, blur, spread, offset, color)` | Gaussian shadow |
| `cui_draw_circle(ui, center, radius, color)` | |
| `cui_draw_line(ui, a, b, thickness, color)` | Anti-aliased |
| `cui_draw_polyline(ui, points, n, thickness, color, closed)` | With joins |
| `cui_draw_polygon(ui, points, n, color)` | Convex, anti-aliased |
| `cui_draw_arc(ui, center, radius, a0, a1, thickness, color)` | Angles in radians |
| `cui_draw_text(ui, font, size, pos, color, text, len)` | `len` -1 for the whole string |
| `cui_draw_icon(ui, CUI_ICON_*, rect, size, color)` | Centered in `rect` |
| `cui_draw_image(ui, texture, rect, uv, radius, tint)` | Rounded images too |
| `cui_push_clip(ui, r)` / `cui_pop_clip(ui)` | Nest up to 64 deep; a push past that keeps the clip around it, and its pop still matches it |
| `cui_measure_text(ui, font, size, text, len)` | Width, height and metrics |

Rounded rectangles and shadows are signed distance fields evaluated per pixel: corners are smooth at any size, and a border is part of the same shape, so there are no seams.

## State

Store whatever you need between frames under an id. The memory is zeroed on first use and freed a few seconds after the component stops appearing.

```c
typedef struct { int clicks; cui_spring wobble; } my_state;
my_state *st = cui_state(ui, cui_make_id(ui, "fancy"), sizeof *st);
st->clicks++;
```

## Animation

```c
float x = cui_animate(ui, id, target);                          /* smooth spring, no overshoot */
float y = cui_animate_spring(ui, id, target, 0.42f, 0.16f);     /* duration in seconds, bounce 0..1 */
```

Both request new frames while moving and stop when settled, so idle apps stay idle. Reduced motion makes them snap.

## Interaction model

For fully custom widgets, use the canvas result or `cui_last_hovered`. Hit testing uses the rectangles from the previous frame and honours overlays: a component under an open dialog or menu never sees the mouse. Built-in components manage their keyboard focus and focus ring. Custom canvases
can opt into [keyboard focus](#keyboard-focus) and [wheel input](#wheel-input).
