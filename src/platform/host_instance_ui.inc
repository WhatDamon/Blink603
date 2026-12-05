enum {
    MANAGER_MARGIN = 12, MANAGER_TOOLBAR = 46, MANAGER_SIDEBAR = 230,
    MANAGER_SEARCH_Y = 56, MANAGER_LIST_Y = 94, MANAGER_ROW_HEIGHT = 40,
    MANAGER_STATUS_HEIGHT = 24, MANAGER_BUTTON_HEIGHT = 28,
    MANAGER_NAME_FIELD_Y = 42, MANAGER_NAME_BUTTON_Y = 110,
    MANAGER_LIBRARY_X = 6, MANAGER_LIBRARY_WIDTH = 350,
    MANAGER_MENU_WIDTH = 170, MANAGER_MENU_ITEM_HEIGHT = 26, MANAGER_MENU_INSET = 4,
    MANAGER_DETAIL_X = MANAGER_SIDEBAR + 18, MANAGER_DETAIL_ACTION_Y = 93,
    MANAGER_DETAIL_SHIFT = 36, MANAGER_LIST_ICON_SIZE = 26,
    MANAGER_ICON_MORE = -4, MANAGER_ICON_MENU = -3, MANAGER_ICON_NONE = -2, MANAGER_ICON_ADD = -1
};

static const struct settings_box manager_new = {12, 9, 76, MANAGER_BUTTON_HEIGHT};
static const struct settings_box manager_start = {
    MANAGER_DETAIL_X, MANAGER_DETAIL_ACTION_Y, 94, MANAGER_BUTTON_HEIGHT
};
static const struct settings_box manager_settings = {
    MANAGER_DETAIL_X + 102, MANAGER_DETAIL_ACTION_Y, 106, MANAGER_BUTTON_HEIGHT
};
static const struct settings_box manager_more = {
    MANAGER_DETAIL_X + 216, MANAGER_DETAIL_ACTION_Y, 36, MANAGER_BUTTON_HEIGHT
};
static const struct settings_box manager_startup_log = {
    MANAGER_DETAIL_X, 203, 114, MANAGER_BUTTON_HEIGHT
};
static const struct settings_box manager_startup_boot = {
    MANAGER_DETAIL_X + 122, 203, 126, MANAGER_BUTTON_HEIGHT
};
static const struct settings_box manager_search = {12, MANAGER_SEARCH_Y, 206, 28};

struct manager_menu_item {
    int action;
    const char *label;
};

static const struct manager_menu_item manager_library_items[] = {
    {HOST_MANAGER_LIBRARY, "Choose library..."}, {0, NULL}
};
static const struct manager_menu_item manager_app_items[] = {
    {HOST_MANAGER_PREFERENCES, "Preferences..."}, {HOST_MANAGER_ABOUT, "About Blink603"}, {0, NULL}
};
static const struct manager_menu_item manager_instance_items[] = {
    {HOST_MANAGER_RENAME, "Rename..."}, {HOST_MANAGER_FOLDER, "Open instance folder"},
    {HOST_MANAGER_ADD_CD, "Add CD drive"},
    {HOST_MANAGER_DELETE, "Delete..."}, {HOST_MANAGER_OPEN_LOG, "Open run log"},
    {HOST_MANAGER_BOOT_SETTINGS, "Boot Settings..."}, {0, NULL}
};

static const struct manager_menu_item *manager_menu_items(int menu)
{
    switch (menu) {
    case HOST_MANAGER_LIBRARY_MENU: return manager_library_items;
    case HOST_MANAGER_APP_MENU: return manager_app_items;
    case HOST_MANAGER_INSTANCE_MENU: return manager_instance_items;
    default: return NULL;
    }
}

int host_manager_menu_action(int menu, unsigned row)
{
    const struct manager_menu_item *item = manager_menu_items(menu);
    if (!item) return 0;
    while (row && item->action) { ++item; --row; }
    return item->action;
}

