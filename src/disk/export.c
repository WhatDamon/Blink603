#include "disk/export.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int same_file(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

static int source_track_matches(const struct stat *destination, FILE *track)
{
    struct stat source;
    return fstat(fileno(track), &source) != 0 || same_file(destination, &source);
}

static int check_destination(const char *destination, const bebox_disk *disk,
                             const char *image, struct stat *info)
{
    if (lstat(destination, info) != 0) return errno == ENOENT ? 0 : -1;
    if (!S_ISREG(info->st_mode)) return -1;
    struct stat manifest;
    if (stat(image, &manifest) != 0 || same_file(info, &manifest) ||
        source_track_matches(info, disk->fh))
        return -1;
    for (unsigned i = 0; i < bebox_disk_cd_file_count(disk); ++i) {
        void *track;
        if (bebox_disk_cd_file_at(disk, i, NULL, &track) != 0 ||
            source_track_matches(info, track))
            return -1;
    }
    return 0;
}

int bebox_disk_export_open(bebox_disk_export *output, const bebox_disk *disk,
                           const char *image, const char *destination)
{
    struct stat info = {0};
    if (!*destination ||
        (!realpath(destination, output->destination) &&
         (errno != ENOENT || snprintf(output->destination, sizeof output->destination,
                                      "%s", destination) >= (int)sizeof output->destination)) ||
        check_destination(output->destination, disk, image, &info) != 0)
        return -1;

    const char *slash = strrchr(output->destination, '/');
    const int directory_length = slash ? (int)(slash - output->destination + 1) : 0;
    const int length = snprintf(output->temporary, sizeof output->temporary,
                                "%.*s.blink603-export.XXXXXX", directory_length, output->destination);
    if (length < 0 || (size_t)length >= sizeof output->temporary) return -1;
    const int fd = mkstemp(output->temporary);
    if (fd < 0) return -1;
    if (!info.st_mode || fchmod(fd, info.st_mode & 0777) == 0) {
        output->file = fdopen(fd, "wb");
        if (output->file) return 0;
    }
    close(fd);
    unlink(output->temporary);
    return -1;
}

int bebox_disk_export_close(bebox_disk_export *output, const bebox_disk *disk,
                            const char *image, int complete)
{
    struct stat info;
    const int closed = fclose(output->file) == 0;
    if (complete && closed &&
        check_destination(output->destination, disk, image, &info) == 0 &&
        rename(output->temporary, output->destination) == 0)
        return 0;
    unlink(output->temporary);
    return -1;
}
