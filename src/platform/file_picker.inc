/* Shared SDL file chooser. Included by plat_posix.c inside BEBOX_HAVE_SDL3. */
#include "disk/disk.h"
#include "platform/native_file_picker.h"

struct file_picker_list {
    host_file_entry *entries;
    size_t count, capacity;
};

static int file_picker_matches(enum file_picker_kind kind, const char *path, mode_t mode)
{
    if (file_picker_chooses_folder(kind)) return S_ISDIR(mode);
    return S_ISREG(mode) && (kind != FILE_PICK_CD || bebox_path_is_cd(path)) &&
           (kind != FILE_PICK_DISK || !bebox_path_is_cd(path));
}

static void file_picker_clear(struct file_picker_list *list)
{
    for (size_t i = 0; i < list->count; ++i) free(list->entries[i].name);
    free(list->entries);
    *list = (struct file_picker_list){0};
}

static int file_picker_compare(const void *a, const void *b)
{
    const host_file_entry *left = a, *right = b;
    if (left->directory != right->directory) return right->directory - left->directory;
    return strcmp(left->name, right->name);
}

static int file_picker_join(char *out, size_t capacity, const char *directory, const char *name)
{
    const int n = snprintf(out, capacity, "%s%s%s", directory,
                           strcmp(directory, "/") == 0 ? "" : "/", name);
    return n >= 0 && (size_t)n < capacity;
}

static int file_picker_scan(const char *directory, enum file_picker_kind kind, struct file_picker_list *list)
{
    plat_dir *dir = plat_dir_open(directory);
    if (!dir) return 0;

    char name[NAME_MAX + 1], path[PATH_MAX];
    int ok = 1;
    while (plat_dir_next(dir, name, sizeof name, NULL)) {
        if (!strcmp(name, ".") || !strcmp(name, "..") || strpbrk(name, "\r\n")) continue;
        struct stat info;
        if (!file_picker_join(path, sizeof path, directory, name) || stat(path, &info) != 0) continue;
        const int is_dir = S_ISDIR(info.st_mode);
        if (!is_dir && !file_picker_matches(kind, name, info.st_mode)) continue;

        if (list->count == list->capacity) {
            if (list->capacity > SIZE_MAX / 2 / sizeof *list->entries) { ok = 0; break; }
            const size_t capacity = list->capacity ? list->capacity * 2 : 32;
            host_file_entry *entries = realloc(list->entries, capacity * sizeof *entries);
            if (!entries) { ok = 0; break; }
            list->entries = entries;
            list->capacity = capacity;
        }
        char *copy = strdup(name);
        if (!copy) { ok = 0; break; }
        list->entries[list->count++] = (host_file_entry){copy, is_dir};
    }
    plat_dir_close(dir);
    if (ok && list->count > 1)
        qsort(list->entries, list->count, sizeof *list->entries, file_picker_compare);
    return ok;
}

static int file_picker_enter(char *directory, const char *requested, enum file_picker_kind kind,
                             struct file_picker_list *list)
{
    struct file_picker_list next = {0};
    char resolved[PATH_MAX];
    if (!realpath(requested, resolved) || !file_picker_scan(resolved, kind, &next)) {
        file_picker_clear(&next);
        return 0;
    }
    file_picker_clear(list);
    *list = next;
    strcpy(directory, resolved);
    return 1;
}

static void file_picker_initial_dir(const char *current, char *start, size_t size)
{
    strcpy(start, ".");
    if (!current || !*current || strlen(current) >= size) return;
    struct stat info;
    if (stat(current, &info) == 0 && S_ISDIR(info.st_mode)) {
        strcpy(start, current);
        return;
    }
    const char *slash = strrchr(current, '/');
    if (slash) {
        const size_t length = slash == current ? 1 : (size_t)(slash - current);
        memcpy(start, current, length);
        start[length] = 0;
    }
}

static size_t file_picker_move(size_t selected, size_t count, int step)
{
    if (!count) return 0;
    if (step < 0) {
        const size_t distance = (size_t)-step;
        return distance > selected ? 0 : selected - distance;
    }
    const size_t distance = (size_t)step;
    return distance >= count - selected ? count - 1 : selected + distance;
}

/* 1 copies a selected image, 0 cancels, -1 fails, -2 closes or interrupts the owner.
 * current seeds the directory and may alias output. The draft changes only on success. */
