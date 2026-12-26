#if defined(BEBOX_HAVE_SDL3)
extern char **environ;

static volatile sig_atomic_t manager_stop;

static void manager_signal(int signal_number)
{
    (void)signal_number;
    manager_stop = 1;
}

static int manager_interrupted(void)
{
    return manager_stop != 0;
}

static int manager_open_path(const char *path)
{
#if SDL_VERSION_ATLEAST(2, 0, 14)
    static const char hex[] = "0123456789ABCDEF";
    char url[sizeof "file://" + PATH_MAX * 3] = "file://";
    size_t used = strlen(url);
    for (const unsigned char *byte = (const unsigned char *)path; *byte; ++byte) {
        if ((*byte >= 'A' && *byte <= 'Z') || (*byte >= 'a' && *byte <= 'z') ||
            (*byte >= '0' && *byte <= '9') || strchr("/-_.~", *byte)) {
            url[used++] = (char)*byte;
        } else {
            url[used++] = '%';
            url[used++] = hex[*byte >> 4];
            url[used++] = hex[*byte & 15];
        }
    }
    url[used] = 0;
    return SDL_OpenURL(url) ? 0 : -1;
#else
    return -1;
#endif
}

static int manager_step_menu(int menu, int current, int direction, int running, int has_instance, int can_add_cd)
{
    int rows = 0, row = -1;
    for (int action; (action = host_manager_menu_action(menu, (unsigned)rows)); ++rows)
        if (action == current) row = rows;
    if (row < 0 && direction < 0) row = 0;
    for (int i = 0; i < rows; ++i) {
        row = (row + direction + rows) % rows;
        const int action = host_manager_menu_action(menu, (unsigned)row);
        if (host_manager_menu_enabled(action, running, has_instance, can_add_cd)) return action;
    }
    return 0;
}

static int manager_hotkey_menu(SDL_Keycode key, unsigned mods)
{
    if (mods & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) {
        if (key == SDLK_L) return HOST_MANAGER_LIBRARY_MENU;
        if (key == SDLK_M) return HOST_MANAGER_APP_MENU;
    }
    if (key == SDLK_MENU || (key == SDLK_F10 && (mods & SDL_KMOD_SHIFT)))
        return HOST_MANAGER_INSTANCE_MENU;
    return 0;
}

static int manager_confirm_delete(SDL_Window *window, const char *name)
{
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, "Cancel"},
        {0, 1, "Delete"},
    };
    char warning[BEBOX_INSTANCE_NAME_SIZE + 140];
    snprintf(warning, sizeof warning,
             "Permanently delete \"%s\"?\nThe instance folder and all files inside it will be deleted. "
             "This cannot be undone.", name);
    return paint_offer(window, "Delete Instance", warning, buttons,
                        sizeof buttons / sizeof buttons[0], manager_interrupted);
}

