/* Windows drawn by the software renderer: the first frame comes without a wait, and
 * cui_app_set_sw_threads sets how many threads draw. */
#define _POSIX_C_SOURCE 200809L
#include <cui/cui_app.h>

#include <stdio.h>
#include <stdlib.h>
#ifdef __linux__
#include <dirent.h>
#include <time.h>
#endif

static int failures;

/** Report a failed check and go on with the others. */
static void expect(bool ok, const char *what) {
    printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    if (!ok) failures++;
}

/** Create a hidden window with the software renderer. */
static cui_app *create_app(void) {
    return cui_app_create(&(cui_app_desc){
        .title = "CUI software test", .width = 640, .height = 480, .hidden = true,
        .renderer = CUI_RENDERER_SOFTWARE
    });
}

/** Frames are a refresh period apart, but the first one has no frame before it to keep that
 * distance from. Its delta time is the time since cui_app_create: at 60 Hz it never was below
 * 16 ms when the app waited, so one start under 14 ms is enough, and a busy machine gets a few tries. */
static void test_first_frame_does_not_wait(void) {
    float best = 1;
    for (int i = 0; i < 20 && best >= 0.014f; i++) {
        cui_app *app = create_app();
        if (!app) break;
        if (cui_app_frame(app) && cui_delta_time(cui_app_ui(app)) < best) best = cui_delta_time(cui_app_ui(app));
        cui_app_destroy(app);
    }
    printf("first frame %.1f ms after the window was created\n", best * 1000.0f);
    expect(best < 0.014f, "the first frame starts without waiting for a refresh period");
}

/** Draw one frame that repaints the whole window, large enough for every thread to get a share. */
static bool draw_frame(cui_app *app, int step) {
    cui_ctx *ui = cui_app_ui(app);
    cui_vec2 size = cui_viewport_size(ui);
    for (int i = 0; i < 64; i++)
        cui_draw_rect(ui, (cui_rect){ 0, size.y * (float)i / 64, size.x, size.y / 64 + 1 }, (cui_corners){ 0 },
                      (cui_color){ (unsigned char)(i * 4), (unsigned char)(step * 40), 90, 255 });
    cui_request_redraw(ui);
    return cui_app_frame(app);   /* renders what was drawn above and begins the next frame */
}

#ifdef __linux__
/** The threads of this process, once there are `want` of them or half a second has passed: a
 * thread that was joined can stay listed for a moment. */
static int count_threads(int want) {
    int n = 0;
    for (int i = 0; i < 100; i++) {
        DIR *dir = opendir("/proc/self/task");
        if (!dir) return -1;
        n = 0;
        for (struct dirent *e; (e = readdir(dir)) != NULL;) n += e->d_name[0] != '.';
        closedir(dir);
        if (n == want) break;
        nanosleep(&(struct timespec){ .tv_nsec = 5000000 }, NULL);
    }
    return n;
}
#endif

/** Change the count between frames and while one is being built, and count the threads after
 * each frame (Linux). Under a thread sanitizer this also checks that the pool ends cleanly. */
static void test_thread_count(void) {
    static const struct { int asked, drawing; } steps[] = { { 1, 1 }, { 4, 4 }, { 2, 2 }, { 0, 1 }, { 3, 3 }, { -5, 1 }, { 100, 32 }, { 1, 1 } };
    cui_app *app = create_app();
    expect(app != NULL, "create the window");
    if (!app) return;
    cui_app_set_sw_threads(app, 2);
    bool drawn = cui_app_frame(app) && draw_frame(app, 0);
    cui_app_set_sw_threads(app, 1);
#ifdef __linux__
    /* what the window library runs, and a thread sanitizer from the first pthread_create on */
    int others = count_threads(1) - 1;
#endif
    for (int i = 0; drawn && i < (int)(sizeof steps / sizeof steps[0]); i++) {
        cui_app_set_sw_threads(i % 2 ? app : NULL, steps[i].asked);
        drawn = draw_frame(app, i + 1);
#ifdef __linux__
        int want = others + steps[i].drawing, got = count_threads(want);
        if (got < 0) continue;   /* no /proc */
        printf("asked for %d: %d threads draw\n", steps[i].asked, got - others);
        expect(got == want, "the software renderer draws with the threads asked for");
#endif
    }
    expect(drawn, "frames go on while the thread count changes");
    cui_app_set_sw_threads(app, 4);
    (void)draw_frame(app, 9);
    cui_app_destroy(app);   /* with the threads still there */
}

int main(void) {
#if !defined(_WIN32) && !defined(__APPLE__)
    if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY")) {
        puts("skip: the software window test needs a display");
        return 77;
    }
#endif
    test_first_frame_does_not_wait();
    test_thread_count();
    return failures != 0;
}
