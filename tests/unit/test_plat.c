#include "platform/plat.h"
#include "platform/host_ui.h"
#include "platform/video_layout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef BEBOX_HAVE_SDL3
#include <SDL3/SDL.h>
#include <zlib.h>
#endif

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define CHECK_EQ(got, want)                                                  \
    do {                                                                     \
        long long g_ = (long long)(got);                                     \
        long long w_ = (long long)(want);                                    \
        if (g_ != w_) {                                                      \
            fprintf(stderr, "FAIL %s:%d: got %lld want %lld\n",             \
                    __FILE__, __LINE__, g_, w_);                             \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static void test_guest_viewport(void)
{
    video_rect view = video_guest_viewport(640, 480, (video_rect){0, 60, 1800, 1200});
    CHECK_EQ(view.x, 100);
    CHECK_EQ(view.y, 60);
    CHECK_EQ(view.w, 1600);
    CHECK_EQ(view.h, 1200);

    view = video_guest_viewport(640, 480, (video_rect){0, 38, 1001, 701});
    CHECK_EQ(view.x, 33);
    CHECK_EQ(view.y, 38);
    CHECK_EQ(view.w, 934);
    CHECK_EQ(view.h, 701);
    CHECK(video_viewport_contains(view, 801, 615, 1001, 769, 27, 31));
    CHECK(!video_viewport_contains(view, 801, 615, 1001, 769, 26, 31));
    CHECK(!video_viewport_contains(view, 801, 615, 1001, 769, 774, 31));
    CHECK(!video_viewport_contains(view, 801, 615, 1001, 769, 27, -1));
    CHECK(!video_viewport_contains(view, 801, 615, 0, 769, 27, 31));

    view = video_guest_viewport(640, 480, (video_rect){0, 1, 1, 1});
    CHECK_EQ(view.w, 1);
    CHECK_EQ(view.h, 1);
    CHECK_EQ(video_guest_viewport(640, 480, (video_rect){0}).w, 0);
    CHECK_EQ(video_guest_viewport(0, 480, (video_rect){0, 0, 2, 2}).w, 0);

    int fallback = -1;
    const video_rect available = {0, 60, 1800, 1200};
    view = video_scaled_viewport(640, 480, available, VIDEO_INTEGER, &fallback);
    CHECK_EQ(view.w, 1280);
    CHECK_EQ(view.h, 960);
    CHECK_EQ(view.x, 260);
    CHECK_EQ(view.y, 180);
    CHECK_EQ(fallback, 0);
    CHECK_EQ(video_effective_filter((video_preferences){VIDEO_INTEGER, VIDEO_LINEAR},
                                   view, 640, 480, fallback), VIDEO_NEAREST);
    view = video_scaled_viewport(640, 480, available, VIDEO_ORIGINAL, &fallback);
    CHECK_EQ(view.w, 640);
    CHECK_EQ(view.h, 480);
    view = video_scaled_viewport(640, 480, (video_rect){0, 0, 639, 479}, VIDEO_INTEGER, &fallback);
    CHECK_EQ(view.w, 638);
    CHECK_EQ(view.h, 479);
    CHECK_EQ(fallback, 1);
    CHECK_EQ(video_effective_filter((video_preferences){VIDEO_INTEGER, VIDEO_AUTOMATIC},
                                   view, 640, 480, fallback), VIDEO_LINEAR);
    const video_preferences automatic = {VIDEO_FIT, VIDEO_AUTOMATIC};
    CHECK(video_use_pixelart(automatic, (video_rect){0, 0, 960, 720}, 640, 480, 1920, 1080));
    CHECK(!video_use_pixelart(automatic, (video_rect){0, 0, 960, 720}, 640, 480, 3840, 2160));
    CHECK(!video_use_pixelart(automatic, (video_rect){0, 0, 320, 240}, 640, 480, 1920, 1080));
    CHECK(!video_use_pixelart(automatic, (video_rect){0, 0, 1280, 960}, 640, 480, 1920, 1080));
    CHECK(!video_use_pixelart((video_preferences){VIDEO_FIT, VIDEO_LINEAR}, (video_rect){0, 0, 960, 720},
                              640, 480, 1920, 1080));

}

static void test_ticks(void)
{
    uint64_t a = plat_ticks_ns();
    plat_sleep_ms(5);
    uint64_t b = plat_ticks_ns();

    CHECK(b > a);
    /* Allow for scheduling delays on CI hosts. */
    CHECK(b - a >= 4000000ull);
    CHECK(b - a < 500000000ull);

    uint32_t ma = plat_ticks_ms();
    plat_sleep_ms(3);
    uint32_t mb = plat_ticks_ms();
    CHECK(mb >= ma + 2);
}

static void test_video(void)
{
    plat_video_mode m = { 640, 480, 32, 52, 0 };
    CHECK(plat_video_open(&m) == 0);

    int stride = 0;
    uint32_t *px = plat_video_lock(&stride);
    CHECK(px != NULL);
    CHECK(stride == 640);       /* The original caps the width at 0x280. */

    /* The host surface reserves 0x34 extra rows for the original toolbar layout. */
    px[0] = 0xdeadbeef;
    plat_video_unlock();
    plat_video_present();
    plat_video_close();

    CHECK(plat_video_lock(&stride) == NULL);
}

static void test_toolbar(void)
{
    enum { WIDTH = HOST_UI_MIN_WIDTH, STRIDE = WIDTH + 3, HEIGHT = 120 };
    uint32_t frame[HOST_UI_ROWS + HEIGHT][STRIDE] = {{0}};
    host_ui_status status = {
        .display = "Cirrus", .width = 640, .height = 480, .bpp = 32,
        .audio_enabled = 1, .settings_enabled = 1, .cd_enabled = 1,
        .activity = {[HOST_ACTIVITY_IDE] = HOST_ACTIVITY_IDLE},
    };
    CHECK_EQ(HOST_UI_TOP, 30);
    CHECK_EQ(HOST_UI_BOTTOM, 24);
    CHECK_EQ(host_ui_hit(WIDTH, 18, 15), HOST_UI_POWER);
    CHECK_EQ(host_ui_hit(WIDTH, 48, 15), HOST_UI_PAUSE);
    CHECK_EQ(host_ui_hit(WIDTH, 78, 15), HOST_UI_RESET);
    CHECK_EQ(host_ui_hit(WIDTH, 120, 15), HOST_UI_CD);
    CHECK_EQ(host_ui_hit(WIDTH, 150, 15), HOST_UI_SCREENSHOT);
    CHECK_EQ(host_ui_hit(WIDTH, 180, 15), HOST_UI_MENU);
    CHECK_EQ(host_ui_hit(WIDTH, WIDTH - 18, 15), HOST_UI_FULLSCREEN);
    CHECK_EQ(host_ui_hit(WIDTH, 100, 15), HOST_UI_NONE);
    CHECK_EQ(host_ui_hit(WIDTH, WIDTH - 18, 35), HOST_UI_NONE);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_ROOT, 180, 45), HOST_UI_SETTINGS);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_ROOT, 180, 67), HOST_UI_HARDWARE);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_ROOT, 180, 89), HOST_UI_SUSPEND);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_ROOT, 180, 111), HOST_UI_MACHINE_MENU);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_ROOT, 180, 133), HOST_UI_DISPLAY_MENU);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_ROOT, 180, 155), HOST_UI_TOOLS_MENU);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_ROOT, 180, 177), HOST_UI_NONE);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_MACHINE, 180, 67), HOST_UI_SPEED);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_MACHINE, 180, 131), HOST_UI_GUEST_SHUTDOWN);
    CHECK(!host_ui_action_enabled(HOST_UI_GUEST_SHUTDOWN, &status));
    status.guest_shutdown_available = 1;
    CHECK(host_ui_action_enabled(HOST_UI_GUEST_SHUTDOWN, &status));
    status.guest_shutdown_available = 0;
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_DISPLAY, 180, 45), HOST_UI_MENU_BACK);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_DISPLAY, 180, 67), HOST_UI_SCALE_FIT);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_DISPLAY, 180, 89), HOST_UI_SCALE_INTEGER);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_DISPLAY, 180, 111), HOST_UI_SCALE_ORIGINAL);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_DISPLAY, 180, 133), HOST_UI_COPY_SCREENSHOT);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_TOOLS, 180, 67), HOST_UI_INSTALL_GUEST_TOOLS);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_TOOLS, 180, 89), HOST_UI_GUEST_CLIPBOARD);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_TOOLS, 180, 111), HOST_UI_SEND_GUEST_TEXT);
    CHECK_EQ(host_ui_menu_hit(HOST_MENU_TOOLS, 180, 133), HOST_UI_GUEST_DAEMON_STATUS);
    CHECK(!host_ui_action_enabled(HOST_UI_TOOLS_MENU, &(host_ui_status){.hobbit = 1, .settings_enabled = 1}));
    CHECK(host_ui_action_enabled(HOST_UI_DISPLAY_MENU, &(host_ui_status){.hobbit = 1}));
    CHECK(host_ui_action_enabled(HOST_UI_INSTALL_GUEST_TOOLS, &(host_ui_status){.settings_enabled = 1}));
    CHECK(!host_ui_action_enabled(HOST_UI_INSTALL_GUEST_TOOLS, &(host_ui_status){.settings_enabled = 1, .hobbit = 1}));
    CHECK(host_ui_action_enabled(HOST_UI_COPY_SCREENSHOT, &status));
    CHECK(host_ui_action_enabled(HOST_UI_COPY_SCREENSHOT, &(host_ui_status){.display = "Hobbit", .hobbit = 1}));
    CHECK(!host_ui_action_enabled(HOST_UI_COPY_SCREENSHOT, &(host_ui_status){0}));
    frame[HOST_UI_TOP][0] = 0xff123456u;
    frame[HOST_UI_TOP + HEIGHT - 1][WIDTH - 1] = 0xffabcdefu;
    host_ui_draw((host_ui_canvas){.pixels = &frame[0][0], .stride = STRIDE, .scale = 1}, WIDTH, HEIGHT, &status);
    const unsigned status_row = HOST_UI_TOP + HEIGHT + 11;
    unsigned activity = WIDTH / 2;
    while (activity < WIDTH - 1 && frame[status_row][activity] != 0xff657b91u)
        ++activity;
    CHECK_EQ(frame[status_row][activity], 0xff657b91u);
    const uint32_t idle = frame[2][34];
    status.hover = HOST_UI_PAUSE;
    status.activity[HOST_ACTIVITY_IDE] = HOST_ACTIVITY_WRITE;
    status.panel_leds = 0x93;
    host_ui_draw((host_ui_canvas){.pixels = &frame[0][0], .stride = STRIDE, .scale = 1}, WIDTH, HEIGHT, &status);
    CHECK_EQ(frame[status_row][activity], 0xffff8b93u);
    const unsigned bottom = HOST_UI_TOP + HEIGHT;
    unsigned led0 = 0, led1 = 0;
    for (unsigned x = 0; x < WIDTH; ++x) {
        led0 += frame[bottom + 8][x] == 0xff86a196u;
        led1 += frame[bottom + 14][x] == 0xff86a196u;
    }
    CHECK_EQ(led0, 9);
    CHECK_EQ(led1, 3);
    CHECK(frame[2][34] != idle);
    CHECK_EQ(frame[HOST_UI_TOP][0], 0xff123456u);
    CHECK_EQ(frame[HOST_UI_TOP + HEIGHT - 1][WIDTH - 1], 0xffabcdefu);
    for (unsigned y = 0; y < HOST_UI_ROWS + HEIGHT; ++y)
        for (unsigned x = WIDTH; x < STRIDE; ++x)
            CHECK_EQ(frame[y][x], 0);

    status.powered_off = 1;
    host_ui_draw((host_ui_canvas){.pixels = &frame[0][0], .stride = STRIDE, .scale = 1}, WIDTH, HEIGHT, &status);
    CHECK(frame[HOST_UI_TOP][0] != 0xff123456u);
}