static int ui_run_preferences(SDL_Window *owner, int (*interrupted)(void), int allow_library)
{
    static int open;
    if (open) return 0;
    struct ui_dialog dialog;
    if (!ui_modal_open(&dialog, owner, "Blink603 Preferences",
                       HOST_PREFERENCES_WIDTH, HOST_PREFERENCES_HEIGHT)) return -1;
    open = 1;
    char directory[sizeof ((bebox_machine_setup *)0)->firmware], error[128] = "";
    if (bebox_app_load_rom_directory(directory, sizeof directory) < 0)
        snprintf(error, sizeof error, "Could not read the saved ROM folder.");
    char library[PATH_MAX] = "";
    bebox_instances_root(library, sizeof library);
    char initial_library[PATH_MAX];
    strcpy(initial_library, library);
    const char *override = getenv("BEBOX_INSTANCES_DIR");
    const int library_editable = allow_library && (!override || !*override);
    int focused = HOST_PREFERENCES_BROWSE, pressed = 0, redraw = 1, result = 0;
    host_path_edit edit = {0};
    dialog.text_read_only = true;
    const Uint32 id = SDL_GetWindowID(dialog.window);

    while (!interrupted || !interrupted()) {
        const char *value = focused == HOST_PREFERENCES_ROM_PATH ? directory :
                            focused == HOST_PREFERENCES_LIBRARY_PATH ? library : NULL;
        ui_dialog_text_focus(&dialog, value ? (unsigned)focused : 0);
        if (redraw || dialog.text_dirty) {
            host_ui_canvas canvas = ui_dialog_begin(&dialog);
            if (!canvas.pixels) { result = -1; break; }
            host_preferences_draw(canvas, directory, library, library_editable, focused, edit, error);
            if (ui_dialog_present(&dialog) != 0) { result = -1; break; }
            redraw = 0;
        }
        SDL_Event event;
        const int next = ui_modal_wait(&dialog, &event, interrupted);
        if (next == UI_DIALOG_IDLE) continue;
        if (next != UI_DIALOG_EVENT) { result = next == UI_DIALOG_ABORTED ? -2 : 0; break; }

        int action = 0;
        if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == id) {
            const SDL_Keycode key = event.key.key;
            const unsigned mods = event.key.mod;
            if (key == SDLK_ESCAPE) break;
            if (value && text_selection_key(value, &edit, key, mods)) {
                redraw = 1;
                continue;
            }
            if (value && key == SDLK_C && (mods & (SDL_KMOD_CTRL | SDL_KMOD_GUI))) {
                size_t from, to;
                host_path_range(edit, strlen(value), &from, &to);
                copy_text_range(value, from, to);
                continue;
            }
            if (key == SDLK_TAB) {
                const int reverse = (mods & SDL_KMOD_SHIFT) != 0;
                do {
                    if (reverse) focused = focused == HOST_PREFERENCES_BROWSE
                        ? HOST_PREFERENCES_LIBRARY_PATH : focused - 1;
                    else focused = focused == HOST_PREFERENCES_LIBRARY_PATH
                        ? HOST_PREFERENCES_BROWSE : focused + 1;
                } while ((focused == HOST_PREFERENCES_CLEAR && !*directory) ||
                         (focused == HOST_PREFERENCES_LIBRARY && !library_editable));
                const char *next_value = focused == HOST_PREFERENCES_ROM_PATH ? directory : library;
                edit = (host_path_edit){.caret = strlen(next_value), .anchor = strlen(next_value)};
                redraw = 1;
            } else if (!value && !event.key.repeat &&
                       (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE)) {
                action = focused;
            }
        } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
            pressed = host_preferences_hit(event.button.x, event.button.y);
            if (pressed == HOST_PREFERENCES_ROM_PATH || pressed == HOST_PREFERENCES_LIBRARY_PATH) {
                focused = pressed;
                const char *path = focused == HOST_PREFERENCES_ROM_PATH ? directory : library;
                ui_text_drag_begin(&dialog, focused, path, &edit,
                                   host_preferences_path_span(focused), event.button.x);
                pressed = 0;
            }
        } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
            const int hit = host_preferences_hit(event.button.x, event.button.y);
            if (hit == pressed) action = hit;
            pressed = 0;
        } else if (ui_is_window_event(event.type)) {
            if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) pressed = 0;
            if (event.type == SDL_EVENT_WINDOW_EXPOSED ||
                event.type == SDL_EVENT_WINDOW_RESTORED) redraw = 1;
        } else if (event.type == SDL_EVENT_RENDER_DEVICE_RESET || event.type == SDL_EVENT_RENDER_TARGETS_RESET) {
            if (event.type == SDL_EVENT_RENDER_DEVICE_RESET) ui_raster_free(&dialog.raster);
            redraw = 1;
        }

        if (!action) continue;
        if (action == HOST_PREFERENCES_CANCEL) break;
        if ((action == HOST_PREFERENCES_CLEAR && !*directory) ||
            (action == HOST_PREFERENCES_LIBRARY && !library_editable)) continue;
        focused = action;
        error[0] = 0;
        if (action == HOST_PREFERENCES_BROWSE) {
            char chosen[PATH_MAX];
            const int picked = run_file_picker(dialog.window, directory, FILE_PICK_FIRMWARE,
                                               chosen, sizeof chosen, interrupted);
            if (picked == -2) { result = -2; break; }
            if (picked > 0)
                bebox_setup_resolve_firmware(chosen, directory, sizeof directory, error, sizeof error);
            else if (picked < 0)
                snprintf(error, sizeof error, "Could not open the folder picker.");
        } else if (action == HOST_PREFERENCES_LIBRARY) {
            const int picked = run_file_picker(dialog.window, library, FILE_PICK_LIBRARY,
                                               library, sizeof library, interrupted);
            if (picked == -2) { result = -2; break; }
            if (picked < 0) snprintf(error, sizeof error, "Could not open the library picker.");
        } else if (action == HOST_PREFERENCES_CLEAR) {
            directory[0] = 0;
            focused = HOST_PREFERENCES_SAVE;
        } else if (action == HOST_PREFERENCES_SAVE) {
            if (!*directory || bebox_setup_resolve_firmware(directory, directory, sizeof directory,
                                                             error, sizeof error) == 0) {
                if (strcmp(library, initial_library)) {
                    bebox_instance *listed = NULL;
                    size_t count = 0;
                    if (bebox_instances_list(library, &listed, &count) != 0 ||
                        bebox_instances_save_root(library) != 0) {
                        free(listed);
                        snprintf(error, sizeof error, "Could not open or save the selected library.");
                        redraw = 1;
                        continue;
                    }
                    free(listed);
                }
                if (bebox_app_save_rom_directory(directory) == 0) { result = 1; break; }
                snprintf(error, sizeof error, "Could not save the ROM folder.");
            }
        }
        redraw = 1;
    }
    open = 0;
    return ui_modal_close(&dialog, result);
}

static int manager_matches(const char *name, const char *query)
{
#ifdef BEBOX_HAVE_SYSTEM_TEXT
    return !*query || host_system_text_contains(name, query);
#else
    const size_t length = strlen(query);
    if (!length) return 1;
    for (const char *start = name; *start; ++start) {
        if (!SDL_strncasecmp(start, query, length)) return 1;
    }
    return 0;
#endif
}

static size_t manager_filter(const bebox_instance **shown, const bebox_instance *items,
                             size_t total, const char *query)
{
    size_t count = 0;
    for (size_t i = 0; i < total; ++i)
        if (manager_matches(items[i].name, query)) shown[count++] = &items[i];
    return count;
}

static void manager_select(const bebox_instance *const *items, size_t count, unsigned rows,
                           const char *id, size_t *selected, size_t *offset)
{
    if (*selected >= count) *selected = count ? count - 1 : 0;
    for (size_t i = 0; *id && i < count; ++i) {
        if (!strcmp(items[i]->id, id)) {
            *selected = i;
            break;
        }
    }
    const size_t limit = count > rows ? count - rows : 0;
    if (*offset > limit) *offset = limit;
    if (*selected < *offset) *offset = *selected;
    if (*selected >= *offset + rows) *offset = *selected - rows + 1;
}

static SDL_Surface *manager_load_preview(const char *directory)
{
    DIR *dir = opendir(directory);
    if (!dir) return NULL;
    char latest[sizeof "bebox_0000.bmp"] = "", path[PATH_MAX];
    time_t modified = 0;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        const char *name = entry->d_name;
        if (strlen(name) != sizeof latest - 1 || strncmp(name, "bebox_", 6) ||
            strspn(name + 6, "0123456789") != 4 || strcmp(name + 10, ".bmp")) continue;
        struct stat info;
        if (!file_picker_join(path, sizeof path, directory, name) || lstat(path, &info) != 0 ||
            !S_ISREG(info.st_mode) || info.st_size < 54 || info.st_size > 32 * 1024 * 1024)
            continue;
        if (!*latest || info.st_mtime > modified ||
            (info.st_mtime == modified && strcmp(name, latest) > 0)) {
            memcpy(latest, name, sizeof latest);
            modified = info.st_mtime;
        }
    }
    closedir(dir);
    if (!*latest || !file_picker_join(path, sizeof path, directory, latest)) return NULL;

    SDL_IOStream *file = SDL_IOFromFile(path, "rb");
    if (!file) return NULL;
    /* The emulator writes Windows BMPs. Bound the decoded size before allocating pixels. */
    Uint16 signature;
    Uint32 header_size, width, height_bits;
    if (!SDL_ReadU16LE(file, &signature) || signature != 0x4d42 ||
        SDL_SeekIO(file, 14, SDL_IO_SEEK_SET) != 14 ||
        !SDL_ReadU32LE(file, &header_size) || header_size < 40 ||
        !SDL_ReadU32LE(file, &width) || !SDL_ReadU32LE(file, &height_bits)) {
        SDL_CloseIO(file);
        return NULL;
    }
    const Sint32 height = (Sint32)height_bits;
    if (!width || width > 4096 || !height || height < -4096 || height > 4096 || SDL_SeekIO(file, 0, SDL_IO_SEEK_SET) != 0) {
        SDL_CloseIO(file);
        return NULL;
    }
    SDL_Surface *original = SDL_LoadBMP_IO(file, 1);
    if (!original) return NULL;
    SDL_Surface *preview = SDL_ConvertSurface(original, SDL_PIXELFORMAT_ARGB8888);
    SDL_DestroySurface(original);
    return preview;
}

