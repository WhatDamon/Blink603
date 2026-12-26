#include "plat.h"
#include "host_ui.h"
#include "system_text.h"
#include "video_layout.h"
#include "platform/net_nat.h"
#include "platform/serial_backend.h"
#include "platform/input_joystick.h"
#include "config/instances.h"
#include "config/guest_tools.h"
#include "core/native_state.h"
#include "blink603_version.h"
#if defined(__APPLE__) && defined(BEBOX_HAVE_SDL3)
#include "app_menu_macos.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>

/* UDP and Linux TAP networking. */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#if defined(__linux__)
#include <linux/if_tun.h>
#include <net/if.h>
#include <sys/ioctl.h>
#endif

#if defined(__APPLE__)
#include <mach/mach_time.h>
#include <libproc.h>
#endif

#if defined(BEBOX_HAVE_SDL3)
#include <SDL3/SDL.h>
#if defined(BEBOX_HAVE_X11)
#include <X11/Xlib.h>
#endif
#if defined(__APPLE__)
void plat_apply_dark_appearance_macos(void);
void plat_dialog_prepare_macos(SDL_Window *window, SDL_Window *owner);
#endif
#endif

#if defined(BEBOX_HAVE_SDL3)
#if defined(__APPLE__)
static Uint32 app_menu_event_type;
static SDL_Window *app_menu_manager;
static int app_menu_manager_running, app_menu_manager_suspended;
static int app_menu_manager_parent;
static char app_menu_manager_path[PATH_MAX];

void plat_request_menu_macos(int action)
{
    if (app_menu_event_type && app_menu_event_type != (Uint32)-1) {
        SDL_Window *focus = SDL_GetKeyboardFocus();
        const Uint32 id = focus ? SDL_GetWindowID(focus) : 0;
        SDL_Event event = {.user = {.type = app_menu_event_type, .windowID = id, .code = action}};
        SDL_PushEvent(&event);
    }
}

void plat_set_manager_parent(int pid)
{
    app_menu_manager_parent = pid;
}
#endif

static int ui_app_menu_action(SDL_Event *event)
{
#if defined(__APPLE__)
    if (app_menu_event_type && event->type == app_menu_event_type) {
        const int action = event->user.code;
        const Uint32 id = event->user.windowID;
        if (action == UI_MENU_MANAGER) return action;
        SDL_Window *focus = SDL_GetKeyboardFocus();
        if (!focus || SDL_GetWindowID(focus) != id || !plat_validate_menu_macos(action, NULL, NULL))
            return -1;
        if (action == UI_MENU_CLOSE) {
            *event = (SDL_Event){.window = {.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED, .windowID = id}};
            return 0;
        }
        if (action >= UI_MENU_CUT && action <= UI_MENU_SELECT_ALL) {
            static const SDL_Keycode keys[] = {SDLK_X, SDLK_C, SDLK_V, SDLK_A};
            *event = (SDL_Event){.key = {.type = SDL_EVENT_KEY_DOWN, .timestamp = SDL_GetTicksNS(), .windowID = id,
                                        .key = keys[action - UI_MENU_CUT], .mod = SDL_KMOD_GUI}};
            return 0;
        }
        return action;
    }
#else
    (void)event;
#endif
    return 0;
}

static SDL_Surface *ui_load_app_icon(void)
{
    static const unsigned char icon[] = {
#include "blink603_window_icon.inc"
    };
    SDL_IOStream *source = SDL_IOFromConstMem(icon, sizeof icon);
    return source ? SDL_LoadBMP_IO(source, 1) : NULL;
}

static SDL_Window *ui_create_window(const char *title, int x, int y, int width, int height, SDL_WindowFlags flags)
{
#if defined(__APPLE__)
    const char *driver = SDL_GetCurrentVideoDriver();
    const int cocoa = driver && !strcmp(driver, "cocoa");
    if (cocoa) plat_apply_dark_appearance_macos();
#endif
    SDL_Window *window = SDL_CreateWindow(title, width, height, flags | SDL_WINDOW_HIDDEN);
    if (!window) {
        fprintf(stderr, "plat: cannot create a window (%s)\n", SDL_GetError());
        return NULL;
    }
    SDL_SetWindowPosition(window, x, y);
#if defined(__APPLE__)
    if (cocoa) {
        if (!app_menu_event_type) app_menu_event_type = SDL_RegisterEvents(1);
        if (app_menu_event_type != (Uint32)-1) plat_install_app_menu_macos();
    }
#else
    SDL_Surface *surface = ui_load_app_icon();
    if (surface) {
        SDL_SetWindowIcon(window, surface);
        SDL_DestroySurface(surface);
    }
#endif
    if (!(flags & SDL_WINDOW_HIDDEN)) SDL_ShowWindow(window);
    return window;
}

struct ui_raster {
    SDL_Texture *texture;
    uint32_t *pixels;
    unsigned width, height, scale;
};

static void ui_raster_free(struct ui_raster *raster)
{
    if (raster->texture) SDL_DestroyTexture(raster->texture);
    free(raster->pixels);
    *raster = (struct ui_raster){0};
}

static unsigned ui_output_scale(SDL_Renderer *renderer, unsigned width, unsigned height)
{
    int output_width, output_height;
    if (!SDL_GetRenderOutputSize(renderer, &output_width, &output_height))
        return 1;
    return output_width > (int)width && output_height > (int)height ? 2u : 1u;
}

static host_ui_canvas ui_raster_begin(struct ui_raster *raster, SDL_Renderer *renderer,
                                     unsigned width, unsigned height, unsigned scale)
{
    if (!width || !height || (scale != 1 && scale != 2) ||
        width > INT_MAX / (sizeof(uint32_t) * scale) || height > (unsigned)INT_MAX / scale ||
        (size_t)height * scale > SIZE_MAX / ((size_t)width * scale * sizeof(uint32_t)))
        return (host_ui_canvas){0};
    if (!raster->texture || raster->width != width || raster->height != height || raster->scale != scale) {
        ui_raster_free(raster);
        raster->texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                            (int)(width * scale), (int)(height * scale));
        if (raster->texture) raster->pixels = malloc((size_t)width * height * scale * scale * sizeof(uint32_t));
        if (!raster->pixels) {
            ui_raster_free(raster);
            return (host_ui_canvas){0};
        }
        raster->width = width;
        raster->height = height;
        raster->scale = scale;
        SDL_SetTextureScaleMode(raster->texture, SDL_SCALEMODE_LINEAR);
    }
    return (host_ui_canvas){.pixels = raster->pixels, .stride = width * scale, .scale = scale};
}

static int ui_raster_upload(const struct ui_raster *raster)
{
    return SDL_UpdateTexture(raster->texture, NULL, raster->pixels,
                             (int)(raster->width * raster->scale * sizeof(uint32_t))) ? 0 : -1;
}

struct ui_dialog {
    struct ui_raster raster;
    SDL_Renderer *renderer;
    unsigned width, height;
    SDL_Window *window, *owner;
    struct ui_dialog *previous;
    SDL_Event pending_close;
    host_text_area text_area;
    host_ime_view ime;
    unsigned text_field;
    Uint64 text_started, composition_ended;
    SDL_Scancode composition_key;
    bool text_dirty, text_read_only;
    const char *drag_value;
    host_path_edit *drag_edit;
    host_text_span drag_span;
    int drag_x;
    Uint64 drag_scroll_at;
};

static bool ui_init_video(void)
{
    SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, "composition");
    return SDL_InitSubSystem(SDL_INIT_VIDEO);
}

static struct ui_dialog ui_dialog_open(SDL_Window *window, unsigned width, unsigned height)
{
    SDL_Renderer *renderer = SDL_CreateRenderer(window, NULL);
    if (!renderer) renderer = SDL_CreateRenderer(window, "software");
    if (!renderer) fprintf(stderr, "plat: cannot create the dialog renderer (%s)\n", SDL_GetError());
    if (renderer && !SDL_SetRenderLogicalPresentation(renderer, (int)width, (int)height, SDL_LOGICAL_PRESENTATION_LETTERBOX)) {
        SDL_DestroyRenderer(renderer);
        renderer = NULL;
    }
    return (struct ui_dialog){.window = window, .renderer = renderer, .width = width, .height = height};
}

static void ui_dialog_clear_preedit(struct ui_dialog *dialog)
{
    SDL_free((void *)dialog->ime.text);
    dialog->ime = (host_ime_view){0};
}

static void ui_dialog_text_stop(struct ui_dialog *dialog)
{
    dialog->drag_edit = NULL;
    if (dialog->window && SDL_TextInputActive(dialog->window)) {
        SDL_ClearComposition(dialog->window);
        SDL_StopTextInput(dialog->window);
        SDL_SetTextInputArea(dialog->window, NULL, 0);
    }
    ui_dialog_clear_preedit(dialog);
    dialog->text_started = 0;
    dialog->composition_ended = 0;
    dialog->composition_key = SDL_SCANCODE_UNKNOWN;
    dialog->text_dirty = true;
}

static void ui_dialog_text_focus(struct ui_dialog *dialog, unsigned field)
{
    if (dialog->text_field == field) return;
    ui_dialog_text_stop(dialog);
    dialog->text_field = field;
}

static void ui_text_drag_begin(struct ui_dialog *dialog, unsigned field, const char *value,
                               host_path_edit *edit, host_text_span span, int x)
{
    if (dialog->text_field != field)
        *edit = (host_path_edit){.caret = strlen(value)};
    ui_dialog_text_focus(dialog, field);
    host_path_pointer(value, edit, span, x, 0, 0);
    dialog->drag_value = value;
    dialog->drag_edit = edit;
    dialog->drag_span = span;
    dialog->drag_x = x;
    dialog->drag_scroll_at = 0;
    dialog->text_dirty = true;
}

static void ui_text_drag_scroll(struct ui_dialog *dialog)
{
    if (!dialog->drag_edit) return;
    const int x = dialog->drag_x;
    const host_text_span span = dialog->drag_span;
    const Uint64 now = SDL_GetTicks();
    if (x >= (int)span.x && x < (int)(span.x + span.width)) {
        dialog->drag_scroll_at = 0;
        return;
    }
    if (now < dialog->drag_scroll_at) return;
    dialog->drag_scroll_at = now + 45;
    if (host_path_pointer(dialog->drag_value, dialog->drag_edit, span, x, 1, 1))
        dialog->text_dirty = true;
}

/* SDL supplies drag motion and button-up to the initiating window. */
static bool ui_text_drag_event(struct ui_dialog *dialog, const SDL_Event *event)
{
    if (!dialog->drag_edit) return false;
    const Uint32 id = SDL_GetWindowID(dialog->window);
    if (event->type == SDL_EVENT_MOUSE_MOTION && event->motion.windowID == id) {
        if (!(event->motion.state & SDL_BUTTON_LMASK)) {
            dialog->drag_edit = NULL;
            return false;
        }
        const int x = (int)event->motion.x;
        if (x != dialog->drag_x) {
            dialog->drag_x = x;
            if (host_path_pointer(dialog->drag_value, dialog->drag_edit, dialog->drag_span, x, 1, 0))
                dialog->text_dirty = true;
        }
        return true;
    }
    if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.button == SDL_BUTTON_LEFT) {
        if (event->button.windowID == id && (int)event->button.x != dialog->drag_x &&
            host_path_pointer(dialog->drag_value, dialog->drag_edit, dialog->drag_span,
                              (int)event->button.x, 1, 0))
            dialog->text_dirty = true;
        dialog->drag_edit = NULL;
        return true;
    }
    if (event->type == SDL_EVENT_KEY_DOWN || event->type == SDL_EVENT_TEXT_INPUT ||
        event->type == SDL_EVENT_DROP_FILE)
        dialog->drag_edit = NULL;
    return false;
}

static bool ui_composition_commit_queued(Uint32 window)
{
    SDL_Event queued[16];
    const int count = SDL_PeepEvents(queued, SDL_arraysize(queued), SDL_PEEKEVENT,
                                     SDL_EVENT_FIRST, SDL_EVENT_LAST);
    for (int i = 0; i < count; ++i) {
        const SDL_Event *event = &queued[i];
        if (event->type == SDL_EVENT_TEXT_INPUT && event->text.windowID == window) return true;
        if ((event->type == SDL_EVENT_KEY_DOWN && event->key.windowID == window) ||
            (event->type == SDL_EVENT_WINDOW_FOCUS_LOST && event->window.windowID == window) ||
            (event->type == SDL_EVENT_TEXT_EDITING && event->edit.windowID == window &&
             event->edit.text && *event->edit.text))
            break;
    }
    return false;
}

static bool ui_dialog_text_event(struct ui_dialog *dialog, const SDL_Event *event)
{
    const Uint32 id = SDL_GetWindowID(dialog->window);
    if (event->type == SDL_EVENT_WINDOW_FOCUS_GAINED && event->window.windowID == id) {
        dialog->text_dirty = true;
    } else if ((event->type == SDL_EVENT_WINDOW_FOCUS_LOST && event->window.windowID == id) ||
               (((event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.windowID == id) ||
                (event->type == SDL_EVENT_DROP_FILE && event->drop.windowID == id)) && dialog->ime.text)) {
        ui_dialog_text_stop(dialog);
    }

    if (event->type == SDL_EVENT_TEXT_EDITING || event->type == SDL_EVENT_TEXT_INPUT) {
        const Uint32 target = event->type == SDL_EVENT_TEXT_EDITING ? event->edit.windowID : event->text.windowID;
        if (target != id || !dialog->text_started || event->common.timestamp < dialog->text_started)
            return true;
        if (dialog->ime.text) dialog->composition_ended = event->common.timestamp;
        ui_dialog_clear_preedit(dialog);
        if (event->type == SDL_EVENT_TEXT_EDITING && event->edit.text && *event->edit.text) {
            char *preedit = SDL_strdup(event->edit.text);
            if (preedit) dialog->ime = host_ime_editing(preedit, event->edit.start, event->edit.length);
        }
        dialog->text_dirty = true;
        return event->type == SDL_EVENT_TEXT_EDITING;
    }

    if ((event->type != SDL_EVENT_KEY_DOWN && event->type != SDL_EVENT_KEY_UP) ||
        event->key.windowID != id ||
        (!dialog->text_started && !(dialog->text_field && dialog->text_read_only)))
        return false;

    if (event->type == SDL_EVENT_KEY_UP) {
        if (event->key.scancode == dialog->composition_key)
            dialog->composition_key = SDL_SCANCODE_UNKNOWN;
        dialog->composition_ended = 0;
        return false;
    }

#if defined(__APPLE__)
    /* Cocoa hands SDL the physical key as well as firing an AppKit menu equivalent.
     * The translated menu event has no scancode. Only that event edits the field. */
    if (app_menu_event_type && app_menu_event_type != (Uint32)-1 &&
        event->key.scancode != SDL_SCANCODE_UNKNOWN &&
        (event->key.mod & SDL_KMOD_GUI) &&
        !(event->key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_SHIFT))) {
        const SDL_Keycode key = event->key.key;
        if (key == SDLK_A || key == SDLK_C || key == SDLK_V || key == SDLK_X)
            return true;
    }
#endif

    /* A backend can clear preedit before forwarding the key that ended it.
     * Raw timestamps and an already queued commit cover both arrival orders. */
    const bool ending = dialog->composition_ended &&
        (event->key.timestamp <= dialog->composition_ended ||
         ui_composition_commit_queued(id));
    dialog->composition_ended = 0;
    if (dialog->ime.text || ending || (event->key.repeat && event->key.scancode == dialog->composition_key)) {
        dialog->composition_key = event->key.scancode;
        if (event->key.key == SDLK_ESCAPE) {
            SDL_ClearComposition(dialog->window);
            ui_dialog_clear_preedit(dialog);
            dialog->text_dirty = true;
        }
        return true;
    }
    return false;
}

static host_ui_canvas ui_dialog_begin(struct ui_dialog *dialog)
{
    dialog->text_area = (host_text_area){0};
    host_ui_canvas canvas = ui_raster_begin(&dialog->raster, dialog->renderer, dialog->width, dialog->height,
                                            ui_output_scale(dialog->renderer, dialog->width, dialog->height));
    canvas.text_area = &dialog->text_area;
    if (dialog->text_field) canvas.ime = &dialog->ime;
    return canvas;
}

static void ui_dialog_update_text_area(struct ui_dialog *dialog)
{
    const host_text_area area = dialog->text_area;
    if (!dialog->text_field || dialog->text_read_only || !area.w ||
        SDL_GetKeyboardFocus() != dialog->window) return;

    float left, top, right, bottom, caret, unused;
    if (!SDL_RenderCoordinatesToWindow(dialog->renderer, area.x, area.y, &left, &top) ||
        !SDL_RenderCoordinatesToWindow(dialog->renderer, area.x + area.w, area.y + area.h, &right, &bottom) ||
        !SDL_RenderCoordinatesToWindow(dialog->renderer, area.x + area.caret, area.y, &caret, &unused))
        return;

    SDL_Rect input = {(int)left, (int)top, (int)right - (int)left, (int)bottom - (int)top};
    int offset = (int)caret - input.x;
#if defined(__APPLE__)
    /* Cocoa uses the rectangle's origin and does not read the cursor offset. */
    input.x = (int)caret;
    input.w = 1;
    offset = 0;
#endif
    SDL_Rect old;
    int old_caret;
    if (!SDL_GetTextInputArea(dialog->window, &old, &old_caret) || old.x != input.x || old.y != input.y ||
        old.w != input.w || old.h != input.h || old_caret != offset)
        SDL_SetTextInputArea(dialog->window, &input, offset);

    if (!dialog->text_started) {
        const Uint64 started = SDL_GetTicksNS();
        if (SDL_StartTextInput(dialog->window)) dialog->text_started = started;
    }
}

static int ui_dialog_present_cached(const struct ui_dialog *dialog)
{
    if (!SDL_RenderTexture(dialog->renderer, dialog->raster.texture, NULL, NULL))
        return -1;
    SDL_RenderPresent(dialog->renderer);
    return 0;
}

static int ui_dialog_present(struct ui_dialog *dialog)
{
    dialog->text_dirty = false;
    ui_dialog_update_text_area(dialog);
    if (ui_raster_upload(&dialog->raster) != 0) return -1;
    return ui_dialog_present_cached(dialog);
}

static void ui_dialog_close(struct ui_dialog *dialog)
{
    ui_dialog_text_stop(dialog);
    ui_raster_free(&dialog->raster);
    if (dialog->renderer) SDL_DestroyRenderer(dialog->renderer);
}

enum { UI_DIALOG_IDLE, UI_DIALOG_EVENT, UI_DIALOG_DISMISSED, UI_DIALOG_ABORTED };
static struct ui_dialog *active_dialog;
static SDL_Window *about_window;
static const char dialog_cache_key[] = "blink603.dialog-cache";
static void ui_set_cached_dialog(SDL_Window *window, struct ui_dialog *dialog)
{
    SDL_SetPointerProperty(SDL_GetWindowProperties(window), dialog_cache_key, dialog);
}

static struct ui_dialog *ui_cached_dialog(SDL_Window *window)
{
    return SDL_GetPointerProperty(SDL_GetWindowProperties(window), dialog_cache_key, NULL);
}

static bool ui_is_window_event(Uint32 type)
{
    return type >= SDL_EVENT_WINDOW_FIRST && type <= SDL_EVENT_WINDOW_LAST;
}

static bool ui_window_needs_repaint(Uint32 type)
{
    return type == SDL_EVENT_WINDOW_SHOWN || type == SDL_EVENT_WINDOW_EXPOSED ||
           type == SDL_EVENT_WINDOW_RESTORED ||
           type == SDL_EVENT_WINDOW_RESIZED || type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
           type == SDL_EVENT_WINDOW_DISPLAY_CHANGED || type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED;
}

static void repaint_dialog_owner(SDL_Window *window);
static void video_reset_textures(void);
static int ui_run_about(SDL_Window *owner, int (*interrupted)(void));
static int ui_run_preferences(SDL_Window *owner, int (*interrupted)(void), int allow_library);

static void ui_modal_focus(SDL_Window *window)
{
    SDL_RaiseWindow(window);
#if defined(BEBOX_HAVE_X11)
    /* SDL3 asks the X11 window manager to activate the window. Bare X servers
     * need the application to complete the focus handoff. */
    if (SDL_GetKeyboardFocus() != window) {
        const SDL_PropertiesID properties = SDL_GetWindowProperties(window);
        Display *display = SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
        const Window target = (Window)SDL_GetNumberProperty(properties, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
        XWindowAttributes attributes, root;
        if (display && target && XGetWindowAttributes(display, target, &attributes) &&
            attributes.map_state == IsViewable &&
            XGetWindowAttributes(display, attributes.root, &root) &&
            !(root.all_event_masks & SubstructureRedirectMask)) {
            XSetInputFocus(display, target, RevertToParent, CurrentTime);
            XFlush(display);
        }
    }
#endif
}

static int ui_modal_open(struct ui_dialog *dialog, SDL_Window *owner, const char *title,
                         unsigned width, unsigned height)
{
    const char *driver = SDL_GetCurrentVideoDriver();
    if (!driver || !strcmp(driver, "dummy") || !strcmp(driver, "offscreen")) return 0;
    const SDL_DisplayID display = owner ? SDL_GetDisplayForWindow(owner) : SDL_GetPrimaryDisplay();
    const int center = SDL_WINDOWPOS_CENTERED_DISPLAY(display);
    SDL_Window *window = ui_create_window(title, center, center, width, height,
                                         SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) return 0;
    *dialog = ui_dialog_open(window, width, height);
    if (!dialog->renderer) {
        SDL_DestroyWindow(window);
        return 0;
    }
    struct ui_dialog *parent = owner ? ui_cached_dialog(owner) : NULL;
    if (parent) ui_dialog_text_stop(parent);
    dialog->owner = owner;
    dialog->previous = active_dialog;
    active_dialog = dialog;
    ui_set_cached_dialog(window, dialog);
#if defined(__APPLE__)
    plat_dialog_prepare_macos(window, owner);
#endif
    /* The innermost event loop owns input while these windows remain independently movable. */
    SDL_ShowWindow(window);
    ui_modal_focus(window);
    return 1;
}

static int ui_wait_event(SDL_Event *event, unsigned timeout)
{
    const char *driver = SDL_GetCurrentVideoDriver();
    if (!driver || strcmp(driver, "x11") != 0) return SDL_WaitEventTimeout(event, timeout);

    /* SDL's X11 wait can send a wakeup event to a window as a modal closes.
     * Polling avoids the stale window that can make Xlib exit with BadWindow. */
    const Uint64 deadline = SDL_GetTicks() + timeout;
    do {
        if (SDL_PollEvent(event)) return 1;
        SDL_Delay(8);
    } while (SDL_GetTicks() < deadline);
    return 0;
}

static int ui_dialog_wait_event(struct ui_dialog *dialog, SDL_Event *event)
{
    if (ui_wait_event(event, dialog->drag_edit ? 25 : 100)) return 1;
    ui_text_drag_scroll(dialog);
    return 0;
}

static int ui_modal_wait(struct ui_dialog *dialog, SDL_Event *event, int (*interrupted)(void))
{
    const Uint32 id = SDL_GetWindowID(dialog->window);
    if (dialog->pending_close.type)
        return dialog->pending_close.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
               dialog->pending_close.window.windowID == id ? UI_DIALOG_DISMISSED : UI_DIALOG_ABORTED;
    if (!ui_dialog_wait_event(dialog, event)) return UI_DIALOG_IDLE;
    const int action = ui_app_menu_action(event);
#if defined(__APPLE__)
    if (action) {
        if (action == UI_MENU_MANAGER && app_menu_manager) {
            SDL_RestoreWindow(dialog->window);
            ui_modal_focus(dialog->window);
        }
        return UI_DIALOG_IDLE;
    }
#else
    (void)action;
#endif
    if (event->type == SDL_EVENT_QUIT) {
        dialog->pending_close = *event;
        return UI_DIALOG_ABORTED;
    }
    if (event->type == SDL_EVENT_RENDER_DEVICE_RESET) video_reset_textures();
    if (ui_is_window_event(event->type)) {
        if (event->window.windowID == id) {
            if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) return UI_DIALOG_DISMISSED;
        } else {
            for (struct ui_dialog *child = dialog; child && child->owner; child = child->previous) {
                if (event->window.windowID != SDL_GetWindowID(child->owner)) continue;
                if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                    dialog->pending_close = *event;
                    return UI_DIALOG_ABORTED;
                }
                if (ui_window_needs_repaint(event->type))
                    repaint_dialog_owner(child->owner);
                break;
            }
            return UI_DIALOG_IDLE;
        }
    }
    if ((event->type == SDL_EVENT_MOUSE_BUTTON_DOWN || event->type == SDL_EVENT_MOUSE_BUTTON_UP) &&
        event->button.windowID != id) {
        if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.button == SDL_BUTTON_LEFT)
            dialog->drag_edit = NULL;
        if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN) ui_modal_focus(dialog->window);
        return UI_DIALOG_IDLE;
    }
    if (ui_dialog_text_event(dialog, event)) return UI_DIALOG_IDLE;
    SDL_ConvertEventToRenderCoordinates(dialog->renderer, event);
    if (ui_text_drag_event(dialog, event)) return UI_DIALOG_IDLE;
    return UI_DIALOG_EVENT;
}