static void test_hidpi_toolbar(void)
{
    enum { WIDTH = HOST_UI_MIN_WIDTH + 1, HEIGHT = 120, STRIDE = WIDTH * 2 + 3 };
    static uint32_t pixels[(HOST_UI_ROWS + HEIGHT) * 2][STRIDE];
    static uint32_t baseline[HOST_UI_ROWS + HEIGHT][WIDTH];
    const host_ui_status status = {.display = "Cirrus", .width = 640, .height = 480,
                                   .bpp = 32, .audio_enabled = 1, .settings_enabled = 1};
    pixels[HOST_UI_TOP * 2 + 1][1] = 0xffaabbccu;
    host_ui_draw((host_ui_canvas){.pixels = &baseline[0][0], .stride = WIDTH, .scale = 1}, WIDTH, HEIGHT, &status);
    host_ui_draw((host_ui_canvas){.pixels = &pixels[0][0], .stride = STRIDE, .scale = 2}, WIDTH, HEIGHT, &status);
    CHECK_EQ(pixels[HOST_UI_TOP * 2 + 1][1], 0xffaabbccu);
    unsigned accent_mismatches = 0;
    for (unsigned y = 0; y < 4; ++y) {
        for (unsigned x = 0; x < WIDTH * 2; ++x) {
            const uint32_t color = x < 2 * (WIDTH / 2) ? 0xff528ff1u : 0xffcf4652u;
            accent_mismatches += pixels[y][x] != color;
            accent_mismatches += baseline[y / 2][x / 2] != color;
        }
    }
    CHECK_EQ(accent_mismatches, 0);
    unsigned native_icon_pixels = 0;
    for (unsigned y = 16; y < 44; ++y)
        for (unsigned x = 332; x < 360; ++x)
            native_icon_pixels += pixels[y][x] != baseline[y / 2][x / 2];
    CHECK(native_icon_pixels > 10);
    for (unsigned y = 0; y < (HOST_UI_ROWS + HEIGHT) * 2; ++y)
        CHECK_EQ(pixels[y][WIDTH * 2], 0u);
}

