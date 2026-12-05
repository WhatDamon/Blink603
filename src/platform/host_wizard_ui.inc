enum {
    WIZARD_RIGHT = HOST_SETUP_WIDTH - SETUP_LEFT,
    WIZARD_WIDE = WIZARD_RIGHT - SETUP_LEFT,
    WIZARD_HALF = (WIZARD_WIDE - DESKTOP_GAP) / 2,
    WIZARD_SECOND = SETUP_LEFT + WIZARD_HALF + DESKTOP_GAP,
    WIZARD_VALUE_X = 224,
    WIZARD_FIELD_WIDTH = WIZARD_RIGHT - WIZARD_VALUE_X,
    WIZARD_MEDIA_Y = 105,
    WIZARD_FOOTER_Y = HOST_WIZARD_HEIGHT - 44
};

typedef struct {
    int id, x, y, width;
    const char *value;
    int selected, stepper;
} wizard_control;

static const char *const wizard_titles[] = {
    "Machine & Purpose", "Media", "Boot & Hardware", "Review & Create"
};

const char *host_wizard_page_title(host_wizard_page page)
{
    return wizard_titles[page];
}

static unsigned wizard_controls(const host_wizard_view *view, wizard_control controls[])
{
    const bebox_machine_setup *setup = view->setup;
    unsigned count = 0;
#define BUTTON(id, x, y, width, value, selected) \
    controls[count++] = (wizard_control){id, x, y, width, value, selected, 0}
#define STEPPER(id, y) \
    controls[count++] = (wizard_control){id, WIZARD_VALUE_X, y, WIZARD_FIELD_WIDTH, NULL, 0, 1}
    switch (view->page) {
    case HOST_WIZARD_MACHINE:
        BUTTON(HOST_SETUP_POWERPC, SETUP_LEFT, 105, WIZARD_HALF, "PowerPC BeBox", !setup->hobbit);
        BUTTON(HOST_SETUP_HOBBIT, WIZARD_SECOND, 105, WIZARD_HALF, "AT&T Hobbit", setup->hobbit);
        if (!setup->hobbit) {
            BUTTON(HOST_SETUP_INSTALL, SETUP_LEFT, 190, WIZARD_HALF, "Install from CD",
                   setup->source == BEBOX_SETUP_SOURCE_CD);
        }
        if (setup->hobbit) {
            BUTTON(HOST_WIZARD_FLOPPIES, SETUP_LEFT, 190, WIZARD_HALF, "Install from Floppies",
                   setup->source == BEBOX_SETUP_SOURCE_FLOPPIES);
        }
        BUTTON(HOST_SETUP_IMPORT, WIZARD_SECOND, 190, WIZARD_HALF,
               "Import a system disk", setup->source == BEBOX_SETUP_SOURCE_DISK);
        break;
    case HOST_WIZARD_MEDIA:
        BUTTON(HOST_SETUP_IMAGE, SETUP_LEFT, WIZARD_MEDIA_Y, WIZARD_WIDE - DIALOG_BROWSE_WIDTH - DESKTOP_GAP,
               NULL, 0);
        BUTTON(HOST_SETUP_BROWSE, WIZARD_RIGHT - DIALOG_BROWSE_WIDTH, WIZARD_MEDIA_Y,
               DIALOG_BROWSE_WIDTH, "Browse...", 0);
        if (setup->source != BEBOX_SETUP_SOURCE_DISK) { STEPPER(HOST_SETUP_DISK, 237); }
        break;
    case HOST_WIZARD_BOOT:
        if (!setup->hobbit) {
            BUTTON(HOST_WIZARD_ROM, SETUP_LEFT, 105, WIZARD_HALF, "Use BeBox ROM", setup->boot == BEBOX_BOOT_ROM);
            BUTTON(HOST_WIZARD_DIRECT, WIZARD_SECOND, 105, WIZARD_HALF, "Direct Boot", setup->boot == BEBOX_BOOT_DIRECT);
            if (setup->boot == BEBOX_BOOT_ROM)
                BUTTON(HOST_SETUP_FIRMWARE, WIZARD_RIGHT - 130, 145, 130, "Choose ROM...", 0);
            STEPPER(HOST_SETUP_PROCESSOR, 253);
            STEPPER(HOST_SETUP_GRAPHICS, 293);
            STEPPER(HOST_SETUP_VOODOO, 333);
            STEPPER(HOST_SETUP_SOUND, 373);
        }
        STEPPER(HOST_SETUP_MEMORY, setup->hobbit ? 145 : 213);
        break;
    case HOST_WIZARD_REVIEW:
        BUTTON(HOST_SETUP_NAME, WIZARD_VALUE_X, 89, WIZARD_FIELD_WIDTH, NULL, 0);
        BUTTON(HOST_WIZARD_EDIT_MACHINE, WIZARD_RIGHT - 75, 141, 75, "Edit...", 0);
        BUTTON(HOST_WIZARD_EDIT_MEDIA, WIZARD_RIGHT - 75, 207, 75, "Edit...", 0);
        BUTTON(HOST_WIZARD_EDIT_BOOT, WIZARD_RIGHT - 75, 304, 75, "Edit...", 0);
        break;
    case HOST_WIZARD_PAGES: break;
    }
    BUTTON(HOST_SETUP_CANCEL, SETUP_LEFT, WIZARD_FOOTER_Y, 94, "Cancel", 0);
    if (view->page != HOST_WIZARD_MACHINE)
        BUTTON(HOST_WIZARD_BACK, view->page == HOST_WIZARD_REVIEW ? 216 : 362, WIZARD_FOOTER_Y,
               94, "Back", 0);
    if (view->page == HOST_WIZARD_REVIEW) {
        BUTTON(HOST_SETUP_START, 318, WIZARD_FOOTER_Y, 114, "Create Only", 0);
        BUTTON(HOST_SETUP_START_NOW, 440, WIZARD_FOOTER_Y, 176, "Create & Start", 1);
    } else {
        BUTTON(HOST_WIZARD_NEXT, 464, WIZARD_FOOTER_Y, 152, "Continue", 1);
    }
#undef STEPPER
#undef BUTTON
    return count;
}