static int ui_modal_close(struct ui_dialog *dialog, int result)
{
    active_dialog = dialog->previous;
    ui_set_cached_dialog(dialog->window, NULL);
    ui_dialog_close(dialog);
    SDL_DestroyWindow(dialog->window);
    if (result == -2 && dialog->pending_close.type && dialog->previous) {
        dialog->previous->pending_close = dialog->pending_close;
        return 0;
    }
    if (dialog->owner && result != -2 &&
        !(SDL_GetWindowFlags(dialog->owner) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)))
        ui_modal_focus(dialog->owner);
    return result;
}

static SDL_Texture *ui_about_icon(SDL_Renderer *renderer)
{
    SDL_Surface *surface = ui_load_app_icon();
    if (!surface) return NULL;
    SDL_Texture *icon = SDL_CreateTextureFromSurface(renderer, surface);
    SDL_DestroySurface(surface);
    if (icon) SDL_SetTextureScaleMode(icon, SDL_SCALEMODE_LINEAR);
    return icon;
}

static int ui_run_about(SDL_Window *owner, int (*interrupted)(void))
{
    if (about_window) {
        ui_modal_focus(about_window);
        return 0;
    }
    struct ui_dialog dialog;
    if (!ui_modal_open(&dialog, owner, "About Blink603", HOST_ABOUT_WIDTH, HOST_ABOUT_HEIGHT)) return -1;
    about_window = dialog.window;
    SDL_Texture *icon = ui_about_icon(dialog.renderer);
    const SDL_FRect logo = {HOST_ABOUT_ICON_X, HOST_ABOUT_ICON_Y, HOST_ABOUT_ICON_SIZE, HOST_ABOUT_ICON_SIZE};
    const int version = SDL_GetVersion();
    char sdl[24];
    snprintf(sdl, sizeof sdl, "%d.%d.%d", SDL_VERSIONNUM_MAJOR(version), SDL_VERSIONNUM_MINOR(version), SDL_VERSIONNUM_MICRO(version));
#if defined(__APPLE__)
    const char *host = "macOS";
#else
    const char *host = SDL_GetPlatform();
#endif
    int result = -1, redraw = 1, pressed = 0;
    for (;;) {
        if (interrupted && interrupted()) { result = -2; break; }
        if (redraw) {
            host_ui_canvas canvas = ui_dialog_begin(&dialog);
            if (!canvas.pixels) break;
            host_about_draw(canvas, BLINK603_VERSION, host, sdl);
            if (ui_raster_upload(&dialog.raster) != 0 ||
                !SDL_RenderTexture(dialog.renderer, dialog.raster.texture, NULL, NULL) ||
                (icon && !SDL_RenderTexture(dialog.renderer, icon, NULL, &logo)))
                break;
            SDL_RenderPresent(dialog.renderer);
            redraw = 0;
        }
        SDL_Event event;
        const int next = ui_modal_wait(&dialog, &event, interrupted);
        if (next == UI_DIALOG_IDLE) continue;
        if (next != UI_DIALOG_EVENT) { result = next == UI_DIALOG_ABORTED ? -2 : 0; break; }
        if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == SDL_GetWindowID(about_window)) {
            const SDL_Keycode key = event.key.key;
            if (!event.key.repeat && (key == SDLK_ESCAPE || key == SDLK_RETURN ||
                key == SDLK_KP_ENTER || key == SDLK_SPACE)) {
                result = 0;
                break;
            }
        } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
            pressed = host_about_close_hit(event.button.x, event.button.y);
        } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
            if (pressed && host_about_close_hit(event.button.x, event.button.y)) { result = 0; break; }
            pressed = 0;
        } else if (ui_is_window_event(event.type)) {
            if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) pressed = 0;
            else if (event.type == SDL_EVENT_WINDOW_EXPOSED ||
                     event.type == SDL_EVENT_WINDOW_RESTORED ||
                     event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
                redraw = 1;
        } else if (event.type == SDL_EVENT_RENDER_DEVICE_RESET || event.type == SDL_EVENT_RENDER_TARGETS_RESET) {
            if (event.type == SDL_EVENT_RENDER_DEVICE_RESET) {
                ui_raster_free(&dialog.raster);
                if (icon) SDL_DestroyTexture(icon);
                icon = ui_about_icon(dialog.renderer);
            }
            redraw = 1;
        }
    }
    if (icon) SDL_DestroyTexture(icon);
    about_window = NULL;
    return ui_modal_close(&dialog, result);
}
#endif

/* Video */

static struct {
    int       open;
    int       width, height, ui_rows, ui_top;
    uint32_t *pixels;

#if defined(BEBOX_HAVE_SDL3)
    SDL_Window   *win;
    SDL_Renderer *ren;
    SDL_Texture  *tex;
    struct ui_raster host_raster, menu_raster;
    unsigned enabled_actions;
    int guest_uploaded;
    int pixelart_supported;
    int diagnostics;
    struct {
        Uint64 events, dispatch_ns, submitted_samples, submit_ns;
        Uint64 pending_timestamp, frames, skipped;
    } timing;
    int has_status;
    host_ui_status status;
    char display_name[64], status_notice[192];
    int menu_open;
    host_ui_menu menu;
    host_ui_action menu_selected;
    int           sdl_inited;
    int           present_errors;
#endif
} g_video;

#if defined(BEBOX_HAVE_SDL3)
static char g_instance_title[BEBOX_INSTANCE_NAME_SIZE + sizeof " - Blink603"] = "Blink603";
static int g_managed_instance;
static video_preferences g_display_preferences;
#endif

void plat_set_instance_title(const char *name)
{
#if defined(BEBOX_HAVE_SDL3)
    snprintf(g_instance_title, sizeof g_instance_title, "%s - Blink603", name);
    if (!g_managed_instance) g_display_preferences = bebox_instance_load_display(".");
    g_managed_instance = 1;
    if (g_video.win) SDL_SetWindowTitle(g_video.win, g_instance_title);
#endif
}

#if defined(BEBOX_HAVE_SDL3)
enum { CHROME_IDLE_HEIGHT = 120, CHROME_MIN_HEIGHT = HOST_UI_ROWS + HOST_UI_MENU_HEIGHT };
static void video_hover(host_ui_status *status, int width, int height);


static int fixed_chrome(int top, int rows)
{
    return top == HOST_UI_TOP && rows == HOST_UI_ROWS;
}

static int video_window_width(int guest_width, int fixed)
{
    return fixed && guest_width < HOST_UI_MIN_WIDTH ? HOST_UI_MIN_WIDTH : guest_width;
}

static int video_window_height(int frame_height, int fixed)
{
    return fixed && frame_height < CHROME_MIN_HEIGHT ? CHROME_MIN_HEIGHT : frame_height;
}

struct video_layout {
    int window_w, window_h, width, height, output_w, output_h;
    int fallback;
    video_rect guest;
};

static struct video_layout video_layout_for_window(void)
{
    struct video_layout layout = {0};
    if (!SDL_GetWindowSize(g_video.win, &layout.window_w, &layout.window_h) ||
        layout.window_w <= 0 || layout.window_h <= 0 ||
        !SDL_GetRenderOutputSize(g_video.ren, &layout.output_w, &layout.output_h) ||
        layout.output_w <= 0 || layout.output_h <= 0)
        return (struct video_layout){0};

    const float scale = SDL_GetWindowDisplayScale(g_video.win);
    layout.width = scale > 0 ? (int)lround(layout.output_w / (double)scale) : layout.window_w;
    layout.height = scale > 0 ? (int)lround(layout.output_h / (double)scale) : layout.window_h;
    if (layout.width <= 0 || layout.height <= HOST_UI_ROWS) return (struct video_layout){0};
    const int top = (int)((int64_t)HOST_UI_TOP * layout.output_h / layout.height);
    const int bottom = (int)((int64_t)(layout.height - HOST_UI_BOTTOM) * layout.output_h / layout.height);
    layout.guest = video_scaled_viewport(g_video.width, g_video.height - HOST_UI_ROWS,
        (video_rect){0, top, layout.output_w, bottom - top}, g_display_preferences.sizing, &layout.fallback);
    return layout;
}
#endif

int plat_video_open(const plat_video_mode *mode)
{
    if (!mode || mode->width <= 0 || mode->width > INT_MAX / 4 ||
        mode->height <= 0 || mode->ui_rows < 0 || mode->ui_top < 0 ||
        mode->ui_top > mode->ui_rows || mode->height > INT_MAX - mode->ui_rows)
        return -1;

    int w = mode->width;
    int h = mode->height + mode->ui_rows;
    const size_t row_bytes = (size_t)w * sizeof(uint32_t);
    if ((size_t)h > SIZE_MAX / row_bytes) return -1;
    const int resized = !g_video.pixels || g_video.width != w || g_video.height != h;
    if (resized) {
        uint32_t *pixels = calloc((size_t)h, row_bytes);
        if (!pixels) {
            fputs("plat: not enough memory for the video buffer\n", stderr);
            return -1;
        }
        free(g_video.pixels);
        g_video.pixels = pixels;
    }
#if defined(BEBOX_HAVE_SDL3)
    if (resized || g_video.ui_top != mode->ui_top || g_video.ui_rows != mode->ui_rows) {
        if (g_video.tex) {
            SDL_DestroyTexture(g_video.tex);
            g_video.tex = NULL;
            g_video.guest_uploaded = 0;
        }
        if (g_video.win && !(SDL_GetWindowFlags(g_video.win) & SDL_WINDOW_FULLSCREEN)) {
            int window_w, window_h;
            SDL_GetWindowSize(g_video.win, &window_w, &window_h);
            const int old_fixed = fixed_chrome(g_video.ui_top, g_video.ui_rows);
            if (!mode->ui_top || (window_w == video_window_width(g_video.width, old_fixed) &&
                                  window_h == video_window_height(g_video.height, old_fixed))) {
                const int fixed = fixed_chrome(mode->ui_top, mode->ui_rows);
                SDL_SetWindowSize(g_video.win, video_window_width(w, fixed), video_window_height(h, fixed));
            }
        }
    }
#endif
    g_video.open     = 1;
    g_video.width    = w;
    g_video.height   = h;
    g_video.ui_rows  = mode->ui_rows;
    g_video.ui_top   = mode->ui_top;
    return 0;
}

uint32_t *plat_video_lock(int *stride_px)
{
    if (!g_video.open) {
        if (stride_px) *stride_px = 0;
        return NULL;
    }
    if (stride_px) *stride_px = g_video.width;
    return g_video.pixels;
}

void plat_video_unlock(void)
{
    /* The backing buffer lives in host memory and needs no unlock. */
}

#if defined(BEBOX_HAVE_SDL3)
static bool video_render_rect(SDL_Renderer *renderer, SDL_Texture *texture,
                              const SDL_Rect *source, SDL_Rect dest)
{
    const SDL_FRect dst = {dest.x, dest.y, dest.w, dest.h};
    if (!source) return SDL_RenderTexture(renderer, texture, NULL, &dst);
    const SDL_FRect src = {source->x, source->y, source->w, source->h};
    return SDL_RenderTexture(renderer, texture, &src, &dst);
}

static SDL_Rect video_output_rect(SDL_Rect area, int width, int height, int output_w, int output_h)
{
    const int left = (int)((int64_t)area.x * output_w / width);
    const int top = (int)((int64_t)area.y * output_h / height);
    const int right = (int)((int64_t)(area.x + area.w) * output_w / width);
    const int bottom = (int)((int64_t)(area.y + area.h) * output_h / height);
    return (SDL_Rect){left, top, right - left, bottom - top};
}

static int video_update_chrome(const host_ui_status *status, int w, unsigned scale)
{
    const int idle = status->powered_off || !status->display;
    const int idle_height = idle ? CHROME_IDLE_HEIGHT : 0;
    const unsigned width = w < HOST_UI_MIN_WIDTH ? HOST_UI_MIN_WIDTH : (unsigned)w;
    host_ui_canvas top = ui_raster_begin(&g_video.host_raster, g_video.ren, width,
                                         HOST_UI_ROWS + idle_height, scale);
    if (!top.pixels) return -1;
    host_ui_canvas bottom = top;
    bottom.pixels += (size_t)HOST_UI_TOP * scale * top.stride;
    host_ui_draw_chrome(top, bottom, width, status);
    if (idle) {
        host_ui_canvas message = top;
        message.pixels += (size_t)HOST_UI_ROWS * scale * top.stride;
        host_ui_draw_idle_view(message, width, (unsigned)idle_height, status->powered_off);
    }
    return ui_raster_upload(&g_video.host_raster);
}

static int video_copy_chrome(int w, int h, int output_w, int output_h)
{
    const struct ui_raster *raster = &g_video.host_raster;
    const unsigned scale = raster->scale;
    const int idle_height = (int)raster->height - HOST_UI_ROWS;
    const SDL_Rect top_src = {0, 0, (int)(raster->width * scale), (int)(HOST_UI_TOP * scale)};
    const SDL_Rect bottom_src = {0, top_src.h, top_src.w, (int)(HOST_UI_BOTTOM * scale)};
    const SDL_Rect top_dst = video_output_rect((SDL_Rect){0, 0, w, HOST_UI_TOP}, w, h, output_w, output_h);
    const SDL_Rect bottom_dst = video_output_rect((SDL_Rect){0, h - HOST_UI_BOTTOM, w, HOST_UI_BOTTOM},
                                                  w, h, output_w, output_h);
    SDL_Texture *texture = g_video.host_raster.texture;
    if (idle_height > 0) {
        const int middle_height = h - HOST_UI_ROWS;
        const int visible = middle_height < idle_height ? middle_height : idle_height;
        const SDL_Rect message_src = {0, (int)((HOST_UI_ROWS + (idle_height - visible) / 2) * scale),
                                      top_src.w, (int)(visible * scale)};
        const SDL_Rect message_dst = video_output_rect(
            (SDL_Rect){0, HOST_UI_TOP + (middle_height - visible) / 2, w, visible}, w, h, output_w, output_h);
        if (!video_render_rect(g_video.ren, texture, &message_src, message_dst))
            return -1;
    }
    if (!video_render_rect(g_video.ren, texture, &top_src, top_dst) ||
        !video_render_rect(g_video.ren, texture, &bottom_src, bottom_dst))
        return -1;
    return 0;
}

static bool video_visible(void)
{
    const SDL_WindowFlags flags = SDL_GetWindowFlags(g_video.win);
    return !(flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED));
}

static bool video_submit(void)
{
    if (!SDL_RenderPresent(g_video.ren)) return false;
    if (g_video.diagnostics) {
        ++g_video.timing.frames;
        if (g_video.timing.pending_timestamp) {
            g_video.timing.submit_ns += SDL_GetTicksNS() - g_video.timing.pending_timestamp;
            ++g_video.timing.submitted_samples;
            g_video.timing.pending_timestamp = 0;
        }
    }
    return true;
}

static void video_note_input(Uint64 event_timestamp)
{
    if (!g_video.diagnostics || !event_timestamp) return;
    const Uint64 now = SDL_GetTicksNS();
    if (event_timestamp > now) return;
    ++g_video.timing.events;
    g_video.timing.dispatch_ns += now - event_timestamp;
    if (!g_video.timing.pending_timestamp || event_timestamp < g_video.timing.pending_timestamp)
        g_video.timing.pending_timestamp = event_timestamp;
}

static int video_present_fixed(const host_ui_status *status, int cached)
{
    const struct video_layout layout = video_layout_for_window();
    const int width = layout.width, height = layout.height;
    const int output_w = layout.output_w, output_h = layout.output_h;
    if (!width) return 0;

    const int idle = status && (status->powered_off || !status->display);
    const unsigned background = idle ? HOST_UI_IDLE_RGB : 0;
    if (!SDL_SetRenderDrawColor(g_video.ren, (Uint8)(background >> 16), (Uint8)(background >> 8),
                              (Uint8)background, SDL_ALPHA_OPAQUE) ||
        !SDL_RenderClear(g_video.ren))
        return -1;
    if (!idle && layout.guest.w && layout.guest.h) {
        const video_rect view = layout.guest;
        const SDL_Rect dst = {view.x, view.y, view.w, view.h};
        const uint32_t *pixels = g_video.pixels + (size_t)HOST_UI_TOP * g_video.width;
        if (!cached || !g_video.guest_uploaded) {
            if (!SDL_UpdateTexture(g_video.tex, NULL, pixels, g_video.width * 4)) return -1;
            g_video.guest_uploaded = 1;
        }
        const int guest_height = g_video.height - HOST_UI_ROWS;
        const video_filter filter = video_effective_filter(g_display_preferences, view,
            g_video.width, guest_height, layout.fallback);
        SDL_ScaleMode sampling = filter == VIDEO_LINEAR ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST;
#if SDL_VERSION_ATLEAST(3, 4, 0)
        if (g_video.pixelart_supported && video_use_pixelart(g_display_preferences, view,
                g_video.width, guest_height, output_w, output_h))
            sampling = SDL_SCALEMODE_PIXELART;
#endif
        if (!SDL_SetTextureScaleMode(g_video.tex, sampling) &&
            !SDL_SetTextureScaleMode(g_video.tex, SDL_SCALEMODE_LINEAR)) return -1;
        if (!video_render_rect(g_video.ren, g_video.tex, NULL, dst)) return -1;
    }
    if (status) {
        host_ui_status chrome = *status;
        char scale_label[48];
        chrome.sizing = g_display_preferences.sizing;
        if (!idle && layout.guest.w && layout.guest.h) {
            snprintf(scale_label, sizeof scale_label, "%.2gx%s", (double)layout.guest.w / g_video.width,
                     layout.fallback ? " (Fit fallback)" : "");
            chrome.scale_label = scale_label;
        }
        video_hover(&chrome, width, height);
        if (g_video.menu_open) chrome.hover = HOST_UI_MENU;
        const unsigned scale = output_w > width && output_h > height ? 2u : 1u;
        if (video_update_chrome(&chrome, width, scale) != 0 ||
            video_copy_chrome(width, height, output_w, output_h) != 0) return -1;
        if (g_video.menu_open) {
            const int menu_height = 2 * HOST_UI_MENU_PAD + HOST_UI_MENU_ROW * host_ui_menu_count(g_video.menu);
            SDL_Rect area = {HOST_UI_MENU_X, HOST_UI_MENU_Y, HOST_UI_MENU_WIDTH, menu_height};
            const unsigned scale = output_w > width && output_h > height ? 2u : 1u;
            const host_ui_canvas canvas = ui_raster_begin(&g_video.menu_raster, g_video.ren,
                                                          area.w, area.h, scale);
            if (!canvas.pixels) return -1;
            host_ui_draw_menu(canvas, g_video.menu, &chrome, g_video.menu_selected);
            area = video_output_rect(area, width, height, output_w, output_h);
            if (ui_raster_upload(&g_video.menu_raster) != 0 ||
                !video_render_rect(g_video.ren, g_video.menu_raster.texture, NULL, area))
                return -1;
        }
    }
    return video_submit() ? 0 : -1;
}

static int video_ensure_texture(void)
{
    if (g_video.tex) return 0;
    const int fixed = fixed_chrome(g_video.ui_top, g_video.ui_rows);
    const SDL_RendererLogicalPresentation presentation =
        fixed ? SDL_LOGICAL_PRESENTATION_DISABLED : SDL_LOGICAL_PRESENTATION_LETTERBOX;
    if (!SDL_SetRenderLogicalPresentation(g_video.ren, g_video.width, g_video.height, presentation))
        return -1;
    SDL_SetWindowMinimumSize(g_video.win, fixed ? HOST_UI_MIN_WIDTH : 1, fixed ? CHROME_MIN_HEIGHT : 1);
    SDL_SetRenderDrawColor(g_video.ren, 0, 0, 0, SDL_ALPHA_OPAQUE);
    g_video.tex = SDL_CreateTexture(g_video.ren, SDL_PIXELFORMAT_ARGB8888,
                                    SDL_TEXTUREACCESS_STREAMING,
                                    g_video.width, g_video.height - (fixed ? g_video.ui_rows : 0));
    if (g_video.tex) SDL_SetTextureScaleMode(g_video.tex, SDL_SCALEMODE_NEAREST);
    if (!g_video.tex) {
        if (g_video.present_errors++ < 4)
            fprintf(stderr, "plat: cannot create the texture (%s)\n", SDL_GetError());
        return -1;
    }
    return 0;
}

static void video_present_unframed(int cached)
{
    if (!cached || !g_video.guest_uploaded) {
        if (!SDL_UpdateTexture(g_video.tex, NULL, g_video.pixels, g_video.width * 4)) {
            if (g_video.present_errors++ < 4)
                fprintf(stderr, "plat: update texture: %s\n", SDL_GetError());
            return;
        }
        g_video.guest_uploaded = 1;
    }
    SDL_RenderClear(g_video.ren);
    SDL_RenderTexture(g_video.ren, g_video.tex, NULL, NULL);
    video_submit();
}

static void video_repaint(void)
{
    if (!g_video.open || !g_video.ren || !video_visible() || video_ensure_texture() != 0) return;
    if (fixed_chrome(g_video.ui_top, g_video.ui_rows))
        video_present_fixed(g_video.has_status ? &g_video.status : NULL, 1);
    else
        video_present_unframed(1);
}

