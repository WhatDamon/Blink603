#include "config/machine_setup.h"
#include "config/bebox_cfg.h"
#include "core/machine.h"
#include "platform/net_nat.h"
#include "platform/serial_backend.h"
#include "platform/input_joystick.h"
#include "disk/bfs.h"
#include "hobbit/hobbit.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static int failed(char *error, size_t size, const char *message)
{
    snprintf(error, size, "%s", message);
    return -1;
}

/* Track file replacement and writes between media review and creation. */
static uint64_t add_file_identity(uint64_t hash, const struct stat *info)
{
#if defined(__APPLE__)
    const struct timespec modified = info->st_mtimespec, changed = info->st_ctimespec;
#else
    const struct timespec modified = info->st_mtim, changed = info->st_ctim;
#endif
    const uint64_t fields[] = {info->st_dev, info->st_ino, info->st_size, modified.tv_sec,
                               modified.tv_nsec, changed.tv_sec, changed.tv_nsec};
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; ++i)
        hash = (hash ^ fields[i]) * UINT64_C(1099511628211);
    return hash;
}

const char *bebox_hobbit_install_disk(unsigned index)
{
    static const char *const names[BEBOX_HOBBIT_INSTALL_DISKS] = {
        BEBOX_HOBBIT_INSTALLER, "1of7.img", "2of7.img", "3of7.img",
        "4of7.img", "5of7.img", "6of7.img", "7of7.img"
    };
    return names[index];
}

static int floppy_source(char path[PATH_MAX], const char *directory, unsigned index)
{
    const int n = snprintf(path, PATH_MAX, "%s/%s", directory, bebox_hobbit_install_disk(index));
    return n >= 0 && n < PATH_MAX;
}

static int inspect_floppies(const bebox_machine_setup *setup, bebox_setup_media *media,
                            char *error, size_t error_size)
{
    if (!setup->hobbit)
        return failed(error, error_size, "Choose the Hobbit machine for a floppy installation.");
    if (setup->disk_mb < 120 || setup->disk_mb > 960)
        return failed(error, error_size, "Choose a Hobbit hard disk size from 120 to 960 MiB.");
    struct stat info;
    if (!*setup->image || !memchr(setup->image, 0, sizeof setup->image) ||
        strpbrk(setup->image, "\r\n") || stat(setup->image, &info) != 0 || !S_ISDIR(info.st_mode))
        return failed(error, error_size, "Choose the folder containing the Hobbit installation floppies.");
    for (unsigned i = 0; i < BEBOX_HOBBIT_INSTALL_DISKS; ++i) {
        char path[PATH_MAX], detail[192];
        if (!floppy_source(path, setup->image, i) || stat(path, &info) != 0 || !S_ISREG(info.st_mode)) {
            snprintf(error, error_size, "Missing floppy image: %s.", bebox_hobbit_install_disk(i));
            return -1;
        }
        if (blink_hobbit_check_floppy(path, i == 0, detail, sizeof detail) != 0) {
            snprintf(error, error_size, "%s: %s", bebox_hobbit_install_disk(i), detail);
            return -1;
        }
        media->fingerprint = add_file_identity(media->fingerprint, &info);
        media->size_bytes += (uint64_t)info.st_size;
    }
    return 0;
}

static size_t setting_key(const char *line)
{
    if (*line == '#' || *line == ';') return 0;
    const size_t length = strcspn(line, " \t=\r\n");
    return line[length + strspn(line + length, " \t")] == '=' ? length : 0;
}

static int replaced_setting(const char *line, const char *settings)
{
    line += strspn(line, " \t");
    const size_t length = setting_key(line);
    if (!length) return 0;
    while (*settings) {
        settings += strspn(settings, " \t");
        if (setting_key(settings) == length && !strncasecmp(settings, line, length)) return 1;
        settings += strcspn(settings, "\n");
        if (*settings) ++settings;
    }
    return 0;
}

/* Preserve the original user configuration verbatim. Replace only the keys
 * being saved in the section written by the instance manager. */
static int merge_settings(FILE *output, FILE *previous, const char *settings)
{
    static const char marker[] = "# Blink603 settings\n";
    char *line = NULL;
    size_t capacity = 0;
    int managed = 0, newline = 1, ok = 1;
    while (previous && ok) {
        const ssize_t n = getline(&line, &capacity, previous);
        if (n < 0) {
            ok = feof(previous) && !ferror(previous);
            break;
        }
        if (!strcmp(line, marker)) managed = 1;
        if (managed && replaced_setting(line, settings)) continue;
        ok = fwrite(line, 1, (size_t)n, output) == (size_t)n;
        newline = line[n - 1] == '\n';
    }
    free(line);
    if (!ok || (!newline && fputc('\n', output) == EOF)) return 0;
    if (previous && !managed && fputs(marker, output) < 0) return 0;
    return fputs(settings + strspn(settings, "\n"), output) >= 0;
}