static int wizard_control_enabled(const host_wizard_view *view, int id)
{
    return (id != HOST_WIZARD_NEXT && id != HOST_SETUP_START && id != HOST_SETUP_START_NOW) ||
           view->ready;
}

int host_wizard_enabled(const host_wizard_view *view, int id)
{
    wizard_control controls[16];
    const unsigned count = wizard_controls(view, controls);
    for (unsigned i = 0; i < count; ++i)
        if (controls[i].id == id) return wizard_control_enabled(view, id);
    return 0;
}

int host_wizard_hit(const host_wizard_view *view, int x, int y, int *direction)
{
    *direction = 0;
    wizard_control controls[16];
    const unsigned count = wizard_controls(view, controls);
    for (unsigned i = 0; i < count; ++i) {
        const wizard_control c = controls[i];
        if (!dialog_hit(x, y, c.x, c.y, c.width, DESKTOP_CONTROL)) continue;
        if (!wizard_control_enabled(view, c.id)) return -1;
        if (c.stepper) {
            if (x < c.x + SETUP_ARROW_WIDTH) *direction = -1;
            if (x >= c.x + c.width - SETUP_ARROW_WIDTH) *direction = 1;
        }
        return c.id;
    }
    return -1;
}

size_t host_wizard_name_caret_at(const char *name, host_path_edit edit, int x)
{
    return dialog_caret_at(name, edit, WIZARD_VALUE_X, WIZARD_RIGHT, x);
}

