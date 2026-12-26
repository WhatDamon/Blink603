#include "display_preferences.h"
#if defined(__linux__)
#define _GNU_SOURCE
#endif
#include "config/instances.h"
#include "config/bebox_cfg.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static int join(char *path, size_t size, const char *directory, const char *file)
{
    const int n = snprintf(path, size, "%s/%s", directory, file);
    if (n < 0 || (size_t)n >= size) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

static int ensure_directory(char *path)
{
    struct stat info;
    for (char *end = path + 1; ; ++end) {
        if (*end && *end != '/') continue;
        const char separator = *end;
        *end = 0;
        const int result = mkdir(path, 0700);
        const int exists = result != 0 && errno == EEXIST &&
                           stat(path, &info) == 0 && S_ISDIR(info.st_mode);
        *end = separator;
        if (result != 0 && !exists) return -1;
        if (!separator) return 0;
    }
}

static int default_library_path(char *path, size_t size)
{
    const char *home = getenv("HOME");
    if (!home || home[0] != '/') { errno = ENOENT; return -1; }
    int n;
#if defined(__APPLE__)
    n = snprintf(path, size, "%s/Library/Application Support/Blink603/Instances", home);
#else
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && xdg[0] == '/') n = snprintf(path, size, "%s/blink603/instances", xdg);
    else n = snprintf(path, size, "%s/.local/share/blink603/instances", home);
#endif
    if (n < 0 || (size_t)n >= size) { errno = ENAMETOOLONG; return -1; }
    return 0;
}

static int read_path_preference(const char *path, char *location, size_t capacity)
{
    const int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    struct stat info;
    const ssize_t n = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
        info.st_size > 0 && (uintmax_t)info.st_size <= capacity
        ? read(fd, location, capacity) : -1;
    close(fd);
    if (n < 2 || n != info.st_size || location[0] != '/' || location[n - 1] != '\n' ||
        memchr(location, 0, (size_t)n))
        return -1;
    location[n - 1] = 0;
    return strpbrk(location, "\r\n") ? -1 : 1;
}

static int app_config_directory(char *path, size_t size)
{
    const char *home = getenv("HOME");
    int n;
#if defined(__APPLE__)
    if (!home || home[0] != '/') { errno = ENOENT; return -1; }
    n = snprintf(path, size, "%s/Library/Application Support/Blink603", home);
#else
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0] == '/') n = snprintf(path, size, "%s/blink603", xdg);
    else {
        if (!home || home[0] != '/') { errno = ENOENT; return -1; }
        n = snprintf(path, size, "%s/.config/blink603", home);
    }
#endif
    if (n < 0 || (size_t)n >= size) { errno = ENAMETOOLONG; return -1; }
    return 0;
}

int bebox_app_load_rom_directory(char *path, size_t capacity)
{
    char directory[PATH_MAX], preference[PATH_MAX];
    if (app_config_directory(directory, sizeof directory) != 0 ||
        join(preference, sizeof preference, directory, "rom-directory") != 0) {
        path[0] = 0;
        return -1;
    }
    const int result = read_path_preference(preference, path, capacity);
    if (result <= 0) path[0] = 0;
    return result;
}

int bebox_instances_root(char *path, size_t size)
{
    const char *override = getenv("BEBOX_INSTANCES_DIR");
    if (override && *override) {
        const int n = snprintf(path, size, "%s", override);
        if (n < 0 || (size_t)n >= size) { errno = ENAMETOOLONG; return -1; }
        if (path[0] != '/') { errno = EINVAL; return -1; }
        return ensure_directory(path);
    }
    if (default_library_path(path, size) != 0 || ensure_directory(path) != 0) return -1;
    char saved[PATH_MAX + 1];
    char preference_path[PATH_MAX];
    const int preference = join(preference_path, sizeof preference_path, path, ".library") == 0
        ? read_path_preference(preference_path, saved, sizeof saved) : -1;
    if (preference == 0) return BEBOX_LIBRARY_READY;

    struct stat info;
    if (preference < 0 || strlen(saved) >= size || stat(saved, &info) != 0 ||
        !S_ISDIR(info.st_mode) || access(saved, R_OK | X_OK) != 0)
        return BEBOX_LIBRARY_SAVED_UNAVAILABLE;
    strcpy(path, saved);
    return BEBOX_LIBRARY_READY;
}