static int write_config(const char *path, FILE *previous, const char *settings)
{
    char temp[4096];
    const int length = snprintf(temp, sizeof temp, "%s.XXXXXX", path);
    struct stat info;
    if (length < 0 || (size_t)length >= sizeof temp ||
        (previous && (fstat(fileno(previous), &info) != 0 || !S_ISREG(info.st_mode))))
        return -1;
    int fd = mkstemp(temp);
    FILE *output = fd < 0 ? NULL : fdopen(fd, "wb");
    if (!output) {
        if (fd >= 0) { close(fd); unlink(temp); }
        return -1;
    }
    int ok = !previous || fchmod(fd, info.st_mode & 0777) == 0;
    if (ok) ok = merge_settings(output, previous, settings) && fflush(output) == 0 && fsync(fd) == 0;
    if (fclose(output) != 0) ok = 0;
    if (ok && rename(temp, path) == 0) return 0;
    unlink(temp);
    return -1;
}

static int save_config(const char *path, const char *settings)
{
    FILE *previous = fopen(path, "rb");
    if (!previous) return -1;
    const int result = write_config(path, previous, settings);
    fclose(previous);
    return result;
}

static int inspect_boot_image(const char *image, int hobbit, bebox_setup_media *media,
                               char *error, size_t error_size)
{
    struct stat info;
    const size_t capacity = sizeof ((bebox_machine_setup *)0)->image;
    if (!*image || strnlen(image, capacity) == capacity ||
        strpbrk(image, "\r\n") || stat(image, &info) != 0 || !S_ISREG(info.st_mode) ||
        (hobbit && bebox_path_is_cd(image)))
        return failed(error, error_size, hobbit ? "Choose a readable raw Hobbit disk image."
                                                : "Choose a readable BeOS image file.");
    media->size_bytes = (uint64_t)info.st_size;
    media->fingerprint = add_file_identity(media->fingerprint, &info);
    if (hobbit) return blink_hobbit_check_disk(image, error, error_size);
    bebox_disk disk;
    if (bebox_disk_open_read_only(&disk, image) != 0) {
        const char *reference = !strncmp(disk.err, "cd: cannot open ", 16) ? disk.err + 16 : NULL;
        if (reference) {
            const char *filename = strrchr(reference, '/');
            snprintf(error, error_size, "CUE track unavailable: %s. Check its location.",
                     filename ? filename + 1 : reference);
            return -1;
        }
        return failed(error, error_size, "The image could not be opened.");
    }
    uint8_t first_block[2048];
    if (disk.block_size > sizeof first_block || !disk.blocks ||
        bebox_disk_read_at(&disk, 0, first_block, disk.block_size) != disk.block_size) {
        bebox_disk_close(&disk);
        return failed(error, error_size, "The image has no readable data blocks.");
    }
    if (disk.kind == BEBOX_MEDIA_CDROM) {
        const unsigned files = bebox_disk_cd_file_count(&disk);
        for (unsigned i = 0; i < (files ? files : 1); ++i) {
            void *file = disk.fh;
            if ((files && bebox_disk_cd_file_at(&disk, i, NULL, &file) != 0) ||
                fstat(fileno(file), &info) != 0) {
                bebox_disk_close(&disk);
                return failed(error, error_size, "Could not inspect a backing file for this disc.");
            }
            media->fingerprint = add_file_identity(media->fingerprint, &info);
        }
    }
    bfs_volume volume;
    bfs_inode kernel;
    const int found_kernel = bfs_find_boot(&volume, &disk, &kernel) == BFS_OK;
    media->kernel_unreadable = found_kernel && bfs_check_file_data(&volume, &kernel) != BFS_OK;
    bebox_disk_close(&disk);
    if (found_kernel)
        snprintf(media->volume, sizeof media->volume, "%s", volume.sb.name);
    media->requires_firmware = !found_kernel || media->kernel_unreadable;
    return 0;
}

enum { IMPORT_SOURCE_IN_USE = -3 };

static int copy_installation_disk(const char *source, int target, const bebox_setup_progress *progress)
{
    const int input = open(source, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (input < 0) return -1;
    if (flock(input, LOCK_SH | LOCK_NB) != 0) {
        const int busy = errno == EWOULDBLOCK;
        close(input);
        return busy ? IMPORT_SOURCE_IN_USE : -1;
    }
    struct stat info;
    int result = fstat(input, &info) == 0 && S_ISREG(info.st_mode) ? 0 : -1;
    uint64_t copied = 0;
    char buffer[65536];
    while (result == 0) {
        if (progress && progress->report(progress->context, BEBOX_SETUP_COPYING, copied, (uint64_t)info.st_size)) {
            result = BEBOX_SETUP_CANCELLED;
            break;
        }
        const ssize_t count = read(input, buffer, sizeof buffer);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            if (count < 0 || copied != (uint64_t)info.st_size) result = -1;
            break;
        }
        if ((uint64_t)count > (uint64_t)info.st_size - copied) {
            result = -1;
            break;
        }
        ssize_t offset = 0;
        while (offset < count) {
            const ssize_t written = write(target, buffer + offset, (size_t)(count - offset));
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) { result = -1; break; }
            offset += written;
        }
        copied += (uint64_t)offset;
    }
    close(input);
    return result;
}