static void video_reset_textures(void)
{
    if (!g_video.ren) return;
    if (g_video.tex) SDL_DestroyTexture(g_video.tex);
    g_video.tex = NULL;
    g_video.guest_uploaded = 0;

    ui_raster_free(&g_video.host_raster);
    ui_raster_free(&g_video.menu_raster);
    video_repaint();
}

static void repaint_dialog_owner(SDL_Window *window)
{
    const struct ui_dialog *owner = ui_cached_dialog(window);
    if (owner && owner->raster.texture) {
        ui_dialog_present_cached(owner);
    } else if (window == g_video.win) {
        video_repaint();
    }
}
#endif

void plat_video_present_ui(const host_ui_status *status)
{
    if (!g_video.open || !g_video.pixels) return;

#if defined(BEBOX_HAVE_SDL3)
    const int fixed = fixed_chrome(g_video.ui_top, g_video.ui_rows);
    /* Defer window creation so headless capture can use the same buffer. */
    if (!g_video.win) {
        if (!g_video.sdl_inited) {
            if (!ui_init_video()) {
                fprintf(stderr, "plat: no video (%s)\n", SDL_GetError());
                g_video.sdl_inited = -1;
                return;
            }
            g_video.sdl_inited = 1;
        }
        if (g_video.sdl_inited < 0) return;
        const char *diagnostics = getenv("BLINK603_VIDEO_DIAGNOSTICS");
        g_video.diagnostics = diagnostics && !strcmp(diagnostics, "1");

        g_video.win = ui_create_window(g_instance_title,
                                       SDL_WINDOWPOS_UNDEFINED,
                                       SDL_WINDOWPOS_UNDEFINED,
                                       video_window_width(g_video.width, fixed),
                                       video_window_height(g_video.height, fixed),
                                       SDL_WINDOW_HIGH_PIXEL_DENSITY |
                                       (g_video.ui_top ? SDL_WINDOW_RESIZABLE : 0));
        if (!g_video.win) {
            fprintf(stderr, "plat: cannot create the window (%s)\n", SDL_GetError());
            g_video.sdl_inited = -1;
            return;
        }
        g_video.ren = SDL_CreateRenderer(g_video.win, NULL);
        if (!g_video.ren) {
            g_video.ren = SDL_CreateRenderer(g_video.win, "software");
        }
        if (!g_video.ren) {
            fprintf(stderr, "plat: cannot create the renderer (%s)\n", SDL_GetError());
            SDL_DestroyWindow(g_video.win);
            g_video.win = NULL;
            g_video.sdl_inited = -1;
            return;
        }
#if SDL_VERSION_ATLEAST(3, 4, 0)
        const char *renderer_name = SDL_GetRendererName(g_video.ren);
        g_video.pixelart_supported = SDL_GetVersion() >= SDL_VERSIONNUM(3, 4, 0) &&
                                     renderer_name && !strcmp(renderer_name, "metal");
#endif
    }
    if (video_ensure_texture() != 0) return;

    if (fixed) {
        g_video.has_status = status != NULL;
        if (status) {
            g_video.status = *status;
            g_video.status.scale_label = NULL;
            if (status->display) {
                snprintf(g_video.display_name, sizeof g_video.display_name, "%s", status->display);
                g_video.status.display = g_video.display_name;
            }
            if (status->notice) {
                snprintf(g_video.status_notice, sizeof g_video.status_notice, "%s", status->notice);
                g_video.status.notice = g_video.status_notice;
            }
        }
        g_video.enabled_actions = 0;
        for (host_ui_action action = HOST_UI_NONE + 1; status && action < HOST_UI_ACTION_COUNT; ++action)
            if (host_ui_action_enabled(action, status)) g_video.enabled_actions |= 1u << action;
        if (!(g_video.enabled_actions & (1u << HOST_UI_MENU))) g_video.menu_open = 0;
    }
    if (!video_visible()) {
        /* The CPU buffer stays current, so the first visible repaint can upload it. */
        g_video.guest_uploaded = 0;
        if (g_video.diagnostics) ++g_video.timing.skipped;
        return;
    }
    if (fixed) {
        if (video_present_fixed(status, 0) != 0 && g_video.present_errors++ < 4)
            fprintf(stderr, "plat: cannot present the frame (%s)\n", SDL_GetError());
        return;
    }

    video_present_unframed(0);

#else
    /* The frame stays in the host buffer in builds without SDL. */
#endif
}

void plat_video_present(void)
{
    plat_video_present_ui(NULL);
}

int plat_video_window_ready(void)
{
#if defined(BEBOX_HAVE_SDL3)
    return g_video.win && g_video.ren && g_video.tex;
#else
    return 0;
#endif
}

void plat_video_close(void)
{
#if defined(BEBOX_HAVE_SDL3)
    if (g_video.diagnostics && g_video.win) {
        const double dispatch_ms = g_video.timing.events
            ? (double)g_video.timing.dispatch_ns / g_video.timing.events / 1000000.0 : 0.0;
        const double submit_ms = g_video.timing.submitted_samples
            ? (double)g_video.timing.submit_ns / g_video.timing.submitted_samples / 1000000.0 : 0.0;
        fprintf(stderr, "video: frames=%llu hidden_skips=%llu dispatch_samples=%llu dispatch_mean_ms=%.3f "
                        "submit_samples=%llu oldest_input_to_submit_mean_ms=%.3f\n",
                (unsigned long long)g_video.timing.frames, (unsigned long long)g_video.timing.skipped,
                (unsigned long long)g_video.timing.events, dispatch_ms,
                (unsigned long long)g_video.timing.submitted_samples, submit_ms);
    }
    ui_raster_free(&g_video.menu_raster);
    ui_raster_free(&g_video.host_raster);
    if (g_video.tex) { SDL_DestroyTexture(g_video.tex);  g_video.tex = NULL; }
    if (g_video.ren) { SDL_DestroyRenderer(g_video.ren); g_video.ren = NULL; }
    if (g_video.win) { SDL_DestroyWindow(g_video.win);   g_video.win = NULL; }
    if (g_video.sdl_inited == 1) SDL_QuitSubSystem(SDL_INIT_VIDEO);
    g_video.sdl_inited = 0;
#endif
    free(g_video.pixels);
    memset(&g_video, 0, sizeof(g_video));
}

int plat_video_is_fullscreen(void)
{
#if defined(BEBOX_HAVE_SDL3)
    return g_video.win && (SDL_GetWindowFlags(g_video.win) & SDL_WINDOW_FULLSCREEN);
#else
    return 0;
#endif
}

int plat_video_toggle_fullscreen(void)
{
#if defined(BEBOX_HAVE_SDL3)
    if (!g_video.win) return -1;
    const bool fullscreen = !plat_video_is_fullscreen();
    if (!SDL_SetWindowFullscreen(g_video.win, fullscreen)) return -1;
    /* SDL may defer the window transition. Callers report the resulting mode. */
    if (!SDL_SyncWindow(g_video.win)) return -1;
    return 0;
#else
    return -1;
#endif
}

#if defined(BEBOX_HAVE_SDL3)
static int paint_offer(SDL_Window *owner, const char *title, const char *message,
                       const SDL_MessageBoxButtonData *buttons, unsigned count, int (*interrupted)(void))
{
    struct ui_dialog dialog;
    if (!ui_modal_open(&dialog, owner, title, HOST_OFFER_WIDTH, HOST_OFFER_HEIGHT)) return -1;
    const Uint32 id = SDL_GetWindowID(dialog.window);
    const char *choices[3];
    unsigned primary = 0;
    int dismiss = -1;
    for (unsigned i = 0; i < count; ++i) {
        choices[i] = buttons[i].text;
        if (buttons[i].buttonID == 1) primary = i;
        if (buttons[i].flags & SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT) dismiss = (int)i;
    }
    unsigned chosen = dismiss >= 0 ? (unsigned)dismiss : primary;
    int pressed = -1;
    int result = -1;
    while (dialog.renderer) {
        if (interrupted && interrupted()) { result = 0; break; }
        host_ui_canvas canvas = ui_dialog_begin(&dialog);
        if (!canvas.pixels) break;
        host_offer_draw(canvas, message, choices, count,
                        chosen, primary);
        if (ui_dialog_present(&dialog) != 0) break;
        SDL_Event event;
        const int next = ui_modal_wait(&dialog, &event, interrupted);
        if (next == UI_DIALOG_IDLE) continue;
        if (next != UI_DIALOG_EVENT) { result = next == UI_DIALOG_ABORTED ? -2 : 0; break; }
        if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == id) {
            const SDL_Keycode key = event.key.key;
            if (key == SDLK_ESCAPE) { result = 0; break; }
            if (key == SDLK_TAB || key == SDLK_RIGHT || key == SDLK_LEFT) {
                const int previous = key == SDLK_LEFT ||
                    (key == SDLK_TAB && (event.key.mod & SDL_KMOD_SHIFT));
                chosen = (chosen + (previous ? count - 1 : 1)) % count;
            }
            if (!event.key.repeat && (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE)) {
                result = buttons[chosen].buttonID;
                break;
            }
        }
        if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
            event.button.windowID == id &&
            event.button.button == SDL_BUTTON_LEFT) {
            const int hit = host_offer_hit(event.button.x, event.button.y, count);
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                pressed = hit;
                if (hit >= 0) chosen = (unsigned)hit;
            } else {
                if (hit >= 0 && hit == pressed) { result = buttons[hit].buttonID; break; }
                pressed = -1;
            }
        }
        if (ui_is_window_event(event.type) && event.window.windowID == id &&
            event.type == SDL_EVENT_WINDOW_FOCUS_LOST) pressed = -1;
    }
    if (result == -2 && dialog.pending_close.type && owner == g_video.win) {
        SDL_Event quit = {.type = SDL_EVENT_QUIT};
        SDL_PushEvent(&quit);
    }
    return ui_modal_close(&dialog, result);
}
#endif

int plat_video_write_bmp(FILE *file, uint32_t *pixels, int width, int height)
{
#if defined(BEBOX_HAVE_SDL3)
    if (width <= 0 || width > INT_MAX / 4) return -1;
    SDL_Surface *surface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_XRGB8888,
                                                pixels, width * (int)sizeof *pixels);
    if (!surface) return -1;
    SDL_IOStream *output = SDL_IOFromDynamicMem();
    int result = -1;
    if (output && SDL_SaveBMP_IO(surface, output, false)) {
        const Sint64 length = SDL_GetIOSize(output);
        const void *data = SDL_GetPointerProperty(SDL_GetIOProperties(output),
                                                  SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER, NULL);
        if (data && length > 0 && (uint64_t)length <= SIZE_MAX &&
            fwrite(data, 1, (size_t)length, file) == (size_t)length)
            result = 0;
    }
    if (output) SDL_CloseIO(output);
    SDL_DestroySurface(surface);
    return result;
#else
    return -1;
#endif
}

static int video_offer(const char *title, const char *message, const char *accept,
                       const char *dismiss, const char *disable, int (*interrupted)(void))
{
#if defined(BEBOX_HAVE_SDL3)
    const char *driver = SDL_GetCurrentVideoDriver();
    if (!g_video.win || !driver || strcmp(driver, "dummy") == 0 ||
        strcmp(driver, "offscreen") == 0) return -1;
    SDL_MessageBoxButtonData buttons[3];
    unsigned count = 0;
    if (dismiss)
        buttons[count++] = (SDL_MessageBoxButtonData){
            SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, dismiss};
    if (disable) buttons[count++] = (SDL_MessageBoxButtonData){0, 2, disable};
    buttons[count++] = (SDL_MessageBoxButtonData){dismiss ? 0 : SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT,
                                                  1, accept};
    const int result = paint_offer(g_video.win, title, message, buttons, count, interrupted);
    return result == -2 ? 0 : result;
#else
    return -1;
#endif
}

int plat_video_offer(const char *title, const char *message,
                     const char *accept, const char *dismiss, const char *disable)
{
    return video_offer(title, message, accept, dismiss, disable, NULL);
}

int plat_video_offer_until(const char *title, const char *message, const char *accept,
                           const char *dismiss, int (*interrupted)(void))
{
    return video_offer(title, message, accept, dismiss, NULL, interrupted);
}

int plat_video_about(int (*interrupted)(void))
{
#if defined(BEBOX_HAVE_SDL3)
    return g_video.win ? ui_run_about(g_video.win, interrupted) : -1;
#else
    return -1;
#endif
}

#if defined(BEBOX_HAVE_SDL3)
#include "file_picker.inc"

static void media_path_insert(char *path, size_t capacity, host_path_edit *edit,
                              const char *text, int replace, char *error, size_t error_size)
{
    if (!text) return;
    if (!host_path_replace(path, capacity, edit, text, replace)) {
        snprintf(error, error_size, "%s", "The value is too long or contains unsupported characters.");
        return;
    }
    error[0] = 0;
}

static int copy_text_range(const char *value, size_t from, size_t to)
{
    if (from == to) return 0;
    char *selection = SDL_strndup(value + from, to - from);
    const bool copied = selection && SDL_SetClipboardText(selection);
    SDL_free(selection);
    return copied;
}

static int text_selection_key(const char *value, host_path_edit *edit, SDL_Keycode key, unsigned mods)
{
    if ((mods & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) && key == SDLK_A) {
        *edit = (host_path_edit){.caret = strlen(value)};
        return 1;
    }
    const bool extend = (mods & SDL_KMOD_SHIFT) != 0;
    bool to_edge = key == SDLK_HOME || key == SDLK_END;
    if (!to_edge && key != SDLK_LEFT && key != SDLK_RIGHT) return 0;
#if defined(__APPLE__)
    to_edge |= (mods & SDL_KMOD_GUI) != 0;
#endif
    host_path_move(value, edit, key == SDLK_LEFT || key == SDLK_HOME ? -1 : 1, to_edge, extend);
    return 1;
}

/* Returns whether this key belongs to the editor instead of dialog navigation. */
static int media_path_key(char *path, size_t capacity, host_path_edit *edit,
                          SDL_Keycode key, unsigned mods, char *error, size_t error_size)
{
    if (text_selection_key(path, edit, key, mods)) return 1;
    const size_t end = strlen(path);
    size_t from, to;
    host_path_range(*edit, end, &from, &to);
    if (mods & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) {
        if (key == SDLK_V) {
            char *paste = SDL_GetClipboardText();
            if (paste && *paste)
                media_path_insert(path, capacity, edit, paste, 0, error, error_size);
            SDL_free(paste);
            return 1;
        }
        if (key == SDLK_C || key == SDLK_X) {
            if (copy_text_range(path, from, to) && key == SDLK_X)
                media_path_insert(path, capacity, edit, "", 0, error, error_size);
            return 1;
        }
    }

    switch (key) {
    case SDLK_BACKSPACE:
    case SDLK_DELETE:
        if (from == to) {
            edit->anchor = host_path_character(path, from, key == SDLK_BACKSPACE ? -1 : 1);
        }
        media_path_insert(path, capacity, edit, "", 0, error, error_size);
        return 1;
    default: return 0;
    }
}

static int guest_text_dialog(char *draft, size_t size, int (*interrupted)(void))
{
    struct ui_dialog dialog;
    if (!g_video.win || !ui_modal_open(&dialog, g_video.win, "Send Text to BeOS",
                                        HOST_GUEST_TEXT_WIDTH, HOST_GUEST_TEXT_HEIGHT)) return -1;
    const Uint32 id = SDL_GetWindowID(dialog.window);
    host_path_edit edit = {.caret = strlen(draft), .anchor = strlen(draft)};
    unsigned focus = HOST_GUEST_TEXT_FIELD;
    int pressed = -1, result = 0;
    char error[96] = "";
    while (!interrupted || !interrupted()) {
        ui_dialog_text_focus(&dialog, focus == HOST_GUEST_TEXT_FIELD ? 1 : 0);
        host_ui_canvas canvas = ui_dialog_begin(&dialog);
        if (!canvas.pixels) break;
        host_guest_text_draw(canvas, draft, edit, focus, error);
        if (ui_dialog_present(&dialog) != 0) break;
        SDL_Event event;
        const int next = ui_modal_wait(&dialog, &event, interrupted);
        if (next == UI_DIALOG_IDLE) continue;
        if (next != UI_DIALOG_EVENT) {
            result = next == UI_DIALOG_ABORTED ? -2 : 0;
            break;
        }
        int activate = -1;
        if (event.type == SDL_EVENT_TEXT_INPUT && event.text.windowID == id &&
            focus == HOST_GUEST_TEXT_FIELD) {
            media_path_insert(draft, size, &edit, event.text.text, 0, error, sizeof error);
        } else if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == id) {
            const SDL_Keycode key = event.key.key;
            if (key == SDLK_ESCAPE) break;
            if (key == SDLK_TAB) {
                const unsigned step = event.key.mod & SDL_KMOD_SHIFT ? HOST_GUEST_TEXT_CONTROLS - 1 : 1;
                focus = (focus + step) % HOST_GUEST_TEXT_CONTROLS;
            } else if (!event.key.repeat && (key == SDLK_RETURN || key == SDLK_KP_ENTER ||
                       (key == SDLK_SPACE && focus != HOST_GUEST_TEXT_FIELD))) {
                activate = focus == HOST_GUEST_TEXT_FIELD ? HOST_GUEST_TEXT_SEND : (int)focus;
            } else if (focus == HOST_GUEST_TEXT_FIELD) {
                media_path_key(draft, size, &edit, key, event.key.mod, error, sizeof error);
            }
        } else if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
                   event.button.windowID == id && event.button.button == SDL_BUTTON_LEFT) {
            const int hit = host_guest_text_hit(event.button.x, event.button.y);
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                pressed = hit;
                if (hit == HOST_GUEST_TEXT_FIELD) {
                    focus = HOST_GUEST_TEXT_FIELD;
                    pressed = -1;
                    ui_text_drag_begin(&dialog, 1, draft, &edit, host_guest_text_span(), event.button.x);
                }
            }
            else if (hit >= 0 && hit == pressed) {
                focus = (unsigned)hit;
                activate = hit;
            }
        }
        if (activate == HOST_GUEST_TEXT_CANCEL) break;
        if (activate == HOST_GUEST_TEXT_SEND && *draft) { result = 1; break; }
    }
    return ui_modal_close(&dialog, result);
}
#endif

int plat_guest_text_dialog(char *draft, size_t size, int (*interrupted)(void))
{
#if defined(BEBOX_HAVE_SDL3)
    return guest_text_dialog(draft, size, interrupted);
#else
    return -1;
#endif
}

int plat_guest_clipboard_focused(void)
{
#if defined(BEBOX_HAVE_SDL3)
    return g_video.win && SDL_GetKeyboardFocus() == g_video.win;
#else
    return 0;
#endif
}

size_t plat_guest_clipboard_read(char *text, size_t capacity)
{
    text[0] = 0;
#if defined(BEBOX_HAVE_SDL3)
    char *value = SDL_GetClipboardText();
    if (value) {
        const size_t size = strnlen(value, capacity);
        if (size < capacity) memcpy(text, value, size + 1);
        SDL_free(value);
    }
#endif
    return strlen(text);
}

int plat_guest_clipboard_write(const char *text)
{
#if defined(BEBOX_HAVE_SDL3)
    return SDL_SetClipboardText(text) ? 1 : 0;
#else
    return 0;
#endif
}

#if defined(BEBOX_HAVE_SDL3)
static void setup_change(bebox_machine_setup *setup, unsigned row, int direction)
{
    switch (row) {
    case HOST_SETUP_DISK:
        if (setup->source == BEBOX_SETUP_SOURCE_FLOPPIES) {
            if (direction > 0) setup->disk_mb = setup->disk_mb < 960 ? setup->disk_mb * 2 : 120;
            else setup->disk_mb = setup->disk_mb > 120 ? setup->disk_mb / 2 : 960;
        } else if (direction > 0) setup->disk_mb = setup->disk_mb < 8192 ? setup->disk_mb * 2 : 512;
        else setup->disk_mb = setup->disk_mb > 512 ? setup->disk_mb / 2 : 8192;
        break;
    case HOST_SETUP_MEMORY:
        if (setup->hobbit) setup->ram_mb = bebox_hardware_step_ram(1, setup->ram_mb, direction);
        else if (direction > 0) setup->ram_mb = setup->ram_mb < 256 ? setup->ram_mb * 2 : 16;
        else setup->ram_mb = setup->ram_mb > 16 ? setup->ram_mb / 2 : 256;
        break;
    case HOST_SETUP_PROCESSOR:
        setup->cpu_603e ^= 1;
        break;
    case HOST_SETUP_GRAPHICS: {
        const unsigned step = direction > 0 ? 1 : BEBOX_DISPLAY_COUNT - 1;
        setup->display = (setup->display + step) % BEBOX_DISPLAY_COUNT;
        break;
    }
    case HOST_SETUP_VOODOO: {
        const unsigned step = direction > 0 ? 1 : BEBOX_VOODOO_MODE_COUNT - 1;
        setup->voodoo_tmu_count = (setup->voodoo_tmu_count + step) % BEBOX_VOODOO_MODE_COUNT;
        break;
    }
    case HOST_SETUP_SOUND: setup->nosound ^= 1; break;
    }
}

typedef struct {
    const char *root, *name;
    const bebox_machine_setup *setup;
    const bebox_setup_media *reviewed_media;
    char *id, *error;
    size_t error_size;
    SDL_AtomicInt cancelled, done, phase, percent;
    int result;
} setup_create_job;

static int setup_create_progress(void *context, bebox_setup_phase phase, uint64_t copied, uint64_t total)
{
    setup_create_job *job = context;
    if (phase == BEBOX_SETUP_COPYING && total)
        SDL_SetAtomicInt(&job->percent, (int)(100.0 * (double)copied / (double)total));
    SDL_SetAtomicInt(&job->phase, phase);
    return SDL_GetAtomicInt(&job->cancelled);
}

static int setup_create_worker(void *context)
{
    setup_create_job *job = context;
    const bebox_setup_progress progress = {
        .report = setup_create_progress, .context = job, .reviewed_media = job->reviewed_media
    };
    job->result = bebox_instance_create_progress(job->root, job->name, job->setup, &progress,
                                                 job->id, job->error, job->error_size);
    SDL_SetAtomicInt(&job->done, 1);
    return 0;
}

