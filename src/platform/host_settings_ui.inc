/* Quick and hardware settings use the same rectangles for drawing and input. */
enum {
    QS_MARGIN = 12, QS_RIGHT = HOST_SETTINGS_WIDTH - QS_MARGIN,
    QS_ROW_TOP = 10, QS_ROW_STEP = 30, QS_ROW_HEIGHT = 26, QS_VALUE_X = 156,
    QS_TRACK_START = 166, QS_TRACK_END = 346,
    SETTINGS_TEXT_HEIGHT = DESKTOP_TEXT_HEIGHT
};

struct settings_box { unsigned x, y, w, h; };

static int settings_contains(struct settings_box box, int x, int y)
{
    return dialog_hit(x, y, (int)box.x, (int)box.y, (int)box.w, (int)box.h);
}

static void settings_fill(struct panel p, struct settings_box box, uint32_t color)
{
    rectangle(p, box.x, box.y, box.w, box.h, color);
}

static void settings_frame(struct panel p, struct settings_box box,
                           uint32_t fill, uint32_t border)
{
    dialog_box(p, box.x, box.y, box.w, box.h, border, fill);
}

static unsigned settings_text_y(struct settings_box box)
{
    return box.y + (box.h - SETTINGS_TEXT_HEIGHT) / 2;
}

static void settings_centered(struct panel p, struct settings_box box,
                              const char *label, uint32_t color)
{
    const unsigned width = text_width(label);
    if (width <= box.w)
        text(p, box.x + (box.w - width) / 2, settings_text_y(box), label, color);
}

static void settings_button(struct panel p, struct settings_box box, const char *label,
                            int primary, int focused)
{
    settings_frame(p, box, primary ? dialog_accent : focused ? dialog_selected : dialog_control,
                   focused || primary ? dialog_accent : dialog_border);
    if (focused && primary)
        dialog_box(p, box.x + 2, box.y + 2, box.w - 4, box.h - 4, dialog_bg, dialog_accent);
    settings_centered(p, box, label, primary ? dialog_bg : dialog_ink);
}

static struct settings_box settings_segment(struct settings_box box, unsigned i, unsigned count)
{
    const unsigned left = i * box.w / count;
    const unsigned right = (i + 1) * box.w / count;
    return (struct settings_box){box.x + left, box.y, right - left, box.h};
}

static void settings_segments(struct panel p, struct settings_box box,
                              const char *const *labels, unsigned count,
                              unsigned active, int focused)
{
    settings_frame(p, box, dialog_control, focused ? dialog_accent : dialog_border);
    for (unsigned i = 0; i < count; ++i) {
        const struct settings_box segment = settings_segment(box, i, count);
        if (i == active)
            rectangle(p, segment.x + 1, segment.y + 1, segment.w - 1 - (i + 1 == count),
                      segment.h - 2, dialog_selected);
        if (i)
            rectangle(p, segment.x, segment.y + 1, 1, segment.h - 2, dialog_border);
        if (i == active)
            rectangle(p, segment.x + 3, segment.y + segment.h - 3,
                      segment.w - 6, 2, dialog_accent);
        settings_centered(p, segment, labels[i], i == active ? dialog_accent : dialog_ink);
    }
}

static void settings_footer(struct panel p, unsigned y)
{
    rectangle(p, 0, y, p.width, p.height - y, dialog_surface);
    rectangle(p, 0, y, p.width, 1, dialog_border);
}

static const struct settings_box quick_cancel = {192, 112, 80, 28};
static const struct settings_box quick_apply = {280, 112, 108, 28};

static struct settings_box quick_value_box(unsigned row)
{
    return (struct settings_box){QS_VALUE_X, QS_ROW_TOP + row * QS_ROW_STEP,
                                 QS_RIGHT - QS_VALUE_X, QS_ROW_HEIGHT};
}

/* Shared with the SDL event loop to clamp the pointer during a slider drag. */
int host_settings_volume_at(int x)
{
    if (x <= QS_TRACK_START) return 0;
    if (x >= QS_TRACK_END) return 100;
    return (x - QS_TRACK_START) * 100 / (QS_TRACK_END - QS_TRACK_START);
}

int host_settings_hit(int x, int y, int *value)
{
    *value = -1;
    if (settings_contains(quick_cancel, x, y)) return HOST_LIVE_CANCEL;
    if (settings_contains(quick_apply, x, y)) return HOST_LIVE_APPLY;

    for (unsigned row = HOST_LIVE_SPEED; row <= HOST_LIVE_VOLUME; ++row) {
        struct settings_box box = quick_value_box(row);
        if (row == HOST_LIVE_VOLUME) {
            box.w = QS_TRACK_END + 7 - box.x;
            if (settings_contains(box, x, y)) {
                *value = host_settings_volume_at(x);
                return HOST_LIVE_VOLUME;
            }
        } else {
            for (unsigned i = 0; i < 2; ++i) {
                if (settings_contains(settings_segment(box, i, 2), x, y)) {
                    *value = (int)i;
                    return (int)row;
                }
            }
        }
    }
    return -1;
}

static void quick_slider(struct panel p, struct settings_box box, int volume, int focused)
{
    const unsigned range = QS_TRACK_END - QS_TRACK_START;
    const unsigned level = volume < 0 ? 0u : volume > 100 ? 100u : (unsigned)volume;
    const unsigned knob_x = QS_TRACK_START + range * level / 100;
    const unsigned center_y = box.y + box.h / 2;
    if (focused)
        settings_frame(p, (struct settings_box){box.x, box.y, QS_TRACK_END + 7 - box.x, box.h},
                       dialog_bg, dialog_accent);
    rectangle(p, QS_TRACK_START, center_y - 2, range, 4, dialog_border);
    rectangle(p, QS_TRACK_START, center_y - 2, knob_x - QS_TRACK_START, 4, dialog_accent);
    rectangle(p, knob_x - 4, center_y - 7, 9, 14, dialog_accent);
    char label[8];
    snprintf(label, sizeof label, "%u%%", level);
    text(p, QS_RIGHT - 2 - text_width(label), settings_text_y(box), label, dialog_ink);
}

