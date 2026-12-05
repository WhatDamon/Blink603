/*
 * Test KBC registers, the injection FIFO, and SDL-to-PS/2 input. SDL_PushEvent
 * supplies host input without a physical keyboard. Original entry points include
 * FUN_0040fe20 for port writes, FUN_004054c0 for BEBOX_KEYS, and FUN_004113b0 for
 * mouse buttons.
 */
#include "core/kbc.h"
#include "platform/host_ui.h"
#include "platform/plat.h"

#include <stdio.h>
#include <string.h>

#ifdef BEBOX_HAVE_SDL3
#include <SDL3/SDL.h>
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

/* ------------------------------------------------------------------ */
/* ------------------------------------------------------------------ */

static void test_ports(void)
{
    /* Match the original port dispatcher at FUN_00401bb0. */
    CHECK(kbc_claims(KBC_PORT_DATA));
    CHECK(kbc_claims(KBC_PORT_STATUS));
    CHECK(kbc_claims(KBC_PORT_CMD));

    CHECK(!kbc_claims(0x5fu));
    CHECK(!kbc_claims(0x62u));
    CHECK(!kbc_claims(0x63u));
    CHECK(!kbc_claims(0x65u));
    CHECK(!kbc_claims(0x0060u + 0x100u));   /* Port decode includes the high byte. */
}

static void test_reset_baseline(void)
{
    kbc_dev k;
    memset(&k, 0xAA, sizeof k);
    kbc_reset(&k);

    /* Reset values come from the original routine at 0x4048e0 and its -v dump. */
    CHECK_EQ(k.cmd_byte, KBC_RESET_CMD_BYTE);
    CHECK_EQ(k.aux_enabled, 0);
    CHECK_EQ(k.status, KBC_RESET_STATUS);          /* 0x14 */
    CHECK_EQ(k.writes, 0);

    CHECK_EQ(kbc_pending(&k), 0);
    CHECK_EQ(k.injected, 0);
    CHECK_EQ(k.dropped, 0);
}

static void test_inject_fifo(void)
{
    kbc_dev k;
    kbc_reset(&k);

    CHECK_EQ(kbc_pending(&k), 0);
    CHECK_EQ(k.status & KBC_STATUS_OBF, 0);

    CHECK_EQ(kbc_inject(&k, 0x1e), 1);
    CHECK_EQ(kbc_inject(&k, 0xf0), 1);
    CHECK_EQ(kbc_inject(&k, 0x1e), 1);
    CHECK_EQ(kbc_pending(&k), 3);
    CHECK_EQ(k.injected, 3);

    /* The guest polls OBF to learn when port 0x60 is readable. */
    CHECK(k.status & KBC_STATUS_OBF);

    uint8_t b = 0;
    CHECK_EQ(kbc_io_read(&k, KBC_PORT_DATA, &b), 1);
    CHECK_EQ(b, 0x1e);
    CHECK_EQ(kbc_pending(&k), 2);
    CHECK(k.status & KBC_STATUS_OBF);

    CHECK_EQ(kbc_io_read(&k, KBC_PORT_DATA, &b), 1);
    CHECK_EQ(b, 0xf0);
    CHECK_EQ(kbc_io_read(&k, KBC_PORT_DATA, &b), 1);
    CHECK_EQ(b, 0x1e);

    CHECK_EQ(kbc_pending(&k), 0);
    CHECK_EQ(k.status & KBC_STATUS_OBF, 0);
}

static void test_inject_overflow(void)
{
    kbc_dev k;
    kbc_reset(&k);

    /* Discard and count bytes past the eight-entry FIFO capacity. */
    for (int i = 0; i < KBC_QUEUE_MAX; i++)
        CHECK_EQ(kbc_inject(&k, (uint8_t)(0x10 + i)), 1);

    CHECK_EQ(kbc_pending(&k), KBC_QUEUE_MAX);
    CHECK_EQ(k.dropped, 0);

    CHECK_EQ(kbc_inject(&k, 0x99), 0);
    CHECK_EQ(k.dropped, 1);
    CHECK_EQ(kbc_pending(&k), KBC_QUEUE_MAX);

    /* Reading an entry frees one reusable slot in the ring. */
    uint8_t b = 0;
    kbc_io_read(&k, KBC_PORT_DATA, &b);
    CHECK_EQ(b, 0x10);
    CHECK_EQ(kbc_inject(&k, 0x77), 1);
    CHECK_EQ(k.dropped, 1);
}