int host_manager_menu_enabled(int action, int running, int has_instance, int can_add_cd)
{
    switch (action) {
    case HOST_MANAGER_LIBRARY: return !running;
    case HOST_MANAGER_PREFERENCES:
    case HOST_MANAGER_ABOUT: return 1;
    case HOST_MANAGER_RENAME:
    case HOST_MANAGER_BOOT_SETTINGS:
    case HOST_MANAGER_DELETE: return has_instance && !running;
    case HOST_MANAGER_FOLDER:
    case HOST_MANAGER_OPEN_LOG: return has_instance;
    case HOST_MANAGER_ADD_CD: return has_instance && !running && can_add_cd;
    default: return 0;
    }
}

static struct settings_box manager_library_button(unsigned height)
{
    return (struct settings_box){MANAGER_LIBRARY_X, height - MANAGER_STATUS_HEIGHT + 1,
                                 76, MANAGER_STATUS_HEIGHT - 2};
}

static struct settings_box manager_app_button(unsigned width)
{
    return (struct settings_box){width - MANAGER_MARGIN - 78, 9, 78, MANAGER_BUTTON_HEIGHT};
}

static struct settings_box manager_menu_button(int menu, unsigned width, unsigned height)
{
    if (menu == HOST_MANAGER_APP_MENU) return manager_app_button(width);
    if (menu == HOST_MANAGER_INSTANCE_MENU) return manager_more;
    return manager_library_button(height);
}

static struct settings_box manager_menu_box(int menu, unsigned width, unsigned height)
{
    const struct settings_box button = manager_menu_button(menu, width, height);
    unsigned count = 0;
    while (host_manager_menu_action(menu, count)) ++count;
    const unsigned rows_height = count * MANAGER_MENU_ITEM_HEIGHT + 2 * MANAGER_MENU_INSET;
    if (menu == HOST_MANAGER_LIBRARY_MENU) {
        const unsigned menu_height = rows_height + 26;
        return (struct settings_box){button.x, height - MANAGER_STATUS_HEIGHT - menu_height,
                                     MANAGER_LIBRARY_WIDTH, menu_height};
    }
    return (struct settings_box){button.x + button.w - MANAGER_MENU_WIDTH, button.y + button.h + 4,
                                 MANAGER_MENU_WIDTH, rows_height};
}

static struct settings_box manager_menu_row(int menu, struct settings_box box, unsigned row)
{
    const unsigned header = menu == HOST_MANAGER_LIBRARY_MENU ? 26 : 0;
    return (struct settings_box){box.x + MANAGER_MENU_INSET,
                                 box.y + header + MANAGER_MENU_INSET + row * MANAGER_MENU_ITEM_HEIGHT,
                                 box.w - 2 * MANAGER_MENU_INSET, MANAGER_MENU_ITEM_HEIGHT};
}

static const struct settings_box manager_name_field = {
    MANAGER_MARGIN, MANAGER_NAME_FIELD_Y, HOST_MANAGER_NAME_WIDTH - 2 * MANAGER_MARGIN, 28,
};
static const struct settings_box manager_name_cancel = {
    HOST_MANAGER_NAME_WIDTH - 210, MANAGER_NAME_BUTTON_Y, 86, MANAGER_BUTTON_HEIGHT,
};
static const struct settings_box manager_name_save = {
    HOST_MANAGER_NAME_WIDTH - 116, MANAGER_NAME_BUTTON_Y, 104, MANAGER_BUTTON_HEIGHT,
};

unsigned host_manager_visible(unsigned height)
{
    return (height - MANAGER_STATUS_HEIGHT - MANAGER_LIST_Y) / MANAGER_ROW_HEIGHT;
}

int host_manager_menu_hit(int menu, unsigned width, unsigned height, int x, int y)
{
    const struct manager_menu_item *items = manager_menu_items(menu);
    if (!items) return 0;
    if (settings_contains(manager_menu_button(menu, width, height), x, y)) return menu;
    const struct settings_box box = manager_menu_box(menu, width, height);
    for (unsigned row = 0; items[row].action; ++row)
        if (settings_contains(manager_menu_row(menu, box, row), x, y))
            return items[row].action;
    return 0;
}

