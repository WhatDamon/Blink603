#ifndef BEBOX_GUEST_TOOLS_H
#define BEBOX_GUEST_TOOLS_H

#include <limits.h>
#include <stddef.h>

#define BEBOX_GUEST_TOOLS_PIN_DIR "guest-tools"
#define BEBOX_GUEST_TOOLS_PIN_PREFIX BEBOX_GUEST_TOOLS_PIN_DIR "/"

typedef struct {
    char path[PATH_MAX];
    char version[64];
    char sha256[65];
    int bundled;
} bebox_guest_tools;

/* Prefer the shipped image, then try the copy imported by the user.
 * If pinned_path is supplied, require the image hash encoded in that path.
 * Return 0 if found, 1 if missing, or -1 if a candidate could not be verified. */
int bebox_guest_tools_find(const char *app_dir, const char *pinned_path, bebox_guest_tools *tools,
                           char *error, size_t error_size);
int bebox_guest_tools_import(const char *path, bebox_guest_tools *tools,
                             char *error, size_t error_size);
/* A valid older disc has an empty version. */
int bebox_guest_tools_disc_version(const char *path, char version[64]);
/* Produce an instance-relative path that identifies the exact image contents. */
int bebox_guest_tools_pin(const bebox_guest_tools *tools, const char *instance_dir,
                          char *relative, size_t capacity, char *error, size_t error_size);
int bebox_guest_tools_pin_shared(const bebox_guest_tools *tools, char *absolute, size_t capacity,
                                 char *error, size_t error_size);
int bebox_guest_tools_is_pinned_path(const char *path);
int bebox_guest_tools_check_pin(const char *instance_dir, const char *relative);
int bebox_guest_tools_restore(const char *source, const char *instance_dir, const char *relative,
                              char *error, size_t error_size);

#endif