static int firmware_file(const char *directory, const char *name, off_t exact_size)
{
    char path[PATH_MAX];
    const int length = snprintf(path, sizeof path, "%s/%s", directory, name);
    if (length < 0 || (size_t)length >= sizeof path) return 0;
    const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return 0;
    struct stat info;
    const int valid = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
                      (exact_size ? info.st_size == exact_size : info.st_size > 0);
    close(fd);
    return valid;
}

int bebox_setup_resolve_firmware(const char *path, char *resolved, size_t capacity,
                                 char *error, size_t error_size)
{
    char directory[PATH_MAX];
    if (!*path || !realpath(path, directory) || strlen(directory) >= capacity ||
        strpbrk(directory, "\r\n"))
        return failed(error, error_size, "Choose the BeBox firmware folder.");
    if (!firmware_file(directory, "bootnub.rom", 0x4000) || !firmware_file(directory, "bootmain.rom", 0))
        return failed(error, error_size, "BeBox firmware needs a 16 KiB bootnub.rom and a readable bootmain.rom.");
    strcpy(resolved, directory);
    return 0;
}

static const unsigned hobbit_ram_sizes[] = {4, 8, 16, 20, 32};
enum { HOBBIT_RAM_COUNT = sizeof hobbit_ram_sizes / sizeof hobbit_ram_sizes[0] };

int bebox_hardware_ram_valid(int hobbit, unsigned ram_mb)
{
    if (!hobbit) return ram_mb >= 16 && ram_mb <= 256 && ram_mb % 16 == 0;
    for (unsigned i = 0; i < HOBBIT_RAM_COUNT; ++i)
        if (hobbit_ram_sizes[i] == ram_mb) return 1;
    return 0;
}

unsigned bebox_hardware_step_ram(int hobbit, unsigned ram_mb, int direction)
{
    if (!hobbit) {
        if (direction < 0) return ram_mb > 16 ? ram_mb - 16 : 256;
        return ram_mb < 256 ? ram_mb + 16 : 16;
    }
    for (unsigned i = 0; i < HOBBIT_RAM_COUNT; ++i) {
        if (hobbit_ram_sizes[i] != ram_mb) continue;
        const unsigned step = direction < 0 ? HOBBIT_RAM_COUNT - 1 : 1;
        return hobbit_ram_sizes[(i + step) % HOBBIT_RAM_COUNT];
    }
    return 32;
}

int bebox_setup_inspect_media(const bebox_machine_setup *setup, bebox_setup_media *media,
                              char *error, size_t error_size)
{
    *media = (bebox_setup_media){0};
    if (error_size) *error = 0;
    if (setup->source == BEBOX_SETUP_SOURCE_FLOPPIES)
        return inspect_floppies(setup, media, error, error_size);
    const char *image = setup->image;
    const int cd = bebox_path_is_cd(image);
    if (setup->hobbit && cd)
        return failed(error, error_size, "Choose a raw Hobbit disk image or switch to PowerPC BeBox for this disc.");
    if (setup->source == BEBOX_SETUP_SOURCE_CD && !cd)
        return failed(error, error_size, "Choose an ISO or CUE installation CD image.");
    if (setup->source == BEBOX_SETUP_SOURCE_DISK && cd)
        return failed(error, error_size, "Choose a system disk image to import.");
    const int valid = inspect_boot_image(image, setup->hobbit, media, error, error_size);
    if (valid != 0) return valid;
    if (cd && (setup->disk_mb < 512 || setup->disk_mb > 8192))
        return failed(error, error_size, "Choose a disk size from 512 MB to 8 GB.");
    return 0;
}

static int copy_floppies(const char *source, const char *config,
                         const bebox_setup_progress *progress, char *error, size_t error_size)
{
    const char *slash = strrchr(config, '/');
    const int prefix = slash ? (int)(slash - config + 1) : 0;
    for (unsigned i = 0; i < BEBOX_HOBBIT_INSTALL_DISKS; ++i) {
        char from[PATH_MAX], to[PATH_MAX];
        const int length = snprintf(to, sizeof to, "%.*s%s", prefix, config, bebox_hobbit_install_disk(i));
        if (!floppy_source(from, source, i) || length < 0 || (size_t)length >= sizeof to)
            return failed(error, error_size, "The installation floppy path is too long.");
        const int fd = open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd < 0) return failed(error, error_size, "Could not create the instance floppy image.");
        const int result = copy_installation_disk(from, fd, progress);
        const int sync_failed = result == 0 && fsync(fd) != 0;
        const int closed = close(fd);
        if (result == BEBOX_SETUP_CANCELLED) return result;
        if (result != 0 || closed != 0 || sync_failed)
            return failed(error, error_size, "Could not copy the installation floppy image.");
    }
    return 0;
}

