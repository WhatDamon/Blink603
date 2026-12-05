#if defined(BEBOX_HAVE_SDL2)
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
    return SDL_OpenURL(url);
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
    if (mods & (KMOD_CTRL | KMOD_GUI)) {
        if (key == SDLK_l) return HOST_MANAGER_LIBRARY_MENU;
        if (key == SDLK_m) return HOST_MANAGER_APP_MENU;
    }
    if (key == SDLK_MENU || (key == SDLK_F10 && (mods & KMOD_SHIFT)))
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

static int ui_run_preferences(SDL_Window *owner, int (*interrupted)(void))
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
    int focused = HOST_PREFERENCES_BROWSE, pressed = 0, redraw = 1, result = 0;
    const Uint32 id = SDL_GetWindowID(dialog.window);

    while (!interrupted || !interrupted()) {
        if (redraw) {
            host_ui_canvas canvas = ui_dialog_begin(&dialog);
            if (!canvas.pixels) { result = -1; break; }
            host_preferences_draw(canvas, directory, focused, error);
            if (ui_dialog_present(&dialog) != 0) { result = -1; break; }
            redraw = 0;
        }
        SDL_Event event;
        const int next = ui_modal_wait(&dialog, &event, interrupted);
        if (next == UI_DIALOG_IDLE) continue;
        if (next != UI_DIALOG_EVENT) { result = next == UI_DIALOG_ABORTED ? -2 : 0; break; }

        int action = 0;
        if (event.type == SDL_KEYDOWN && event.key.windowID == id) {
            const SDL_Keycode key = event.key.keysym.sym;
            if (key == SDLK_ESCAPE) break;
            if (key == SDLK_TAB) {
                const int reverse = (event.key.keysym.mod & KMOD_SHIFT) != 0;
                do {
                    if (reverse) focused = focused == HOST_PREFERENCES_BROWSE
                        ? HOST_PREFERENCES_SAVE : focused - 1;
                    else focused = focused == HOST_PREFERENCES_SAVE
                        ? HOST_PREFERENCES_BROWSE : focused + 1;
                } while (focused == HOST_PREFERENCES_CLEAR && !*directory);
                redraw = 1;
            } else if (!event.key.repeat && (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE)) {
                action = focused;
            }
        } else if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT) {
            pressed = host_preferences_hit(event.button.x, event.button.y);
        } else if (event.type == SDL_MOUSEBUTTONUP && event.button.button == SDL_BUTTON_LEFT) {
            const int hit = host_preferences_hit(event.button.x, event.button.y);
            if (hit == pressed) action = hit;
            pressed = 0;
        } else if (event.type == SDL_WINDOWEVENT) {
            if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) pressed = 0;
            if (event.window.event == SDL_WINDOWEVENT_EXPOSED ||
                event.window.event == SDL_WINDOWEVENT_RESTORED) redraw = 1;
        } else if (event.type == SDL_RENDER_DEVICE_RESET || event.type == SDL_RENDER_TARGETS_RESET) {
            if (event.type == SDL_RENDER_DEVICE_RESET) ui_raster_free(&dialog.raster);
            redraw = 1;
        } else if (event.type == SDL_DROPFILE || event.type == SDL_DROPTEXT) {
            SDL_free(event.drop.file);
        }

        if (!action) continue;
        if (action == HOST_PREFERENCES_CANCEL) break;
        if (action == HOST_PREFERENCES_CLEAR && !*directory) continue;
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
        } else if (action == HOST_PREFERENCES_CLEAR) {
            directory[0] = 0;
            focused = HOST_PREFERENCES_SAVE;
        } else if (action == HOST_PREFERENCES_SAVE) {
            if (!*directory || bebox_setup_resolve_firmware(directory, directory, sizeof directory,
                                                             error, sizeof error) == 0) {
                if (bebox_app_save_rom_directory(directory) == 0) { result = 1; break; }
                snprintf(error, sizeof error, "Could not save the ROM folder.");
            }
        }
        redraw = 1;
    }
    open = 0;
    return ui_modal_close(&dialog, result);
}