int host_manager_name_hit(int x, int y)
{
    if (settings_contains(manager_name_save, x, y)) return HOST_MANAGER_SAVE;
    if (settings_contains(manager_name_cancel, x, y)) return HOST_MANAGER_CANCEL;
    if (settings_contains(manager_name_field, x, y)) return HOST_MANAGER_NAME;
    return 0;
}

int host_manager_hit(unsigned width, unsigned height, int x, int y, unsigned *row, int has_startup_issue)
{
    if (settings_contains(manager_new, x, y)) return HOST_MANAGER_NEW;
    if (settings_contains(manager_start, x, y)) return HOST_MANAGER_START;
    if (settings_contains(manager_settings, x, y)) return HOST_MANAGER_SETTINGS;
    if (settings_contains(manager_more, x, y)) return HOST_MANAGER_INSTANCE_MENU;
    if (has_startup_issue && settings_contains(manager_startup_log, x, y)) return HOST_MANAGER_OPEN_LOG;
    if (has_startup_issue && settings_contains(manager_startup_boot, x, y)) return HOST_MANAGER_BOOT_SETTINGS;
    if (settings_contains(manager_app_button(width), x, y)) return HOST_MANAGER_APP_MENU;
    if (settings_contains(manager_search, x, y)) return HOST_MANAGER_SEARCH;
    if (settings_contains(manager_library_button(height), x, y)) return HOST_MANAGER_LIBRARY_MENU;
    if (dialog_hit(x, y, 0, MANAGER_LIST_Y,
                   MANAGER_SIDEBAR, host_manager_visible(height) * MANAGER_ROW_HEIGHT)) {
        *row = (unsigned)(y - MANAGER_LIST_Y) / MANAGER_ROW_HEIGHT;
        return HOST_MANAGER_LIST;
    }
    return 0;
}

static void manager_button(struct panel p, struct settings_box box, const char *label,
                           int icon, int primary, int enabled)
{
    const uint32_t fill = primary && enabled ? dialog_accent :
                          enabled ? dialog_control : dialog_surface;
    const uint32_t ink = primary && enabled ? dialog_bg : enabled ? dialog_ink : dialog_muted;
    dialog_box(p, box.x, box.y, box.w, box.h, primary && enabled ? dialog_accent : dialog_border, fill);
    const unsigned label_width = text_width(label);
    const unsigned icon_slot = icon == MANAGER_ICON_NONE ? 0 : TOOLBAR_ICON_SIZE + (*label ? 6 : 0);
    const unsigned x = box.x + (box.w - label_width - icon_slot) / 2;
    const unsigned icon_y = box.y + (box.h - TOOLBAR_ICON_SIZE) / 2;
    if (icon == MANAGER_ICON_ADD) {
        const unsigned center = TOOLBAR_ICON_SIZE / 2;
        rectangle(p, x + center - 5, icon_y + center - 1, 10, 2, ink);
        rectangle(p, x + center - 1, icon_y + center - 5, 2, 10, ink);
    } else if (icon == MANAGER_ICON_MORE) {
        for (unsigned i = 0; i < 3; ++i)
            rectangle(p, x + 2 + 4 * i, icon_y + 6, 2, 2, ink);
    } else if (icon == MANAGER_ICON_MENU) {
        for (unsigned i = 0; i < 3; ++i)
            rectangle(p, x + 2, icon_y + 2 + 4 * i, 10, 2, ink);
    } else if (icon != MANAGER_ICON_NONE) {
        draw_toolbar_icon(p, x, icon_y, (enum toolbar_icon)icon, ink);
    }
    text(p, x + icon_slot, box.y + (box.h - DESKTOP_TEXT_HEIGHT) / 2, label, ink);
}

static void manager_short_text(struct panel p, unsigned x, unsigned y, const char *value, uint32_t ink)
{
    if (x >= p.width) return;
    const unsigned room = p.width - x;
    if (text_width(value) <= room) {
        text(p, x, y, value, ink);
    } else if (room > text_width("...")) {
        const unsigned ellipsis = text_width("...");
        size_t end = 0;
        unsigned shown = 0;
        while (value[end]) {
            const size_t next = dialog_next_char(value, end);
            const unsigned advance = path_span_width(value, end, next);
            if (shown + advance + ellipsis > room) break;
            shown += advance;
            end = next;
        }
        struct panel clipped = p;
        clipped.width = x + shown;
        text(clipped, x, y, value, ink);
        text(p, x + shown, y, "...", ink);
    }
}