static int check_boot(const bebox_machine_setup *setup, const bebox_setup_media *media,
                      char firmware[sizeof setup->firmware], char *error, size_t error_size)
{
    *firmware = 0;
    if (error_size) *error = 0;
    if (!bebox_hardware_ram_valid(setup->hobbit, setup->ram_mb))
        return failed(error, error_size, "Choose a supported memory size.");
    if (setup->hobbit) return 0;
    const bebox_display_adapter display = setup->hobbit ? BEBOX_DISPLAY_CIRRUS : setup->display;
    const unsigned voodoo = setup->hobbit ? 0 : setup->voodoo_tmu_count;
    if ((unsigned)display >= BEBOX_DISPLAY_COUNT || voodoo >= BEBOX_VOODOO_MODE_COUNT)
        return failed(error, error_size, "Choose a supported display adapter and Voodoo mode.");

    if (setup->boot == BEBOX_BOOT_DIRECT) {
        if (display == BEBOX_DISPLAY_S3)
            return failed(error, error_size, "S3 Vision864 needs BeBox ROM. Choose ROM or change the display adapter.");
        if (media->requires_firmware) {
            failed(error, error_size, media->kernel_unreadable
                ? "The built-in loader cannot read the BeOS kernel."
                : "The built-in loader could not find a BeOS boot kernel.");
            return BEBOX_SETUP_NEEDS_FIRMWARE;
        }
        return 0;
    }
    if (setup->boot == BEBOX_BOOT_ROM || media->requires_firmware || display == BEBOX_DISPLAY_S3) {
        if (media->requires_firmware && !*setup->firmware) {
            failed(error, error_size, "Built-in boot could not verify this image. Choose BeBox firmware.");
            return BEBOX_SETUP_NEEDS_FIRMWARE;
        }
        if (strnlen(setup->firmware, sizeof setup->firmware) == sizeof setup->firmware)
            return failed(error, error_size, "Choose the BeBox firmware folder.");
        if (bebox_setup_resolve_firmware(setup->firmware, firmware, sizeof setup->firmware,
                                         error, error_size) != 0)
            return media->requires_firmware ? BEBOX_SETUP_NEEDS_FIRMWARE : -1;
    }
    return 0;
}

int bebox_setup_check_boot(const bebox_machine_setup *setup, const bebox_setup_media *media,
                           char *error, size_t error_size)
{
    char firmware[sizeof setup->firmware];
    return check_boot(setup, media, firmware, error, error_size);
}

static int check_setup(const bebox_machine_setup *setup, bebox_setup_media *media,
                       char firmware[sizeof setup->firmware], char *error, size_t error_size)
{
    const int inspected = bebox_setup_inspect_media(setup, media, error, error_size);
    if (inspected != 0) return inspected;
    return check_boot(setup, media, firmware, error, error_size);
}

int bebox_setup_check(const bebox_machine_setup *setup, bebox_setup_media *media,
                      char *error, size_t error_size)
{
    char firmware[sizeof setup->firmware];
    return check_setup(setup, media, firmware, error, error_size);
}