static void test_video_reopen(void)
{
    plat_video_mode a = { 640, 480, 32, 52, 0 };
    plat_video_mode b = { 800, 600, 32, 52, 0 };
    CHECK(plat_video_open(&a) == 0);
    CHECK(plat_video_open(&a) == 0);
    plat_video_present(); /* Establish a texture before switching modes. */
    CHECK(plat_video_open(&b) == 0);
    int stride = 0;
    uint32_t *px = plat_video_lock(&stride);
    CHECK(px != NULL);
    CHECK(stride == 800);

    /*
     * Presenting a frame must leave the pixel buffer intact. SDL_UpdateTexture
     * uploads it without writing back.
     */
    px[0]           = 0xA1B2C3D4u;
    px[1]           = 0x11223344u;
    px[stride * 3]  = 0x55667788u;
    plat_video_unlock();
    plat_video_present();

    int stride2 = 0;
    uint32_t *px2 = plat_video_lock(&stride2);
    CHECK(px2 == px);
    CHECK_EQ(px2[0], 0xA1B2C3D4u);
    CHECK_EQ(px2[1], 0x11223344u);
    CHECK_EQ(px2[stride2 * 3], 0x55667788u);
    plat_video_unlock();
    plat_video_close();
}

#ifdef BEBOX_HAVE_SDL3
static void test_screenshot_clipboard(void)
{
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return;
    if (strcmp(SDL_GetCurrentVideoDriver(), "dummy")) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return;
    }

    uint32_t pixels[] = {0x00112233, 0xff445566, 0x00778899, 0xffaabbcc};
    CHECK_EQ(plat_video_copy_screenshot(pixels, 2, 2), 0);
    CHECK_EQ(plat_video_copy_screenshot(NULL, 2, 2), -1);
    size_t size = 0;
    uint8_t *png = SDL_GetClipboardData("image/png", &size);
    CHECK(png != NULL && size > 45);
    if (png && size > 45) {
        static const uint8_t header[] = {
            0x89, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R',
            0, 0, 0, 2, 0, 0, 0, 2, 8, 2, 0, 0, 0
        };
        CHECK(memcmp(png, header, sizeof header) == 0);
        const uint32_t compressed = ((uint32_t)png[33] << 24) | ((uint32_t)png[34] << 16) |
                                    ((uint32_t)png[35] << 8) | png[36];
        CHECK(memcmp(png + 37, "IDAT", 4) == 0);
        CHECK(compressed <= size - 45);
        if (compressed <= size - 45) {
            const uint8_t expected[] = {0, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
                                        0, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc};
            uint8_t rgb[sizeof expected] = {0};
            uLongf length = sizeof rgb;
            CHECK_EQ(uncompress(rgb, &length, png + 41, compressed), Z_OK);
            CHECK_EQ(length, sizeof expected);
            CHECK(memcmp(rgb, expected, sizeof rgb) == 0);
        }
    }
    SDL_free(png);
    CHECK_EQ(plat_video_copy_screenshot(pixels, 1, 1), 0);
    png = SDL_GetClipboardData("image/png", &size);
    CHECK(png && size > 24 && png[19] == 1 && png[23] == 1);
    SDL_free(png);
    CHECK(SDL_ClearClipboardData());
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