static void manager_edit_field(struct panel p, struct settings_box box, const char *value,
                               const char *placeholder, host_path_edit edit, int focused)
{
    dialog_box(p, box.x, box.y, box.w, box.h, focused ? dialog_accent : dialog_border, dialog_bg);
    const unsigned x = box.x + 8, room = box.w - 16;
    p.width = x + room;
    if (!*value && !focused) {
        text(p, x, box.y + 7, placeholder, dialog_muted);
        return;
    }
    if (!focused) {
        manager_short_text(p, x, box.y + 7, value, dialog_ink);
        return;
    }
    const size_t start = path_view_start(value, edit.caret, room);
    if (edit.all_selected) rectangle(p, x, box.y + 5, room, 18, dialog_selected);
    text(p, x, box.y + 7, value + start, dialog_ink);
    if (!edit.all_selected)
        rectangle(p, x + path_span_width(value, start, edit.caret), box.y + 5, 1, 18, dialog_accent);
}

static void manager_path_text(struct panel p, unsigned x, unsigned y, const char *path)
{
    const unsigned ellipsis = text_width("...");
    if (text_width(path) <= p.width - x) {
        text(p, x, y, path, dialog_ink);
    } else if (p.width - x > ellipsis) {
        const size_t tail = path_view_start(path, strlen(path), p.width - x - ellipsis);
        text(p, x, y, "...", dialog_muted);
        text(p, x + ellipsis, y, path + tail, dialog_ink);
    }
}

static const char *manager_status(const bebox_instance *item, const host_manager_view *view)
{
    if (!strcmp(item->id, view->running)) return view->running_status;
    return item->suspended ? "Suspended" : "Stopped";
}

static void manager_draw_list(struct panel p, const host_manager_view *view)
{
    rectangle(p, 0, MANAGER_TOOLBAR, MANAGER_SIDEBAR, p.height - MANAGER_TOOLBAR, dialog_surface);
    rectangle(p, MANAGER_SIDEBAR, MANAGER_TOOLBAR, 1, p.height - MANAGER_TOOLBAR, dialog_border);
    manager_edit_field(p, manager_search, view->query, "Search instances", view->search_edit, view->searching);
    rectangle(p, 0, MANAGER_LIST_Y - 4, MANAGER_SIDEBAR, 1, dialog_border);

    const unsigned visible = host_manager_visible(p.height);
    p.width = MANAGER_SIDEBAR - 10;
    for (unsigned row = 0; row < visible && view->offset + row < view->count; ++row) {
        const size_t index = view->offset + row;
        const bebox_instance *item = view->items[index];
        const unsigned y = MANAGER_LIST_Y + row * MANAGER_ROW_HEIGHT;
        if (index == view->selected) {
            rectangle(p, 0, y, MANAGER_SIDEBAR, MANAGER_ROW_HEIGHT, dialog_selected);
            rectangle(p, 0, y, 3, MANAGER_ROW_HEIGHT, BE_BLUE);
        }
        const unsigned icon_x = MANAGER_MARGIN, icon_y = y + (MANAGER_ROW_HEIGHT - MANAGER_LIST_ICON_SIZE) / 2;
        const unsigned inset = (MANAGER_LIST_ICON_SIZE - TOOLBAR_ICON_SIZE) / 2;
        dialog_box(p, icon_x, icon_y, MANAGER_LIST_ICON_SIZE, MANAGER_LIST_ICON_SIZE, dialog_border, dialog_bg);
        draw_toolbar_icon(p, icon_x + inset, icon_y + inset, ICON_WINDOW, dialog_accent);
        manager_short_text(p, 46, y + 3, item->name, dialog_ink);
        const int active = !strcmp(item->id, view->running);
        const uint32_t state = active ? UINT32_C(0xff7ed7a7) :
                               item->suspended ? UINT32_C(0xfff0bd76) : dialog_muted;
        rectangle(p, 47, y + 25, 5, 5, state);
        text(p, 58, y + 19, manager_status(item, view), state);
    }
    if (!view->count) {
        text(p, MANAGER_MARGIN, MANAGER_LIST_Y + 10,
             view->total ? "No matching instances" : "No instances", dialog_muted);
    } else if (visible < view->count) {
        struct panel track = p;
        track.width = MANAGER_SIDEBAR;
        const unsigned height = visible * MANAGER_ROW_HEIGHT;
        unsigned thumb = (unsigned)(height * visible / view->count);
        if (thumb < 12) thumb = 12;
        const unsigned top = (unsigned)((height - thumb) * view->offset / (view->count - visible));
        rectangle(track, MANAGER_SIDEBAR - 6, MANAGER_LIST_Y, 3, height, dialog_bg);
        rectangle(track, MANAGER_SIDEBAR - 6, MANAGER_LIST_Y + top, 3, thumb, dialog_border);
    }
}

