/* cui_app_wake from a worker thread ends an idle frame's wait. */
#define _POSIX_C_SOURCE 200809L
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <time.h>
#endif
#include <cui/cui_app.h>
#ifdef CUI_WAKE_GLFW
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#endif
#include <stdio.h>
#include <stdlib.h>

static int failures;

/** Report a failed assertion without skipping worker cleanup. */
static void expect(bool ok, const char *what) {
    printf("%s: %s\n", ok ? "ok" : "fail", what);
    if (!ok) failures++;
}

#ifdef _WIN32
/** Give the window time to enter its wait before waking it. */
static DWORD WINAPI wake_worker(void *arg) {
    cui_app_wake(NULL);
    Sleep(150);
    cui_app_wake(arg);
    return 0;
}
#else
/** Give the window time to enter its wait before waking it. */
static void *wake_worker(void *arg) {
    cui_app_wake(NULL);
    nanosleep(&(struct timespec){ .tv_nsec = 150000000 }, NULL);
    cui_app_wake(arg);
    return NULL;
}
#endif

/** Draws frames until the app has nothing left to animate, so the next frame sleeps. On macOS
 * the first wait after those frames ends early without a wake, so a few short waits go first. */
static bool settle(cui_app *app) {
    cui_ctx *ui = cui_app_ui(app);
    for (int i = 0; i < 5; i++) {
        cui_request_redraw(ui);
        if (!cui_app_frame(app)) return false;
    }
    for (int i = 0; i < 3; i++) {
        cui_request_wakeup(ui, 0.05f);
        if (!cui_app_frame(app)) return false;
    }
    return !cui_needs_redraw(ui) && cui_next_wakeup(ui) < 0;
}

/** A NULL wake would return too early. A missed wake would hit the fallback timer. */
static void test_worker_wakes_idle_frame(cui_app *app) {
    cui_ctx *ui = cui_app_ui(app);
    expect(settle(app), "the next frame has no redraw or timer");
    cui_app_wake(NULL);
    cui_request_wakeup(ui, 3.0f);
    double start = cui_time(ui);
#ifdef _WIN32
    HANDLE worker = CreateThread(NULL, 0, wake_worker, app, 0, NULL);
    bool started = worker != NULL;
#else
    pthread_t worker;
    bool started = pthread_create(&worker, NULL, wake_worker, app) == 0;
#endif
    expect(started, "start the wake worker");
    if (!started) return;
    bool running = cui_app_frame(app);
    double elapsed = cui_time(ui) - start;
#ifdef _WIN32
    WaitForSingleObject(worker, INFINITE);
    CloseHandle(worker);
#else
    pthread_join(worker, NULL);
#endif
    printf("idle frame waited %.0f ms\n", elapsed * 1000);
    expect(running && elapsed >= 0.075 && elapsed < 2, "the worker's wake ends the idle frame's wait");
}

/** A burst must neither block the producer nor leave work for the following frame. */
static void test_wakes_share_one_frame(cui_app *app) {
    cui_ctx *ui = cui_app_ui(app);
    expect(settle(app), "settle before the wakes");
    cui_request_wakeup(ui, 3.0f);
    for (int i = 0; i < 20000; i++) cui_app_wake(app);   /* more than a Windows message queue holds */
    double start = cui_time(ui);
    expect(cui_app_frame(app) && cui_time(ui) - start < 1, "a wake before the wait ends it at once");
    cui_request_wakeup(ui, 0.2f);
    start = cui_time(ui);
    bool running = cui_app_frame(app);
    double elapsed = cui_time(ui) - start;
    printf("frame after the wakes waited %.0f ms\n", elapsed * 1000);
    expect(running && elapsed >= 0.15, "the wakes before that frame left none for the next");
}

int main(void) {
#if defined(CUI_WAKE_X11)
    if (!getenv("DISPLAY")) return 77;
#elif defined(CUI_WAKE_WAYLAND)
    if (!getenv("WAYLAND_DISPLAY") && !getenv("WAYLAND_SOCKET")) return 77;
#elif defined(__linux__)
    if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY")) return 77;
#endif
#ifdef GLFW_WAYLAND_LIBDECOR
    glfwInitHint(GLFW_WAYLAND_LIBDECOR, GLFW_WAYLAND_DISABLE_LIBDECOR);
#endif
    cui_app_desc desc = { .title = "App wake", .hidden = true, .renderer = CUI_RENDERER_SOFTWARE };
    cui_app *app = cui_app_create(&desc);
    expect(app != NULL, "create the loop-form app");
    if (!app) return 1;
    test_worker_wakes_idle_frame(app);
    test_wakes_share_one_frame(app);
    cui_app_destroy(app);
    return failures != 0;
}
