#ifndef BLINK603_NATIVE_FILE_PICKER_H
#define BLINK603_NATIVE_FILE_PICKER_H

#include <stddef.h>

typedef struct SDL_Window SDL_Window;

enum file_picker_kind {
    FILE_PICK_IMAGE, FILE_PICK_CD, FILE_PICK_DISK, FILE_PICK_LIBRARY, FILE_PICK_FIRMWARE,
    FILE_PICK_INSTALL_FLOPPIES
};

enum {
    NATIVE_PICK_UNAVAILABLE = -3,
    NATIVE_PICK_INTERRUPTED = -2,
    NATIVE_PICK_INVALID = -1,
    NATIVE_PICK_CANCELLED = 0,
    NATIVE_PICK_SELECTED = 1
};

static inline int file_picker_chooses_folder(enum file_picker_kind kind)
{
    return kind == FILE_PICK_LIBRARY || kind == FILE_PICK_FIRMWARE || kind == FILE_PICK_INSTALL_FLOPPIES;
}

struct native_file_request {
    SDL_Window *owner;
    enum file_picker_kind kind;
    const char *title;
    const char *directory;
    char *output;
    size_t capacity;
    /* Pump host events and return nonzero when the picker should close. */
    int (*wait)(void *context);
    void *context;
};

int plat_native_file_pick(const struct native_file_request *request);
int native_file_pick_copy(const struct native_file_request *request, const char *path);

#endif
