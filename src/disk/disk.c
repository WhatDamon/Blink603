#include "disk/disk.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

/* Default CHS geometry for hard disks. */
#define DISK_HEADS      16
#define DISK_SECTORS    63
#define DISK_CYL_MAX    0x3fff

typedef struct {
    char *path;
    FILE *file;
    uint64_t size;
} cd_file;

struct bebox_cd_layout {
    cd_file files[BEBOX_CD_MAX_TRACKS];
    bebox_cd_track tracks[BEBOX_CD_MAX_TRACKS];
    unsigned file_count, track_count, first_data;
    uint32_t leadout, cooked_blocks;
};

static const char *path_ext(const char *path)
{
    if (!path) return NULL;
    const char *dot = strrchr(path, '.');
    if (!dot) return NULL;
    /* Only dots in the final path component introduce an extension. */
    const char *slash = strrchr(path, '/');
    if (slash && dot < slash) return NULL;
    return dot + 1;
}

static int ext_is(const char *path, const char *want)
{
    const char *e = path_ext(path);
    if (!e) return 0;
    return strcasecmp(e, want) == 0;
}

int bebox_path_is_cd(const char *path)
{
    if (!path) return 0;
    return ext_is(path, "iso") || ext_is(path, "cue");
}

int64_t bebox_cue_msf_to_sector(const char *msf)
{
    if (!msf) return -1;
    int m = 0, s = 0, f = 0;
    if (sscanf(msf, "%d:%d:%d", &m, &s, &f) != 3) return -1;
    if (m < 0 || s < 0 || f < 0) return -1;
    return ((int64_t)m * 60 + s) * 75 + f;
}

int bebox_cue_data_offset(bebox_cue_mode mode)
{
    switch (mode) {
    case BEBOX_CUE_MODE1_2352: return 16;
    case BEBOX_CUE_MODE2_2352: return 24;
    case BEBOX_CUE_MODE2_2336: return 8;
    case BEBOX_CUE_MODE1_2048: return 0;
    default:                   return -1;
    }
}

static char *skip_ws(char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    return s;
}

static uint32_t cd_sector_bytes(bebox_cue_mode mode)
{
    switch (mode) {
    case BEBOX_CUE_MODE1_2048: return 2048;
    case BEBOX_CUE_MODE2_2336: return 2336;
    default:                  return 2352;
    }
}

int bebox_cue_parse(const char *text, bebox_cue_mode *mode,
                    uint64_t *start_sector, char *ref_path, size_t ref_len)
{
    if (!text) return -1;

    bebox_cue_mode cur_track_mode = BEBOX_CUE_MODE_UNKNOWN;
    int             have_index    = 0;
    int64_t         first_index   = -1;
    bebox_cue_mode  first_mode    = BEBOX_CUE_MODE_UNKNOWN;
    char            first_ref[1024] = {0};
    char            file_ref[1024];
    file_ref[0] = '\0';

    size_t tl = strlen(text);
    char *work = malloc(tl + 1);
    if (!work) return -1;
    memcpy(work, text, tl + 1);

    char *line = work;
    while (line && *line) {
        char *eol = strchr(line, '\n');
        if (eol) *eol = '\0';

        char *s = skip_ws(line);

        /* FILE "name" [BINARY] */
        if (strncasecmp(s, "FILE", 4) == 0 && isspace((unsigned char)s[4])) {
            const char *p = skip_ws(s + 4);
            const char *end;
            file_ref[0] = '\0';
            cur_track_mode = BEBOX_CUE_MODE_UNKNOWN;
            if (*p == '"') {
                end = strchr(++p, '"');
            } else {
                end = p;
                while (*end && !isspace((unsigned char)*end)) ++end;
            }
            if (end && end > p && (size_t)(end - p) < sizeof file_ref) {
                const size_t length = (size_t)(end - p);
                memcpy(file_ref, p, length);
                file_ref[length] = '\0';
            }
        }
        /* TRACK nn <type> */
        else if (strncasecmp(s, "TRACK", 5) == 0 &&
                 isspace((unsigned char)s[5])) {
            char *p = skip_ws(s + 5);
            while (*p && isdigit((unsigned char)*p)) p++;
            p = skip_ws(p);

            if (strncasecmp(p, "MODE1/2352", 10) == 0)
                cur_track_mode = BEBOX_CUE_MODE1_2352;
            else if (strncasecmp(p, "MODE2/2352", 10) == 0)
                cur_track_mode = BEBOX_CUE_MODE2_2352;
            else if (strncasecmp(p, "MODE2/2336", 10) == 0)
                cur_track_mode = BEBOX_CUE_MODE2_2336;
            else if (strncasecmp(p, "MODE1/2048", 10) == 0)
                cur_track_mode = BEBOX_CUE_MODE1_2048;
            else
                cur_track_mode = BEBOX_CUE_MODE_UNKNOWN;
        }
        /* INDEX nn mm:ss:ff */
        else if (strncasecmp(s, "INDEX", 5) == 0 &&
                 isspace((unsigned char)s[5])) {
            char *p = skip_ws(s + 5);
            int idx = (int)strtol(p, &p, 10);
            p = skip_ws(p);
            int64_t sec = bebox_cue_msf_to_sector(p);

            /* Use the first INDEX 01 on a recognized data track, skipping audio tracks. */
            if (idx == 1 && sec >= 0 && !have_index &&
                cur_track_mode != BEBOX_CUE_MODE_UNKNOWN) {
                have_index    = 1;
                first_index   = sec;
                first_mode    = cur_track_mode;
                memcpy(first_ref, file_ref, strlen(file_ref) + 1);
            }
        }

        line = eol ? eol + 1 : NULL;
    }

    free(work);

    if (!have_index || !first_ref[0]) return -1;

    if (mode)         *mode = first_mode;
    if (start_sector) *start_sector = (uint64_t)first_index;
    if (ref_path && ref_len) {
        snprintf(ref_path, ref_len, "%s", first_ref);
    }
    return 0;
}

