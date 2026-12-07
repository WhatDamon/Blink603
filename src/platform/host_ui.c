#include "host_ui.h"
#include "system_text.h"
#include "plat.h"
#include "disk/disk.h"
#include "platform/serial_backend.h"

#include <inttypes.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define BE_BLUE       UINT32_C(0xff528ff1)
#define BE_RED        UINT32_C(0xffcf4652)
#define UI_BLUE       UINT32_C(0xff8bb7ff)
#define UI_RED        UINT32_C(0xffff8b93)
#define UI_ERROR      UINT32_C(0xffffb2b8)

struct panel {
    uint32_t *pixels;
    unsigned stride, width, height, scale;
    host_text_area *text_area;
    const host_ime_view *ime;
};

static void rectangle(struct panel p, unsigned x, unsigned y,
                      unsigned width, unsigned height, uint32_t color)
{
    const unsigned right = (x + width < p.width ? x + width : p.width) * p.scale;
    const unsigned bottom = (y + height < p.height ? y + height : p.height) * p.scale;
    for (unsigned row = y * p.scale; row < bottom; ++row) {
        for (unsigned column = x * p.scale; column < right; ++column)
            p.pixels[(size_t)row * p.stride + column] = color;
    }
}

static void draw_be_accent(struct panel p)
{
    const unsigned split = p.width / 2;
    rectangle(p, 0, 0, split, 2, BE_BLUE);
    rectangle(p, split, 0, p.width - split, 2, BE_RED);
}

struct ui_glyph {
    uint16_t offset;
    uint8_t width, advance;
};
#include "host_font.inc"

static unsigned text_char(const char **input)
{
    const unsigned byte = (unsigned char)*(*input)++;
    if (byte >= 128) {
        while (((unsigned char)**input & 0xc0) == 0x80) ++*input;
    }
    return byte >= 32 && byte <= 126 ? byte - 32 : '?' - 32;
}

#ifdef BEBOX_HAVE_SYSTEM_TEXT
static int needs_system_text(const char *value, size_t length)
{
    for (size_t i = 0; i < length; ++i)
        if ((unsigned char)value[i] >= 128) return 1;
    return 0;
}
#endif

static unsigned text_width(const char *label)
{
#ifdef BEBOX_HAVE_SYSTEM_TEXT
    const size_t length = strlen(label);
    if (needs_system_text(label, length))
        return host_system_line(label, length, 0, 0, NULL, 0, 0, 0, 1);
#endif
    unsigned width = 0;
    while (*label) width += body_glyphs[text_char(&label)].advance;
    return width;
}

static uint32_t blend_ink(uint32_t background, uint32_t ink, unsigned opacity)
{
    if (opacity == 3) return ink;
    uint32_t rgb = 0xff000000u;
    for (unsigned shift = 0; shift < 24; shift += 8) {
        const unsigned a = (background >> shift) & 255, b = (ink >> shift) & 255;
        rgb |= ((a * (3 - opacity) + b * opacity + 1) / 3) << shift;
    }
    return rgb;
}

static const char *font_text(struct panel p, unsigned x, unsigned y, const char *label,
                             uint32_t ink, const struct ui_glyph *glyphs,
                             const uint8_t *coverage, unsigned rows)
{
    const unsigned pixel_y = y * p.scale;
    const unsigned pixel_width = p.width * p.scale, pixel_height = p.height * p.scale;
    while (*label && x < p.width) {
        const struct ui_glyph glyph = glyphs[text_char(&label)];
        const unsigned pixel_x = x * p.scale;
        for (unsigned row = 0; row < rows && pixel_y + row < pixel_height; ++row) {
            for (unsigned column = 0; column < glyph.width && pixel_x + column < pixel_width; ++column) {
                const unsigned pixel = row * glyph.width + column;
                const unsigned opacity = (coverage[glyph.offset + pixel / 4] >> (2 * (pixel % 4))) & 3;
                if (opacity) {
                    uint32_t *dst = p.pixels + (size_t)(pixel_y + row) * p.stride + pixel_x + column;
                    *dst = blend_ink(*dst, ink, opacity);
                }
            }
        }
        x += glyph.advance;
    }
    return label;
}

#ifdef BEBOX_HAVE_SYSTEM_TEXT
static void draw_system_line(struct panel p, unsigned x, unsigned y, const char *label,
                             size_t length, int title, uint32_t ink)
{
    if (x >= p.width || y >= p.height) return;
    unsigned height = title ? 24 : 16;
    if (height > p.height - y) height = p.height - y;
    host_system_line(label, length, title, ink,
        p.pixels + (size_t)y * p.scale * p.stride + x * p.scale,
        p.stride, p.width - x, height, p.scale);
}
#endif

static const char *text(struct panel p, unsigned x, unsigned y, const char *label, uint32_t ink)
{
#ifdef BEBOX_HAVE_SYSTEM_TEXT
    const size_t length = strlen(label);
    if (needs_system_text(label, length)) {
        draw_system_line(p, x, y, label, length, 0, ink);
        return label + length;
    }
#endif
    return p.scale == 2
        ? font_text(p, x, y, label, ink, body_2x_glyphs, body_2x_coverage, 32)
        : font_text(p, x, y, label, ink, body_glyphs, body_coverage, 16);
}

static void heading(struct panel p, unsigned x, unsigned y, const char *label, uint32_t ink)
{
#ifdef BEBOX_HAVE_SYSTEM_TEXT
    const size_t length = strlen(label);
    if (needs_system_text(label, length)) {
        draw_system_line(p, x, y, label, length, 1, ink);
        return;
    }
#endif
    if (p.scale == 2) font_text(p, x, y, label, ink, title_2x_glyphs, title_2x_coverage, 48);
    else font_text(p, x, y, label, ink, title_glyphs, title_coverage, 24);
}

enum toolbar_icon {
    ICON_PAUSE, ICON_PLAY, ICON_SETTINGS, ICON_CD, ICON_RESET, ICON_POWER,
    ICON_CAMERA, ICON_FULLSCREEN, ICON_WINDOW
};

#include "host_icons.inc"

static void draw_toolbar_icon(struct panel p, unsigned x, unsigned y,
                              enum toolbar_icon icon, uint32_t ink)
{
    if (x + TOOLBAR_ICON_SIZE > p.width || y + TOOLBAR_ICON_SIZE > p.height) return;
    const uint64_t *mask = toolbar_icons[icon];
    const unsigned step = TOOLBAR_ICON_NATIVE_SIZE / (TOOLBAR_ICON_SIZE * p.scale);
    const unsigned size = TOOLBAR_ICON_SIZE * p.scale;
    for (unsigned row = 0; row < size; ++row) {
        uint32_t *pixels = p.pixels + ((size_t)y * p.scale + row) * p.stride + x * p.scale;
        for (unsigned col = 0; col < size; ++col) {
            const unsigned offset = 2 * col * step;
            unsigned coverage = (mask[row * step] >> offset) & 3;
            if (step == 2) {
                const uint64_t next = mask[row * step + 1] >> offset;
                coverage += ((mask[row * step] >> (offset + 2)) & 3) + (next & 3) + ((next >> 2) & 3);
                coverage = (coverage + 2) / 4;
            }
            if (coverage) pixels[col] = blend_ink(pixels[col], ink, coverage);
        }
    }
}

enum {
    DESKTOP_MARGIN = 24, DESKTOP_GAP = 8, DESKTOP_CONTROL = 32,
    DESKTOP_DENSE_ROW = 28, DESKTOP_TEXT_HEIGHT = 16,
    CHROME_BUTTON_SIZE = 28
};
struct chrome_button {
    host_ui_action action;
    int x;
    enum toolbar_icon icon;
};

static const struct chrome_button chrome_buttons[] = {
    {HOST_UI_POWER,       4, ICON_POWER},
    {HOST_UI_PAUSE,      34, ICON_PAUSE},
    {HOST_UI_RESET,      64, ICON_RESET},
    {HOST_UI_CD,        106, ICON_CD},
    {HOST_UI_SCREENSHOT,136, ICON_CAMERA},
    {HOST_UI_MENU,      HOST_UI_MENU_X, ICON_SETTINGS},
    {HOST_UI_FULLSCREEN,-32, ICON_FULLSCREEN},
};

static const host_ui_action menu_actions[][HOST_UI_MENU_MAX_ROWS] = {
    [HOST_MENU_ROOT] = {HOST_UI_SETTINGS, HOST_UI_HARDWARE, HOST_UI_SUSPEND,
                        HOST_UI_MACHINE_MENU, HOST_UI_DISPLAY_MENU, HOST_UI_TOOLS_MENU},
    [HOST_MENU_MACHINE] = {HOST_UI_MENU_BACK, HOST_UI_SPEED, HOST_UI_MUTE, HOST_UI_CTRL_ALT_DELETE,
                           HOST_UI_GUEST_SHUTDOWN},
    [HOST_MENU_DISPLAY] = {HOST_UI_MENU_BACK, HOST_UI_SCALE_FIT, HOST_UI_SCALE_INTEGER,
                           HOST_UI_SCALE_ORIGINAL, HOST_UI_COPY_SCREENSHOT},
    [HOST_MENU_TOOLS] = {HOST_UI_MENU_BACK, HOST_UI_INSTALL_GUEST_TOOLS,
                         HOST_UI_GUEST_CLIPBOARD, HOST_UI_SEND_GUEST_TEXT, HOST_UI_GUEST_DAEMON_STATUS}
};

static int chrome_x(const struct chrome_button *button, unsigned width)
{
    return button->x < 0 ? (int)width + button->x : button->x;
}

static int activity_hit(unsigned width, int x);

host_ui_action host_ui_hit(unsigned width, int x, int y)
{
    if (width < HOST_UI_MIN_WIDTH) return HOST_UI_NONE;
    if (y > HOST_UI_TOP && y < HOST_UI_ROWS) {
        const int activity = activity_hit(width, x);
        if (activity == HOST_ACTIVITY_CD) return HOST_UI_CD;
        if (activity == HOST_ACTIVITY_FLOPPY) return HOST_UI_FLOPPY;
        return HOST_UI_NONE;
    }
    if (y < 1 || y >= 1 + CHROME_BUTTON_SIZE) return HOST_UI_NONE;
    for (size_t i = 0; i < sizeof chrome_buttons / sizeof *chrome_buttons; ++i) {
        const struct chrome_button *button = &chrome_buttons[i];
        const int left = chrome_x(button, width);
        if (x >= left && x < left + CHROME_BUTTON_SIZE) return button->action;
    }
    return HOST_UI_NONE;
}