static int run_sdl_file_picker(SDL_Window *owner, const char *current, enum file_picker_kind kind,
                               const char *title, char *output, size_t capacity,
                               int (*interrupted)(void))
{
    const int choose_folder = file_picker_chooses_folder(kind);
    struct ui_dialog dialog;
    if (!ui_modal_open(&dialog, owner, title, HOST_FILE_WIDTH, HOST_FILE_HEIGHT)) return -1;
    const Uint32 id = SDL_GetWindowID(dialog.window);
    struct file_picker_list list = {0};
    char directory[PATH_MAX], requested[PATH_MAX];
    file_picker_initial_dir(current, requested, sizeof requested);
    int result = -1;
    if (!dialog.renderer || (!file_picker_enter(directory, requested, kind, &list) &&
                   !file_picker_enter(directory, ".", kind, &list) &&
                   !file_picker_enter(directory, "/", kind, &list))) goto cleanup;

    size_t selected = 0, offset = 0;
    if (!choose_folder && current && *current) {
        const char *name = strrchr(current, '/');
        name = name ? name + 1 : current;
        for (size_t i = 0; i < list.count; ++i) {
            if (!strcmp(list.entries[i].name, name)) { selected = i; break; }
        }
    }
    const char *error = "";
    int focus = HOST_FILE_LIST;
    for (;;) {
        if (interrupted && interrupted()) { result = -2; break; }
        if (selected < offset) offset = selected;
        if (selected >= offset + HOST_FILE_VISIBLE) offset = selected - HOST_FILE_VISIBLE + 1;
        host_ui_canvas canvas = ui_dialog_begin(&dialog);
        if (!canvas.pixels) break;
        host_file_draw(canvas, directory,
                        list.entries, list.count, offset, selected, focus, error, choose_folder);
        if (ui_dialog_present(&dialog) != 0) break;

        SDL_Event event;
        const int next = ui_modal_wait(&dialog, &event, interrupted);
        if (next == UI_DIALOG_IDLE) continue;
        if (next != UI_DIALOG_EVENT) { result = next == UI_DIALOG_ABORTED ? -2 : 0; break; }

        int action = -1;
        int motion = 0;
        int enter_entry = 0;
        if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == id) {
            const SDL_Keycode key = event.key.key;
            if (key == SDLK_ESCAPE) { result = 0; break; }
            if (key == SDLK_TAB) {
                const int step = (event.key.mod & SDL_KMOD_SHIFT) ? HOST_FILE_FOCUS_COUNT - 1 : 1;
                focus = (focus + step) % HOST_FILE_FOCUS_COUNT;
            } else if (key == SDLK_BACKSPACE) action = HOST_FILE_PARENT;
            else if (!event.key.repeat && (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE)) {
                enter_entry = focus == HOST_FILE_LIST;
                action = focus == HOST_FILE_LIST ? HOST_FILE_OPEN : focus;
            } else if (focus == HOST_FILE_LIST) {
                if (key == SDLK_UP) motion = -1;
                if (key == SDLK_DOWN) motion = 1;
                if (key == SDLK_PAGEUP) motion = -HOST_FILE_VISIBLE;
                if (key == SDLK_PAGEDOWN) motion = HOST_FILE_VISIBLE;
                if (key == SDLK_HOME) selected = 0;
                if (key == SDLK_END && list.count) selected = list.count - 1;
            }
        } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.windowID == id &&
                   event.button.button == SDL_BUTTON_LEFT) {
            unsigned row = 0;
            action = host_file_hit(event.button.x, event.button.y, &row);
            if (action == HOST_FILE_LIST) {
                if (offset + row >= list.count) continue;
                focus = HOST_FILE_LIST;
                selected = offset + row;
                action = event.button.clicks >= 2 ? HOST_FILE_OPEN : -1;
                enter_entry = 1;
            } else if (action == HOST_FILE_SCROLL_UP || action == HOST_FILE_SCROLL_DOWN) {
                if (action == HOST_FILE_SCROLL_UP && offset) motion = -HOST_FILE_VISIBLE;
                if (action == HOST_FILE_SCROLL_DOWN && offset + HOST_FILE_VISIBLE < list.count)
                    motion = HOST_FILE_VISIBLE;
            }
        } else if (event.type == SDL_EVENT_MOUSE_WHEEL && event.wheel.windowID == id) {
            const int up = (event.wheel.y > 0) != (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED);
            if (event.wheel.y) motion = up ? -3 : 3;
        }

        if (motion) {
            focus = HOST_FILE_LIST;
            selected = file_picker_move(selected, list.count, motion);
        }
        if (action == HOST_FILE_CANCEL) { result = 0; break; }
        if (action == HOST_FILE_OPEN && choose_folder && !enter_entry) {
            const size_t length = strlen(directory) + 1;
            if (length > capacity || strpbrk(directory, "\r\n")) {
                error = "The folder path cannot be saved.";
                continue;
            }
            memcpy(output, directory, length);
            result = 1;
            break;
        }
        if (action == HOST_FILE_PARENT) {
            if (!strcmp(directory, "/")) continue;
            const char *slash = strrchr(directory, '/');
            const size_t length = slash == directory ? 1 : (size_t)(slash - directory);
            memcpy(requested, directory, length);
            requested[length] = 0;
        } else if (action == HOST_FILE_HOME) {
            const char *home = getenv("HOME");
            if (!home || strlen(home) >= sizeof requested) {
                error = "The home folder is unavailable.";
                continue;
            }
            strcpy(requested, home);
        } else if (action == HOST_FILE_OPEN && list.count) {
            const host_file_entry *entry = &list.entries[selected];
            if (!file_picker_join(requested, sizeof requested, directory, entry->name) ||
                (!entry->directory && strlen(requested) >= capacity)) {
                error = "The selected path is too long.";
                continue;
            }
            if (!entry->directory) {
                if (strpbrk(requested, "\r\n")) {
                    error = "The selected path contains a line break.";
                    continue;
                }
                strcpy(output, requested);
                result = 1;
                break;
            }
        } else continue;

        if (!file_picker_enter(directory, requested, kind, &list)) {
            error = "Could not open that folder.";
            continue;
        }
        focus = HOST_FILE_LIST;
        selected = offset = 0;
        error = "";
    }