static int save_preference(const char *preference, const char *content)
{
    char temporary[PATH_MAX];
    const int n = snprintf(temporary, sizeof temporary, "%s.XXXXXX", preference);
    if (n < 0 || (size_t)n >= sizeof temporary) { errno = ENAMETOOLONG; return -1; }
    const int fd = mkstemp(temporary);
    if (fd < 0) return -1;
    FILE *file = fdopen(fd, "w");
    int ok = 0;
    if (file) {
        ok = fputs(content, file) >= 0 && fflush(file) == 0 && fsync(fd) == 0;
        if (fclose(file) != 0) ok = 0;
    } else {
        close(fd);
    }
    if (ok && rename(temporary, preference) == 0) return 0;
    const int error = errno;
    unlink(temporary);
    errno = error;
    return -1;
}
static int save_path_preference(char *root, const char *name, const char *path)
{
    char preference[PATH_MAX], content[PATH_MAX + 1];
    if (join(preference, sizeof preference, root, name) != 0) return -1;
    if (!*path) return unlink(preference) == 0 || errno == ENOENT ? 0 : -1;
    if (path[0] != '/' || strpbrk(path, "\r\n")) { errno = EINVAL; return -1; }
    const int n = snprintf(content, sizeof content, "%s\n", path);
    if (n < 0 || (size_t)n >= sizeof content) { errno = ENAMETOOLONG; return -1; }
    if (ensure_directory(root) != 0) return -1;
    return save_preference(preference, content);
}

static const char *const sizing_names[] = {"fit", "integer", "original"};
static const char *const filter_names[] = {"automatic", "nearest", "linear"};

video_preferences bebox_instance_load_display(const char *directory)
{
    video_preferences preferences = {0};
    char path[PATH_MAX], content[256];
    if (join(path, sizeof path, directory, "display") != 0) return preferences;
    const int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return preferences;
    struct stat info;
    const ssize_t length = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
        info.st_size > 0 && info.st_size < (off_t)sizeof content
        ? read(fd, content, sizeof content - 1) : -1;
    close(fd);
    if (length < 1 || length != info.st_size || memchr(content, 0, (size_t)length)) return preferences;

    content[length] = 0;
    char *next = content;
    while (*next) {
        char *line = strsep(&next, "\r\n");
        if (!strncmp(line, "sizing=", 7)) {
            preferences.sizing = VIDEO_FIT;
            for (int i = 0; i < VIDEO_SIZING_COUNT; ++i)
                if (!strcmp(line + 7, sizing_names[i])) preferences.sizing = (video_sizing)i;
        } else if (!strncmp(line, "filter=", 7)) {
            preferences.filter = VIDEO_AUTOMATIC;
            for (int i = 0; i < VIDEO_FILTER_COUNT; ++i)
                if (!strcmp(line + 7, filter_names[i])) preferences.filter = (video_filter)i;
        }
        if (!next) break;
    }
    return preferences;
}

int bebox_instance_save_display(const char *directory, video_preferences preferences)
{
    if ((unsigned)preferences.sizing >= VIDEO_SIZING_COUNT ||
        (unsigned)preferences.filter >= VIDEO_FILTER_COUNT) { errno = EINVAL; return -1; }
    char path[PATH_MAX], content[64];
    if (join(path, sizeof path, directory, "display") != 0) return -1;
    snprintf(content, sizeof content, "sizing=%s\nfilter=%s\n",
             sizing_names[preferences.sizing], filter_names[preferences.filter]);
    return save_preference(path, content);
}