static void test_hidden_frame(void)
{
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return;
    if (strcmp(SDL_GetCurrentVideoDriver(), "dummy")) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return;
    }
    const plat_video_mode mode = {640, 480, 32, HOST_UI_ROWS, HOST_UI_TOP};
    const host_ui_status status = {.display = "Cirrus", .paused = 1};
    CHECK_EQ(plat_video_open(&mode), 0);
    uint32_t *pixels = plat_video_lock(NULL);
    for (int i = 0; i < mode.width * mode.height; ++i)
        pixels[mode.width * HOST_UI_TOP + i] = 0xff2468acu;
    plat_video_present_ui(&status);
    int count = 0;
    SDL_Window **windows = SDL_GetWindows(&count);
    CHECK(count == 1);
    SDL_Window *window = count == 1 ? windows[0] : NULL;
    SDL_free(windows);
    if (window) {
        SDL_Renderer *renderer = SDL_GetRenderer(window);
        const SDL_Rect point = {320, 270, 1, 1};
        CHECK(SDL_HideWindow(window));
        plat_input_poll();
        for (int i = 0; i < mode.width * mode.height; ++i)
            pixels[mode.width * HOST_UI_TOP + i] = 0xffac6824u;
        plat_video_present_ui(&status);
        SDL_Surface *hidden = SDL_RenderReadPixels(renderer, &point);
        Uint8 red = 0, green = 0, blue = 0;
        CHECK(hidden && SDL_ReadSurfacePixel(hidden, 0, 0, &red, &green, &blue, NULL));
        CHECK_EQ(red, 0x24);
        SDL_DestroySurface(hidden);

        CHECK(SDL_ShowWindow(window));
        plat_input_poll();
        SDL_Surface *revealed = SDL_RenderReadPixels(renderer, &point);
        CHECK(revealed && SDL_ReadSurfacePixel(revealed, 0, 0, &red, &green, &blue, NULL));
        CHECK_EQ(red, 0xac);
        SDL_DestroySurface(revealed);
    }
    plat_video_close();
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}
#endif

static int audio_calls;
static int audio_bytes;
static int audio_nonzero;

static void audio_cb(int16_t *s, int len)
{
    audio_calls++;
    audio_bytes += len;
    int ns = len / 2;                /* Count 16-bit samples across both channels. */
    for (int i = 0; i < ns; i++) {
        s[i] = (int16_t)((i & 1) ? 12000 : -12000);
        if (s[i]) audio_nonzero++;
    }
}

static void test_audio(void)
{
#ifdef BEBOX_HAVE_SDL3
    CHECK(plat_audio_open(audio_cb) == 0);
#else
    CHECK(plat_audio_open(audio_cb) != 0);
#endif
    plat_audio_pause(0);
    plat_audio_pause(1);
    plat_audio_close();

    CHECK(plat_audio_open(NULL) != 0);
    plat_audio_close();
}

/*
 * When SDL3 is built in, unpausing must fetch audio in whole 1024-frame stereo
 * blocks.
 */
static void test_audio_stream(void)
{
#ifdef BEBOX_HAVE_SDL3
    audio_calls = audio_bytes = audio_nonzero = 0;
    CHECK(plat_audio_open(audio_cb) == 0);
    plat_audio_pause(0);
    plat_sleep_ms(400);
    plat_audio_pause(1);
    plat_sleep_ms(60);
    plat_audio_close();

    CHECK(audio_calls > 0);
    CHECK(audio_bytes > 0);
    CHECK_EQ(audio_bytes % (PLAT_AUDIO_SAMPLES * 4), 0);  /* 1024*2ch*2B */
    CHECK(audio_nonzero > 0);
#endif
}

static void test_mutex(void)
{
    plat_mutex *m = plat_mutex_new();
    CHECK(m != NULL);
    plat_mutex_lock(m);
    plat_mutex_unlock(m);
    plat_mutex_free(m);

    plat_cond *c = plat_cond_new();
    CHECK(c != NULL);
    plat_mutex *m2 = plat_mutex_new();
    plat_cond_signal(c);
    plat_cond_broadcast(c);
    plat_cond_free(c);
    plat_mutex_free(m2);
}