static int file_size(void *fh, uint64_t *out)
{
    FILE *f = fh;
    off_t cur = ftello(f);
    if (cur < 0) return -1;
    if (fseeko(f, 0, SEEK_END) != 0) return -1;
    off_t end = ftello(f);
    if (fseeko(f, cur, SEEK_SET) != 0) return -1;
    if (end < 0) return -1;
    *out = (uint64_t)end;
    return 0;
}

static void compute_geometry(bebox_disk *d)
{
    d->heads   = DISK_HEADS;
    d->sectors = DISK_SECTORS;

    uint64_t cyl = d->blocks / ((uint64_t)DISK_HEADS * DISK_SECTORS);
    if (cyl < 1)              cyl = 1;
    if (cyl > DISK_CYL_MAX)   cyl = DISK_CYL_MAX;
    d->cylinders = (uint32_t)cyl;
}

static void set_err(bebox_disk *d, const char *what, const char *path)
{
    if (path)
        snprintf(d->err, sizeof(d->err), "%s %s", what, path);
    else
        snprintf(d->err, sizeof(d->err), "%s", what);
}

static int cue_ref_path(const char *cue, const char *ref, char *path, size_t capacity)
{
    const char *base = ref[0] == '/' ? NULL : strrchr(cue, '/');
    const size_t prefix = base ? (size_t)(base - cue) + 1 : 0;
    const size_t length = strlen(ref);
    if (prefix >= capacity || length >= capacity - prefix) return -1;
    memcpy(path, cue, prefix);
    memcpy(path + prefix, ref, length + 1);
    return 0;
}

static void close_cd_layout(bebox_cd_layout *layout)
{
    for (unsigned i = 0; i < layout->file_count; ++i) {
        cd_file *file = &layout->files[i];
        if (file->file) fclose(file->file);
        free(file->path);
    }
    free(layout);
}

typedef struct {
    uint32_t number, file_index;
    bebox_cue_mode mode;
    uint32_t control;
    int64_t index0, index1, pregap, postgap;
} cue_track;

typedef struct {
    const char *refs[BEBOX_CD_MAX_TRACKS]; /* Borrowed from mutable CUE text. */
    cue_track tracks[BEBOX_CD_MAX_TRACKS];
    unsigned file_count, track_count;
} cue_sheet;

static bebox_cue_mode cue_track_mode(const char *name)
{
    if (!name) return BEBOX_CUE_MODE_UNKNOWN;
    if (strcasecmp(name, "MODE1/2352") == 0) return BEBOX_CUE_MODE1_2352;
    if (strcasecmp(name, "MODE2/2352") == 0) return BEBOX_CUE_MODE2_2352;
    if (strcasecmp(name, "MODE2/2336") == 0) return BEBOX_CUE_MODE2_2336;
    if (strcasecmp(name, "MODE1/2048") == 0) return BEBOX_CUE_MODE1_2048;
    if (strcasecmp(name, "AUDIO") == 0) return BEBOX_CUE_AUDIO;
    return BEBOX_CUE_MODE_UNKNOWN;
}

static int cue_number(const char *word)
{
    if (!word || !isdigit((unsigned char)word[0])) return -1;
    char *end;
    long n = strtol(word, &end, 10);
    return *end || n > BEBOX_CD_MAX_TRACKS ? -1 : (int)n;
}

static int64_t cue_frames(const char *word)
{
    if (!word) return -1;
    const unsigned limit[] = {UINT32_MAX / 4500, 59, 74};
    const char separator[] = {':', ':', '\0'};
    unsigned value[3];
    for (unsigned i = 0; i < 3; ++i) {
        if (!isdigit((unsigned char)*word)) return -1;
        char *end;
        const unsigned long n = strtoul(word, &end, 10);
        if (*end != separator[i] || n > limit[i]) return -1;
        value[i] = (unsigned)n;
        word = end + 1;
    }
    return ((int64_t)value[0] * 60 + value[1]) * 75 + value[2];
}

