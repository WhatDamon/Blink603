typedef struct {
    bebox_machine_setup setup[2];
    host_path_edit path_edit[2];
    host_path_edit name_edit;
    char name[BEBOX_INSTANCE_NAME_SIZE];
    int custom_name, model;
    host_wizard_page page;
    int focus, editing_review;
} instance_wizard;

static int wizard_inspect_worker(void *context)
{
    setup_media_check *check = context;
    check->result = bebox_setup_inspect_media(&check->setup, &check->media, check->error, sizeof check->error);
    SDL_SetAtomicInt(&check->done, 1);
    return 0;
}

static void wizard_page(SDL_Window *window, instance_wizard *wizard, host_wizard_page page)
{
    static const int first_focus[] = {HOST_SETUP_POWERPC, HOST_SETUP_IMAGE, HOST_WIZARD_ROM, HOST_SETUP_NAME};
    wizard->page = page;
    wizard->focus = first_focus[page];
    if (page == HOST_WIZARD_BOOT && wizard->model) wizard->focus = HOST_SETUP_MEMORY;
    char title[72];
    snprintf(title, sizeof title, "New Blink603 - %s", host_wizard_page_title(page));
    SDL_SetWindowTitle(window, page == HOST_WIZARD_MACHINE ? "New Blink603" : title);
}

static void wizard_step_focus(instance_wizard *wizard, const host_wizard_view *view, int backwards)
{
    const int order[] = {HOST_SETUP_POWERPC, HOST_SETUP_HOBBIT, HOST_SETUP_INSTALL, HOST_WIZARD_FLOPPIES, HOST_SETUP_IMPORT,
                        HOST_SETUP_IMAGE, HOST_SETUP_BROWSE, HOST_SETUP_DISK,
                        HOST_WIZARD_ROM, HOST_WIZARD_DIRECT, HOST_SETUP_FIRMWARE, HOST_SETUP_MEMORY,
                        HOST_SETUP_PROCESSOR, HOST_SETUP_GRAPHICS, HOST_SETUP_VOODOO, HOST_SETUP_SOUND,
                        HOST_SETUP_NAME, HOST_WIZARD_EDIT_MACHINE, HOST_WIZARD_EDIT_MEDIA, HOST_WIZARD_EDIT_BOOT,
                        HOST_SETUP_CANCEL, HOST_WIZARD_BACK, HOST_WIZARD_NEXT, HOST_SETUP_START, HOST_SETUP_START_NOW};
    const int count = sizeof order / sizeof order[0];
    int index = 0;
    while (index < count && order[index] != wizard->focus) ++index;
    do {
        index = (index + (backwards ? count - 1 : 1)) % count;
    } while (!host_wizard_enabled(view, order[index]));
    wizard->focus = order[index];
}

static int wizard_stepper_action(int action)
{
    return action == HOST_SETUP_DISK || action == HOST_SETUP_MEMORY || action == HOST_SETUP_PROCESSOR ||
           action == HOST_SETUP_GRAPHICS || action == HOST_SETUP_VOODOO || action == HOST_SETUP_SOUND;
}