static void wizard_stepper(struct panel p, wizard_control c, const bebox_machine_setup *setup, int focused)
{
    char number[32];
    const char *label, *value;
    switch (c.id) {
    case HOST_SETUP_DISK: label = "New hard disk"; snprintf(number, sizeof number, "%u MiB", setup->disk_mb); value = number; break;
    case HOST_SETUP_MEMORY: label = "Memory"; snprintf(number, sizeof number, "%u MiB", setup->ram_mb); value = number; break;
    case HOST_SETUP_PROCESSOR: label = "Processor"; value = processor_label(setup); break;
    case HOST_SETUP_GRAPHICS: label = "Display adapter"; value = display_adapters[setup->display]; break;
    case HOST_SETUP_VOODOO: label = "Voodoo accelerator"; value = voodoo_modes[setup->voodoo_tmu_count]; break;
    default: label = "Sound"; value = setup->nosound ? "Off" : "On"; break;
    }
    text(p, SETUP_LEFT, c.y + 8, label, dialog_ink);
    dialog_box(p, c.x, c.y, c.width, DESKTOP_CONTROL,
               focused ? dialog_accent : dialog_border, focused ? dialog_selected : dialog_control);
    text(p, c.x + (c.width - text_width(value)) / 2, c.y + 8, value, dialog_ink);
    rectangle(p, c.x + SETUP_ARROW_WIDTH, c.y + 1, 1, DESKTOP_CONTROL - 2, dialog_border);
    rectangle(p, c.x + c.width - SETUP_ARROW_WIDTH - 1, c.y + 1, 1, DESKTOP_CONTROL - 2, dialog_border);
    text(p, c.x + 12, c.y + 8, "<", dialog_accent);
    text(p, c.x + c.width - 21, c.y + 8, ">", dialog_accent);
}

static void wizard_path_summary(struct panel p, unsigned y, const char *path)
{
    p.width = WIZARD_RIGHT - 87;
    const unsigned x = SETUP_LEFT;
    const size_t tail = path_view_start(path, strlen(path), p.width - x - 20);
    if (tail) text(p, x, y, "...", dialog_muted);
    text(p, x + (tail ? 20 : 0), y, path + tail, dialog_muted);
}

