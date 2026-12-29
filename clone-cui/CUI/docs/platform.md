# Platforms

A build has one window backend, set with `-DCUI_PLATFORM=` (`auto` is Win32 on Windows, Cocoa on macOS and X11 on Linux), and optionally one GPU renderer. `cui_app_backend` returns the backend's name.

| System | Window backend | Renderers | Window position |
|---|---|---|---|
| Windows | `win32` | OpenGL, software, Direct3D 12 (`CUI_D3D12`) | read and set |
| macOS | `cocoa` | OpenGL, software, Metal (`CUI_METAL`) | read and set |
| Linux, X11 | `x11` | OpenGL (GLX), software, Vulkan (`CUI_VULKAN`) | read and set |
| Linux, Wayland | `wayland` | OpenGL (EGL), software, Vulkan (`CUI_VULKAN`) | compositor controlled |
| Any | `sdl2`, `sdl3`, `glfw` | OpenGL, software | as the library gives it |

The GPU renderers and the Wayland window are built with CMake only, not in the single-file distribution. `CUI_RENDERER=gpu` picks the GPU renderer at run time; [Performance](performance.md#direct3d-12-vulkan-and-metal-against-opengl) compares them.

On Windows, `cui_app_file_dialog` with `CUI_FILE_FOLDER` works from either a single-threaded or a multithreaded COM apartment. The call waits for selection or cancellation in both cases.

## Wayland windows

`-DCUI_PLATFORM=wayland` builds a native Wayland window (`src/platform/cui_app_wayland.c`) in place of the X11 one: it needs no X11, but does not run on a bare X server. CMake needs `pkg-config`, `wayland-client`, `wayland-egl`, `wayland-cursor`, `xkbcommon`, `wayland-protocols` 1.31 or newer and `wayland-scanner` (Debian and Ubuntu: `pkg-config libwayland-dev libxkbcommon-dev wayland-protocols`). The window is drawn at the display's own pixels, fractional scales included, and the compositor decides the scale (`CUI_SCALE` does nothing). It uses the compositor's title bar, or draws a plain one where there is none (GNOME). A window can neither read nor set its position. Not there yet: input methods, dropped files, touch and the primary selection; a hidden app drawn with Vulkan shows its window when a screenshot is taken.

## SDL3 windows

`-DCUI_PLATFORM=sdl3` builds the window on SDL 3.2 or newer (`src/platform/cui_app_sdl3.c`, ported from the SDL2 one), found with `find_package(SDL3 CONFIG)`: point `CMAKE_PREFIX_PATH` at an SDL3 that is not installed system-wide. Over the SDL2 backend it keeps the UI's size in points when the desktop is scaled (SDL3 counts window sizes in pixels on Windows and X11, and gives the 150% apart), draws in software at the display's own pixels, follows the system's light or dark setting and its changes, draws while the user drags a window's edge on Windows and macOS, and hands files dropped together to the app in one drop, where they were dropped. Window positions are as SDL3 gives them: none on Wayland. On X11 the window's `WM_CLASS` class is the app ID and its instance part the program's name.

## Fullscreen

[`cui_app_fullscreen`](apps.md#fullscreen) makes a window without a frame that covers its display. No backend switches the display's mode.

| System | What to know |
|---|---|
| Windows | Takes effect at once, and follows a change of resolution or scale. |
| macOS | The system's own fullscreen, in a Space of its own, with its animation; `cui_app_window_state` gives the new state as soon as the change starts. The system does not minimize a fullscreen window. |
| Linux, X11 | The window manager carries it out. Without a window manager, or with one that does not list `_NET_WM_STATE_FULLSCREEN`, nothing happens. |
| Linux, Wayland | The compositor carries it out, on the display it chooses, normally the one the window is on. |
| `sdl2`, `sdl3`, `glfw` | As the library gives it. SDL2 and GLFW do not notice when an X11 window manager ends fullscreen by itself: the state stays `CUI_WINDOW_FULLSCREEN` until `cui_app_restore`. GLFW on Wayland uses the primary display. |
| Browser, phones | Nothing happens. |

## Window backgrounds

Normal windows are opaque. To request a different background before the window is shown, use `cui_app_create_with_backdrop` (or `cui_app_run_with_backdrop` for the callback loop):

```c
cui_app *app = cui_app_create_with_backdrop(NULL, CUI_BACKDROP_WINDOW, 0);
if (!app) return 1;
cui_window_backdrop active = cui_app_backdrop(app); /* may be CUI_BACKDROP_NONE */
```

The role is independent of the backend; it maps to a native material where supported:

| Value | Meaning | Windows |
|---|---|---|
| `CUI_BACKDROP_NONE` | An ordinary opaque window. The default. | ordinary window |
| `CUI_BACKDROP_TRANSLUCENT` | The desktop shows through the background; `opacity` controls how much. | DirectComposition, or a layered window |
| `CUI_BACKDROP_BLUR` | A blur behind the window, following window focus. | desktop Acrylic (Windows 11 22H2+) |
| `CUI_BACKDROP_BLUR_ALWAYS` | A blur that stays when the window is not focused. | host backdrop brush, or legacy Acrylic accent on the layered path |
| `CUI_BACKDROP_WINDOW` | The platform's window material. | Mica (Windows 11 21H2+; 22H2+ for the system backdrop type) |
| `CUI_BACKDROP_SIDEBAR` | The sidebar or tabbed variant. | Mica Alt (Windows 11 22H2+) |
| `CUI_BACKDROP_POPOVER` | The transient variant. | desktop Acrylic (Windows 11 22H2+) |

The background is transparent where the material shows, while components draw as usual. Opacity applies only to `CUI_BACKDROP_TRANSLUCENT`: 0 is transparent, 255 is opaque. Call `cui_app_set_backdrop_opacity` on the window thread to change the current translucent background or set the opacity before switching to it. `cui_app_set_backdrop` returns `true` if the requested role is in use immediately. Check `cui_app_backdrop` for the role actually applied. An unknown role returns `false` without changing the backdrop. An unsupported or unknown startup role does not prevent window creation.

For language bindings, `cui_app_backdrop` returns `cui_window_backdrop` (a C enum), `cui_app_backdrop_opacity` returns `uint8_t`, and `cui_app_set_backdrop_opacity` takes `uint8_t` and returns `void`. `cui_app_set_backdrop`, `cui_app_set_custom_title_bar`, and `cui_app_custom_title_bar` return `bool`. Pass the opaque `cui_app *` handle; the `*_with_backdrop` functions accept `NULL` for default window options, so no C struct is required. If you pass non-default `cui_app_desc` options, use the layout from the headers that match your library.

On Windows 11 22H2 or later, the `*_with_backdrop` functions try DirectComposition for software or automatic renderer selection, even if the initial role is `CUI_BACKDROP_NONE`. On success CUI draws on the CPU and uploads the premultiplied BGRA frame to a D3D11 composition swapchain. The same HWND and presenter stay in use across backdrop switches. All roles retain the DWM frame and shadow; the caption is native unless `custom_title_bar` is set. `CUI_BACKDROP_BLUR_ALWAYS` adds a Windows UI Composition host backdrop brush behind the swapchain. No Windows App SDK or redistributable is required. The brush is initialized only when first requested and works whether the window thread is uninitialized, STA, or already initialized as MTA (for example by the .NET runtime). Before the first visible present, always-on blur stays pending and `cui_app_backdrop` reports `CUI_BACKDROP_NONE`. A setter call that stages the brush returns `false`; check the active role after presenting. A new valid request cancels or replaces the pending request. If attaching or resizing the host visual fails, the foreground continues and the window falls back to opaque.

Ordinary `cui_app_create` / `cui_app_run` windows, explicit OpenGL, and systems where the presenter cannot be created retain the previous Win32 path. On that path, `CUI_BACKDROP_TRANSLUCENT` and `CUI_BACKDROP_BLUR_ALWAYS` use per-pixel layered windows; the latter uses an undocumented Acrylic accent whose behavior can vary with Windows versions. These windows have no system caption, border, or shadow. CUI draws a thin outline and rounded corners when not maximized, and keeps resize targets at the edges. For a caption in a layered mode set `custom_title_bar` and draw [`cui_title_bar`](components-more.md#title-bar). On Windows 11 21H2 the window material can use legacy Mica, through an undocumented DWM attribute. Direct3D 12 uses an opaque swapchain and does not support backdrops.

Every Windows function a backdrop needs beyond what CUI already links is looked up when it is first used: the accent policy (`SetWindowCompositionAttribute` in user32), and Direct3D 11, DirectComposition and Windows UI Composition from their DLLs, loaded by full path from the Windows system directory. On a Windows version without one of them the call that needs it reports the role it fell back to, as described above, and the window opens as usual.

Windows can replace its system materials with a neutral color on focus loss or when transparency effects are disabled. Mica and Mica Alt use the wallpaper, not the other windows behind the app. Set `.follow_system_theme = true` to follow the OS light/dark setting.

The roles are meant to map naturally to other platforms. A macOS backend would map `CUI_BACKDROP_WINDOW` to the under-window or window vibrancy, `CUI_BACKDROP_SIDEBAR` to the sidebar vibrancy, `CUI_BACKDROP_POPOVER` to the popover or HUD vibrancy, `CUI_BACKDROP_BLUR` and `CUI_BACKDROP_BLUR_ALWAYS` to the active or follows-window-state vibrancy, and `CUI_BACKDROP_TRANSLUCENT` to a cleared `NSWindow` background. A Linux backend would use the compositor's blur protocol or atom where it has one (for example `org_kde_kwin_blur` on Wayland, or the KWin and picom X11 atoms), and fall back to `CUI_BACKDROP_TRANSLUCENT` or an opaque window where there is none. Only the Win32 backend implements these roles today. Other backends leave the window opaque, reject every role except `CUI_BACKDROP_NONE`, and report `CUI_BACKDROP_NONE`.

The `backdrop` example switches between all the modes with keys 1-7 or by clicking; `CUI_BACKDROP=window|sidebar|popover|blur|blur-always|translucent|none` picks one at startup. The Windows names `mica`, `mica-alt`, `acrylic`, `acrylic-legacy` and `transparent` are accepted as aliases. Use the **Dark theme** toggle (or `D`) to compare materials in both themes. On Win32, the **Custom title bar** toggle (or `T`) switches captions on the same window. Set `CUI_CUSTOM_TITLE_BAR=1` to start with the app-drawn caption. Alt+F4 closes the window even on a layered fallback without a native caption.