static int manager_spawn(pid_t *child, int *startup_fd, const char *executable,
                         char *directory, const char *mode)
{
    const int lock = bebox_instance_lock(directory);
    if (lock < 0) return errno;
    close(lock);

    int report[2];
    if (socketpair(AF_UNIX, SOCK_DGRAM, 0, report) != 0) return errno;
    if (fcntl(report[0], F_SETFD, FD_CLOEXEC) == -1) {
        const int error = errno;
        close(report[0]);
        close(report[1]);
        return error;
    }
    char descriptor[24];
    snprintf(descriptor, sizeof descriptor, "%d", report[1]);
    char *const arguments[] = {(char *)executable, (char *)mode, directory,
        BEBOX_MANAGER_NOTIFY_ARG, descriptor, "-log", "run.log", NULL};
    const int error = posix_spawnp(child, executable, NULL, NULL, arguments, environ);
    close(report[1]);
    if (error) close(report[0]);
    else *startup_fd = report[0];
    return error;
}

static int manager_settings(SDL_Window *owner, const char *directory, host_hardware_page page, int select_name,
                            char *message, size_t size)
{
    const int lock = bebox_instance_lock(directory);
    if (lock < 0) {
        snprintf(message, size, "%s", errno == EWOULDBLOCK
                 ? "This instance is already running or being edited." : "Could not lock the instance.");
        return -1;
    }

    char config[PATH_MAX];
    bebox_hardware_settings hardware = {0};
    bebox_live_settings runtime = {0};
    int result = -1;
    const int suspended = bebox_instance_has_checkpoint(directory);
    const int path_ok = file_picker_join(config, sizeof config, directory, "bebox.cfg");
    const int settings_ok = path_ok &&
        ((!suspended && bebox_setup_load_draft(config, &hardware, &runtime) == 0) ||
         bebox_setup_load_settings(config, &hardware, &runtime) == 0) &&
        (suspended || hardware_settings_in_range(&hardware));
    if (!path_ok || (!settings_ok && page != HOST_HARDWARE_GENERAL)) {
        snprintf(message, size, "Could not read the instance configuration.");
    } else {
        const host_settings_mode mode = !settings_ok ? HOST_SETTINGS_APPEARANCE_ONLY :
            suspended ? HOST_SETTINGS_SUSPENDED : HOST_SETTINGS_STOPPED;
        result = run_instance_settings(owner, &hardware, &runtime, mode, page, directory, config,
                                       select_name, manager_interrupted);
        if (result == INSTANCE_SETTINGS_APPEARANCE_SAVED)
            snprintf(message, size, "Name and icon saved.");
        else if (result == 1)
            snprintf(message, size, "Settings saved.");
        else if (result == 3)
            snprintf(message, size, "Pending settings discarded. Start with the saved configuration.");
        else if (result == -1)
            snprintf(message, size, "Could not open the instance settings.");
        else
            message[0] = 0;
    }
    close(lock);
    return result;
}

static int manager_cd_drive_slot(const bebox_hardware_settings *hardware)
{
    if (hardware->hobbit) return -1;
    int slot = -1;
    for (int id = SCSI_MAX_ID - 1; id >= 0; --id) {
        const char *path = hardware->scsi[id];
        if (!strcmp(path, BEBOX_EMPTY_SCSI_CD) || bebox_path_is_cd(path)) return -1;
        if (!*path) slot = id;
    }
    return *hardware->scsi[3] ? slot : 3;
}

static void manager_add_cd_drive(const char *directory, char *message, size_t size)
{
    const int lock = bebox_instance_lock(directory);
    if (lock < 0) {
        snprintf(message, size, "Could not lock the instance.");
        return;
    }
    char config[PATH_MAX];
    bebox_hardware_settings hardware;
    bebox_live_settings runtime;
    if (bebox_instance_has_checkpoint(directory)) {
        snprintf(message, size, "Resume and shut down before adding a CD drive.");
    } else if (!file_picker_join(config, sizeof config, directory, "bebox.cfg") ||
               bebox_setup_load_settings(config, &hardware, &runtime) != 0 || hardware.hobbit) {
        snprintf(message, size, "Could not read the PowerPC instance settings.");
    } else {
        const int slot = manager_cd_drive_slot(&hardware);
        if (slot < 0) {
            snprintf(message, size, "A CD drive cannot be added with the current settings.");
        } else {
            strcpy(hardware.scsi[slot], BEBOX_EMPTY_SCSI_CD);
            if (bebox_setup_save_hardware_settings(config, &hardware) == 0) {
                snprintf(message, size, "CD drive added. Start the instance to use it.");
            } else {
                snprintf(message, size, "Could not save the instance settings.");
            }
        }
    }
    close(lock);
}