static void test_read_without_inject(void)
{
    kbc_dev k;
    kbc_reset(&k);

    /* With no queued input, reads from 0x60 fall back to the command response. */
    uint8_t b = 0xAA;
    CHECK_EQ(kbc_io_read(&k, KBC_PORT_DATA, &b), 1);
    CHECK_EQ(b, k.cmd_byte);

    kbc_io_write(&k, KBC_PORT_CMD, 0xaa);
    uint8_t st = 0;
    CHECK_EQ(kbc_io_read(&k, KBC_PORT_CMD, &st), 1);
    CHECK(st & KBC_STATUS_OBF);
    kbc_io_read(&k, KBC_PORT_CMD, &st);
    CHECK(st & KBC_STATUS_OBF);
    kbc_io_read(&k, KBC_PORT_DATA, &b);
    CHECK_EQ(b, 0x55);
    CHECK_EQ(k.status & KBC_STATUS_OBF, 0);

    kbc_io_write(&k, KBC_PORT_CMD, 0xd4);
    kbc_io_write(&k, KBC_PORT_DATA, 0xf2);
    kbc_io_read(&k, KBC_PORT_CMD, &st);
    CHECK_EQ(st & 0x21, 0x21);
    kbc_io_read(&k, KBC_PORT_DATA, &b);
    CHECK_EQ(b, 0xfa);
    kbc_io_read(&k, KBC_PORT_DATA, &b);
    CHECK_EQ(b, 0);

    CHECK_EQ(kbc_io_read(&k, 0x5f, &st), 0);
    CHECK_EQ(kbc_io_write(&k, 0x5f, 0), 0);
}

/* ------------------------------------------------------------------ */
/* ------------------------------------------------------------------ */

#ifdef BEBOX_HAVE_SDL3

/* Mirror the application's bebox_kbc_sink adapter. */
static int sink(void *user, uint8_t sc)
{
    return kbc_inject((kbc_dev *)user, sc);
}

static void push_key(SDL_Scancode sc, int down, int repeat)
{
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type            = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.scancode = sc;
    e.key.repeat      = repeat;
    SDL_PushEvent(&e);
}

static void test_sdl_key_bridge(void)
{
    kbc_dev k;
    kbc_reset(&k);

    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return;
    plat_input_reset();
    plat_input_set_sink(&k, sink);

    push_key(SDL_SCANCODE_A, 1, 0);
    CHECK_EQ(plat_input_poll(), 1);
    CHECK_EQ(kbc_pending(&k), 1);

    uint8_t b = 0;
    kbc_io_read(&k, KBC_PORT_DATA, &b);
    CHECK_EQ(b, 0x1e);

    /* Release sends the break prefix 0xf0 before 0x1e. */
    push_key(SDL_SCANCODE_A, 0, 0);
    plat_input_poll();
    CHECK_EQ(kbc_pending(&k), 2);

    kbc_io_read(&k, KBC_PORT_DATA, &b);
    CHECK_EQ(b, 0xf0);
    kbc_io_read(&k, KBC_PORT_DATA, &b);
    CHECK_EQ(b, 0x1e);

    /* Filter host auto-repeat. The guest controls repetition. */
    push_key(SDL_SCANCODE_B, 1, 1);
    plat_input_poll();
    CHECK_EQ(kbc_pending(&k), 0);

    push_key(SDL_SCANCODE_F13, 1, 0);
    plat_input_poll();
    CHECK_EQ(kbc_pending(&k), 0);

    push_key(SDL_SCANCODE_RETURN, 1, 0);
    plat_input_poll();
    CHECK_EQ(kbc_pending(&k), 1);
    kbc_io_read(&k, KBC_PORT_DATA, &b);
    CHECK_EQ(b, 0x1c);

    push_key(SDL_SCANCODE_SPACE, 1, 0);
    plat_input_poll();
    kbc_io_read(&k, KBC_PORT_DATA, &b);
    CHECK_EQ(b, 0x39);

    k.cmd_byte |= 0x40;
    push_key(SDL_SCANCODE_RIGHT, 1, 0);
    push_key(SDL_SCANCODE_RIGHT, 0, 0);
    push_key(SDL_SCANCODE_RCTRL, 1, 0);
    push_key(SDL_SCANCODE_RCTRL, 0, 0);
    plat_input_poll();
    const uint8_t extended[] = {0xe0, 0x4d, 0xe0, 0xcd, 0xe0, 0x1d, 0xe0, 0x9d};
    CHECK_EQ(kbc_pending(&k), sizeof extended);
    for (unsigned i = 0; i < sizeof extended; ++i) {
        CHECK_EQ(kbc_io_read(&k, KBC_PORT_DATA, &b), 1);
        CHECK_EQ(b, extended[i]);
    }

    plat_input_reset();
}