/* Return 1 for completion, 0 to return to setup, or -2 to close setup. */
static int setup_create_instance(struct ui_dialog *dialog, const char *root, const char *name,
                                 const bebox_machine_setup *setup, const bebox_setup_media *reviewed_media,
                                 char *id, char *error,
                                 size_t error_size, int (*interrupted)(void))
{
    setup_create_job job = {.root = root, .name = name, .setup = setup, .id = id,
                            .reviewed_media = reviewed_media, .error = error, .error_size = error_size};
    SDL_Thread *worker = SDL_CreateThread(setup_create_worker, "instance creation", &job);
    if (!worker) {
        snprintf(error, error_size, "Could not begin creating the instance.");
        return 0;
    }
    const Uint32 window = SDL_GetWindowID(dialog->window);
    int close_result = 0, pressed = 0, cancel_focused = 0;
    while (!SDL_GetAtomicInt(&job.done)) {
        if (interrupted && interrupted()) { close_result = -2; break; }
        const int cancelling = SDL_GetAtomicInt(&job.cancelled);
        host_ui_canvas canvas = ui_dialog_begin(dialog);
        if (!canvas.pixels) { close_result = -1; break; }
        host_setup_draw_progress(canvas, dialog->height, SDL_GetAtomicInt(&job.phase),
                                 (unsigned)SDL_GetAtomicInt(&job.percent), cancelling, cancel_focused);
        if (ui_dialog_present(dialog) != 0) { close_result = -1; break; }

        SDL_Event event;
        const int next = ui_modal_wait(dialog, &event, interrupted);
        if (next == UI_DIALOG_IDLE) continue;
        if (next != UI_DIALOG_EVENT) { close_result = next == UI_DIALOG_ABORTED ? -2 : -3; break; }
        if (cancelling) continue;
        if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == window && !event.key.repeat) {
            const SDL_Keycode key = event.key.key;
            if (key == SDLK_TAB) cancel_focused = 1;
            if (key == SDLK_ESCAPE || (cancel_focused &&
                (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE)))
                SDL_SetAtomicInt(&job.cancelled, 1);
        } else if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
                   event.button.windowID == window && event.button.button == SDL_BUTTON_LEFT) {
            const int hit = host_setup_progress_cancel_hit(event.button.x, event.button.y, dialog->height);
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) pressed = hit;
            else {
                if (pressed && hit) SDL_SetAtomicInt(&job.cancelled, 1);
                pressed = 0;
            }
        } else if (ui_is_window_event(event.type) && event.window.windowID == window &&
                   event.type == SDL_EVENT_WINDOW_FOCUS_LOST) pressed = 0;
    }
    if (close_result) SDL_SetAtomicInt(&job.cancelled, 1);
    SDL_WaitThread(worker, NULL);
    if (close_result == -3) return job.result == 0 ? 1 : -3;
    if (close_result) return close_result;
    if (job.result == BEBOX_SETUP_MEDIA_CHANGED) return job.result;
    return job.result == 0;
}

typedef struct {
    bebox_machine_setup setup;
    bebox_setup_media media;
    SDL_AtomicInt done;
    int result;
    char error[256];
} setup_media_check;

static int setup_check_worker(void *context)
{
    setup_media_check *check = context;
    check->result = bebox_setup_check(&check->setup, &check->media, check->error, sizeof check->error);
    SDL_SetAtomicInt(&check->done, 1);
    return 0;
}

static void setup_suggest_name(char name[BEBOX_INSTANCE_NAME_SIZE], host_path_edit *edit,
                               const char *image, const char *volume)
{
    const char *filename = strrchr(image, '/');
    filename = filename ? filename + 1 : image;
    const char *suffix = strrchr(filename, '.');
    if (bebox_instance_valid_name(volume)) {
        filename = volume;
        suffix = NULL;
    }
    size_t length = suffix && suffix != filename ? (size_t)(suffix - filename) : strlen(filename);
    if (length >= BEBOX_INSTANCE_NAME_SIZE) {
        length = BEBOX_INSTANCE_NAME_SIZE - 1;
        while (length && ((unsigned char)filename[length] & 0xc0) == 0x80) --length;
    }
    char suggested[BEBOX_INSTANCE_NAME_SIZE];
    memcpy(suggested, filename, length);
    suggested[length] = 0;
    if (!bebox_instance_valid_name(suggested)) snprintf(suggested, sizeof suggested, "%s", *image ? "Untitled BeBox" : "");
    if (strcmp(name, suggested)) {
        strcpy(name, suggested);
        const bool selected_all = edit->anchor == 0 && edit->caret != 0;
        edit->caret = strlen(name);
        edit->anchor = selected_all ? 0 : edit->caret;
        edit->keep_view = 0;
    }
}

enum { SETUP_CREATED = 1, SETUP_CREATED_AND_START };

#include "instance_wizard.inc"

static int run_setup(SDL_Window *owner, const char *config_path, char *replacement, size_t replacement_size,
                     const char *instance_root, char *instance_id,
                     int (*interrupted)(void))
{
    const int recovery = replacement != NULL;
    const int managed = instance_root != NULL;
    struct ui_dialog dialog;
    bebox_machine_setup setup = {.disk_mb = 512, .ram_mb = 32};
    host_setup_preview preview = {0};
    const host_setup_preview *form = managed ? &preview : NULL;
    const unsigned height = recovery ? HOST_RECOVERY_HEIGHT : host_setup_height(&setup, form, 0);
    if (!ui_modal_open(&dialog, owner, recovery ? "Blink603 Installation CD" : "New Blink603",
                       HOST_SETUP_WIDTH, height)) return -1;
    const Uint32 id = SDL_GetWindowID(dialog.window);
    host_path_edit edit = {0}, name_edit = {0};
    char name[BEBOX_INSTANCE_NAME_SIZE] = "";
    int custom_name = 0;
    unsigned model_ram[2] = {setup.ram_mb, 16};
    char error[128] = "";
    if (recovery) {
        media_path_insert(setup.image, sizeof setup.image, &edit, replacement, 1, error, sizeof error);
        edit.anchor = 0;
    } else {
        char saved[sizeof setup.firmware];
        if (bebox_app_load_rom_directory(saved, sizeof saved) > 0) {
            bebox_setup_resolve_firmware(saved, setup.firmware, sizeof setup.firmware, error, sizeof error);
            error[0] = 0;
        }
    }

    const unsigned rows = recovery ? HOST_RECOVERY_ROWS : HOST_SETUP_ROWS;
    const unsigned cancel = recovery ? HOST_RECOVERY_CANCEL : HOST_SETUP_CANCEL;
    const unsigned primary = recovery ? HOST_RECOVERY_RETRY : HOST_SETUP_START;
    const unsigned browse = recovery ? HOST_RECOVERY_BROWSE : HOST_SETUP_BROWSE;
    unsigned selected = 0;
    int pressed = -1, pressed_direction = 0, advanced = 0;
    int result = 0;
    setup_media_check check = {0};
    SDL_Thread *check_thread = NULL;
    bebox_machine_setup previous_setup = {0};
    uint64_t check_due = 0;
    int checked = 0, requires_firmware = 0;
    unsigned check_revision = 0, worker_revision = 0;
    for (;;) {
        if (interrupted && interrupted()) break;
        if (managed && memcmp(&previous_setup, &setup, sizeof setup)) {
            if (strcmp(previous_setup.image, setup.image) || previous_setup.hobbit != setup.hobbit ||
                previous_setup.source != setup.source)
                requires_firmware = 0;
            memcpy(&previous_setup, &setup, sizeof setup);
            check_due = plat_ticks_ns() + UINT64_C(180000000);
            checked = 0;
            ++check_revision;
        }
        if (check_thread && SDL_GetAtomicInt(&check.done)) {
            SDL_WaitThread(check_thread, NULL);
            check_thread = NULL;
            checked = worker_revision == check_revision;
            if (checked) {
                requires_firmware = check.media.requires_firmware;
                if (check.result == BEBOX_SETUP_NEEDS_FIRMWARE) advanced = 1;
            }
        }
        if (managed && *setup.image && !checked && !check_thread && plat_ticks_ns() >= check_due) {
            memcpy(&check.setup, &setup, sizeof setup);
            SDL_SetAtomicInt(&check.done, 0);
            worker_revision = check_revision;
            check_thread = SDL_CreateThread(setup_check_worker, "media check", &check);
            if (!check_thread) {
                checked = 1;
                check.media = (bebox_setup_media){0};
                check.result = -1;
                snprintf(check.error, sizeof check.error, "Could not begin checking the media. Select it again.");
            }
        }
        if (managed && !custom_name && dialog.drag_edit != &name_edit)
            setup_suggest_name(name, &name_edit, setup.image, checked ? check.media.volume : NULL);
        const char *media_status = !*setup.image ? "" : !checked ? "Checking the selected media..." :
            check.result != 0 ? check.error : requires_firmware ?
            "BeBox firmware will check this media at boot." : "Boot media checked";
        preview = (host_setup_preview){
            .name = name, .name_edit = name_edit,
            .media_status = media_status,
            .image_size = checked ? check.media.size_bytes : 0,
            .media_error = checked && check.result != 0,
            .ready = checked && check.result == 0 && bebox_instance_valid_name(name),
            .requires_firmware = requires_firmware,
        };
        if (!recovery && !host_setup_row_enabled(selected, &setup, form, advanced))
            selected = HOST_SETUP_IMAGE;
        const unsigned page_height = recovery ? height : host_setup_height(&setup, form, advanced);
        if (dialog.height != page_height) {
            SDL_SetWindowSize(dialog.window, HOST_SETUP_WIDTH, (int)page_height);
            if (!SDL_SetRenderLogicalPresentation(dialog.renderer, HOST_SETUP_WIDTH, (int)page_height, SDL_LOGICAL_PRESENTATION_LETTERBOX)) {
                result = -1;
                break;
            }
            dialog.height = page_height;
        }
        ui_dialog_text_focus(&dialog, selected == HOST_SETUP_IMAGE || selected == HOST_SETUP_NAME ? selected + 1 : 0);
        host_ui_canvas canvas = ui_dialog_begin(&dialog);
        if (!canvas.pixels) { result = -1; break; }
        if (recovery) host_recovery_draw(canvas, setup.image, selected, edit, error);
        else host_setup_draw(canvas, &setup, selected, edit, form, error, advanced);
        if (ui_dialog_present(&dialog) != 0) { result = -1; break; }
        SDL_Event event;
        const int next = ui_modal_wait(&dialog, &event, interrupted);
        if (next == UI_DIALOG_IDLE) continue;
        if (next != UI_DIALOG_EVENT) { result = next == UI_DIALOG_ABORTED ? -2 : 0; break; }

        int submit = 0, choose_file = 0, activate = 0;
        if (event.type == SDL_EVENT_DROP_FILE || event.type == SDL_EVENT_DROP_TEXT) {
            if (event.drop.windowID == id && event.type == SDL_EVENT_DROP_FILE) {
                media_path_insert(setup.image, sizeof setup.image, &edit, event.drop.data, 1,
                                  error, sizeof error);
                checked = 0;
                ++check_revision;
                selected = 0;
            }
        } else if (event.type == SDL_EVENT_TEXT_INPUT && event.text.windowID == id && selected == 0) {
            media_path_insert(setup.image, sizeof setup.image, &edit, event.text.text, 0,
                              error, sizeof error);
        } else if (event.type == SDL_EVENT_TEXT_INPUT && event.text.windowID == id && selected == HOST_SETUP_NAME) {
            media_path_insert(name, sizeof name, &name_edit, event.text.text, 0, error, sizeof error);
            if (!*error) custom_name = 1;
        } else if (ui_is_window_event(event.type) && event.window.windowID == id &&
                   event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
            pressed = -1;
        } else if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
                   event.button.windowID == id &&
                   event.button.button == SDL_BUTTON_LEFT) {
            int direction = 0;
            const int hit = recovery ? host_recovery_hit(event.button.x, event.button.y)
                                     : host_setup_hit(event.button.x, event.button.y, &direction, &setup, form, advanced);
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                if (hit == HOST_SETUP_IMAGE || hit == HOST_SETUP_NAME) {
                    selected = (unsigned)hit;
                    pressed = -1;
                    if (hit == HOST_SETUP_IMAGE)
                        ui_text_drag_begin(&dialog, hit + 1, setup.image, &edit,
                                           host_path_span(HOST_SETUP_WIDTH), event.button.x);
                    else
                        ui_text_drag_begin(&dialog, hit + 1, name, &name_edit,
                                           host_setup_name_span(), event.button.x);
                    continue;
                }
                pressed = hit;
                pressed_direction = direction;
                continue;
            }
            const int clicked = hit >= 0 && hit == pressed && direction == pressed_direction;
            pressed = -1;
            if (!clicked || (!recovery && !host_setup_row_enabled((unsigned)hit, &setup, form, advanced))) continue;
            selected = (unsigned)hit;
            if (selected == cancel) break;
            if (selected == primary || selected == browse || (!recovery &&
                (selected == HOST_SETUP_START_NOW || selected == HOST_SETUP_FIRMWARE || selected == HOST_SETUP_ADVANCED ||
                 selected == HOST_SETUP_INSTALL || selected == HOST_SETUP_IMPORT ||
                 selected == HOST_SETUP_POWERPC || selected == HOST_SETUP_HOBBIT))) activate = 1;
            else if (direction) {
                setup_change(&setup, selected, direction);
                error[0] = 0;
            }
        } else if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == id) {
            const SDL_Keycode key = event.key.key;
            const unsigned mods = event.key.mod;
            if (key == SDLK_ESCAPE) break;
            if (selected == HOST_SETUP_NAME) {
                char previous[sizeof name];
                strcpy(previous, name);
                if (media_path_key(name, sizeof name, &name_edit, key, mods, error, sizeof error)) {
                    if (strcmp(name, previous)) custom_name = 1;
                    continue;
                }
            }
            if (selected == 0 &&
                media_path_key(setup.image, sizeof setup.image, &edit, key, mods, error, sizeof error))
                continue;
            if (key == SDLK_TAB || key == SDLK_UP || key == SDLK_DOWN) {
                const int previous = key == SDLK_UP || (key == SDLK_TAB && (mods & SDL_KMOD_SHIFT));
                do {
                    selected = (selected + (previous ? rows - 1 : 1)) % rows;
                } while (!recovery && !host_setup_row_enabled(selected, &setup, form, advanced));
            } else if (!recovery && selected >= HOST_SETUP_DISK && selected <= HOST_SETUP_SOUND &&
                       selected != HOST_SETUP_ADVANCED &&
                       (key == SDLK_LEFT || key == SDLK_RIGHT || key == SDLK_SPACE)) {
                setup_change(&setup, selected, key == SDLK_LEFT ? -1 : 1);
                error[0] = 0;
            } else if (key == SDLK_LEFT && selected == primary) selected = cancel;
            else if (key == SDLK_RIGHT && selected == cancel) selected = primary;
            else if (!event.key.repeat &&
                     (key == SDLK_RETURN || key == SDLK_KP_ENTER ||
                      (key == SDLK_SPACE && (selected == cancel || selected == primary || selected == browse ||
                       (!recovery && (selected == HOST_SETUP_START_NOW ||
                                     selected == HOST_SETUP_FIRMWARE || selected == HOST_SETUP_ADVANCED ||
                                     selected == HOST_SETUP_INSTALL || selected == HOST_SETUP_IMPORT ||
                                     selected == HOST_SETUP_POWERPC || selected == HOST_SETUP_HOBBIT)))))) {
                if (selected == cancel) break;
                activate = 1;
            }
        }
        if (activate) {
            if (!recovery && (selected == HOST_SETUP_INSTALL || selected == HOST_SETUP_IMPORT)) {
                setup.source = selected == HOST_SETUP_INSTALL ? BEBOX_SETUP_SOURCE_CD : BEBOX_SETUP_SOURCE_DISK;
                selected = HOST_SETUP_IMAGE;
                error[0] = 0;
            } else if (managed && (selected == HOST_SETUP_POWERPC || selected == HOST_SETUP_HOBBIT)) {
                model_ram[setup.hobbit] = setup.ram_mb;
                setup.hobbit = selected == HOST_SETUP_HOBBIT;
                setup.ram_mb = model_ram[setup.hobbit];
                if (setup.hobbit) advanced = 0;
                error[0] = 0;
            } else if (!recovery && selected == HOST_SETUP_ADVANCED) {
                advanced = !advanced;
            } else {
                choose_file = selected == browse || (!recovery && selected == HOST_SETUP_FIRMWARE);
                submit = !choose_file;
            }
        }
        if (choose_file) {
            const int firmware = !recovery && selected == HOST_SETUP_FIRMWARE;
            const enum file_picker_kind kind = firmware ? FILE_PICK_FIRMWARE :
                setup.hobbit ? FILE_PICK_DISK :
                recovery || setup.source == BEBOX_SETUP_SOURCE_CD ? FILE_PICK_CD :
                setup.source == BEBOX_SETUP_SOURCE_DISK ? FILE_PICK_DISK : FILE_PICK_IMAGE;
            const char *current = firmware && *setup.firmware ? setup.firmware : setup.image;
            char *output = firmware ? setup.firmware : setup.image;
            const size_t capacity = firmware ? sizeof setup.firmware : sizeof setup.image;
            const int choice = run_file_picker(dialog.window, current, kind, output, capacity, interrupted);
            if (choice == -2) { result = -2; break; }
            if (choice > 0) {
                error[0] = 0;
                checked = 0;
                ++check_revision;
                if (!firmware) {
                    if (setup.hobbit) setup.source = BEBOX_SETUP_SOURCE_DISK;
                    edit = (host_path_edit){.caret = strlen(setup.image), .anchor = strlen(setup.image)};
                    selected = HOST_SETUP_IMAGE;
                }
            } else if (choice < 0) {
                snprintf(error, sizeof error, "%s", "Could not open the file picker.");
            }
        }
        if (!submit) continue;

        if (recovery) {
            const size_t length = strlen(setup.image) + 1;
            if (length > replacement_size) {
                snprintf(error, sizeof error, "%s", "The image path is too long.");
                continue;
            }
            if (bebox_setup_replace_install_cd(config_path, setup.image, error, sizeof error) != 0)
                continue;
            memcpy(replacement, setup.image, length);
        } else if (instance_root) {
            if (!bebox_instance_valid_name(name)) {
                snprintf(error, sizeof error, "Enter an instance name.");
                selected = HOST_SETUP_NAME;
                continue;
            }
            if (!preview.ready) continue;
            error[0] = 0;
            const int created = setup_create_instance(&dialog, instance_root, name, &setup, NULL,
                                                       instance_id, error, sizeof error, interrupted);
            if (!created) {
                checked = 0;
                ++check_revision;
                continue;
            }
            if (created < 0) { result = created == -3 ? 0 : created; break; }
        } else if (bebox_setup_apply(config_path, &setup, error, sizeof error) != 0) continue;
        result = managed && selected == HOST_SETUP_START_NOW ? SETUP_CREATED_AND_START : SETUP_CREATED;
        break;
    }
    if (check_thread) SDL_WaitThread(check_thread, NULL);
    return ui_modal_close(&dialog, result);
}
#endif

int plat_run_setup(const char *config_path)
{
#if defined(BEBOX_HAVE_SDL3)
    if (!ui_init_video()) return -1;
    const int result = run_setup(NULL, config_path, NULL, 0, NULL, NULL, NULL);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return result;
#else
    return -1;
#endif
}

int plat_recover_install_cd(const char *config_path, char *image, size_t image_size)
{
#if defined(BEBOX_HAVE_SDL3)
    if (!ui_init_video()) return -1;
    const int result = run_setup(g_video.win, config_path, image, image_size, NULL, NULL, NULL);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return result;
#else
    return -1;
#endif
}

#if defined(BEBOX_HAVE_SDL3)

static void change_live_setting(bebox_live_settings *settings, unsigned row, int direction)
{
    if (row == HOST_LIVE_SPEED) settings->fast = direction > 0;
    if (row == HOST_LIVE_SOUND) settings->sound = direction > 0;
    if (row == HOST_LIVE_VOLUME) {
        const int volume = settings->volume + direction * 5;
        settings->volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
    }
}
#endif

int plat_run_live_settings(const char *config_path, bebox_live_settings *settings,
                           int (*interrupted)(void))
{
#if defined(BEBOX_HAVE_SDL3)
    if (!g_video.win) return -1;
    const int width = HOST_SETTINGS_WIDTH, height = HOST_LIVE_SETTINGS_HEIGHT;
    struct ui_dialog dialog;
    if (!ui_modal_open(&dialog, g_video.win, "Blink603 Settings", width, height)) return -1;
    const Uint32 window_id = SDL_GetWindowID(dialog.window);
    bebox_live_settings candidate = *settings;
    unsigned selected = HOST_LIVE_SPEED;
    int pressed = -1;
    int pressed_value = -1;
    const char *error = "";
    int result = -1;
    while (dialog.renderer) {
        if (interrupted && interrupted()) { result = -2; break; }
        host_ui_canvas canvas = ui_dialog_begin(&dialog);
        if (!canvas.pixels) break;
        host_settings_draw(canvas, &candidate,
                            selected, config_path != NULL, error);
        if (ui_dialog_present(&dialog) != 0) break;
        SDL_Event event;
        const int next = ui_modal_wait(&dialog, &event, interrupted);
        if (next == UI_DIALOG_IDLE) continue;
        if (next != UI_DIALOG_EVENT) { result = next == UI_DIALOG_ABORTED ? -2 : 0; break; }

        int activate = 0;
        if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == window_id) {
            const SDL_Keycode key = event.key.key;
            if (key == SDLK_ESCAPE) { result = 0; break; }
            if (key == SDLK_UP || (key == SDLK_TAB && (event.key.mod & SDL_KMOD_SHIFT)))
                selected = (selected + HOST_LIVE_ROWS - 1) % HOST_LIVE_ROWS;
            else if (key == SDLK_DOWN || key == SDLK_TAB) selected = (selected + 1) % HOST_LIVE_ROWS;
            if (key == SDLK_LEFT || key == SDLK_RIGHT)
                change_live_setting(&candidate, selected, key == SDLK_RIGHT ? 1 : -1);
            activate = key == SDLK_RETURN || key == SDLK_KP_ENTER;
        }
        if (ui_is_window_event(event.type) && event.window.windowID == window_id &&
            event.type == SDL_EVENT_WINDOW_FOCUS_LOST)
            pressed = -1;
        if (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.windowID == window_id &&
            pressed == HOST_LIVE_VOLUME && (event.motion.state & SDL_BUTTON_LMASK)) {
            candidate.volume = host_settings_volume_at(event.motion.x);
        } else if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
            event.button.windowID == window_id && event.button.button == SDL_BUTTON_LEFT) {
            int value;
            const int hit = host_settings_hit(event.button.x, event.button.y, &value);
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                pressed = hit;
                pressed_value = value;
                if (hit == HOST_LIVE_VOLUME) {
                    selected = HOST_LIVE_VOLUME;
                    candidate.volume = value;
                }
                continue;
            }
            if (pressed == HOST_LIVE_VOLUME) {
                candidate.volume = host_settings_volume_at(event.button.x);
            } else if (hit >= 0 && hit == pressed && value == pressed_value) {
                selected = (unsigned)hit;
                activate = selected >= HOST_LIVE_CANCEL;
                if (value >= 0) change_live_setting(&candidate, selected, value ? 1 : -1);
            }
            pressed = -1;
        }
        if (!activate) continue;
        if (selected == HOST_LIVE_CANCEL) { result = 0; break; }
        if (config_path && bebox_setup_save_live_settings(config_path, &candidate) != 0) {
            error = "Could not save settings.";
            continue;
        }
        *settings = candidate;
        result = 1;
        break;
    }
    return ui_modal_close(&dialog, result);
#else
    return -1;
#endif
}

#if defined(BEBOX_HAVE_SDL3)
static unsigned step_hardware_number(unsigned value, unsigned maximum, unsigned step, int direction)
{
    if (value > maximum) value = maximum;
    if (direction < 0) return value < step ? 0 : value - step;
    return maximum - value < step ? maximum : value + step;
}

static int hardware_binary_choice(int current, int direction, int choice)
{
    if (choice >= 0) return choice != 0;
    if (direction) return direction > 0;
    return !current;
}