static void manager_detail_line(struct panel p, unsigned x, unsigned y, const char *label, const char *value)
{
    text(p, x, y, label, dialog_muted);
    manager_short_text(p, x + 94, y, value, dialog_ink);
}

static void manager_draw_details(struct panel p, const host_manager_view *view)
{
    const unsigned left = MANAGER_DETAIL_X, right = p.width - 16;
    if (!view->count) {
        heading(p, left, 59, view->total ? "No search results" : "Create an instance", dialog_ink);
        text(p, left, 94, view->total ? "Try a different instance name." :
             "Use New to install BeOS or import a system disk.", dialog_muted);
        return;
    }

    const bebox_instance *selected = view->items[view->selected];
    const char *status = manager_status(selected, view);
    struct panel title = p;
    title.width = right - text_width(status) - 12;
    heading(title, left, 58, selected->name, dialog_ink);
    text(p, right - text_width(status), 62, status, dialog_muted);
    const int enabled = !*view->running;
    manager_button(p, manager_start, selected->suspended ? "Resume" : "Start", ICON_PLAY, 1, enabled);
    manager_button(p, manager_settings, "Settings...", ICON_SETTINGS, 0, enabled);
    manager_button(p, manager_more, "", MANAGER_ICON_MORE, 0, *view->instance_path != 0);
    rectangle(p, left, 94 + MANAGER_DETAIL_SHIFT, right - left, 1, dialog_border);
    const unsigned path_y = p.height - MANAGER_STATUS_HEIGHT - 23;
    struct panel path = p;
    path.width = right;
    if (*view->instance_path) {
        text(path, left, path_y, "Instance folder", dialog_muted);
        manager_path_text(path, left + 94, path_y, view->instance_path);
    }

    const unsigned area = right - left;
    const unsigned preview_width = area * 44 / 100;
    const unsigned preview_left = right - preview_width;
    const unsigned available_height = path_y - (128 + MANAGER_DETAIL_SHIFT) - 9;
    const unsigned fit_height = preview_width * 3 / 4;
    const unsigned preview_height = available_height < fit_height ? available_height : fit_height;
    const unsigned preview_y = 128 + MANAGER_DETAIL_SHIFT;
    text(p, preview_left, 106 + MANAGER_DETAIL_SHIFT, "Last screenshot", dialog_muted);
    dialog_box(p, preview_left, preview_y, preview_width, preview_height, dialog_border, HOST_UI_IDLE_RGB | 0xff000000u);
    const host_manager_preview image = view->preview;
    if (!image.pixels) {
        const char *placeholder = "No screenshot yet";
        text(p, preview_left + (preview_width - text_width(placeholder)) / 2,
             preview_y + (preview_height - 16) / 2, placeholder, dialog_muted);
    } else {
        const unsigned room_w = (preview_width - 2) * p.scale;
        const unsigned room_h = (preview_height - 2) * p.scale;
        unsigned w = room_w, h = room_w * image.height / image.width;
        if (h > room_h) {
            h = room_h;
            w = room_h * image.width / image.height;
        }
        if (!w) w = 1;
        if (!h) h = 1;
        const unsigned x = preview_left * p.scale + p.scale + (room_w - w) / 2;
        const unsigned y = preview_y * p.scale + p.scale + (room_h - h) / 2;
        for (unsigned row = 0; row < h; ++row) {
            uint32_t *dst = p.pixels + (size_t)(y + row) * p.stride + x;
            const uint32_t *src = image.pixels + (size_t)(row * image.height / h) * image.stride;
            for (unsigned col = 0; col < w; ++col)
                dst[col] = src[col * image.width / w] | 0xff000000u;
        }
    }

    if (view->startup_issue) {
        p.width = preview_left - 16;
        heading(p, left, 106 + MANAGER_DETAIL_SHIFT, "Could not start", dialog_error);
        dialog_message(p, left, 130 + MANAGER_DETAIL_SHIFT, 2, view->startup_issue);
        manager_button(p, manager_startup_log, "Open run log", MANAGER_ICON_NONE, 0, 1);
        manager_button(p, manager_startup_boot, "Boot Settings...", MANAGER_ICON_NONE, 0, enabled);
        return;
    }
    const bebox_hardware_settings *hardware = view->hardware;
    if (!hardware) {
        text(p, left, 106 + MANAGER_DETAIL_SHIFT, "Could not read settings", dialog_error);
        return;
    }
    p.width = preview_left - 16;
    const int hobbit = hardware->hobbit;
    const char *cpu = hobbit ? "Dual AT&T Hobbit" :
                      hardware->cpu_603e ? "Dual PowerPC 603e" : "Dual PowerPC 603";
    const char *display = hobbit ? "Onboard framebuffer" : hardware->bbvideo ? "bbvideo" :
                          hardware->s3 ? "S3 Vision864" : "Cirrus Logic GD5434";
    const char *network = hobbit ? "Unavailable" : !hardware->net ? "Off" :
                          hardware->nat ? "NAT" : hardware->tap[0] ? "Host TAP" : "UDP";
    char memory[32], media[56], sound[32];
    unsigned ide = 0, scsi = 0;
    for (size_t i = 0; i < sizeof hardware->hd / sizeof hardware->hd[0]; ++i)
        ide += hardware->hd[i][0] != 0;
    for (size_t i = 0; i < sizeof hardware->scsi / sizeof hardware->scsi[0]; ++i)
        scsi += hardware->scsi[i][0] != 0;
    snprintf(memory, sizeof memory, "%u MiB", hardware->ram_mb);
    if (hobbit) snprintf(media, sizeof media, "%u SCSI", scsi);
    else snprintf(media, sizeof media, "%u IDE, %u SCSI%s", ide, scsi, hardware->cdide[0] ? ", ATAPI CD" : "");
    if (hobbit) snprintf(sound, sizeof sound, "Unavailable");
    else if (view->runtime->sound) snprintf(sound, sizeof sound, "On (%d%%)", view->runtime->volume);
    else snprintf(sound, sizeof sound, "Off");

    text(p, left, 106 + MANAGER_DETAIL_SHIFT, "System", dialog_accent);
    manager_detail_line(p, left, 128 + MANAGER_DETAIL_SHIFT, "Processor", cpu);
    manager_detail_line(p, left, 150 + MANAGER_DETAIL_SHIFT, "Memory", memory);
    manager_detail_line(p, left, 172 + MANAGER_DETAIL_SHIFT, "Display", display);
    if (!hobbit && hardware->voodoo_tmu_count)
        manager_detail_line(p, left, 194 + MANAGER_DETAIL_SHIFT, "3D accelerator", hardware->voodoo_tmu_count == 1 ?
                            "Voodoo (1 TMU)" : "Voodoo (2 TMUs)");
    rectangle(p, left, 220 + MANAGER_DETAIL_SHIFT, p.width - left, 1, dialog_border);
    text(p, left, 229 + MANAGER_DETAIL_SHIFT, "Devices", dialog_accent);
    const int storage = scsi || (!hobbit && (ide || *hardware->cdide));
    manager_detail_line(p, left, 251 + MANAGER_DETAIL_SHIFT, "Storage", storage ? media : "None");
    manager_detail_line(p, left, 273 + MANAGER_DETAIL_SHIFT, "Floppy", hardware->floppy[0] ? "Mounted" : "Empty");
    manager_detail_line(p, left, 295 + MANAGER_DETAIL_SHIFT, "Audio output", sound);
    manager_detail_line(p, left, 317 + MANAGER_DETAIL_SHIFT, "Network", network);
}