static int mouse_sink(void *user, int dx, int dy, unsigned buttons)
{
    return kbc_mouse(user, dx, dy, buttons);
}

static void test_sdl_mouse(void)
{
    kbc_dev k;
    kbc_reset(&k);

    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return;
    plat_input_reset();

    k.cmd_byte |= 2;
    k.aux_enabled = 1;
    plat_input_set_mouse_sink(&k, mouse_sink);
    SDL_Event motion = { .type = SDL_EVENT_MOUSE_MOTION };
    motion.motion.xrel = 12;
    motion.motion.yrel = 7;
    CHECK_EQ(SDL_PushEvent(&motion), 1);
    plat_input_poll();
    CHECK_EQ(kbc_irq(&k, 1), 1);
    const uint8_t packet[] = {0x28, 12, 249};
    for (unsigned i = 0; i < sizeof packet; i++) {
        uint8_t byte = 0;
        kbc_io_read(&k, KBC_PORT_DATA, &byte);
        CHECK_EQ(byte, packet[i]);
    }
    CHECK_EQ(kbc_irq(&k, 1), 0);

    /*
     * The original mouse encoding uses bit 0 for left, bit 1 for middle, and bit 2
     * for right.
     */
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    e.button.button = SDL_BUTTON_LEFT;
    e.button.x = 100;
    e.button.y = 200;
    SDL_PushEvent(&e);
    plat_input_poll();

    int mx = -1, my = -1, mb = -1;
    plat_input_mouse(&mx, &my, &mb);
    CHECK_EQ(mx, 100);
    CHECK_EQ(my, 200);
    CHECK_EQ(mb, 1);

    memset(&e, 0, sizeof e);
    e.type = SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.button = SDL_BUTTON_LEFT;
    e.button.x = 100;
    e.button.y = 200;
    SDL_PushEvent(&e);
    plat_input_poll();
    plat_input_mouse(&mx, &my, &mb);
    CHECK_EQ(mb, 0);

    memset(&e, 0, sizeof e);
    e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    e.button.button = SDL_BUTTON_RIGHT;
    SDL_PushEvent(&e);
    plat_input_poll();
    plat_input_mouse(&mx, &my, &mb);
    CHECK_EQ(mb, 4);

    plat_input_reset();
}

static unsigned host_clicks;
static host_ui_action last_host_action;

static void host_action(void *user, host_ui_action action)
{
    (void)user;
    last_host_action = action;
    host_clicks++;
}

static void push_mouse_button(unsigned type, int x, int y)
{
    SDL_Event event = {0};
    event.type = type;
    event.button.button = SDL_BUTTON_LEFT;
    event.button.x = x;
    event.button.y = y;
    CHECK_EQ(SDL_PushEvent(&event), 1);
}