static void change_hardware_setting(bebox_hardware_settings *settings, host_settings_mode mode,
                                    host_hardware_page page, unsigned row, int direction, int coarse, int choice)
{
    (void)mode;
    if (page == HOST_HARDWARE_CONNECTIONS && row == HOST_NET_MODE) {
        const int current = settings->nat ? HOST_NET_NAT : settings->net ? HOST_NET_BRIDGE : HOST_NET_OFF;
        const int next = choice >= 0 ? choice : (current + (direction < 0 ? 2 : 1)) % 3;
        settings->net = next != HOST_NET_OFF;
        settings->nat = next == HOST_NET_NAT;
        if (next != HOST_NET_BRIDGE) settings->tap[0] = 0;
    }
    if (page == HOST_HARDWARE_MEDIA) {
        switch (row) {
        case HOST_MEDIA_CDOFFSET:
            settings->cdoffset = step_hardware_number(settings->cdoffset, INT_MAX,
                                                     coarse ? 2048 : 1, direction);
            break;
        case HOST_MEDIA_SHAREFREE:
            /* At 2048 MB the free area alone exceeds the FAT16 cluster limit. */
            settings->sharefree = step_hardware_number(settings->sharefree, 2047,
                                                       coarse ? 16 : 1, direction);
            break;
        case HOST_MEDIA_SLOWIDE:
            settings->slowide = hardware_binary_choice(settings->slowide, direction, choice);
            break;
        }
        return;
    }
    if (page != HOST_HARDWARE_MACHINE || !host_hardware_row_enabled(page, row, settings->hobbit)) return;
    switch (row) {
    case HOST_MACHINE_RAM:
        settings->ram_mb = bebox_hardware_step_ram(settings->hobbit, settings->ram_mb, direction);
        break;
    case HOST_MACHINE_CPU: {
        settings->cpu_603e = hardware_binary_choice(settings->cpu_603e, direction, choice);
        break;
    }
    case HOST_MACHINE_DISPLAY: {
        const int current = settings->s3 ? 2 : settings->bbvideo != 0;
        const int display = choice >= 0 ? choice : (current + (direction < 0 ? 2 : 1)) % 3;
        settings->s3 = display == 2;
        settings->bbvideo = display == 1;
        break;
    }
    case HOST_MACHINE_STOPONPANIC:
        settings->stoponpanic = hardware_binary_choice(settings->stoponpanic, direction, choice);
        break;
    case HOST_MACHINE_VOODOO:
        settings->voodoo_tmu_count = choice >= 0 ? choice :
            (settings->voodoo_tmu_count + (direction < 0 ? 2 : 1)) % 3;
        break;
    }
}

static char *hardware_text_field(bebox_hardware_settings *settings, host_hardware_page page,
                                 unsigned row, size_t *capacity)
{
    if (page == HOST_HARDWARE_BOOT && row == HOST_BOOT_ROM_SOURCE && !settings->hobbit) {
        *capacity = sizeof settings->rom;
        return settings->rom;
    }
    if (page == HOST_HARDWARE_CONNECTIONS && row == HOST_NET_ENDPOINT && settings->net && !settings->nat) {
        *capacity = sizeof settings->tap;
        return settings->tap;
    }
    if (page == HOST_HARDWARE_CONNECTIONS && row == HOST_CONNECTION_GAMEPORTS) {
        *capacity = sizeof settings->joystick;
        return settings->joystick;
    }
    if (page == HOST_HARDWARE_DISKS && row < host_hardware_rows(page)) {
        *capacity = sizeof settings->hd[0]; /* IDE and SCSI paths have the same capacity. */
        return row < 2 ? settings->hd[row] : settings->scsi[row - 2];
    }
    if (page == HOST_HARDWARE_MEDIA) {
        if (row == HOST_MEDIA_FLOPPY) {
            *capacity = sizeof settings->floppy;
            return settings->floppy;
        }
        if (row == HOST_MEDIA_CDIDE) {
            *capacity = sizeof settings->cdide;
            return settings->cdide;
        }
        if (row == HOST_MEDIA_SHARE) {
            *capacity = sizeof settings->share;
            return settings->share;
        }
    }
    return NULL;
}

static int hardware_settings_in_range(bebox_hardware_settings *settings)
{
    if (!bebox_hardware_ram_valid(settings->hobbit, settings->ram_mb) ||
        settings->voodoo_tmu_count < 0 || settings->voodoo_tmu_count > 2)
        return 0;
    for (unsigned i = 0; i < host_hardware_rows(HOST_HARDWARE_DISKS); i++) {
        size_t capacity;
        const char *field = hardware_text_field(settings, HOST_HARDWARE_DISKS, i, &capacity);
        if (!field || !memchr(field, 0, capacity)) return 0;
    }
    return memchr(settings->tap, 0, sizeof settings->tap) &&
           memchr(settings->cdide, 0, sizeof settings->cdide) &&
           memchr(settings->floppy, 0, sizeof settings->floppy) &&
           memchr(settings->share, 0, sizeof settings->share);
}
static void change_instance_settings(bebox_hardware_settings *hardware, bebox_live_settings *runtime,
                                     host_settings_mode mode, host_hardware_page page, unsigned row, int direction,
                                     int coarse, int choice)
{
    if (page == HOST_HARDWARE_BOOT) {
        if (row == HOST_BOOT_METHOD && !hardware->hobbit)
            hardware->boot = hardware_binary_choice(hardware->boot == BEBOX_BOOT_ROM, direction, choice)
                ? BEBOX_BOOT_ROM : BEBOX_BOOT_DIRECT;
        else if (row == HOST_BOOT_TARGET)
            hardware->boot_disk_only = hardware_binary_choice(hardware->boot_disk_only, direction, choice);
    } else if (page != HOST_HARDWARE_RUNTIME) {
        change_hardware_setting(hardware, mode, page, row, direction, coarse, choice);
    } else if (row == HOST_LIVE_SPEED) {
        runtime->fast = hardware_binary_choice(runtime->fast, direction, choice);
    } else if (row == HOST_LIVE_SOUND) {
        runtime->sound = hardware_binary_choice(runtime->sound, direction, choice);
    } else if (direction) {
        change_live_setting(runtime, row, direction);
    }
}

#include "connection_settings.inc"

enum { INSTANCE_SETTINGS_APPEARANCE_SAVED = 4 };

static char *instance_settings_field(bebox_hardware_settings *hardware, connection_settings *connection,
                                    host_instance_appearance *appearance, host_hardware_page page,
                                    unsigned selected, size_t *capacity)
{
    if (page == HOST_HARDWARE_GENERAL && selected == HOST_GENERAL_NAME) {
        *capacity = sizeof appearance->name;
        return appearance->name;
    }
    if (page >= HOST_HARDWARE_PAGES) return connection_field(connection, page, selected, capacity);
    return hardware_text_field(hardware, page, selected, capacity);
}

static int run_instance_settings(SDL_Window *owner, bebox_hardware_settings *settings,
                                 bebox_live_settings *runtime, host_settings_mode mode,
                                 host_hardware_page initial_page, const char *directory, const char *config,
                                 int select_name, int (*interrupted)(void))
{
    if (!owner || !settings || (mode == HOST_SETTINGS_RUNNING && settings->hobbit)) return -1;
    if (interrupted && interrupted()) return -2;
    bebox_hardware_settings candidate = *settings;
    if (mode != HOST_SETTINGS_SUSPENDED && mode != HOST_SETTINGS_APPEARANCE_ONLY &&
        !hardware_settings_in_range(&candidate)) return -1;
    bebox_live_settings candidate_runtime = runtime ? *runtime : (bebox_live_settings){0};
    char pending_path[PATH_MAX];
    const int pending = config && bebox_setup_pending_path(config, pending_path, sizeof pending_path) == 0 &&
        access(pending_path, F_OK) == 0;
    int save_runtime = 0;
    connection_settings connection = {0};

    const int width = HOST_HARDWARE_WIDTH;
    host_instance_appearance appearance = {.hobbit = settings->hobbit, .cpu_603e = settings->cpu_603e};
    const int has_appearance = directory && config &&
        (bebox_instance_read_appearance(directory, appearance.name, &appearance.icon) == 0 || select_name);
    if (mode == HOST_SETTINGS_APPEARANCE_ONLY && !has_appearance) return -1;
    if (has_appearance && pending) {
        bebox_cfg committed;
        bebox_cfg_init(&committed);
        if (bebox_cfg_parse_file(&committed, config) == 0) {
            appearance.hobbit = committed.hobbit;
            appearance.cpu_603e = committed.cpu_603e;
        }
    }
    video_preferences candidate_display = directory ? bebox_instance_load_display(directory) : g_display_preferences;
    video_preferences saved_display = candidate_display;
    host_instance_appearance saved_appearance = appearance;
    int appearance_saved = 0;
    host_hardware_page page = initial_page;
    if (!host_hardware_page_available(page, mode, has_appearance))
        page = mode == HOST_SETTINGS_SUSPENDED ? HOST_HARDWARE_RUNTIME : HOST_HARDWARE_MACHINE;
    const int height = (int)host_hardware_height(page);
    const char *title = mode == HOST_SETTINGS_RUNNING ? "Blink603 Hardware Settings" : "Blink603 Instance Settings";
    struct ui_dialog dialog;
    if (!ui_modal_open(&dialog, owner, title, width, height)) return -1;
    SDL_Window *window = dialog.window;
    const Uint32 id = SDL_GetWindowID(window);
    unsigned selected = 0;
    host_path_edit edit = page == HOST_HARDWARE_GENERAL ?
        (host_path_edit){.caret = strlen(appearance.name), .anchor = select_name ? 0 : strlen(appearance.name)} : (host_path_edit){0};
    const char *error = "";
    char boot_error[256];
    int pressed_page = -1, pressed_row = -1, pressed_choice = -1;
    int redraw = 1, present = 0;
    int result = -1;

    while (dialog.renderer) {
        if (interrupted && interrupted()) { result = -2; break; }
        size_t capacity = 0;
        char *field = instance_settings_field(&candidate, &connection, &appearance, page, selected, &capacity);
        ui_dialog_text_focus(&dialog, field ? 1 + (unsigned)page * 32 + selected : 0);
        if (redraw || present || dialog.text_dirty) {
            const unsigned page_height = host_hardware_height(page);
            if (dialog.height != page_height) {
                SDL_SetWindowSize(window, width, (int)page_height);
                if (!SDL_SetRenderLogicalPresentation(dialog.renderer, width, (int)page_height, SDL_LOGICAL_PRESENTATION_LETTERBOX)) break;
                dialog.height = page_height;
            }
            const unsigned scale = ui_output_scale(dialog.renderer, width, dialog.height);
            if (redraw || dialog.text_dirty || dialog.text_field || scale != dialog.raster.scale) {
                host_ui_canvas canvas = ui_dialog_begin(&dialog);
                if (!canvas.pixels) break;
                host_hardware_draw(canvas, &candidate, &candidate_runtime, mode, page, selected, edit, error,
                                   pending, save_runtime, &connection.fields,
                                   has_appearance ? &appearance : NULL, &candidate_display);
                if (ui_dialog_present(&dialog) != 0) break;
            } else if (ui_dialog_present_cached(&dialog) != 0) {
                break;
            }
            redraw = present = 0;
        }

        SDL_Event event;
        const int next = ui_modal_wait(&dialog, &event, interrupted);
        if (next == UI_DIALOG_IDLE) continue;
        if (next != UI_DIALOG_EVENT) { result = next == UI_DIALOG_ABORTED ? -2 : 0; break; }

        if (event.type == SDL_EVENT_RENDER_DEVICE_RESET || event.type == SDL_EVENT_RENDER_TARGETS_RESET) {
            if (event.type == SDL_EVENT_RENDER_DEVICE_RESET) ui_raster_free(&dialog.raster);
            redraw = 1;
            continue;
        }
        if (ui_is_window_event(event.type)) {
            if (event.window.windowID != id) continue;
            if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST)
                pressed_page = pressed_row = pressed_choice = -1;
            if (ui_window_needs_repaint(event.type)) present = 1;
            continue;
        }

        const int form = page >= HOST_HARDWARE_PAGES;
        const unsigned rows = host_hardware_rows(page);
        const unsigned focus_count = rows + 2;
        char edit_error[96] = "";
        int activate = 0;
        int moved_focus = 0;
        int browse = 0, connection_action = -1;
        if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == id) {
            const SDL_Keycode key = event.key.key;
            const unsigned mods = event.key.mod;
            pressed_page = pressed_row = pressed_choice = -1;
            if (key == SDLK_ESCAPE) {
                if (!form) { result = 0; break; }
                selected = connection_parent_row(page, connection.fields.index);
                page = HOST_HARDWARE_CONNECTIONS;
                edit = (host_path_edit){0};
                error = "";
                redraw = 1;
                continue;
            }
            redraw = 1;
            if (key == SDLK_TAB && (mods & SDL_KMOD_CTRL)) {
                if (!form) {
                    const unsigned step = (mods & SDL_KMOD_SHIFT) ? HOST_HARDWARE_PAGES - 1 : 1;
                    do {
                        page = (host_hardware_page)((page + step) % HOST_HARDWARE_PAGES);
                    } while (!host_hardware_page_available(page, mode, has_appearance));
                    selected = 0;
                    moved_focus = 1;
                }
            } else if (page == HOST_HARDWARE_GENERAL && selected == HOST_GENERAL_ICON &&
                       (key == SDLK_LEFT || key == SDLK_RIGHT || key == SDLK_UP || key == SDLK_DOWN)) {
                const int step = key == SDLK_LEFT ? -1 : key == SDLK_RIGHT ? 1 :
                           key == SDLK_UP ? -HOST_GENERAL_ICON_COLUMNS : HOST_GENERAL_ICON_COLUMNS;
                const int icon = (int)appearance.icon + step;
                if (icon >= 0 && icon < BEBOX_ICON_COUNT) appearance.icon = (bebox_instance_icon)icon;
                error = "";
            } else if (key == SDLK_TAB || key == SDLK_UP || key == SDLK_DOWN) {
                const int backwards = key == SDLK_UP || (key == SDLK_TAB && (mods & SDL_KMOD_SHIFT));
                do {
                    selected = (selected + (backwards ? focus_count - 1 : 1)) % focus_count;
                } while (!settings_row_available(&candidate, &connection, page, selected, mode, pending));
                moved_focus = 1;
            } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                if ((page == HOST_HARDWARE_GENERAL || page == HOST_HARDWARE_DISPLAY) &&
                    selected < rows) selected = rows;
                if (selected >= rows || (page == HOST_HARDWARE_BOOT && selected >= HOST_BOOT_TRY)) activate = 1;
                else if (page == HOST_HARDWARE_RUNTIME && selected == HOST_RUNTIME_SCOPE)
                    save_runtime = !save_runtime;
                else if (page == HOST_HARDWARE_CONNECTIONS && connection_configurable_row(selected))
                    connection_action = 0;
                else if (form && !field)
                    connection_action = page == HOST_HARDWARE_FORWARD_FORM && selected == 0 ? 2 : 1;
                else if (field) { selected++; moved_focus = 1; }
                else change_instance_settings(&candidate, &candidate_runtime, mode, page, selected, 0,
                                               (mods & SDL_KMOD_SHIFT) != 0, -1);
            } else if (field) {
                if (!event.key.repeat && key == SDLK_O && (mods & (SDL_KMOD_CTRL | SDL_KMOD_GUI)))
                    browse = host_hardware_field_has_browser(page, selected);
                else if (media_path_key(field, capacity, &edit, key, mods, edit_error, sizeof edit_error))
                    error = "";
            } else if (selected < rows && (key == SDLK_LEFT || key == SDLK_RIGHT)) {
                if (page == HOST_HARDWARE_DISPLAY) {
                    const unsigned count = selected == HOST_DISPLAY_SIZING ? VIDEO_SIZING_COUNT : VIDEO_FILTER_COUNT;
                    const unsigned step = key == SDLK_RIGHT ? 1 : count - 1;
                    if (selected == HOST_DISPLAY_SIZING)
                        candidate_display.sizing = (candidate_display.sizing + step) % count;
                    else
                        candidate_display.filter = (candidate_display.filter + step) % count;
                } else if (page == HOST_HARDWARE_RUNTIME && selected == HOST_RUNTIME_SCOPE)
                    save_runtime = key == SDLK_RIGHT;
                else if (form)
                    connection_action = key == SDLK_RIGHT ? 1 : 0;
                else change_instance_settings(&candidate, &candidate_runtime, mode, page, selected,
                                         key == SDLK_RIGHT ? 1 : -1, (mods & SDL_KMOD_SHIFT) != 0, -1);
            }
        } else if (event.type == SDL_EVENT_TEXT_INPUT && event.text.windowID == id && field) {
            media_path_insert(field, capacity, &edit, event.text.text, 0, edit_error, sizeof edit_error);
            if (!edit_error[0] && page == HOST_HARDWARE_BOOT) candidate.romdump[0] = 0;
            error = "";
            redraw = 1;
        } else if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
                   event.button.windowID == id &&
                   event.button.button == SDL_BUTTON_LEFT) {
            const int tab = form ? -1 : host_hardware_tab_hit(event.button.x, event.button.y, mode, has_appearance);
            int choice;
            int hit = host_hardware_control_hit(page, mode, candidate.hobbit, pending,
                                                      event.button.x, event.button.y, &choice);
            if (hit >= 0 && !settings_row_available(&candidate, &connection, page, hit, mode, pending)) hit = -1;
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                pressed_page = tab;
                pressed_row = hit;
                pressed_choice = choice;
                if (hit >= 0 && choice == -1) {
                    char *value = instance_settings_field(&candidate, &connection, &appearance,
                                                          page, hit, &capacity);
                    if (value) {
                        selected = (unsigned)hit;
                        pressed_page = pressed_row = pressed_choice = -1;
                        error = "";
                        ui_text_drag_begin(&dialog, 1 + (unsigned)page * 32 + selected, value, &edit,
                                           host_hardware_path_span(page, selected), event.button.x);
                    }
                }
                continue;
            }
            if (tab >= 0 && tab == pressed_page) {
                page = (host_hardware_page)tab;
                selected = 0;
                moved_focus = 1;
                redraw = 1;
            } else if (hit >= 0 && hit == pressed_row && choice == pressed_choice) {
                redraw = 1;
                const int new_focus = selected != (unsigned)hit;
                selected = (unsigned)hit;
                error = "";
                activate = selected >= rows || (page == HOST_HARDWARE_BOOT && selected >= HOST_BOOT_TRY);
                field = instance_settings_field(&candidate, &connection, &appearance, page, selected, &capacity);
                if (new_focus) {
                    const size_t end = field ? strlen(field) : 0;
                    edit = (host_path_edit){.caret = end, .anchor = end};
                }
                if (field) {
                    if (choice == 2) {
                        browse = 1;
                    } else if (choice == 1 && (*field || (page == HOST_HARDWARE_BOOT && *candidate.romdump))) {
                        field[0] = 0;
                        if (page == HOST_HARDWARE_BOOT) candidate.romdump[0] = 0;
                        edit = (host_path_edit){0};
                    }
                } else if (!activate && choice >= 0) {
                    if (page == HOST_HARDWARE_DISPLAY) {
                        if (selected == HOST_DISPLAY_SIZING) candidate_display.sizing = (video_sizing)choice;
                        else candidate_display.filter = (video_filter)choice;
                    } else if (page == HOST_HARDWARE_GENERAL)
                        appearance.icon = (bebox_instance_icon)choice;
                    else if (page == HOST_HARDWARE_RUNTIME && selected == HOST_RUNTIME_SCOPE)
                        save_runtime = choice != 0;
                    else if (form || (page == HOST_HARDWARE_CONNECTIONS && connection_configurable_row(selected)))
                        connection_action = choice;
                    else change_instance_settings(&candidate, &candidate_runtime, mode, page, selected, choice ? 1 : -1,
                                             (SDL_GetModState() & SDL_KMOD_SHIFT) != 0, choice);
                }
            }
            pressed_page = pressed_row = pressed_choice = -1;
        }
        if (connection_action >= 0) {
            if (!form) {
                const int forwarding = selected == HOST_NET_FORWARDS;
                const unsigned index = forwarding ? 0 : selected - HOST_CONNECTION_SERIAL_1;
                page = forwarding ? HOST_HARDWARE_FORWARD_FORM : HOST_HARDWARE_SERIAL_FORM;
                error = connection_open(&connection, &candidate, page, index);
                selected = 0;
            } else if (page == HOST_HARDWARE_FORWARD_FORM && selected == 0) {
                error = connection_change_rule(&connection, connection_action);
            } else {
                if (event.type == SDL_EVENT_KEY_DOWN && page == HOST_HARDWARE_SERIAL_FORM) {
                    const int previous = event.key.key == SDLK_LEFT;
                    connection.fields.type = (connection.fields.type + PLAT_SERIAL_MODES +
                                              (previous ? -1 : 1)) % PLAT_SERIAL_MODES;
                } else {
                    connection.fields.type = (unsigned)connection_action;
                }
                error = "";
            }
            if (!error) error = "";
            redraw = 1;
            continue;
        }
        if (edit_error[0]) error = "The value is too long or contains unsupported characters.";
        if (moved_focus) {
            while (!settings_row_available(&candidate, &connection, page, selected, mode, pending)) ++selected;
            const char *next_field = instance_settings_field(&candidate, &connection, &appearance,
                                                             page, selected, &capacity);
            const size_t end = next_field ? strlen(next_field) : 0;
            edit = (host_path_edit){.caret = end, .anchor = end};
            error = "";
        }
        if (browse) {
            const char *current = field;
            char path[PATH_MAX];
            if (page == HOST_HARDWARE_BOOT && !*field) {
                char preferred[1024];
                if (bebox_app_load_rom_directory(preferred, sizeof preferred) > 0) {
                    snprintf(path, sizeof path, "%s", preferred);
                    current = path;
                }
            }
            if (current == field && directory && field[0] != '/') {
                if (!file_picker_join(path, sizeof path, directory, field)) {
                    error = "The image path is too long.";
                    continue;
                }
                current = path;
            }
            const enum file_picker_kind kind = page == HOST_HARDWARE_BOOT ? FILE_PICK_FIRMWARE :
                page == HOST_HARDWARE_MEDIA && selected == HOST_MEDIA_CDIDE ? FILE_PICK_CD :
                page == HOST_HARDWARE_MEDIA && selected == HOST_MEDIA_SHARE ? FILE_PICK_LIBRARY : FILE_PICK_IMAGE;
            const int choice = run_file_picker(window, current, kind,
                                               field, capacity, interrupted);
            if (choice == -2) { result = -2; break; }
            if (choice > 0) {
                if (page == HOST_HARDWARE_BOOT) candidate.romdump[0] = 0;
                if (directory) bebox_instance_relativize_path(directory, field);
                edit = (host_path_edit){.caret = strlen(field), .anchor = strlen(field)};
                error = "";
            } else if (choice < 0) {
                error = "Could not open the file picker.";
            }
            continue;
        }
        if (activate) {
            if (form) {
                if (selected == rows) {
                    const char *problem = connection_save(&connection, &candidate, page);
                    if (problem) {
                        error = problem;
                        redraw = 1;
                        continue;
                    }
                }
                selected = connection_parent_row(page, connection.fields.index);
                page = HOST_HARDWARE_CONNECTIONS;
                edit = (host_path_edit){0};
                error = "";
                redraw = 1;
                continue;
            }
            const int display_changed = candidate_display.sizing != saved_display.sizing ||
                                        candidate_display.filter != saved_display.filter;
            if (page == HOST_HARDWARE_DISPLAY) {
                if (selected != rows) { result = 0; break; }
                if (display_changed && directory && bebox_instance_save_display(directory, candidate_display) != 0) {
                    error = "Could not save the display preferences.";
                    continue;
                }
                saved_display = candidate_display;
                if (owner == g_video.win) {
                    g_display_preferences = candidate_display;
                    video_repaint();
                }
                if (memcmp(settings, &candidate, sizeof candidate) ||
                    (runtime && memcmp(runtime, &candidate_runtime, sizeof candidate_runtime)) ||
                    appearance.icon != saved_appearance.icon || strcmp(appearance.name, saved_appearance.name)) continue;
                result = 0;
                break;
            }
            if (display_changed && (selected == rows ||
                (page == HOST_HARDWARE_BOOT && selected == HOST_BOOT_TRY))) {
                error = "Save your display changes on the Display page first.";
                continue;
            }
            if (page == HOST_HARDWARE_GENERAL) {
                if (selected != rows) { result = 0; break; }
                if (!bebox_instance_valid_name(appearance.name)) {
                    selected = HOST_GENERAL_NAME;
                    edit = (host_path_edit){.caret = strlen(appearance.name), .anchor = 0};
                    error = "Enter an instance name.";
                    continue;
                }
                if (bebox_instance_save_appearance(directory, appearance.name, appearance.icon) != 0) {
                    error = "Could not save the instance name and icon.";
                    continue;
                }
                appearance_saved = 1;
                saved_appearance = appearance;
                if (mode == HOST_SETTINGS_SESSION) plat_set_instance_title(appearance.name);
                if (memcmp(settings, &candidate, sizeof candidate) ||
                    (runtime && memcmp(runtime, &candidate_runtime, sizeof candidate_runtime))) {
                    /* Keep the dialog open when other pages still have unapplied edits. */
                    continue;
                }
                result = INSTANCE_SETTINGS_APPEARANCE_SAVED;
                break;
            }
            if ((selected == rows || (page == HOST_HARDWARE_BOOT && selected == HOST_BOOT_TRY)) &&
                (appearance.icon != saved_appearance.icon ||
                 strcmp(appearance.name, saved_appearance.name))) {
                error = "Save your name or icon changes in General first.";
                continue;
            }
            if (page == HOST_HARDWARE_BOOT && selected == HOST_BOOT_DISCARD) {
                if (!pending) continue;
                if (bebox_setup_finish_pending(config, 0) != 0) {
                    error = "Could not remove pending settings.";
                    continue;
                }
                result = 3;
                break;
            }
            const int trial = page == HOST_HARDWARE_BOOT && selected == HOST_BOOT_TRY;
            if (trial && mode == HOST_SETTINGS_SESSION) continue;
            if (selected == rows || trial) {
                if (mode == HOST_SETTINGS_SESSION && page == HOST_HARDWARE_RUNTIME &&
                    !memcmp(settings, &candidate, sizeof candidate)) {
                    if (save_runtime && bebox_setup_save_live_settings(config, &candidate_runtime) != 0) {
                        error = "Could not save runtime settings.";
                        continue;
                    }
                    *runtime = candidate_runtime;
                    result = 1;
                    break;
                }
                if (candidate.nat || candidate.tap[0]) candidate.net = 1;
                if (candidate.nat && candidate.tap[0]) {
                    error = "Clear the TAP/UDP endpoint when using NAT.";
                    continue;
                }
                if (plat_net_nat_validate_forwards(candidate.netforward) != 0) {
                    page = HOST_HARDWARE_CONNECTIONS;
                    selected = HOST_NET_FORWARDS;
                    error = "Open Port forwarding to replace invalid rules.";
                    continue;
                }
                if (plat_joystick_validate(candidate.joystick) != 0) {
                    page = HOST_HARDWARE_CONNECTIONS;
                    selected = HOST_CONNECTION_GAMEPORTS;
                    edit = (host_path_edit){.caret = strlen(candidate.joystick), .anchor = strlen(candidate.joystick)};
                    error = "Use comma-separated device indices or -.";
                    continue;
                }
                unsigned serial_slot = 0;
                while (serial_slot < 4 && plat_serial_validate(candidate.serial_port[serial_slot]) == 0)
                    ++serial_slot;
                if (serial_slot < 4) {
                    page = HOST_HARDWARE_CONNECTIONS;
                    selected = HOST_CONNECTION_SERIAL_1 + serial_slot;
                    error = "Choose a valid backend for this serial port.";
                    continue;
                }
                if (mode != HOST_SETTINGS_SUSPENDED &&
                    bebox_setup_validate_hardware_boot(&candidate, directory, boot_error, sizeof boot_error) != 0) {
                    if (mode != HOST_SETTINGS_RUNNING) {
                        page = HOST_HARDWARE_BOOT;
                        selected = HOST_BOOT_METHOD;
                    }
                    error = boot_error;
                    continue;
                }
                if (directory && mode != HOST_SETTINGS_SUSPENDED)
                    bebox_instance_relativize_settings(directory, &candidate);
                if (mode == HOST_SETTINGS_SESSION || (mode == HOST_SETTINGS_STOPPED && pending)) {
                    if (bebox_setup_stage_settings(config, &candidate) != 0) {
                        error = "Could not save settings for the next cold start.";
                        continue;
                    }
                    if (mode == HOST_SETTINGS_SESSION || (runtime &&
                        bebox_setup_save_live_settings(config, &candidate_runtime) == 0)) {
                        result = trial ? 2 : mode == HOST_SETTINGS_SESSION ? 3 : 1;
                        if (mode == HOST_SETTINGS_SESSION && page == HOST_HARDWARE_RUNTIME) {
                            if (save_runtime && bebox_setup_save_live_settings(config, &candidate_runtime) != 0) {
                                error = "Hardware saved. Could not save runtime settings.";
                                continue;
                            }
                            if (candidate.hobbit) candidate_runtime.sound = 0;
                            *runtime = candidate_runtime;
                            result = 1;
                        }
                        break;
                    }
                    error = "Could not save runtime settings.";
                    continue;
                }
                if (config && bebox_setup_save_settings(config,
                        mode == HOST_SETTINGS_SUSPENDED ? NULL : &candidate, &candidate_runtime) != 0) {
                    error = "Could not save instance settings.";
                    continue;
                }
                if (!config) *settings = candidate;
                result = trial ? 2 : 1;
            }
            else result = 0;
            break;
        }
    }
    if (result == 0 && appearance_saved) result = INSTANCE_SETTINGS_APPEARANCE_SAVED;
    return ui_modal_close(&dialog, result);
}
#endif

