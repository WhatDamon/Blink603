#ifndef BEBOX_HOST_UI_H
#define BEBOX_HOST_UI_H

#include <stddef.h>
#include <stdint.h>
#include "config/machine_setup.h"
#include "config/display_preferences.h"
#include "config/instances.h"
#include "plat.h"

enum { HOST_UI_TOP = 30, HOST_UI_BOTTOM = 24, HOST_UI_ROWS = HOST_UI_TOP + HOST_UI_BOTTOM, HOST_UI_MIN_WIDTH = 480 };
enum { HOST_UI_IDLE_RGB = 0x10151d };
enum {
    HOST_UI_MENU_X = 166, HOST_UI_MENU_Y = HOST_UI_TOP, HOST_UI_MENU_WIDTH = 196,
    HOST_UI_MENU_ROW = 22, HOST_UI_MENU_PAD = 3, HOST_UI_MENU_MAX_ROWS = 6,
    HOST_UI_MENU_HEIGHT = 2 * HOST_UI_MENU_PAD + HOST_UI_MENU_ROW * HOST_UI_MENU_MAX_ROWS
};

typedef enum {
    HOST_UI_NONE,
    HOST_UI_PAUSE,
    HOST_UI_MUTE,
    HOST_UI_SUSPEND,
    HOST_UI_SETTINGS,
    HOST_UI_CD,
    HOST_UI_RESET,
    HOST_UI_CTRL_ALT_DELETE,
    HOST_UI_POWER,
    HOST_UI_SPEED,
    HOST_UI_SCREENSHOT,
    HOST_UI_FULLSCREEN,
    HOST_UI_MENU,
    HOST_UI_HARDWARE,
    HOST_UI_FLOPPY,
    HOST_UI_ABOUT,
    HOST_UI_INSTALL_GUEST_TOOLS,
    HOST_UI_SCALE_FIT, HOST_UI_SCALE_INTEGER, HOST_UI_SCALE_ORIGINAL,
    HOST_UI_COPY_SCREENSHOT,
    HOST_UI_GUEST_CLIPBOARD, HOST_UI_SEND_GUEST_TEXT,
    HOST_UI_MACHINE_MENU, HOST_UI_DISPLAY_MENU, HOST_UI_TOOLS_MENU, HOST_UI_MENU_BACK,
    HOST_UI_GUEST_SHUTDOWN, HOST_UI_GUEST_DAEMON_STATUS,
    HOST_UI_ACTION_COUNT
} host_ui_action;

enum {
    HOST_ACTIVITY_FLOPPY, HOST_ACTIVITY_IDE, HOST_ACTIVITY_SCSI, HOST_ACTIVITY_CD, HOST_ACTIVITY_NET,
    HOST_ACTIVITY_AUDIO, HOST_ACTIVITY_COUNT
};
typedef enum {
    HOST_ACTIVITY_ABSENT, HOST_ACTIVITY_IDLE, HOST_ACTIVITY_READ, HOST_ACTIVITY_WRITE
} host_ui_activity;

typedef struct {
    const char *display;
    int hobbit;
    unsigned width, height, bpp;
    int paused, muted, audio_enabled;
    int settings_enabled;
    int cd_enabled, scsi_cd_present;
    int powered_off;
    int guest_shutdown_available, guest_shutdown_tracking;
    int guest_clipboard_available, guest_clipboard_online, guest_clipboard_sync, guest_clipboard_busy;
    int fast, mouse_captured, fullscreen;
    host_ui_action hover;
    const char *notice;
    const char *scale_label;
    video_sizing sizing;
    uint8_t panel_leds;
    host_ui_activity activity[HOST_ACTIVITY_COUNT];
} host_ui_status;

void plat_video_present_ui(const host_ui_status *status);

typedef struct {
    unsigned x, y, w, h, caret;
    int has_text, has_selection, composing;
} host_text_area;
typedef struct { const char *text; size_t caret, selection; } host_ime_view;

/* Pixel storage and stride are physical. The layout is in logical pixels. */
typedef struct {
    uint32_t *pixels;
    unsigned stride, scale;
    host_text_area *text_area;
    const host_ime_view *ime;
} host_ui_canvas;