int host_ui_action_enabled(host_ui_action action, const host_ui_status *s)
{
    if (action == HOST_UI_NONE) return 0;
    if (action == HOST_UI_GUEST_SHUTDOWN) return s->guest_shutdown_available && !s->paused && !s->powered_off;
    if (action == HOST_UI_TOOLS_MENU) return !s->hobbit && !s->powered_off && s->settings_enabled;
    if (action == HOST_UI_MACHINE_MENU) return !s->powered_off && s->settings_enabled;
    if (action == HOST_UI_DISPLAY_MENU || action == HOST_UI_MENU_BACK) return !s->powered_off;
    if (action == HOST_UI_COPY_SCREENSHOT) return !s->powered_off && s->display != NULL;
    if (action >= HOST_UI_SCALE_FIT && action <= HOST_UI_SCALE_ORIGINAL)
        return !s->powered_off;
    if (s->hobbit) {
        return action == HOST_UI_POWER || action == HOST_UI_PAUSE ||
               action == HOST_UI_RESET || action == HOST_UI_FLOPPY ||
               action == HOST_UI_SCREENSHOT || action == HOST_UI_FULLSCREEN ||
               (action == HOST_UI_MENU && !s->powered_off) ||
               (s->settings_enabled && (action == HOST_UI_SETTINGS ||
                 action == HOST_UI_HARDWARE || action == HOST_UI_SPEED));
    }
    if (action == HOST_UI_GUEST_CLIPBOARD)
        return s->guest_clipboard_available && !s->powered_off;
    if (action == HOST_UI_SEND_GUEST_TEXT)
        return s->guest_clipboard_online && !s->guest_clipboard_busy && !s->powered_off && !s->paused;
    if (s->powered_off) return action == HOST_UI_POWER || action == HOST_UI_FULLSCREEN;
    if (action == HOST_UI_PAUSE || action == HOST_UI_SUSPEND || action == HOST_UI_FULLSCREEN) return 1;
    if (action == HOST_UI_MUTE) return s->audio_enabled;
    if (action == HOST_UI_CD) return s->cd_enabled;
    if (action == HOST_UI_FLOPPY) return s->settings_enabled;
    if (action == HOST_UI_MENU) return 1;
    return s->settings_enabled;
}

static const char *chrome_label(host_ui_action action, const host_ui_status *s)
{
    switch (action) {
    case HOST_UI_GUEST_SHUTDOWN:
        return s->guest_shutdown_tracking ? "Stop Tracking Shutdown..." : "Shut Down BeOS...";
    case HOST_UI_POWER: return s->powered_off ? "Start Blink603" : "Power off";
    case HOST_UI_PAUSE: return s->paused ? "Resume" : "Pause";
    case HOST_UI_RESET: return "Restart";
    case HOST_UI_CD: return "Change disc...";
    case HOST_UI_FLOPPY: return "Change floppy...";
    case HOST_UI_SCREENSHOT: return "Take screenshot";
    case HOST_UI_COPY_SCREENSHOT: return "Copy Screenshot";
    case HOST_UI_FULLSCREEN: return s->fullscreen ? "Exit full screen" : "Full screen";
    case HOST_UI_MENU: return "Machine menu";
    case HOST_UI_SETTINGS: return "Runtime settings...";
    case HOST_UI_HARDWARE: return "Instance settings...";
    case HOST_UI_SPEED: return "Unlimited speed";
    case HOST_UI_MUTE: return "Mute";
    case HOST_UI_SUSPEND: return "Suspend";
    case HOST_UI_CTRL_ALT_DELETE: return "Send Ctrl+Alt+Delete";
    case HOST_UI_SCALE_FIT: return "Fit to Window";
    case HOST_UI_SCALE_INTEGER: return "Integer Scale";
    case HOST_UI_SCALE_ORIGINAL: return "Original Pixels (1x)";
    case HOST_UI_INSTALL_GUEST_TOOLS: return "Install Guest Tools...";
    case HOST_UI_MACHINE_MENU: return "Machine";
    case HOST_UI_DISPLAY_MENU: return "Display";
    case HOST_UI_TOOLS_MENU: return "Guest Tools";
    case HOST_UI_MENU_BACK: return "Back";
    case HOST_UI_GUEST_CLIPBOARD: return "Clipboard Sync";
    case HOST_UI_GUEST_DAEMON_STATUS: return "Guest Daemon Status...";
    case HOST_UI_SEND_GUEST_TEXT:
        if (!s->guest_clipboard_available) return "Clipboard Unavailable";
        if (!s->guest_clipboard_online) return "Clipboard Offline";
        return s->guest_clipboard_busy ? "Sending Text..." : "Send Text to BeOS...";
    default: return "";
    }
}

static void chrome_button_draw(struct panel p, const struct chrome_button *button,
                               const host_ui_status *s)
{
    const int enabled = host_ui_action_enabled(button->action, s);
    if (s->powered_off && !enabled) return;
    const unsigned x = (unsigned)chrome_x(button, p.width);
    const int play = (button->action == HOST_UI_POWER && s->powered_off) ||
                     (button->action == HOST_UI_PAUSE && s->paused);
    const int active = play || (button->action == HOST_UI_FULLSCREEN && s->fullscreen);
    const int stop = enabled && button->action == HOST_UI_POWER && !s->powered_off;
    enum toolbar_icon icon = button->icon;
    if (play) icon = ICON_PLAY;
    if (button->action == HOST_UI_FULLSCREEN && s->fullscreen) icon = ICON_WINDOW;
    if ((enabled && button->action == s->hover) || active)
        rectangle(p, x, 2, CHROME_BUTTON_SIZE, CHROME_BUTTON_SIZE - 3, active ? 0xff243b61u : 0xff3d5068u);
    const uint32_t ink = !enabled ? 0xff8291a5u : stop ? UI_RED : active ? UI_BLUE : 0xffe8f0f9u;
    draw_toolbar_icon(p, x + (CHROME_BUTTON_SIZE - TOOLBAR_ICON_SIZE) / 2,
                      1 + (CHROME_BUTTON_SIZE - TOOLBAR_ICON_SIZE) / 2, icon, ink);
}

unsigned host_ui_menu_count(host_ui_menu menu)
{
    unsigned count = 0;
    while (count < HOST_UI_MENU_MAX_ROWS && menu_actions[menu][count] != HOST_UI_NONE) ++count;
    return count;
}

host_ui_action host_ui_menu_action(host_ui_menu menu, unsigned row)
{
    return row < HOST_UI_MENU_MAX_ROWS ? menu_actions[menu][row] : HOST_UI_NONE;
}

host_ui_action host_ui_menu_hit(host_ui_menu menu, int x, int y)
{
    const int row_y = y - HOST_UI_MENU_Y - HOST_UI_MENU_PAD;
    if (x < HOST_UI_MENU_X || x >= HOST_UI_MENU_X + HOST_UI_MENU_WIDTH || row_y < 0)
        return HOST_UI_NONE;
    return host_ui_menu_action(menu, (unsigned)row_y / HOST_UI_MENU_ROW);
}

void host_ui_draw_menu(host_ui_canvas canvas, host_ui_menu menu, const host_ui_status *status,
                       host_ui_action selected)
{
    const unsigned count = host_ui_menu_count(menu);
    const unsigned height = 2 * HOST_UI_MENU_PAD + HOST_UI_MENU_ROW * count;
    const struct panel p = {canvas.pixels, canvas.stride, HOST_UI_MENU_WIDTH, height,
                            canvas.scale, canvas.text_area, canvas.ime};
    rectangle(p, 0, 0, p.width, p.height, 0xff657b91u);
    rectangle(p, 1, 1, p.width - 2, p.height - 2, 0xff212b39u);
    for (unsigned row = 0; row < count; ++row) {
        const host_ui_action action = host_ui_menu_action(menu, row);
        const unsigned y = HOST_UI_MENU_PAD + row * HOST_UI_MENU_ROW;
        const int enabled = host_ui_action_enabled(action, status);
        const uint32_t ink = enabled ? 0xffe8f0f9u : 0xff8291a5u;
        if (selected == action && enabled)
            rectangle(p, 2, y, p.width - 4, HOST_UI_MENU_ROW, 0xff31568au);
        if ((action == HOST_UI_SPEED && status->fast) || (action == HOST_UI_MUTE && status->muted) ||
            (action == HOST_UI_GUEST_CLIPBOARD && status->guest_clipboard_sync) ||
            (action >= HOST_UI_SCALE_FIT && action <= HOST_UI_SCALE_ORIGINAL &&
             action - HOST_UI_SCALE_FIT == (unsigned)status->sizing))
            text(p, 8, y + 3, "+", UI_BLUE);
        if (action == HOST_UI_MENU_BACK) text(p, 8, y + 3, "<", ink);
        if (action == HOST_UI_MACHINE_MENU || action == HOST_UI_DISPLAY_MENU || action == HOST_UI_TOOLS_MENU)
            text(p, p.width - 17, y + 3, ">", ink);
        text(p, 24, y + 3, chrome_label(action, status), ink);
    }
}

static const char *const activity_labels[HOST_ACTIVITY_COUNT] = {"FDD", "IDE", "SCSI", "CD", "Net", "Snd"};

static unsigned activity_left(unsigned width)
{
    unsigned total = 8;
    for (unsigned i = 0; i < HOST_ACTIVITY_COUNT; ++i)
        total += text_width(activity_labels[i]) + (i ? 12 : 6);
    return width - total;
}

static unsigned activity_width(unsigned indicator)
{
    return text_width(activity_labels[indicator]) + 12;
}

static int activity_hit(unsigned width, int x)
{
    int left = (int)activity_left(width) - 3;
    for (unsigned i = 0; i < HOST_ACTIVITY_COUNT; ++i) {
        const int right = left + (int)activity_width(i);
        if (x >= left && x < right) return (int)i;
        left = right;
    }
    return -1;
}