void host_settings_draw(host_ui_canvas canvas, const bebox_live_settings *settings,
                        unsigned selected, int persist, const char *error)
{
    const struct panel p = {canvas.pixels, canvas.stride, HOST_SETTINGS_WIDTH, HOST_LIVE_SETTINGS_HEIGHT, canvas.scale};
    static const char *const names[] = {"Emulation speed", "Sound output", "Volume"};
    static const char *const speeds[] = {"Real time", "Unlimited"};
    static const char *const on_off[] = {"Off", "On"};

    rectangle(p, 0, 0, p.width, p.height, dialog_bg);
    for (unsigned row = HOST_LIVE_SPEED; row <= HOST_LIVE_VOLUME; ++row) {
        const struct settings_box box = quick_value_box(row);
        const int focused = row == selected;
        text(p, QS_MARGIN, settings_text_y(box), names[row], focused ? dialog_accent : dialog_ink);
        if (row == HOST_LIVE_VOLUME)
            quick_slider(p, box, settings->volume, focused);
        else if (row == HOST_LIVE_SPEED)
            settings_segments(p, box, speeds, 2, settings->fast != 0, focused);
        else
            settings_segments(p, box, on_off, 2, settings->sound != 0, focused);
    }

    settings_footer(p, 104);
    settings_button(p, quick_cancel, "Cancel", 0, selected == HOST_LIVE_CANCEL);
    settings_button(p, quick_apply, persist ? "Save and apply" : "Apply", 1,
                    selected == HOST_LIVE_APPLY);
    if (error && *error) {
        struct panel copy = p;
        copy.width = quick_cancel.x - 10;
        text(copy, QS_MARGIN, 118, error, dialog_error);
    }
}

enum {
    HW_SIDEBAR = 170, HW_CONTENT_X = 188, HW_RIGHT = HOST_HARDWARE_WIDTH - 18,
    HW_NAV_TOP = 18, HW_NAV_HEIGHT = 36, HW_NAV_GROUP_GAP = 14,
    HW_ROW_TOP = 72, HW_ROW_STEP = 32, HW_ROW_HEIGHT = 28, HW_VALUE_X = 355,
    HW_STEPPER_WIDTH = 28, HW_CLEAR_WIDTH = 44, HW_BROWSE_WIDTH = 64,
    HW_FIELD_PAD = 8, HW_ROW_GAP = 4, HW_FOOTER_HEIGHT = 44
};

enum hardware_control { HW_CHOICE, HW_STEPPER, HW_TEXT, HW_IMAGE };

struct hardware_row_spec {
    const char *name;
    enum hardware_control control;
    union {
        struct {
            const char *const *labels;
            unsigned count;
        } choices;
        const char *placeholder;
    } data;
};

static const char *const hardware_on_off[] = {"Off", "On"};
static const char *const runtime_speeds[] = {"Real time", "Unlimited"};
static const char *const processors[HOST_CPU_COUNT] = {
    [HOST_CPU_603] = "603 / 66 MHz", [HOST_CPU_603E] = "603e / 133 MHz", [HOST_CPU_HOBBIT] = "Hobbit"
};
static const char *const boot_methods[] = {"Direct Boot", "BeBox ROM"};
static const char *const boot_targets[] = {"Configured Drives", "Hard Disks Only"};
static const char *const boot_trial[] = {"Try Hard Disk"};
static const char *const boot_discard[] = {"Discard Pending Settings"};
static const char *const runtime_scope[] = {"This Session", "This Instance"};
static const struct hardware_row_spec boot_rows[] = {
    {"Boot method", HW_CHOICE, {.choices = {boot_methods, 2}}},
    {"ROM source", HW_IMAGE, {.placeholder = "Select the BeBox ROM folder"}},
    {"Default boot target", HW_CHOICE, {.choices = {boot_targets, 2}}},
    {"One-time boot", HW_CHOICE, {.choices = {boot_trial, 1}}},
    {"Next cold start", HW_CHOICE, {.choices = {boot_discard, 1}}},
};
static const struct hardware_row_spec general_rows[HOST_GENERAL_ROWS] = {
    [HOST_GENERAL_NAME] = {"Name", HW_TEXT, {.placeholder = "Enter an instance name"}},
    [HOST_GENERAL_ICON] = {"Icon", HW_CHOICE, {.placeholder = NULL}},
};
static const char *const instance_icon_labels[BEBOX_ICON_COUNT] = {
    [BEBOX_ICON_AUTOMATIC] = "Automatic", [BEBOX_ICON_PPC_603] = "PPC 603",
    [BEBOX_ICON_PPC_603E] = "PPC 603e", [BEBOX_ICON_HOBBIT] = "Hobbit",
    [BEBOX_ICON_BE_RED_BLUE] = "Be Red / Blue", [BEBOX_ICON_CRT] = "CRT",
    [BEBOX_ICON_TOWER] = "Tower", [BEBOX_ICON_TERMINAL] = "Terminal",
    [BEBOX_ICON_FLOPPY] = "Floppy Disk", [BEBOX_ICON_DRIVE_STACK] = "Drive Stack",
    [BEBOX_ICON_CIRCUIT_BOARD] = "Circuit Board", [BEBOX_ICON_DUAL_CORE] = "Dual Processor",
    [BEBOX_ICON_NETWORK] = "Network Jack", [BEBOX_ICON_SIGNAL] = "Signal",
    [BEBOX_ICON_ARCHIVE] = "Archive Box", [BEBOX_ICON_MOSAIC] = "Color Tiles",
    [BEBOX_ICON_CLASSIC] = "Classic",
};