int plat_run_hardware_settings(bebox_hardware_settings *settings, int (*interrupted)(void))
{
#if defined(BEBOX_HAVE_SDL3)
    return run_instance_settings(g_video.win, settings, NULL, HOST_SETTINGS_RUNNING,
                                 HOST_HARDWARE_MACHINE, g_managed_instance ? "." : NULL, NULL, 0, interrupted);
#else
    return -1;
#endif
}

int plat_run_session_settings(const char *config, bebox_live_settings *runtime,
                              int show_runtime, int (*interrupted)(void))
{
#if defined(BEBOX_HAVE_SDL3)
    if (!config || !g_video.win) return -1;
    bebox_hardware_settings draft;
    bebox_live_settings configured;
    if (bebox_setup_load_draft(config, &draft, &configured) != 0 &&
        bebox_setup_load_settings(config, &draft, &configured) != 0) return -1;
    const int result = run_instance_settings(g_video.win, &draft, runtime, HOST_SETTINGS_SESSION,
                                 show_runtime ? HOST_HARDWARE_RUNTIME : HOST_HARDWARE_MACHINE,
                                 g_managed_instance ? "." : NULL, config, 0, interrupted);
    return result == INSTANCE_SETTINGS_APPEARANCE_SAVED ? 0 : result;
#else
    return -1;
#endif
}

#if defined(BEBOX_HAVE_SDL3)
static int guest_tools_offer(SDL_Window *owner, const char *title, const char *message,
                             const char *accept, const char *dismiss, int (*interrupted)(void))
{
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, dismiss}, {0, 1, accept}
    };
    return paint_offer(owner, title, message, buttons, accept ? 2 : 1, interrupted);
}

static int find_guest_tools(const char *pinned_path, bebox_guest_tools *tools, char *error, size_t size)
{
    char app_dir[PATH_MAX];
    return bebox_guest_tools_find(plat_app_dir(app_dir, sizeof app_dir) == 0 ? app_dir : NULL,
                                  pinned_path, tools, error, size);
}

static int choose_guest_tools(SDL_Window *owner, bebox_guest_tools *tools, int (*interrupted)(void))
{
    char error[160];
    const int found = find_guest_tools(NULL, tools, error, sizeof error);
    char available[160];
    snprintf(available, sizeof available, "Available Guest Tools disc: %s.",
             tools->version[0] ? tools->version : "version unknown");
    const char *message = found == 0 ? available :
        "Choose a Blink603 Guest Tools disc image.";
    for (;;) {
        const SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
            {0, 2, "Choose ISO..."}, {0, 1, "Use Disc"}
        };
        const int choice = paint_offer(owner, "Install Guest Tools", message, buttons,
                                       found == 0 ? 3 : 2, interrupted);
        if (choice <= 1) return choice;
        char picked[PATH_MAX];
        const int result = run_file_picker(owner, NULL, FILE_PICK_CD, picked, sizeof picked, interrupted);
        if (result <= 0) return result;
        if (bebox_guest_tools_import(picked, tools, error, sizeof error) == 0) return 1;
        message = "Could not use that file. Choose a Blink603 Guest Tools disc image to try again.";
    }
}

static int guest_tools_connected(SDL_Window *owner, const char *version, int (*interrupted)(void))
{
    char message[220];
    snprintf(message, sizeof message, "Guest Tools: %s\n"
        "In BeOS, choose Mount > BLINK603_TOOLS on the desktop. "
        "Open SETUP to install or DIAGNOSE to check the guest.",
        *version ? version : "version unknown");
    return guest_tools_offer(owner, "Guest Tools Disc Inserted", message, NULL, "OK", interrupted);
}

static const char *guest_tools_mounted_pin(const char *path)
{
    const char *slash = strrchr(path, '/');
    const size_t prefix = sizeof BEBOX_GUEST_TOOLS_PIN_PREFIX - 1;
    if (!slash || (size_t)(slash + 1 - path) < prefix) return NULL;
    const char *pin = slash + 1 - prefix;
    return (pin == path || pin[-1] == '/') && bebox_guest_tools_is_pinned_path(pin) ? pin : NULL;
}
#endif

#include "instance_manager.inc"

int plat_install_guest_tools(const plat_cd_slot *slots, unsigned count, const char *instance,
                             int (*apply)(void *, unsigned, const char *, char *, size_t),
                             void *user, int (*interrupted)(void))
{
#if defined(BEBOX_HAVE_SDL3)
    SDL_Window *owner = g_video.win;
    if (!owner || !slots || !apply) return -1;
    if (!count)
        return guest_tools_offer(owner, "Install Guest Tools", instance
            ? "This machine needs a CD drive. Shut down BeOS, choose Add CD drive in the instance's menu, then start BeOS again."
            : "This machine needs a CD drive. Shut down BeOS and add a CD drive before trying again.",
            NULL, "OK", interrupted);

    unsigned drive = 0;
    int replace_tools = 0;
    for (unsigned i = 0; i < count; ++i) {
        const char *mounted = slots[i].mounted;
        if (!mounted) {
            if (slots[drive].mounted) drive = i;
        } else {
            char version[64];
            if (bebox_guest_tools_disc_version(mounted, version) != 0) continue;
            const char *pin = guest_tools_mounted_pin(mounted);
            bebox_guest_tools known;
            if (!version[0] && pin && find_guest_tools(pin, &known, NULL, 0) == 0)
                strcpy(version, known.version);
            char message[240];
            snprintf(message, sizeof message, "Inserted Guest Tools disc: %s.\n"
                     "In BeOS, unmount BLINK603_TOOLS before swapping discs.",
                     version[0] ? version : "version unknown");
            const int choice = guest_tools_offer(owner, "Guest Tools Disc", message,
                                                 "Change Disc...", "Close", interrupted);
            if (choice <= 0) return choice;
            drive = i;
            replace_tools = 1;
            break;
        }
    }

    bebox_guest_tools tools;
    const int choice = choose_guest_tools(owner, &tools, interrupted);
    if (choice <= 0) return choice;
    if (slots[drive].mounted && !replace_tools) {
        const char *name = strrchr(slots[drive].mounted, '/');
        char message[220];
        snprintf(message, sizeof message, "Replace the disc in the CD drive with Guest Tools?\nCurrent disc: %.125s",
                 name ? name + 1 : slots[drive].mounted);
        const int replace = guest_tools_offer(owner, "Install Guest Tools", message,
                                               "Replace Disc", "Cancel", interrupted);
        if (replace <= 0) return replace;
    }
    char path[PATH_MAX], error[160] = "";
    const int pinned = instance ? bebox_guest_tools_pin(&tools, instance, path, sizeof path, error, sizeof error)
                                : bebox_guest_tools_pin_shared(&tools, path, sizeof path, error, sizeof error);
    if (pinned != 0 || apply(user, slots[drive].id, path, error, sizeof error) != 0)
        return guest_tools_offer(owner, "Install Guest Tools",
            pinned != 0 ? "Could not prepare the Guest Tools disc." : error,
            NULL, "OK", interrupted);
    return guest_tools_connected(owner, tools.version, interrupted);
#else
    return -1;
#endif
}

int plat_run_cd_picker(const plat_cd_slot *slots, unsigned count,
                       int (*apply)(void *, unsigned, const char *, char *, size_t),
                       void *user, int (*interrupted)(void), int floppy)
{
#if defined(BEBOX_HAVE_SDL3)
    if (!g_video.win || !slots || !count || !apply) return -1;
    const char *driver = SDL_GetCurrentVideoDriver();
    if (!driver || !strcmp(driver, "dummy") || !strcmp(driver, "offscreen")) return -1;
    const int width = HOST_CD_WIDTH, height = HOST_CD_HEIGHT;
    struct ui_dialog dialog;
    if (!ui_modal_open(&dialog, g_video.win, floppy ? "Blink603 Floppy Drive" : "Blink603 CD Drive",
                       width, height)) return -1;
    SDL_Window *window = dialog.window;
    const Uint32 id = SDL_GetWindowID(window);

    char path[sizeof ((bebox_machine_setup *)0)->image] = "";
    host_path_edit edit = {0};
    char error[128] = "";
    unsigned drive = 0, selected = HOST_CD_PATH;
    int pressed = -1;
    unsigned pressed_drive = 0;
    int result = -1;
    while (dialog.renderer) {
        if (interrupted && interrupted()) { result = -2; break; }
        ui_dialog_text_focus(&dialog, selected == HOST_CD_PATH ? 1 : 0);
        host_ui_canvas canvas = ui_dialog_begin(&dialog);
        if (!canvas.pixels) break;
        host_cd_draw(canvas, slots, count, drive, selected,
                     path, edit, error, floppy);
        if (ui_dialog_present(&dialog) != 0) break;
        SDL_Event event;
        const int next = ui_modal_wait(&dialog, &event, interrupted);
        if (next == UI_DIALOG_IDLE) continue;
        if (next != UI_DIALOG_EVENT) { result = next == UI_DIALOG_ABORTED ? -2 : 0; break; }

        int action = -1;
        if (event.type == SDL_EVENT_TEXT_INPUT && event.text.windowID == id && selected == HOST_CD_PATH) {
            media_path_insert(path, sizeof path, &edit, event.text.text, 0, error, sizeof error);
        } else if (event.type == SDL_EVENT_DROP_FILE || event.type == SDL_EVENT_DROP_TEXT) {
            if (event.drop.windowID == id && event.type == SDL_EVENT_DROP_FILE) {
                media_path_insert(path, sizeof path, &edit, event.drop.data, 1, error, sizeof error);
                selected = HOST_CD_PATH;
            }
        } else if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == id) {
            const SDL_Keycode key = event.key.key;
            const unsigned mods = event.key.mod;
            if (key == SDLK_ESCAPE) { result = 0; break; }
            if (selected == HOST_CD_PATH &&
                media_path_key(path, sizeof path, &edit, key, mods, error, sizeof error))
                continue;
            if (key == SDLK_TAB) {
                const unsigned step = (mods & SDL_KMOD_SHIFT) ? HOST_CD_ROWS - 1 : 1;
                do { selected = (selected + step) % HOST_CD_ROWS; }
                while (selected == HOST_CD_EJECT && !slots[drive].mounted);
            } else if (selected == HOST_CD_DRIVE && (key == SDLK_LEFT || key == SDLK_RIGHT)) {
                drive = (drive + (key == SDLK_LEFT ? count - 1 : 1)) % count;
                error[0] = 0;
            } else if (!event.key.repeat && (key == SDLK_RETURN || key == SDLK_KP_ENTER)) {
                if (selected == HOST_CD_DRIVE) selected = HOST_CD_PATH;
                else action = selected == HOST_CD_PATH ? HOST_CD_MOUNT : (int)selected;
            } else if (!event.key.repeat && key == SDLK_SPACE && selected >= HOST_CD_BROWSE) {
                action = (int)selected;
            }
        } else if (ui_is_window_event(event.type) && event.window.windowID == id &&
                   event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
            pressed = -1;
        } else if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
                   event.button.windowID == id &&
                   event.button.button == SDL_BUTTON_LEFT) {
            unsigned hit_drive = drive;
            const int hit = host_cd_hit(event.button.x, event.button.y, count, &hit_drive);
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                pressed = hit;
                pressed_drive = hit_drive;
                if (hit == HOST_CD_PATH) {
                    selected = HOST_CD_PATH;
                    pressed = -1;
                    ui_text_drag_begin(&dialog, 1, path, &edit,
                                       host_path_span(HOST_CD_WIDTH), event.button.x);
                }
                continue;
            }
            const int clicked = hit >= 0 && hit == pressed && hit_drive == pressed_drive;
            pressed = -1;
            if (!clicked || (hit == HOST_CD_EJECT && !slots[drive].mounted)) continue;
            selected = (unsigned)hit;
            if (hit == HOST_CD_DRIVE) {
                drive = hit_drive;
                error[0] = 0;
            } else {
                action = hit;
            }
        }
        if (action == HOST_CD_CANCEL) { result = 0; break; }
        if (action == HOST_CD_BROWSE) {
            const char *current = *path ? path : slots[drive].mounted;
            const int choice = run_file_picker(window, current, floppy ? FILE_PICK_IMAGE : FILE_PICK_CD,
                                               path, sizeof path, interrupted);
            if (choice == -2) { result = -2; break; }
            if (choice > 0) {
                edit = (host_path_edit){.caret = strlen(path), .anchor = strlen(path)};
                error[0] = 0;
                selected = HOST_CD_PATH;
            } else if (choice < 0) {
                snprintf(error, sizeof error, "%s", "Could not open the file picker.");
            }
            continue;
        }
        if (action == HOST_CD_MOUNT && !*path) {
            snprintf(error, sizeof error, "%s", floppy ? "Enter the path to a floppy image."
                                                        : "Enter the path to an ISO or CUE file.");
            selected = HOST_CD_PATH;
            continue;
        }
        const int eject = action == HOST_CD_EJECT && slots[drive].mounted;
        if (action == HOST_CD_MOUNT || eject) {
            error[0] = 0;
            if (apply(user, slots[drive].id, eject ? NULL : path, error, sizeof error) == 0) {
                result = 1;
                break;
            }
        }
    }
    return ui_modal_close(&dialog, result);
#else
    return -1;
#endif
}

/* Audio */

#if defined(BEBOX_HAVE_SDL3)
static SDL_AudioStream *audio_stream;
static void (*audio_callback)(int16_t *, int);
static int audio_init_owned;

static void SDLCALL plat_sdl3_audio_cb(void *userdata, SDL_AudioStream *stream,
                                      int additional_bytes, int total_bytes)
{
    (void)userdata;
    (void)total_bytes;
    while (additional_bytes > 0) {
        /* Keep the existing guest PCM block size and initialize unwritten samples to silence. */
        int16_t samples[PLAT_AUDIO_SAMPLES * PLAT_AUDIO_CHANNELS] = {0};
        const int size = (int)sizeof samples;
        audio_callback(samples, size);
        if (!SDL_PutAudioStreamData(stream, samples, size)) break;
        additional_bytes -= size;
    }
}
#endif

int plat_audio_open(void (*cb)(int16_t *stream, int len))
{
#if defined(BEBOX_HAVE_SDL3)
    if (!cb || audio_stream) return -1;
    if (!SDL_WasInit(SDL_INIT_AUDIO)) {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            fprintf(stderr, "plat: no audio (%s)\n", SDL_GetError());
            return -1;
        }
        audio_init_owned = 1;
    }

    const SDL_AudioSpec want = {
        .format = SDL_AUDIO_S16,
        .channels = PLAT_AUDIO_CHANNELS,
        .freq = PLAT_AUDIO_RATE,
    };
    /* SDL opens the stream paused, so the caller can initialize guest state first. */
    audio_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want,
                                            plat_sdl3_audio_cb, NULL);
    if (!audio_stream) {
        fprintf(stderr, "plat: no audio (%s)\n", SDL_GetError());
        plat_audio_close();
        return -1;
    }
    audio_callback = cb;
    return 0;
#else
    (void)cb;
    return -1;
#endif
}

void plat_audio_pause(int pause_on)
{
#if defined(BEBOX_HAVE_SDL3)
    if (!audio_stream) return;
    if (pause_on) {
        SDL_PauseAudioStreamDevice(audio_stream);
        /* Discard frames from before the pause or a resumed checkpoint. */
        SDL_ClearAudioStream(audio_stream);
    } else {
        SDL_ResumeAudioStreamDevice(audio_stream);
    }
#else
    (void)pause_on;
#endif
}

void plat_audio_close(void)
{
#if defined(BEBOX_HAVE_SDL3)
    if (audio_stream) SDL_DestroyAudioStream(audio_stream);
    audio_stream = NULL;
    audio_callback = NULL;
    if (audio_init_owned) SDL_QuitSubSystem(SDL_INIT_AUDIO);
    audio_init_owned = 0;
#endif
}

/* Input */

typedef struct {
    double at;      /* Guest seconds. */
    unsigned code;
    double hold;
    unsigned state;
} plat_key_event;

static plat_key_event *g_keys;
static size_t          g_key_count;