static void draw_activity(struct panel p, unsigned x, const host_ui_status *status)
{
    for (unsigned i = 0; i < HOST_ACTIVITY_COUNT; ++i) {
        const host_ui_activity state = status->activity[i];
        if ((i == HOST_ACTIVITY_CD && status->cd_enabled && status->hover == HOST_UI_CD) ||
            (i == HOST_ACTIVITY_FLOPPY && status->settings_enabled && status->hover == HOST_UI_FLOPPY))
            rectangle(p, x - 3, 2, activity_width(i), HOST_UI_BOTTOM - 4, 0xff3d5068u);
        if (state != HOST_ACTIVITY_ABSENT) {
            const uint32_t ink = state == HOST_ACTIVITY_READ ? UI_BLUE :
                                 state == HOST_ACTIVITY_WRITE ? UI_RED : 0xff657b91u;
            rectangle(p, x, 11, 4, 4, ink);
        }
        text(p, x + 6, 4, activity_labels[i], state == HOST_ACTIVITY_ABSENT ? 0xff8291a5u : 0xffa8b9cbu);
        x += activity_width(i);
    }
}

static void draw_cpu_leds(struct panel p, unsigned left, uint8_t latch)
{
    text(p, left, 4, "CPU", 0xff8291a5u);
    for (unsigned cpu = 0; cpu < 2; ++cpu) {
        const unsigned level = (latch >> (cpu == 0 ? 4 : 0)) & 15;
        for (unsigned segment = 0; segment < 15; ++segment)
            rectangle(p, left + 28 + 2 * segment, 8 + 6 * cpu, 1, 2,
                      segment < level ? 0xff86a196u : 0xff344451u);
    }
}

void host_ui_draw_chrome(host_ui_canvas upper, host_ui_canvas lower, unsigned width,
                         const host_ui_status *status)
{
    if (width < HOST_UI_MIN_WIDTH) return;
    const struct panel top = {upper.pixels, upper.stride, width, HOST_UI_TOP, upper.scale, NULL, NULL};
    const struct panel bottom = {lower.pixels, lower.stride, width, HOST_UI_BOTTOM, lower.scale, NULL, NULL};
    rectangle(top, 0, 0, width, HOST_UI_TOP, 0xff212b39u);
    draw_be_accent(top);
    rectangle(top, 0, HOST_UI_TOP - 1, width, 1, 0xff3d5068u);
    rectangle(top, 98, 7, 1, 16, 0xff3d5068u);
    rectangle(bottom, 0, 0, width, HOST_UI_BOTTOM, 0xff181f29u);
    rectangle(bottom, 0, 0, width, 1, 0xff3d5068u);
    for (size_t i = 0; i < sizeof chrome_buttons / sizeof *chrome_buttons; ++i)
        chrome_button_draw(top, &chrome_buttons[i], status);

    const unsigned indicators = activity_left(width);
    if (status->display && !status->powered_off) {
        char info[64];
        snprintf(info, sizeof info, "%s  %u x %u", status->display, status->width, status->height);
        text(top, width - 40 - text_width(info), 7, info, 0xffa8b9cbu);
    }
    const unsigned cpu_left = indicators - 68;
    if (!status->powered_off) {
        draw_activity(bottom, indicators, status);
        if (!status->hobbit) draw_cpu_leds(bottom, cpu_left, status->panel_leds);
    }
    const char *hint = "Click display to capture mouse";
    if (status->powered_off) hint = "Powered off";
    else if (!status->display) hint = "Starting";
    else if (status->paused) hint = "Paused";
    else if (status->fast) hint = "Unlimited speed";
    if (status->mouse_captured) {
#if defined(__APPLE__)
        hint = "Release: Control + F12";
#else
        hint = "Release: Right Ctrl + F12";
#endif
    } else if (status->notice) {
        hint = status->notice;
    } else if (status->hover != HOST_UI_NONE) {
        hint = chrome_label(status->hover, status);
    }
    struct panel message = bottom;
    message.width = cpu_left - 8;
    if (status->scale_label && text_width(status->scale_label) + 94 < message.width) {
        const unsigned x = message.width - text_width(status->scale_label);
        text(message, x, 4, status->scale_label, 0xffa8b9cbu);
        message.width = x - 12;
    }
    text(message, 8, 4, hint, status->paused ? 0xfff4b979u : 0xffa8b9cbu);
}

void host_ui_draw_idle_view(host_ui_canvas canvas, unsigned width, unsigned height, int powered_off)
{
    const struct panel guest = {canvas.pixels, canvas.stride, width, height, canvas.scale, canvas.text_area, canvas.ime};
    rectangle(guest, 0, 0, width, height, 0xff000000u | HOST_UI_IDLE_RGB);
    if (height > 116 && width > 196) {
        const unsigned left = width / 2 - 98;
        const unsigned middle = height / 2;
        heading(guest, left, middle - 22, powered_off ? "Machine powered off" : "Starting Blink603", 0xffe8f0f9u);
        text(guest, left, middle + 10, powered_off ?
             "Click the power button to start." : "Waiting for the guest display...", 0xffa8b9cbu);
    }
}

void host_ui_draw(host_ui_canvas canvas, unsigned width, unsigned guest_height, const host_ui_status *status)
{
    if (width < HOST_UI_MIN_WIDTH) return;
    host_ui_canvas lower = canvas;
    lower.pixels += (size_t)(HOST_UI_TOP + guest_height) * canvas.scale * canvas.stride;
    host_ui_draw_chrome(canvas, lower, width, status);
    if (status->powered_off || !status->display) {
        canvas.pixels += (size_t)HOST_UI_TOP * canvas.scale * canvas.stride;
        host_ui_draw_idle_view(canvas, width, guest_height, status->powered_off);
    }
}

enum {
    SETUP_LEFT = DESKTOP_MARGIN, SETUP_PATH_Y = 36, SETUP_TOP = 82, SETUP_STEP = DESKTOP_CONTROL,
    SETUP_VALUE_X = 356, SETUP_VALUE_WIDTH = 254, SETUP_ARROW_WIDTH = 32,
    SETUP_CANCEL_X = 362, SETUP_START_X = 464,
    SETUP_HEIGHT = 392, SETUP_FIRMWARE_Y = 278, SETUP_ERROR_Y = 318,
    SETUP_ACTION_Y = 348, RECOVERY_ACTION_Y = 120,
    DIALOG_PATH_HEIGHT = DESKTOP_CONTROL, DIALOG_PATH_PAD = 12, DIALOG_BUTTON_HEIGHT = DESKTOP_CONTROL,
    DIALOG_BROWSE_WIDTH = 96, DIALOG_BROWSE_GAP = DESKTOP_GAP
};

static const uint32_t dialog_bg = 0xff181f29u;
static const uint32_t dialog_surface = 0xff212b39u;
static const uint32_t dialog_control = 0xff2d3c50u;
static const uint32_t dialog_border = 0xff3d5068u;
static const uint32_t dialog_ink = 0xffe8f0f9u;
static const uint32_t dialog_muted = 0xffa8b9cbu;
static const uint32_t dialog_accent = UI_BLUE;
static const uint32_t dialog_selected = 0xff243b61u;
static const uint32_t dialog_error = UI_ERROR;

static int dialog_hit(int x, int y, int left, int top, int width, int height)
{
    return x >= left && x < left + width && y >= top && y < top + height;
}

static void dialog_line(struct panel p, unsigned x, unsigned y, const char *value, uint32_t color)
{
    p.width -= SETUP_LEFT;
    text(p, x, y, value, color);
}

static void dialog_box(struct panel p, unsigned x, unsigned y, unsigned w, unsigned h,
                       uint32_t border, uint32_t fill)
{
    rectangle(p, x, y, w, h, border);
    rectangle(p, x + 1, y + 1, w - 2, h - 2, fill);
}

static void dialog_button(struct panel p, unsigned x, unsigned y, unsigned width, const char *label,
                          int primary, int focused, int enabled)
{
    const uint32_t fill = !enabled ? dialog_surface : primary ? dialog_accent :
                          focused ? dialog_selected : dialog_control;
    const uint32_t border = focused && !primary ? dialog_accent : primary ? dialog_accent : dialog_border;
    dialog_box(p, x, y, width, DIALOG_BUTTON_HEIGHT, border, fill);
    if (focused && primary)
        dialog_box(p, x + 2, y + 2, width - 4, DIALOG_BUTTON_HEIGHT - 4, dialog_bg, fill);
    const unsigned width_text = text_width(label);
    if (width_text <= width - 8)
        text(p, x + (width - width_text) / 2, y + 8, label,
             primary ? dialog_bg : enabled ? dialog_ink : dialog_muted);
}

static void dialog_footer(struct panel p, unsigned y)
{
    rectangle(p, 0, y - 10, p.width, p.height - (y - 10), dialog_surface);
    rectangle(p, 0, y - 10, p.width, 1, dialog_border);
}

enum { ABOUT_CLOSE_X = HOST_ABOUT_WIDTH - 24 - 92, ABOUT_CLOSE_Y = HOST_ABOUT_HEIGHT - 44 };

int host_about_close_hit(int x, int y)
{
    return dialog_hit(x, y, ABOUT_CLOSE_X, ABOUT_CLOSE_Y, 92, DIALOG_BUTTON_HEIGHT);
}

void host_about_draw(host_ui_canvas canvas, const char *build, const char *host, const char *sdl)
{
    const struct panel p = {canvas.pixels, canvas.stride, HOST_ABOUT_WIDTH, HOST_ABOUT_HEIGHT, canvas.scale, canvas.text_area, canvas.ime};
    rectangle(p, 0, 0, p.width, p.height, dialog_bg);
    draw_be_accent(p);
    const unsigned title_x = HOST_ABOUT_ICON_X + HOST_ABOUT_ICON_SIZE + 18;
    heading(p, title_x, 22, "Blink603", dialog_ink);
    text(p, title_x, 50, build, dialog_accent);
    text(p, title_x, 72, "BeBox emulator for PowerPC and Hobbit", dialog_muted);
    rectangle(p, 24, 103, p.width - 48, 1, dialog_border);
    text(p, 24, 113, "Host", dialog_muted);
    text(p, 110, 113, host, dialog_ink);
    text(p, 24, 135, "SDL", dialog_muted);
    text(p, 110, 135, sdl, dialog_ink);
    text(p, 24, 157, "License", dialog_muted);
    text(p, 110, 157, "MIT", dialog_ink);
    text(p, 24, 181, "An independent project unaffiliated with Be, Inc.", dialog_muted);
    dialog_footer(p, ABOUT_CLOSE_Y);
    dialog_button(p, ABOUT_CLOSE_X, ABOUT_CLOSE_Y, 92, "Close", 1, 1, 1);
}