static void manager_draw_status(struct panel p, const host_manager_view *view)
{
    const unsigned y = p.height - MANAGER_STATUS_HEIGHT;
    const unsigned text_y = y + (MANAGER_STATUS_HEIGHT - DESKTOP_TEXT_HEIGHT) / 2;
    const struct settings_box button = manager_library_button(p.height);
    rectangle(p, 0, y, p.width, MANAGER_STATUS_HEIGHT, dialog_surface);
    rectangle(p, 0, y, p.width, 1, dialog_border);
    if (view->menu == HOST_MANAGER_LIBRARY_MENU)
        rectangle(p, button.x, button.y, button.w, button.h, dialog_selected);
    const unsigned label_x = button.x + 9;
    text(p, label_x, text_y, "Library", dialog_ink);
    const unsigned arrow = label_x + text_width("Library") + 7;
    for (unsigned i = 0; i < 4; ++i)
        rectangle(p, arrow + i, y + 10 + i, 7 - i * 2, 1, dialog_muted);
    const unsigned divider = button.x + button.w + 3;
    rectangle(p, divider, y + 5, 1, MANAGER_STATUS_HEIGHT - 10, dialog_border);

    char count[64];
    if (*view->query) snprintf(count, sizeof count, "%zu of %zu instances", view->count, view->total);
    else snprintf(count, sizeof count, "%zu instance%s", view->total, view->total == 1 ? "" : "s");
    const unsigned count_x = p.width - MANAGER_MARGIN - text_width(count);
    text(p, count_x, text_y, count, dialog_muted);
    struct panel notice = p;
    notice.width = count_x - 12;
    const unsigned notice_x = divider + 10;
    if (*view->message) manager_short_text(notice, notice_x, text_y, view->message, dialog_accent);
    else if (*view->running_name) {
        char status[BEBOX_INSTANCE_NAME_SIZE + 12];
        snprintf(status, sizeof status, "%s: %s", view->running_status, view->running_name);
        manager_short_text(notice, notice_x, text_y, status, dialog_muted);
    }

}