static int apply_setup(const char *config, const bebox_machine_setup *setup, int managed,
                       const bebox_setup_progress *progress, char *error, size_t error_size)
{
    char firmware[sizeof setup->firmware], firmware_setting[sizeof setup->firmware + 24] = "";
    bebox_setup_media media;
    int valid = bebox_setup_inspect_media(setup, &media, error, error_size);
    if (valid != 0) return valid;
    if (progress && progress->reviewed_media &&
        progress->reviewed_media->fingerprint != media.fingerprint) {
        failed(error, error_size, "The media changed after review. Check the selected files and continue again.");
        return BEBOX_SETUP_MEDIA_CHANGED;
    }
    valid = check_boot(setup, &media, firmware, error, error_size);
    if (valid != 0) return valid;
    if (!setup->hobbit && setup->boot != BEBOX_BOOT_DEFAULT)
        snprintf(firmware_setting, sizeof firmware_setting, "hle = %s\nrom = \"%s\"\nromdump = \"\"\n",
                 setup->boot == BEBOX_BOOT_DIRECT ? "yes" : "no", firmware);
    else if (*firmware)
        snprintf(firmware_setting, sizeof firmware_setting, "rom = \"%s\"\n", firmware);
    const char *image = setup->image;
    const int floppies = setup->source == BEBOX_SETUP_SOURCE_FLOPPIES;
    if (floppies && !managed)
        return failed(error, error_size, "Create Hobbit floppy installs from the instance library.");
    const int cd = !floppies && bebox_path_is_cd(image);
    const bebox_display_adapter display = setup->hobbit ? BEBOX_DISPLAY_CIRRUS : setup->display;
    const unsigned voodoo = setup->hobbit ? 0 : setup->voodoo_tmu_count;
    char media_path[sizeof setup->image];
    if (managed && cd && image[0] != '/') {
        char cwd[PATH_MAX];
        if (!getcwd(cwd, sizeof cwd))
            return failed(error, error_size, "Could not resolve the installation CD path.");
        const int n = snprintf(media_path, sizeof media_path, "%s/%s", cwd, image);
        if (n < 0 || (size_t)n >= sizeof media_path)
            return failed(error, error_size, "The installation CD path is too long.");
        image = media_path;
    }
    char disk_path[PATH_MAX] = "beos.img";
    const int create_disk = cd || managed;
    if (create_disk) {
        const char *slash = managed ? strrchr(config, '/') : NULL;
        if (slash) {
            const size_t prefix = (size_t)(slash - config + 1);
            if (prefix + sizeof "beos.img" > sizeof disk_path)
                return failed(error, error_size, "The instance directory path is too long.");
            memcpy(disk_path, config, prefix);
            memcpy(disk_path + prefix, "beos.img", sizeof "beos.img");
        }
        const int fd = open(disk_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd < 0) return failed(error, error_size, "Could not create the instance disk image.");
        const off_t bytes = (off_t)setup->disk_mb * 1024 * 1024;
        int result = cd || floppies ? ftruncate(fd, bytes)
                        : copy_installation_disk(image, fd, progress);
        if (result == 0 && floppies) result = blink_hobbit_format_target(fd, bytes);
        if (result == 0 && progress && progress->report(progress->context, BEBOX_SETUP_FINISHING, 0, 0))
            result = BEBOX_SETUP_CANCELLED;
        if (result == 0 && fsync(fd) != 0) result = -1;
        const int closed = close(fd);
        if (result != 0 || closed != 0) {
            unlink(disk_path);
            if (result == BEBOX_SETUP_CANCELLED) return result;
            if (result == IMPORT_SOURCE_IN_USE)
                return failed(error, error_size, "The system disk image is in use. Stop its instance before importing.");
            return failed(error, error_size, cd ? "Could not size the installation disk."
                                                : "Could not copy the disk image.");
        }
    }

    if (floppies) {
        const int copied = copy_floppies(image, config, progress, error, error_size);
        if (copied != 0) return copied;
    }
    const char *cd_media = cd ? image : "";
    if (!cd && managed && !setup->hobbit) cd_media = BEBOX_EMPTY_SCSI_CD;
    char settings[sizeof setup->image + sizeof firmware_setting + 192];
    snprintf(settings, sizeof settings, "\nscsi0 = \"%s\"\nscsi3 = \"%s\"\n"
             "ram = %u\ncpu = %s\nbbvideo = %s\ns3 = %s\nvoodoo = %s\nvoodoo1tmu = %s\n"
             "nosound = %s\n%s%s",
             create_disk ? "beos.img" : image, cd_media,
             setup->ram_mb, setup->hobbit ? "hobbit" : setup->cpu_603e ? "603e" : "603",
             display == BEBOX_DISPLAY_BBVIDEO ? "yes" : "no", display == BEBOX_DISPLAY_S3 ? "yes" : "no",
             voodoo ? "yes" : "no", voodoo == 1 ? "yes" : "no",
             setup->nosound ? "yes" : "no", firmware_setting,
             floppies ? "floppy = \"" BEBOX_HOBBIT_INSTALLER "\"\n" : "");
    if (save_config(config, settings) != 0) {
        if (create_disk) unlink(disk_path);
        return failed(error, error_size, "Could not save the machine settings.");
    }
    return 0;
}

int bebox_setup_apply(const char *config, const bebox_machine_setup *setup,
                      char *error, size_t error_size)
{
    return apply_setup(config, setup, 0, NULL, error, error_size);
}

int bebox_setup_apply_managed(const char *config, const bebox_machine_setup *setup,
                              const bebox_setup_progress *progress, char *error, size_t error_size)
{
    return apply_setup(config, setup, 1, progress, error, error_size);
}