static size_t dialog_next_char(const char *value, size_t offset)
{
    ++offset;
    while (((unsigned char)value[offset] & 0xc0) == 0x80) ++offset;
    return offset;
}

static size_t dialog_prev_char(const char *value, size_t offset)
{
    do { --offset; } while (offset && ((unsigned char)value[offset] & 0xc0) == 0x80);
    return offset;
}

host_ime_view host_ime_editing(const char *value, int start, int length)
{
    size_t caret = 0;
    if (start < 0) caret = strlen(value);
    else for (int i = 0; i < start && value[caret]; ++i)
        caret = dialog_next_char(value, caret);
    size_t end = caret;
    for (int i = 0; i < length && value[end]; ++i)
        end = dialog_next_char(value, end);
    return (host_ime_view){value, caret, end - caret};
}

void host_path_range(host_path_edit edit, size_t length, size_t *from, size_t *to)
{
    if (edit.caret > length) edit.caret = length;
    if (edit.anchor > length) edit.anchor = length;
    *from = edit.caret < edit.anchor ? edit.caret : edit.anchor;
    *to = edit.caret > edit.anchor ? edit.caret : edit.anchor;
}

static int valid_field_text(const char *value)
{
    const unsigned char *p = (const unsigned char *)value;
    while (*p) {
        unsigned scalar = *p++;
        if (scalar >= 0x80) {
            unsigned remaining, minimum;
            if (scalar >= 0xc2 && scalar <= 0xdf) {
                scalar &= 0x1f;
                remaining = 1;
                minimum = 0x80;
            } else if (scalar >= 0xe0 && scalar <= 0xef) {
                scalar &= 0x0f;
                remaining = 2;
                minimum = 0x800;
            } else if (scalar >= 0xf0 && scalar <= 0xf4) {
                scalar &= 0x07;
                remaining = 3;
                minimum = 0x10000;
            } else return 0;
            while (remaining--) {
                if ((*p & 0xc0) != 0x80) return 0;
                scalar = (scalar << 6) | (*p++ & 0x3f);
            }
            if (scalar < minimum || scalar > 0x10ffff ||
                (scalar >= 0xd800 && scalar <= 0xdfff)) return 0;
        }
        if (scalar < 0x20 || (scalar >= 0x7f && scalar <= 0x9f) ||
            scalar == 0x2028 || scalar == 0x2029) return 0;
    }
    return 1;
}

int host_path_replace(char *value, size_t capacity, host_path_edit *edit, const char *input, int replace)
{
    const size_t used = strlen(value);
    size_t from = 0, to = used;
    if (!replace) host_path_range(*edit, used, &from, &to);
    const size_t kept = used - (to - from), length = strlen(input);
    if (kept >= capacity || length >= capacity - kept || !valid_field_text(input)) return 0;
    memmove(value + from + length, value + to, used - to + 1);
    memcpy(value + from, input, length);
    edit->caret = edit->anchor = from + length;
    edit->keep_view = 0;
    return 1;
}

static unsigned path_span_width(const char *value, size_t start, size_t end)
{
    const char *cursor = value + start;
    const char *limit = value + end;
#ifdef BEBOX_HAVE_SYSTEM_TEXT
    if (needs_system_text(value, strlen(value)))
        return host_system_line(cursor, end - start, 0, 0, NULL, 0, 0, 0, 1);
#endif
    unsigned width = 0;
    while (cursor < limit)
        width += body_glyphs[text_char(&cursor)].advance;
    return width;
}

size_t host_path_character(const char *value, size_t offset, int direction)
{
    if (direction < 0 ? !offset : !value[offset]) return offset;
#ifdef BEBOX_HAVE_SYSTEM_TEXT
    if (needs_system_text(value, strlen(value))) {
        const size_t next = host_system_grapheme(value, offset, direction);
        if (next != offset) return next;
    }
#endif
    return direction < 0 ? dialog_prev_char(value, offset) : dialog_next_char(value, offset);
}

void host_path_move(const char *value, host_path_edit *edit, int direction, int to_edge, int extend)
{
    const size_t length = strlen(value);
    size_t from, to;
    host_path_range(*edit, length, &from, &to);
    if (to_edge) edit->caret = direction < 0 ? 0 : length;
    else if (!extend && from != to) edit->caret = direction < 0 ? from : to;
    else edit->caret = host_path_character(value, edit->caret < length ? edit->caret : length, direction);
    if (!extend) edit->anchor = edit->caret;
    edit->keep_view = 0;
}

static size_t path_view_start(const char *path, size_t caret, unsigned room)
{
    size_t start = caret;
    while (start) {
        const size_t previous = host_path_character(path, start, -1);
        if (path_span_width(path, previous, caret) >= room) break;
        start = previous;
    }
    return start;
}

/* The renderer and pointer use the same visible range. */
static size_t field_view_start(const char *value, host_path_edit edit, unsigned room)
{
    if (edit.keep_view) {
        const size_t start = edit.view_start < edit.caret ? edit.view_start : edit.caret;
        if (path_span_width(value, start, edit.caret) < room) return start;
    }
    return path_view_start(value, edit.caret, room);
}

int host_path_pointer(const char *value, host_path_edit *edit, host_text_span span,
                      int x, int extend, int scroll)
{
    const size_t length = strlen(value);
    if (edit->caret > length) edit->caret = length;
    const size_t start = field_view_start(value, *edit, span.width);
    const int target = x - (int)span.x;
    size_t offset = start;
    unsigned before = 0;
    while (target > 0 && value[offset]) {
        const size_t next = host_path_character(value, offset, 1);
        const unsigned after = path_span_width(value, start, next);
        if (after >= span.width || (unsigned)target < (before + after) / 2) break;
        before = after;
        offset = next;
    }
    if (scroll && target < 0) offset = host_path_character(value, offset, -1);
    if (scroll && target >= (int)span.width) offset = host_path_character(value, offset, 1);
    const int changed = offset != edit->caret || (!extend && offset != edit->anchor);
    edit->view_start = start;
    edit->keep_view = 1;
    edit->caret = offset;
    edit->view_start = field_view_start(value, *edit, span.width);
    if (!extend) edit->anchor = offset;
    return changed;
}

static host_text_span dialog_text_span(unsigned left, unsigned right)
{
    return (host_text_span){left + DIALOG_PATH_PAD, right - left - 2 * DIALOG_PATH_PAD};
}

host_text_span host_path_span(unsigned width)
{
    return dialog_text_span(SETUP_LEFT, width - SETUP_LEFT - DIALOG_BROWSE_WIDTH - DIALOG_BROWSE_GAP);
}

/* Draw the editing overlay without changing the committed field value. */
static void draw_field_value(struct panel p, unsigned x, unsigned y, unsigned room,
                             const char *value, host_path_edit edit, int focused)
{
    if (!room || x >= p.width) return;
    if (room > p.width - x) room = p.width - x;
    const size_t length = strlen(value);
    if (edit.caret > length) edit.caret = length;
    size_t low, high;
    host_path_range(edit, length, &low, &high);
    const host_ime_view *ime = focused ? p.ime : NULL;
    char *overlay = NULL;
    size_t marked_start = 0, marked_end = 0;
    size_t selected_start = low, selected_end = high;
    int composing = 0;
    if (ime && ime->text && *ime->text) {
        const size_t marked = strlen(ime->text);
        overlay = malloc(length - (high - low) + marked + 1);
        if (overlay) {
            memcpy(overlay, value, low);
            memcpy(overlay + low, ime->text, marked);
            memcpy(overlay + low + marked, value + high, length - high + 1);
            value = overlay;
            marked_start = low;
            marked_end = low + marked;
            edit.caret = low + ime->caret;
            edit.keep_view = 0;
            selected_start = edit.caret;
            selected_end = edit.caret + ime->selection;
            composing = 1;
        }
    }

    if (!focused) {
        edit.caret = length;
        edit.keep_view = 0;
    }
    const size_t start = field_view_start(value, edit, room);
    const unsigned offset = path_span_width(value, start, focused ? edit.caret : length);
    p.width = x + room;
    if (focused && p.text_area)
        *p.text_area = (host_text_area){.x = x, .y = y, .w = room, .h = DESKTOP_TEXT_HEIGHT,
            .caret = offset < room ? offset : room - 1,
            .has_text = length != 0, .has_selection = low != high, .composing = composing};
    if (focused && selected_end > start && selected_end > selected_start) {
        const unsigned first = path_span_width(value, start, selected_start > start ? selected_start : start);
        const unsigned last = path_span_width(value, start, selected_end);
        if (first < room) rectangle(p, x + first, y, (last > first ? last - first : 0), DESKTOP_TEXT_HEIGHT, dialog_selected);
    }
#ifdef BEBOX_HAVE_SYSTEM_TEXT
    if (needs_system_text(value, strlen(value)))
        draw_system_line(p, x, y, value + start, strlen(value + start), 0, dialog_ink);
    else
#endif
        text(p, x, y, value + start, dialog_ink);
    if (composing && marked_end > start) {
        const unsigned first = path_span_width(value, start, marked_start > start ? marked_start : start);
        const unsigned last = path_span_width(value, start, marked_end);
        if (first < room) rectangle(p, x + first, y + DESKTOP_TEXT_HEIGHT - 1, (last > first ? last - first : 0), 1, dialog_accent);
    }
    if (focused && (composing || selected_start == selected_end) && offset < room)
        rectangle(p, x + offset, y + 1, 1, DESKTOP_TEXT_HEIGHT - 2, dialog_accent);
    free(overlay);
}

static void dialog_text_field(struct panel p, unsigned left, unsigned y, unsigned right, const char *path,
                              const char *placeholder, host_path_edit edit, int focused)
{
    const host_text_span span = dialog_text_span(left, right);
    const unsigned x = span.x, room = span.width;
    dialog_box(p, left, y, right - left, DIALOG_PATH_HEIGHT,
               focused ? dialog_accent : dialog_border, dialog_bg);
    const unsigned text_y = y + (DIALOG_PATH_HEIGHT - DESKTOP_TEXT_HEIGHT) / 2;
    if (!*path && (!focused || !p.ime || !p.ime->text || !*p.ime->text))
        text(p, x + (focused ? 4 : 0), text_y, placeholder, dialog_muted);
    if (*path || focused) draw_field_value(p, x, text_y, room, path, edit, focused);
}