struct targ { int value; int done; };

static int thread_fn(void *p)
{
    struct targ *t = p;
    t->value = 42;
    t->done = 1;
    return 7;
}

static void test_thread(void)
{
    struct targ t = { 0, 0 };
    plat_thread *th = plat_thread_start(thread_fn, &t);
    CHECK(th != NULL);
    plat_thread_join(th);
    CHECK(t.done == 1);
    CHECK(t.value == 42);
}

static void test_dirs(void)
{
    char buf[1024];

    CHECK(plat_user_dir(buf, sizeof(buf), "BeBox") == 0);
    CHECK(strstr(buf, "BeBox") != NULL);

    CHECK(plat_app_dir(buf, sizeof(buf)) == 0);
    CHECK(buf[0] == '/');

    /*
     * Use the absolute application directory so enumeration works when CTest runs
     * from the build directory.
     */
    char appdir[1024];
    CHECK(plat_app_dir(appdir, sizeof(appdir)) == 0);

    plat_dir *d = plat_dir_open(appdir);
    CHECK(d != NULL);
    if (d) {
        char name[256];
        int is_dir = -1;
        int n = 0;
        int saw_dot = 0, saw_dotdot = 0;

        while (plat_dir_next(d, name, sizeof(name), &is_dir)) {
            n++;
            CHECK(is_dir == 0 || is_dir == 1);
            if (strcmp(name, ".") == 0)  { saw_dot = 1;    CHECK_EQ(is_dir, 1); }
            if (strcmp(name, "..") == 0) { saw_dotdot = 1; CHECK_EQ(is_dir, 1); }
            if (n > 1000) break;
        }
        plat_dir_close(d);

        /* Include "." and ".." to match Win32 enumeration. */
        CHECK_EQ(saw_dot, 1);
        CHECK_EQ(saw_dotdot, 1);
        CHECK(n >= 2);
    }

    CHECK(plat_dir_open("/nope") == NULL);
    CHECK(plat_dir_open(NULL) == NULL);
    plat_dir_close(NULL);
    CHECK_EQ(plat_dir_next(NULL, buf, sizeof(buf), NULL), 0);

    /* Mount points are NUL-separated and start with "/". */
    char drives[2048];
    int r = plat_list_drives(drives, sizeof(drives));
    CHECK(r > 1);
    if (r > 1) {
        CHECK(drives[0] == '/');
        CHECK_EQ(drives[1], '\0');
    }
    CHECK_EQ(plat_list_drives(drives, 1), 0);
    CHECK_EQ(plat_list_drives(NULL, sizeof(drives)), 0);

    /* A missing network backend is rejected. */
    CHECK(plat_net_open(NULL) == NULL);
}

static void test_text_edit_commit(void)
{
    char value[24] = "A中文B";
    host_path_edit edit = {.caret = 7, .anchor = 1};
    CHECK(!host_path_replace(value, sizeof value, &edit, "line\nbreak", 0));
    CHECK(!host_path_replace(value, sizeof value, &edit, "\xed\xa0\x80", 0));
    CHECK(!host_path_replace(value, sizeof value, &edit, "0123456789012345678901", 0));
    CHECK(strcmp(value, "A中文B") == 0);
    CHECK_EQ(edit.caret, 7);
    CHECK_EQ(edit.anchor, 1);
    CHECK(host_path_replace(value, sizeof value, &edit, "テスト", 0));
    CHECK(strcmp(value, "AテストB") == 0);
    CHECK_EQ(edit.caret, 10);
    CHECK_EQ(edit.anchor, 10);
}

static void test_text_keyboard_selection(void)
{
    char value[40] = "A中あ한B";
    const size_t end = strlen(value);
    host_path_edit edit = {.caret = end, .anchor = end};
    host_path_move(value, &edit, -1, 0, 1);
    host_path_move(value, &edit, -1, 0, 1);
    CHECK_EQ(edit.caret, end - 4);
    CHECK_EQ(edit.anchor, end);
    host_path_move(value, &edit, 1, 0, 0);
    CHECK_EQ(edit.caret, end);
    CHECK_EQ(edit.anchor, end);
    host_path_move(value, &edit, -1, 1, 1);
    CHECK_EQ(edit.caret, 0);
    CHECK_EQ(edit.anchor, end);
    host_path_move(value, &edit, 1, 0, 1);
    CHECK_EQ(edit.caret, 1);
    CHECK_EQ(edit.anchor, end);
    CHECK(host_path_replace(value, sizeof value, &edit, "新かな한", 0));
    CHECK(strcmp(value, "A新かな한") == 0);
}