int bebox_instance_clipboard_sync(void)
{
    const int fd = open("clipboard", O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return 0;
    struct stat info;
    char value[4];
    const int enabled = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size == 3 &&
        read(fd, value, sizeof value) == 3 && !memcmp(value, "on\n", 3);
    close(fd);
    return enabled;
}

int bebox_instance_save_clipboard_sync(int enabled)
{
    return save_preference("clipboard", enabled ? "on\n" : "off\n");
}

int bebox_instances_save_root(const char *path)
{
    /* An environment override applies to this launch. Keep the saved preference intact. */
    const char *override = getenv("BEBOX_INSTANCES_DIR");
    if (override && *override) return 0;
    if (path[0] != '/') { errno = EINVAL; return -1; }
    char root[PATH_MAX];
    if (default_library_path(root, sizeof root) != 0) return -1;
    return save_path_preference(root, ".library", path);
}

int bebox_app_save_rom_directory(const char *path)
{
    char root[PATH_MAX];
    if (app_config_directory(root, sizeof root) != 0) return -1;
    return save_path_preference(root, "rom-directory", path);
}

static int valid_id(const char *id)
{
    return *id && id[0] != '.' && strlen(id) < BEBOX_INSTANCE_ID_SIZE && !strpbrk(id, "/\r\n");
}

int bebox_instance_path(char *path, size_t size, const char *root, const char *id)
{
    if (!valid_id(id)) { errno = EINVAL; return -1; }
    return join(path, size, root, id);
}

int bebox_instance_valid_name(const char *name)
{
    if (!name || !*name || strlen(name) >= BEBOX_INSTANCE_NAME_SIZE) return 0;
    int visible = 0;
    for (const unsigned char *c = (const unsigned char *)name; *c; ++c) {
        if (*c < ' ' || *c == 127) return 0;
        if (*c != ' ') visible = 1;
    }
    return visible;
}

static const char *const instance_icon_ids[BEBOX_ICON_COUNT] = {
    [BEBOX_ICON_PPC_603] = "ppc-603", [BEBOX_ICON_PPC_603E] = "ppc-603e",
    [BEBOX_ICON_HOBBIT] = "hobbit", [BEBOX_ICON_BE_RED_BLUE] = "be-red-blue",
    [BEBOX_ICON_CRT] = "crt", [BEBOX_ICON_TOWER] = "tower", [BEBOX_ICON_TERMINAL] = "terminal",
    [BEBOX_ICON_FLOPPY] = "floppy", [BEBOX_ICON_DRIVE_STACK] = "drive-stack",
    [BEBOX_ICON_CIRCUIT_BOARD] = "circuit-board", [BEBOX_ICON_DUAL_CORE] = "dual-core",
    [BEBOX_ICON_NETWORK] = "network", [BEBOX_ICON_SIGNAL] = "signal", [BEBOX_ICON_ARCHIVE] = "archive",
    [BEBOX_ICON_MOSAIC] = "mosaic", [BEBOX_ICON_CLASSIC] = "classic",
};

static int read_instance_appearance(int base, const char *path, char name[BEBOX_INSTANCE_NAME_SIZE],
                                    bebox_instance_icon *icon)
{
    const int fd = openat(base, path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;
    /* The first line remains the instance name. An optional second line stores the icon. */
    char text[BEBOX_INSTANCE_NAME_SIZE + 64 + 1];
    struct stat info;
    ssize_t count = -1;
    if (fstat(fd, &info) == 0) {
        if (S_ISREG(info.st_mode) && info.st_size > 0 && info.st_size < (off_t)sizeof text) {
            do {
                count = read(fd, text, sizeof text);
            } while (count < 0 && errno == EINTR);
        } else {
            errno = EINVAL;
        }
    }
    const int read_error = errno;
    close(fd);
    if (count <= 0 || count >= (ssize_t)sizeof text) {
        errno = count < 0 ? read_error : EINVAL;
        return -1;
    }
    text[count] = 0;
    char *line = memchr(text, '\n', (size_t)count);
    const size_t length = line ? (size_t)(line - text) : (size_t)count;
    text[length] = 0;
    if (memchr(text, 0, length) || !bebox_instance_valid_name(text)) {
        errno = EINVAL;
        return -1;
    }
    memcpy(name, text, length + 1);
    if (icon) {
        *icon = BEBOX_ICON_AUTOMATIC;
        if (line && !strncmp(line + 1, "icon=", 5) && !memchr(line + 1, 0, (size_t)count - length - 1)) {
            char *value = line + 6;
            char *end = strchr(value, '\n');
            if (end) *end = 0;
            for (unsigned i = 1; i < BEBOX_ICON_COUNT; ++i) {
                if (!strcmp(value, instance_icon_ids[i])) {
                    *icon = (bebox_instance_icon)i;
                    break;
                }
            }
        }
    }
    return 0;
}

int bebox_instance_read_appearance(const char *directory, char name[BEBOX_INSTANCE_NAME_SIZE],
                                   bebox_instance_icon *icon)
{
    char path[PATH_MAX];
    if (join(path, sizeof path, directory, "name") != 0) return -1;
    return read_instance_appearance(AT_FDCWD, path, name, icon);
}

int bebox_instance_read_name(const char *directory, char name[BEBOX_INSTANCE_NAME_SIZE])
{
    return bebox_instance_read_appearance(directory, name, NULL);
}

int bebox_instance_save_appearance(const char *directory, const char *name, bebox_instance_icon icon)
{
    char path[PATH_MAX], temporary[PATH_MAX];
    if (!bebox_instance_valid_name(name) || (unsigned)icon >= BEBOX_ICON_COUNT) {
        errno = EINVAL;
        return -1;
    }
    if (join(path, sizeof path, directory, "name") != 0 ||
        join(temporary, sizeof temporary, directory, ".name-XXXXXX") != 0) return -1;
    const int fd = mkstemp(temporary);
    if (fd < 0) return -1;
    FILE *file = fdopen(fd, "w");
    int ok = 0;
    if (file) {
        ok = fprintf(file, "%s\n", name) > 0 &&
             (icon == BEBOX_ICON_AUTOMATIC || fprintf(file, "icon=%s\n", instance_icon_ids[icon]) > 0) &&
             fflush(file) == 0 && fsync(fd) == 0;
        if (fclose(file) != 0) ok = 0;
    } else {
        close(fd);
    }
    if (ok && rename(temporary, path) == 0) return 0;
    const int error = errno;
    unlink(temporary);
    errno = error;
    return -1;
}

static int publish_instance(const char *temporary, const char *directory)
{
#if defined(__APPLE__)
    return renamex_np(temporary, directory, RENAME_EXCL);
#else
    return renameat2(AT_FDCWD, temporary, AT_FDCWD, directory, RENAME_NOREPLACE);
#endif
}

int bebox_instance_create_progress(const char *root, const char *name, const bebox_machine_setup *setup,
                                   const bebox_setup_progress *progress,
                                   char id[BEBOX_INSTANCE_ID_SIZE], char *error, size_t error_size)
{
    *id = 0;
    if (!bebox_instance_valid_name(name)) {
        snprintf(error, error_size, "Enter an instance name.");
        return -1;
    }
    if (progress && progress->report(progress->context, BEBOX_SETUP_PREPARING, 0, 0))
        return BEBOX_SETUP_CANCELLED;
    char temporary[PATH_MAX];
    if (join(temporary, sizeof temporary, root, ".instance-XXXXXX") != 0 || !mkdtemp(temporary)) {
        snprintf(error, error_size, "Could not create the instance directory.");
        return -1;
    }
    const char *name_in_library = strrchr(temporary, '/') + 2;
    char config[PATH_MAX], disk[PATH_MAX], name_file[PATH_MAX], directory[PATH_MAX];
    int result = -1;
    const int paths_fit = join(config, sizeof config, temporary, "bebox.cfg") == 0 &&
                          join(disk, sizeof disk, temporary, "beos.img") == 0 &&
                          join(name_file, sizeof name_file, temporary, "name") == 0 &&
                          join(directory, sizeof directory, root, name_in_library) == 0;
    if (!paths_fit || bebox_cfg_create_default(config) != 0) {
        snprintf(error, error_size, "Could not save the instance configuration.");
    } else {
        result = bebox_setup_apply_managed(config, setup, progress, error, error_size);
        if (result == 0) {
            if (bebox_instance_save_appearance(temporary, name, BEBOX_ICON_AUTOMATIC) != 0) {
                snprintf(error, error_size, "Could not save the instance name.");
                result = -1;
            } else if (progress && progress->report(progress->context, BEBOX_SETUP_FINISHING, 0, 0)) {
                result = BEBOX_SETUP_CANCELLED;
            } else if (publish_instance(temporary, directory) != 0) {
                snprintf(error, error_size, "Could not add the instance to the library.");
                result = -1;
            } else {
                strcpy(id, name_in_library);
                return 0;
            }
        }
        unlink(name_file);
        unlink(config);
        unlink(disk);
        if (setup->source == BEBOX_SETUP_SOURCE_FLOPPIES) {
            for (unsigned i = 0; i < BEBOX_HOBBIT_INSTALL_DISKS; ++i) {
                char floppy[PATH_MAX];
                if (join(floppy, sizeof floppy, temporary, bebox_hobbit_install_disk(i)) == 0)
                    unlink(floppy);
            }
        }
    }
    rmdir(temporary);
    return result;
}

int bebox_instance_create(const char *root, const char *name, const bebox_machine_setup *setup,
                          char id[BEBOX_INSTANCE_ID_SIZE], char *error, size_t error_size)
{
    return bebox_instance_create_progress(root, name, setup, NULL, id, error, error_size);
}

static int compare_instances(const void *left, const void *right)
{
    const bebox_instance *a = left, *b = right;
    const int name = strcmp(a->name, b->name);
    return name ? name : strcmp(a->id, b->id);
}

int bebox_instance_has_checkpoint(const char *directory)
{
    char path[PATH_MAX];
    struct stat info;
    return join(path, sizeof path, directory, BEBOX_INSTANCE_CHECKPOINT) == 0 &&
           lstat(path, &info) == 0 && S_ISREG(info.st_mode);
}

int bebox_instances_list(const char *root, bebox_instance **items, size_t *count)
{
    DIR *listing = opendir(root);
    if (!listing) return -1;
    size_t length = 0, capacity = 0;
    bebox_instance *next = NULL;
    int failure = 0;
    for (;;) {
        errno = 0;
        const struct dirent *entry = readdir(listing);
        if (!entry) { failure = errno; break; }
        if (!valid_id(entry->d_name)) continue;
        bebox_instance instance = {0};
        char directory[PATH_MAX], path[PATH_MAX];
        struct stat info;
        if (join(directory, sizeof directory, root, entry->d_name) != 0 ||
            lstat(directory, &info) != 0 || !S_ISDIR(info.st_mode)) continue;
        instance.invalid_name = bebox_instance_read_appearance(directory, instance.name, &instance.icon) != 0;
        strcpy(instance.id, entry->d_name);
        bebox_cfg cfg;
        bebox_cfg_init(&cfg);
        if (join(path, sizeof path, directory, "bebox.cfg") != 0) continue;
        instance.missing_config = lstat(path, &info) != 0;
        if (!instance.missing_config && !S_ISREG(info.st_mode)) continue;
        if (instance.invalid_name || instance.missing_config) {
            /* Require a managed disk and one surviving metadata file. */
            char disk[PATH_MAX];
            if ((instance.invalid_name && instance.missing_config) ||
                join(disk, sizeof disk, directory, "beos.img") != 0 ||
                lstat(disk, &info) != 0 || !S_ISREG(info.st_mode)) continue;
            if (instance.invalid_name)
                snprintf(instance.name, sizeof instance.name, "%s",
                         bebox_instance_valid_name(instance.id) ? instance.id : "Unnamed instance");
        }
        instance.invalid_config = !instance.missing_config && bebox_cfg_parse_file(&cfg, path) != 0;
        if (!instance.missing_config && !instance.invalid_config) {
            instance.ram_mb = (unsigned)cfg.ram_mb;
            instance.cpu_603e = cfg.cpu_603e;
            instance.hobbit = cfg.hobbit;
        }
        instance.suspended = bebox_instance_has_checkpoint(directory);
        if (length == capacity) {
            if (capacity > SIZE_MAX / 2 / sizeof *next) { failure = ENOMEM; break; }
            const size_t new_capacity = capacity ? 2 * capacity : 16;
            bebox_instance *grown = realloc(next, new_capacity * sizeof *next);
            if (!grown) { failure = errno; break; }
            next = grown;
            capacity = new_capacity;
        }
        next[length++] = instance;
    }
    closedir(listing);
    if (failure) { free(next); errno = failure; return -1; }
    if (length > 1) qsort(next, length, sizeof *next, compare_instances);
    free(*items);
    *items = next;
    *count = length;
    return 0;
}

void bebox_instance_relativize_path(const char *directory, char *path)
{
    if (path[0] != '/') return;
    char root[PATH_MAX], target[PATH_MAX];
    if (!realpath(directory, root) || !realpath(path, target)) return;
    const size_t length = strlen(root);
    if (strncmp(root, target, length) || target[length] != '/') return;

    /* Keep the extension and any alias used to select the file. */
    size_t prefix = length;
    if (strncmp(root, path, prefix) || path[prefix] != '/') {
        prefix = strlen(directory);
        if (!prefix || strncmp(directory, path, prefix) || path[prefix] != '/') return;
    }
    memmove(path, path + prefix + 1, strlen(path + prefix + 1) + 1);
}

void bebox_instance_relativize_settings(const char *directory, bebox_hardware_settings *settings)
{
    for (size_t i = 0; i < sizeof settings->hd / sizeof settings->hd[0]; ++i)
        bebox_instance_relativize_path(directory, settings->hd[i]);
    for (size_t i = 0; i < sizeof settings->scsi / sizeof settings->scsi[0]; ++i)
        bebox_instance_relativize_path(directory, settings->scsi[i]);
    bebox_instance_relativize_path(directory, settings->cdide);
    bebox_instance_relativize_path(directory, settings->floppy);
    bebox_instance_relativize_path(directory, settings->share);
    for (size_t i = 0; i < sizeof settings->serial_port / sizeof settings->serial_port[0]; ++i)
        if (!strncmp(settings->serial_port[i], "file:", 5))
            bebox_instance_relativize_path(directory, settings->serial_port[i] + 5);
}

static int lock_instance_at(int base, const char *path)
{
    const int fd = openat(base, path, O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    struct stat info;
    if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && flock(fd, LOCK_EX | LOCK_NB) == 0)
        return fd;
    const int error = errno;
    close(fd);
    errno = error;
    return -1;
}

int bebox_instance_lock(const char *directory)
{
    char path[PATH_MAX];
    if (join(path, sizeof path, directory, ".run.lock") != 0) return -1;
    return lock_instance_at(AT_FDCWD, path);
}

static int remove_instance_entries(int directory, dev_t device, int keep_lock)
{
    const int listing_fd = fcntl(directory, F_DUPFD_CLOEXEC, 0);
    if (listing_fd < 0) return -1;
    DIR *listing = fdopendir(listing_fd);
    if (!listing) {
        const int error = errno;
        close(listing_fd);
        errno = error;
        return -1;
    }
    int error = 0;
    for (;;) {
        errno = 0;
        const struct dirent *entry = readdir(listing);
        if (!entry) { error = errno; break; }
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        if (keep_lock && !strcmp(name, ".run.lock")) continue;

        struct stat info;
        if (fstatat(directory, name, &info, AT_SYMLINK_NOFOLLOW) != 0) { error = errno; break; }
        const int is_directory = S_ISDIR(info.st_mode);
        if (is_directory) {
            const int child = openat(directory, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (child < 0) { error = errno; break; }
            if (fstat(child, &info) != 0) error = errno;
            else if (info.st_dev != device) error = EBUSY;
#if defined(__linux__) && defined(STATX_ATTR_MOUNT_ROOT)
            struct statx mount;
            if (!error && statx(child, "", AT_EMPTY_PATH, STATX_TYPE, &mount) == 0 &&
                (mount.stx_attributes_mask & mount.stx_attributes & STATX_ATTR_MOUNT_ROOT))
                error = EBUSY;
#endif
            if (!error && remove_instance_entries(child, device, 0) != 0) error = errno;
            close(child);
            if (error) break;
        }
        if (unlinkat(directory, name, is_directory ? AT_REMOVEDIR : 0) != 0) {
            error = errno;
            break;
        }
    }
    closedir(listing);
    if (!error) return 0;
    errno = error;
    return -1;
}

int bebox_instance_delete(const char *root, const char *id, const char *name,
                          char remaining[BEBOX_INSTANCE_ID_SIZE])
{
    remaining[0] = 0;
    if (!valid_id(id)) { errno = EINVAL; return -1; }
    const int library = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (library < 0) return -1;

    int folder = -1, lock = -1, staging = -1, result = -1;
    char temporary[PATH_MAX], actual[BEBOX_INSTANCE_NAME_SIZE];
    const char *staged_name = NULL;
    struct stat original, listed, config;
    folder = openat(library, id, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (folder < 0) goto done;
    lock = lock_instance_at(folder, ".run.lock");
    if (lock < 0) goto done;
    if (fstat(folder, &original) != 0 ||
        fstatat(folder, "bebox.cfg", &config, AT_SYMLINK_NOFOLLOW) != 0 ||
        read_instance_appearance(folder, "name", actual, NULL) != 0) goto done;
    if (!S_ISREG(config.st_mode) || strcmp(actual, name)) { errno = ESTALE; goto done; }
    if (join(temporary, sizeof temporary, root, ".delete-XXXXXX") != 0 ||
        !mkdtemp(temporary)) goto done;
    staged_name = strrchr(temporary, '/') + 1;
    staging = openat(library, staged_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (staging < 0 || fstatat(library, id, &listed, AT_SYMLINK_NOFOLLOW) != 0) goto done;
    if (listed.st_dev != original.st_dev || listed.st_ino != original.st_ino) {
        errno = ESTALE;
        goto done;
    }

    /* Detach the instance before removing files so it cannot be launched mid-delete. */
    if (renameat(library, id, staging, id) != 0) goto done;
    strcpy(remaining, staged_name);
    if (remove_instance_entries(folder, original.st_dev, 1) != 0 ||
        unlinkat(folder, ".run.lock", 0) != 0 ||
        unlinkat(staging, id, AT_REMOVEDIR) != 0 ||
        unlinkat(library, staged_name, AT_REMOVEDIR) != 0) goto done;
    remaining[0] = 0;
    staged_name = NULL;
    result = 0;

done:
    {
        const int error = errno;
        if (staged_name && !*remaining) unlinkat(library, staged_name, AT_REMOVEDIR);
        if (staging >= 0) close(staging);
        if (lock >= 0) close(lock);
        if (folder >= 0) close(folder);
        close(library);
        errno = error;
    }
    return result;
}