static void dialog_path(struct panel p, unsigned y, const char *path, const char *placeholder,
                        host_path_edit edit, int focused, int browse_focused)
{
    const unsigned browse_x = p.width - SETUP_LEFT - DIALOG_BROWSE_WIDTH;
    dialog_text_field(p, SETUP_LEFT, y, browse_x - DIALOG_BROWSE_GAP, path, placeholder, edit, focused);
    dialog_button(p, browse_x, y, DIALOG_BROWSE_WIDTH, "Browse...", 0, browse_focused, 1);
}

static int dialog_path_hit(int x, int y, int width, int top, int path, int browse)
{
    const int browse_x = width - SETUP_LEFT - DIALOG_BROWSE_WIDTH;
    if (dialog_hit(x, y, SETUP_LEFT, top, browse_x - DIALOG_BROWSE_GAP - SETUP_LEFT, DIALOG_PATH_HEIGHT))
        return path;
    if (dialog_hit(x, y, browse_x, top, DIALOG_BROWSE_WIDTH, DIALOG_BUTTON_HEIGHT))
        return browse;
    return -1;
}

static const char *processor_label(const bebox_machine_setup *setup)
{
    if (setup->hobbit) return "Hobbit";
    return setup->cpu_603e ? "Dual 603e / 133 MHz" : "Dual 603 / 66 MHz";
}

static const char *const display_adapters[BEBOX_DISPLAY_COUNT] = {
    [BEBOX_DISPLAY_CIRRUS] = "Cirrus", [BEBOX_DISPLAY_BBVIDEO] = "bbvideo",
    [BEBOX_DISPLAY_S3] = "S3 Vision864",
};
static const char *const voodoo_modes[BEBOX_VOODOO_MODE_COUNT] = {"Off", "1 TMU", "2 TMUs"};

enum {
    MANAGED_RIGHT = HOST_SETUP_WIDTH - SETUP_LEFT,
    MANAGED_SOURCE_Y = 24, MANAGED_PATH_Y = MANAGED_SOURCE_Y + DESKTOP_CONTROL + DESKTOP_GAP,
    MANAGED_SOURCE_WIDTH = (MANAGED_RIGHT - SETUP_LEFT - DESKTOP_GAP) / 2,
    MANAGED_IMPORT_X = SETUP_LEFT + MANAGED_SOURCE_WIDTH + DESKTOP_GAP,
    MANAGED_HELP_Y = MANAGED_PATH_Y + DESKTOP_CONTROL + DESKTOP_GAP,
    MANAGED_STATUS_Y = MANAGED_HELP_Y + DESKTOP_TEXT_HEIGHT + 4,
    MANAGED_NAME_Y = MANAGED_STATUS_Y + DESKTOP_TEXT_HEIGHT + 12,
    MANAGED_DIVIDER_Y = MANAGED_NAME_Y + DESKTOP_CONTROL + 12,
    MANAGED_VALUE_X = 224, MANAGED_VALUE_WIDTH = MANAGED_RIGHT - MANAGED_VALUE_X,
    MANAGED_MODEL_Y = MANAGED_DIVIDER_Y + 12,
    MANAGED_MODEL_WIDTH = (MANAGED_VALUE_WIDTH - DESKTOP_GAP) / 2,
    MANAGED_HOBBIT_X = MANAGED_VALUE_X + MANAGED_MODEL_WIDTH + DESKTOP_GAP,
    MANAGED_ROW_STEP = DESKTOP_CONTROL + DESKTOP_GAP,
    MANAGED_ROWS_Y = MANAGED_MODEL_Y + MANAGED_ROW_STEP,
    MANAGED_ADVANCED_Y = MANAGED_ROWS_Y + 3 * MANAGED_ROW_STEP + 4,
    MANAGED_ADVANCED_WIDTH = 177, MANAGED_GRAPHICS_Y = MANAGED_ADVANCED_Y + MANAGED_ROW_STEP + 4,
    MANAGED_FIRMWARE_Y = MANAGED_GRAPHICS_Y + 3 * MANAGED_ROW_STEP,
    MANAGED_BOOT_WIDTH = 176, MANAGED_CREATE_WIDTH = 112, MANAGED_CANCEL_WIDTH = 94,
    MANAGED_BOOT_X = MANAGED_RIGHT - MANAGED_BOOT_WIDTH,
    MANAGED_CREATE_X = MANAGED_BOOT_X - DESKTOP_GAP - MANAGED_CREATE_WIDTH,
    MANAGED_CANCEL_X = MANAGED_CREATE_X - DESKTOP_GAP - MANAGED_CANCEL_WIDTH
};

host_text_span host_setup_name_span(void)
{
    return dialog_text_span(MANAGED_VALUE_X, MANAGED_RIGHT);
}

unsigned host_setup_height(const bebox_machine_setup *setup, const host_setup_preview *preview, int advanced)
{
    if (!preview) return SETUP_HEIGHT;
    unsigned last_row = MANAGED_ADVANCED_Y;
    if (setup->hobbit)
        last_row = MANAGED_ROWS_Y + MANAGED_ROW_STEP;
    else if (advanced)
        last_row = host_setup_row_enabled(HOST_SETUP_FIRMWARE, setup, preview, advanced) ?
                   MANAGED_FIRMWARE_Y : MANAGED_FIRMWARE_Y - MANAGED_ROW_STEP;
    /* Reserve a line for submission errors above the footer. */
    return last_row + DESKTOP_CONTROL + 38 + (SETUP_HEIGHT - SETUP_ACTION_Y);
}

static unsigned setup_action_y(unsigned height)
{
    return height - (SETUP_HEIGHT - SETUP_ACTION_Y);
}

int host_setup_row_enabled(unsigned row, const bebox_machine_setup *setup,
                           const host_setup_preview *preview, int advanced)
{
    const int managed = preview != NULL;
    if (row == HOST_SETUP_INSTALL) return managed && !setup->hobbit;
    if (row == HOST_SETUP_ADVANCED) return managed && !setup->hobbit;
    if (row == HOST_SETUP_START_NOW) return managed;
    if (row == HOST_SETUP_IMPORT || row == HOST_SETUP_NAME ||
        row == HOST_SETUP_POWERPC || row == HOST_SETUP_HOBBIT) return managed;
    if (row == HOST_SETUP_PROCESSOR && setup->hobbit) return 0;
    if (managed && !advanced && row >= HOST_SETUP_GRAPHICS && row <= HOST_SETUP_FIRMWARE) return 0;
    if (managed && row == HOST_SETUP_DISK)
        return !setup->hobbit && (setup->source == BEBOX_SETUP_SOURCE_CD ||
            (setup->source == BEBOX_SETUP_SOURCE_AUTO && bebox_path_is_cd(setup->image)));
    if (row == HOST_SETUP_FIRMWARE)
        return !setup->hobbit && (!preview || setup->display == BEBOX_DISPLAY_S3 || preview->requires_firmware);
    return !setup->hobbit || (row != HOST_SETUP_DISK && row != HOST_SETUP_GRAPHICS &&
                              row != HOST_SETUP_VOODOO && row != HOST_SETUP_SOUND);
}

int host_setup_hit(int x, int y, int *direction, const bebox_machine_setup *setup,
                   const host_setup_preview *preview, int advanced)
{
    const int managed = preview != NULL;
    const int width = HOST_SETUP_WIDTH - 2 * SETUP_LEFT;
    if (direction) *direction = 0;
    const unsigned action_y = setup_action_y(host_setup_height(setup, preview, advanced));
    const int path = dialog_path_hit(x, y, HOST_SETUP_WIDTH, managed ? MANAGED_PATH_Y : SETUP_PATH_Y,
                                     HOST_SETUP_IMAGE, HOST_SETUP_BROWSE);
    if (path >= 0) return path;
    if (dialog_hit(x, y, managed ? MANAGED_CANCEL_X : SETUP_CANCEL_X, action_y,
                   managed ? MANAGED_CANCEL_WIDTH : 94, DIALOG_BUTTON_HEIGHT))
        return HOST_SETUP_CANCEL;
    if (dialog_hit(x, y, managed ? MANAGED_CREATE_X : SETUP_START_X, action_y,
                   managed ? MANAGED_CREATE_WIDTH : 152, DIALOG_BUTTON_HEIGHT))
        return HOST_SETUP_START;
    if (managed && dialog_hit(x, y, MANAGED_BOOT_X, action_y, MANAGED_BOOT_WIDTH, DIALOG_BUTTON_HEIGHT))
        return HOST_SETUP_START_NOW;
    if (managed) {
        if (dialog_hit(x, y, MANAGED_VALUE_X, MANAGED_NAME_Y, MANAGED_VALUE_WIDTH, DIALOG_PATH_HEIGHT))
            return HOST_SETUP_NAME;
        if (dialog_hit(x, y, SETUP_LEFT, MANAGED_SOURCE_Y, MANAGED_SOURCE_WIDTH, DIALOG_BUTTON_HEIGHT))
            return HOST_SETUP_INSTALL;
        if (dialog_hit(x, y, MANAGED_IMPORT_X, MANAGED_SOURCE_Y, MANAGED_SOURCE_WIDTH, DIALOG_BUTTON_HEIGHT))
            return HOST_SETUP_IMPORT;
        if (dialog_hit(x, y, MANAGED_VALUE_X, MANAGED_MODEL_Y, MANAGED_MODEL_WIDTH, DIALOG_BUTTON_HEIGHT))
            return HOST_SETUP_POWERPC;
        if (dialog_hit(x, y, MANAGED_HOBBIT_X, MANAGED_MODEL_Y, MANAGED_MODEL_WIDTH, DIALOG_BUTTON_HEIGHT))
            return HOST_SETUP_HOBBIT;
        if (!setup->hobbit && dialog_hit(x, y, SETUP_LEFT, MANAGED_ADVANCED_Y,
                                         MANAGED_ADVANCED_WIDTH, DIALOG_BUTTON_HEIGHT))
            return HOST_SETUP_ADVANCED;
    }
    if (host_setup_row_enabled(HOST_SETUP_FIRMWARE, setup, preview, advanced) &&
        dialog_hit(x, y, HOST_SETUP_WIDTH - SETUP_LEFT - DIALOG_BROWSE_WIDTH,
                   managed ? MANAGED_FIRMWARE_Y : SETUP_FIRMWARE_Y, DIALOG_BROWSE_WIDTH, DIALOG_BUTTON_HEIGHT))
        return HOST_SETUP_FIRMWARE;
    const int top = managed ? MANAGED_ROWS_Y : SETUP_TOP;
    const int step = managed ? MANAGED_ROW_STEP : SETUP_STEP;
    const int graphics_top = managed ? MANAGED_GRAPHICS_Y : top + 3 * SETUP_STEP;
    const int value_left = managed ? MANAGED_VALUE_X : SETUP_VALUE_X;
    const int value_width = managed ? MANAGED_VALUE_WIDTH : SETUP_VALUE_WIDTH;
    const int hit_left = managed ? value_left : SETUP_LEFT;
    const int hit_width = managed ? value_width : width;
    int row = -1;
    if (dialog_hit(x, y, hit_left, top, hit_width, (managed && setup->hobbit ? 2 : 3) * step)) {
        if (!managed || (y - top) % step < DESKTOP_CONTROL)
            row = HOST_SETUP_DISK + (y - top) / step;
    } else if ((!managed || (advanced && !setup->hobbit)) &&
               dialog_hit(x, y, hit_left, graphics_top, hit_width, 3 * step)) {
        if (!managed || (y - graphics_top) % step < DESKTOP_CONTROL)
            row = HOST_SETUP_GRAPHICS + (y - graphics_top) / step;
    }
    if (row < 0) return row;
    if (direction) {
        if (x >= value_left && x < value_left + SETUP_ARROW_WIDTH)
            *direction = -1;
        if (x >= value_left + value_width - SETUP_ARROW_WIDTH && x < value_left + value_width)
            *direction = 1;
    }
    return row;
}