/* Recover the exact image before launching an instance whose checkpoint uses it. */
static int manager_recover_guest_tools(SDL_Window *owner, const char *directory, char *message, size_t size)
{
    char path[PATH_MAX];
    if (!bebox_instance_has_checkpoint(directory) ||
        !file_picker_join(path, sizeof path, directory, BEBOX_INSTANCE_CHECKPOINT)) return 0;
    FILE *file = fopen(path, "rb");
    if (!file) return 0;
    native_state_info info;
    const int valid = native_state_probe(file, &info) == 0;
    fclose(file);
    if (!valid) return 0;
    for (unsigned id = 0; id < SCSI_MAX_ID; ++id) {
        const native_cd_info *cd = &info.cd[id];
        if (cd->mode != NATIVE_CD_REPLACED || !bebox_guest_tools_is_pinned_path(cd->path) ||
            bebox_guest_tools_check_pin(directory, cd->path) == 0)
            continue;
        const int lock = bebox_instance_lock(directory);
        if (lock < 0) {
            snprintf(message, size, "Could not lock the instance to restore Guest Tools.");
            return 1;
        }
        char error[160] = "";
        bebox_guest_tools tools;
        int result = find_guest_tools(cd->path, &tools, error, sizeof error);
        if (result == 0)
            result = bebox_guest_tools_restore(tools.path, directory, cd->path, error, sizeof error);
        if (result != 0) {
            const int choice = guest_tools_offer(owner, "Resume Instance",
                "To resume this instance, locate the Guest Tools disc image that was in use when you suspended it.",
                "Locate Disc...", "Cancel", manager_interrupted);
            if (choice == 1) {
                const int picked = run_file_picker(owner, NULL, FILE_PICK_CD, path, sizeof path, manager_interrupted);
                if (picked > 0)
                    result = bebox_guest_tools_restore(path, directory, cd->path, error, sizeof error);
                else if (picked == -2) result = -2;
            } else if (choice == -2) {
                result = -2;
            }
        }
        close(lock);
        if (result == -2) return -2;
        if (result != 0) {
            snprintf(message, size, "%s", error[0] ? error : "Guest Tools ISO is missing. Checkpoint kept.");
            return 1;
        }
    }
    return 0;
}

static const char *manager_resume_error(int status)
{
    switch (status) {
    case BEBOX_RESUME_UNAVAILABLE: return "The checkpoint is missing or could not be opened.";
    case BEBOX_RESUME_UNSUPPORTED: return "This version of Blink603 cannot read the checkpoint format.";
    case BEBOX_RESUME_CORRUPT: return "The checkpoint is damaged or incomplete.";
    case BEBOX_RESUME_MEDIA_UNAVAILABLE: return "Reconnect the disks and discs used at suspend, then retry.";
    case BEBOX_RESUME_MEDIA_MISMATCH: return "The current media differ from the media used at suspend.";
    case BEBOX_RESUME_BACKEND_FAILED: return "A configured serial or network backend could not open.";
    default: return NULL;
    }
}

static int manager_resume_recovery(SDL_Window *window, const char *reason, int can_cold_start)
{
    const SDL_MessageBoxButtonData actions[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, "Cancel"},
        {0, 2, "Cold Start..."},
        {0, 1, "Retry"},
    };
    const SDL_MessageBoxButtonData retry[] = {actions[0], actions[2]};
    const int choice = paint_offer(window, "Could not resume instance", reason,
        can_cold_start ? actions : retry, can_cold_start ? 3 : 2, manager_interrupted);
    if (choice != 2) return choice;

    const SDL_MessageBoxButtonData confirm[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, "Cancel"},
        {0, 1, "Cold Start"},
    };
    const int proceed = paint_offer(window, "Start from power off?",
        "A cold start can change the instance disks and make this checkpoint unusable.",
        confirm, sizeof confirm / sizeof confirm[0], manager_interrupted);
    return proceed == 1 ? 2 : proceed;
}

static void manager_stop_child(pid_t child)
{
    if (!child) return;
    kill(child, SIGTERM);
    for (unsigned i = 0; i < 50; ++i) {
        const pid_t result = waitpid(child, NULL, WNOHANG);
        if (result == child || (result < 0 && errno != EINTR)) return;
        SDL_Delay(100);
    }
    kill(child, SIGKILL);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
}
#endif