static void test_text_pointer_selection(void)
{
    const host_text_span span = {20, 240};
    char mixed[40] = "中あ한𠀀";
    const size_t end = strlen(mixed);
    host_path_edit edit = {0};
    host_path_pointer(mixed, &edit, span, 260, 0, 0);
    CHECK_EQ(edit.caret, end);
    host_path_pointer(mixed, &edit, span, 20, 1, 0);
    CHECK_EQ(edit.anchor, end);
    CHECK_EQ(edit.caret, 0);
    CHECK(host_path_replace(mixed, sizeof mixed, &edit, "new", 0));
    CHECK(strcmp(mixed, "new") == 0);
#ifdef BEBOX_HAVE_SYSTEM_TEXT
    const char composed[] = "A\u0301";
    host_path_pointer(composed, &edit, span, 20, 0, 0);
    host_path_pointer(composed, &edit, (host_text_span){20, 1}, 21, 1, 1);
    CHECK_EQ(edit.caret, strlen(composed));
    CHECK_EQ(edit.anchor, 0);
#endif

    const char path[] = "abcdefghijklmnopqrstuvwxyz";
    const host_text_span narrow = {20, 40};
    edit = (host_path_edit){0};
    host_path_pointer(path, &edit, narrow, 20, 0, 0);
    host_path_pointer(path, &edit, narrow, 59, 1, 0);
    CHECK(edit.caret > 0 && edit.caret < sizeof path - 1);
    const size_t inside = edit.caret;
    CHECK_EQ(edit.view_start, 0);
    for (unsigned i = 0; i < sizeof path; ++i)
        host_path_pointer(path, &edit, narrow, 61, 1, 1);
    CHECK_EQ(edit.caret, sizeof path - 1);
    CHECK_EQ(edit.anchor, 0);
    CHECK(edit.view_start > inside);
    host_path_pointer(path, &edit, narrow, 20, 1, 0);
    CHECK(edit.caret > 0 && edit.caret < sizeof path - 1);
    for (unsigned i = 0; i < sizeof path; ++i)
        host_path_pointer(path, &edit, narrow, 19, 1, 1);
    CHECK_EQ(edit.caret, 0);
    CHECK_EQ(edit.view_start, 0);
}

static void test_ime_editing_offsets(void)
{
    host_ime_view ime = host_ime_editing("a𠀀한", 1, 1);
    CHECK_EQ(ime.caret, 1);
    CHECK_EQ(ime.selection, 4);
    ime = host_ime_editing("a𠀀한", -1, -1);
    CHECK_EQ(ime.caret, 8);
    CHECK_EQ(ime.selection, 0);
    ime = host_ime_editing("a𠀀한", 2, 99);
    CHECK_EQ(ime.caret, 5);
    CHECK_EQ(ime.selection, 3);
}

#ifdef BEBOX_HAVE_SYSTEM_TEXT
static void test_ime_caret_geometry(void)
{
    enum { WIDTH = HOST_MANAGER_MIN_WIDTH, HEIGHT = HOST_MANAGER_MIN_HEIGHT };
    uint32_t *pixels = calloc(WIDTH * HEIGHT, sizeof *pixels);
    CHECK(pixels != NULL);
    if (!pixels) return;
    host_text_area area = {0};
    const host_ime_view ime = {"日本한", 3, 0};
    host_ui_canvas canvas = {pixels, WIDTH, 1, &area, NULL};
    char query[32] = "A中文B";
    host_manager_view view = {.query = query, .searching = 1, .search_edit = {.caret = 7, .anchor = 1},
                              .running = "", .running_name = "", .message = "", .library = "",
                              .instance_path = ""};
    host_manager_draw(canvas, WIDTH, HEIGHT, &view);
    CHECK(area.has_selection);
    canvas.ime = &ime;
    host_manager_draw(canvas, WIDTH, HEIGHT, &view);
    CHECK(area.w > 0 && area.h > 0 && area.caret > 0 && area.caret < area.w);
    CHECK(area.composing);
    CHECK(strcmp(query, "A中文B") == 0);
    CHECK_EQ(view.search_edit.caret, 7);
    CHECK_EQ(view.search_edit.anchor, 1);
    canvas.ime = NULL;
    host_manager_draw(canvas, WIDTH, HEIGHT, &view);
    CHECK(!area.composing && area.has_selection);
    CHECK(host_path_replace(query, sizeof query, &view.search_edit, ime.text, 0));
    CHECK(strcmp(query, "A日本한B") == 0);
    view.searching = 0;
    area = (host_text_area){0};
    host_manager_draw(canvas, WIDTH, HEIGHT, &view);
    CHECK_EQ(area.w, 0);
    free(pixels);
}

static void test_cjk_font_fallback(void)
{
    enum { WIDTH = HOST_MANAGER_MIN_WIDTH, HEIGHT = HOST_MANAGER_MIN_HEIGHT };
    uint32_t *actual = calloc(WIDTH * HEIGHT, sizeof *actual);
    uint32_t *replacement = calloc(WIDTH * HEIGHT, sizeof *replacement);
    CHECK(actual && replacement);
    if (actual && replacement) {
        host_manager_view view = {.query = "中日한", .searching = 1, .search_edit = {.caret = 9},
                                  .running = "", .running_name = "", .message = "", .library = "",
                                  .instance_path = ""};
        host_manager_draw((host_ui_canvas){.pixels = actual, .stride = WIDTH, .scale = 1}, WIDTH, HEIGHT, &view);
        view.query = "???";
        view.search_edit.caret = 3;
        host_manager_draw((host_ui_canvas){.pixels = replacement, .stride = WIDTH, .scale = 1}, WIDTH, HEIGHT, &view);
        CHECK(memcmp(actual, replacement, WIDTH * HEIGHT * sizeof *actual) != 0);
    }
    free(replacement);
    free(actual);
}
#endif