static void test_sdl_toolbar_routing(void)
{
    CHECK(SDL_InitSubSystem(SDL_INIT_VIDEO));
    kbc_dev k;
    kbc_reset(&k);
    k.aux_enabled = 1;
    const plat_video_mode mode = {320, 300, 8, HOST_UI_ROWS, HOST_UI_TOP};
    host_ui_status status = {.display = "Cirrus", .settings_enabled = 1, .cd_enabled = 1};
    CHECK_EQ(plat_video_open(&mode), 0);
    plat_video_present_ui(&status);
    SDL_Window *window = NULL;
    int window_count = 0;
    SDL_Window **windows = SDL_GetWindows(&window_count);
    if (windows && window_count) window = windows[0];
    SDL_free(windows);
    CHECK(window != NULL);
    plat_input_poll();
    plat_input_reset();
    plat_input_set_mouse_sink(&k, mouse_sink);
    plat_input_set_host_action(NULL, host_action);
    host_clicks = 0;

    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, 18, 15);
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_UP, 48, 15);
    plat_input_poll();
    CHECK_EQ(host_clicks, 0);

    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, 180, 15);
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_UP, 180, 15);
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, 180, 67);
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_UP, 180, 67);
    plat_input_poll();
    CHECK_EQ(host_clicks, 1);
    CHECK_EQ(last_host_action, HOST_UI_HARDWARE);

    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, 180, 15);
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_UP, 180, 15);
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, 90, 100);
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_UP, 90, 100);
    plat_input_poll();
    CHECK_EQ(host_clicks, 1);
    CHECK_EQ(kbc_pending(&k), 0);
    CHECK_EQ(SDL_GetWindowRelativeMouseMode(window), false);

    /* A 320-pixel frame is centered in the 480-unit host window. */
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, 79, 100);
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_UP, 79, 100);
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, 400, 100);
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_UP, 400, 100);
    plat_input_poll();
    CHECK_EQ(kbc_pending(&k), 0);
    CHECK_EQ(SDL_GetWindowRelativeMouseMode(window), false);

    int cd_x = 0;
    const int status_y = HOST_UI_TOP + HOST_UI_BOTTOM / 2;
    while (cd_x < HOST_UI_MIN_WIDTH && host_ui_hit(HOST_UI_MIN_WIDTH, cd_x, status_y) != HOST_UI_CD)
        ++cd_x;
    CHECK(cd_x < HOST_UI_MIN_WIDTH);
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, cd_x, mode.height + status_y);
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_UP, cd_x, mode.height + status_y);
    plat_input_poll();
    CHECK_EQ(host_clicks, 2);
    CHECK_EQ(last_host_action, HOST_UI_CD);
    status.cd_enabled = 0;
    plat_video_present_ui(&status);
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, cd_x, mode.height + status_y);
    push_mouse_button(SDL_EVENT_MOUSE_BUTTON_UP, cd_x, mode.height + status_y);
    plat_input_poll();
    CHECK_EQ(host_clicks, 2);
    CHECK_EQ(kbc_pending(&k), 0);
    plat_input_reset();
    plat_video_close();
}

static void test_sdl_mouse_capture(void)
{
    CHECK(SDL_InitSubSystem(SDL_INIT_VIDEO));
    const plat_video_mode mode = {480, 300, 8, HOST_UI_ROWS, HOST_UI_TOP};
    const host_ui_status status = {.display = "Cirrus", .settings_enabled = 1};
    CHECK_EQ(plat_video_open(&mode), 0);
    plat_video_present_ui(&status);
    SDL_Window *window = NULL;
    int window_count = 0;
    SDL_Window **windows = SDL_GetWindows(&window_count);
    if (windows && window_count) window = windows[0];
    SDL_free(windows);
    CHECK(window != NULL);
    plat_input_poll();
    plat_input_reset();

    kbc_dev k;
    kbc_reset(&k);
    k.aux_enabled = 1;
    plat_input_set_sink(&k, sink);
    plat_input_set_mouse_sink(&k, mouse_sink);
    plat_input_set_host_action(NULL, host_action);

    /* Probe availability independently of the emulator's capture policy. */
    if (SDL_SetWindowRelativeMouseMode(window, true)) {
        SDL_SetWindowRelativeMouseMode(window, false);
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        push_mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, 150, 160);
        push_mouse_button(SDL_EVENT_MOUSE_BUTTON_UP, 150, 160);
        plat_input_poll();
        CHECK_EQ(SDL_GetWindowRelativeMouseMode(window), true);
        CHECK_EQ(kbc_pending(&k), 0);

        push_mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, 18, 15);
        plat_input_poll();
        CHECK_EQ(kbc_pending(&k), 3);
        for (unsigned i = 0; i < 3; i++) {
            uint8_t byte = 0;
            kbc_io_read(&k, KBC_PORT_DATA, &byte);
            CHECK_EQ(byte, i == 0 ? 9 : 0);
        }

        SDL_Event key = {.type = SDL_EVENT_KEY_DOWN};
        key.key.scancode = SDL_SCANCODE_F12;