static const struct hardware_row_spec machine_rows[HOST_MACHINE_ROWS] = {
    [HOST_MACHINE_RAM] = {"Memory", HW_STEPPER, {.placeholder = NULL}},
    [HOST_MACHINE_CPU] = {"CPU", HW_CHOICE, {.choices = {processors, HOST_CPU_COUNT}}},
    [HOST_MACHINE_DISPLAY] = {"Display adapter", HW_CHOICE, {.choices = {display_adapters, BEBOX_DISPLAY_COUNT}}},
    [HOST_MACHINE_VOODOO] = {"Voodoo accelerator", HW_CHOICE, {.choices = {voodoo_modes, BEBOX_VOODOO_MODE_COUNT}}},
    [HOST_MACHINE_STOPONPANIC] = {"Stop on guest panic", HW_CHOICE, {.choices = {hardware_on_off, 2}}},
};
static const struct hardware_row_spec disk_rows[] = {
    {"IDE 0", HW_IMAGE, {.placeholder = "No disk image"}},
    {"IDE 1", HW_IMAGE, {.placeholder = "No disk image"}},
    {"System disk / SCSI 0", HW_IMAGE, {.placeholder = "No disk image"}},
    {"SCSI 1", HW_IMAGE, {.placeholder = "No disk image"}},
    {"SCSI 2", HW_IMAGE, {.placeholder = "No disk image"}},
    {"SCSI 3", HW_IMAGE, {.placeholder = "No image mounted"}},
    {"SCSI 4", HW_IMAGE, {.placeholder = "No disk image"}},
    {"SCSI 5", HW_IMAGE, {.placeholder = "No disk image"}},
    {"SCSI 6", HW_IMAGE, {.placeholder = "No disk image"}},
};
static const char *const network_modes[] = {"Off", "NAT", "TAP / UDP"};
static const char *const configure_connection[] = {"Configure..."};
static const char *const change_rule[] = {"Previous", "Next", "Add", "Remove"};
static const char *const protocols[] = {"TCP", "UDP"};
static const char *const serial_modes[] = {"Inherit", "Off", "PTY", "File", "Device", "Listen", "Connect"};
static const struct hardware_row_spec connection_rows[HOST_CONNECTION_ROWS] = {
    [HOST_NET_MODE] = {"NE2000 network", HW_CHOICE, {.choices = {network_modes, 3}}},
    [HOST_NET_ENDPOINT] = {"TAP or UDP endpoint", HW_TEXT, {.placeholder = "Default backend"}},
    [HOST_NET_FORWARDS] = {"Port forwarding", HW_CHOICE, {.choices = {configure_connection, 1}}},
    [HOST_CONNECTION_SERIAL_1] = {"Serial port 1", HW_CHOICE, {.choices = {configure_connection, 1}}},
    [HOST_CONNECTION_SERIAL_2] = {"Serial port 2", HW_CHOICE, {.choices = {configure_connection, 1}}},
    [HOST_CONNECTION_SERIAL_3] = {"Serial port 3", HW_CHOICE, {.choices = {configure_connection, 1}}},
    [HOST_CONNECTION_SERIAL_4] = {"Serial port 4", HW_CHOICE, {.choices = {configure_connection, 1}}},
    [HOST_CONNECTION_GAMEPORTS] = {"Game ports", HW_TEXT, {.placeholder = "SDL device indices, e.g. 0,1,-,-"}},
};
static const struct hardware_row_spec forward_rows[] = {
    {"Rule", HW_CHOICE, {.choices = {change_rule, 4}}},
    {"Protocol", HW_CHOICE, {.choices = {protocols, 2}}},
    {"Bind address", HW_TEXT, {.placeholder = "127.0.0.1"}},
    {"Host port", HW_TEXT, {.placeholder = "1 through 65535"}},
    {"Guest port", HW_TEXT, {.placeholder = "1 through 65535"}},
};
static const struct hardware_row_spec serial_form_rows[] = {
    {"Backend", HW_CHOICE, {.choices = {serial_modes, PLAT_SERIAL_MODES}}},
    {"File or device path", HW_TEXT, {.placeholder = "Enter path"}},
    {"IPv4 address", HW_TEXT, {.placeholder = "127.0.0.1"}},
    {"TCP port", HW_TEXT, {.placeholder = "1 through 65535"}},
};
static const struct hardware_row_spec media_rows[HOST_MEDIA_ROWS] = {
    [HOST_MEDIA_FLOPPY] = {"Floppy image", HW_IMAGE, {.placeholder = "No floppy image"}},
    [HOST_MEDIA_CDIDE] = {"IDE CD image", HW_IMAGE, {.placeholder = "No CD image"}},
    [HOST_MEDIA_CDOFFSET] = {"CD image offset", HW_STEPPER, {.placeholder = NULL}},
    [HOST_MEDIA_SHARE] = {"Shared folder", HW_IMAGE, {.placeholder = "No shared folder"}},
    [HOST_MEDIA_SHAREFREE] = {"Shared disk space", HW_STEPPER, {.placeholder = NULL}},
    [HOST_MEDIA_SLOWIDE] = {"Slow IDE timing", HW_CHOICE, {.choices = {hardware_on_off, 2}}},
};
static const struct hardware_row_spec runtime_rows[] = {
    {"Emulation speed", HW_CHOICE, {.choices = {runtime_speeds, 2}}},
    {"Sound output", HW_CHOICE, {.choices = {hardware_on_off, 2}}},
    {"Volume", HW_STEPPER, {.placeholder = NULL}},
    {"Apply runtime to", HW_CHOICE, {.choices = {runtime_scope, 2}}},
};