static int manager_rename_dialog(SDL_Window *owner, char name[BEBOX_INSTANCE_NAME_SIZE], const char *directory)
{
    struct ui_dialog dialog;
    if (!ui_modal_open(&dialog, owner, "Rename Instance",
                       HOST_MANAGER_NAME_WIDTH, HOST_MANAGER_NAME_HEIGHT)) return -1;
    const Uint32 id = SDL_GetWindowID(dialog.window);
    const SDL_bool text_was_active = SDL_IsTextInputActive();
    if (!text_was_active) SDL_StartTextInput();
    host_path_edit edit = {strlen(name), *name != 0};
    char message[128] = "";
    int pressed = 0, result = -1, redraw = 1;
    while (!manager_interrupted()) {
        if (redraw) {
            host_ui_canvas canvas = ui_dialog_begin(&dialog);
            if (!canvas.pixels) break;
            host_manager_draw_name(canvas, name, edit, message);
            if (ui_dialog_present(&dialog) != 0) break;
            redraw = 0;
        }
        SDL_Event event;
        const int next = ui_modal_wait(&dialog, &event, manager_interrupted);
        if (next == UI_DIALOG_IDLE) continue;
        if (next != UI_DIALOG_EVENT) { result = next == UI_DIALOG_ABORTED ? -2 : 0; break; }
        int submit = 0;
        if (event.type == SDL_KEYDOWN && event.key.windowID == id) {
            const SDL_Keycode key = event.key.keysym.sym;
            if (key == SDLK_ESCAPE) { result = 0; break; }
            submit = !event.key.repeat && (key == SDLK_RETURN || key == SDLK_KP_ENTER);
            if (!submit)
                redraw = media_path_key(name, BEBOX_INSTANCE_NAME_SIZE, &edit, key, event.key.keysym.mod,
                                        message, sizeof message);
        } else if (event.type == SDL_TEXTINPUT && event.text.windowID == id) {
            media_path_insert(name, BEBOX_INSTANCE_NAME_SIZE, &edit, event.text.text, 0,
                              message, sizeof message);
            redraw = 1;
        } else if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT) {
            pressed = host_manager_name_hit(event.button.x, event.button.y);
        } else if (event.type == SDL_MOUSEBUTTONUP && event.button.button == SDL_BUTTON_LEFT) {
            const int hit = host_manager_name_hit(event.button.x, event.button.y);
            if (hit == pressed) {
                if (hit == HOST_MANAGER_CANCEL) { result = 0; break; }
                if (hit == HOST_MANAGER_NAME) {
                    edit = (host_path_edit){strlen(name), 0};
                    redraw = 1;
                }
                submit = hit == HOST_MANAGER_SAVE;
            }
            pressed = 0;
        } else if (event.type == SDL_WINDOWEVENT) {
            if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) pressed = 0;
            if (event.window.event == SDL_WINDOWEVENT_EXPOSED ||
                event.window.event == SDL_WINDOWEVENT_RESTORED)
                redraw = 1;
        } else if (event.type == SDL_RENDER_DEVICE_RESET || event.type == SDL_RENDER_TARGETS_RESET) {
            if (event.type == SDL_RENDER_DEVICE_RESET) ui_raster_free(&dialog.raster);
            redraw = 1;
        } else if (event.type == SDL_DROPFILE || event.type == SDL_DROPTEXT) {
            SDL_free(event.drop.file);
        }
        if (!submit) continue;
        if (!bebox_instance_valid_name(name))
            snprintf(message, sizeof message, "Enter an instance name.");
        else if (bebox_instance_rename(directory, name) != 0)
            snprintf(message, sizeof message, "Could not rename the instance.");
        else { result = 1; break; }
        redraw = 1;
    }
    if (!text_was_active) SDL_StopTextInput();
    return ui_modal_close(&dialog, result);
}