void host_wizard_draw(host_ui_canvas canvas, const host_wizard_view *view)
{
    const struct panel p = {canvas.pixels, canvas.stride, HOST_SETUP_WIDTH, HOST_WIZARD_HEIGHT, canvas.scale, canvas.text_area, canvas.ime};
    const bebox_machine_setup *setup = view->setup;
    const int install = setup->source == BEBOX_SETUP_SOURCE_CD;
    const int floppies = setup->source == BEBOX_SETUP_SOURCE_FLOPPIES;
    rectangle(p, 0, 0, p.width, p.height, dialog_bg);
    heading(p, SETUP_LEFT, 22, wizard_titles[view->page], dialog_ink);
    char detail[112];
    snprintf(detail, sizeof detail, "Step %d of %d", view->page + 1, HOST_WIZARD_PAGES);
    text(p, WIZARD_RIGHT - text_width(detail), 27, detail, dialog_muted);
    rectangle(p, SETUP_LEFT, 61, WIZARD_WIDE, 1, dialog_border);
    switch (view->page) {
    case HOST_WIZARD_MACHINE:
        text(p, SETUP_LEFT, 81, "Machine model", dialog_ink);
        text(p, SETUP_LEFT, 166, "What would you like to do?", dialog_ink);
        dialog_message(p, SETUP_LEFT, 237, 2, floppies ?
                       "Prepare a new disk and start with the Hobbit installer floppy." : setup->hobbit ?
                       "Use an existing Hobbit system disk image." :
                       install ? "Mount a BeOS installation disc and create a blank hard disk." :
                       "Copy an existing BeOS system disk into the new instance.");
        break;
    case HOST_WIZARD_MEDIA:
        text(p, SETUP_LEFT, 81, floppies ? "Installation floppy folder" : install ? "Installation disc" : "System disk image", dialog_ink);
        if (view->status_error)
            dialog_message(p, SETUP_LEFT, 151, 2, view->status);
        else
            dialog_line(p, SETUP_LEFT, 151, view->status, dialog_muted);
        dialog_message(p, SETUP_LEFT, 183, 2, floppies ?
                       "Choose the folder with installer.img and disks 1of7.img through 7of7.img. Blink603 copies all eight images." :
                       install ? "The disc stays at its current location." :
                       "Blink603 makes a copy. The original disk image stays unchanged.");
        break;
    case HOST_WIZARD_BOOT:
        text(p, SETUP_LEFT, 81, floppies ? "Start from the Hobbit installer floppy." :
             setup->hobbit ? "Boot using the Hobbit system disk." : "Choose how this instance starts.", dialog_ink);
        if (!setup->hobbit) {
            if (setup->boot == BEBOX_BOOT_ROM) {
                if (*setup->firmware) wizard_path_summary(p, 153, setup->firmware);
                else text(p, SETUP_LEFT, 153, "Choose the folder with the BeBox ROM files.", dialog_muted);
            }
            dialog_line(p, SETUP_LEFT, 184, view->status, view->status_error ? dialog_error : dialog_muted);
        }
        if (floppies)
            dialog_message(p, SETUP_LEFT, 200, 6,
                           "Let the installer floppy prepare the hard disk. Then eject it and restart. "
                           "Run /Installer from the Hobbit shell. Mount disks 1 through 7 when prompted.");
        break;
    case HOST_WIZARD_REVIEW:
        text(p, SETUP_LEFT, 97, "Instance name", dialog_ink);
        text(p, SETUP_LEFT, 149, setup->hobbit ? "AT&T Hobbit" : "PowerPC BeBox", dialog_ink);
        text(p, SETUP_LEFT, 176, floppies ? "Install from floppies" : install ? "Install BeOS" : "Import a system disk", dialog_muted);
        text(p, SETUP_LEFT, 215, floppies ? "Installation floppy folder" : install ? "Installation disc" : "Source system disk", dialog_ink);
        wizard_path_summary(p, 242, setup->image);
        if (floppies)
            snprintf(detail, sizeof detail, "Prepare a %u MiB Be volume and copy the eight floppy images.", setup->disk_mb);
        else if (install)
            snprintf(detail, sizeof detail, "Create a %u MiB hard disk and mount the disc read-only.", setup->disk_mb);
        else
            snprintf(detail, sizeof detail, "Copy the disk image into the instance.");
        dialog_line(p, SETUP_LEFT, 269, detail, dialog_muted);
        text(p, SETUP_LEFT, 312, setup->hobbit ? "Hobbit Boot" :
             setup->boot == BEBOX_BOOT_ROM ? "Use BeBox ROM" : "Direct Boot", dialog_ink);
        if (setup->boot == BEBOX_BOOT_ROM && !setup->hobbit)
            wizard_path_summary(p, 338, setup->firmware);
        snprintf(detail, sizeof detail, "%u MiB memory   %s%s%s", setup->ram_mb, processor_label(setup),
                 setup->hobbit ? "" : "   ", setup->hobbit ? "" : display_adapters[setup->display]);
        dialog_line(p, SETUP_LEFT, 364, detail, dialog_muted);
        break;
    case HOST_WIZARD_PAGES: break;
    }
    dialog_footer(p, WIZARD_FOOTER_Y);
    wizard_control controls[16];
    const unsigned count = wizard_controls(view, controls);
    for (unsigned i = 0; i < count; ++i) {
        const wizard_control c = controls[i];
        const int focused = view->focus == c.id;
        if (c.stepper) {
            wizard_stepper(p, c, setup, focused);
        } else if (c.id == HOST_SETUP_IMAGE) {
            dialog_text_field(p, c.x, c.y, c.x + c.width, setup->image,
                              floppies ? "Folder with all eight floppy images" : install ? "ISO or CUE image" :
                              "System disk image", view->path_edit, focused);
        } else if (c.id == HOST_SETUP_NAME) {
            dialog_text_field(p, c.x, c.y, c.x + c.width, view->name, "Instance name", view->name_edit, focused);
        } else {
            const int enabled = wizard_control_enabled(view, c.id);
            dialog_button(p, c.x, c.y, c.width, c.value, enabled && c.selected, focused, enabled);
        }
    }
    if (*view->error) dialog_line(p, SETUP_LEFT, 390, view->error, dialog_error);
}