#if defined(__APPLE__)
        key.key.mod = SDL_KMOD_LCTRL;
#else
        key.key.mod = SDL_KMOD_RCTRL;
#endif
        CHECK_EQ(SDL_PushEvent(&key), 1);
        key.type = SDL_EVENT_KEY_UP;
        key.key.mod = SDL_KMOD_NONE;
        CHECK_EQ(SDL_PushEvent(&key), 1);
        plat_input_poll();
        CHECK_EQ(SDL_GetWindowRelativeMouseMode(window), false);
        CHECK_EQ(kbc_pending(&k), 3);
        for (unsigned i = 0; i < 3; i++) {
            uint8_t byte = 0;
            kbc_io_read(&k, KBC_PORT_DATA, &byte);
            CHECK_EQ(byte, i == 0 ? 8 : 0);
        }

        host_clicks = 0;
        push_mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, 18, 15);
        push_mouse_button(SDL_EVENT_MOUSE_BUTTON_UP, 18, 15);
        plat_input_poll();
        CHECK_EQ(host_clicks, 1);
        CHECK_EQ(last_host_action, HOST_UI_POWER);
        CHECK_EQ(kbc_pending(&k), 0);
    }
    plat_input_reset();
    plat_video_close();
}

static void test_sdl_quit(void)
{
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return;
    SDL_Event event = { .type = SDL_EVENT_QUIT };
    CHECK_EQ(SDL_PushEvent(&event), 1);
    CHECK_EQ(plat_input_poll(), -1);
}

static void test_no_sink(void)
{
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return;
    plat_input_reset();

    push_key(SDL_SCANCODE_A, 1, 0);
    plat_input_poll();
    CHECK(1);
}

#endif /* BEBOX_HAVE_SDL3 */

static void test_firmware_buffer_timing(void)
{
    kbc_dev k;
    kbc_reset(&k);
    k.clock_hz = 1000000;
    uint8_t value = 0;

    CHECK_EQ(kbc_io_write(&k, KBC_PORT_CMD, 0x20), 1);
    CHECK_EQ(k.status & (KBC_STATUS_IBF | KBC_STATUS_OBF), KBC_STATUS_IBF);
    kbc_tick(&k, 49);
    CHECK_EQ(kbc_pending(&k), 0);
    kbc_tick(&k, 1);
    CHECK_EQ(kbc_pending(&k), 1);
    CHECK_EQ(k.status & (KBC_STATUS_IBF | KBC_STATUS_OBF), 0);
    kbc_tick(&k, 99);
    CHECK_EQ(k.status & KBC_STATUS_OBF, 0);
    CHECK_EQ(kbc_io_read(&k, KBC_PORT_DATA, &value), 1);
    CHECK_EQ(kbc_pending(&k), 1);
    kbc_tick(&k, 1);
    CHECK_EQ(k.status & KBC_STATUS_OBF, KBC_STATUS_OBF);
    CHECK_EQ(kbc_irq(&k, 0), 0);
    CHECK_EQ(kbc_io_read(&k, KBC_PORT_DATA, &value), 1);
    CHECK_EQ(value, KBC_RESET_CMD_BYTE);

    /* DR8 enables the mouse interface while command-byte bit 1 is clear. */
    CHECK_EQ(kbc_io_write(&k, KBC_PORT_CMD, 0xd4), 1);
    CHECK_EQ(kbc_io_write(&k, KBC_PORT_DATA, 0xf4), 1);
    kbc_tick(&k, 150);
    CHECK_EQ(kbc_irq(&k, 1), 1);
    CHECK_EQ(k.status & KBC_STATUS_AUX, KBC_STATUS_AUX);
    CHECK_EQ(kbc_io_read(&k, KBC_PORT_DATA, &value), 1);
    CHECK_EQ(value, 0xfa);
    CHECK_EQ(kbc_mouse(&k, 3, 2, 1), 1);
    kbc_tick(&k, 100);
    CHECK_EQ(kbc_irq(&k, 1), 1);
    CHECK_EQ(kbc_io_read(&k, KBC_PORT_DATA, &value), 1);
    CHECK_EQ(value, 9);
    CHECK_EQ(kbc_irq(&k, 1), 0);
    kbc_tick(&k, 100);
    CHECK_EQ(kbc_irq(&k, 1), 1);
}