cleanup:
    file_picker_clear(&list);
    return ui_modal_close(&dialog, result);
}

#if defined(__APPLE__) || defined(__linux__)
int native_file_pick_copy(const struct native_file_request *request, const char *path)
{
    struct stat info;
    if (!path || path[0] != '/' || strpbrk(path, "\r\n") ||
        strlen(path) >= request->capacity || stat(path, &info) != 0 ||
        !file_picker_matches(request->kind, path, info.st_mode))
        return NATIVE_PICK_INVALID;
    strcpy(request->output, path);
    return NATIVE_PICK_SELECTED;
}

struct picker_wait {
    SDL_Window *owner;
    int (*interrupted)(void);
    SDL_Event close_event;
};

static int wait_for_native_picker(void *opaque)
{
    struct picker_wait *wait = opaque;
    if (wait->interrupted && wait->interrupted()) return 1;
    SDL_Event event;
    if (!SDL_WaitEventTimeout(&event, 25)) return 0;
    if (event.type == SDL_EVENT_QUIT) {
        wait->close_event = event;
        return 1;
    }
    if (ui_is_window_event(event.type)) {
        SDL_Window *window = SDL_GetWindowFromID(event.window.windowID);
        int is_owner = window && window == wait->owner;
        for (struct ui_dialog *dialog = active_dialog; !is_owner && window && dialog; dialog = dialog->previous)
            is_owner = dialog->owner == window;
        if (is_owner && event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
            wait->close_event = event;
            return 1;
        }
        if (is_owner && ui_window_needs_repaint(event.type))
            repaint_dialog_owner(window);
    }
    return 0;
}
#endif

#if defined(__linux__)
struct sdl_file_pick {
    SDL_AtomicInt refs, ready;
    int result;
    char path[PATH_MAX];
};

static SDL_AtomicInt sdl_file_pick_active;

static void sdl_file_pick_release(struct sdl_file_pick *pick)
{
    if (SDL_AddAtomicInt(&pick->refs, -1) == 1) free(pick);
}

static void SDLCALL sdl_file_pick_finished(void *userdata, const char *const *paths, int filter)
{
    struct sdl_file_pick *pick = userdata;
    if (!paths) {
        pick->result = NATIVE_PICK_UNAVAILABLE;
    } else if (!paths[0] || !*paths[0]) {
        /* SDL 3.2's Zenity driver can pass an empty string for cancellation. */
        pick->result = NATIVE_PICK_CANCELLED;
    } else if (paths[1] || strlen(paths[0]) >= sizeof pick->path) {
        pick->result = NATIVE_PICK_INVALID;
    } else {
        strcpy(pick->path, paths[0]);
        pick->result = NATIVE_PICK_SELECTED;
    }
    SDL_SetAtomicInt(&pick->ready, 1);
    SDL_SetAtomicInt(&sdl_file_pick_active, 0);
    sdl_file_pick_release(pick);
}