int host_recovery_hit(int x, int y)
{
    const int path = dialog_path_hit(x, y, HOST_SETUP_WIDTH, SETUP_PATH_Y,
                                     HOST_RECOVERY_IMAGE, HOST_RECOVERY_BROWSE);
    if (path >= 0) return path;
    if (dialog_hit(x, y, SETUP_CANCEL_X, RECOVERY_ACTION_Y, 94, DIALOG_BUTTON_HEIGHT))
        return HOST_RECOVERY_CANCEL;
    if (dialog_hit(x, y, SETUP_START_X, RECOVERY_ACTION_Y, 152, DIALOG_BUTTON_HEIGHT))
        return HOST_RECOVERY_RETRY;
    return -1;
}

void host_setup_draw(host_ui_canvas canvas, const bebox_machine_setup *setup,
                     unsigned selected, host_path_edit edit, const host_setup_preview *preview,
                     const char *error, int advanced)
{
    const int managed = preview != NULL;
    const unsigned height = host_setup_height(setup, preview, advanced);
    const struct panel p = {canvas.pixels, canvas.stride, HOST_SETUP_WIDTH, height, canvas.scale, canvas.text_area, canvas.ime};
    rectangle(p, 0, 0, p.width, p.height, dialog_bg);
    bebox_setup_source source = setup->source;
    if (source == BEBOX_SETUP_SOURCE_AUTO && *setup->image)
        source = bebox_path_is_cd(setup->image) ? BEBOX_SETUP_SOURCE_CD : BEBOX_SETUP_SOURCE_DISK;
    if (managed) {
        dialog_button(p, SETUP_LEFT, MANAGED_SOURCE_Y, MANAGED_SOURCE_WIDTH, "Install from CD",
                      source == BEBOX_SETUP_SOURCE_CD && !setup->hobbit,
                      selected == HOST_SETUP_INSTALL, !setup->hobbit);
        dialog_button(p, MANAGED_IMPORT_X, MANAGED_SOURCE_Y, MANAGED_SOURCE_WIDTH, "Import system disk",
                      source == BEBOX_SETUP_SOURCE_DISK, selected == HOST_SETUP_IMPORT, 1);
    } else {
        text(p, SETUP_LEFT, 14, "Boot image", dialog_ink);
    }
    const char *placeholder = setup->hobbit ? "Path to a raw Hobbit hard disk image" :
        source == BEBOX_SETUP_SOURCE_CD ? "Path to a BeOS installation ISO or CUE" :
        source == BEBOX_SETUP_SOURCE_DISK ? "Path to a BeOS system disk image" :
        "Path to a BeOS disk image, ISO, or CUE";
    dialog_path(p, managed ? MANAGED_PATH_Y : SETUP_PATH_Y, setup->image, placeholder,
                edit, selected == HOST_SETUP_IMAGE, selected == HOST_SETUP_BROWSE);
    if (managed) {
        const char *help = source == BEBOX_SETUP_SOURCE_CD
            ? "Creates a blank disk and mounts the CD from its current location."
            : source == BEBOX_SETUP_SOURCE_DISK
            ? "Copies the system disk into this instance."
            : "Drop an image here or browse for a file.";
        text(p, SETUP_LEFT, MANAGED_HELP_Y, help, dialog_muted);
        if (*preview->media_status)
            dialog_line(p, SETUP_LEFT, MANAGED_STATUS_Y, preview->media_status,
                        preview->media_error ? dialog_error : dialog_muted);
        text(p, SETUP_LEFT, MANAGED_NAME_Y + 8, "Instance name", dialog_ink);
        dialog_text_field(p, MANAGED_VALUE_X, MANAGED_NAME_Y, MANAGED_RIGHT, preview->name, "From selected image",
                          preview->name_edit, selected == HOST_SETUP_NAME);
        rectangle(p, SETUP_LEFT, MANAGED_DIVIDER_Y, MANAGED_RIGHT - SETUP_LEFT, 1, dialog_border);
        text(p, SETUP_LEFT, MANAGED_MODEL_Y + 8, "Machine model", dialog_ink);
        dialog_button(p, MANAGED_VALUE_X, MANAGED_MODEL_Y, MANAGED_MODEL_WIDTH, "PowerPC BeBox",
                      !setup->hobbit, selected == HOST_SETUP_POWERPC, 1);
        dialog_button(p, MANAGED_HOBBIT_X, MANAGED_MODEL_Y, MANAGED_MODEL_WIDTH, "Hobbit",
                      setup->hobbit, selected == HOST_SETUP_HOBBIT, 1);
    }

    char disk[32], memory[32];
    snprintf(disk, sizeof disk, "%u MB", setup->disk_mb);
    snprintf(memory, sizeof memory, "%u MB", setup->ram_mb);
    const int import_disk = setup->hobbit || (managed && source == BEBOX_SETUP_SOURCE_DISK);
    const char *disk_label = import_disk ? "System disk size" :
        managed ? "Installation disk size" : "Installation disk size (when booting from CD)";
    if (import_disk && preview && preview->image_size) {
        const uint64_t size = preview->image_size;
        snprintf(disk, sizeof disk, "%.1f %s", size >= 1024 * 1024 ? size / 1048576.0 : size / 1024.0,
                 size >= 1024 * 1024 ? "MiB" : "KiB");
    }
    const char *names[] = {disk_label, "Memory", "Processor", "Display adapter", "Voodoo accelerator", "Sound"};
    const char *values[] = {import_disk && (!preview || !preview->image_size) ? "From selected image" : disk,
        memory, processor_label(setup),
        setup->hobbit ? "Set by Hobbit model" : display_adapters[setup->display],
        setup->hobbit ? "Unavailable" : voodoo_modes[setup->voodoo_tmu_count],
        setup->hobbit ? "Unavailable" : setup->nosound ? "Off" : "On"};
    const unsigned controls[] = {HOST_SETUP_DISK, HOST_SETUP_MEMORY, HOST_SETUP_PROCESSOR,
                                 HOST_SETUP_GRAPHICS, HOST_SETUP_VOODOO, HOST_SETUP_SOUND};
    const unsigned count = setup->hobbit ? 2 : managed && !advanced ? 3 : sizeof controls / sizeof controls[0];
    const unsigned value_x = managed ? MANAGED_VALUE_X : SETUP_VALUE_X;
    const unsigned value_w = managed ? MANAGED_VALUE_WIDTH : SETUP_VALUE_WIDTH;
    const unsigned value_h = managed ? DESKTOP_CONTROL : SETUP_STEP - 5;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned y = !managed ? SETUP_TOP + SETUP_STEP * i + 2 :
            i < 3 ? MANAGED_ROWS_Y + MANAGED_ROW_STEP * i : MANAGED_GRAPHICS_Y + MANAGED_ROW_STEP * (i - 3);
        const unsigned text_y = y + (value_h - DESKTOP_TEXT_HEIGHT) / 2;
        const unsigned row = controls[i];
        const int enabled = host_setup_row_enabled(row, setup, preview, advanced);
        const int focused = enabled && selected == row;
        text(p, SETUP_LEFT, text_y, names[i], focused ? dialog_accent : enabled ? dialog_ink : dialog_muted);
        dialog_box(p, value_x, y, value_w, value_h,
                   focused ? dialog_accent : dialog_border, focused ? dialog_selected : dialog_control);
        const unsigned value_width = text_width(values[i]);
        text(p, value_x + (value_w - value_width) / 2, text_y, values[i],
             enabled ? dialog_ink : dialog_muted);
        if (!enabled) continue;
        rectangle(p, value_x + SETUP_ARROW_WIDTH, y + 1, 1, value_h - 2, dialog_border);
        rectangle(p, value_x + value_w - SETUP_ARROW_WIDTH - 1, y + 1, 1, value_h - 2, dialog_border);
        text(p, value_x + (SETUP_ARROW_WIDTH - text_width("<")) / 2, text_y, "<", dialog_accent);
        text(p, value_x + value_w - (SETUP_ARROW_WIDTH + text_width(">")) / 2, text_y, ">", dialog_accent);
    }
    if (managed && !setup->hobbit)
        dialog_button(p, SETUP_LEFT, MANAGED_ADVANCED_Y, MANAGED_ADVANCED_WIDTH,
                      advanced ? "Hide advanced settings" : "Advanced settings", 0,
                      selected == HOST_SETUP_ADVANCED, 1);
    if (host_setup_row_enabled(HOST_SETUP_FIRMWARE, setup, preview, advanced)) {
        const unsigned firmware_y = managed ? MANAGED_FIRMWARE_Y : SETUP_FIRMWARE_Y;
        const unsigned browse_x = HOST_SETUP_WIDTH - SETUP_LEFT - DIALOG_BROWSE_WIDTH;
        text(p, SETUP_LEFT, firmware_y + 8, "BeBox firmware", dialog_ink);
        struct panel path = p;
        const unsigned field_right = browse_x - DESKTOP_GAP;
        path.width = field_right - (managed ? DIALOG_PATH_PAD : 0);
        const unsigned x = managed ? MANAGED_VALUE_X + DIALOG_PATH_PAD : 145;
        const char *folder = *setup->firmware ? setup->firmware :
            managed ? "Select a BeBox ROM folder" : "Folder with bootnub.rom and bootmain.rom";
        if (managed)
            dialog_box(p, MANAGED_VALUE_X, firmware_y, field_right - MANAGED_VALUE_X,
                       DIALOG_PATH_HEIGHT, dialog_border, dialog_bg);
        const size_t tail = path_view_start(folder, strlen(folder), path.width - x - text_width("..."));
        if (text_width(folder) > path.width - x) {
            text(path, x, firmware_y + 8, "...", dialog_muted);
            text(path, x + text_width("..."), firmware_y + 8, folder + tail, dialog_ink);
        } else {
            text(path, x, firmware_y + 8, folder, *setup->firmware ? dialog_ink : dialog_muted);
        }
        dialog_button(p, browse_x, firmware_y, DIALOG_BROWSE_WIDTH, "Browse...", 0,
                      selected == HOST_SETUP_FIRMWARE, 1);
    }
    const unsigned action_y = setup_action_y(height);
    if (error && *error) dialog_line(p, SETUP_LEFT, action_y - (SETUP_ACTION_Y - SETUP_ERROR_Y), error, dialog_error);

    dialog_footer(p, action_y);
    dialog_button(p, managed ? MANAGED_CANCEL_X : SETUP_CANCEL_X, action_y, MANAGED_CANCEL_WIDTH,
                  "Cancel", 0, selected == HOST_SETUP_CANCEL, 1);
    if (managed) {
        dialog_button(p, MANAGED_CREATE_X, action_y, MANAGED_CREATE_WIDTH, "Create only", 0,
                      selected == HOST_SETUP_START, preview->ready);
        dialog_button(p, MANAGED_BOOT_X, action_y, MANAGED_BOOT_WIDTH,
                      source == BEBOX_SETUP_SOURCE_CD ? "Create & Boot Installer" : "Import & Start",
                      preview->ready, selected == HOST_SETUP_START_NOW, preview->ready);
    } else {
        dialog_button(p, SETUP_START_X, action_y, 152, "Start Blink603", 1,
                      selected == HOST_SETUP_START, 1);
    }
}