int bebox_setup_replace_install_cd(const char *config, const char *image,
                                   char *error, size_t error_size)
{
    if (!bebox_path_is_cd(image))
        return failed(error, error_size, "Choose an ISO or CUE installation CD image.");
    bebox_setup_media media = {0};
    if (inspect_boot_image(image, 0, &media, error, error_size) != 0) return -1;
    if (media.requires_firmware)
        return failed(error, error_size, "This installation CD requires BeBox firmware. Create a new instance with it.");

    char setting[sizeof ((bebox_machine_setup *)0)->image + 16];
    snprintf(setting, sizeof setting, "\nscsi3 = \"%s\"\n", image);
    if (save_config(config, setting) != 0)
        return failed(error, error_size, "Could not save the installation CD setting.");
    return 0;
}

int bebox_setup_save_boot(const char *config, bebox_boot_method method, const char *directory,
                          char *error, size_t error_size)
{
    bebox_cfg current;
    bebox_cfg_init(&current);
    if (bebox_cfg_parse_file(&current, config) != 0 || current.hobbit ||
        (method != BEBOX_BOOT_DIRECT && method != BEBOX_BOOT_ROM))
        return failed(error, error_size, "Could not read the PowerPC boot settings.");
    bebox_machine_setup setup = {.ram_mb = (unsigned)current.ram_mb, .boot = method,
        .display = current.s3 ? BEBOX_DISPLAY_S3 : BEBOX_DISPLAY_CIRRUS};
    if (strlen(directory) >= sizeof setup.firmware)
        return failed(error, error_size, "The ROM folder path is too long.");
    strcpy(setup.firmware, directory);
    char firmware[sizeof setup.firmware], settings[sizeof setup.firmware + 64];
    const bebox_setup_media media = {0};
    if (check_boot(&setup, &media, firmware, error, error_size) != 0) return -1;
    snprintf(settings, sizeof settings, "\nhle = %s\nrom = \"%s\"\nromdump = \"\"\n",
             method == BEBOX_BOOT_DIRECT ? "yes" : "no", firmware);
    if (save_config(config, settings) != 0)
        return failed(error, error_size, "Could not save boot settings.");
    return 0;
}

int bebox_setup_save_boot_target(const char *config, int disk_only)
{
    return save_config(config, disk_only ? "\nboot_disk_only = yes\n" : "\nboot_disk_only = no\n");
}

int bebox_setup_validate_hardware_boot(const bebox_hardware_settings *settings, const char *directory,
                                      char *error, size_t error_size)
{
    if (settings->hobbit || settings->boot == BEBOX_BOOT_DEFAULT) return 0;
    if (settings->boot != BEBOX_BOOT_ROM)
        return settings->s3 ? failed(error, error_size, "S3 Vision864 needs BeBox ROM. Choose ROM in Boot.") : 0;
    if (!memchr(settings->rom, 0, sizeof settings->rom) ||
        !memchr(settings->romdump, 0, sizeof settings->romdump))
        return failed(error, error_size, "Invalid ROM path.");
    const char *source = *settings->romdump ? settings->romdump : settings->rom;
    if (!*source) return failed(error, error_size, "Choose the BeBox ROM folder.");
    if (strpbrk(source, "\r\n")) return failed(error, error_size, "Invalid ROM path.");
    char path[PATH_MAX];
    const int n = directory && source[0] != '/' ?
        snprintf(path, sizeof path, "%s/%s", directory, source) : snprintf(path, sizeof path, "%s", source);
    if (n < 0 || (size_t)n >= sizeof path) return failed(error, error_size, "The ROM path is too long.");
    if (*settings->romdump) {
        const char *slash = strrchr(path, '/');
        if (!slash) return firmware_file(".", path, 0) ? 0 :
            failed(error, error_size, "Could not read the BeBox ROM dump.");
        char folder[PATH_MAX];
        const size_t length = slash == path ? 1 : (size_t)(slash - path);
        memcpy(folder, path, length);
        folder[length] = 0;
        return firmware_file(folder, slash + 1, 0) ? 0 :
            failed(error, error_size, "Could not read the BeBox ROM dump.");
    }
    char resolved[PATH_MAX];
    return bebox_setup_resolve_firmware(path, resolved, sizeof resolved, error, error_size);
}

int bebox_setup_save_live_settings(const char *config, const bebox_live_settings *settings)
{
    return bebox_setup_save_settings(config, NULL, settings);
}

static int append_path_setting(char *out, size_t capacity, size_t *used,
                               const char *key, unsigned slot, const char *path, size_t size)
{
    if (!memchr(path, '\0', size) || strpbrk(path, "\r\n")) return -1;
    const int length = snprintf(out + *used, capacity - *used,
                                "%s%u = \"%s\"\n", key, slot, path);
    if (length < 0 || (size_t)length >= capacity - *used) return -1;
    *used += (size_t)length;
    return 0;
}

