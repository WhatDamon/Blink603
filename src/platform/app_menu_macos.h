#ifndef BLINK603_APP_MENU_MACOS_H
#define BLINK603_APP_MENU_MACOS_H

enum {
    UI_MENU_ABOUT = 1, UI_MENU_PREFERENCES, UI_MENU_CLOSE, UI_MENU_MANAGER,
    UI_MENU_RELEASE_MOUSE, UI_MENU_INSTANCE_FOLDER, UI_MENU_RUN_LOG,
    UI_MENU_CUT, UI_MENU_COPY, UI_MENU_PASTE, UI_MENU_SELECT_ALL,
    UI_MENU_GUEST_ACTION = 100, UI_MENU_MANAGER_ACTION = 200
};

void plat_install_app_menu_macos(void);
struct SDL_Window;
int plat_menu_owns_key_window_macos(struct SDL_Window *window);
void plat_request_menu_macos(int action);
int plat_validate_menu_macos(int action, int *checked, const char **title);
void plat_set_manager_parent(int pid);
int plat_show_instance_manager_macos(int parent_pid);

#endif