int host_setup_progress_cancel_hit(int x, int y, unsigned height)
{
    return dialog_hit(x, y, SETUP_START_X, setup_action_y(height), 152, DIALOG_BUTTON_HEIGHT);
}

void host_setup_draw_progress(host_ui_canvas canvas, unsigned height, bebox_setup_phase phase,
                              unsigned percent, int cancelling, int cancel_focused)
{
    const struct panel p = {canvas.pixels, canvas.stride, HOST_SETUP_WIDTH, height, canvas.scale, canvas.text_area, canvas.ime};
    const unsigned bar_width = HOST_SETUP_WIDTH - 2 * SETUP_LEFT;
    rectangle(p, 0, 0, p.width, p.height, dialog_bg);
    heading(p, SETUP_LEFT, 30, cancelling ? "Cancelling..." : "Creating instance", dialog_ink);
    char detail[64];
    if (phase == BEBOX_SETUP_COPYING) {
        snprintf(detail, sizeof detail, "Copying system disk   %u%%", percent);
        text(p, SETUP_LEFT, 66, detail, dialog_muted);
        dialog_box(p, SETUP_LEFT, 92, bar_width, 10, dialog_surface, dialog_border);
        rectangle(p, SETUP_LEFT + 1, 93, (bar_width - 2) * percent / 100, 8, dialog_accent);
    } else {
        text(p, SETUP_LEFT, 66, phase == BEBOX_SETUP_FINISHING
             ? "Saving the instance..." : "Checking the selected media...", dialog_muted);
    }
    const unsigned action_y = setup_action_y(height);
    dialog_footer(p, action_y);
    dialog_button(p, SETUP_START_X, action_y, 152, "Cancel", 0, cancel_focused && !cancelling, !cancelling);
}

enum { GUEST_TEXT_LEFT = 16, GUEST_TEXT_RIGHT = HOST_GUEST_TEXT_WIDTH - 16,
       GUEST_TEXT_Y = 38, GUEST_TEXT_BUTTON_Y = 111, GUEST_TEXT_CANCEL_X = 312, GUEST_TEXT_SEND_X = 410 };

void host_guest_text_draw(host_ui_canvas canvas, const char *value, host_path_edit edit,
                          unsigned selected, const char *error)
{
    const struct panel p = {canvas.pixels, canvas.stride, HOST_GUEST_TEXT_WIDTH, HOST_GUEST_TEXT_HEIGHT,
                            canvas.scale, canvas.text_area, canvas.ime};
    rectangle(p, 0, 0, p.width, p.height, dialog_bg);
    text(p, GUEST_TEXT_LEFT, 12, "Paste the text in BeOS after it is sent.", dialog_ink);
    dialog_text_field(p, GUEST_TEXT_LEFT, GUEST_TEXT_Y, GUEST_TEXT_RIGHT, value, "Text to send",
                      edit, selected == HOST_GUEST_TEXT_FIELD);
    text(p, GUEST_TEXT_LEFT, 76, error, dialog_ink);
    dialog_button(p, GUEST_TEXT_CANCEL_X, GUEST_TEXT_BUTTON_Y, 90, "Cancel", 0,
                  selected == HOST_GUEST_TEXT_CANCEL, 1);
    dialog_button(p, GUEST_TEXT_SEND_X, GUEST_TEXT_BUTTON_Y, 122, "Send", 1,
                  selected == HOST_GUEST_TEXT_SEND, *value != 0);
}

int host_guest_text_hit(int x, int y)
{
    if (dialog_hit(x, y, GUEST_TEXT_LEFT, GUEST_TEXT_Y, GUEST_TEXT_RIGHT - GUEST_TEXT_LEFT, DIALOG_PATH_HEIGHT))
        return HOST_GUEST_TEXT_FIELD;
    if (dialog_hit(x, y, GUEST_TEXT_CANCEL_X, GUEST_TEXT_BUTTON_Y, 90, DIALOG_BUTTON_HEIGHT))
        return HOST_GUEST_TEXT_CANCEL;
    if (dialog_hit(x, y, GUEST_TEXT_SEND_X, GUEST_TEXT_BUTTON_Y, 122, DIALOG_BUTTON_HEIGHT))
        return HOST_GUEST_TEXT_SEND;
    return -1;
}

host_text_span host_guest_text_span(void)
{
    return dialog_text_span(GUEST_TEXT_LEFT, GUEST_TEXT_RIGHT);
}

void host_recovery_draw(host_ui_canvas canvas, const char *image,
                        unsigned selected, host_path_edit edit, const char *error)
{
    const struct panel p = {canvas.pixels, canvas.stride, HOST_SETUP_WIDTH, HOST_RECOVERY_HEIGHT, canvas.scale, canvas.text_area, canvas.ime};
    rectangle(p, 0, 0, p.width, p.height, dialog_bg);
    text(p, SETUP_LEFT, 14, "No bootable BeOS volume. Replace the installation CD.", dialog_ink);
    dialog_path(p, SETUP_PATH_Y, image, "Path to a PowerPC BeOS ISO or CUE", edit,
                selected == HOST_RECOVERY_IMAGE, selected == HOST_RECOVERY_BROWSE);
    if (error && *error) dialog_line(p, SETUP_LEFT, 80, error, dialog_error);

    dialog_footer(p, RECOVERY_ACTION_Y);
    dialog_button(p, SETUP_CANCEL_X, RECOVERY_ACTION_Y, 94, "Cancel", 0, selected == HOST_RECOVERY_CANCEL, 1);
    dialog_button(p, SETUP_START_X, RECOVERY_ACTION_Y, 152, "Save and retry", 1, selected == HOST_RECOVERY_RETRY, 1);
}

#include "host_instance_icons.inc"
#include "host_settings_ui.inc"
static void dialog_message(struct panel p, unsigned x, unsigned y, unsigned lines, const char *message)
{
    const unsigned room = p.width - x - SETUP_LEFT;
    for (; *message && lines; --lines, y += 18) {
        char line[192];
        size_t length = 0, word_end = 0;
        while (message[length] && message[length] != '\n') {
            const size_t next = dialog_next_char(message, length);
            if (next >= sizeof line) break;
            memcpy(line + length, message + length, next - length);
            line[next] = 0;
            if (text_width(line) > room) break;
            if (message[length] == ' ') word_end = length;
            length = next;
        }
        if (message[length] && message[length] != '\n' && message[length] != ' ' && word_end)
            length = word_end;
        line[length] = 0;
        text(p, x, y, line, dialog_muted);
        message += length;
        while (*message == ' ') ++message;
        if (*message == '\n') ++message;
    }
}

#include "host_instance_ui.inc"
#include "host_wizard_ui.inc"

enum {
    CD_DRIVE_Y = 32, CD_DRIVE_WIDTH = 54, CD_DRIVE_STEP = 62,
    CD_PATH_Y = 111, CD_ACTION_Y = 177, CD_CANCEL_X = 244, CD_MOUNT_X = 346
};

int host_cd_hit(int x, int y, unsigned count, unsigned *drive)
{
    if (dialog_hit(x, y, SETUP_LEFT, CD_DRIVE_Y, HOST_CD_WIDTH - 2 * SETUP_LEFT, DIALOG_BUTTON_HEIGHT)) {
        const unsigned offset = (unsigned)(x - SETUP_LEFT);
        if (offset / CD_DRIVE_STEP < count && offset % CD_DRIVE_STEP < CD_DRIVE_WIDTH) {
            if (drive) *drive = offset / CD_DRIVE_STEP;
            return HOST_CD_DRIVE;
        }
    }
    const int path = dialog_path_hit(x, y, HOST_CD_WIDTH, CD_PATH_Y, HOST_CD_PATH, HOST_CD_BROWSE);
    if (path >= 0) return path;
    if (dialog_hit(x, y, SETUP_LEFT, CD_ACTION_Y, 92, DIALOG_BUTTON_HEIGHT))
        return HOST_CD_EJECT;
    if (dialog_hit(x, y, CD_CANCEL_X, CD_ACTION_Y, 94, DIALOG_BUTTON_HEIGHT))
        return HOST_CD_CANCEL;
    if (dialog_hit(x, y, CD_MOUNT_X, CD_ACTION_Y, 110, DIALOG_BUTTON_HEIGHT))
        return HOST_CD_MOUNT;
    return -1;
}