static void manager_draw_menu(struct panel p, const host_manager_view *view)
{
    const struct manager_menu_item *items = manager_menu_items(view->menu);
    if (!items) return;
    const struct settings_box box = manager_menu_box(view->menu, p.width, p.height);
    dialog_box(p, box.x, box.y, box.w, box.h, dialog_border, dialog_surface);
    if (view->menu == HOST_MANAGER_LIBRARY_MENU) {
        struct panel path = p;
        path.width = box.x + box.w - 12;
        manager_path_text(path, box.x + 12, box.y + 7, view->library);
        rectangle(p, box.x + 4, box.y + 26, box.w - 8, 1, dialog_border);
    }
    for (unsigned i = 0; items[i].action; ++i) {
        const struct settings_box row = manager_menu_row(view->menu, box, i);
        const int action = items[i].action;
        const int enabled = host_manager_menu_enabled(action, *view->running != 0,
                                                       *view->instance_path != 0, view->can_add_cd);
        if (enabled && view->menu_focus == action)
            rectangle(p, row.x, row.y, row.w, row.h, dialog_selected);
        const uint32_t ink = !enabled ? dialog_muted : action == HOST_MANAGER_DELETE ? dialog_error : dialog_ink;
        text(p, row.x + 8, row.y + (row.h - DESKTOP_TEXT_HEIGHT) / 2,
             items[i].label, ink);
    }
}

void host_manager_draw(host_ui_canvas canvas, unsigned width, unsigned height,
                       const host_manager_view *view)
{
    const struct panel p = {canvas.pixels, canvas.stride, width, height, canvas.scale};
    rectangle(p, 0, 0, p.width, p.height, dialog_bg);
    rectangle(p, 0, 0, p.width, MANAGER_TOOLBAR, dialog_surface);
    draw_be_accent(p);
    rectangle(p, 0, MANAGER_TOOLBAR - 1, p.width, 1, dialog_border);
    manager_button(p, manager_new, "New...", MANAGER_ICON_ADD, 0, !*view->running);
    manager_button(p, manager_app_button(width), "Menu", MANAGER_ICON_MENU, 0, 1);

    manager_draw_list(p, view);
    manager_draw_details(p, view);
    manager_draw_status(p, view);
    manager_draw_menu(p, view);
}

