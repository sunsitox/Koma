# Building an app

[Getting started](getting-started.md) opens a window and the [tutorial](tutorial.md) builds a small app. This page covers what comes next: the window, when frames happen, what components hand back, work on other threads, and shipping. [Recipes](recipes.md) has complete programs for the common cases.

## Two ways to run

The callback form creates the window, calls your function for every frame and cleans up. Use it unless you need the loop yourself.

```c
static void frame(cui_ctx *ui, void *user) { /* components */ }

int main(void) {
    return cui_app_run(&(cui_app_desc){ .title = "Notes", .width = 900, .height = 600 }, frame, NULL);
}
```

The loop form gives you the loop, for a program that has its own work to do between frames:

```c
cui_app *app = cui_app_create(&(cui_app_desc){ .title = "Notes" });
if (!app) return 1;
while (cui_app_frame(app)) {
    cui_ctx *ui = cui_app_ui(app);
    /* components */
}
cui_app_destroy(app);
```

`cui_app_frame` shows the previous frame, waits until there is something to do, and starts the next one. It returns false once the window is closed, or on macOS when the app is quit from its menu, with Cmd-Q, from the Dock or by AppleScript, so the code after the loop always runs. The callback form also gives smooth live resizing on Windows and macOS: the content keeps redrawing while the user drags the window's edge. A loop gets the same with `cui_app_set_live_frame(app, frame, user)`: while the system holds the loop, CUI begins a frame, calls `frame` and presents it. Pass the function your loop calls to build its components. Live frames are ordinary frames, so a component `frame` leaves out loses its state (a scroll position, a text cursor) after a few seconds of dragging. `cui_app_frame` called from `frame` starts no frame, and `frame` must not destroy the app. `NULL` shows the last frame again.

`cui_app_desc` sets up the window. Every field is optional:

| Field | Meaning |
|---|---|
| `title` | The window's title. Default "CUI". |
| `width`, `height` | The size in points, default 1080 by 720. A point is one pixel at 100% scale and two on a 2x display. |
| `min_width`, `min_height` | The smallest size the user can resize to, default 360 by 280. |
| `fixed_size` | The window cannot be resized. |
| `continuous` | Draw every frame even when nothing changes, for games and video. |
| `no_vsync` | With OpenGL, do not wait for the display. Frames are still capped at 120 Hz or the refresh rate. |
| `hidden` | Create the window without showing it, for tests. |
| `renderer` | `CUI_RENDERER_AUTO` (default), `CUI_RENDERER_OPENGL`, `CUI_RENDERER_SOFTWARE` or `CUI_RENDERER_GPU` (Direct3D 12, Vulkan or Metal, in builds that have it; OpenGL if it cannot start). |
| `theme`, `accent` | The theme and accent to start with. |
| `follow_system_theme` | Use the system's light or dark setting where the platform reports it. `cui_app_follow_system_theme` turns it on or off while the app runs. |
| `app_id` | Linux: the name of the app's `.desktop` file without ".desktop", such as "org.example.Notes", so the desktop shows the app's name and icon for the window. See [Your app's name and icon on Linux](getting-started.md#your-apps-name-and-icon-on-linux). |
| `placement` | Where to open: a placement saved with `cui_app_placement`, so the window reopens with the size, place and maximized state it had. See [Reopen where it was](#reopen-where-it-was). |
| `custom_title_bar` | The app draws the title bar with `cui_title_bar` instead of the system. See [Your own title bar](#your-own-title-bar). |
| `load_system_cjk` | Load the system's Chinese, Japanese and Korean font as a fallback. Off by default, as it takes 17 to 20 MB of memory. See [Text in other languages](integration.md#text-in-other-languages). |
| `fullscreen` | Open fullscreen, as `cui_app_fullscreen` does; `width` and `height`, or `placement`, are what the window goes back to. See [Fullscreen](#fullscreen). |

## The window

```c
cui_app_set_title(NULL, "Notes: release plan");
cui_app_set_size(NULL, 1200, 800);
cui_vec2 size = cui_app_size(NULL);      /* in points */
if (cui_button(ui, "Quit")) cui_app_quit(NULL);
```

`NULL` means the app that is running, which is how a `cui_app_run` callback reaches its window. With the loop form you can pass your `cui_app *` instead. `cui_app_quit` ends the loop after the current frame.

`cui_app_maximize` maximizes the window, as its maximize button does. To open maximized, call it right after `cui_app_create`, or once on the first frame of a `cui_app_run` callback. It does nothing for a `fixed_size` window, or on Linux under a window manager that does not support it.

```c
static bool started;
if (!started) { cui_app_maximize(NULL); started = true; }
```

`cui_app_minimize` minimizes the window and `cui_app_restore` undoes a maximize or a minimize: a minimized window comes back as it was, maximized or not. `cui_app_window_state` says whether the window is normal, maximized, minimized or [fullscreen](#fullscreen), and `cui_app_set_position` moves it. On Linux the window manager carries these out in its own time, so a change can take a few frames to show, and a window manager without the support ignores it.

```c
if (cui_button(ui, "Minimize")) cui_app_minimize(NULL);
if (cui_app_window_state(NULL) == CUI_WINDOW_MAXIMIZED && cui_button(ui, "Restore")) cui_app_restore(NULL);
```

For a translucent or system-material background, use `cui_app_create_with_backdrop` or `cui_app_run_with_backdrop`, or switch at runtime with `cui_app_set_backdrop`. See [Window backgrounds](platform.md#window-backgrounds) for the roles and fallbacks.

`cui_app_is_software` says whether the software renderer draws the window. It uses as many threads as the machine has cores, up to 8; `cui_app_set_sw_threads(app, threads)` changes that, for example to leave cores to the app's own work. `1` draws on the window thread alone, and values outside 1 to 32 are clamped. Call it on the window thread, at any time; a window drawn by OpenGL or a GPU API ignores it.

### Fullscreen

`cui_app_fullscreen` fills the display the window is on with its content, without title bar, border or taskbar, and `cui_app_restore` goes back to the size, the place and the maximized state it had. `cui_app_window_state` is `CUI_WINDOW_FULLSCREEN` in between, so F11 is:

```c
if (cui_key_pressed(ui, CUI_KEY_F11)) {
    if (cui_app_window_state(NULL) == CUI_WINDOW_FULLSCREEN) cui_app_restore(NULL);
    else cui_app_fullscreen(NULL);
}
```

To open fullscreen, set `.fullscreen = true` in `cui_app_desc`. The display keeps its resolution, and a `fixed_size` window goes fullscreen too. While the window is fullscreen, `cui_app_maximize`, `cui_app_set_size` and `cui_app_set_position` do nothing; one minimized from fullscreen comes back fullscreen. Fullscreen hides the system's title bar with its close button, so give people a visible way back or out.

The user and the window manager can enter and leave fullscreen as well, and `cui_app_window_state` follows. [Platforms](platform.md#fullscreen) says what each system does.

### Reopen where it was

Save `cui_app_placement` before the window closes and hand it back as `cui_app_desc.placement`. The window then opens with the size and place it had, and maximized if it was:

```c
/* when the app closes, before cui_app_destroy: keep this in the app's settings */
cui_window_placement saved;
cui_app_placement(app, &saved);

/* when it starts again */
cui_app *next = cui_app_create(&(cui_app_desc){ .title = "Notes", .placement = &saved });
```

A placement holds the size and place the window has when it is neither maximized, minimized nor fullscreen, and whether it is maximized, so a window closed maximized reopens maximized and restores to its normal size. For a minimized window it holds the state the window comes back in: one closed from the taskbar reopens maximized if it was minimized from maximized. For a fullscreen window it holds the window underneath, not the display's size; an app that wants to reopen fullscreen saves that itself and sets `.fullscreen`. The size is in points; the position is the top-left corner of the window's content in desktop coordinates (pixels on Windows and X11, points on macOS), only to be passed back. A place on a monitor that is no longer there is left to the system. Wayland lets a window neither read nor choose its place: there `has_position` is false and the compositor places the window.

### Asking before it closes

An app with unsaved work can keep the window open when the user closes it, and ask first. With `cui_app_set_intercept_close(app, true)`, a request to close keeps the loop running and `cui_app_close_requested(app)` returns true once; `cui_app_quit(app)` then closes the window. Requests that come before the app reads the flag count as one.

```c
cui_app_set_intercept_close(app, true);
bool asking = false;
while (cui_app_frame(app)) {
    cui_ctx *ui = cui_app_ui(app);
    if (cui_app_close_requested(app)) {
        if (saved) cui_app_quit(app);
        else asking = true;
    }
    cui_dialog(ui, "Save changes?", &asking) {
        cui_dialog_footer(ui) {
            if (cui_button(ui, "Don't save")) cui_app_quit(app);
            if (cui_button(ui, "Cancel")) asking = false;
            if (cui_button(ui, "Save", .variant = CUI_BUTTON_PRIMARY) && save()) cui_app_quit(app);
        }
    }
    /* components */
}
```

A request to close is the window's close button, Alt+F4 on Windows and Linux, the close button of [`cui_title_bar`](components-more.md#title-bar), and on macOS also Quit from the menu, Cmd-Q, the Dock and AppleScript. On the SDL backends, Ctrl-C in the terminal that started the app and a SIGTERM (`kill`) are one too, because SDL reports them as a quit. A `cui_app_run` callback turns it on with `cui_app_set_intercept_close(NULL, true)`. Turning it off drops a pending request. Phones have no close request.

### Your own title bar

With `.custom_title_bar = true` the system's title bar goes and the app draws one with [`cui_title_bar`](components-more.md#title-bar), with its own controls beside the window buttons. The window keeps its border, shadow and resizing on every edge, the bar's empty space moves it, a double click there maximizes it, and on Windows 11 the maximize button opens the snap layouts. In a fullscreen window the bar does not move the window, and the maximize button is a restore button that leaves fullscreen. This works on Windows. Everywhere else the system keeps its title bar and `cui_title_bar` is an ordinary bar without window buttons, so the same layout works there. Run [`examples/titlebar.c`](../examples/titlebar.c), and with `--system-frame` to compare.

Win32 software windows created with `cui_app_create_with_backdrop` keep their native frame across all backdrop modes when DirectComposition is available. On the fallback path, `CUI_BACKDROP_TRANSLUCENT` and `CUI_BACKDROP_BLUR_ALWAYS` use a layered window with no system title bar, border, or shadow. Set `.custom_title_bar = true` and draw `cui_title_bar` if you need a caption on that path. On Win32, call `cui_app_set_custom_title_bar(app, true)` or `cui_app_set_custom_title_bar(app, false)` on the window thread to switch captions without recreating the window. Use `cui_app_custom_title_bar(app)` to check whether to draw `cui_title_bar`. If a switch changes the client size during a frame, CUI does not present that frame; the next frame uses the new size. See [Platforms](platform.md#window-backgrounds) and [`examples/backdrop.c`](../examples/backdrop.c).

```c
cui_app_run(&(cui_app_desc){ .title = "Workspace", .custom_title_bar = true }, frame, NULL);
```

`cui_app_native_window` returns the system's handle (an `HWND`, an `NSWindow *`, an X11 `Window`, a Wayland `wl_surface *`, an `SDL_Window *` or a `GLFWwindow *`) for the things CUI does not wrap, such as a window icon or a system tray entry. An X11 or Wayland call also needs the connection the window belongs to: `cui_app_native_display` returns the X11 backend's `Display *` or the Wayland backend's `wl_display *`, which must stay open, and `NULL` everywhere else. `cui_app_backend` names the backend in use.

File dialogs, opening links and screenshots are in [Getting started](getting-started.md#7-files-and-links).

## When frames happen

A CUI app is event driven. A frame is drawn when there is input, while something animates, and when a component needs one (a blinking caret, a tooltip's delay, a toast about to leave). Otherwise the app sleeps and uses no CPU.

This means your frame function is not called on a clock. If something of yours changes with time, say so:

```c
cui_request_wakeup(ui, 1.0f);    /* a frame within a second, even with no input */
```

Call it every frame for as long as you need it. Use it for a clock, a countdown, or data you poll. `cui_request_redraw(ui)` asks for one more frame right away, and `.continuous = true` in `cui_app_desc` draws every frame. `cui_time(ui)` is the app's clock in seconds, and `cui_delta_time(ui)` the time since the last frame.

Do not do slow work in the frame function. Reading a large file or waiting on the network there freezes the window, because nothing is drawn until the function returns.

## Other threads

Keep the `cui_ctx` on the window thread. A worker can publish a result with an atomic or a mutex. In the loop form, give the worker the `cui_app *` and call `cui_app_wake(app)` after publishing. The window can sleep between results. Wakes before the next frame share that frame. Passing `NULL` does nothing.

Only `cui_app_wake` may run on the worker. Join the worker before `cui_app_destroy`. [Recipes](recipes.md#a-long-task-on-another-thread) shows the whole program.

The callback form (`cui_app_run`) gives you no app pointer to pass to the worker. While work is pending, call `cui_request_wakeup` from each frame to check for results, or switch to the loop form.

## What components hand back

Every component returns what happened in this frame. The forms repeat across the library:

| Returns | Meaning | Examples |
|---|---|---|
| `bool` | true on the frame it is clicked, or on the frame it changes the value you passed | `cui_button`, `cui_checkbox`, `cui_select`, `cui_slider` |
| `int` index | the item chosen this frame, or -1 | `cui_breadcrumb`, `cui_command_palette`, `cui_reactions` |
| `int` flags | several things at once, tested with `&` | `cui_input`: `CUI_CHANGED`, `CUI_SUBMITTED`, `CUI_FOCUSED`, `CUI_BLURRED` |
| a result struct | the larger components, with one field per event | `cui_markdown`, `cui_code_editor`, `cui_trace_view` |

A value you pass by pointer (`bool *`, `int *`, `float *`, a text buffer) is yours. The component reads it to draw and writes it when the user changes it, so the same variable can be changed by your own code at any time. Each component's page lists what it returns and the fields of its result.

## Turning parts of the screen off

Everything inside a disabled scope is greyed out and takes no input:

```c
cui_disabled_scope(ui, !signed_in) {
    cui_input(ui, "comment", comment, sizeof comment, .placeholder = "Add a comment");
    cui_button(ui, "Post");
}
```

Most components also take `.disabled = true` for one control. Disabled scopes nest 32 deep; one past that keeps the state of the scope around it, and its end still matches it.

## Clicking on press vs. release

By default, left-click actions (buttons, checkboxes, switches, radios, tabs, chips, menu items and modal scrims) fire when the user **releases** the left mouse button while the pointer is still over the same control. Dragging off before releasing cancels the click.

To trigger click actions immediately on **mouse press** instead, turn it on globally on the context, or override it for a single control or subtree with `cui_click_on_press_scope` (`cui_push_click_on_press` / `cui_pop_click_on_press`):

```c
cui_set_click_on_press(ui, true);   /* default for this context */

if (cui_button(ui, "Play", .variant = CUI_BUTTON_PRIMARY)) start_playback();

/* Keep destructive actions on release even when the rest of the UI acts on press. */
cui_click_on_press_scope(ui, false) {
    if (cui_button(ui, "Delete", .variant = CUI_BUTTON_DANGER)) delete_item();
}
```

Scopes nest and override in both directions (`true` inside `false` as well as `false` inside `true`), and `cui_is_click_on_press(ui)` reports the active mode at the current point in the frame.

The scope stack holds 32 overrides. Further pushes keep the deepest stored mode; their matching pops leave that mode intact. Scope state resets at the next frame, while the global setting persists.

Details and edge cases:

- **No double-firing.** Once a press triggers an action, releasing the mouse button does not trigger a second click, even if the action itself flips `cui_set_click_on_press` or swaps the button in place (such as a Start/Stop toggle or a two-step `cui_confirm_button`).
- **Drag-capable controls stay on release.** Controls that combine dragging and clicking (`cui_scrub`, `cui_slider`, swipe rows, kanban cards, canvases, node and timeline editors) ignore click-on-press so dragging and clicking stay distinct.
- **Window buttons stay on release.** The minimize, maximize and close buttons of a [custom title bar](#your-own-title-bar) act on release, as the system's title bar does, so sliding off before letting go cancels them. The app's own controls in the bar follow the setting.
- **Popups and modals.** Menu triggers open their popup on press without closing it in the same frame. Clicking a modal or command-palette scrim follows `cui_is_click_on_press(ui)`, while grabbing a resizable dialog's border still takes precedence and does not close the dialog.
- **Controls that always act on press.** Right-clicks and context menus, menu-bar triggers, document-tab selection and middle-click close always act on press regardless of this setting. Keyboard activation (Enter and Space) is unchanged.

Keep release as the default for most of an app. Acting on release lets someone who pressed the wrong control slide off it and let go, and accessibility guidelines ask for exactly that (WCAG 2.5.2, Pointer Cancellation): an action on press is fine when it can be undone or when acting on press is the point, such as a transport button, a pad or a piano key. Turn click-on-press on for those controls with a scope rather than for the whole context, and leave anything destructive or hard to undo on release.

## Your own shortcuts and input

Ask for a shortcut in the frame function, and skip it while the user is typing:

```c
if (!cui_wants_keyboard(ui) && cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_S)) save();
```

`cui_wants_keyboard` answers the same anywhere in the frame function, also before the field that has the focus is built, so a shortcut checked at the top of the frame stays quiet while the user types.

To move the cursor into a field from a shortcut, such as `/` for search, pass the field's id to `cui_focus_id`. Any focusable control takes the focus when it is next built, in this frame or a later one, and `cui_focus_id(ui, 0)` clears the focus:

```c
if (!cui_wants_keyboard(ui) && cui_key_pressed(ui, CUI_KEY_SLASH)) cui_focus_id(ui, cui_make_id(ui, "Search"));
cui_search(ui, "Search", query, sizeof query);
```

`CUI_MOD_PRIMARY` is Command on macOS and Ctrl elsewhere. Besides letters, digits, F1 to F12 and the editing keys, `cui_key` has the punctuation keys `-` `=` `,` `.` `/` (`CUI_KEY_MINUS` to `CUI_KEY_SLASH`) and `[` `]` `;` `'` `\` `` ` `` (`CUI_KEY_LEFT_BRACKET`, `CUI_KEY_RIGHT_BRACKET`, `CUI_KEY_SEMICOLON`, `CUI_KEY_APOSTROPHE`, `CUI_KEY_BACKSLASH`, `CUI_KEY_GRAVE`), named for where they sit on a US keyboard. `cui_key_pressed`, `cui_key_down`, `cui_mouse_pos`, `cui_mouse_down` and `cui_mouse_clicked` read the raw state, and `cui_wants_mouse` is true while the pointer is over a component or held by one. Files dropped on the window arrive through `cui_dropped_file_count` and `cui_dropped_file`.

## Shipping

Build a release with `cui_app_target` in your CMake project (see [Getting started](getting-started.md#with-cmake-recommended)):

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build
```

The result is one executable. The library, the fonts and the icons are inside it, so there is nothing to install beside it.

- **Windows:** the app has no console window. Add an icon and version details with your own `.rc` file, as for any Windows program.
- **macOS:** the build gives a plain executable. To get an app with an icon in the Dock, set `MACOSX_BUNDLE` on your target and supply an `Info.plist`, as for any CMake app. An unsigned app is stopped by Gatekeeper on other people's machines until you sign and notarize it.
- **Linux:** the app needs `libX11` at run time, which desktop systems have (through Xwayland on a Wayland desktop). Built with `-DCUI_PLATFORM=wayland` it opens a native Wayland window and needs `libwayland-client`, `libwayland-egl`, `libwayland-cursor` and `libxkbcommon` instead ([Platforms](platform.md)). OpenGL is loaded when it is present, and the software renderer is used when it is not, so the app also starts on a machine with no GPU driver.

CUI is MIT licensed. The fonts and icons inside your executable have their own licenses, which ask you to keep their notices: ship [THIRD_PARTY.md](../THIRD_PARTY.md) and the license files it names with your app, or build with your own fonts (`CUI_NO_DEFAULT_FONTS`, see [Getting started](getting-started.md#options)).