static const char *const sizing_labels[] = {"Fit to Window", "Integer", "Original 1x"};
static const char *const filter_labels[] = {"Automatic", "Nearest", "Linear"};
static const struct hardware_row_spec display_rows[] = {
    [HOST_DISPLAY_SIZING] = {"Sizing", HW_CHOICE, {.choices = {sizing_labels, VIDEO_SIZING_COUNT}}},
    [HOST_DISPLAY_FILTER] = {"Fit filter", HW_CHOICE, {.choices = {filter_labels, VIDEO_FILTER_COUNT}}},
};

static const struct {
    const char *title;
    const struct hardware_row_spec *rows;
    unsigned count;
} hardware_pages[HOST_HARDWARE_SERIAL_FORM + 1] = {
    [HOST_HARDWARE_GENERAL] = {"General", general_rows, HOST_GENERAL_ROWS},
    [HOST_HARDWARE_DISPLAY] = {"Display", display_rows, HOST_DISPLAY_ROWS},
    [HOST_HARDWARE_RUNTIME] = {"Runtime", runtime_rows, sizeof runtime_rows / sizeof runtime_rows[0]},
    [HOST_HARDWARE_MACHINE] = {"Hardware", machine_rows, HOST_MACHINE_ROWS},
    [HOST_HARDWARE_BOOT] = {"Boot", boot_rows, sizeof boot_rows / sizeof boot_rows[0]},
    [HOST_HARDWARE_DISKS] = {"Disks", disk_rows, sizeof disk_rows / sizeof disk_rows[0]},
    [HOST_HARDWARE_MEDIA] = {"Media & Sharing", media_rows, HOST_MEDIA_ROWS},
    [HOST_HARDWARE_CONNECTIONS] = {"Connections", connection_rows, HOST_CONNECTION_ROWS},
    [HOST_HARDWARE_FORWARD_FORM] = {"NAT Port Forwarding", forward_rows, sizeof forward_rows / sizeof forward_rows[0]},
    [HOST_HARDWARE_SERIAL_FORM] = {"Serial Backend", serial_form_rows, sizeof serial_form_rows / sizeof serial_form_rows[0]},
};

unsigned host_hardware_rows(host_hardware_page page)
{
    return (unsigned)page <= HOST_HARDWARE_SERIAL_FORM ? hardware_pages[page].count : 0;
}

static unsigned hardware_footer_position(host_hardware_page page)
{
    (void)page;
    return HW_ROW_TOP + HW_ROW_STEP * (sizeof disk_rows / sizeof disk_rows[0]) + 38;
}

unsigned host_hardware_height(host_hardware_page page)
{
    return hardware_footer_position(page) + HW_FOOTER_HEIGHT;
}

static struct settings_box hardware_button_box(host_hardware_page page, int apply)
{
    const unsigned y = hardware_footer_position(page) + 8;
    return apply ? (struct settings_box){HW_RIGHT - 176, y, 176, 28} :
                   (struct settings_box){HW_RIGHT - 264, y, 80, 28};
}

int host_hardware_page_available(host_hardware_page page, host_settings_mode mode, int has_appearance)
{
    if (page == HOST_HARDWARE_GENERAL) return has_appearance;
    if (page == HOST_HARDWARE_DISPLAY) return 1;
    if (mode == HOST_SETTINGS_APPEARANCE_ONLY) return 0;
    if (mode == HOST_SETTINGS_SUSPENDED) return page == HOST_HARDWARE_RUNTIME;
    if (mode == HOST_SETTINGS_RUNNING) return page >= HOST_HARDWARE_MACHINE && page < HOST_HARDWARE_PAGES && page != HOST_HARDWARE_BOOT;
    return (unsigned)page < HOST_HARDWARE_PAGES;
}

static struct settings_box hardware_nav_box(host_hardware_page page, host_settings_mode mode, int has_appearance)
{
    unsigned row = 0;
    for (host_hardware_page previous = HOST_HARDWARE_GENERAL; previous < page; ++previous)
        row += host_hardware_page_available(previous, mode, has_appearance);
    const unsigned gap = page >= HOST_HARDWARE_MACHINE ? HW_NAV_GROUP_GAP : 0;
    return (struct settings_box){8, HW_NAV_TOP + row * HW_NAV_HEIGHT + gap,
                                 HW_SIDEBAR - 16, HW_NAV_HEIGHT - 3};
}

static struct settings_box general_icon_box(unsigned icon)
{
    const unsigned column = icon % HOST_GENERAL_ICON_COLUMNS;
    const unsigned row = icon / HOST_GENERAL_ICON_COLUMNS;
    const unsigned width = (HW_RIGHT - HW_CONTENT_X) / HOST_GENERAL_ICON_COLUMNS;
    return (struct settings_box){HW_CONTENT_X + column * width, 141 + row * 62, width - 4, 58};
}

static struct settings_box hardware_value_box(unsigned row)
{
    return (struct settings_box){HW_VALUE_X, HW_ROW_TOP + row * HW_ROW_STEP,
                                 HW_RIGHT - HW_VALUE_X, HW_ROW_HEIGHT};
}

static struct settings_box hardware_edge_box(struct settings_box box, unsigned width, int right)
{
    return (struct settings_box){right ? box.x + box.w - width : box.x, box.y, width, box.h};
}