static void test_firmware_keyboard_scan_set(void)
{
    static const uint8_t host[] = {0x1c, 0xf0, 0x1c, 0xe0, 0x48, 0xe0, 0xf0, 0x48, 0x41};
    static const uint8_t set2[] = {0x5a, 0xf0, 0x5a, 0xe0, 0x75, 0xe0, 0xf0, 0x75, 0x83};
    static const uint8_t set1[] = {0x1c, 0x9c, 0xe0, 0x48, 0xe0, 0xc8, 0x41};
    for (unsigned translated = 0; translated < 2; ++translated) {
        kbc_dev k;
        kbc_reset(&k);
        k.clock_hz = 1000000;
        if (translated) k.cmd_byte |= 0x40;
        const uint8_t *expected = translated ? set1 : set2;
        const unsigned count = translated ? sizeof set1 : sizeof set2;
        for (size_t i = 0; i < sizeof host; ++i) CHECK_EQ(kbc_inject(&k, host[i]), 1);
        CHECK_EQ(kbc_pending(&k), count);
        for (unsigned i = 0; i < count; ++i) {
            uint8_t value = 0;
            kbc_tick(&k, 100);
            CHECK_EQ(kbc_io_read(&k, KBC_PORT_DATA, &value), 1);
            CHECK_EQ(value, expected[i]);
        }
    }
}

static void test_script_grammar(void)
{
    /* These checks cover BEBOX_KEYS parsing. The machine drives event scheduling. */
    CHECK_EQ(plat_input_script_load(""), 0);
    CHECK_EQ(plat_input_script_load("3:1c"), 0);
    CHECK_EQ(plat_input_script_load("1:1e:0.5,2:9c"), 0);
    CHECK_EQ(plat_input_script_load(NULL), -1);
    CHECK_EQ(plat_input_script_load("3"), -1);
    CHECK_EQ(plat_input_script_load("abc:1c"), -1);
    plat_input_script_load("");
}

static void test_ctrl_alt_delete(void)
{
    static const uint8_t translated[] = {0x1d, 0x38, 0xe0, 0x53, 0xe0, 0xd3, 0xb8, 0x9d};
    static const uint8_t untranslated[] = {0x14, 0x11, 0xe0, 0x71, 0xe0, 0xf0, 0x71,
                                            0xf0, 0x11, 0xf0, 0x14};
    for (int mode = 0; mode < 2; ++mode) {
        kbc_dev k;
        kbc_reset(&k);
        if (mode) k.cmd_byte |= 0x40;
        const unsigned count = mode ? sizeof translated : sizeof untranslated;
        const uint8_t *bytes = mode ? translated : untranslated;
        CHECK_EQ(kbc_ctrl_alt_delete(&k), 1);
        CHECK_EQ(kbc_pending(&k), count);
        for (unsigned i = 0; i < count; ++i) {
            uint8_t value;
            CHECK_EQ(kbc_io_read(&k, KBC_PORT_DATA, &value), 1);
            CHECK_EQ(value, bytes[i]);
        }
        CHECK_EQ(kbc_pending(&k), 0);
    }
}

int main(void)
{
    test_ports();
    test_reset_baseline();
    test_inject_fifo();
    test_inject_overflow();
    test_ctrl_alt_delete();
    test_read_without_inject();
    test_firmware_buffer_timing();
    test_firmware_keyboard_scan_set();
    test_script_grammar();
#ifdef BEBOX_HAVE_SDL3
    test_sdl_key_bridge();
    test_sdl_mouse();
    test_sdl_toolbar_routing();
    test_sdl_mouse_capture();
    test_no_sink();
    test_sdl_quit();
#endif

    if (failures) {
        fprintf(stderr, "test_kbc: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_kbc: all checks passed\n");
    return 0;
}