static int run_instance_wizard(SDL_Window *owner, const char *root, char *instance_id,
                               int import_disk, int (*interrupted)(void))
{
    struct ui_dialog dialog;
    if (!ui_modal_open(&dialog, owner, "New Blink603", HOST_SETUP_WIDTH, HOST_WIZARD_HEIGHT)) return -1;
    const Uint32 window_id = SDL_GetWindowID(dialog.window);

    instance_wizard wizard = {
        .setup = {{.source = BEBOX_SETUP_SOURCE_DISK, .ram_mb = 32, .disk_mb = 512},
                  {.source = BEBOX_SETUP_SOURCE_DISK, .hobbit = 1, .ram_mb = 16, .disk_mb = 120}},
    };
    bebox_app_load_rom_directory(wizard.setup[0].firmware, sizeof wizard.setup[0].firmware);
    wizard_page(dialog.window, &wizard, HOST_WIZARD_MACHINE);
    if (import_disk) wizard.focus = HOST_SETUP_IMPORT;

    setup_media_check check = {0};
    SDL_Thread *worker = NULL;
    int checked = 0, result = 0, pressed = -1, pressed_direction = 0;
    bebox_machine_setup requested = {0};
    uint64_t due = 0;
    char error[256] = "";
    for (;;) {
        if (interrupted && interrupted()) { result = -2; break; }
        bebox_machine_setup *setup = &wizard.setup[wizard.model];
        host_path_edit *path_edit = &wizard.path_edit[wizard.model];
        if (strcmp(requested.image, setup->image) || requested.source != setup->source ||
            requested.hobbit != setup->hobbit || requested.disk_mb != setup->disk_mb) {
            requested = *setup;
            checked = 0;
            due = plat_ticks_ns() + UINT64_C(180000000);
        }
        if (worker && SDL_GetAtomicInt(&check.done)) {
            SDL_WaitThread(worker, NULL);
            worker = NULL;
            checked = !strcmp(check.setup.image, requested.image) && check.setup.source == requested.source &&
                      check.setup.hobbit == requested.hobbit && check.setup.disk_mb == requested.disk_mb;
        }
        if (!worker && !checked && *setup->image && plat_ticks_ns() >= due) {
            check.setup = requested;
            SDL_SetAtomicInt(&check.done, 0);
            worker = SDL_CreateThread(wizard_inspect_worker, "wizard media check", &check);
            if (!worker) {
                checked = 1;
                check.result = -1;
                snprintf(check.error, sizeof check.error, "Could not inspect the selected media.");
            }
        }
        const int media_ready = *setup->image && checked && check.result == 0;
        if (media_ready && !wizard.custom_name && dialog.drag_edit != &wizard.name_edit &&
            !(wizard.focus == HOST_SETUP_NAME && dialog.ime.text))
            setup_suggest_name(wizard.name, &wizard.name_edit, setup->image, check.media.volume);
        char boot_error[256] = "";
        const int boot_selected = setup->hobbit || setup->boot != BEBOX_BOOT_DEFAULT;
        const int boot_ready = media_ready && boot_selected &&
            bebox_setup_check_boot(setup, &check.media, boot_error, sizeof boot_error) == 0;

        host_wizard_view view = {.setup = setup, .name = wizard.name, .page = wizard.page,
            .error = error, .path_edit = *path_edit, .name_edit = wizard.name_edit,
            .focus = wizard.focus, .status = ""};
        switch (wizard.page) {
        case HOST_WIZARD_MACHINE: view.ready = 1; break;
        case HOST_WIZARD_MEDIA:
            view.ready = media_ready;
            view.status = !*setup->image ? "Choose a file, enter its path, or drag it here." :
                !checked ? "Checking the selected media..." : media_ready ? "Media is readable." : check.error;
            view.status_error = *setup->image && checked && !media_ready;
            break;
        case HOST_WIZARD_BOOT:
            view.ready = boot_ready;
            view.status = !media_ready ? "Return to Media to review the selected image." :
                !boot_selected ? (check.media.requires_firmware || setup->display == BEBOX_DISPLAY_S3
                    ? "Direct Boot is unavailable for this setup. Choose BeBox ROM."
                    : "Direct Boot is available. Choose it or use BeBox ROM.") : !boot_ready ? boot_error :
                setup->boot == BEBOX_BOOT_ROM ? "ROM files are ready. The ROM will look for a system at startup." :
                "The built-in loader found readable boot files.";
            view.status_error = boot_selected && !boot_ready;
            break;
        case HOST_WIZARD_REVIEW:
            view.ready = boot_ready && bebox_instance_valid_name(wizard.name);
            if (!view.ready && !*error)
                view.error = !boot_ready ? "Review your media and boot settings." : "Enter an instance name.";
            break;
        case HOST_WIZARD_PAGES: break;
        }
        ui_dialog_text_focus(&dialog, wizard.focus == HOST_SETUP_IMAGE || wizard.focus == HOST_SETUP_NAME
                                      ? (unsigned)wizard.focus + 1 : 0);
        host_ui_canvas canvas = ui_dialog_begin(&dialog);
        if (!canvas.pixels) { result = -1; break; }
        host_wizard_draw(canvas, &view);
        if (ui_dialog_present(&dialog) != 0) { result = -1; break; }
        SDL_Event event;
        const int next = ui_modal_wait(&dialog, &event, interrupted);
        if (next == UI_DIALOG_IDLE) continue;
        if (next != UI_DIALOG_EVENT) { result = next == UI_DIALOG_ABORTED ? -2 : 0; break; }

        char *field = NULL;
        host_path_edit *edit = NULL;
        size_t capacity = 0;
        if (wizard.focus == HOST_SETUP_IMAGE) {
            field = setup->image;
            edit = path_edit;
            capacity = sizeof setup->image;
        } else if (wizard.focus == HOST_SETUP_NAME) {
            field = wizard.name;
            edit = &wizard.name_edit;
            capacity = sizeof wizard.name;
        }
        int action = -1, direction = 0;
        if (event.type == SDL_EVENT_DROP_FILE || event.type == SDL_EVENT_DROP_TEXT) {
            if (event.type == SDL_EVENT_DROP_FILE && event.drop.windowID == window_id && wizard.page == HOST_WIZARD_MEDIA) {
                media_path_insert(setup->image, sizeof setup->image, path_edit, event.drop.data, 1, error, sizeof error);
                wizard.focus = HOST_SETUP_IMAGE;
            }
        } else if (event.type == SDL_EVENT_TEXT_INPUT && event.text.windowID == window_id && field) {
            media_path_insert(field, capacity, edit, event.text.text, 0, error, sizeof error);
            if (wizard.focus == HOST_SETUP_NAME && !*error) wizard.custom_name = 1;
        } else if (ui_is_window_event(event.type) && event.window.windowID == window_id &&
                   event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
            pressed = -1;
        } else if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
                   event.button.windowID == window_id && event.button.button == SDL_BUTTON_LEFT) {
            const int hit = host_wizard_hit(&view, event.button.x, event.button.y, &direction);
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                if (hit == HOST_SETUP_IMAGE || hit == HOST_SETUP_NAME) {
                    wizard.focus = hit;
                    pressed = -1;
                    if (hit == HOST_SETUP_IMAGE)
                        ui_text_drag_begin(&dialog, hit + 1, setup->image, path_edit,
                                           host_path_span(HOST_SETUP_WIDTH), event.button.x);
                    else
                        ui_text_drag_begin(&dialog, hit + 1, wizard.name, &wizard.name_edit,
                                           host_wizard_name_span(), event.button.x);
                    continue;
                }
                pressed = hit;
                pressed_direction = direction;
                continue;
            }
            if (hit == pressed && direction == pressed_direction) action = hit;
            pressed = -1;
        } else if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == window_id) {
            const SDL_Keycode key = event.key.key;
            const unsigned mods = event.key.mod;
            if (key == SDLK_ESCAPE) break;
            if (field) {
                char previous[1024];
                snprintf(previous, sizeof previous, "%s", field);
                if (media_path_key(field, capacity, edit, key, mods, error, sizeof error)) {
                    if (wizard.focus == HOST_SETUP_NAME && strcmp(previous, field)) wizard.custom_name = 1;
                    continue;
                }
            }
            if (key == SDLK_TAB || key == SDLK_UP || key == SDLK_DOWN) {
                wizard_step_focus(&wizard, &view, key == SDLK_UP || (key == SDLK_TAB && (mods & SDL_KMOD_SHIFT)));
            } else if ((key == SDLK_LEFT || key == SDLK_RIGHT) && wizard_stepper_action(wizard.focus)) {
                action = wizard.focus;
                direction = key == SDLK_LEFT ? -1 : 1;
            } else if (!event.key.repeat && (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE)) {
                action = wizard.focus;
                if ((field || !host_wizard_enabled(&view, action)) && key != SDLK_SPACE)
                    action = wizard.page == HOST_WIZARD_REVIEW ? HOST_SETUP_START_NOW : HOST_WIZARD_NEXT;
                else if (wizard_stepper_action(action))
                    direction = 1;
            }
        }
        if (action < 0 || !host_wizard_enabled(&view, action)) continue;
        wizard.focus = action;
        error[0] = 0;
        switch (action) {
        case HOST_SETUP_CANCEL: goto finished;
        case HOST_SETUP_POWERPC: wizard.model = 0; break;
        case HOST_SETUP_HOBBIT: wizard.model = 1; break;
        case HOST_SETUP_INSTALL: setup->source = BEBOX_SETUP_SOURCE_CD; break;
        case HOST_WIZARD_FLOPPIES: setup->source = BEBOX_SETUP_SOURCE_FLOPPIES; break;
        case HOST_SETUP_IMPORT: setup->source = BEBOX_SETUP_SOURCE_DISK; break;
        case HOST_WIZARD_ROM: setup->boot = BEBOX_BOOT_ROM; break;
        case HOST_WIZARD_DIRECT: setup->boot = BEBOX_BOOT_DIRECT; break;
        case HOST_WIZARD_EDIT_MACHINE:
        case HOST_WIZARD_EDIT_MEDIA:
        case HOST_WIZARD_EDIT_BOOT:
            wizard.editing_review = 1;
            wizard_page(dialog.window, &wizard, HOST_WIZARD_MACHINE + action - HOST_WIZARD_EDIT_MACHINE);
            break;
        case HOST_WIZARD_BACK:
            if (wizard.editing_review) {
                wizard.editing_review = 0;
                wizard_page(dialog.window, &wizard, HOST_WIZARD_REVIEW);
            } else {
                wizard_page(dialog.window, &wizard, wizard.page - 1);
            }
            break;
        case HOST_WIZARD_NEXT:
            if (wizard.page == HOST_WIZARD_BOOT) wizard.editing_review = 0;
            wizard_page(dialog.window, &wizard, wizard.editing_review && wizard.page == HOST_WIZARD_MEDIA &&
                        boot_ready ? HOST_WIZARD_REVIEW : wizard.page + 1);
            if (wizard.page == HOST_WIZARD_REVIEW) wizard.editing_review = 0;
            break;
        case HOST_SETUP_IMAGE:
        case HOST_SETUP_NAME:
            break;
        case HOST_SETUP_BROWSE:
        case HOST_SETUP_FIRMWARE: {
            const int firmware = action == HOST_SETUP_FIRMWARE;
            const enum file_picker_kind kind = firmware ? FILE_PICK_FIRMWARE :
                setup->source == BEBOX_SETUP_SOURCE_FLOPPIES ? FILE_PICK_INSTALL_FLOPPIES :
                setup->source == BEBOX_SETUP_SOURCE_CD ? FILE_PICK_CD : FILE_PICK_DISK;
            const char *current = firmware && *setup->firmware ? setup->firmware : setup->image;
            char *output = firmware ? setup->firmware : setup->image;
            const size_t size = firmware ? sizeof setup->firmware : sizeof setup->image;
            const int picked = run_file_picker(dialog.window, current, kind, output, size, interrupted);
            if (picked == -2) { result = -2; goto finished; }
            if (picked < 0) snprintf(error, sizeof error, "Could not open the file picker.");
            if (picked > 0 && !firmware) {
                *path_edit = (host_path_edit){.caret = strlen(setup->image), .anchor = strlen(setup->image)};
                wizard.focus = HOST_SETUP_IMAGE;
                checked = 0;
            }
            break;
        }
        case HOST_SETUP_START:
        case HOST_SETUP_START_NOW: {
            const int created = setup_create_instance(&dialog, root, wizard.name, setup, &check.media, instance_id,
                                                       error, sizeof error, interrupted);
            if (created == BEBOX_SETUP_MEDIA_CHANGED) {
                checked = 0;
                wizard.editing_review = 0;
                wizard_page(dialog.window, &wizard, HOST_WIZARD_MEDIA);
                break;
            }
            if (created == 0) {
                checked = 0;
                bebox_setup_media media;
                char reason[sizeof error];
                if (bebox_setup_inspect_media(setup, &media, reason, sizeof reason) != 0) {
                    wizard_page(dialog.window, &wizard, HOST_WIZARD_MEDIA);
                } else if (bebox_setup_check_boot(setup, &media, reason, sizeof reason) != 0) {
                    wizard_page(dialog.window, &wizard, HOST_WIZARD_BOOT);
                }
                break;
            }
            result = created == -3 ? 0 : created < 0 ? created :
                action == HOST_SETUP_START_NOW ? SETUP_CREATED_AND_START : SETUP_CREATED;
            goto finished;
        }
        default:
            if (direction) setup_change(setup, (unsigned)action, direction);
            break;
        }
    }
finished:
    if (worker) SDL_WaitThread(worker, NULL);
    return ui_modal_close(&dialog, result);
}