static int run_sdl_native_file_picker(const struct native_file_request *request)
{
    /* Keep the portal on the GIO path so closing the owner can close its request.
     * When using Zenity, SDL owns the helper and may complete after the owner closes. */
    const char *driver = SDL_GetHint(SDL_HINT_FILE_DIALOG_DRIVER);
    if ((driver && strcmp(driver, "zenity")) ||
        (!driver && !SDL_SetHint(SDL_HINT_FILE_DIALOG_DRIVER, "zenity")) ||
        !SDL_CompareAndSwapAtomicInt(&sdl_file_pick_active, 0, 1))
        return NATIVE_PICK_UNAVAILABLE;

    struct sdl_file_pick *pick = calloc(1, sizeof *pick);
    const SDL_PropertiesID props = SDL_CreateProperties();
    const int folder = file_picker_chooses_folder(request->kind);
    static const SDL_DialogFileFilter cd_filter = {"CD images", "iso;cue;ISO;CUE"};
    char location[PATH_MAX + 1];
    int ok = pick && props &&
        SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, request->owner) &&
        SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING, request->title);
    if (ok && request->directory) {
        const char *suffix = strcmp(request->directory, "/") ? "/" : "";
        const int length = snprintf(location, sizeof location, "%s%s", request->directory, suffix);
        ok = length > 0 && (size_t)length < sizeof location &&
            SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_LOCATION_STRING, location);
    }
    if (ok && folder)
        ok = SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_ACCEPT_STRING, "Use Folder");
    if (ok && request->kind == FILE_PICK_CD)
        ok = SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, (void *)&cd_filter) &&
            SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, 1);
    if (!ok) {
        SDL_DestroyProperties(props);
        free(pick);
        SDL_SetAtomicInt(&sdl_file_pick_active, 0);
        return NATIVE_PICK_UNAVAILABLE;
    }

    /* The UI and the callback hold separate references. The callback never
     * accesses the window or the caller's output buffer after interruption. */
    SDL_SetAtomicInt(&pick->refs, 2);
    SDL_ShowFileDialogWithProperties(folder ? SDL_FILEDIALOG_OPENFOLDER : SDL_FILEDIALOG_OPENFILE,
                                     sdl_file_pick_finished, pick, props);
    SDL_DestroyProperties(props);

    int interrupted = 0;
    while (!SDL_GetAtomicInt(&pick->ready) && !interrupted)
        interrupted = request->wait(request->context);

    int result = interrupted ? NATIVE_PICK_INTERRUPTED : pick->result;
    if (result == NATIVE_PICK_SELECTED) result = native_file_pick_copy(request, pick->path);
    sdl_file_pick_release(pick);
    return result;
}
#endif

static int run_file_picker(SDL_Window *owner, const char *current, enum file_picker_kind kind,
                           char *output, size_t capacity, int (*interrupted)(void))
{
    struct ui_dialog *dialog = owner ? ui_cached_dialog(owner) : NULL;
    if (dialog) ui_dialog_text_stop(dialog);
    const char *title = kind == FILE_PICK_LIBRARY ? "Choose Instance Library"
        : kind == FILE_PICK_FIRMWARE ? "Choose BeBox Firmware Folder"
        : kind == FILE_PICK_INSTALL_FLOPPIES ? "Choose Hobbit Floppy Folder"
        : kind == FILE_PICK_CD ? "Choose a CD image"
        : kind == FILE_PICK_DISK ? "Choose a hard disk image" : "Choose an image";
#if defined(__APPLE__) || defined(__linux__)
    char initial[PATH_MAX], directory[PATH_MAX];
    file_picker_initial_dir(current, initial, sizeof initial);
    struct picker_wait wait = {.owner = owner, .interrupted = interrupted};
    const struct native_file_request request = {
        .owner = owner, .kind = kind, .title = title,
        .directory = realpath(initial, directory), .output = output, .capacity = capacity,
        .wait = wait_for_native_picker, .context = &wait
    };
    int picked = NATIVE_PICK_UNAVAILABLE;
#if defined(__APPLE__) || defined(BLINK603_HAVE_FILE_PORTAL)
    picked = plat_native_file_pick(&request);
#endif
#if defined(__linux__)
    if (picked == NATIVE_PICK_UNAVAILABLE) picked = run_sdl_native_file_picker(&request);
#endif
    if (picked == NATIVE_PICK_INTERRUPTED && wait.close_event.type &&
        active_dialog && active_dialog->window == owner) {
        active_dialog->pending_close = wait.close_event;
        if (ui_is_window_event(wait.close_event.type) &&
            wait.close_event.window.windowID == SDL_GetWindowID(owner))
            return NATIVE_PICK_CANCELLED;
    }
    if (picked != NATIVE_PICK_UNAVAILABLE) {
        if (picked != NATIVE_PICK_INTERRUPTED &&
            !(SDL_GetWindowFlags(owner) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)))
            ui_modal_focus(owner);
        return picked;
    }
#endif
    return run_sdl_file_picker(owner, current, kind, title, output, capacity, interrupted);
}