void host_cd_draw(host_ui_canvas canvas, const plat_cd_slot *slots,
                  unsigned count, unsigned drive, unsigned selected, const char *path,
                  host_path_edit edit, const char *error, int floppy)
{
    const struct panel p = {canvas.pixels, canvas.stride, HOST_CD_WIDTH, HOST_CD_HEIGHT, canvas.scale, canvas.text_area, canvas.ime};
    rectangle(p, 0, 0, p.width, p.height, dialog_bg);
    text(p, SETUP_LEFT, 12, floppy ? "Floppy drive" : "SCSI drive", dialog_ink);
    for (unsigned i = 0; i < count; ++i) {
        const unsigned x = SETUP_LEFT + i * CD_DRIVE_STEP;
        if (x + CD_DRIVE_WIDTH > p.width - SETUP_LEFT) break;
        const int active = drive == i;
        dialog_box(p, x, CD_DRIVE_Y, CD_DRIVE_WIDTH, DIALOG_BUTTON_HEIGHT,
                   active && selected == HOST_CD_DRIVE ? dialog_accent : dialog_border,
                   active ? dialog_selected : dialog_control);
        char id[16];
        snprintf(id, sizeof id, "%u", slots[i].id);
        const unsigned id_width = text_width(id);
        if (id_width < CD_DRIVE_WIDTH)
            text(p, x + (CD_DRIVE_WIDTH - id_width) / 2, CD_DRIVE_Y + 8, id,
                 active ? dialog_accent : dialog_ink);
    }
    const char *mounted = slots[drive].mounted;
    const unsigned status_x = SETUP_LEFT + 74;
    text(p, SETUP_LEFT, 72, "Inserted", dialog_ink);
    if (mounted) {
        const size_t start = path_view_start(mounted, strlen(mounted), p.width - SETUP_LEFT - status_x - 18);
        if (start) text(p, status_x, 72, "...", dialog_muted);
        dialog_line(p, status_x + (start ? 16 : 0), 72, mounted + start, dialog_muted);
    } else {
        text(p, status_x, 72, floppy ? "No floppy" : "No disc", dialog_muted);
    }
    text(p, SETUP_LEFT, 92, floppy ? "Disk image" : "CD image", dialog_ink);
    dialog_path(p, CD_PATH_Y, path, floppy ? "Path to a raw floppy image" : "Path to an ISO or CUE file", edit,
                selected == HOST_CD_PATH, selected == HOST_CD_BROWSE);
    if (error && *error) dialog_line(p, SETUP_LEFT, 148, error, dialog_error);

    dialog_footer(p, CD_ACTION_Y);
    dialog_button(p, SETUP_LEFT, CD_ACTION_Y, 92, "Eject", 0, selected == HOST_CD_EJECT, mounted != NULL);
    dialog_button(p, CD_CANCEL_X, CD_ACTION_Y, 94, "Cancel", 0, selected == HOST_CD_CANCEL, 1);
    dialog_button(p, CD_MOUNT_X, CD_ACTION_Y, 110, "Mount", 1, selected == HOST_CD_MOUNT, 1);
}

enum { OFFER_Y = 120, OFFER_STEP = 144, OFFER_BUTTON_WIDTH = 136, OFFER_MAX_CHOICES = 3 };

static unsigned offer_left(unsigned count)
{
    return HOST_OFFER_WIDTH - SETUP_LEFT + (OFFER_STEP - OFFER_BUTTON_WIDTH) - OFFER_STEP * count;
}

int host_offer_hit(int x, int y, unsigned count)
{
    if (!count || count > OFFER_MAX_CHOICES) return -1;
    const int left = (int)offer_left(count);
    if (!dialog_hit(x, y, left, OFFER_Y, HOST_OFFER_WIDTH - SETUP_LEFT - left, DIALOG_BUTTON_HEIGHT))
        return -1;
    const int offset = x - left;
    return offset % OFFER_STEP < OFFER_BUTTON_WIDTH ? offset / OFFER_STEP : -1;
}

void host_offer_draw(host_ui_canvas canvas, const char *message,
                     const char *const *choices, unsigned count, unsigned selected, unsigned primary)
{
    const struct panel p = {canvas.pixels, canvas.stride, HOST_OFFER_WIDTH, HOST_OFFER_HEIGHT, canvas.scale, canvas.text_area, canvas.ime};
    rectangle(p, 0, 0, p.width, p.height, dialog_bg);
    dialog_message(p, SETUP_LEFT, 18, 5, message);
    dialog_footer(p, OFFER_Y);
    const unsigned left = offer_left(count);
    for (unsigned i = 0; i < count; ++i)
        dialog_button(p, left + OFFER_STEP * i, OFFER_Y, OFFER_BUTTON_WIDTH, choices[i],
                      i == primary, i == selected, 1);
}

enum {
    FILE_NAV_Y = 8, FILE_HOME_X = 138, FILE_LIST_Y = 48, FILE_ROW = DESKTOP_DENSE_ROW,
    FILE_SCROLL_X = 536, FILE_ACTION_Y = 356, FILE_CANCEL_X = 366, FILE_OPEN_X = 468
};

int host_file_hit(int x, int y, unsigned *row)
{
    if (dialog_hit(x, y, SETUP_LEFT, FILE_NAV_Y, 106, DIALOG_BUTTON_HEIGHT)) return HOST_FILE_PARENT;
    if (dialog_hit(x, y, FILE_HOME_X, FILE_NAV_Y, 86, DIALOG_BUTTON_HEIGHT)) return HOST_FILE_HOME;
    if (dialog_hit(x, y, SETUP_LEFT, FILE_LIST_Y, FILE_SCROLL_X - SETUP_LEFT - 8,
                   HOST_FILE_VISIBLE * FILE_ROW)) {
        if (row) *row = (unsigned)(y - FILE_LIST_Y) / FILE_ROW;
        return HOST_FILE_LIST;
    }
    if (dialog_hit(x, y, FILE_SCROLL_X, FILE_LIST_Y, 40, DIALOG_BUTTON_HEIGHT))
        return HOST_FILE_SCROLL_UP;
    if (dialog_hit(x, y, FILE_SCROLL_X, FILE_LIST_Y + HOST_FILE_VISIBLE * FILE_ROW - DIALOG_BUTTON_HEIGHT,
                   40, DIALOG_BUTTON_HEIGHT)) return HOST_FILE_SCROLL_DOWN;
    if (dialog_hit(x, y, FILE_CANCEL_X, FILE_ACTION_Y, 94, DIALOG_BUTTON_HEIGHT)) return HOST_FILE_CANCEL;
    if (dialog_hit(x, y, FILE_OPEN_X, FILE_ACTION_Y, 108, DIALOG_BUTTON_HEIGHT)) return HOST_FILE_OPEN;
    return -1;
}

void host_file_draw(host_ui_canvas canvas, const char *directory,
                    const host_file_entry *entries, size_t count, size_t offset, size_t selected,
                    int focus, const char *error, int choose_folder)
{
    const struct panel p = {canvas.pixels, canvas.stride, HOST_FILE_WIDTH, HOST_FILE_HEIGHT, canvas.scale, canvas.text_area, canvas.ime};
    rectangle(p, 0, 0, p.width, p.height, dialog_bg);
    const unsigned path_left = 240;
    const size_t start = path_view_start(directory, strlen(directory), p.width - SETUP_LEFT - path_left - 18);
    if (start) text(p, path_left, FILE_NAV_Y + 8, "...", dialog_muted);
    dialog_line(p, path_left + (start ? 16 : 0), FILE_NAV_Y + 8, directory + start, dialog_muted);
    dialog_button(p, SETUP_LEFT, FILE_NAV_Y, 106, "Up one level", 0, focus == HOST_FILE_PARENT,
                  strcmp(directory, "/") != 0);
    dialog_button(p, FILE_HOME_X, FILE_NAV_Y, 86, "Home", 0, focus == HOST_FILE_HOME, 1);

    const unsigned list_width = FILE_SCROLL_X - SETUP_LEFT - 8;
    dialog_box(p, SETUP_LEFT, FILE_LIST_Y, list_width, HOST_FILE_VISIBLE * FILE_ROW,
               focus == HOST_FILE_LIST ? dialog_accent : dialog_border, dialog_surface);
    if (count == 0)
        text(p, SETUP_LEFT + 12, FILE_LIST_Y + (FILE_ROW - DESKTOP_TEXT_HEIGHT) / 2, "No matching files or folders", dialog_muted);
    for (unsigned row = 0; row < HOST_FILE_VISIBLE && offset + row < count; ++row) {
        const host_file_entry *entry = &entries[offset + row];
        const unsigned y = FILE_LIST_Y + FILE_ROW * row;
        if (offset + row == selected)
            rectangle(p, SETUP_LEFT + 1, y + 1, list_width - 2, FILE_ROW - 2, dialog_selected);
        struct panel clipped = p;
        clipped.width = SETUP_LEFT + list_width - 70;
        text(clipped, SETUP_LEFT + 12, y + (FILE_ROW - DESKTOP_TEXT_HEIGHT) / 2, entry->name, dialog_ink);
        if (entry->directory) text(p, clipped.width + 6, y + (FILE_ROW - DESKTOP_TEXT_HEIGHT) / 2, "Folder", dialog_muted);
    }
    dialog_button(p, FILE_SCROLL_X, FILE_LIST_Y, 40, "^", 0, 0, offset != 0);
    dialog_button(p, FILE_SCROLL_X, FILE_LIST_Y + HOST_FILE_VISIBLE * FILE_ROW - DIALOG_BUTTON_HEIGHT,
                  40, "v", 0, 0, offset + HOST_FILE_VISIBLE < count);
    if (error && *error) dialog_line(p, SETUP_LEFT, 332, error, dialog_error);

    dialog_footer(p, FILE_ACTION_Y);
    dialog_button(p, FILE_CANCEL_X, FILE_ACTION_Y, 94, "Cancel", 0, focus == HOST_FILE_CANCEL, 1);
    dialog_button(p, FILE_OPEN_X, FILE_ACTION_Y, 108, choose_folder ? "Use Folder" : "Open",
                  1, focus == HOST_FILE_OPEN, choose_folder || count != 0);
}