static int format_hardware_settings(char *options, size_t capacity, const bebox_hardware_settings *settings)
{
    if (!bebox_hardware_ram_valid(settings->hobbit, settings->ram_mb) ||
        (unsigned)settings->voodoo_tmu_count > 2 ||
        settings->cdoffset > INT_MAX || settings->sharefree > 2047 ||
        !memchr(settings->tap, '\0', sizeof settings->tap) || strpbrk(settings->tap, "\r\n") ||
        !memchr(settings->netforward, '\0', sizeof settings->netforward) ||
        plat_net_nat_validate_forwards(settings->netforward) != 0 ||
        !memchr(settings->joystick, '\0', sizeof settings->joystick) ||
        plat_joystick_validate(settings->joystick) != 0 ||
        !memchr(settings->floppy, '\0', sizeof settings->floppy) || strpbrk(settings->floppy, "\r\n") ||
        !memchr(settings->cdide, '\0', sizeof settings->cdide) || strpbrk(settings->cdide, "\r\n") ||
        !memchr(settings->share, '\0', sizeof settings->share) || strpbrk(settings->share, "\r\n"))
        return -1;
    const int length = snprintf(options, capacity,
        "\nram = %u\ncpu = %s\nbbvideo = %s\ns3 = %s\nvoodoo = %s\nvoodoo1tmu = %s\n"
        "net = %s\nnat = %s\ntap = \"%s\"\nnetforward = \"%s\"\njoystick = \"%s\"\n"
        "floppy = \"%s\"\ncdide = \"%s\"\ncdoffset = %u\nshare = \"%s\"\nsharefree = %u\n"
        "slowide = %s\nstoponpanic = %s\n",
        settings->ram_mb, settings->hobbit ? "hobbit" : settings->cpu_603e ? "603e" : "603",
        settings->bbvideo ? "yes" : "no",
        settings->s3 ? "yes" : "no",
        settings->voodoo_tmu_count ? "yes" : "no", settings->voodoo_tmu_count == 1 ? "yes" : "no",
        settings->net ? "yes" : "no", settings->nat ? "yes" : "no",
        settings->nat ? "" : settings->tap, settings->netforward, settings->joystick,
        settings->floppy, settings->cdide, settings->cdoffset, settings->share, settings->sharefree,
        settings->slowide ? "yes" : "no", settings->stoponpanic ? "yes" : "no");
    if (length < 0 || (size_t)length >= capacity) return -1;
    size_t used = (size_t)length;
    if (settings->boot != BEBOX_BOOT_DEFAULT) {
        if ((settings->boot != BEBOX_BOOT_DIRECT && settings->boot != BEBOX_BOOT_ROM) ||
            !memchr(settings->rom, 0, sizeof settings->rom) || strpbrk(settings->rom, "\r\n") ||
            !memchr(settings->romdump, 0, sizeof settings->romdump) || strpbrk(settings->romdump, "\r\n"))
            return -1;
        const int direct = settings->boot == BEBOX_BOOT_DIRECT;
        const int boot_length = snprintf(options + used, capacity - used,
            "hle = %s\nrom = \"%s\"\nromdump = \"%s\"\nboot_disk_only = %s\n",
            direct ? "yes" : "no", direct ? "" : settings->rom, direct ? "" : settings->romdump,
            settings->boot_disk_only ? "yes" : "no");
        if (boot_length < 0 || (size_t)boot_length >= capacity - used) return -1;
        used += (size_t)boot_length;
    }
    for (unsigned i = 0; i < sizeof settings->hd / sizeof settings->hd[0]; ++i)
        if (append_path_setting(options, capacity, &used, "hd", i,
                                settings->hd[i], sizeof settings->hd[i]) != 0) return -1;
    for (unsigned i = 0; i < sizeof settings->scsi / sizeof settings->scsi[0]; ++i)
        if (append_path_setting(options, capacity, &used, "scsi", i,
                                settings->scsi[i], sizeof settings->scsi[i]) != 0) return -1;
    for (unsigned i = 0; i < 4; ++i) {
        const char *spec = settings->serial_port[i];
        if (!memchr(spec, '\0', sizeof settings->serial_port[i]) ||
            (*spec && strcmp(spec, "off") != 0 && plat_serial_validate(spec) != 0) ||
            append_path_setting(options, capacity, &used, "serial", i + 1,
                                spec, sizeof settings->serial_port[i]) != 0) return -1;
    }
    return (int)used;
}

int bebox_setup_save_settings(const char *config, const bebox_hardware_settings *hardware,
                              const bebox_live_settings *runtime)
{
    if (!hardware && !runtime) return 0;
    char options[sizeof(bebox_hardware_settings) + 1024];
    int used = 0;
    if (hardware) {
        used = format_hardware_settings(options, sizeof options, hardware);
        if (used < 0) return -1;
    }
    if (runtime) {
        if (runtime->volume < 0 || runtime->volume > 100) return -1;
        const size_t capacity = sizeof options - (size_t)used;
        const int length = snprintf(options + used, capacity, "fast = %s\nnosound = %s\nvolume = %d\n",
                                     runtime->fast ? "yes" : "no", runtime->sound ? "no" : "yes", runtime->volume);
        if (length < 0 || (size_t)length >= capacity) return -1;
    }
    return save_config(config, options);
}