static void test_manager_layout(void)
{
    enum { WIDTH = HOST_MANAGER_MIN_WIDTH, HEIGHT = HOST_MANAGER_MIN_HEIGHT };
    unsigned row = 0;
    CHECK_EQ(host_manager_hit(WIDTH, HEIGHT, 146, 24, &row, 0), 0);
    CHECK_EQ(host_manager_hit(WIDTH, HEIGHT, 295, 107, &row, 0), HOST_MANAGER_START);
    CHECK_EQ(host_manager_hit(WIDTH, HEIGHT, 405, 107, &row, 0), HOST_MANAGER_SETTINGS);
    CHECK_EQ(host_manager_hit(WIDTH, HEIGHT, 482, 107, &row, 0), HOST_MANAGER_INSTANCE_MENU);
    CHECK_EQ(host_manager_hit(WIDTH, HEIGHT, 305, 217, &row, 0), 0);
    CHECK_EQ(host_manager_hit(WIDTH, HEIGHT, 305, 217, &row, 1), HOST_MANAGER_OPEN_LOG);
    CHECK_EQ(host_manager_hit(WIDTH, HEIGHT, WIDTH - 40, 23, &row, 0), HOST_MANAGER_APP_MENU);
    CHECK_EQ(host_manager_menu_hit(HOST_MANAGER_INSTANCE_MENU, WIDTH, HEIGHT, 441, 142),
             HOST_MANAGER_RENAME);
    CHECK_EQ(host_manager_menu_hit(HOST_MANAGER_INSTANCE_MENU, WIDTH, HEIGHT, 441, 168),
             HOST_MANAGER_FOLDER);
    CHECK_EQ(host_manager_menu_hit(HOST_MANAGER_INSTANCE_MENU, WIDTH, HEIGHT, 441, 193),
             HOST_MANAGER_ADD_CD);
    CHECK_EQ(host_manager_menu_hit(HOST_MANAGER_INSTANCE_MENU, WIDTH, HEIGHT, 441, 220),
             HOST_MANAGER_DELETE);
    CHECK_EQ(host_cd_hit(180, 191, 1, NULL), -1);
    CHECK_EQ(host_manager_menu_hit(HOST_MANAGER_APP_MENU, WIDTH, HEIGHT, WIDTH - 40, 83),
             HOST_MANAGER_ABOUT);
    CHECK(!host_manager_menu_enabled(HOST_MANAGER_DELETE, 1, 1, 0));
    CHECK(host_manager_menu_enabled(HOST_MANAGER_FOLDER, 1, 1, 0));
    CHECK(host_manager_menu_enabled(HOST_MANAGER_ADD_CD, 0, 1, 1));
    CHECK(!host_manager_menu_enabled(HOST_MANAGER_ADD_CD, 0, 1, 0));
    CHECK(!host_manager_menu_enabled(HOST_MANAGER_ADD_CD, 1, 1, 1));

    bebox_instance item = {.id = "test", .name = "Test instance", .icon = BEBOX_ICON_CLASSIC};
    const bebox_instance *items[] = {&item};
    const host_manager_view view = {.items = items, .count = 1, .total = 1,
        .running = "", .running_name = "", .message = "", .library = "",
        .instance_path = "/test", .query = ""};
    for (unsigned scale = 1; scale <= 2; ++scale) {
        const unsigned stride = WIDTH * scale;
        uint32_t *pixels = calloc((size_t)stride * HEIGHT * scale, sizeof *pixels);
        CHECK(pixels != NULL);
        if (!pixels) return;
        host_manager_draw((host_ui_canvas){.pixels = pixels, .stride = stride, .scale = scale}, WIDTH, HEIGHT, &view);
        const unsigned left = 12 * scale, top = 101 * scale, size = 26 * scale;
        const uint32_t fill = pixels[(top + scale) * stride + left + scale];
        unsigned x0 = size, y0 = size, x1 = 0, y1 = 0;
        for (unsigned y = scale; y < size - scale; ++y)
            for (unsigned x = scale; x < size - scale; ++x) {
                if (pixels[(top + y) * stride + left + x] == fill) continue;
                if (x < x0) x0 = x;
                if (y < y0) y0 = y;
                if (x > x1) x1 = x;
                if (y > y1) y1 = y;
            }
        CHECK(x0 < x1 && y0 < y1);
        CHECK_EQ(x0 + x1, size - 1);
        CHECK_EQ(y0 + y1, size - 1);
        /* Automatic follows the configured machine. Explicit choices override it. */
        uint32_t model_centers[3];
        const size_t sample = (top + 10 * scale) * stride + left + 6 * scale;
        for (unsigned model = 0; model < 3; ++model) {
            item.hobbit = model == 2;
            item.cpu_603e = model != 0;
            item.icon = BEBOX_ICON_AUTOMATIC;
            host_manager_draw((host_ui_canvas){.pixels = pixels, .stride = stride, .scale = scale}, WIDTH, HEIGHT, &view);
            model_centers[model] = pixels[sample];
            for (unsigned other = 0; other < model; ++other)
                CHECK(model_centers[model] != model_centers[other]);
            item.icon = BEBOX_ICON_PPC_603 + model;
            host_manager_draw((host_ui_canvas){.pixels = pixels, .stride = stride, .scale = scale}, WIDTH, HEIGHT, &view);
            CHECK_EQ(pixels[sample], model_centers[model]);
        }
        item.icon = BEBOX_ICON_CLASSIC;
        free(pixels);
    }
}