/* The legacy parser remains the fallback for sheets without an unambiguous
 * disc layout. This parser only attaches a map for complete BINARY tracks. */
static int parse_cue_sheet(char *text, cue_sheet *sheet)
{
    static const char whitespace[] = " \t\r\v\f";
    cue_track *track = NULL;
    unsigned last_number = 0;
    char *lines, *words;
    for (char *line = strtok_r(text, "\n", &lines); line; line = strtok_r(NULL, "\n", &lines)) {
        char *keyword = strtok_r(line, whitespace, &words);
        if (!keyword) continue;
        if (strcasecmp(keyword, "FILE") == 0) {
            if (sheet->file_count == BEBOX_CD_MAX_TRACKS || (sheet->file_count && !track))
                return -1;
            char *ref = skip_ws(words);
            if (*ref == '"') {
                char *end = strchr(++ref, '"');
                if (!end) return -1;
                *end = '\0';
                words = end + 1;
            } else {
                ref = strtok_r(NULL, whitespace, &words);
            }
            const char *type = strtok_r(NULL, whitespace, &words);
            if (!ref || !*ref || !type || strcasecmp(type, "BINARY") != 0) return -1;
            sheet->refs[sheet->file_count++] = ref;
            track = NULL;
        } else if (strcasecmp(keyword, "TRACK") == 0) {
            if (!sheet->file_count || sheet->track_count == BEBOX_CD_MAX_TRACKS) return -1;
            const int number = cue_number(strtok_r(NULL, whitespace, &words));
            const bebox_cue_mode mode = cue_track_mode(strtok_r(NULL, whitespace, &words));
            if (number < 1 || (unsigned)number <= last_number || mode == BEBOX_CUE_MODE_UNKNOWN)
                return -1;
            track = &sheet->tracks[sheet->track_count++];
            *track = (cue_track){.number = (unsigned)number, .mode = mode,
                                 .file_index = sheet->file_count - 1,
                                 .control = mode == BEBOX_CUE_AUDIO ? 0 : 4,
                                 .index0 = -1, .index1 = -1, .pregap = -1, .postgap = -1};
            last_number = (unsigned)number;
        } else if (strcasecmp(keyword, "INDEX") == 0) {
            if (!track) return -1;
            const int number = cue_number(strtok_r(NULL, whitespace, &words));
            const int64_t frames = cue_frames(strtok_r(NULL, whitespace, &words));
            if (number < 0 || frames < 0) return -1;
            if (number == 0) {
                if (track->index0 >= 0 || track->index1 >= 0) return -1;
                track->index0 = frames;
            } else if (number == 1) {
                if (track->index1 >= 0 || frames < track->index0) return -1;
                track->index1 = frames;
            }
        } else if (strcasecmp(keyword, "PREGAP") == 0 || strcasecmp(keyword, "POSTGAP") == 0) {
            if (!track) return -1;
            int64_t *gap = strcasecmp(keyword, "PREGAP") == 0 ? &track->pregap : &track->postgap;
            if (*gap >= 0) return -1;
            *gap = cue_frames(strtok_r(NULL, whitespace, &words));
            if (*gap < 0) return -1;
        } else if (track && strcasecmp(keyword, "FLAGS") == 0) {
            for (const char *flag = strtok_r(NULL, whitespace, &words); flag;
                 flag = strtok_r(NULL, whitespace, &words)) {
                if (strcasecmp(flag, "DCP") == 0) track->control |= 2;
                if (strcasecmp(flag, "PRE") == 0) track->control |= 1;
                if (strcasecmp(flag, "4CH") == 0) track->control |= 8;
            }
        }
    }
    if (!track || sheet->track_count < 2) return -1;
    for (unsigned i = 0; i < sheet->track_count; ++i) {
        const cue_track *current = &sheet->tracks[i];
        if (current->index1 < 0) return -1;
        if (i && current->file_index == sheet->tracks[i - 1].file_index) {
            const int64_t start = current->index0 < 0 ? current->index1 : current->index0;
            if (start <= sheet->tracks[i - 1].index1) return -1;
        }
    }
    return 0;
}