void host_ui_draw_chrome(host_ui_canvas top, host_ui_canvas bottom, unsigned width,
                         const host_ui_status *status);
void host_ui_draw_idle_view(host_ui_canvas canvas, unsigned width, unsigned height,
                            int powered_off);
/* Draw the chrome around the guest, leaving guest pixels untouched. */
void host_ui_draw(host_ui_canvas canvas, unsigned width, unsigned guest_height,
                  const host_ui_status *status);
host_ui_action host_ui_hit(unsigned width, int x, int y);
int host_ui_action_enabled(host_ui_action action, const host_ui_status *status);
typedef enum { HOST_MENU_ROOT, HOST_MENU_MACHINE, HOST_MENU_DISPLAY, HOST_MENU_TOOLS } host_ui_menu;
unsigned host_ui_menu_count(host_ui_menu menu);
host_ui_action host_ui_menu_action(host_ui_menu menu, unsigned row);
host_ui_action host_ui_menu_hit(host_ui_menu menu, int x, int y);
void host_ui_draw_menu(host_ui_canvas canvas, host_ui_menu menu, const host_ui_status *status,
                       host_ui_action selected);
void plat_input_set_host_action(void *user, void (*handler)(void *, host_ui_action));

enum { HOST_SETUP_WIDTH = 640, HOST_RECOVERY_HEIGHT = 164 };
enum {
    HOST_SETUP_IMAGE, HOST_SETUP_BROWSE, HOST_SETUP_INSTALL, HOST_SETUP_IMPORT, HOST_SETUP_NAME,
    HOST_SETUP_POWERPC, HOST_SETUP_HOBBIT, HOST_SETUP_DISK,
    HOST_SETUP_MEMORY, HOST_SETUP_PROCESSOR, HOST_SETUP_ADVANCED, HOST_SETUP_GRAPHICS, HOST_SETUP_VOODOO, HOST_SETUP_SOUND, HOST_SETUP_FIRMWARE,
    HOST_SETUP_CANCEL, HOST_SETUP_START, HOST_SETUP_START_NOW, HOST_SETUP_ROWS
};
enum { HOST_RECOVERY_IMAGE, HOST_RECOVERY_BROWSE, HOST_RECOVERY_CANCEL, HOST_RECOVERY_RETRY, HOST_RECOVERY_ROWS };
typedef struct {
    size_t caret, anchor;  /* byte offsets into the committed value */
    size_t view_start;
    int keep_view;
} host_path_edit;
typedef struct { unsigned x, width; } host_text_span;

enum { HOST_GUEST_TEXT_WIDTH = 548, HOST_GUEST_TEXT_HEIGHT = 156 };
enum { HOST_GUEST_TEXT_FIELD, HOST_GUEST_TEXT_CANCEL, HOST_GUEST_TEXT_SEND, HOST_GUEST_TEXT_CONTROLS };
void host_guest_text_draw(host_ui_canvas canvas, const char *value, host_path_edit edit,
                          unsigned selected, const char *error);
int host_guest_text_hit(int x, int y);
host_text_span host_guest_text_span(void);


void host_path_range(host_path_edit edit, size_t length, size_t *from, size_t *to);
int host_path_replace(char *value, size_t capacity, host_path_edit *edit, const char *text, int replace);
host_ime_view host_ime_editing(const char *text, int start, int length);
size_t host_path_character(const char *value, size_t offset, int direction);
void host_path_move(const char *value, host_path_edit *edit, int direction, int to_edge, int extend);
int host_path_pointer(const char *value, host_path_edit *edit, host_text_span span,
                      int x, int extend, int scroll);
host_text_span host_manager_search_span(void);
host_text_span host_path_span(unsigned width);
host_text_span host_setup_name_span(void);
typedef struct {
    const char *name, *media_status;
    host_path_edit name_edit;
    uint64_t image_size;
    int ready, media_error, requires_firmware;
} host_setup_preview;