static int manager_matches(const char *name, const char *query)
{
    const size_t length = strlen(query);
    if (!length) return 1;
    for (const char *start = name; *start; ++start) {
        if (!SDL_strncasecmp(start, query, length)) return 1;
    }
    return 0;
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

    SDL_RWops *file = SDL_RWFromFile(path, "rb");
    if (!file) return NULL;
    /* The emulator writes Windows BMPs. Bound the decoded size before allocating pixels. */
    const int signature = SDL_ReadLE16(file);
    if (signature != 0x4d42 || SDL_RWseek(file, 14, RW_SEEK_SET) != 14 || SDL_ReadLE32(file) < 40) {
        SDL_RWclose(file);
        return NULL;
    }
    const Uint32 width = SDL_ReadLE32(file);
    const Sint32 height = (Sint32)SDL_ReadLE32(file);
    if (!width || width > 4096 || !height || height < -4096 || height > 4096 || SDL_RWseek(file, 0, RW_SEEK_SET) != 0) {
        SDL_RWclose(file);
        return NULL;
    }
    SDL_Surface *original = SDL_LoadBMP_RW(file, 1);
    if (!original) return NULL;
    SDL_Surface *preview = SDL_ConvertSurfaceFormat(original, SDL_PIXELFORMAT_ARGB8888, 0);
    SDL_FreeSurface(original);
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

static int manager_settings(SDL_Window *owner, const char *directory, char *message, size_t size)
{
    const int lock = bebox_instance_lock(directory);
    if (lock < 0) {
        snprintf(message, size, "%s", errno == EWOULDBLOCK
                 ? "This instance is already running or being edited." : "Could not lock the instance.");
        return -1;
    }

    char config[PATH_MAX];
    bebox_hardware_settings hardware;
    bebox_live_settings runtime;
    int result = -1;
    if (!file_picker_join(config, sizeof config, directory, "bebox.cfg") ||
        bebox_setup_load_settings(config, &hardware, &runtime) != 0) {
        snprintf(message, size, "Could not read the instance configuration.");
    } else {
        const host_settings_mode mode = bebox_instance_has_checkpoint(directory)
            ? HOST_SETTINGS_SUSPENDED : HOST_SETTINGS_STOPPED;
        result = run_instance_settings(owner, &hardware, &runtime, mode, directory, config,
                                       manager_interrupted);
        if (result == 1)
            snprintf(message, size, "Settings saved.");
        else if (result == -1)
            snprintf(message, size, "Could not open the instance settings.");
        else
            message[0] = 0;
    }
    close(lock);
    return result;
}

/* A positive result of 2 starts a one-time hard-disk-only boot. */
static int manager_boot_settings(SDL_Window *window, const char *directory, char *message, size_t size)
{
    const int lock = bebox_instance_lock(directory);
    if (lock < 0) {
        snprintf(message, size, "Close the other window using this instance, then try again.");
        return -1;
    }
    int result = 0;
    char path[PATH_MAX];
    bebox_cfg config;
    bebox_cfg_init(&config);
    if (bebox_instance_has_checkpoint(directory)) {
        snprintf(message, size, "Resume and shut down this instance before changing its boot settings.");
    } else if (!file_picker_join(path, sizeof path, directory, "bebox.cfg") ||
               bebox_cfg_parse_file(&config, path) != 0) {
        snprintf(message, size, "Could not read the instance settings.");
    } else {
        const SDL_MessageBoxButtonData actions[] = {
            {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
            {0, 3, "Boot Target..."},
            {0, 1, "Boot Method..."}
        };
        const char *method = config.hobbit ? "Hobbit" :
            !config.hle && (*config.rom || *config.romdump) ? "BeBox ROM" : "Direct Boot";
        char summary[192];
        snprintf(summary, sizeof summary, "Boot method: %s. Boot target: %s.", method,
                 config.boot_disk_only ? "Hard disks only" : "Configured drives");
        const int action = paint_offer(window, "Boot Settings", summary, actions,
                                       config.hobbit ? 2 : 3, manager_interrupted);
        if (action == 3) {
            const SDL_MessageBoxButtonData targets[] = {
                {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
                {0, 3, config.boot_disk_only ? "All Drives" : "Hard Disks Only"},
                {0, 1, "Try Hard Disk"}
            };
            const int target = paint_offer(window, "Boot Target",
                "Try the hard disk without mounting CDs or floppies, or change the default for future cold starts.",
                targets, 3, manager_interrupted);
            if (target == 1) {
                result = 2;
            } else if (target == 3) {
                result = bebox_setup_save_boot_target(path, !config.boot_disk_only) == 0 ? 1 : -1;
                snprintf(message, size, "%s", result == 1 ? "Boot target saved." : "Could not save the boot target.");
            } else if (target < 0) result = target;
        } else if (action == 1) {
            const SDL_MessageBoxButtonData methods[] = {
                {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
                {0, 3, "Direct Boot"},
                {0, 1, "Use BeBox ROM"}
            };
            const int choice = paint_offer(window, "Boot Method", "Choose how this instance starts.",
                                           methods, 3, manager_interrupted);
            char folder[sizeof config.rom] = "";
            int ready = choice == 3;
            if (choice == 1) {
                snprintf(folder, sizeof folder, "%s", config.rom);
                if (!*folder) bebox_app_load_rom_directory(folder, sizeof folder);
                ready = run_file_picker(window, folder, FILE_PICK_FIRMWARE,
                                        folder, sizeof folder, manager_interrupted);
            }
            if (ready == 1) {
                result = bebox_setup_save_boot(path, choice == 1 ? BEBOX_BOOT_ROM : BEBOX_BOOT_DIRECT,
                                               folder, message, size) == 0 ? 1 : -1;
                if (result == 1) snprintf(message, size, "Boot method saved.");
            } else if (ready < 0 || choice < 0) {
                result = ready < 0 ? ready : choice;
                if (result == -1) snprintf(message, size, "Could not open the ROM picker.");
            }
        } else if (action < 0) result = action;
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
#if defined(BEBOX_HAVE_SDL2)
    char root[PATH_MAX];
    const int root_status = bebox_instances_root(root, sizeof root);
    if (root_status < 0) {
        fprintf(stderr, "bebox: cannot open the instance library (%s)\n", strerror(errno));
        return -1;
    }
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "bebox: cannot initialize instance manager video (%s)\n", SDL_GetError());
        return -1;
    }

    SDL_Window *window = ui_create_window("Blink603 Instances", SDL_WINDOWPOS_CENTERED,
                                          SDL_WINDOWPOS_CENTERED, HOST_MANAGER_WIDTH, HOST_MANAGER_HEIGHT,
                                          SDL_WINDOW_HIDDEN | SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_RESIZABLE);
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
    SDL_SetWindowData(window, dialog_cache_key, &dialog);

    const Uint32 id = SDL_GetWindowID(window);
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
    SDL_StopTextInput();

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
                SDL_RaiseWindow(window);
            }
        }

        int width, height;
        SDL_GetWindowSize(window, &width, &height);
        if (width < HOST_MANAGER_MIN_WIDTH) width = HOST_MANAGER_MIN_WIDTH;
        if (height < HOST_MANAGER_MIN_HEIGHT) height = HOST_MANAGER_MIN_HEIGHT;
        if ((unsigned)width != dialog.width || (unsigned)height != dialog.height) {
            if (SDL_RenderSetLogicalSize(dialog.renderer, width, height) != 0) break;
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
            SDL_FreeSurface(preview);
            preview = *instance_path ? manager_load_preview(instance_path) : NULL;
            strcpy(detail_path, instance_path);
            char config[PATH_MAX];
            have_details = *instance_path && file_picker_join(config, sizeof config, instance_path, "bebox.cfg") &&
                           bebox_setup_load_settings(config, &hardware, &runtime) == 0;
            details_stale = 0;
        }
        const int can_add_cd = have_details && !shown[selected]->suspended && manager_cd_drive_slot(&hardware) >= 0;
        const int has_startup_issue = count && *failed_start && !strcmp(failed_start, shown[selected]->id);
        refilter = 0;
        if (redraw) {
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
        if (!ui_wait_event(&event)) continue;
        int command = 0, close = event.type == SDL_QUIT;
        const char *launch_id = NULL;
        int resume = 0, try_hard_disk = 0;
        if (event.type == SDL_RENDER_DEVICE_RESET || event.type == SDL_RENDER_TARGETS_RESET) {
            if (event.type == SDL_RENDER_DEVICE_RESET) ui_raster_free(&dialog.raster);
            redraw = 1;
            continue;
        }
        const int menu_action = ui_app_menu_action(&event);
        if (menu_action == UI_MENU_ABOUT) {
            command = HOST_MANAGER_ABOUT;
        } else if (menu_action == UI_MENU_PREFERENCES) {
            command = HOST_MANAGER_PREFERENCES;
        } else if (event.type == SDL_WINDOWEVENT && event.window.windowID == id) {
            if (event.window.event == SDL_WINDOWEVENT_CLOSE) close = 1;
            if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                pressed = 0;
                if (menu) {
                    menu = 0;
                    redraw = 1;
                }
            }
            if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) details_stale = redraw = 1;
            if (event.window.event == SDL_WINDOWEVENT_EXPOSED ||
                event.window.event == SDL_WINDOWEVENT_RESTORED ||
                event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED
#if SDL_VERSION_ATLEAST(2, 0, 18)
                || event.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED
#endif
            ) redraw = 1;
        } else if (event.type == SDL_KEYDOWN && event.key.windowID == id) {
            const SDL_Keycode key = event.key.keysym.sym;
            const unsigned mods = event.key.keysym.mod;
            const int shortcut = (mods & (KMOD_CTRL | KMOD_GUI)) != 0;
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
                    SDL_StopTextInput();
                    refilter = 1;
                } else close = 1;
            } else if (key == SDLK_COMMA && shortcut) {
                command = HOST_MANAGER_PREFERENCES;
            } else if ((key == SDLK_f && shortcut) || (key == SDLK_TAB && !searching)) {
                command = HOST_MANAGER_SEARCH;
            } else if (key == SDLK_n && shortcut) command = HOST_MANAGER_NEW;
            else if (key == SDLK_e && shortcut) command = HOST_MANAGER_SETTINGS;
            else if (key == SDLK_c && shortcut && (mods & KMOD_SHIFT)) {
                if (SDL_SetClipboardText(*instance_path ? instance_path : root) == 0)
                    snprintf(message, sizeof message, "Folder path copied.");
            }
            else if (key == SDLK_F2) command = HOST_MANAGER_RENAME;
            else if (searching && (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_TAB)) {
                searching = 0;
                SDL_StopTextInput();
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
        } else if (event.type == SDL_TEXTINPUT && event.text.windowID == id) {
            if (searching) {
                if (count) strcpy(wanted, shown[selected]->id);
                media_path_insert(query, sizeof query, &search_edit, event.text.text, 0, message, sizeof message);
                refilter = redraw = 1;
            }
        } else if (event.type == SDL_MOUSEMOTION && event.motion.windowID == id && menu) {
            const int hit = host_manager_menu_hit(menu, width, height, event.motion.x, event.motion.y);
            if (hit != menu_focus && host_manager_menu_enabled(hit, child != 0, *instance_path != 0, can_add_cd)) {
                menu_focus = hit;
                redraw = 1;
            }
        } else if (event.type == SDL_MOUSEWHEEL && event.wheel.windowID == id && !menu && count) {
            selected = file_picker_move(selected, count, event.wheel.y > 0 ? -1 : event.wheel.y < 0);
            redraw = 1;
        } else if ((event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) &&
                   event.button.windowID == id && event.button.button == SDL_BUTTON_LEFT) {
            unsigned row = 0;
            const int hit = menu
                ? host_manager_menu_hit(menu, width, height, event.button.x, event.button.y)
                : host_manager_hit(width, height, event.button.x, event.button.y, &row, has_startup_issue);
            if (event.type == SDL_MOUSEBUTTONDOWN) {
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
                        SDL_StopTextInput();
                    }
                    redraw = 1;
                }
                pressed = 0;
            }
        } else if (event.type == SDL_DROPFILE || event.type == SDL_DROPTEXT) {
            SDL_free(event.drop.file);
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
            const int saved = ui_run_preferences(window, manager_interrupted);
            if (saved == -2 && !child) { result = 0; break; }
            if (saved < 0)
                snprintf(message, sizeof message, "Could not open preferences.");
            else if (saved > 0)
                snprintf(message, sizeof message, "Preferences saved.");
            redraw = 1;
        } else if (command == HOST_MANAGER_LIBRARY_MENU || command == HOST_MANAGER_APP_MENU ||
                   (command == HOST_MANAGER_INSTANCE_MENU && *instance_path)) {
            menu = menu == command ? 0 : command;
            menu_focus = manager_step_menu(menu, 0, 1, child != 0, *instance_path != 0, can_add_cd);
            if (searching) {
                searching = 0;
                SDL_StopTextInput();
            }
        } else if (command == HOST_MANAGER_SEARCH) {
            searching = 1;
            search_edit = (host_path_edit){strlen(query), *query != 0};
            SDL_StartTextInput();
        } else if ((command == HOST_MANAGER_NEW || command == HOST_MANAGER_RENAME) && !child &&
            (command == HOST_MANAGER_NEW || count)) {
            const int rename = command == HOST_MANAGER_RENAME;
            if (searching) SDL_StopTextInput();
            searching = 0;
            if (rename) {
                char name[BEBOX_INSTANCE_NAME_SIZE], directory[PATH_MAX];
                snprintf(name, sizeof name, "%s", shown[selected]->name);
                if (bebox_instance_path(directory, sizeof directory, root, shown[selected]->id) != 0) {
                    snprintf(message, sizeof message, "Could not locate the instance.");
                    continue;
                }
                const int named = manager_rename_dialog(window, name, directory);
                if (named == -2) { result = 0; break; }
                if (named <= 0) {
                    if (named < 0) snprintf(message, sizeof message, "Could not open the instance name dialog.");
                    continue;
                }
                memcpy(wanted, shown[selected]->id, sizeof wanted);
                snprintf(message, sizeof message, "Instance renamed.");
            } else {
                const int created = run_instance_wizard(window, root, wanted, manager_interrupted);
                if (created == -2) { result = 0; break; }
                if (created < 0) snprintf(message, sizeof message, "Could not open instance setup.");
                else if (created > 0) {
                    if (created == SETUP_CREATED_AND_START) launch_id = wanted;
                    snprintf(message, sizeof message, "Instance created.");
                    query[0] = 0;
                    search_edit = (host_path_edit){0};
                } else message[0] = 0;
            }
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
        } else if (command == HOST_MANAGER_BOOT_SETTINGS && !child && count && *instance_path) {
            const int changed = manager_boot_settings(window, instance_path, message, sizeof message);
            if (changed == -2) { result = 0; break; }
            if (changed == 2) {
                launch_id = shown[selected]->id;
                try_hard_disk = 1;
            } else if (changed == 1) {
                details_stale = redraw = 1;
            }
        } else if (command == HOST_MANAGER_SETTINGS && !child && count) {
            char directory[PATH_MAX];
            memcpy(wanted, shown[selected]->id, sizeof wanted);
            const int was_searching = searching;
            if (was_searching) SDL_StopTextInput();
            if (bebox_instance_path(directory, sizeof directory, root, wanted) != 0) {
                snprintf(message, sizeof message, "Could not locate the instance directory.");
            } else {
                const int edited = manager_settings(window, directory, message, sizeof message);
                if (edited == -2) { result = 0; break; }
                if (edited == 1) {
                    if (bebox_instances_list(root, &items, &total) != 0)
                        snprintf(message, sizeof message, "Could not refresh the instance library.");
                    refilter = details_stale = 1;
                }
            }
            if (was_searching) SDL_StartTextInput();
        } else if (command == HOST_MANAGER_START && !child && count) {
            launch_id = shown[selected]->id;
            resume = shown[selected]->suspended;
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
    manager_stop_child(child);
    if (startup_fd >= 0) close(startup_fd);
    if (installed_int) sigaction(SIGINT, &old_int, NULL);
    if (installed_term) sigaction(SIGTERM, &old_term, NULL);
    SDL_FreeSurface(preview);
    free(shown);
    free(items);
    if (window) {
        SDL_StopTextInput();
        SDL_SetWindowData(window, dialog_cache_key, NULL);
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