static int layout_cue(bebox_cd_layout *layout, const cue_sheet *sheet)
{
    uint64_t disc_position = 0, file_position = 0;
    layout->track_count = sheet->track_count;
    layout->first_data = layout->track_count;
    for (unsigned i = 0; i < sheet->track_count; ++i) {
        const cue_track *current = &sheet->tracks[i];
        const cue_track *next = i + 1 < sheet->track_count ? current + 1 : NULL;
        const uint64_t file_size_bytes = layout->files[current->file_index].size;
        const uint32_t stride = cd_sector_bytes(current->mode);
        const uint64_t stored_gap = current->index0 >= 0 ? current->index1 - current->index0 : 0;
        const uint64_t pregap = current->pregap >= 0 ? current->pregap : 0;
        const uint64_t postgap = current->postgap >= 0 ? current->postgap : 0;

        if (i == 0 || current->file_index != sheet->tracks[i - 1].file_index)
            file_position = ((uint64_t)current->index1 - stored_gap) * stride;
        file_position += stored_gap * stride;
        if (file_position > file_size_bytes) return -1;
        uint64_t blocks = (file_size_bytes - file_position) / stride;
        if (next && next->file_index == current->file_index) {
            const int64_t next_start = next->index0 < 0 ? next->index1 : next->index0;
            const uint64_t extent = (uint64_t)(next_start - current->index1);
            if (extent > blocks) return -1;
            blocks = extent;
        }

        /* The initial pregap is before LBA zero. Later gaps take up disc
         * sectors, including INDEX 00 sectors physically stored in a BIN. */
        if (i) disc_position += stored_gap + pregap;
        if (!blocks || disc_position + blocks + postgap > UINT32_MAX) return -1;
        bebox_cd_track *track = &layout->tracks[i];
        *track = (bebox_cd_track){.number = current->number, .control = current->control,
                                  .mode = current->mode, .file_index = current->file_index,
                                  .lba = (uint32_t)disc_position, .blocks = (uint32_t)blocks,
                                  .file_offset = file_position, .sector_bytes = stride,
                                  .data_offset = bebox_cue_data_offset(current->mode)};
        if (track->data_offset >= 0 && layout->first_data == layout->track_count)
            layout->first_data = i;
        file_position += blocks * stride;
        disc_position += blocks + postgap;
    }
    if (layout->first_data == layout->track_count) return -1;
    layout->leadout = (uint32_t)disc_position;

    /* Include contiguous tracks of the same format across BIN files. Within
     * a file, keep the cooked address space contiguous in the stored bytes. */
    const bebox_cd_track *first = &layout->tracks[layout->first_data];
    layout->cooked_blocks = first->blocks;
    for (unsigned i = layout->first_data + 1; i < layout->track_count; ++i) {
        const bebox_cd_track *previous = &layout->tracks[i - 1];
        const bebox_cd_track *track = &layout->tracks[i];
        if (track->mode != first->mode) break;
        if (track->file_index == previous->file_index) {
            const uint64_t end = previous->file_offset + (uint64_t)previous->blocks * previous->sector_bytes;
            if (track->file_offset != end) break;
        } else if (track->lba != previous->lba + previous->blocks) {
            break;
        }
        layout->cooked_blocks += track->blocks;
    }
    return 0;
}

static const bebox_disk **retained_writer(int fd, bebox_disk_reuse *reuse)
{
    struct stat opened;
    if (!reuse || fstat(fd, &opened) != 0) return NULL;
    for (size_t i = 0; i < reuse->count; ++i) {
        const bebox_disk *disk = reuse->disks[i];
        struct stat retained;
        if (bebox_disk_writable(disk) && disk->fh &&
            fstat(fileno(disk->fh), &retained) == 0 &&
            opened.st_dev == retained.st_dev && opened.st_ino == retained.st_ino)
            return &reuse->disks[i];
    }
    return NULL;
}

static int open_plain(bebox_disk *d, const char *path, int read_only, bebox_disk_reuse *reuse)
{
    int fd = read_only ? -1 : open(path, O_RDWR | O_CLOEXEC);
    const bebox_disk **borrowed = NULL;
    if (fd < 0) {
        fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) return -1;
        read_only = 1;
    } else if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        const int busy = errno == EWOULDBLOCK;
        if (busy) borrowed = retained_writer(fd, reuse);
        close(fd);
        if (!borrowed) {
            d->in_use = busy;
            return -1;
        }
        fd = fcntl(fileno((*borrowed)->fh), F_DUPFD_CLOEXEC, 0);
        if (fd < 0) return -1;
    }

    FILE *f = fdopen(fd, read_only ? "rb" : "r+b");
    if (!f) {
        close(fd);
        return -1;
    }
    uint64_t size = 0;
    if (file_size(f, &size) != 0) {
        fclose(f);
        return -1;
    }
    if (borrowed) *borrowed = NULL;
    d->read_only = read_only;

    d->fh         = f;
    d->size_bytes = size;
    d->block_size = 512;
    d->blocks     = size / 512;
    d->kind       = BEBOX_MEDIA_DISK;
    d->cue_mode   = BEBOX_CUE_MODE_UNKNOWN;
    d->sector_bytes = 512;

    compute_geometry(d);
    return 0;
}