void host_setup_draw(host_ui_canvas canvas, const bebox_machine_setup *setup,
                     unsigned selected, host_path_edit edit, const host_setup_preview *preview,
                     const char *error, int advanced);
void host_setup_draw_progress(host_ui_canvas canvas, unsigned height, bebox_setup_phase phase,
                              unsigned percent, int cancelling, int cancel_focused);
int host_setup_progress_cancel_hit(int x, int y, unsigned height);

enum { HOST_WIZARD_HEIGHT = 464 };
typedef enum {
    HOST_WIZARD_MACHINE, HOST_WIZARD_MEDIA, HOST_WIZARD_BOOT, HOST_WIZARD_REVIEW,
    HOST_WIZARD_PAGES
} host_wizard_page;
enum {
    HOST_WIZARD_DIRECT = HOST_SETUP_ROWS, HOST_WIZARD_ROM, HOST_WIZARD_BACK,
    HOST_WIZARD_NEXT, HOST_WIZARD_EDIT_MACHINE, HOST_WIZARD_EDIT_MEDIA, HOST_WIZARD_EDIT_BOOT,
    HOST_WIZARD_FLOPPIES,
    HOST_WIZARD_CONTROLS
};
typedef struct {
    const bebox_machine_setup *setup;
    const char *name, *status, *error;
    host_path_edit path_edit, name_edit;
    host_wizard_page page;
    int focus, ready, status_error;
} host_wizard_view;
const char *host_wizard_page_title(host_wizard_page page);
void host_wizard_draw(host_ui_canvas canvas, const host_wizard_view *view);
int host_wizard_hit(const host_wizard_view *view, int x, int y, int *direction);
int host_wizard_enabled(const host_wizard_view *view, int id);
host_text_span host_wizard_name_span(void);

enum {
    HOST_MANAGER_WIDTH = 870, HOST_MANAGER_HEIGHT = 514,
    HOST_MANAGER_MIN_WIDTH = 760, HOST_MANAGER_MIN_HEIGHT = 448,
    HOST_MANAGER_LIST = 1, HOST_MANAGER_NEW, HOST_MANAGER_RENAME,
    HOST_MANAGER_START,
    HOST_MANAGER_SETTINGS, HOST_MANAGER_LIBRARY, HOST_MANAGER_FOLDER, HOST_MANAGER_SEARCH,
    HOST_MANAGER_LIBRARY_MENU, HOST_MANAGER_DELETE, HOST_MANAGER_ABOUT,
    HOST_MANAGER_PREFERENCES, HOST_MANAGER_APP_MENU, HOST_MANAGER_INSTANCE_MENU, HOST_MANAGER_ADD_CD,
    HOST_MANAGER_OPEN_LOG, HOST_MANAGER_BOOT_SETTINGS, HOST_MANAGER_IMPORT
};
typedef struct {
    const uint32_t *pixels;
    unsigned width, height, stride;
} host_manager_preview;
typedef struct {
    const bebox_instance *const *items;
    size_t total, count, offset, selected;
    const char *running, *running_name, *running_status, *message, *library, *instance_path, *query;
    const char *startup_issue;
    host_path_edit search_edit;
    int searching, menu, menu_focus, can_add_cd;
    const bebox_hardware_settings *hardware;
    const bebox_live_settings *runtime;
    host_manager_preview preview;
} host_manager_view;
unsigned host_manager_visible(unsigned height);
int host_manager_hit(unsigned width, unsigned height, int x, int y, unsigned *row, int has_startup_issue);
int host_manager_menu_hit(int menu, unsigned width, unsigned height, int x, int y);
int host_manager_menu_action(int menu, unsigned row);
int host_manager_menu_enabled(int action, int running, int has_instance, int can_add_cd);
void host_manager_draw(host_ui_canvas canvas, unsigned width, unsigned height,
                       const host_manager_view *view);