void host_manager_draw_name(host_ui_canvas canvas, const char *name,
                            host_path_edit edit, const char *message)
{
    const struct panel p = {canvas.pixels, canvas.stride, HOST_MANAGER_NAME_WIDTH,
                            HOST_MANAGER_NAME_HEIGHT, canvas.scale};
    rectangle(p, 0, 0, p.width, p.height, dialog_bg);
    text(p, MANAGER_MARGIN, 17, "Instance name", dialog_ink);
    manager_edit_field(p, manager_name_field, name, "", edit, 1);
    if (*message) text(p, MANAGER_MARGIN, 78, message, dialog_error);
    dialog_footer(p, MANAGER_NAME_BUTTON_Y);
    manager_button(p, manager_name_cancel, "Cancel", MANAGER_ICON_NONE, 0, 1);
    manager_button(p, manager_name_save, "Save", MANAGER_ICON_NONE, 1, 1);
}

static const struct settings_box preference_buttons[] = {
    [HOST_PREFERENCES_BROWSE] = {478, 43, 104, 28},
    [HOST_PREFERENCES_CLEAR] = {18, 198, 86, 28},
    [HOST_PREFERENCES_CANCEL] = {388, 198, 90, 28},
    [HOST_PREFERENCES_SAVE] = {488, 198, 94, 28},
    [HOST_PREFERENCES_LIBRARY] = {478, 145, 104, 28},
};

int host_preferences_hit(int x, int y)
{
    for (int action = HOST_PREFERENCES_BROWSE; action <= HOST_PREFERENCES_LIBRARY; ++action)
        if (settings_contains(preference_buttons[action], x, y)) return action;
    return 0;
}

void host_preferences_draw(host_ui_canvas canvas, const char *directory, const char *library,
                           int library_editable, int focused, const char *error)
{
    const struct panel p = {canvas.pixels, canvas.stride, HOST_PREFERENCES_WIDTH,
                            HOST_PREFERENCES_HEIGHT, canvas.scale};
    rectangle(p, 0, 0, p.width, p.height, dialog_bg);
    draw_be_accent(p);
    text(p, 18, 19, "BeBox ROM folder", dialog_ink);
    dialog_box(p, 18, 43, 450, 28, dialog_border, dialog_surface);
    struct panel path = p;
    path.width = 460;
    if (*directory) manager_path_text(path, 26, 50, directory);
    else text(path, 26, 50, "No folder selected", dialog_muted);
    text(p, 18, 82, "Prefills the ROM folder when creating an instance.", dialog_muted);
    text(p, 18, 120, "Instance library", dialog_ink);
    dialog_box(p, 18, 145, 450, 28, dialog_border, dialog_surface);
    manager_path_text(path, 26, 152, library);
    if (*error) manager_short_text(p, 18, 101, error, dialog_error);
    dialog_footer(p, 198);
    static const char *const labels[] = {
        [HOST_PREFERENCES_BROWSE] = "Browse...",
        [HOST_PREFERENCES_CLEAR] = "Clear",
        [HOST_PREFERENCES_CANCEL] = "Cancel",
        [HOST_PREFERENCES_SAVE] = "Save",
        [HOST_PREFERENCES_LIBRARY] = "Choose...",
    };
    for (int action = HOST_PREFERENCES_BROWSE; action <= HOST_PREFERENCES_LIBRARY; ++action) {
        const struct settings_box box = preference_buttons[action];
        dialog_button(p, box.x, box.y, box.w, labels[action], action == HOST_PREFERENCES_SAVE,
                      focused == action, action == HOST_PREFERENCES_LIBRARY ? library_editable :
                      action != HOST_PREFERENCES_CLEAR || *directory);
    }
}