static void init_cue_view(bebox_disk *d, FILE *file, uint64_t size,
                          bebox_cue_mode mode, uint64_t start, uint64_t blocks)
{
    d->fh           = file;
    d->size_bytes   = size;
    d->kind         = BEBOX_MEDIA_CDROM;
    d->read_only    = 1;
    d->block_size   = 2048;
    d->data_offset  = (uint32_t)bebox_cue_data_offset(mode);
    d->cue_mode     = mode;
    d->sector_bytes = cd_sector_bytes(mode);
    d->track_start  = start;
    d->blocks       = blocks;
    compute_geometry(d);
}

static FILE *open_optical_file(const char *path)
{
    const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return NULL;

    struct stat info;
    if (fstat(fd, &info) == 0) {
        if (S_ISREG(info.st_mode)) {
            FILE *file = fdopen(fd, "rb");
            if (file) return file;
        } else {
            errno = EINVAL;
        }
    }
    const int error = errno;
    close(fd);
    errno = error;
    return NULL;
}

static FILE *open_cue_file(bebox_disk *d, const char *cue, const char *ref,
                           char *resolved, size_t capacity)
{
    FILE *file = NULL;
    if (cue_ref_path(cue, ref, resolved, capacity) == 0) {
        file = open_optical_file(resolved);
        /* A moved image can carry the original host's absolute BIN path. */
        if (!file && ref[0] == '/' && (errno == ENOENT || errno == ENOTDIR)) {
            const char *name = strrchr(ref, '/') + 1;
            if (*name && cue_ref_path(cue, name, resolved, capacity) == 0)
                file = open_optical_file(resolved);
        }
    }
    if (!file) {
        d->err_cue_ref = 1;
        set_err(d, "cd: cannot open", ref);
    }
    return file;
}

/* 1 attaches the layout, 0 requests the legacy fallback, -1 is an I/O error. */
static int open_cue_layout(bebox_disk *d, const char *path, char *text)
{
    cue_sheet sheet = {0};
    if (parse_cue_sheet(text, &sheet) != 0) return 0;
    bebox_cd_layout *layout = calloc(1, sizeof *layout);
    if (!layout) return -1;

    layout->file_count = sheet.file_count;
    for (unsigned i = 0; i < layout->file_count; ++i) {
        cd_file *file = &layout->files[i];
        char resolved[1024];
        file->file = open_cue_file(d, path, sheet.refs[i], resolved, sizeof resolved);
        if (file->file) file->path = strdup(resolved);
        if (!file->path || file_size(file->file, &file->size) != 0) {
            close_cd_layout(layout);
            return -1;
        }
    }
    if (layout_cue(layout, &sheet) != 0) {
        close_cd_layout(layout);
        return 0;
    }
    const bebox_cd_track *track = &layout->tracks[layout->first_data];
    const cd_file *file = &layout->files[track->file_index];
    d->cd_layout = layout;
    init_cue_view(d, file->file, file->size, track->mode,
                  (uint64_t)sheet.tracks[layout->first_data].index1, layout->cooked_blocks);
    return 1;
}

static int open_cue(bebox_disk *d, const char *path)
{
    FILE *cf = open_optical_file(path);
    if (!cf) return -1;

    size_t cap = 65536, n = 0;
    char *text = malloc(cap);
    if (!text) { fclose(cf); return -1; }

    for (;;) {
        if (n + 4096 >= cap) {
            if (cap > SIZE_MAX / 2) { free(text); fclose(cf); return -1; }
            char *big = realloc(text, cap * 2);
            if (!big) { free(text); fclose(cf); return -1; }
            text = big; cap *= 2;
        }
        size_t got = fread(text + n, 1, cap - n - 1, cf);
        n += got;
        if (got == 0) break;
    }
    text[n] = '\0';
    const int read_error = ferror(cf);
    fclose(cf);
    if (read_error) { free(text); return -1; }

    bebox_cue_mode mode;
    uint64_t       start = 0;
    char           ref[1024];
    int rc = bebox_cue_parse(text, &mode, &start, ref, sizeof(ref));
    if (rc == 0) rc = open_cue_layout(d, path, text);
    else d->err_cue_no_track = 1;
    free(text);

    /* Keep enough error detail for the caller to emit the CUE-specific message
     * before the generic SCSI failure. Failure to open the CUE itself only
     * needs the SCSI message. */
    if (rc != 0) return rc < 0 ? -1 : 0;

    /* Relative references start in the directory containing the cue sheet. */
    char refpath[1024];
    FILE *bf = open_cue_file(d, path, ref, refpath, sizeof refpath);
    if (!bf) return -1;

    uint64_t bsize = 0;
    if (file_size(bf, &bsize) != 0) { fclose(bf); return -1; }

    const uint64_t sectors = bsize / cd_sector_bytes(mode);
    init_cue_view(d, bf, bsize, mode, start, sectors > start ? sectors - start : 0);
    return 0;
}