enum { HOST_PREFERENCES_WIDTH = 600, HOST_PREFERENCES_HEIGHT = 256 };
enum {
    HOST_PREFERENCES_BROWSE = 1, HOST_PREFERENCES_CLEAR, HOST_PREFERENCES_CANCEL, HOST_PREFERENCES_SAVE,
    HOST_PREFERENCES_LIBRARY, HOST_PREFERENCES_ROM_PATH, HOST_PREFERENCES_LIBRARY_PATH
};
int host_preferences_hit(int x, int y);
host_text_span host_preferences_path_span(int field);
void host_preferences_draw(host_ui_canvas canvas, const char *directory, const char *library,
                           int library_editable, int focused, host_path_edit edit, const char *error);
enum { HOST_ABOUT_WIDTH = 424, HOST_ABOUT_HEIGHT = 256, HOST_ABOUT_ICON_X = 24,
       HOST_ABOUT_ICON_Y = 24, HOST_ABOUT_ICON_SIZE = 64 };
void host_about_draw(host_ui_canvas canvas, const char *build, const char *host, const char *sdl);
int host_about_close_hit(int x, int y);
unsigned host_setup_height(const bebox_machine_setup *setup, const host_setup_preview *preview, int advanced);
/* direction is -1 or +1 on a hardware stepper, and 0 elsewhere. */
int host_setup_hit(int x, int y, int *direction, const bebox_machine_setup *setup,
                   const host_setup_preview *preview, int advanced);
int host_setup_row_enabled(unsigned row, const bebox_machine_setup *setup,
                           const host_setup_preview *preview, int advanced);
int host_recovery_hit(int x, int y);
void host_recovery_draw(host_ui_canvas canvas, const char *image,
                        unsigned selected, host_path_edit edit, const char *error);

enum { HOST_SETTINGS_WIDTH = 400 };
enum { HOST_LIVE_SETTINGS_HEIGHT = 150 };
enum {
    HOST_LIVE_SPEED, HOST_LIVE_SOUND, HOST_LIVE_VOLUME,
    HOST_LIVE_CANCEL, HOST_LIVE_APPLY, HOST_LIVE_ROWS
};
int host_settings_hit(int x, int y, int *value);
int host_settings_volume_at(int x);
void host_settings_draw(host_ui_canvas canvas, const bebox_live_settings *settings,
                        unsigned selected, int persist, const char *error);

enum { HOST_HARDWARE_WIDTH = 760 };
typedef enum {
    HOST_HARDWARE_GENERAL, HOST_HARDWARE_DISPLAY, HOST_HARDWARE_RUNTIME,
    HOST_HARDWARE_MACHINE, HOST_HARDWARE_BOOT, HOST_HARDWARE_DISKS,
    HOST_HARDWARE_MEDIA, HOST_HARDWARE_CONNECTIONS, HOST_HARDWARE_PAGES,
    HOST_HARDWARE_FORWARD_FORM = HOST_HARDWARE_PAGES, HOST_HARDWARE_SERIAL_FORM
} host_hardware_page;
typedef enum {
    HOST_SETTINGS_RUNNING, HOST_SETTINGS_STOPPED, HOST_SETTINGS_SUSPENDED, HOST_SETTINGS_SESSION,
    HOST_SETTINGS_APPEARANCE_ONLY
} host_settings_mode;
enum {
    HOST_MACHINE_RAM, HOST_MACHINE_CPU, HOST_MACHINE_DISPLAY, HOST_MACHINE_VOODOO, HOST_MACHINE_STOPONPANIC, HOST_MACHINE_ROWS
};
enum { HOST_CPU_603, HOST_CPU_603E, HOST_CPU_HOBBIT, HOST_CPU_COUNT };
enum { HOST_BOOT_METHOD, HOST_BOOT_ROM_SOURCE, HOST_BOOT_TARGET, HOST_BOOT_TRY, HOST_BOOT_DISCARD };
enum {
    HOST_NET_MODE, HOST_NET_ENDPOINT, HOST_NET_FORWARDS,
    HOST_CONNECTION_SERIAL_1, HOST_CONNECTION_SERIAL_2, HOST_CONNECTION_SERIAL_3,
    HOST_CONNECTION_SERIAL_4, HOST_CONNECTION_GAMEPORTS, HOST_CONNECTION_ROWS
};
enum { HOST_NET_OFF, HOST_NET_NAT, HOST_NET_BRIDGE };
typedef struct {
    unsigned index, count, type;
    char address[16], port[6], guest[6], path[1024];
} host_connection_form;
enum { HOST_GENERAL_NAME, HOST_GENERAL_ICON, HOST_GENERAL_ROWS };
enum { HOST_GENERAL_ICON_COLUMNS = 6 };
typedef struct {
    char name[BEBOX_INSTANCE_NAME_SIZE];
    bebox_instance_icon icon;
    int hobbit, cpu_603e;
} host_instance_appearance;
enum { HOST_DISPLAY_SIZING, HOST_DISPLAY_FILTER, HOST_DISPLAY_ROWS };
enum { HOST_RUNTIME_SCOPE = HOST_LIVE_VOLUME + 1 };
enum {
    HOST_MEDIA_FLOPPY, HOST_MEDIA_CDIDE, HOST_MEDIA_CDOFFSET, HOST_MEDIA_SHARE,
    HOST_MEDIA_SHAREFREE, HOST_MEDIA_SLOWIDE, HOST_MEDIA_ROWS
};
struct bebox_hardware_settings;
/* On each page, Apply and Cancel follow the editable rows in the focus order. */
unsigned host_hardware_rows(host_hardware_page page);
unsigned host_hardware_height(host_hardware_page page);
int host_hardware_page_available(host_hardware_page page, host_settings_mode mode, int has_appearance);
int host_hardware_tab_hit(int x, int y, host_settings_mode mode, int has_appearance);
int host_hardware_row_enabled(host_hardware_page page, unsigned row, int hobbit);
int host_hardware_row_visible(host_hardware_page page, unsigned row, host_settings_mode mode, int pending);
int host_hardware_control_hit(host_hardware_page page, host_settings_mode mode, int hobbit,
                              int pending, int x, int y, int *choice);