int plat_input_script_load(const char *spec)
{
    if (!spec) return -1;

    free(g_keys);
    g_keys      = NULL;
    g_key_count = 0;

    if (*spec == '\0') return 0;

    size_t cap = 0;
    const char *p = spec;

    while (*p) {
        char *end = NULL;
        double at = strtod(p, &end);

        if (end == p || *end != ':' || !isfinite(at) || at < 0) {
            free(g_keys);
            g_keys = NULL;
            g_key_count = 0;
            return -1;
        }
        p = end + 1;

        unsigned long code = strtoul(p, &end, 16);
        if (end == p || code == 0 || code > 0xff) {
            free(g_keys);
            g_keys = NULL;
            g_key_count = 0;
            return -1;
        }
        p = end;

        double hold = 0.0;
        if (*p == ':') {
            p++;
            double h = strtod(p, &end);
            if (end == p || !isfinite(h) || h < 0 || !isfinite(at + h)) {
                free(g_keys);
                g_keys = NULL;
                g_key_count = 0;
                return -1;
            }
            hold = h;
            p = end;
        }

        if (g_key_count == cap) {
            size_t ncap = cap ? cap * 2 : 8;
            plat_key_event *n = realloc(g_keys, ncap * sizeof(*n));
            if (!n) {
                free(g_keys);
                g_keys = NULL;
                g_key_count = 0;
                return -1;
            }
            g_keys = n;
            cap = ncap;
        }
        g_keys[g_key_count].at   = at;
        g_keys[g_key_count].code = code;
        g_keys[g_key_count].hold = hold;
        g_keys[g_key_count].state = code & 0x80 ? 1 : 0;
        g_key_count++;

        if (*p == ',') {
            p++;
            continue;
        }
        if (*p != '\0') {
            free(g_keys);
            g_keys = NULL;
            g_key_count = 0;
            return -1;
        }
    }

    return 0;
}

#if defined(BEBOX_HAVE_SDL3)
/* Map SDL scancodes to PS/2 set 1. Zero entries are not forwarded. */
enum { PS2_EXTENDED = 0x100, PS2_EXTENDED_PREFIX = 0xe0 };
static const uint16_t k_scancode_map[SDL_SCANCODE_COUNT] = {
    [SDL_SCANCODE_ESCAPE]       = 0x01,
    [SDL_SCANCODE_1]            = 0x02,
    [SDL_SCANCODE_2]            = 0x03,
    [SDL_SCANCODE_3]            = 0x04,
    [SDL_SCANCODE_4]            = 0x05,
    [SDL_SCANCODE_5]            = 0x06,
    [SDL_SCANCODE_6]            = 0x07,
    [SDL_SCANCODE_7]            = 0x08,
    [SDL_SCANCODE_8]            = 0x09,
    [SDL_SCANCODE_9]            = 0x0a,
    [SDL_SCANCODE_0]            = 0x0b,
    [SDL_SCANCODE_MINUS]        = 0x0c,
    [SDL_SCANCODE_EQUALS]       = 0x0d,
    [SDL_SCANCODE_BACKSPACE]    = 0x0e,
    [SDL_SCANCODE_TAB]          = 0x0f,
    [SDL_SCANCODE_Q]            = 0x10,
    [SDL_SCANCODE_W]            = 0x11,
    [SDL_SCANCODE_E]            = 0x12,
    [SDL_SCANCODE_R]            = 0x13,
    [SDL_SCANCODE_T]            = 0x14,
    [SDL_SCANCODE_Y]            = 0x15,
    [SDL_SCANCODE_U]            = 0x16,
    [SDL_SCANCODE_I]            = 0x17,
    [SDL_SCANCODE_O]            = 0x18,
    [SDL_SCANCODE_P]            = 0x19,
    [SDL_SCANCODE_LEFTBRACKET]  = 0x1a,
    [SDL_SCANCODE_RIGHTBRACKET] = 0x1b,
    [SDL_SCANCODE_RETURN]       = 0x1c,
    [SDL_SCANCODE_LCTRL]        = 0x1d,
    [SDL_SCANCODE_A]            = 0x1e,
    [SDL_SCANCODE_S]            = 0x1f,
    [SDL_SCANCODE_D]            = 0x20,
    [SDL_SCANCODE_F]            = 0x21,
    [SDL_SCANCODE_G]            = 0x22,
    [SDL_SCANCODE_H]            = 0x23,
    [SDL_SCANCODE_J]            = 0x24,
    [SDL_SCANCODE_K]            = 0x25,
    [SDL_SCANCODE_L]            = 0x26,
    [SDL_SCANCODE_SEMICOLON]    = 0x27,
    [SDL_SCANCODE_APOSTROPHE]   = 0x28,
    [SDL_SCANCODE_GRAVE]        = 0x29,
    [SDL_SCANCODE_LSHIFT]       = 0x2a,
    [SDL_SCANCODE_BACKSLASH]    = 0x2b,
    [SDL_SCANCODE_Z]            = 0x2c,
    [SDL_SCANCODE_X]            = 0x2d,
    [SDL_SCANCODE_C]            = 0x2e,
    [SDL_SCANCODE_V]            = 0x2f,
    [SDL_SCANCODE_B]            = 0x30,
    [SDL_SCANCODE_N]            = 0x31,
    [SDL_SCANCODE_M]            = 0x32,
    [SDL_SCANCODE_COMMA]        = 0x33,
    [SDL_SCANCODE_PERIOD]       = 0x34,
    [SDL_SCANCODE_SLASH]        = 0x35,
    [SDL_SCANCODE_RSHIFT]       = 0x36,
    [SDL_SCANCODE_KP_MULTIPLY]  = 0x37,
    [SDL_SCANCODE_LALT]         = 0x38,
    [SDL_SCANCODE_SPACE]        = 0x39,
    [SDL_SCANCODE_CAPSLOCK]     = 0x3a,
    [SDL_SCANCODE_F1]           = 0x3b,
    [SDL_SCANCODE_F2]           = 0x3c,
    [SDL_SCANCODE_F3]           = 0x3d,
    [SDL_SCANCODE_F4]           = 0x3e,
    [SDL_SCANCODE_F5]           = 0x3f,
    [SDL_SCANCODE_F6]           = 0x40,
    [SDL_SCANCODE_F7]           = 0x41,
    [SDL_SCANCODE_F8]           = 0x42,
    [SDL_SCANCODE_F9]           = 0x43,
    [SDL_SCANCODE_F10]          = 0x44,
    [SDL_SCANCODE_NUMLOCKCLEAR] = 0x45,
    [SDL_SCANCODE_SCROLLLOCK]   = 0x46,
    [SDL_SCANCODE_KP_7]         = 0x47,
    [SDL_SCANCODE_KP_8]         = 0x48,
    [SDL_SCANCODE_KP_9]         = 0x49,
    [SDL_SCANCODE_KP_MINUS]     = 0x4a,
    [SDL_SCANCODE_KP_4]         = 0x4b,
    [SDL_SCANCODE_KP_5]         = 0x4c,
    [SDL_SCANCODE_KP_6]         = 0x4d,
    [SDL_SCANCODE_KP_PLUS]      = 0x4e,
    [SDL_SCANCODE_KP_1]         = 0x4f,
    [SDL_SCANCODE_KP_2]         = 0x50,
    [SDL_SCANCODE_KP_3]         = 0x51,
    [SDL_SCANCODE_KP_0]         = 0x52,
    [SDL_SCANCODE_KP_PERIOD]    = 0x53,
    [SDL_SCANCODE_F11]          = 0x57,
    [SDL_SCANCODE_F12]          = 0x58,
    [SDL_SCANCODE_NONUSBACKSLASH] = 0x56,
    [SDL_SCANCODE_KP_ENTER]     = PS2_EXTENDED | 0x1c,
    [SDL_SCANCODE_RCTRL]        = PS2_EXTENDED | 0x1d,
    [SDL_SCANCODE_KP_DIVIDE]    = PS2_EXTENDED | 0x35,
    [SDL_SCANCODE_RALT]         = PS2_EXTENDED | 0x38,
    [SDL_SCANCODE_HOME]         = PS2_EXTENDED | 0x47,
    [SDL_SCANCODE_UP]           = PS2_EXTENDED | 0x48,
    [SDL_SCANCODE_PAGEUP]       = PS2_EXTENDED | 0x49,
    [SDL_SCANCODE_LEFT]         = PS2_EXTENDED | 0x4b,
    [SDL_SCANCODE_RIGHT]        = PS2_EXTENDED | 0x4d,
    [SDL_SCANCODE_END]          = PS2_EXTENDED | 0x4f,
    [SDL_SCANCODE_DOWN]         = PS2_EXTENDED | 0x50,
    [SDL_SCANCODE_PAGEDOWN]     = PS2_EXTENDED | 0x51,
    [SDL_SCANCODE_INSERT]       = PS2_EXTENDED | 0x52,
    [SDL_SCANCODE_DELETE]       = PS2_EXTENDED | 0x53,
    [SDL_SCANCODE_LGUI]         = PS2_EXTENDED | 0x5b,
    [SDL_SCANCODE_RGUI]         = PS2_EXTENDED | 0x5c,
    [SDL_SCANCODE_APPLICATION]  = PS2_EXTENDED | 0x5d,
};

#define PS2_BREAK_PREFIX 0xf0u
#endif /* BEBOX_HAVE_SDL3 */

typedef int (*plat_key_sink)(void *user, uint8_t scancode);

static plat_key_sink g_key_sink;
static void         *g_key_sink_user;
static int           g_mouse_x, g_mouse_y, g_mouse_buttons;
static int (*g_mouse_sink)(void *, int, int, unsigned);
static void *g_mouse_sink_user;
static void (*g_host_action)(void *, host_ui_action);
static void *g_host_action_user;
#if defined(BEBOX_HAVE_SDL3)
static int g_host_press;
static host_ui_action g_host_press_action;
static Uint8 g_menu_key_down[SDL_SCANCODE_COUNT];
#endif
static int (*g_host_key)(void *, plat_host_key);
static void *g_host_key_user;
static unsigned g_consumed_host_keys;
static int g_release_key_down;
#if defined(BEBOX_HAVE_SDL3)
static int g_mouse_grabbed, g_mouse_capture_unavailable;
#endif

void plat_input_set_host_key(void *user, int (*handler)(void *, plat_host_key))
{
    g_host_key = handler;
    g_host_key_user = user;
    g_consumed_host_keys = 0;
}

void plat_input_set_host_action(void *user, void (*handler)(void *, host_ui_action))
{
    g_host_action = handler;
    g_host_action_user = user;
#if defined(BEBOX_HAVE_SDL3)
    g_host_press = 0;
    g_host_press_action = HOST_UI_NONE;
    g_video.menu_open = 0;
#endif
}

void plat_input_set_sink(void *user, int (*sink)(void *, uint8_t))
{
    g_key_sink_user = user;
    g_key_sink      = sink;
}

void plat_input_set_mouse_sink(void *user, int (*sink)(void *, int, int, unsigned))
{
    g_mouse_sink_user = user;
    g_mouse_sink = sink;
}

#if defined(BEBOX_HAVE_SDL3)
static void video_pointer_size(int *width, int *height)
{
    *width = g_video.width;
    *height = g_video.height;
    if (g_video.win && g_video.ren && fixed_chrome(g_video.ui_top, g_video.ui_rows)) {
        const struct video_layout layout = video_layout_for_window();
        *width = layout.width;
        *height = layout.height;
    }
}

static void video_host_pointer(float x, float y, int *logical_x, int *logical_y)
{
    if (g_video.win && g_video.ren && fixed_chrome(g_video.ui_top, g_video.ui_rows)) {
        const struct video_layout layout = video_layout_for_window();
        if (layout.window_w && layout.window_h) {
            x *= (float)layout.width / layout.window_w;
            y *= (float)layout.height / layout.window_h;
        }
    }
    *logical_x = (int)floorf(x);
    *logical_y = (int)floorf(y);
}

static int host_chrome_y(int x, int y, int width, int height)
{
    if (!g_video.open || x < 0 || x >= width || y < 0 || y >= height)
        return -1;
    if (y < g_video.ui_top) return y;
    return y >= height - (g_video.ui_rows - g_video.ui_top) ? y - (height - g_video.ui_rows) : -1;
}

static int video_guest_contains(float x, float y, int width, int height)
{
    if (!fixed_chrome(g_video.ui_top, g_video.ui_rows))
        return x >= 0 && x < width && y >= 0 && y < height;
    if (!g_video.win || !g_video.ren) return 0;

    const struct video_layout layout = video_layout_for_window();
    return video_viewport_contains(layout.guest, layout.window_w, layout.window_h,
                                   layout.output_w, layout.output_h, x, y);
}

static void forward_mouse(int dx, int dy)
{
    if (!g_mouse_sink) return;
    /* SDL uses down-positive Y and left/middle/right button order. */
    const unsigned buttons = (g_mouse_buttons & 1) |
                             ((g_mouse_buttons & 2) << 1) |
                             ((g_mouse_buttons & 4) >> 1);
    do {
        const int x = dx < -127 ? -127 : dx > 127 ? 127 : dx;
        const int y = dy < -127 ? -127 : dy > 127 ? 127 : dy;
        if (!g_mouse_sink(g_mouse_sink_user, x, -y, buttons)) break;
        dx -= x;
        dy -= y;
    } while (dx || dy);
}

static float mouse_x_remainder, mouse_y_remainder;

static void forward_relative_mouse(float dx, float dy)
{
    mouse_x_remainder += dx;
    mouse_y_remainder += dy;
    const int x = (int)mouse_x_remainder, y = (int)mouse_y_remainder;
    mouse_x_remainder -= x;
    mouse_y_remainder -= y;
    if (x || y) forward_mouse(x, y);
}

static void release_mouse_capture(void)
{
    mouse_x_remainder = mouse_y_remainder = 0;
    if (!g_mouse_grabbed) return;
    g_mouse_grabbed = 0;
    SDL_SetWindowRelativeMouseMode(g_video.win, false);
    if (g_mouse_buttons) {
        g_mouse_buttons = 0;
        forward_mouse(0, 0);
    }
}
#endif

#if defined(BEBOX_HAVE_SDL3)
static void video_hover(host_ui_status *status, int width, int height)
{
    status->mouse_captured = g_mouse_grabbed;
    if (!g_mouse_grabbed && SDL_GetMouseFocus() == g_video.win) {
        const int y = host_chrome_y(g_mouse_x, g_mouse_y, width, height);
        const host_ui_action action = host_ui_hit((unsigned)width, g_mouse_x, y);
        status->hover = host_ui_action_enabled(action, status) ? action : HOST_UI_NONE;
    }
}

static int action_enabled(host_ui_action action)
{
    return (g_video.enabled_actions & (1u << action)) != 0;
}

static void menu_step(int direction)
{
    const host_ui_menu menu = g_video.menu;
    const int count = (int)host_ui_menu_count(menu);
    int row = direction > 0 ? -1 : count;
    for (int i = 0; i < count; ++i)
        if (host_ui_menu_action(menu, (unsigned)i) == g_video.menu_selected) row = i;
    for (int i = 0; i < count; ++i) {
        row = (row + direction + count) % count;
        const host_ui_action action = host_ui_menu_action(menu, (unsigned)row);
        if (action_enabled(action)) {
            g_video.menu_selected = action;
            return;
        }
    }
}

static void menu_back(void)
{
    static const host_ui_action parent[] = {
        [HOST_MENU_ROOT] = HOST_UI_NONE, [HOST_MENU_MACHINE] = HOST_UI_MACHINE_MENU,
        [HOST_MENU_DISPLAY] = HOST_UI_DISPLAY_MENU, [HOST_MENU_TOOLS] = HOST_UI_TOOLS_MENU,
    };
    g_video.menu_selected = parent[g_video.menu];
    g_video.menu = HOST_MENU_ROOT;
    g_host_press_action = HOST_UI_NONE;
    video_repaint();
}

static int menu_group(host_ui_action action)
{
    switch (action) {
    case HOST_UI_MACHINE_MENU: return HOST_MENU_MACHINE;
    case HOST_UI_DISPLAY_MENU: return HOST_MENU_DISPLAY;
    case HOST_UI_TOOLS_MENU: return HOST_MENU_TOOLS;
    default: return HOST_MENU_ROOT;
    }
}

static void dispatch_host_action(host_ui_action action)
{
    if (!action_enabled(action)) return;
    if (action == HOST_UI_MENU_BACK) {
        menu_back();
        return;
    }
    const int group = menu_group(action);
    if (group != HOST_MENU_ROOT) {
        g_video.menu = (host_ui_menu)group;
        g_video.menu_selected = HOST_UI_MENU_BACK;
        g_host_press_action = HOST_UI_NONE;
        menu_step(1);
        video_repaint();
        return;
    }
    g_video.menu_open = action == HOST_UI_MENU && !g_video.menu_open;
    if (action == HOST_UI_MENU) {
        g_video.menu = HOST_MENU_ROOT;
        g_video.menu_selected = HOST_UI_NONE;
        video_repaint();
    } else if (action >= HOST_UI_SCALE_FIT && action <= HOST_UI_SCALE_ORIGINAL) {
        video_preferences preferences = g_display_preferences;
        preferences.sizing = (video_sizing)(action - HOST_UI_SCALE_FIT);
        if (!g_managed_instance || bebox_instance_save_display(".", preferences) == 0)
            g_display_preferences = preferences;
        else
            fprintf(stderr, "plat: cannot save display preferences (%s)\n", strerror(errno));
        video_repaint();
    } else if (g_host_action) {
        g_host_action(g_host_action_user, action);
        video_repaint();
    }
}

#if defined(__APPLE__)
int plat_validate_menu_macos(int action, int *checked, const char **title)
{
    if (checked) *checked = 0;
    if (title) *title = NULL;
    SDL_Window *focus = SDL_GetKeyboardFocus();
    const bool owns_focus = plat_menu_owns_key_window_macos(focus);
    const bool manager = owns_focus && focus == app_menu_manager && !active_dialog;
    const bool guest = owns_focus && focus == g_video.win && !active_dialog;
    const bool selected = manager && *app_menu_manager_path;
    const bool running = app_menu_manager_running != 0;
    const bool editable = selected && !running;
    const host_ui_status *status = &g_video.status;

    if (action >= UI_MENU_MANAGER_ACTION) {
        switch (action - UI_MENU_MANAGER_ACTION) {
        case HOST_MANAGER_NEW:
        case HOST_MANAGER_IMPORT: return manager && !running;
        case HOST_MANAGER_SEARCH: return manager;
        case HOST_MANAGER_START:
            if (title) *title = selected && app_menu_manager_suspended ? "Resume Instance" : "Start Instance";
            return editable;
        case HOST_MANAGER_SETTINGS:
            return editable || (guest && action_enabled(HOST_UI_HARDWARE));
        default: return 0;
        }
    }
    if (action >= UI_MENU_GUEST_ACTION && action < UI_MENU_GUEST_ACTION + HOST_UI_ACTION_COUNT) {
        const host_ui_action command = (host_ui_action)(action - UI_MENU_GUEST_ACTION);
        switch (command) {
        case HOST_UI_PAUSE:
            if (title) *title = guest && status->paused ? "Resume" : "Pause";
            break;
        case HOST_UI_POWER:
            if (title) *title = guest && status->powered_off ? "Power On" : "Power Off…";
            break;
        case HOST_UI_FULLSCREEN:
            if (title) *title = guest && plat_video_is_fullscreen() ? "Exit Full Screen" : "Enter Full Screen";
            break;
        case HOST_UI_GUEST_SHUTDOWN:
            if (title) *title = guest && status->guest_shutdown_tracking ?
                "Stop Tracking Shutdown…" : "Shut Down BeOS…";
            break;
        case HOST_UI_GUEST_CLIPBOARD:
            if (checked) *checked = guest && status->guest_clipboard_sync;
            break;
        case HOST_UI_SCALE_FIT:
        case HOST_UI_SCALE_INTEGER:
        case HOST_UI_SCALE_ORIGINAL:
            if (checked) *checked = guest &&
                g_display_preferences.sizing == (video_sizing)(command - HOST_UI_SCALE_FIT);
            break;
        case HOST_UI_CD:
            if (guest && !status->scsi_cd_present) return 0;
            break;
        case HOST_UI_SCREENSHOT:
            if (guest && !status->display) return 0;
            break;
        default: break;
        }
        return guest && g_video.has_status && action_enabled(command);
    }

    switch (action) {
    case UI_MENU_ABOUT:
    case UI_MENU_PREFERENCES: return manager || guest;
    case UI_MENU_CLOSE:
        return active_dialog ? owns_focus && focus == active_dialog->window : manager || guest;
    case UI_MENU_MANAGER: return guest || (app_menu_manager && !active_dialog);
    case UI_MENU_RELEASE_MOUSE: return guest && g_mouse_grabbed;
    case UI_MENU_INSTANCE_FOLDER: return selected || (guest && g_managed_instance);
    case UI_MENU_RUN_LOG: {
        if (!selected && !(guest && g_managed_instance)) return 0;
        char path[PATH_MAX];
        struct stat info;
        return file_picker_join(path, sizeof path, manager ? app_menu_manager_path : ".", "run.log") &&
               stat(path, &info) == 0 && S_ISREG(info.st_mode);
    }
    case UI_MENU_CUT:
    case UI_MENU_COPY:
    case UI_MENU_PASTE:
    case UI_MENU_SELECT_ALL: {
        struct ui_dialog *dialog = owns_focus ? ui_cached_dialog(focus) : NULL;
        if (!dialog || (active_dialog && active_dialog != dialog) || !dialog->text_field ||
            (!dialog->text_started && !dialog->text_read_only) ||
            !dialog->text_area.w || dialog->text_area.composing || dialog->ime.text)
            return 0;
        if (dialog->text_read_only && (action == UI_MENU_PASTE || action == UI_MENU_CUT)) return 0;
        if (action == UI_MENU_PASTE) return SDL_HasClipboardText();
        if (action == UI_MENU_SELECT_ALL) return dialog->text_area.has_text;
        return dialog->text_area.has_selection;
    }
    default: return 0;
    }
}

static int ui_run_guest_menu_action(int action)
{
    release_mouse_capture();
    g_video.menu_open = 0;
    if (action >= UI_MENU_GUEST_ACTION && action < UI_MENU_GUEST_ACTION + HOST_UI_ACTION_COUNT) {
        dispatch_host_action((host_ui_action)(action - UI_MENU_GUEST_ACTION));
    } else if (action == UI_MENU_MANAGER_ACTION + HOST_MANAGER_SETTINGS) {
        dispatch_host_action(HOST_UI_HARDWARE);
    } else if (action == UI_MENU_PREFERENCES) {
        return ui_run_preferences(g_video.win, NULL, 0);
    } else if (action == UI_MENU_ABOUT) {
        if (g_host_action) g_host_action(g_host_action_user, HOST_UI_ABOUT);
        else return plat_video_about(NULL);
    } else if (action == UI_MENU_MANAGER) {
        if (!plat_show_instance_manager_macos(app_menu_manager_parent))
            return plat_video_offer("Instance Manager", "Could not open the instance manager.", "OK", NULL, NULL);
    } else if (action == UI_MENU_INSTANCE_FOLDER || action == UI_MENU_RUN_LOG) {
        char directory[PATH_MAX], path[PATH_MAX];
        const int log = action == UI_MENU_RUN_LOG;
        if (!getcwd(directory, sizeof directory) ||
            (log && !file_picker_join(path, sizeof path, directory, "run.log")) ||
            manager_open_path(log ? path : directory) != 0)
            return plat_video_offer("Blink603", log ? "Could not open the run log." :
                                    "Could not open the instance folder.", "OK", NULL, NULL);
    }
    video_repaint();
    return 0;
}
#endif