static int open_iso(bebox_disk *d, const char *path, int detect_raw)
{
    /* ISO and MODE1/2048 use the same block layout. */
    FILE *f = open_optical_file(path);
    if (!f) return -1;

    uint64_t size = 0;
    if (file_size(f, &size) != 0) { fclose(f); return -1; }

    /* Reject empty ISOs. Nonempty files smaller than a sector have zero blocks. */
    if (size == 0) { fclose(f); return -1; }

    d->fh           = f;
    d->size_bytes   = size;
    d->kind         = BEBOX_MEDIA_CDROM;
    d->read_only    = 1;
    d->block_size   = 2048;
    d->data_offset  = 0;
    d->cue_mode     = BEBOX_CUE_MODE1_2048;
    d->sector_bytes = 2048;
    if (detect_raw) {
        static const uint8_t sync[] = {0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0};
        uint8_t header[16];
        if (fseeko(f, 0, SEEK_SET) == 0 && fread(header, 1, sizeof header, f) == sizeof header &&
            memcmp(header, sync, sizeof sync) == 0) {
            const int mode2 = header[15] == 2;
            d->cue_mode = mode2 ? BEBOX_CUE_MODE2_2352 : BEBOX_CUE_MODE1_2352;
            d->sector_bytes = 2352;
            d->data_offset = mode2 ? 24 : 16;
        }
    }
    d->blocks = size / d->sector_bytes;

    compute_geometry(d);
    return 0;
}

static int disk_open(bebox_disk *d, const char *path, int read_only, bebox_disk_reuse *reuse)
{
    if (!d) return -1;
    memset(d, 0, sizeof(*d));
    d->kind = BEBOX_MEDIA_NONE;

    if (!path) {
        set_err(d, "no image given", NULL);
        return -1;
    }

    snprintf(d->path, sizeof(d->path), "%s", path);

    int rc;
    if (ext_is(path, "cue")) {
        rc = open_cue(d, path);
        if (rc != 0) {
            if (d->err_cue_no_track) {
                /* 'cd: no data track found in x.cue' */
                snprintf(d->err, sizeof(d->err),
                         "no data track found in %s", path);
            } else if (!d->err_cue_ref) {
                /* Keep the error from open_cue if the referenced file failed. */
                d->err_cue_ref = 2;
                set_err(d, "cannot open the CD image", path);
            }
        }
    } else if (ext_is(path, "iso")) {
        rc = open_iso(d, path, 0);
        if (rc != 0) set_err(d, "cannot open", path);
    } else {
        rc = open_plain(d, path, read_only, reuse);
        if (rc != 0)
            set_err(d, d->in_use ? "disk image is already in use:" : "cannot open", path);
    }

    if (rc != 0) {
        bebox_disk_close(d);
        return -1;
    }
    return 0;
}

int bebox_disk_open(bebox_disk *d, const char *path)
{
    return disk_open(d, path, 0, NULL);
}

int bebox_disk_open_read_only(bebox_disk *d, const char *path)
{
    return disk_open(d, path, 1, NULL);
}

int bebox_disk_open_reusing(bebox_disk *d, const char *path, bebox_disk_reuse *reuse)
{
    return disk_open(d, path, 0, reuse);
}

int bebox_disk_open_cd(bebox_disk *d, const char *path)
{
    if (!d || !path) return -1;
    if (ext_is(path, "cue")) return bebox_disk_open(d, path);
    *d = (bebox_disk){0};
    snprintf(d->path, sizeof d->path, "%s", path);
    return open_iso(d, path, 1);
}

int bebox_disk_open_memory(bebox_disk *d, const char *name, const uint8_t *data, size_t size)
{
    if (!d || !data || !size || size % 512) return -1;
    *d = (bebox_disk){.kind = BEBOX_MEDIA_DISK, .read_only = 1, .memory = data,
                      .size_bytes = size, .blocks = size / 512,
                      .block_size = 512, .sector_bytes = 512};
    snprintf(d->path, sizeof d->path, "%s", name);
    compute_geometry(d);
    return 0;
}

int bebox_disk_open_writable_memory(bebox_disk *d, const char *name, uint8_t *data, size_t size)
{
    if (bebox_disk_open_memory(d, name, data, size) != 0) return -1;
    d->memory_write = data;
    d->read_only = 0;
    return 0;
}

void bebox_disk_close(bebox_disk *d)
{
    if (!d) return;
    if (d->cd_layout) close_cd_layout(d->cd_layout);
    else if (d->fh) fclose(d->fh);
    d->cd_layout = NULL;
    d->fh = NULL;
    d->memory = NULL;
    d->memory_write = NULL;
    d->kind = BEBOX_MEDIA_NONE;
}