static struct settings_box hardware_clear_box(struct settings_box box, int browse)
{
    if (browse) box.w -= HW_BROWSE_WIDTH;
    return hardware_edge_box(box, HW_CLEAR_WIDTH, 1);
}

int host_hardware_field_has_browser(host_hardware_page page, unsigned row)
{
    return row < host_hardware_rows(page) && hardware_pages[page].rows[row].control == HW_IMAGE;
}

int host_hardware_tab_hit(int x, int y, host_settings_mode mode, int has_appearance)
{
    for (host_hardware_page page = HOST_HARDWARE_GENERAL; page < HOST_HARDWARE_PAGES; ++page)
        if (host_hardware_page_available(page, mode, has_appearance) &&
            settings_contains(hardware_nav_box(page, mode, has_appearance), x, y)) return (int)page;
    return -1;
}

int host_hardware_row_enabled(host_hardware_page page, unsigned row, int hobbit)
{
    if (!hobbit) return 1;
    if (page == HOST_HARDWARE_MACHINE)
        return row != HOST_MACHINE_CPU && row != HOST_MACHINE_DISPLAY && row != HOST_MACHINE_VOODOO;
    if (page == HOST_HARDWARE_BOOT) return row >= HOST_BOOT_TARGET;
    if (page == HOST_HARDWARE_RUNTIME) return row != HOST_LIVE_SOUND && row != HOST_LIVE_VOLUME;
    if (page == HOST_HARDWARE_DISKS) return row >= 2;
    if (page == HOST_HARDWARE_CONNECTIONS)
        return row == HOST_CONNECTION_SERIAL_1 || row == HOST_CONNECTION_SERIAL_2 ||
               row >= HOST_CONNECTION_ROWS;
    if (page == HOST_HARDWARE_MEDIA)
        return row == HOST_MEDIA_FLOPPY || row >= HOST_MEDIA_ROWS;
    return 1;
}

int host_hardware_row_visible(host_hardware_page page, unsigned row, host_settings_mode mode, int pending)
{
    if (page == HOST_HARDWARE_BOOT && row == HOST_BOOT_DISCARD) return pending;
    if (page == HOST_HARDWARE_BOOT && row == HOST_BOOT_TRY) return mode == HOST_SETTINGS_STOPPED;
    if (page == HOST_HARDWARE_RUNTIME && row == HOST_RUNTIME_SCOPE) return mode == HOST_SETTINGS_SESSION;
    return 1;
}

static unsigned hardware_choice_count(host_hardware_page page, unsigned row, host_settings_mode mode)
{
    (void)mode;
    if (page == HOST_HARDWARE_MACHINE && row == HOST_MACHINE_CPU)
        return HOST_CPU_HOBBIT; /* Only the two PowerPC choices. */
    return hardware_pages[page].rows[row].data.choices.count;
}

/* For a row, choice is a segment index, 0/1 for a stepper's minus/plus,
 * or 1 for Clear and 2 for Browse. A value of -1 just focuses the row. */
int host_hardware_control_hit(host_hardware_page page, host_settings_mode mode, int hobbit,
                              int pending, int x, int y, int *choice)
{
    *choice = -1;
    const unsigned rows = host_hardware_rows(page);
    if (!rows) return -1;
    if (settings_contains(hardware_button_box(page, 0), x, y)) return (int)rows + 1;
    if (settings_contains(hardware_button_box(page, 1), x, y)) return (int)rows;

    if (page == HOST_HARDWARE_GENERAL) {
        for (unsigned icon = 0; icon < BEBOX_ICON_COUNT; ++icon) {
            if (!settings_contains(general_icon_box(icon), x, y)) continue;
            *choice = (int)icon;
            return HOST_GENERAL_ICON;
        }
    }
    const unsigned fields = page == HOST_HARDWARE_GENERAL ? 1 : rows;
    for (unsigned i = 0; i < fields; ++i) {
        const struct settings_box box = hardware_value_box(i);
        if (!settings_contains(box, x, y) || !host_hardware_row_enabled(page, i, hobbit) ||
            !host_hardware_row_visible(page, i, mode, pending)) continue;
        const struct hardware_row_spec *row = &hardware_pages[page].rows[i];
        switch (row->control) {
        case HW_CHOICE: {
            const unsigned count = hardware_choice_count(page, i, mode);
            for (unsigned j = 0; j < count; ++j)
                if (settings_contains(settings_segment(box, j, count), x, y))
                    *choice = (int)j;
            break;
        }
        case HW_STEPPER:
            if (settings_contains(hardware_edge_box(box, HW_STEPPER_WIDTH, 0), x, y)) *choice = 0;
            if (settings_contains(hardware_edge_box(box, HW_STEPPER_WIDTH, 1), x, y)) *choice = 1;
            break;
        case HW_TEXT:
        case HW_IMAGE: {
            const int browse = row->control == HW_IMAGE;
            if (browse && settings_contains(hardware_edge_box(box, HW_BROWSE_WIDTH, 1), x, y)) *choice = 2;
            else if (settings_contains(hardware_clear_box(box, browse), x, y)) *choice = 1;
            break;
        }
        }
        return (int)i;
    }
    return -1;
}

static void hardware_stepper(struct panel p, struct settings_box box, const char *value, int focused)
{
    settings_frame(p, box, dialog_surface, focused ? dialog_accent : dialog_border);
    for (int i = 0; i < 2; ++i) {
        const struct settings_box edge = hardware_edge_box(box, HW_STEPPER_WIDTH, i);
        rectangle(p, edge.x + 1, edge.y + 1, edge.w - 2, edge.h - 2, dialog_control);
        rectangle(p, i ? edge.x : edge.x + edge.w - 1, edge.y + 1, 1, edge.h - 2, dialog_border);
        settings_centered(p, edge, i ? "+" : "-", dialog_ink);
    }
    settings_centered(p, box, value, dialog_ink);
}