int plat_run_instance_manager(const char *executable)
{
#if defined(BEBOX_HAVE_SDL3)
    char root[PATH_MAX];
    const int root_status = bebox_instances_root(root, sizeof root);
    if (root_status < 0) {
        fprintf(stderr, "bebox: cannot open the instance library (%s)\n", strerror(errno));
        return -1;
    }
    if (!ui_init_video()) {
        fprintf(stderr, "bebox: cannot initialize instance manager video (%s)\n", SDL_GetError());
        return -1;
    }

    SDL_Window *window = ui_create_window("Blink603 Instances", SDL_WINDOWPOS_CENTERED,
                                          SDL_WINDOWPOS_CENTERED, HOST_MANAGER_WIDTH, HOST_MANAGER_HEIGHT,
                                          SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE);
    int result = -1;
    bebox_instance *items = NULL;
    const bebox_instance **shown = NULL;
    size_t total = 0, count = 0, selected = 0, offset = 0, capacity = 0;
    SDL_Surface *preview = NULL;
    pid_t child = 0;
    int startup_fd = -1, child_ready = 0, child_resuming = 0;
    char startup_error[BEBOX_MANAGER_REPORT_CAPACITY] = "";
    struct ui_dialog dialog = {0};
    struct sigaction handler = {0}, old_int, old_term;
    int installed_int = 0, installed_term = 0;
    if (!window) goto done;
    SDL_SetWindowMinimumSize(window, HOST_MANAGER_MIN_WIDTH, HOST_MANAGER_MIN_HEIGHT);
    dialog = ui_dialog_open(window, HOST_MANAGER_WIDTH, HOST_MANAGER_HEIGHT);
    if (!dialog.renderer || bebox_instances_list(root, &items, &total) != 0) goto done;
    ui_set_cached_dialog(window, &dialog);

    const Uint32 id = SDL_GetWindowID(window);
#if defined(__APPLE__)
    app_menu_manager = window;
#endif
    char message[192] = "", running[BEBOX_INSTANCE_ID_SIZE] = "";
    char running_name[BEBOX_INSTANCE_NAME_SIZE] = "";
    char failed_start[BEBOX_INSTANCE_ID_SIZE] = "", launch_issue[BEBOX_MANAGER_REPORT_CAPACITY] = "";
    if (root_status == BEBOX_LIBRARY_SAVED_UNAVAILABLE)
        snprintf(message, sizeof message, "Saved library unavailable. Showing the default library.");
    char query[BEBOX_INSTANCE_NAME_SIZE] = "", wanted[BEBOX_INSTANCE_ID_SIZE] = "";
    char detail_path[PATH_MAX] = "";
    bebox_hardware_settings hardware;
    bebox_live_settings runtime;
    host_path_edit search_edit = {0};
    int searching = 0, pressed = 0, redraw = 1, refilter = 1;
    int menu = 0, menu_focus = 0;
    int have_details = 0, details_stale = 1;
    unsigned pressed_row = 0;
    handler.sa_handler = manager_signal;
    sigemptyset(&handler.sa_mask);
    manager_stop = 0;
    installed_int = sigaction(SIGINT, &handler, &old_int) == 0;
    installed_term = sigaction(SIGTERM, &handler, &old_term) == 0;

    while (!manager_stop) {
        if (child) {
            int status;
            const pid_t ended = waitpid(child, &status, WNOHANG);
            if (startup_fd >= 0) {
                const ssize_t received = recv(startup_fd, startup_error, sizeof startup_error - 1,
                                              MSG_DONTWAIT);
                if (received > 0) {
                    startup_error[received] = 0;
                    child_ready = !*startup_error;
                    close(startup_fd);
                    startup_fd = -1;
                    redraw = 1;
                }
            }
            if (ended == child || (ended < 0 && errno == ECHILD)) {
                const int success = ended == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
                memcpy(wanted, running, sizeof wanted);
                child = 0;
                if (startup_fd >= 0) {
                    close(startup_fd);
                    startup_fd = -1;
                }
                const char *reason = ended < 0 || !WIFEXITED(status)
                    ? NULL : manager_resume_error(WEXITSTATUS(status));
                if (reason) {
                    char directory[PATH_MAX];
                    if (bebox_instance_path(directory, sizeof directory, root, running) == 0) {
                        const int choice = manager_resume_recovery(window, reason,
                            bebox_instance_has_checkpoint(directory));
                        if (choice == -2) { result = 0; break; }
                        if (choice > 0) {
                            const int recovered = choice == 1
                                ? manager_recover_guest_tools(window, directory, message, sizeof message) : 0;
                            if (recovered == -2) { result = 0; break; }
                            if (recovered == 0) {
                                const char *mode = choice == 1 ? BEBOX_INSTANCE_RESUME_ARG
                                                               : BEBOX_INSTANCE_COLD_START_ARG;
                                child_ready = 0;
                                child_resuming = choice == 1;
                                startup_error[0] = 0;
                                if (manager_spawn(&child, &startup_fd, executable, directory, mode) != 0)
                                    snprintf(message, sizeof message, "Could not launch the instance.");
                                else
                                    message[0] = 0;
                            }
                        }
                    }
                    if (!*message && !child) snprintf(message, sizeof message, "%s", reason);
                } else if (*startup_error) {
                    snprintf(message, sizeof message, "%s", startup_error);
                } else if (!success) {
                    snprintf(message, sizeof message, "%s", child_ready
                        ? "The instance ended with an error. Choose Open run log for details."
                        : "The instance could not start. Choose Open run log for details.");
                } else {
                    message[0] = 0;
                }
                if (!child) {
                    if (!reason && !success && !child_ready) {
                        strcpy(failed_start, running);
                        snprintf(launch_issue, sizeof launch_issue, "%s", *startup_error
                                 ? startup_error : "Open the run log for details.");
                    }
                    running[0] = running_name[0] = 0;
                }
                if (bebox_instances_list(root, &items, &total) != 0)
                    snprintf(message, sizeof message, "Could not refresh the instance library.");
                refilter = redraw = details_stale = 1;
                if (!child) ui_modal_focus(window);
            }
        }

        int width, height;
        SDL_GetWindowSize(window, &width, &height);
        if (width < HOST_MANAGER_MIN_WIDTH) width = HOST_MANAGER_MIN_WIDTH;
        if (height < HOST_MANAGER_MIN_HEIGHT) height = HOST_MANAGER_MIN_HEIGHT;
        if ((unsigned)width != dialog.width || (unsigned)height != dialog.height) {
            if (!SDL_SetRenderLogicalPresentation(dialog.renderer, width, height, SDL_LOGICAL_PRESENTATION_LETTERBOX)) break;
            dialog.width = width;
            dialog.height = height;
            redraw = 1;
        }
        if (refilter) {
            if (total > capacity) {
                const bebox_instance **next = realloc(shown, total * sizeof *shown);
                if (!next) break;
                shown = next;
                capacity = total;
            }
            count = manager_filter(shown, items, total, query);
        }
        manager_select(shown, count, host_manager_visible(height), wanted, &selected, &offset);
        wanted[0] = 0;
        char instance_path[PATH_MAX] = "";
        if (count && bebox_instance_path(instance_path, sizeof instance_path, root, shown[selected]->id) != 0)
            instance_path[0] = 0;
        if (details_stale || strcmp(instance_path, detail_path)) {
            SDL_DestroySurface(preview);
            preview = *instance_path ? manager_load_preview(instance_path) : NULL;
            strcpy(detail_path, instance_path);
            char config[PATH_MAX];
            have_details = *instance_path && file_picker_join(config, sizeof config, instance_path, "bebox.cfg") &&
                           bebox_setup_load_settings(config, &hardware, &runtime) == 0;
            details_stale = 0;
        }
        const int can_add_cd = have_details && !shown[selected]->suspended && manager_cd_drive_slot(&hardware) >= 0;
        const int has_startup_issue = count && *failed_start && !strcmp(failed_start, shown[selected]->id);
#if defined(__APPLE__)
        app_menu_manager_running = child != 0;
        app_menu_manager_suspended = count && shown[selected]->suspended;
        strcpy(app_menu_manager_path, instance_path);
#endif
        refilter = 0;
        ui_dialog_text_focus(&dialog, searching ? 1 : 0);
        if (redraw || dialog.text_dirty) {
            host_ui_canvas canvas = ui_dialog_begin(&dialog);
            if (!canvas.pixels) break;
            const host_manager_view view = {
                .items = shown, .total = total, .count = count, .offset = offset, .selected = selected,
                .running = running, .running_name = running_name, .message = message,
                .running_status = child_ready ? "Running" : child_resuming ? "Resuming" : "Starting",
                .library = root, .instance_path = instance_path, .query = query,
                .startup_issue = has_startup_issue ? launch_issue : NULL,
                .search_edit = search_edit, .searching = searching,
                .menu = menu, .menu_focus = menu_focus, .can_add_cd = can_add_cd,
                .hardware = have_details ? &hardware : NULL, .runtime = &runtime,
                .preview = preview ? (host_manager_preview){preview->pixels, preview->w, preview->h,
                                                            preview->pitch / sizeof(uint32_t)}
                                   : (host_manager_preview){0},
            };
            host_manager_draw(canvas, width, height, &view);
            if (ui_dialog_present(&dialog) != 0) break;
            if (SDL_GetWindowFlags(window) & SDL_WINDOW_HIDDEN) SDL_ShowWindow(window);
            redraw = 0;
        }

        SDL_Event event;
        if (!ui_dialog_wait_event(&dialog, &event)) continue;
        const int menu_action = ui_app_menu_action(&event);
        if (ui_dialog_text_event(&dialog, &event)) continue;
        SDL_ConvertEventToRenderCoordinates(dialog.renderer, &event);
        if (ui_text_drag_event(&dialog, &event)) continue;
        int command = 0, close = event.type == SDL_EVENT_QUIT;
        const char *launch_id = NULL;
        int resume = 0, try_hard_disk = 0;
        if (event.type == SDL_EVENT_RENDER_DEVICE_RESET || event.type == SDL_EVENT_RENDER_TARGETS_RESET) {
            if (event.type == SDL_EVENT_RENDER_DEVICE_RESET) ui_raster_free(&dialog.raster);
            redraw = 1;
            continue;
        }
#if defined(__APPLE__)
        if (menu_action == UI_MENU_ABOUT) {
            command = HOST_MANAGER_ABOUT;
        } else if (menu_action == UI_MENU_PREFERENCES) {
            command = HOST_MANAGER_PREFERENCES;
        } else if (menu_action == UI_MENU_MANAGER) {
            SDL_RestoreWindow(window);
            ui_modal_focus(window);
        } else if (menu_action == UI_MENU_INSTANCE_FOLDER) {
            command = HOST_MANAGER_FOLDER;
            menu = 0;
        } else if (menu_action == UI_MENU_RUN_LOG) {
            command = HOST_MANAGER_OPEN_LOG;
            menu = 0;
        } else if (menu_action >= UI_MENU_MANAGER_ACTION) {
            command = menu_action - UI_MENU_MANAGER_ACTION;
            menu = 0;
            redraw = 1;
        } else
#else
        (void)menu_action;
#endif
        if (ui_is_window_event(event.type) && event.window.windowID == id) {
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) close = 1;
            if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                pressed = 0;
                if (menu) {
                    menu = 0;
                    redraw = 1;
                }
            }
            if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
                details_stale = redraw = 1;
                const bebox_instance *current = count ? shown[selected] : NULL;
                const int repairing = current && (current->invalid_name || current->missing_config ||
                                                   current->invalid_config);
                if ((child || repairing) && current) strcpy(wanted, current->id);
                if ((child || repairing) && bebox_instances_list(root, &items, &total) == 0) {
                    refilter = 1;
                    for (size_t i = 0; i < total; ++i) {
                        if (strcmp(items[i].id, running)) continue;
                        strcpy(running_name, items[i].name);
                        break;
                    }
                }
            }
            if (ui_window_needs_repaint(event.type)) redraw = 1;
        } else if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == id) {
            const SDL_Keycode key = event.key.key;
            const unsigned mods = event.key.mod;
            const int shortcut = (mods & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
            redraw = 1;
            const int menu_shortcut = manager_hotkey_menu(key, mods);
            if (menu_shortcut) {
                if (!event.key.repeat) command = menu_shortcut;
            } else if (menu) {
                if (key == SDLK_ESCAPE || key == SDLK_TAB) {
                    menu = 0;
                } else if (key == SDLK_UP || key == SDLK_DOWN) {
                    menu_focus = manager_step_menu(menu, menu_focus, key == SDLK_DOWN ? 1 : -1,
                                                   child != 0, *instance_path != 0, can_add_cd);
                } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                    if (host_manager_menu_enabled(menu_focus, child != 0, *instance_path != 0, can_add_cd))
                        command = menu_focus;
                    menu = 0;
                }
            } else if (key == SDLK_ESCAPE) {
                if (searching || *query) {
                    if (count) strcpy(wanted, shown[selected]->id);
                    query[0] = 0;
                    search_edit = (host_path_edit){0};
                    searching = 0;
                    refilter = 1;
                } else close = 1;
            } else if (key == SDLK_COMMA && shortcut) {
                command = HOST_MANAGER_PREFERENCES;
            } else if ((key == SDLK_F && shortcut) || (key == SDLK_TAB && !searching)) {
                command = HOST_MANAGER_SEARCH;
            } else if (key == SDLK_N && shortcut) command = HOST_MANAGER_NEW;
            else if (key == SDLK_E && shortcut) command = HOST_MANAGER_SETTINGS;
            else if (key == SDLK_C && shortcut && (mods & SDL_KMOD_SHIFT)) {
                if (SDL_SetClipboardText(*instance_path ? instance_path : root))
                    snprintf(message, sizeof message, "Folder path copied.");
            }
            else if (key == SDLK_F2) command = HOST_MANAGER_RENAME;
            else if (searching && (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_TAB)) {
                searching = 0;
            }
            else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) command = HOST_MANAGER_START;
            else if (key == SDLK_UP && selected) --selected;
            else if (key == SDLK_DOWN && selected + 1 < count) ++selected;
            else if (!searching && key == SDLK_HOME) selected = 0;
            else if (!searching && key == SDLK_END && count) selected = count - 1;
            else if (searching && media_path_key(query, sizeof query, &search_edit, key, mods,
                                                 message, sizeof message)) {
                if (count) strcpy(wanted, shown[selected]->id);
                refilter = 1;
            }
        } else if (event.type == SDL_EVENT_TEXT_INPUT && event.text.windowID == id) {
            if (searching) {
                if (count) strcpy(wanted, shown[selected]->id);
                media_path_insert(query, sizeof query, &search_edit, event.text.text, 0, message, sizeof message);
                refilter = redraw = 1;
            }
        } else if (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.windowID == id && menu) {
            const int hit = host_manager_menu_hit(menu, width, height, event.motion.x, event.motion.y);
            if (hit != menu_focus && host_manager_menu_enabled(hit, child != 0, *instance_path != 0, can_add_cd)) {
                menu_focus = hit;
                redraw = 1;
            }
        } else if (event.type == SDL_EVENT_MOUSE_WHEEL && event.wheel.windowID == id && !menu && count) {
            selected = file_picker_move(selected, count, event.wheel.y > 0 ? -1 : event.wheel.y < 0);
            redraw = 1;
        } else if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
                   event.button.windowID == id && event.button.button == SDL_BUTTON_LEFT) {
            unsigned row = 0;
            const int hit = menu
                ? host_manager_menu_hit(menu, width, height, event.button.x, event.button.y)
                : host_manager_hit(width, height, event.button.x, event.button.y, &row, has_startup_issue);
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                if (!menu && hit == HOST_MANAGER_SEARCH) {
                    searching = 1;
                    pressed = 0;
                    ui_text_drag_begin(&dialog, 1, query, &search_edit,
                                       host_manager_search_span(), event.button.x);
                    continue;
                }
                pressed = hit;
                pressed_row = row;
            } else {
                if (menu && !hit) {
                    menu = 0;
                    redraw = 1;
                } else if (pressed == hit && pressed_row == row) {
                    if (menu && hit != menu) {
                        if (host_manager_menu_enabled(hit, child != 0, *instance_path != 0, can_add_cd)) {
                            command = hit;
                            menu = 0;
                        }
                    } else if (hit == HOST_MANAGER_LIST && offset + row < count) {
                        selected = offset + row;
                        if (event.button.clicks >= 2) command = HOST_MANAGER_START;
                    } else {
                        command = hit;
                    }
                    if (searching && hit != HOST_MANAGER_SEARCH) {
                        searching = 0;
                    }
                    redraw = 1;
                }
                pressed = 0;
            }
        }

        if (close) {
            redraw = 1;
            menu = 0;
            if (child) snprintf(message, sizeof message, "Close or suspend the running Blink603 first.");
            else { result = 0; break; }
        }

        if (command == HOST_MANAGER_ABOUT) {
            menu = 0;
            if (ui_run_about(window, manager_interrupted) == -2 && !child) { result = 0; break; }
            redraw = 1;
        } else if (command == HOST_MANAGER_PREFERENCES) {
            menu = 0;
            const int saved = ui_run_preferences(window, manager_interrupted, !child);
            if (saved == -2 && !child) { result = 0; break; }
            if (saved < 0)
                snprintf(message, sizeof message, "Could not open preferences.");
            else if (saved > 0) {
                char selected_root[PATH_MAX];
                if (!child && bebox_instances_root(selected_root, sizeof selected_root) == BEBOX_LIBRARY_READY &&
                    strcmp(root, selected_root) && bebox_instances_list(selected_root, &items, &total) == 0) {
                    strcpy(root, selected_root);
                    selected = offset = 0;
                    query[0] = 0;
                    search_edit = (host_path_edit){0};
                    refilter = details_stale = 1;
                }
                snprintf(message, sizeof message, "Preferences saved.");
            }
            redraw = 1;
        } else if (command == HOST_MANAGER_LIBRARY_MENU || command == HOST_MANAGER_APP_MENU ||
                   (command == HOST_MANAGER_INSTANCE_MENU && *instance_path)) {
            menu = menu == command ? 0 : command;
            menu_focus = manager_step_menu(menu, 0, 1, child != 0, *instance_path != 0, can_add_cd);
            if (searching) {
                searching = 0;
            }
        } else if (command == HOST_MANAGER_SEARCH) {
            search_edit = (host_path_edit){.caret = strlen(query)};
            searching = 1;
        } else if ((command == HOST_MANAGER_NEW || command == HOST_MANAGER_IMPORT) && !child) {
            searching = 0;
            const int created = run_instance_wizard(window, root, wanted, command == HOST_MANAGER_IMPORT,
                                                     manager_interrupted);
            if (created == -2) { result = 0; break; }
            if (created < 0) snprintf(message, sizeof message, "Could not open instance setup.");
            else if (created > 0) {
                if (created == SETUP_CREATED_AND_START) launch_id = wanted;
                snprintf(message, sizeof message, "Instance created.");
                query[0] = 0;
                search_edit = (host_path_edit){0};
            } else message[0] = 0;
            if (bebox_instances_list(root, &items, &total) != 0)
                snprintf(message, sizeof message, "Could not refresh the instance library.");
            refilter = details_stale = 1;
        } else if (command == HOST_MANAGER_LIBRARY && !child) {
            char chosen[PATH_MAX];
            const int picked = run_file_picker(window, root, FILE_PICK_LIBRARY, chosen,
                                               sizeof chosen, manager_interrupted);
            if (picked == -2) { result = 0; break; }
            if (picked > 0) {
                bebox_instance *next = NULL;
                size_t next_count = 0;
                if (bebox_instances_list(chosen, &next, &next_count) != 0 ||
                    bebox_instances_save_root(chosen) != 0) {
                    free(next);
                    snprintf(message, sizeof message, "Could not open or save that library.");
                } else {
                    free(items);
                    strcpy(root, chosen);
                    items = next;
                    total = next_count;
                    selected = offset = 0;
                    query[0] = 0;
                    search_edit = (host_path_edit){0};
                    refilter = details_stale = 1;
                    message[0] = 0;
                }
            } else if (picked < 0) {
                snprintf(message, sizeof message, "Could not show the library picker.");
            }
        } else if (command == HOST_MANAGER_FOLDER && *instance_path) {
            if (manager_open_path(instance_path) != 0)
                snprintf(message, sizeof message, "Could not open the instance folder.");
            else
                message[0] = 0;
        } else if (command == HOST_MANAGER_OPEN_LOG && *instance_path) {
            char log[PATH_MAX];
            const int length = snprintf(log, sizeof log, "%s/run.log", instance_path);
            struct stat info;
            if (length < 0 || (size_t)length >= sizeof log ||
                stat(log, &info) != 0 || !S_ISREG(info.st_mode))
                snprintf(message, sizeof message, "The instance has no run log.");
            else if (manager_open_path(log) != 0)
                snprintf(message, sizeof message, "Could not open the run log.");
            else
                message[0] = 0;
        } else if (command == HOST_MANAGER_DELETE && !child && count && *instance_path) {
            const bebox_instance *target = shown[selected];
            const int confirm = manager_confirm_delete(window, target->name);
            if (confirm == -2) { result = 0; break; }
            if (confirm < 0) {
                snprintf(message, sizeof message, "Could not show the delete confirmation.");
            } else if (confirm == 1 && !manager_stop) {
                char remaining[BEBOX_INSTANCE_ID_SIZE];
                if (bebox_instance_delete(root, target->id, target->name, remaining) == 0) {
                    snprintf(message, sizeof message, "Deleted %s.", target->name);
                } else if (*remaining) {
                    snprintf(message, sizeof message,
                             "Deletion incomplete. Remaining files are in %s in the library.", remaining);
                } else if (errno == EWOULDBLOCK) {
                    snprintf(message, sizeof message, "This instance is running or being edited.");
                } else {
                    snprintf(message, sizeof message, "Could not delete the instance (%s).", strerror(errno));
                }
                if (bebox_instances_list(root, &items, &total) == 0)
                    refilter = details_stale = 1;
                else if (!*remaining)
                    snprintf(message, sizeof message, "Could not refresh the instance library.");
            }
        } else if (command == HOST_MANAGER_ADD_CD && !child && can_add_cd) {
            manager_add_cd_drive(instance_path, message, sizeof message);
            details_stale = redraw = 1;
        } else if ((command == HOST_MANAGER_SETTINGS || command == HOST_MANAGER_RENAME ||
                    command == HOST_MANAGER_BOOT_SETTINGS) && !child && count) {
            const int select_name = command == HOST_MANAGER_RENAME || shown[selected]->invalid_name;
            host_hardware_page page = HOST_HARDWARE_GENERAL;
            if (command == HOST_MANAGER_BOOT_SETTINGS) {
                page = has_startup_issue && strstr(launch_issue, "Locate it in instance Settings")
                    ? HOST_HARDWARE_DISKS : HOST_HARDWARE_BOOT;
            }
            char directory[PATH_MAX];
            memcpy(wanted, shown[selected]->id, sizeof wanted);
            if (bebox_instance_path(directory, sizeof directory, root, wanted) != 0) {
                snprintf(message, sizeof message, "Could not locate the instance directory.");
            } else {
                const int edited = manager_settings(window, directory, page, select_name, message, sizeof message);
                if (edited == -2) { result = 0; break; }
                if (edited == 2) {
                    launch_id = wanted;
                    try_hard_disk = 1;
                }
                if (edited > 0) {
                    if (bebox_instances_list(root, &items, &total) != 0)
                        snprintf(message, sizeof message, "Could not refresh the instance library.");
                    refilter = details_stale = 1;
                }
            }
        } else if (command == HOST_MANAGER_START && !child && count) {
            const bebox_instance *target = shown[selected];
            if (target->missing_config || target->invalid_config || target->invalid_name) {
                snprintf(message, sizeof message, "Repair the instance before starting it.");
                continue;
            }
            launch_id = target->id;
            resume = target->suspended;
        }
        if (launch_id) {
            char directory[PATH_MAX];
            int error = 0;
            if (bebox_instance_path(directory, sizeof directory, root, launch_id) != 0 ||
                bebox_instance_read_name(directory, running_name) != 0)
                error = errno ? errno : ENOENT;
            if (!error && resume) {
                const int recovered = manager_recover_guest_tools(window, directory, message, sizeof message);
                if (recovered == -2) { result = 0; break; }
                if (recovered > 0) { running_name[0] = 0; continue; }
            }
            child_ready = 0;
            child_resuming = resume;
            startup_error[0] = 0;
            if (!error)
                error = manager_spawn(&child, &startup_fd, executable, directory,
                                      try_hard_disk ? BEBOX_INSTANCE_DISK_START_ARG :
                                      resume ? BEBOX_INSTANCE_RESUME_ARG : "-instance");
            if (error) {
                child = 0;
                running_name[0] = 0;
                snprintf(message, sizeof message, "%s", error == EWOULDBLOCK
                         ? "This instance is already running." : "Could not launch the instance.");
            } else {
                strcpy(running, launch_id);
                if (!strcmp(failed_start, launch_id)) failed_start[0] = 0;
                message[0] = 0;
            }
        }
    }
    if (manager_stop) result = 0;

done:
#if defined(__APPLE__)
    app_menu_manager = NULL;
#endif
    manager_stop_child(child);
    if (startup_fd >= 0) close(startup_fd);
    if (installed_int) sigaction(SIGINT, &old_int, NULL);
    if (installed_term) sigaction(SIGTERM, &old_term, NULL);
    SDL_DestroySurface(preview);
    free(shown);
    free(items);
    if (window) {
        ui_set_cached_dialog(window, NULL);
        ui_dialog_close(&dialog);
        SDL_DestroyWindow(window);
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    if (result != 0) fprintf(stderr, "bebox: could not display the instance manager\n");
    return result;
#else
    fprintf(stderr, "bebox: the instance manager requires SDL video\n");
    return -1;
#endif
}