int bebox_disk_writable(const bebox_disk *d)
{
    if (!d || (!d->fh && !d->memory_write)) return 0;
    if (d->kind != BEBOX_MEDIA_DISK) return 0;
    return d->read_only ? 0 : 1;
}

int bebox_disk_sync(const bebox_disk *d)
{
    if (!bebox_disk_writable(d) || !d->fh) return 0;
    FILE *file = d->fh;
    if (fflush(file) != 0) return -1;
    return fsync(fileno(file));
}

/* Clamp a write that crosses the end of the image. Reject writes starting
 * at or beyond the end so invalid guest writes surface as errors. */
int64_t bebox_disk_write(bebox_disk *d, uint64_t block, const void *buf, size_t len)
{
    if (!bebox_disk_writable(d) || !buf || !d->block_size || block > UINT64_MAX / d->block_size)
        return -1;

    uint64_t block_off = block * d->block_size;
    if (block_off >= d->size_bytes) return -1;

    if (len == 0) return 0;

    if (d->data_offset >= d->size_bytes - block_off) return -1;
    uint64_t pos = block_off + d->data_offset;
    if (len > d->size_bytes - pos)
        len = (size_t)(d->size_bytes - pos);

    if (d->memory_write) {
        uint8_t *destination = d->memory_write + pos;
        if (memcmp(destination, buf, len) != 0) {
            memmove(destination, buf, len);
            d->memory_changed = 1;
        }
        ++d->write_ops;
        return (int64_t)len;
    }

    FILE *f = d->fh;
    if (fseeko(f, (off_t)pos, SEEK_SET) != 0) return -1;

    size_t put = fwrite(buf, 1, len, f);
    if (put != len) return -1;

    /* Flush buffered writes so subsequent reads and guest restarts see them immediately. */
    if (fflush(f) != 0) return -1;
    ++d->write_ops;
    return (int64_t)put;
}

static unsigned cd_payload_size(const bebox_disk *d)
{
    return d->kind == BEBOX_MEDIA_CDROM && d->sector_bytes ? 2048 : 0;
}

uint64_t bebox_disk_logical_size(const bebox_disk *d)
{
    if (!d) return 0;
    const unsigned payload = cd_payload_size(d);
    uint64_t bytes;
    if (d->cd_layout) {
        bytes = (uint64_t)d->cd_layout->cooked_blocks * 2048;
    } else if (payload) {
        const uint64_t sectors = d->size_bytes / d->sector_bytes;
        if (d->track_start > sectors) return 0;
        bytes = (sectors - d->track_start) * payload;
    } else {
        if (d->data_offset > d->size_bytes) return 0;
        bytes = d->size_bytes - d->data_offset;
    }
    return bytes >= d->logical_offset ? bytes - d->logical_offset : 0;
}

int bebox_disk_set_ide_view(bebox_disk *d, uint64_t sector_offset)
{
    const uint64_t sectors = bebox_disk_logical_size(d) / 512;
    if (sector_offset >= sectors) return -1;
    d->logical_offset += sector_offset * 512;
    d->blocks = sectors - sector_offset;
    d->block_size = 512;
    d->read_only = 1;
    compute_geometry(d);
    return 0;
}

static int64_t read_cooked(FILE *file, uint64_t base, uint32_t stride, uint32_t payload_offset,
                           uint64_t offset, void *buf, size_t len)
{
    if (stride == 2048) {
        if (fseeko(file, (off_t)(base + offset), SEEK_SET) != 0) return -1;
        const size_t got = fread(buf, 1, len, file);
        return got || !len ? (int64_t)got : -1;
    }

    uint8_t *out = buf;
    size_t done = 0;
    while (done < len) {
        const unsigned within = (unsigned)(offset % 2048);
        const uint64_t pos = base + (offset / 2048) * stride + payload_offset + within;
        size_t count = 2048 - within;
        if (count > len - done) count = len - done;
        if (fseeko(file, (off_t)pos, SEEK_SET) != 0) break;
        const size_t got = fread(out + done, 1, count, file);
        done += got;
        offset += got;
        if (got != count) break;
    }
    return done || !len ? (int64_t)done : -1;
}

static int64_t read_cooked_layout(const bebox_cd_layout *layout, uint64_t offset,
                                  void *buf, size_t len)
{
    uint8_t *out = buf;
    size_t done = 0;
    for (unsigned i = layout->first_data; i < layout->track_count && done < len; ++i) {
        const bebox_cd_track *track = &layout->tracks[i];
        const uint64_t track_bytes = (uint64_t)track->blocks * 2048;
        if (offset >= track_bytes) {
            offset -= track_bytes;
            continue;
        }
        size_t count = len - done;
        if (count > track_bytes - offset) count = (size_t)(track_bytes - offset);
        const int64_t got = read_cooked(layout->files[track->file_index].file, track->file_offset,
                                       track->sector_bytes, (uint32_t)track->data_offset,
                                       offset, out + done, count);
        if (got < 0) break;
        done += (size_t)got;
        if (got != (int64_t)count) break;
        offset = 0;
    }
    return done || !len ? (int64_t)done : -1;
}