int host_hardware_field_has_browser(host_hardware_page page, unsigned row);
host_text_span host_hardware_path_span(host_hardware_page page, unsigned row);
void host_hardware_draw(host_ui_canvas canvas, const struct bebox_hardware_settings *settings,
                        const bebox_live_settings *runtime, host_settings_mode mode,
                        host_hardware_page page, unsigned selected, host_path_edit edit, const char *error,
                        int pending, int save_runtime, const host_connection_form *connection,
                        const host_instance_appearance *appearance, const video_preferences *display);

enum { HOST_CD_WIDTH = 480, HOST_CD_HEIGHT = 221, HOST_OFFER_WIDTH = 480, HOST_OFFER_HEIGHT = 164 };
enum {
    HOST_CD_DRIVE, HOST_CD_PATH, HOST_CD_BROWSE, HOST_CD_EJECT, HOST_CD_CANCEL, HOST_CD_MOUNT, HOST_CD_ROWS
};
int host_cd_hit(int x, int y, unsigned count, unsigned *drive);
void host_cd_draw(host_ui_canvas canvas, const plat_cd_slot *slots,
                  unsigned count, unsigned drive, unsigned selected, const char *path,
                  host_path_edit edit, const char *error, int floppy);
void host_offer_draw(host_ui_canvas canvas, const char *message,
                     const char *const *choices, unsigned count, unsigned selected, unsigned primary);
int host_offer_hit(int x, int y, unsigned count);

enum { HOST_FILE_WIDTH = 600, HOST_FILE_HEIGHT = 400, HOST_FILE_VISIBLE = 10 };
enum {
    HOST_FILE_PARENT, HOST_FILE_HOME, HOST_FILE_LIST, HOST_FILE_CANCEL, HOST_FILE_OPEN, HOST_FILE_FOCUS_COUNT,
    HOST_FILE_SCROLL_UP, HOST_FILE_SCROLL_DOWN
};
typedef struct {
    char *name;
    int directory;
} host_file_entry;
int host_file_hit(int x, int y, unsigned *row);
void host_file_draw(host_ui_canvas canvas, const char *directory,
                    const host_file_entry *entries, size_t count, size_t offset, size_t selected,
                    int focus, const char *error, int choose_folder);

#endif