static void test_preferences_layout(void)
{
    enum { WIDTH = HOST_PREFERENCES_WIDTH, HEIGHT = HOST_PREFERENCES_HEIGHT };
    static uint32_t pixels[HEIGHT][WIDTH];
    host_text_area area = {0};
    const host_ui_canvas canvas = {.pixels = &pixels[0][0], .stride = WIDTH, .scale = 1, .text_area = &area};
    host_preferences_draw(canvas, "/roms", "/instances", 1,
                          HOST_PREFERENCES_BROWSE, (host_path_edit){0}, "");
    const uint32_t background = pixels[10][0];
    const int rows[] = {43, 145};
    const int actions[] = {HOST_PREFERENCES_BROWSE, HOST_PREFERENCES_LIBRARY};
    for (unsigned i = 0; i < sizeof rows / sizeof rows[0]; ++i) {
        const int y = rows[i];
        CHECK(pixels[y][18] != background && pixels[y][478] != background);
        CHECK(pixels[y + 31][18] != background && pixels[y + 31][478] != background);
        CHECK_EQ(pixels[y + 32][18], background);
        CHECK_EQ(pixels[y + 32][478], background);
        CHECK_EQ(host_preferences_hit(478, y), actions[i]);
        CHECK_EQ(host_preferences_hit(478, y + 31), actions[i]);
        CHECK_EQ(host_preferences_hit(478, y + 32), 0);
        const int path = host_preferences_hit(26, y + 16);
        CHECK(path != 0 && path != actions[i]);
        CHECK_EQ(host_preferences_hit(26, y + 31), path);
        CHECK_EQ(host_preferences_hit(26, y + 32), 0);
    }
    CHECK_EQ(host_preferences_hit(26, rows[0] + 16), HOST_PREFERENCES_ROM_PATH);
    CHECK_EQ(host_preferences_hit(26, rows[1] + 16), HOST_PREFERENCES_LIBRARY_PATH);

    const uint32_t unselected = pixels[160][26];
    host_preferences_draw(canvas, "/roms", "/instances", 0,
                          HOST_PREFERENCES_LIBRARY_PATH, (host_path_edit){.caret = 10}, "");
    CHECK(pixels[160][26] != unselected);
    CHECK(area.has_text && area.has_selection);
    CHECK_EQ(area.x, host_preferences_path_span(HOST_PREFERENCES_LIBRARY_PATH).x);
    CHECK_EQ(area.w, host_preferences_path_span(HOST_PREFERENCES_LIBRARY_PATH).width);
}

static void test_setup_layout(void)
{
    enum { WIDTH = HOST_SETUP_WIDTH, LEFT = 224, RIGHT = WIDTH - 24 };
    const bebox_machine_setup setup = {.disk_mb = 512, .ram_mb = 32};
    const host_setup_preview preview = {.name = "Test instance", .media_status = ""};
    const unsigned height = host_setup_height(&setup, &preview, 0);
    uint32_t (*pixels)[WIDTH] = calloc(height, sizeof *pixels);
    CHECK(pixels != NULL);
    if (!pixels) return;
    host_setup_draw((host_ui_canvas){.pixels = &pixels[0][0], .stride = WIDTH, .scale = 1}, &setup,
                    HOST_SETUP_IMAGE, (host_path_edit){0}, &preview, "", 0);

    /* The name, model and hardware rows share a control column and outer edge. */
    const unsigned rows[] = {152, 208, 248, 288, 328};
    const uint32_t background = pixels[0][0];
    for (unsigned i = 0; i < sizeof rows / sizeof rows[0]; ++i) {
        const unsigned y = rows[i];
        CHECK(pixels[y][LEFT] != background);
        CHECK(pixels[y + 31][RIGHT - 1] != background);
        CHECK_EQ(pixels[y][LEFT - 1], background);
        CHECK_EQ(pixels[y][RIGHT], background);
        CHECK_EQ(pixels[y + 32][RIGHT - 1], background);
    }

    int direction = 0;
    CHECK_EQ(host_setup_hit(RIGHT - 1, 165, &direction, &setup, &preview, 0), HOST_SETUP_NAME);
    CHECK_EQ(host_setup_hit(RIGHT - 1, 304, &direction, &setup, &preview, 0), HOST_SETUP_MEMORY);
    CHECK_EQ(direction, 1);
    CHECK_EQ(host_setup_hit(RIGHT - 1, 320, &direction, &setup, &preview, 0), -1);
    free(pixels);
}

int main(void)
{
    test_guest_viewport();
    test_toolbar();
    test_hidpi_toolbar();
    test_manager_layout();
    test_preferences_layout();
    test_text_edit_commit();
    test_text_keyboard_selection();
    test_text_pointer_selection();
    test_ime_editing_offsets();
#ifdef BEBOX_HAVE_SYSTEM_TEXT
    test_cjk_font_fallback();
    test_ime_caret_geometry();
#endif
    test_setup_layout();
    test_ticks();
    test_video();
    test_video_reopen();
#ifdef BEBOX_HAVE_SDL3
    test_hidden_frame();
    test_screenshot_clipboard();
#endif
    test_audio();
    test_audio_stream();
    test_mutex();
    test_thread();
    test_dirs();

    if (failures) {
        fprintf(stderr, "test_plat: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_plat: all checks passed\n");
    return 0;
}
