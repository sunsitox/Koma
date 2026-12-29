/* Win32 software presentation through DirectComposition. The SDK exposes D3D11
 * and DXGI in C; the Desktop Composition interop headers require C++. Declare
 * only the interfaces used here, in the SDK's ABI order. No WinAppSDK runtime. */
#ifndef COBJMACROS
#define COBJMACROS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "cui_win32_composition.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwmapi.h>
#include <stdlib.h>
#include <string.h>

static const GUID cui__dxgi_device = {0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
static const GUID cui__dxgi_factory2 = {0x50c83a1c,0xe072,0x4c48,{0x87,0xb0,0x36,0x30,0xfa,0x36,0xa6,0xd0}};
static const GUID cui__d3d11_tex2d = {0x6f15aaf2,0xd208,0x4e89,{0x9a,0xb4,0x48,0x95,0x35,0xd3,0x4f,0x9c}};
static const GUID cui__dcomp_device = {0xc37ea93a,0xe7aa,0x450d,{0xb1,0x6f,0x97,0x46,0xcb,0x04,0x07,0xf3}};
static const GUID cui__compositor = {0xb403ca50,0x7f8c,0x4e83,{0x98,0x5f,0xcc,0x45,0x06,0x00,0x36,0xd8}};
static const GUID cui__compositor3 = {0xc9dd8ef0,0x6eb1,0x4e3c,{0xa6,0x58,0x67,0x5d,0x9c,0x64,0xd4,0xab}};
static const GUID cui__desktop_interop = {0x29e691fa,0x4567,0x4dca,{0xb3,0x19,0xd0,0xf2,0x07,0xeb,0x68,0x07}};
static const GUID cui__composition_target = {0xa1bea8ba,0xd726,0x4663,{0x81,0x29,0x6b,0x5e,0x79,0x27,0xff,0xa6}};
static const GUID cui__composition_visual = {0x117e202d,0xa859,0x4c89,{0x87,0x3b,0xc2,0xaa,0x56,0x67,0x88,0xe3}};
static const GUID cui__composition_brush = {0xab0d7608,0x30c0,0x40e9,{0xb5,0x68,0xb6,0x0a,0x6b,0xd1,0xfb,0x46}};
static const GUID cui__async_info = {0x00000036,0,0,{0xc0,0,0,0,0,0,0,0x46}};

typedef void (STDMETHODCALLTYPE *cui__slot)(void);
typedef struct { float x, y; } cui__float2;

/* dcomp.h: IDCompositionDevice, IDCompositionTarget and IDCompositionVisual. */
typedef struct { const struct cui__dcomp_vtbl *v; } cui__dcomp;
typedef struct { const struct cui__dtarget_vtbl *v; } cui__dtarget;
typedef struct { const struct cui__dvisual_vtbl *v; } cui__dvisual;
struct cui__dcomp_vtbl {
    cui__slot unknown[3];
    HRESULT (STDMETHODCALLTYPE *commit)(cui__dcomp *);
    cui__slot wait_for_commit, get_frame_statistics;
    HRESULT (STDMETHODCALLTYPE *create_target)(cui__dcomp *, HWND, BOOL, cui__dtarget **);
    HRESULT (STDMETHODCALLTYPE *create_visual)(cui__dcomp *, cui__dvisual **);
};
struct cui__dtarget_vtbl {
    cui__slot unknown[3];
    HRESULT (STDMETHODCALLTYPE *root)(cui__dtarget *, cui__dvisual *);
};
struct cui__dvisual_vtbl {
    cui__slot before_content[15];
    HRESULT (STDMETHODCALLTYPE *content)(cui__dvisual *, IUnknown *);
};

/* windows.ui.composition[.interop].h and windows.system.h. WinRT interfaces
 * start with the six IInspectable slots, except DesktopInterop (IUnknown). */
typedef struct { const struct cui__compositor_vtbl *v; } cui__compositor_abi;
typedef struct { const struct cui__compositor3_vtbl *v; } cui__compositor3_abi;
typedef struct { const struct cui__desktop_vtbl *v; } cui__desktop_abi;
typedef struct { const struct cui__target_vtbl *v; } cui__target_abi;
typedef struct { const struct cui__visual_vtbl *v; } cui__visual_abi;
typedef struct { const struct cui__sprite_vtbl *v; } cui__sprite_abi;
typedef struct { const struct cui__queue_vtbl *v; } cui__queue_abi;
typedef struct { const struct cui__async_info_vtbl *v; } cui__async_info_abi;
struct cui__compositor_vtbl {
    cui__slot before_create_sprite_visual[22];
    HRESULT (STDMETHODCALLTYPE *sprite)(cui__compositor_abi *, cui__sprite_abi **);
};
struct cui__compositor3_vtbl {
    cui__slot inspectable[6];
    HRESULT (STDMETHODCALLTYPE *host_brush)(cui__compositor3_abi *, IUnknown **);
};
struct cui__desktop_vtbl {
    cui__slot unknown[3];
    HRESULT (STDMETHODCALLTYPE *target)(cui__desktop_abi *, HWND, BOOL, IUnknown **);
};
struct cui__target_vtbl {
    cui__slot inspectable[6], get_root;
    HRESULT (STDMETHODCALLTYPE *root)(cui__target_abi *, cui__visual_abi *);
};
struct cui__visual_vtbl {
    cui__slot before_put_size[36];
    HRESULT (STDMETHODCALLTYPE *size)(cui__visual_abi *, cui__float2);
};
struct cui__sprite_vtbl {
    cui__slot inspectable[6], get_brush;
    HRESULT (STDMETHODCALLTYPE *brush)(cui__sprite_abi *, IUnknown *);
};
struct cui__queue_vtbl {
    cui__slot inspectable[6], get_queue;
    HRESULT (STDMETHODCALLTYPE *shutdown)(cui__queue_abi *, IUnknown **);
};
/* asyncinfo.h: IAsyncInfo, queried from the shutdown IAsyncAction. */
struct cui__async_info_vtbl {
    cui__slot inspectable[6], get_id;
    HRESULT (STDMETHODCALLTYPE *status)(cui__async_info_abi *, int *);
};

#define CUI__RELEASE(p) do { if (p) { ((IUnknown *)(p))->lpVtbl->Release((IUnknown *)(p)); (p) = NULL; } } while (0)
#define CUI__QUERY(p, iid, out) ((IUnknown *)(p))->lpVtbl->QueryInterface((IUnknown *)(p), &(iid), (void **)(out))
#define CUI__PROC(type, lib, name) ((type)(void *)GetProcAddress((lib), (name)))

typedef HRESULT (WINAPI *cui__dcomp_create_fn)(IDXGIDevice *, REFIID, void **);
typedef struct { DWORD size; int thread_type, apartment_type; } cui__queue_options;
typedef HRESULT (WINAPI *cui__queue_create_fn)(cui__queue_options, cui__queue_abi **);
typedef HRESULT (WINAPI *cui__ro_init_fn)(int);
typedef void (WINAPI *cui__ro_uninit_fn)(void);
/* HSTRING is opaque. Resolve these entry points lazily for old Windows/Wine. */
typedef HRESULT (WINAPI *cui__str_create_fn)(const WCHAR *, UINT32, void **);
typedef HRESULT (WINAPI *cui__str_delete_fn)(void *);
typedef HRESULT (WINAPI *cui__activate_fn)(void *, IUnknown **);

static struct {
    cui__ro_init_fn init;
    cui__ro_uninit_fn uninit;
    cui__str_create_fn create_string;
    cui__str_delete_fn delete_string;
    cui__activate_fn activate;
    cui__queue_create_fn queue;
} cui__winrt;

#if defined(_MSC_VER)
#define CUI__THREAD_LOCAL __declspec(thread)
#else
#define CUI__THREAD_LOCAL __thread
#endif
/* Desktop Composition needs a queue on the window thread. Share a queue CUI
 * creates across its windows and never shut down a queue owned by the host. */
static CUI__THREAD_LOCAL cui__queue_abi *cui__owned_queue;
static CUI__THREAD_LOCAL unsigned cui__queue_users;
static CUI__THREAD_LOCAL bool cui__queue_draining;

struct cui__win32_comp {
    HWND hwnd;
    HMODULE d3d_lib, dcomp_lib;
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    IDXGISwapChain1 *chain;
    ID3D11Texture2D *staging;
    cui__dcomp *composition;
    cui__dtarget *target;
    cui__dvisual *visual;
    int width, height;
    cui__compositor_abi *host_compositor;
    cui__target_abi *host_target;
    cui__visual_abi *host_visual;
    bool presented, host_thread, host_enabled, host_attached;
    int host_width, host_height;
};

static HMODULE cui__comp_system_dll(const WCHAR *name) {
    WCHAR path[MAX_PATH];
    UINT len = GetSystemDirectoryW(path, MAX_PATH);
    if (!len || len >= MAX_PATH) return NULL;
    size_t rest = wcslen(name) + 1;
    if ((size_t)len + 1 + rest > MAX_PATH) return NULL;
    path[len++] = L'\\';
    memcpy(path + len, name, rest * sizeof *path);
    return LoadLibraryW(path);
}

static BOOL CALLBACK cui__comp_load_winrt(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    /* Keep the system modules loaded: shutdown of a dispatcher is async. */
    HMODULE com = cui__comp_system_dll(L"combase.dll");
    HMODULE msg = cui__comp_system_dll(L"CoreMessaging.dll");
    if (com && msg) {
        cui__winrt.init = CUI__PROC(cui__ro_init_fn, com, "RoInitialize");
        cui__winrt.uninit = CUI__PROC(cui__ro_uninit_fn, com, "RoUninitialize");
        cui__winrt.create_string = CUI__PROC(cui__str_create_fn, com, "WindowsCreateString");
        cui__winrt.delete_string = CUI__PROC(cui__str_delete_fn, com, "WindowsDeleteString");
        cui__winrt.activate = CUI__PROC(cui__activate_fn, com, "RoActivateInstance");
        cui__winrt.queue = CUI__PROC(cui__queue_create_fn, msg, "CreateDispatcherQueueController");
    }
    return TRUE;
}

static void cui__comp_drain_queue(void) {
    IUnknown *operation = NULL;
    cui__async_info_abi *info = NULL;
    bool quit = false;
    int quit_code = 0, status;
    cui__queue_draining = true;
    /* A current-thread queue needs its message pump until shutdown finishes. */
    if (SUCCEEDED(cui__owned_queue->v->shutdown(cui__owned_queue, &operation)) && operation &&
        SUCCEEDED(CUI__QUERY(operation, cui__async_info, &info))) {
        while (SUCCEEDED(info->v->status(info, &status)) && status == 0 /* Started */) {
            MSG msg;
            if (!PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
                MsgWaitForMultipleObjectsEx(0, NULL, 10, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            else if (msg.message == WM_QUIT) { quit = true; quit_code = (int)msg.wParam; }
            else { TranslateMessage(&msg); DispatchMessageW(&msg); }
        }
    }
    CUI__RELEASE(info);
    CUI__RELEASE(operation);
    CUI__RELEASE(cui__owned_queue);
    cui__queue_draining = false;
    if (quit) PostQuitMessage(quit_code);
}

static void cui__comp_host_release(cui__win32_comp *c) {
    (void)cui__win32_comp_blur(c, false);
    CUI__RELEASE(c->host_visual);
    CUI__RELEASE(c->host_target);
    CUI__RELEASE(c->host_compositor);
    if (!c->host_thread) return;
    c->host_thread = false;
    if (--cui__queue_users == 0 && cui__owned_queue) cui__comp_drain_queue();
    cui__winrt.uninit();
}

static bool cui__comp_host_create(cui__win32_comp *c) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    static const WCHAR name[] = L"Windows.UI.Composition.Compositor";
    void *class_name = NULL;
    IUnknown *instance = NULL, *backdrop = NULL, *brush = NULL;
    cui__compositor3_abi *compositor3 = NULL;
    cui__sprite_abi *sprite = NULL;
    bool ok = false;
    InitOnceExecuteOnce(&once, cui__comp_load_winrt, NULL, NULL);
    if (!cui__winrt.init || !cui__winrt.uninit || !cui__winrt.create_string || !cui__winrt.delete_string ||
        !cui__winrt.activate || !cui__winrt.queue) return false;
    if (cui__queue_draining) return false;
    if (!c->host_thread) {
        HRESULT hr = cui__winrt.init(0 /* RO_INIT_SINGLETHREADED */);
        if (hr == RPC_E_CHANGED_MODE) hr = cui__winrt.init(1 /* RO_INIT_MULTITHREADED */);
        if (FAILED(hr)) return false;
        if (cui__queue_users++ == 0) {
            /* A host-owned queue can make creation fail; use it in that case. */
            cui__queue_options opt = { sizeof opt, 2 /* current thread */, 0 /* existing apartment */ };
            cui__winrt.queue(opt, &cui__owned_queue);
        }
        c->host_thread = true;
    }
    if (FAILED(cui__winrt.create_string(name, (UINT32)(sizeof name / sizeof *name - 1), &class_name)) ||
        FAILED(cui__winrt.activate(class_name, &instance)) ||
        FAILED(CUI__QUERY(instance, cui__compositor, &c->host_compositor)) ||
        FAILED(CUI__QUERY(instance, cui__compositor3, &compositor3)) ||
        FAILED(c->host_compositor->v->sprite(c->host_compositor, &sprite)) ||
        FAILED(compositor3->v->host_brush(compositor3, &backdrop)) ||
        FAILED(CUI__QUERY(backdrop, cui__composition_brush, &brush)) ||
        FAILED(sprite->v->brush(sprite, brush)) ||
        FAILED(CUI__QUERY(sprite, cui__composition_visual, &c->host_visual))) goto done;
    ok = true;
done:
    if (class_name) cui__winrt.delete_string(class_name);
    CUI__RELEASE(sprite);
    CUI__RELEASE(brush);
    CUI__RELEASE(backdrop);
    CUI__RELEASE(compositor3);
    CUI__RELEASE(instance);
    /* Keep the queue reference until teardown; don't pump messages from a
     * setter, which can run inside the app's frame callback. */
    if (!ok) {
        CUI__RELEASE(c->host_visual);
        CUI__RELEASE(c->host_compositor);
    }
    return ok;
}

static bool cui__comp_host_size(cui__win32_comp *c) {
    if (c->host_width == c->width && c->host_height == c->height) return true;
    if (FAILED(c->host_visual->v->size(c->host_visual, (cui__float2){(float)c->width, (float)c->height}))) return false;
    c->host_width = c->width;
    c->host_height = c->height;
    return true;
}

bool cui__win32_comp_update_blur(cui__win32_comp *c) {
    if (!c->host_enabled) return true;
    if (c->host_attached) return cui__comp_host_size(c);
    if (!c->presented || !IsWindowVisible(c->hwnd)) return true;
    BOOL allow = TRUE;
    if (FAILED(DwmSetWindowAttribute(c->hwnd, 17 /* DWMWA_USE_HOSTBACKDROPBRUSH */, &allow, sizeof allow))) return false;
    if (!c->host_target) {
        /* Create the background target only after the HWND is visible and its
         * foreground swapchain has presented. It sits below that swapchain. */
        cui__desktop_abi *interop = NULL;
        IUnknown *target = NULL;
        bool ok = SUCCEEDED(CUI__QUERY(c->host_compositor, cui__desktop_interop, &interop)) &&
                  SUCCEEDED(interop->v->target(interop, c->hwnd, FALSE, &target)) &&
                  SUCCEEDED(CUI__QUERY(target, cui__composition_target, &c->host_target));
        CUI__RELEASE(target);
        CUI__RELEASE(interop);
        if (!ok) return false;
    }
    if (!cui__comp_host_size(c) || FAILED(c->host_target->v->root(c->host_target, c->host_visual))) return false;
    c->host_attached = true;
    return true;
}

bool cui__win32_comp_blur_attached(const cui__win32_comp *c) { return c->host_attached; }

bool cui__win32_comp_blur(cui__win32_comp *c, bool enabled) {
    if (enabled == c->host_enabled) return true;
    if (enabled) {
        if (!c->host_visual && !cui__comp_host_create(c)) return false;
        c->host_enabled = true;
        if (cui__win32_comp_update_blur(c)) return true;
    }
    /* Even when the host visual cannot be updated, keep the foreground
     * swapchain alive. Drop the host target if it won't detach cleanly. */
    if (c->host_target && FAILED(c->host_target->v->root(c->host_target, NULL))) CUI__RELEASE(c->host_target);
    BOOL allow = FALSE;
    DwmSetWindowAttribute(c->hwnd, 17 /* DWMWA_USE_HOSTBACKDROPBRUSH */, &allow, sizeof allow);
    c->host_enabled = c->host_attached = false;
    return !enabled;
}

static HRESULT cui__comp_staging(cui__win32_comp *c, int width, int height, ID3D11Texture2D **out) {
    D3D11_TEXTURE2D_DESC d = {0};
    d.Width = (UINT)width;
    d.Height = (UINT)height;
    d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return ID3D11Device_CreateTexture2D(c->device, &d, NULL, out);
}

static void cui__comp_release_foreground(cui__win32_comp *c) {
    if (c->target) c->target->v->root(c->target, NULL);
    if (c->composition) c->composition->v->commit(c->composition);
    CUI__RELEASE(c->visual);
    CUI__RELEASE(c->target);
    CUI__RELEASE(c->composition);
    CUI__RELEASE(c->staging);
    CUI__RELEASE(c->chain);
    CUI__RELEASE(c->context);
    CUI__RELEASE(c->device);
}

void cui__win32_comp_destroy(cui__win32_comp *c) {
    if (!c) return;
    cui__comp_host_release(c);
    cui__comp_release_foreground(c);
    if (c->dcomp_lib) FreeLibrary(c->dcomp_lib);
    if (c->d3d_lib) FreeLibrary(c->d3d_lib);
    free(c);
}

static bool cui__comp_create_foreground(cui__win32_comp *c, int width, int height) {
    IDXGIDevice *dxgi = NULL;
    IDXGIAdapter *adapter = NULL;
    IDXGIFactory2 *factory = NULL;
    DXGI_SWAP_CHAIN_DESC1 desc = {0};
    bool ok = false;
    PFN_D3D11_CREATE_DEVICE make_device = CUI__PROC(PFN_D3D11_CREATE_DEVICE, c->d3d_lib, "D3D11CreateDevice");
    cui__dcomp_create_fn make_comp = CUI__PROC(cui__dcomp_create_fn, c->dcomp_lib, "DCompositionCreateDevice");
    if (!make_device || !make_comp) goto failed;
    HRESULT hr = make_device(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                             NULL, 0, D3D11_SDK_VERSION, &c->device, NULL, &c->context);
    if (FAILED(hr))
        hr = make_device(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                         NULL, 0, D3D11_SDK_VERSION, &c->device, NULL, &c->context);
    if (FAILED(hr) || FAILED(CUI__QUERY(c->device, cui__dxgi_device, &dxgi)) ||
        FAILED(IDXGIDevice_GetAdapter(dxgi, &adapter)) ||
        FAILED(IDXGIAdapter_GetParent(adapter, &cui__dxgi_factory2, (void **)&factory))) goto failed;
    desc.Width = (UINT)width;
    desc.Height = (UINT)height;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    if (FAILED(IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)c->device, &desc, NULL, &c->chain)) ||
        FAILED(make_comp(dxgi, &cui__dcomp_device, (void **)&c->composition)) ||
        FAILED(c->composition->v->create_target(c->composition, c->hwnd, TRUE, &c->target)) ||
        FAILED(c->composition->v->create_visual(c->composition, &c->visual)) ||
        FAILED(c->visual->v->content(c->visual, (IUnknown *)c->chain)) ||
        FAILED(cui__comp_staging(c, width, height, &c->staging)) ||
        FAILED(c->target->v->root(c->target, c->visual)) || FAILED(c->composition->v->commit(c->composition))) goto failed;
    c->width = width;
    c->height = height;
    ok = true;
failed:
    CUI__RELEASE(factory);
    CUI__RELEASE(adapter);
    CUI__RELEASE(dxgi);
    if (!ok) cui__comp_release_foreground(c);
    return ok;
}