/* Keep the caret visible and reserve room for the leading ellipsis when scrolled. */
static size_t hardware_path_start(const char *value, size_t caret, unsigned *room, unsigned *x)
{
    size_t start = path_view_start(value, caret, *room);
    if (start) {
        const unsigned ellipsis = text_width("...");
        *room -= ellipsis;
        *x += ellipsis;
        start = path_view_start(value, caret, *room);
    }
    return start;
}

static unsigned hardware_path_room(struct settings_box box, int browse)
{
    return hardware_clear_box(box, browse).x - box.x - 2 * HW_FIELD_PAD;
}

size_t host_hardware_path_caret_at(host_hardware_page page, unsigned row, const char *value,
                                  host_path_edit edit, int x)
{
    const struct settings_box box = hardware_value_box(row);
    unsigned room = hardware_path_room(box, host_hardware_field_has_browser(page, row));
    unsigned left = box.x + HW_FIELD_PAD;
    const size_t start = hardware_path_start(value, edit.caret, &room, &left);
    size_t caret = start;
    if (x <= (int)left) return caret;

    unsigned before = 0;
    while (value[caret]) {
        const size_t next = dialog_next_char(value, caret);
        const unsigned after = path_span_width(value, start, next);
        if (after >= room || (unsigned)x - left < before + (after - before) / 2) break;
        before = after;
        caret = next;
    }
    return caret;
}

static void hardware_field_action(struct panel p, struct settings_box box, const char *label)
{
    rectangle(p, box.x + 1, box.y + 1, box.w - 2, box.h - 2, dialog_control);
    rectangle(p, box.x, box.y + 1, 1, box.h - 2, dialog_border);
    settings_centered(p, box, label, dialog_ink);
}

static void hardware_path(struct panel p, struct settings_box box, const char *value,
                          const char *placeholder, host_path_edit edit, int focused, int browse)
{
    settings_frame(p, box, dialog_surface, focused ? dialog_accent : dialog_border);
    const unsigned y = settings_text_y(box);
    const unsigned left = box.x + HW_FIELD_PAD;
    unsigned x = left, room = hardware_path_room(box, browse);
    const size_t length = strlen(value);
    if (!focused || edit.caret > length) edit = (host_path_edit){length, 0};
    const size_t start = hardware_path_start(value, edit.caret, &room, &x);

    if (*value) {
        size_t end = start;
        while (value[end]) {
            const size_t next = dialog_next_char(value, end);
            if (path_span_width(value, start, next) >= room) break;
            end = next;
        }
        if (focused && edit.all_selected)
            rectangle(p, left, y, x - left + path_span_width(value, start, end), SETTINGS_TEXT_HEIGHT,
                      dialog_selected);
        if (start) text(p, left, y, "...", dialog_muted);
        struct panel clipped = p;
        clipped.width = x + path_span_width(value, start, end);
        text(clipped, x, y, value + start, dialog_ink);
        hardware_field_action(p, hardware_clear_box(box, browse), "Clear");
    } else {
        text(p, x + (focused ? 4 : 0), y, placeholder, dialog_muted);
    }
    if (focused && !edit.all_selected)
        rectangle(p, x + path_span_width(value, start, edit.caret), y + 2, 1, 12, dialog_accent);
    if (browse)
        hardware_field_action(p, hardware_edge_box(box, HW_BROWSE_WIDTH, 1), "Browse...");
}

static void hardware_navigation(struct panel p, host_hardware_page page, host_settings_mode mode,
                               int has_appearance)
{
    rectangle(p, 0, 0, HW_SIDEBAR, hardware_footer_position(page), dialog_surface);
    rectangle(p, HW_SIDEBAR - 1, 0, 1, hardware_footer_position(page), dialog_border);
    if (host_hardware_page_available(HOST_HARDWARE_MACHINE, mode, has_appearance)) {
        const struct settings_box first_hardware = hardware_nav_box(HOST_HARDWARE_MACHINE, mode, has_appearance);
        rectangle(p, 12, first_hardware.y - 8, HW_SIDEBAR - 24, 1, dialog_border);
    }
    for (host_hardware_page i = HOST_HARDWARE_GENERAL; i < HOST_HARDWARE_PAGES; ++i) {
        if (!host_hardware_page_available(i, mode, has_appearance)) continue;
        const struct settings_box box = hardware_nav_box(i, mode, has_appearance);
        if (i == (unsigned)page) {
            settings_fill(p, box, dialog_selected);
            rectangle(p, box.x, box.y, 2, box.h, dialog_accent);
        }
        text(p, box.x + 12, settings_text_y(box), hardware_pages[i].title,
             i == page ? dialog_ink : dialog_muted);
    }
}