int64_t bebox_disk_read_at(bebox_disk *d, uint64_t offset, void *buf, size_t len)
{
    if (!d || (!d->fh && !d->memory) || !buf) return -1;
    const uint64_t available = bebox_disk_logical_size(d);
    if (offset >= available) return -1;
    if (len > available - offset) len = (size_t)(available - offset);
    offset += d->logical_offset;

    if (d->memory) {
        memcpy(buf, d->memory + offset + d->data_offset, len);
        return (int64_t)len;
    }
    if (d->cd_layout) return read_cooked_layout(d->cd_layout, offset, buf, len);
    if (cd_payload_size(d))
        return read_cooked(d->fh, d->track_start * d->sector_bytes, d->sector_bytes,
                           d->data_offset, offset, buf, len);
    const int fd = fileno(d->fh);
    uint8_t *out = buf;
    size_t done = 0;
    while (done < len) {
        const ssize_t got = pread(fd, out + done, len - done,
                                  (off_t)(offset + d->data_offset + done));
        if (got > 0) done += (size_t)got;
        else if (got == 0 || errno != EINTR) break;
    }
    return done || !len ? (int64_t)done : -1;
}

int64_t bebox_disk_read(bebox_disk *d, uint64_t block, void *buf, size_t len)
{
    if (!d || !d->block_size || block > UINT64_MAX / d->block_size) return -1;
    const int64_t got = bebox_disk_read_at(d, block * d->block_size, buf, len);
    if (got > 0) ++d->read_ops;
    return got;
}

unsigned bebox_disk_cd_track_count(const bebox_disk *d)
{
    return d && d->cd_layout ? d->cd_layout->track_count : 0;
}

const bebox_cd_track *bebox_disk_cd_track_at(const bebox_disk *d, unsigned index)
{
    return index < bebox_disk_cd_track_count(d) ? &d->cd_layout->tracks[index] : NULL;
}

unsigned bebox_disk_cd_file_count(const bebox_disk *d)
{
    return d && d->cd_layout ? d->cd_layout->file_count : 0;
}

int bebox_disk_cd_file_at(const bebox_disk *d, unsigned index, const char **path, void **fh)
{
    if (index >= bebox_disk_cd_file_count(d)) return -1;
    const cd_file *file = &d->cd_layout->files[index];
    if (path) *path = file->path;
    if (fh) *fh = file->file;
    return 0;
}

uint32_t bebox_disk_cd_leadout(const bebox_disk *d)
{
    return d && d->cd_layout ? d->cd_layout->leadout : 0;
}

static const bebox_cd_track *cd_track_for_lba(const bebox_cd_layout *layout, uint64_t lba)
{
    for (unsigned i = 0; i < layout->track_count; ++i) {
        const bebox_cd_track *track = &layout->tracks[i];
        if (lba < track->lba) break;
        if (lba - track->lba < track->blocks) return track;
    }
    return NULL;
}

int bebox_disk_cd_data_range(const bebox_disk *d, uint64_t lba, uint64_t blocks)
{
    if (!d || !d->cd_layout || lba > d->cd_layout->leadout ||
        blocks > d->cd_layout->leadout - lba) return 0;
    while (blocks) {
        const bebox_cd_track *track = cd_track_for_lba(d->cd_layout, lba);
        if (!track || track->data_offset < 0) return 0;
        const uint64_t run = track->blocks - (lba - track->lba);
        if (run >= blocks) return 1;
        lba += run;
        blocks -= run;
    }
    return 1;
}

int64_t bebox_disk_cd_read(bebox_disk *d, uint64_t lba, void *buf, size_t len)
{
    const uint64_t blocks = len ? (len - 1) / 2048 + 1 : 0;
    if (!buf || !bebox_disk_cd_data_range(d, lba, blocks)) return -1;
    uint8_t *out = buf;
    size_t done = 0;
    while (done < len) {
        const bebox_cd_track *track = cd_track_for_lba(d->cd_layout, lba);
        const uint64_t relative = lba - track->lba;
        const uint64_t track_bytes = (track->blocks - relative) * 2048;
        size_t count = len - done;
        if (track_bytes < count) count = (size_t)track_bytes;
        const int64_t got = read_cooked(d->cd_layout->files[track->file_index].file,
                                        track->file_offset, track->sector_bytes,
                                        (uint32_t)track->data_offset, relative * 2048, out + done, count);
        if (got != (int64_t)count) return -1;
        done += count;
        lba += count / 2048;
    }
    if (done) ++d->read_ops;
    return (int64_t)done;
}