cui__win32_comp *cui__win32_comp_create(HWND hwnd, int width, int height) {
    cui__win32_comp *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->hwnd = hwnd;
    c->d3d_lib = cui__comp_system_dll(L"d3d11.dll");
    c->dcomp_lib = cui__comp_system_dll(L"dcomp.dll");
    if (c->d3d_lib && c->dcomp_lib && cui__comp_create_foreground(c, width, height)) return c;
    cui__win32_comp_destroy(c);
    return NULL;
}

/* Fade only the pixels in the four corner boxes, in premultiplied space.
 * Read from the software frame, never from the write-only mapped texture. */
static void cui__comp_round(D3D11_MAPPED_SUBRESOURCE *map, const unsigned char *pixels,
                            int stride, int w, int h, int r, bool top) {
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    for (int y = 0; y < r; ++y) for (int x = 0; x < r; ++x) {
        int hits = 0;
        for (int sy = 1; sy < 8; sy += 2) for (int sx = 1; sx < 8; sx += 2) {
            int dx = (r - x) * 8 - sx, dy = (r - y) * 8 - sy;
            hits += dx * dx + dy * dy <= r * r * 64;
        }
        if (hits == 16) continue;
        for (int row = top ? 0 : 1; row < 2; ++row) for (int col = 0; col < 2; ++col) {
            int py = row ? h - 1 - y : y, px = col ? w - 1 - x : x;
            unsigned char *dst = (unsigned char *)map->pData + (size_t)py * map->RowPitch + (size_t)px * 4;
            const unsigned char *src = pixels + (size_t)py * stride + (size_t)px * 4;
            for (int channel = 0; channel < 4; ++channel) dst[channel] = (unsigned char)((src[channel] * hits + 8) / 16);
        }
    }
}