static void general_draw_fields(struct panel p, const host_instance_appearance *appearance,
                                unsigned selected, host_path_edit edit)
{
    const struct settings_box name = hardware_value_box(HOST_GENERAL_NAME);
    text(p, HW_CONTENT_X, settings_text_y(name), general_rows[HOST_GENERAL_NAME].name, dialog_ink);
    hardware_path(p, name, appearance->name, general_rows[HOST_GENERAL_NAME].data.placeholder,
                  edit, selected == HOST_GENERAL_NAME, 0);
    text(p, HW_CONTENT_X, 117, general_rows[HOST_GENERAL_ICON].name, dialog_ink);
    for (unsigned icon = 0; icon < BEBOX_ICON_COUNT; ++icon) {
        const struct settings_box box = general_icon_box(icon);
        const int chosen = icon == (unsigned)appearance->icon;
        settings_frame(p, box, chosen ? dialog_selected : dialog_surface,
                       chosen ? dialog_accent : dialog_border);
        if (chosen && selected == HOST_GENERAL_ICON)
            rectangle(p, box.x + 1, box.y + 1, box.w - 2, 1, dialog_accent);
        draw_instance_icon(p, box.x + (box.w - INSTANCE_ICON_SIZE) / 2, box.y + 5,
                           (bebox_instance_icon)icon, appearance->hobbit, appearance->cpu_603e);
        settings_centered(p, (struct settings_box){box.x, box.y + 32, box.w, 22},
                          instance_icon_labels[icon], chosen ? dialog_ink : dialog_muted);
    }
}