static int handle_menu_key(SDL_Scancode key, int down, int repeat)
{
    if (!down && g_menu_key_down[key]) {
        g_menu_key_down[key] = 0;
        return 1;
    }
    if (!g_video.menu_open) {
        if (down && !repeat && !g_mouse_grabbed && key == SDL_SCANCODE_F4 &&
            g_video.win && SDL_GetKeyboardFocus() == g_video.win && action_enabled(HOST_UI_MENU)) {
            g_menu_key_down[key] = 1;
            dispatch_host_action(HOST_UI_MENU);
            menu_step(1);
            video_repaint();
            return 1;
        }
        return down && g_menu_key_down[key];
    }
    /* Guest-owned keys keep their original owner until release. */
    if (!down) return 0;
    if (repeat && !g_menu_key_down[key]) return 1;
    g_menu_key_down[key] = 1;
    switch (key) {
    case SDL_SCANCODE_ESCAPE:
        if (repeat) break;
        if (g_video.menu != HOST_MENU_ROOT) {
            menu_back();
            break;
        }
        /* Fall through to dismiss the root menu. */
    case SDL_SCANCODE_F4:
        if (!repeat) {
            g_video.menu_open = 0;
            g_host_press_action = HOST_UI_NONE;
            video_repaint();
        }
        break;
    case SDL_SCANCODE_LEFT:
        if (!repeat && g_video.menu != HOST_MENU_ROOT) menu_back();
        break;
    case SDL_SCANCODE_RIGHT:
        if (!repeat && menu_group(g_video.menu_selected) != HOST_MENU_ROOT)
            dispatch_host_action(g_video.menu_selected);
        break;
    case SDL_SCANCODE_UP: menu_step(-1); video_repaint(); break;
    case SDL_SCANCODE_DOWN: menu_step(1); video_repaint(); break;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
        if (!repeat && g_video.menu_selected != HOST_UI_NONE) dispatch_host_action(g_video.menu_selected);
        break;
    default: break;
    }
    return 1;
}
#endif

void plat_input_script_advance(double seconds)
{
    if (!g_key_sink) return;
    for (;;) {
        plat_key_event *next = NULL;
        double due = 0;
        for (size_t i = 0; i < g_key_count; i++) {
            plat_key_event *event = &g_keys[i];
            if (event->state == 3) continue;
            const double time = event->at + (event->state ? event->hold : 0);
            if (time <= seconds && (!next || time < due)) {
                next = event;
                due = time;
            }
        }
        if (!next) return;
        const uint8_t byte = next->state == 1 ? 0xf0 : (uint8_t)(next->code & 0x7f);
        if (!g_key_sink(g_key_sink_user, byte)) return;
        next->state++;
    }
}

int plat_input_poll(void)
{
    int forwarded = 0;

#if defined(BEBOX_HAVE_SDL3)
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
#if defined(__APPLE__)
        const int action = ui_app_menu_action(&ev);
        if (action) {
            if (action > 0 && ui_run_guest_menu_action(action) == -2) {
                g_video.open = 0;
                return -1;
            }
            continue;
        }
#endif
        switch (ev.type) {
        case SDL_EVENT_QUIT:
            release_mouse_capture();
            if (g_host_key && g_host_key(g_host_key_user, PLAT_HOST_CLOSE)) break;
            g_video.open = 0;
            return -1;

        case SDL_EVENT_RENDER_DEVICE_RESET:
            video_reset_textures();
            break;

        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WINDOW_SHOWN:
        case SDL_EVENT_WINDOW_EXPOSED:
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_RESTORED:
        case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if (!g_video.win || ev.window.windowID != SDL_GetWindowID(g_video.win)) break;
            if (ev.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                g_host_press = 0;
                g_video.menu_open = 0;
                release_mouse_capture();
            }
            if (ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                release_mouse_capture();
                if (g_host_key && g_host_key(g_host_key_user, PLAT_HOST_CLOSE)) break;
                g_video.open = 0;
                return -1;
            }
            if (ui_window_needs_repaint(ev.type)) video_repaint();
            break;

        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: {
            SDL_Scancode sc = ev.key.scancode;
            if ((unsigned)sc >= SDL_SCANCODE_COUNT) break;
            const int is_down = ev.type == SDL_EVENT_KEY_DOWN;
            if (handle_menu_key(sc, is_down, ev.key.repeat)) break;
            if (sc == SDL_SCANCODE_F12) {
#if defined(__APPLE__)
                const unsigned release_mod = SDL_KMOD_CTRL;
#else
                const unsigned release_mod = SDL_KMOD_RCTRL;
#endif
                if (is_down && !ev.key.repeat && (ev.key.mod & release_mod)) {
                    g_release_key_down = 1;
                    release_mouse_capture();
                    break;
                }
                if (!is_down && g_release_key_down) {
                    g_release_key_down = 0;
                    break;
                }
            }
            if (sc == SDL_SCANCODE_RETURN) {
                const unsigned bit = 1u << PLAT_HOST_FULLSCREEN;
                if (!is_down && (g_consumed_host_keys & bit)) {
                    g_consumed_host_keys &= ~bit;
                    break;
                }
                if (is_down && !ev.key.repeat && (ev.key.mod & SDL_KMOD_ALT) &&
                    g_host_key && g_host_key(g_host_key_user, PLAT_HOST_FULLSCREEN)) {
                    g_consumed_host_keys |= bit;
                    break;
                }
            }
            if (sc == SDL_SCANCODE_F10 || sc == SDL_SCANCODE_F11) {
                const plat_host_key action = sc == SDL_SCANCODE_F10 ? PLAT_HOST_SPEED : PLAT_HOST_SHARE_SYNC;
                const unsigned bit = 1u << action;
                if (!is_down && (g_consumed_host_keys & bit)) {
                    g_consumed_host_keys &= ~bit;
                    break;
                }
                if (is_down && !ev.key.repeat && (ev.key.mod & SDL_KMOD_RCTRL) &&
                    g_host_key && g_host_key(g_host_key_user, action)) {
                    g_consumed_host_keys |= bit;
                    break;
                }
            }
            const uint16_t code = k_scancode_map[sc];
            if (!code || (is_down && ev.key.repeat)) break;
            if (g_key_sink) {
                video_note_input(ev.common.timestamp);
                if (code & PS2_EXTENDED) g_key_sink(g_key_sink_user, PS2_EXTENDED_PREFIX);
                if (!is_down) g_key_sink(g_key_sink_user, PS2_BREAK_PREFIX);
                g_key_sink(g_key_sink_user, (uint8_t)code);
            }
            forwarded++;
            break;
        }

        case SDL_EVENT_MOUSE_MOTION: {
            video_host_pointer(ev.motion.x, ev.motion.y, &g_mouse_x, &g_mouse_y);
            if (g_video.menu_open) {
                const host_ui_action hover = host_ui_menu_hit(g_video.menu, g_mouse_x, g_mouse_y);
                if (hover != g_video.menu_selected) {
                    g_video.menu_selected = hover;
                    video_repaint();
                }
                break;
            }
            int w, h;
            video_pointer_size(&w, &h);
            if (g_mouse_grabbed || (!g_host_press && (!g_video.win ||
                (g_mouse_capture_unavailable && video_guest_contains(ev.motion.x, ev.motion.y, w, h))) &&
                host_chrome_y(g_mouse_x, g_mouse_y, w, h) < 0)) {
                if (g_mouse_sink) video_note_input(ev.common.timestamp);
                forward_relative_mouse(ev.motion.xrel, ev.motion.yrel);
            }
            break;
        }

        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            uint32_t bit = 0;
            if (ev.button.button == SDL_BUTTON_LEFT)   bit = 0x1;
            else if (ev.button.button == SDL_BUTTON_MIDDLE) bit = 0x2;
            else if (ev.button.button == SDL_BUTTON_RIGHT)  bit = 0x4;
            const int down = ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            int x, y;
            video_host_pointer(ev.button.x, ev.button.y, &x, &y);
            int w, h;
            video_pointer_size(&w, &h);
            const int chrome_y = g_mouse_grabbed ? -1 : host_chrome_y(x, y, w, h);
            g_mouse_x = x;
            g_mouse_y = y;
            if (!bit) break;
            if (g_video.menu_open) {
                if (bit != 1) break;
                const host_ui_action action = host_ui_menu_hit(g_video.menu, x, y);
                if (down) {
                    g_host_press_action = action;
                    if (action == HOST_UI_NONE) {
                        g_video.menu_open = 0;
                        g_host_press = 1;  /* The dismissal click belongs to the host. */
                        video_repaint();
                    }
                } else if (action != HOST_UI_NONE && action == g_host_press_action) {
                    g_host_press_action = HOST_UI_NONE;
                    dispatch_host_action(action);
                } else {
                    g_host_press_action = HOST_UI_NONE;
                }
                break;
            }
            if (down && chrome_y >= 0) {
                if (bit == 1) {
                    g_host_press = 1;
                    g_host_press_action = host_ui_hit((unsigned)w, x, chrome_y);
                }
                break;
            }
            if (!down && bit == 1 && g_host_press) {
                g_host_press = 0;
                const host_ui_action pressed = g_host_press_action;
                g_host_press_action = HOST_UI_NONE;
                if (chrome_y >= 0 && pressed == host_ui_hit((unsigned)w, x, chrome_y))
                    dispatch_host_action(pressed);
                break;
            }
            if (down && !g_mouse_grabbed && g_video.win && !video_guest_contains(ev.button.x, ev.button.y, w, h))
                break;
            if (down && !g_mouse_grabbed && !g_mouse_capture_unavailable && g_video.win && g_mouse_sink) {
                if (SDL_SetWindowRelativeMouseMode(g_video.win, true)) {
                    g_mouse_grabbed = 1;
                    break;  /* The initial click only transfers mouse control. */
                }
                g_mouse_capture_unavailable = 1;
            }
            if (down) g_mouse_buttons |= (int)bit;
            else if (g_mouse_buttons & bit) g_mouse_buttons &= ~(int)bit;
            else break;
            if (g_mouse_sink) video_note_input(ev.common.timestamp);
            forward_mouse(0, 0);
            break;
        }

        default:
            break;
        }
    }
#endif
    return forwarded ? 1 : 0;
}

void plat_input_mouse(int *x, int *y, int *buttons)
{
    if (x)       *x       = g_mouse_x;
    if (y)       *y       = g_mouse_y;
    if (buttons) *buttons = g_mouse_buttons;
}

void plat_input_reset(void)
{
#if defined(BEBOX_HAVE_SDL3)
    release_mouse_capture();
#endif
    g_mouse_x = g_mouse_y = g_mouse_buttons = 0;
    g_release_key_down = 0;
#if defined(BEBOX_HAVE_SDL3)
    g_mouse_capture_unavailable = 0;
    memset(g_menu_key_down, 0, sizeof g_menu_key_down);
#endif
    g_key_sink = NULL;
    g_key_sink_user = NULL;
    plat_input_set_mouse_sink(NULL, NULL);
    plat_input_set_host_action(NULL, NULL);
    plat_input_set_host_key(NULL, NULL);
}

/* Threads */

struct plat_thread {
    pthread_t tid;
    int     (*fn)(void *);
    void     *arg;
};

static void *thread_trampoline(void *p)
{
    plat_thread *t = p;
    t->fn(t->arg);
    return NULL;
}

plat_thread *plat_thread_start(int (*fn)(void *), void *arg)
{
    if (!fn) return NULL;
    plat_thread *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->fn  = fn;
    t->arg = arg;
    if (pthread_create(&t->tid, NULL, thread_trampoline, t) != 0) {
        free(t);
        return NULL;
    }
    return t;
}

void plat_thread_join(plat_thread *t)
{
    if (!t) return;
    pthread_join(t->tid, NULL);
    free(t);
}

struct plat_mutex { pthread_mutex_t m; };

plat_mutex *plat_mutex_new(void)
{
    plat_mutex *m = calloc(1, sizeof(*m));
    if (!m) return NULL;
    pthread_mutex_init(&m->m, NULL);
    return m;
}

void plat_mutex_lock(plat_mutex *m)   { if (m) pthread_mutex_lock(&m->m); }
void plat_mutex_unlock(plat_mutex *m) { if (m) pthread_mutex_unlock(&m->m); }

void plat_mutex_free(plat_mutex *m)
{
    if (!m) return;
    pthread_mutex_destroy(&m->m);
    free(m);
}

struct plat_cond { pthread_cond_t c; };

plat_cond *plat_cond_new(void)
{
    plat_cond *c = calloc(1, sizeof(*c));
    if (!c) return NULL;
    pthread_cond_init(&c->c, NULL);
    return c;
}

void plat_cond_signal(plat_cond *c)    { if (c) pthread_cond_signal(&c->c); }
void plat_cond_broadcast(plat_cond *c) { if (c) pthread_cond_broadcast(&c->c); }

void plat_cond_free(plat_cond *c)
{
    if (!c) return;
    pthread_cond_destroy(&c->c);
    free(c);
}

/* Time */

uint64_t plat_ticks_ns(void)
{
#if defined(__APPLE__)
    static mach_timebase_info_data_t tb;
    if (tb.denom == 0) mach_timebase_info(&tb);
    uint64_t t = mach_absolute_time();
    return t * tb.numer / tb.denom;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

uint32_t plat_ticks_ms(void)
{
    return (uint32_t)(plat_ticks_ns() / 1000000ull);
}

void plat_sleep_ms(unsigned ms)
{
    struct timespec ts = { ms / 1000u, (long)(ms % 1000u) * 1000000L };
    nanosleep(&ts, NULL);
}

void plat_delay(unsigned ms)
{
    plat_sleep_ms(ms);
}

/* Networking */

struct plat_net {
    int fd;
    int is_tap;
    plat_net_nat *nat;
};

#define PLAT_NET_MTU 1600

static plat_net *plat_net_open_tap(const char *name)
{
#if defined(__linux__)
    struct ifreq request = {0};
    /* TUNSETIFF interprets percent sequences as name templates. */
    if (strlen(name) >= sizeof request.ifr_name || strchr(name, '%')) {
        fprintf(stderr, "plat: net: invalid literal TAP name '%s'\n", name);
        return NULL;
    }
    strcpy(request.ifr_name, name);
    request.ifr_flags = IFF_TAP | IFF_NO_PI;

    const int fd = open("/dev/net/tun", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "plat: net: cannot open /dev/net/tun for TAP '%s': %s\n",
                name, strerror(errno));
        return NULL;
    }
    if (ioctl(fd, TUNSETIFF, &request) < 0) {
        fprintf(stderr, "plat: net: cannot open TAP '%s' (TUNSETIFF): %s\n", name, strerror(errno));
        close(fd);
        return NULL;
    }
    plat_net *n = malloc(sizeof(*n));
    if (!n) {
        fprintf(stderr, "plat: net: cannot allocate TAP '%s': %s\n", name, strerror(errno));
        close(fd);
        return NULL;
    }
    *n = (plat_net){.fd = fd, .is_tap = 1};
    fprintf(stderr, "plat: net: TAP '%s'\n", name);
    return n;
#else
    fprintf(stderr, "plat: net: TAP '%s' is unsupported on this platform; use a UDP endpoint\n", name);
    return NULL;
#endif
}

plat_net *plat_net_open_default(void)
{
#if defined(__linux__)
    if (if_nametoindex("bebox")) return plat_net_open_tap("bebox");
#endif
    return plat_net_open("50777");
}

plat_net *plat_net_open_nat(const char *forwards)
{
    plat_net *n = malloc(sizeof *n);
    if (!n) return NULL;
    *n = (plat_net){.fd = -1, .nat = plat_net_nat_open(forwards)};
    if (n->nat) return n;
    free(n);
    return NULL;
}

plat_net *plat_net_open(const char *name)
{
    if (!name || !*name) return NULL;
    /* UDP binds the requested local port and connects to the same port on the peer. */
    const char *colon = strchr(name, ':');
    if (!colon && name[strspn(name, "0123456789")] != '\0')
        return plat_net_open_tap(name);

    char host[INET_ADDRSTRLEN] = "127.0.0.1";
    if (colon) {
        const size_t host_len = (size_t)(colon - name);
        if (host_len >= sizeof host) {
            fprintf(stderr, "plat: net: bad IPv4 endpoint '%s'\n", name);
            return NULL;
        }
        memcpy(host, name, host_len);
        host[host_len] = '\0';
    }

    const char *port_text = colon ? colon + 1 : name;
    if (!*port_text || port_text[strspn(port_text, "0123456789")] != '\0') {
        fprintf(stderr, "plat: net: bad port in '%s'\n", name);
        return NULL;
    }
    const unsigned long port_number = strtoul(port_text, NULL, 10);
    if (port_number == 0 || port_number > UINT16_MAX) {
        fprintf(stderr, "plat: net: bad port in '%s'\n", name);
        return NULL;
    }
    const int port = (int)port_number;
    struct sockaddr_in peer = {0};
    peer.sin_family = AF_INET;
    peer.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &peer.sin_addr) != 1) {
        fprintf(stderr, "plat: net: bad address '%s'\n", host);
        return NULL;
    }

    plat_net *n = (plat_net *)calloc(1, sizeof(*n));
    if (!n) return NULL;

    n->fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (n->fd < 0) {
        fprintf(stderr, "plat: net: socket: %s\n", strerror(errno));
        free(n);
        return NULL;
    }

    /* Allow two emulator instances to share the port on one host. */
    int one = 1;
    setsockopt(n->fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);

    struct sockaddr_in local;
    memset(&local, 0, sizeof local);
    local.sin_family      = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    local.sin_port        = htons((uint16_t)port);

    if (bind(n->fd, (struct sockaddr *)&local, sizeof local) < 0) {
        fprintf(stderr, "plat: net: bind udp/%d: %s\n", port, strerror(errno));
        close(n->fd);
        free(n);
        return NULL;
    }

    if (connect(n->fd, (struct sockaddr *)&peer, sizeof peer) < 0) {
        fprintf(stderr, "plat: net: connect %s:%d: %s\n", host, port, strerror(errno));
        close(n->fd);
        free(n);
        return NULL;
    }

    fprintf(stderr, "plat: net: udp bridge on :%d, peer %s:%d\n", port, host, port);
    return n;
}

int plat_net_recv(plat_net *n, void *buf, size_t len)
{
    if (!n || !buf || len == 0) return -1;
    if (n->nat) return plat_net_nat_recv(n->nat, buf, len);
    if (n->is_tap) {
        const ssize_t got = read(n->fd, buf, len);
        if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return 0;
        return got < 0 ? -1 : (int)got;
    }

    /* Receive without blocking the guest when the socket has no frame. */
    const ssize_t got = recv(n->fd, buf, len, MSG_DONTWAIT);
    return got > 0 ? (int)got : 0;
}

int plat_net_send(plat_net *n, const void *buf, size_t len)
{
    if (!n || !buf || len == 0) return -1;
    if (len > PLAT_NET_MTU) return -1;
    if (n->nat) return plat_net_nat_send(n->nat, buf, len);

    const ssize_t sent = n->is_tap ? write(n->fd, buf, len) : send(n->fd, buf, len, 0);
    if (sent < 0) return -1;
    return (int)sent;
}

void plat_net_close(plat_net *n)
{
    if (!n) return;
    plat_net_nat_close(n->nat);
    if (n->fd >= 0) close(n->fd);
    free(n);
}

/* Paths */

int plat_user_dir(char *out, size_t len, const char *sub)
{
    if (!out || len == 0) return -1;
    const char *home = getenv("HOME");
    if (!home) return -1;

    if (sub && *sub)
        snprintf(out, len, "%s/Documents/%s", home, sub);
    else
        snprintf(out, len, "%s/Documents", home);
    return 0;
}

int plat_app_dir(char *out, size_t len)
{
#if defined(__APPLE__)
    char tmp[4096];
    int n = proc_pidpath(getpid(), tmp, (uint32_t)sizeof(tmp));
    if (n <= 0) return -1;
    char *slash = strrchr(tmp, '/');
    if (slash) *slash = '\0';
    snprintf(out, len, "%s", tmp);
    return 0;
#else
    char tmp[4096];
    ssize_t n = readlink("/proc/self/exe", tmp, sizeof(tmp) - 1);
    if (n <= 0) return -1;
    tmp[n] = '\0';
    char *slash = strrchr(tmp, '/');
    if (slash) *slash = '\0';
    snprintf(out, len, "%s", tmp);
    return 0;
#endif
}

struct plat_dir {
    DIR           *dp;
    char           base[1024];
};

plat_dir *plat_dir_open(const char *path)
{
    if (!path || !*path) return NULL;

    DIR *dp = opendir(path);
    if (!dp) return NULL;

    plat_dir *d = calloc(1, sizeof(*d));
    if (!d) { closedir(dp); return NULL; }

    d->dp = dp;
    /* Keep the full-path prefix for entries that require stat. */
    strncpy(d->base, path, sizeof(d->base) - 1);
    size_t n = strlen(d->base);
    if (n && d->base[n - 1] != '/') {
        if (n + 1 < sizeof(d->base)) {
            d->base[n] = '/';
            d->base[n + 1] = '\0';
        }
    }
    return d;
}

int plat_dir_next(plat_dir *d, char *name, size_t len, int *is_dir)
{
    if (!d || !d->dp || !name || len == 0) return 0;

    struct dirent *e;
    while ((e = readdir(d->dp)) != NULL) {
        size_t n = strlen(e->d_name);
        if (n >= len) n = len - 1;
        memcpy(name, e->d_name, n);
        name[n] = '\0';

        if (is_dir) {
            if (e->d_type == DT_DIR) {
                *is_dir = 1;
            } else if (e->d_type == DT_UNKNOWN) {
                char full[2048];
                struct stat st;
                snprintf(full, sizeof(full), "%s%s", d->base, e->d_name);
                *is_dir = (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) ? 1 : 0;
            } else {
                *is_dir = 0;
            }
        }
        return 1;
    }
    return 0;
}

void plat_dir_close(plat_dir *d)
{
    if (!d) return;
    if (d->dp) closedir(d->dp);
    free(d);
}

/* Substitute mount points for the original GetLogicalDrives bitmask. */
int plat_list_drives(char *out, size_t len)
{
    if (!out || len < 2) return 0;

    size_t used = 0;

#define PUSH_DRIVE(s)                                                          \
    do {                                                                       \
        size_t n_ = strlen(s) + 1;                                             \
        if (used + n_ <= len) {                                                \
            memcpy(out + used, (s), n_);                                       \
            used += n_;                                                        \
        }                                                                      \
    } while (0)

    PUSH_DRIVE("/");

#if defined(__APPLE__)
    DIR *vp = opendir("/Volumes");
    if (vp) {
        struct dirent *e;
        while ((e = readdir(vp)) != NULL) {
            if (e->d_name[0] == '.') continue;
            char full[2048];
            struct stat st;
            snprintf(full, sizeof(full), "/Volumes/%s", e->d_name);
            if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
                if (used + strlen(full) + 1 > len) break;
                PUSH_DRIVE(full);
            }
        }
        closedir(vp);
    }
#endif

#undef PUSH_DRIVE

    /* Add a second NUL after the last path when there is room. */
    if (used < len) out[used] = '\0';
    return (int)(used + 1);
}

/* A shared file offset keeps buffered stdout from overwriting stderr. */
int plat_log_redirect(const char *path)
{
    if (fflush(stdout) == EOF || fflush(stderr) == EOF) return -1;
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return -1;
    const int failed = dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0;
    if (fd != STDOUT_FILENO && fd != STDERR_FILENO) close(fd);
    return failed ? -1 : 0;
}

void plat_log_flush(void)
{
    fflush(stderr);
}