int bebox_setup_save_hardware_settings(const char *config, const bebox_hardware_settings *settings)
{
    return bebox_setup_save_settings(config, settings, NULL);
}

static int load_settings(const char *config, const char *pending, bebox_hardware_settings *hardware,
                          bebox_live_settings *runtime)
{
    bebox_cfg cfg;
    bebox_cfg_init(&cfg);
    if (bebox_cfg_parse_file(&cfg, config) != 0) return -1;
    if (pending && bebox_cfg_parse_file(&cfg, pending) != 0 && cfg.err_kind != BEBEX_CFG_ERR_MISSING) return -1;
    *hardware = (bebox_hardware_settings){
        .ram_mb = (unsigned)cfg.ram_mb, .cpu_603e = cfg.cpu_603e,
        .hobbit = cfg.hobbit,
        .bbvideo = cfg.bbvideo, .s3 = cfg.s3,
        .voodoo_tmu_count = cfg.voodoo1tmu ? 1 : cfg.voodoo ? 2 : 0,
        .net = cfg.net || cfg.tap[0] || cfg.nat, .nat = cfg.nat,
        .cdoffset = cfg.cdoffset > 0 ? (unsigned)cfg.cdoffset : 0,
        .sharefree = cfg.sharefree > 0 && cfg.sharefree <= 2047 ? (unsigned)cfg.sharefree : 0,
        .slowide = cfg.slowide, .stoponpanic = cfg.stoponpanic,
        .boot = !cfg.hle && (*cfg.rom || *cfg.romdump) ? BEBOX_BOOT_ROM : BEBOX_BOOT_DIRECT,
        .boot_disk_only = cfg.boot_disk_only,
    };
    memcpy(hardware->hd, cfg.hd, sizeof hardware->hd);
    memcpy(hardware->scsi, cfg.scsi, sizeof hardware->scsi);
    memcpy(hardware->tap, cfg.tap, sizeof hardware->tap);
    memcpy(hardware->netforward, cfg.netforward, sizeof hardware->netforward);
    memcpy(hardware->joystick, cfg.joystick, sizeof hardware->joystick);
    memcpy(hardware->serial_port, cfg.serial_port, sizeof hardware->serial_port);
    memcpy(hardware->cdide, cfg.cdide, sizeof hardware->cdide);
    memcpy(hardware->floppy, cfg.floppy, sizeof hardware->floppy);
    memcpy(hardware->share, cfg.share, sizeof hardware->share);
    memcpy(hardware->rom, cfg.rom, sizeof hardware->rom);
    memcpy(hardware->romdump, cfg.romdump, sizeof hardware->romdump);
    *runtime = (bebox_live_settings){.fast = cfg.fast, .sound = !cfg.nosound,
                                    .volume = cfg.volume < 0 ? 0 : cfg.volume > 100 ? 100 : cfg.volume};
    return 0;
}

int bebox_setup_load_settings(const char *config, bebox_hardware_settings *hardware,
                              bebox_live_settings *runtime)
{
    return load_settings(config, NULL, hardware, runtime);
}

int bebox_setup_pending_path(const char *config, char *path, size_t size)
{
    const int length = snprintf(path, size, "%s.pending", config);
    return length < 0 || (size_t)length >= size ? -1 : 0;
}

int bebox_setup_load_draft(const char *config, bebox_hardware_settings *hardware,
                          bebox_live_settings *runtime)
{
    char pending[PATH_MAX];
    if (bebox_setup_pending_path(config, pending, sizeof pending) != 0) return -1;
    return load_settings(config, pending, hardware, runtime);
}

int bebox_setup_stage_settings(const char *config, const bebox_hardware_settings *hardware)
{
    char pending[PATH_MAX], options[sizeof *hardware + 1024];
    if (bebox_setup_pending_path(config, pending, sizeof pending) != 0 ||
        format_hardware_settings(options, sizeof options, hardware) < 0) return -1;
    return write_config(pending, NULL, options);
}

int bebox_setup_finish_pending(const char *config, int keep_changes)
{
    char path[PATH_MAX];
    if (bebox_setup_pending_path(config, path, sizeof path) != 0) return -1;
    if (keep_changes) {
        FILE *pending = fopen(path, "rb");
        if (!pending) return -1;
        char *settings = NULL;
        size_t capacity = 0;
        const ssize_t length = getdelim(&settings, &capacity, '\0', pending);
        const int complete = length > 0 && feof(pending) && !ferror(pending);
        fclose(pending);
        const int result = complete ? save_config(config, settings) : -1;
        free(settings);
        if (result != 0) return -1;
    }
    return unlink(path);
}