void host_hardware_draw(host_ui_canvas canvas, const bebox_hardware_settings *settings,
                        const bebox_live_settings *runtime, host_settings_mode mode,
                        host_hardware_page page, unsigned selected, host_path_edit edit, const char *error,
                        int pending, int save_runtime, const host_connection_form *connection,
                        const host_instance_appearance *appearance, const video_preferences *display)
{
    const struct panel p = {canvas.pixels, canvas.stride, HOST_HARDWARE_WIDTH,
                            host_hardware_height(page), canvas.scale};
    const unsigned rows = host_hardware_rows(page);
    rectangle(p, 0, 0, p.width, p.height, dialog_bg);
    if (!rows) return;
    hardware_navigation(p, page >= HOST_HARDWARE_PAGES ? HOST_HARDWARE_CONNECTIONS : page,
                        mode, appearance != NULL);
    const struct settings_box cancel = hardware_button_box(page, 0);
    heading(p, HW_CONTENT_X, 20, hardware_pages[page].title, dialog_ink);
    if (page == HOST_HARDWARE_GENERAL) {
        general_draw_fields(p, appearance, selected, edit);
        goto footer;
    }
    char subtitle[64] = "";
    if (page == HOST_HARDWARE_FORWARD_FORM) {
        if (connection->count)
            snprintf(subtitle, sizeof subtitle, "Rule %u of %u", connection->index + 1, connection->count);
        else
            snprintf(subtitle, sizeof subtitle, "No forwarding rules.");
    }
    else if (page == HOST_HARDWARE_SERIAL_FORM)
        snprintf(subtitle, sizeof subtitle, "Serial port %u", connection->index + 1);
    if (page == HOST_HARDWARE_DISPLAY)
        text(p, HW_CONTENT_X, 43, "Scaling and filtering in the host window", dialog_muted);
    else if (*subtitle)
        text(p, HW_CONTENT_X, 43, subtitle, dialog_muted);
    else if (page == HOST_HARDWARE_MACHINE)
        text(p, HW_CONTENT_X, 43, settings->hobbit ? "AT&T Hobbit" : "PowerPC BeBox", dialog_muted);

    char memory[16], offset[40], free_space[32], volume[12];
    snprintf(memory, sizeof memory, "%u MB", settings->ram_mb);
    snprintf(offset, sizeof offset, "%u sectors (512 bytes each)", settings->cdoffset);
    snprintf(free_space, sizeof free_space, "%u MB", settings->sharefree);
    if (runtime) snprintf(volume, sizeof volume, "%d%%", runtime->volume);

    for (unsigned i = 0; i < rows; ++i) {
        if (!host_hardware_row_visible(page, i, mode, pending)) continue;
        if (page == HOST_HARDWARE_CONNECTIONS &&
            ((i == HOST_NET_ENDPOINT && (!settings->net || settings->nat)) ||
             (i == HOST_NET_FORWARDS && !settings->nat))) continue;
        if (page == HOST_HARDWARE_SERIAL_FORM && i &&
            (i == 1 ? connection->type != PLAT_SERIAL_FILE && connection->type != PLAT_SERIAL_DEVICE :
             connection->type < PLAT_SERIAL_TCP_LISTEN)) continue;
        if (page == HOST_HARDWARE_FORWARD_FORM && i && !connection->count) continue;
        const struct hardware_row_spec *row = &hardware_pages[page].rows[i];
        const struct settings_box box = hardware_value_box(i);
        const int focused = i == selected;
        const char *value = "";
        unsigned choice = 0;

        if (!host_hardware_row_enabled(page, i, settings->hobbit)) {
            text(p, HW_CONTENT_X, settings_text_y(box), row->name, dialog_muted);
            settings_frame(p, box, dialog_surface, dialog_border);
            settings_centered(p, box, page == HOST_HARDWARE_MACHINE && i == HOST_MACHINE_DISPLAY ? "Determined by the Hobbit model"
                                                               : "PowerPC only", dialog_muted);
            continue;
        }

        switch (page) {
        case HOST_HARDWARE_BOOT:
            if (i == HOST_BOOT_METHOD) choice = settings->boot == BEBOX_BOOT_ROM;
            if (i == HOST_BOOT_ROM_SOURCE)
                value = *settings->romdump && !focused ? settings->romdump : settings->rom;
            if (i == HOST_BOOT_TARGET) choice = settings->boot_disk_only;
            break;
        case HOST_HARDWARE_MACHINE: {
            const unsigned choices[HOST_MACHINE_ROWS] = {
                [HOST_MACHINE_CPU] = settings->hobbit ? HOST_CPU_HOBBIT : settings->cpu_603e ? HOST_CPU_603E : HOST_CPU_603,
                [HOST_MACHINE_DISPLAY] = settings->s3 ? 2u : settings->bbvideo != 0,
                [HOST_MACHINE_VOODOO] = (unsigned)settings->voodoo_tmu_count,
                [HOST_MACHINE_STOPONPANIC] = settings->stoponpanic != 0,
            };
            value = memory;
            choice = choices[i];
            break;
        }
        case HOST_HARDWARE_DISKS:
            value = i < 2 ? settings->hd[i] : settings->scsi[i - 2];
            break;
        case HOST_HARDWARE_CONNECTIONS:
            if (i == HOST_NET_MODE) choice = settings->nat ? HOST_NET_NAT :
                                            settings->net ? HOST_NET_BRIDGE : HOST_NET_OFF;
            if (i == HOST_NET_ENDPOINT) value = settings->tap;
            if (i == HOST_CONNECTION_GAMEPORTS) value = settings->joystick;
            break;
        case HOST_HARDWARE_FORWARD_FORM:
            if (i == 1) choice = connection->type;
            if (i == 2) value = connection->address;
            if (i == 3) value = connection->port;
            if (i == 4) value = connection->guest;
            break;
        case HOST_HARDWARE_SERIAL_FORM:
            if (i == 0) choice = connection->type;
            if (i == 1) value = connection->path;
            if (i == 2) value = connection->address;
            if (i == 3) value = connection->port;
            break;
        case HOST_HARDWARE_DISPLAY:
            choice = i == HOST_DISPLAY_SIZING ? display->sizing : display->filter;
            break;
        case HOST_HARDWARE_RUNTIME:
            if (i == HOST_LIVE_SPEED) choice = runtime->fast != 0;
            else if (i == HOST_LIVE_SOUND) choice = runtime->sound != 0;
            else if (i == HOST_LIVE_VOLUME) value = volume;
            else choice = save_runtime != 0;
            break;
        case HOST_HARDWARE_MEDIA: {
            const char *const values[HOST_MEDIA_ROWS] = {
                [HOST_MEDIA_CDIDE] = settings->cdide,
                [HOST_MEDIA_FLOPPY] = settings->floppy,
                [HOST_MEDIA_CDOFFSET] = offset,
                [HOST_MEDIA_SHARE] = settings->share,
                [HOST_MEDIA_SHAREFREE] = settings->sharefree ? free_space : "Default (256 MB)",
            };
            const unsigned choices[HOST_MEDIA_ROWS] = {
                [HOST_MEDIA_SLOWIDE] = settings->slowide != 0,
            };
            value = values[i];
            choice = choices[i];
            break;
        }
        default:
            break;
        }

        text(p, HW_CONTENT_X, settings_text_y(box), row->name, focused ? dialog_accent : dialog_ink);
        const int serial = page == HOST_HARDWARE_CONNECTIONS &&
            i >= HOST_CONNECTION_SERIAL_1 && i <= HOST_CONNECTION_SERIAL_4;
        switch (row->control) {
        case HW_CHOICE:
            settings_segments(p, box, row->data.choices.labels, hardware_choice_count(page, i, mode),
                              (page == HOST_HARDWARE_FORWARD_FORM && i == 0) ||
                              serial || (page == HOST_HARDWARE_CONNECTIONS && i == HOST_NET_FORWARDS)
                              ? UINT32_MAX : choice, focused);
            if (serial) {
                plat_serial_fields backend;
                const char *status = plat_serial_read_fields(
                    settings->serial_port[i - HOST_CONNECTION_SERIAL_1], &backend) == 0 ?
                    serial_modes[backend.mode] : "Invalid configuration";
                struct panel label = p;
                label.width = box.x - 8;
                text(label, HW_CONTENT_X + 101, settings_text_y(box), status, dialog_muted);
            }
            break;
        case HW_STEPPER:
            hardware_stepper(p, box, value, focused);
            break;
        case HW_TEXT:
        case HW_IMAGE:
            hardware_path(p, box, value, row->data.placeholder, edit, focused, row->control == HW_IMAGE);
            break;
        }
    }

footer:
    settings_footer(p, hardware_footer_position(page));
    settings_button(p, cancel, "Cancel", 0, selected == rows + 1);
    settings_button(p, hardware_button_box(page, 1),
                    (page == HOST_HARDWARE_GENERAL || page == HOST_HARDWARE_DISPLAY) ? "Save" : page >= HOST_HARDWARE_PAGES ? "Done" :
                    mode == HOST_SETTINGS_RUNNING ? "Apply and restart" :
                    mode == HOST_SETTINGS_SESSION ? (page == HOST_HARDWARE_RUNTIME ? "Apply" : "Save for Cold Start") :
                    "Save", 1, selected == rows);
    if (error && *error) {
        struct panel copy = p;
        copy.width = HW_RIGHT;
        text(copy, HW_CONTENT_X, hardware_footer_position(page) - 23, error, dialog_error);
    } else if (page == HOST_HARDWARE_DISPLAY) {
        text(p, HW_CONTENT_X, 155, "Integer and Original use nearest sampling when they fit.", dialog_muted);
        text(p, HW_CONTENT_X, 175, "If 1x is too large, the display temporarily uses Fit.", dialog_muted);
    } else if (mode == HOST_SETTINGS_SUSPENDED && page != HOST_HARDWARE_GENERAL) {
        text(p, HW_CONTENT_X, settings_text_y(cancel), "Hardware is locked while suspended.", dialog_muted);
    } else if (mode == HOST_SETTINGS_SESSION && page != HOST_HARDWARE_RUNTIME && page != HOST_HARDWARE_GENERAL) {
        text(p, HW_CONTENT_X, hardware_footer_position(page) - 23,
             "Hardware changes apply the next time you start from power off.", dialog_muted);
    }
}