static HRESULT cui__comp_present(cui__win32_comp *c, const void *pixels, int width, int height,
                                 int stride, int radius, bool round_top) {
    HRESULT hr;
    if (width != c->width || height != c->height) {
        ID3D11Texture2D *staging = NULL;
        hr = cui__comp_staging(c, width, height, &staging);
        if (FAILED(hr)) return hr;
        hr = IDXGISwapChain1_ResizeBuffers(c->chain, 0, (UINT)width, (UINT)height, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) {
            CUI__RELEASE(staging);
            return hr;
        }
        CUI__RELEASE(c->staging);
        c->staging = staging;
        c->width = width;
        c->height = height;
    }
    ID3D11Texture2D *back = NULL;
    hr = IDXGISwapChain1_GetBuffer(c->chain, 0, &cui__d3d11_tex2d, (void **)&back);
    if (FAILED(hr)) return hr;
    D3D11_MAPPED_SUBRESOURCE map;
    hr = ID3D11DeviceContext_Map(c->context, (ID3D11Resource *)c->staging, 0, D3D11_MAP_WRITE, 0, &map);
    if (SUCCEEDED(hr)) {
        for (int y = 0; y < height; ++y)
            memcpy((unsigned char *)map.pData + (size_t)y * map.RowPitch,
                   (const unsigned char *)pixels + (size_t)y * stride, (size_t)width * 4);
        cui__comp_round(&map, pixels, stride, width, height, radius, round_top);
        ID3D11DeviceContext_Unmap(c->context, (ID3D11Resource *)c->staging, 0);
        ID3D11DeviceContext_CopyResource(c->context, (ID3D11Resource *)back, (ID3D11Resource *)c->staging);
        /* CUI already paces software frames. Don't wait for DWM's vblank here. */
        hr = IDXGISwapChain1_Present(c->chain, 0, 0);
    }
    CUI__RELEASE(back);
    return hr;
}

bool cui__win32_comp_present(cui__win32_comp *c, const void *pixels, int width, int height,
                             int stride, int radius, bool round_top) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!c->chain && !cui__comp_create_foreground(c, width, height)) return false;
        HRESULT hr = cui__comp_present(c, pixels, width, height, stride, radius, round_top);
        if (SUCCEEDED(hr)) {
            if (hr == S_OK && IsWindowVisible(c->hwnd)) c->presented = true;
            return true;
        }
        if (hr != DXGI_ERROR_DEVICE_REMOVED && hr != DXGI_ERROR_DEVICE_RESET &&
            SUCCEEDED(ID3D11Device_GetDeviceRemovedReason(c->device))) return false;
        /* Keep the HWND and the independent WinRT background target. Retry
         * once, then leave recreation to the next present if still lost. */
        cui__comp_release_foreground(c);
    }
    return false;
}
