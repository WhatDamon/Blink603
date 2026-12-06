#include "config/guest_tools.h"
#include "guest_link.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define GUEST_TOOLS_ISO "Blink603-Guest-Tools.iso"

enum {
    ISO_BLOCK = 2048, ISO_FIRST_DESCRIPTOR = 16, ISO_LAST_DESCRIPTOR = 255,
    PIN_TIMESTAMP = 946684800,
    PIN_PATH_SIZE = sizeof BEBOX_GUEST_TOOLS_PIN_PREFIX + 64 + sizeof ".iso" - 1
};

/* SHA-256 as specified by FIPS 180-4. */
typedef struct {
    uint32_t state[8];
    uint64_t bytes;
    unsigned char block[64];
} sha256_context;

static const uint32_t sha256_round[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

static uint32_t big32(const unsigned char *data)
{
    return (uint32_t)data[0] << 24 | (uint32_t)data[1] << 16 |
           (uint32_t)data[2] << 8 | data[3];
}

static uint32_t little32(const unsigned char *data)
{
    return (uint32_t)data[3] << 24 | (uint32_t)data[2] << 16 |
           (uint32_t)data[1] << 8 | data[0];
}

static uint32_t rotate_right(uint32_t value, unsigned bits)
{
    return (value >> bits) | (value << (32 - bits));
}

static void sha256_compress(sha256_context *context)
{
    uint32_t words[64];
    for (unsigned i = 0; i < 16; ++i) words[i] = big32(context->block + i * 4);
    for (unsigned i = 16; i < 64; ++i) {
        const uint32_t x = words[i - 15], y = words[i - 2];
        const uint32_t first = rotate_right(x, 7) ^ rotate_right(x, 18) ^ (x >> 3);
        const uint32_t second = rotate_right(y, 17) ^ rotate_right(y, 19) ^ (y >> 10);
        words[i] = words[i - 16] + first + words[i - 7] + second;
    }
    uint32_t a = context->state[0], b = context->state[1], c = context->state[2], d = context->state[3];
    uint32_t e = context->state[4], f = context->state[5], g = context->state[6], h = context->state[7];
    for (unsigned i = 0; i < 64; ++i) {
        const uint32_t choose = (e & f) ^ (~e & g);
        const uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t sum1 = rotate_right(e, 6) ^ rotate_right(e, 11) ^ rotate_right(e, 25);
        const uint32_t sum0 = rotate_right(a, 2) ^ rotate_right(a, 13) ^ rotate_right(a, 22);
        const uint32_t first = h + sum1 + choose + sha256_round[i] + words[i];
        h = g;
        g = f;
        f = e;
        e = d + first;
        d = c;
        c = b;
        b = a;
        a = first + sum0 + majority;
    }
    const uint32_t state[] = {a, b, c, d, e, f, g, h};
    for (unsigned i = 0; i < 8; ++i) context->state[i] += state[i];
}

static void sha256_update(sha256_context *context, const unsigned char *data, size_t size)
{
    while (size) {
        const size_t offset = context->bytes % sizeof context->block;
        const size_t left = sizeof context->block - offset;
        const size_t count = size < left ? size : left;
        memcpy(context->block + offset, data, count);
        context->bytes += count;
        if (count == left) sha256_compress(context);
        data += count;
        size -= count;
    }
}

static void sha256_finish(sha256_context *context, char hex[65])
{
    const uint64_t bits = context->bytes * 8;
    const size_t offset = (size_t)(context->bytes % sizeof context->block);
    const size_t padding_size = (offset < 56 ? 56 : 120) - offset;
    const unsigned char padding[64] = {0x80};
    unsigned char length[8];
    for (unsigned i = 0; i < 8; ++i) length[i] = (unsigned char)(bits >> ((7 - i) * 8));
    sha256_update(context, padding, padding_size);
    sha256_update(context, length, sizeof length);
    for (unsigned i = 0; i < 8; ++i) snprintf(hex + i * 8, 9, "%08x", context->state[i]);
}

static int report_error(char *error, size_t size, const char *message)
{
    if (error && size) snprintf(error, size, "%s", message);
    return -1;
}

static int path_join(char *path, size_t capacity, const char *left, const char *right)
{
    const int length = snprintf(path, capacity, "%s/%s", left, right);
    return length >= 0 && (size_t)length < capacity ? 0 : -1;
}

static int app_tools_directory(char *path, size_t capacity)
{
    const char *home = getenv("HOME");
#if defined(__APPLE__)
    const char *suffix = "Library/Application Support/Blink603/GuestTools";
#else
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && xdg[0] == '/') return path_join(path, capacity, xdg, "blink603/guest-tools");
    const char *suffix = ".local/share/blink603/guest-tools";
#endif
    if (!home || home[0] != '/') return -1;
    return path_join(path, capacity, home, suffix);
}

static int ensure_directory(char *path)
{
    for (char *end = path + 1; ; ++end) {
        if (*end && *end != '/') continue;
        const char separator = *end;
        *end = 0;
        struct stat info;
        const int ok = mkdir(path, 0700) == 0 ||
                       (errno == EEXIST && stat(path, &info) == 0 && S_ISDIR(info.st_mode));
        *end = separator;
        if (!ok) return -1;
        if (!separator) return 0;
    }
}

static int open_regular(const char *path, struct stat *info)
{
    const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;
    if (fstat(fd, info) == 0 && S_ISREG(info->st_mode)) return fd;
    close(fd);
    errno = EINVAL;
    return -1;
}

static int read_exact(int file, void *data, size_t size, off_t offset)
{
    unsigned char *buffer = data;
    while (size) {
        const ssize_t count = pread(file, buffer, size, offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return -1;
        buffer += count;
        size -= (size_t)count;
        offset += count;
    }
    return 0;
}

static int valid_iso(int file, off_t size, char version[64])
{
    if (version) version[0] = 0;
    if (size < (ISO_FIRST_DESCRIPTOR + 2) * ISO_BLOCK || size % ISO_BLOCK)
        return 0;
    unsigned char descriptor[ISO_BLOCK];
    uint32_t volume_blocks = 0;
    for (unsigned sector = ISO_FIRST_DESCRIPTOR; sector <= ISO_LAST_DESCRIPTOR; ++sector) {
        if (read_exact(file, descriptor, sizeof descriptor, (off_t)sector * ISO_BLOCK) != 0 ||
            memcmp(descriptor + 1, "CD001\001", 6) != 0)
            return 0;
        if (descriptor[0] == 255) return sector < volume_blocks;
        if (descriptor[0] != 1) continue;

        static const char volume[] = "BLINK603_TOOLS";
        const uint32_t blocks = little32(descriptor + 80);
        const uint32_t root_block = little32(descriptor + 158);
        const uint32_t root_bytes = little32(descriptor + 166);
        if (volume_blocks || memcmp(descriptor + 40, volume, sizeof volume - 1) != 0 ||
            !blocks || blocks != big32(descriptor + 84) || blocks > (uint64_t)size / ISO_BLOCK ||
            memcmp(descriptor + 128, "\000\010\010\000", 4) != 0 ||
            descriptor[156] < 34 || !(descriptor[181] & 2) ||
            root_block <= sector || root_block >= blocks || root_block != big32(descriptor + 162) ||
            !root_bytes || root_bytes != big32(descriptor + 170) ||
            root_bytes > (uint64_t)(blocks - root_block) * ISO_BLOCK)
            return 0;
        /* hdiutil pads the identifier with zeroes and xorriso uses spaces. */
        for (unsigned i = 40 + sizeof volume - 1; i < 72; ++i)
            if (descriptor[i] != ' ' && descriptor[i] != 0) return 0;
        static const char prefix[] = BLINK603_GUEST_TOOLS_DISC_PREFIX;
        if (version && memcmp(descriptor + 574, prefix, sizeof prefix - 1) == 0) {
            const unsigned char *start = descriptor + 574 + sizeof prefix - 1;
            size_t length = 128 - (sizeof prefix - 1);
            while (length && (start[length - 1] == ' ' || !start[length - 1])) --length;
            if (guest_link_valid_version(start, length)) {
                memcpy(version, start, length);
                version[length] = 0;
            }
        }
        volume_blocks = blocks;
    }
    return 0;
}

int bebox_guest_tools_disc_version(const char *path, char version[64])
{
    struct stat info;
    const int file = open_regular(path, &info);
    if (file < 0) return -1;
    const int valid = valid_iso(file, info.st_size, version);
    close(file);
    return valid ? 0 : -1;
}

static int write_all(int file, const unsigned char *data, size_t size)
{
    while (size) {
        const ssize_t count = write(file, data, size);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return -1;
        data += count;
        size -= (size_t)count;
    }
    return 0;
}

/* Return 1 only for a missing source. Copy and hash the same byte stream. */
static int read_iso(const char *path, int copy, char hash[65])
{
    struct stat info;
    const int file = open_regular(path, &info);
    if (file < 0) return errno == ENOENT ? 1 : -1;
    sha256_context context = {
        .state = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                  0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}
    };
    int ok = valid_iso(file, info.st_size, NULL);
    unsigned char buffer[16384];
    while (ok && context.bytes < (uint64_t)info.st_size) {
        const uint64_t left = (uint64_t)info.st_size - context.bytes;
        const size_t request = left < sizeof buffer ? (size_t)left : sizeof buffer;
        const ssize_t count = read(file, buffer, request);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0 || (copy >= 0 && write_all(copy, buffer, (size_t)count) != 0)) {
            ok = 0;
        } else {
            sha256_update(&context, buffer, (size_t)count);
        }
    }
    struct stat after;
    if (ok && (fstat(file, &after) != 0 || after.st_size != info.st_size)) ok = 0;
    if (ok && copy >= 0) ok = valid_iso(copy, info.st_size, NULL);
    if (close(file) != 0 || !ok) return -1;
    sha256_finish(&context, hash);
    return 0;
}

static int valid_hash(const char *hash)
{
    return strnlen(hash, 65) == 64 && strspn(hash, "0123456789abcdef") == 64;
}

static int read_manifest(const char *path, bebox_guest_tools *tools)
{
    struct stat info;
    const int fd = open_regular(path, &info);
    if (fd < 0) return errno == ENOENT ? 1 : -1;
    char data[160];
    const int ok = info.st_size > 0 && (uintmax_t)info.st_size < sizeof data &&
                   read_exact(fd, data, (size_t)info.st_size, 0) == 0;
    close(fd);
    if (!ok || memchr(data, 0, (size_t)info.st_size))
        return -1;
    data[info.st_size] = 0;

    static const char version_key[] = "version=", sha_key[] = "sha256=";
    if (strncmp(data, version_key, sizeof version_key - 1) != 0) return -1;
    char *version = data + sizeof version_key - 1;
    char *newline = strchr(version, '\n');
    if (!newline || strncmp(newline + 1, sha_key, sizeof sha_key - 1) != 0) return -1;
    *newline = 0;
    char *hash = newline + sizeof sha_key;
    newline = strchr(hash, '\n');
    if (!newline || newline[1]) return -1;
    *newline = 0;

    const size_t version_length = strlen(version);
    if (!guest_link_valid_version((const unsigned char *)version, version_length) ||
        !valid_hash(hash))
        return -1;
    memcpy(tools->version, version, version_length + 1);
    strcpy(tools->sha256, hash);
    return 0;
}

static int find_bundled(const char *app_dir, const char *resource_path, bebox_guest_tools *tools)
{
    char directory[PATH_MAX], manifest[PATH_MAX], hash[65];
    *tools = (bebox_guest_tools){0};
    if (path_join(directory, sizeof directory, app_dir, resource_path) != 0 ||
        path_join(manifest, sizeof manifest, directory, "manifest.txt") != 0 ||
        path_join(tools->path, sizeof tools->path, directory, GUEST_TOOLS_ISO) != 0)
        return -1;
    const int result = read_manifest(manifest, tools);
    if (result != 0)
        return result == 1 && access(tools->path, F_OK) != 0 && errno == ENOENT ? 1 : -1;
    if (read_iso(tools->path, -1, hash) != 0 || strcmp(hash, tools->sha256) != 0) return -1;
    tools->bundled = 1;
    return 0;
}

int bebox_guest_tools_find(const char *app_dir, const char *pinned_path, bebox_guest_tools *tools,
                           char *error, size_t error_size)
{
    if (error && error_size) error[0] = 0;
    if (!tools) return report_error(error, error_size, "Could not load Guest Tools.");
    const char *expected = NULL;
    if (pinned_path) {
        if (!bebox_guest_tools_is_pinned_path(pinned_path))
            return report_error(error, error_size, "The checkpoint does not name a Guest Tools disc.");
        expected = pinned_path + sizeof BEBOX_GUEST_TOOLS_PIN_PREFIX - 1;
    }
    int invalid = 0;
    if (app_dir && app_dir[0] == '/') {
#if defined(__APPLE__)
        const char *const locations[] = {"../Resources/GuestTools"};
#else
        const char *const locations[] = {"share/blink603/guest-tools", "../share/blink603/guest-tools"};
#endif
        for (size_t i = 0; i < sizeof locations / sizeof *locations; ++i) {
            const int result = find_bundled(app_dir, locations[i], tools);
            if (result == 0 && (!expected || strncmp(tools->sha256, expected, 64) == 0)) return 0;
            invalid |= result < 0;
        }
    }

    char directory[PATH_MAX];
    *tools = (bebox_guest_tools){0};
    if (app_tools_directory(directory, sizeof directory) == 0 &&
        path_join(tools->path, sizeof tools->path, directory, GUEST_TOOLS_ISO) == 0) {
        const int result = read_iso(tools->path, -1, tools->sha256);
        if (result == 0 && (!expected || strncmp(tools->sha256, expected, 64) == 0)) {
            if (bebox_guest_tools_disc_version(tools->path, tools->version) != 0) return -1;
            return 0;
        }
        invalid |= result < 0;
    }
    *tools = (bebox_guest_tools){0};
    return invalid ? report_error(error, error_size, "The Guest Tools ISO failed verification.") : 1;
}

static int copy_iso(const char *source, const char *directory, const char *destination,
                    char digest[65], const char *expected, char *error, size_t error_size)
{
    char temporary[PATH_MAX];
    if (path_join(temporary, sizeof temporary, directory, ".guest-tools-XXXXXX") != 0)
        return report_error(error, error_size, "The Guest Tools path is too long.");
    const int output = mkstemp(temporary);
    if (output < 0) return report_error(error, error_size, "Could not create the Guest Tools copy.");

    const char *failure = NULL;
    if (read_iso(source, output, digest) != 0) {
        failure = "Could not read a valid BLINK603_TOOLS ISO.";
    } else if (expected && strcmp(expected, digest) != 0) {
        failure = "This ISO does not match the original Guest Tools disc.";
    } else if (expected) {
        /* Native checkpoints validate media timestamps. Keep this timestamp
         * stable when the image is restored from the same validated bytes. */
        static const struct timespec time[2] = {{PIN_TIMESTAMP, 0}, {PIN_TIMESTAMP, 0}};
        if (fchmod(output, 0400) != 0 || futimens(output, time) != 0)
            failure = "Could not make the Guest Tools copy read-only.";
    }
    if (!failure && !expected && fchmod(output, 0400) != 0)
        failure = "Could not make the Guest Tools copy read-only.";
    if (!failure && fsync(output) != 0) failure = "Could not save the Guest Tools copy.";
    if (close(output) != 0 && !failure) failure = "Could not close the Guest Tools copy.";
    if (!failure && rename(temporary, destination) == 0) return 0;
    unlink(temporary);
    return report_error(error, error_size, failure ? failure : "Could not publish the Guest Tools copy.");
}

int bebox_guest_tools_import(const char *path, bebox_guest_tools *tools,
                             char *error, size_t error_size)
{
    if (error && error_size) error[0] = 0;
    bebox_guest_tools imported = {0};
    char directory[PATH_MAX];
    if (!path || !tools || app_tools_directory(directory, sizeof directory) != 0 ||
        path_join(imported.path, sizeof imported.path, directory, GUEST_TOOLS_ISO) != 0 ||
        ensure_directory(directory) != 0)
        return report_error(error, error_size, "Could not open the Guest Tools folder.");
    if (copy_iso(path, directory, imported.path, imported.sha256, NULL, error, error_size) != 0)
        return -1;
    if (bebox_guest_tools_disc_version(imported.path, imported.version) != 0)
        return report_error(error, error_size, "Could not read the imported Guest Tools disc.");
    *tools = imported;
    return 0;
}

int bebox_guest_tools_is_pinned_path(const char *path)
{
    static const char prefix[] = BEBOX_GUEST_TOOLS_PIN_PREFIX;
    if (!path || strncmp(path, prefix, sizeof prefix - 1) != 0) return 0;
    const char *name = path + sizeof prefix - 1;
    return strspn(name, "0123456789abcdef") == 64 && strcmp(name + 64, ".iso") == 0;
}

int bebox_guest_tools_check_pin(const char *instance_dir, const char *relative)
{
    if (!instance_dir || !bebox_guest_tools_is_pinned_path(relative)) return -1;
    char directory[PATH_MAX], path[PATH_MAX], digest[65];
    struct stat parent, info;
    if (path_join(directory, sizeof directory, instance_dir, BEBOX_GUEST_TOOLS_PIN_DIR) != 0 ||
        path_join(path, sizeof path, instance_dir, relative) != 0 ||
        lstat(directory, &parent) != 0 || !S_ISDIR(parent.st_mode) ||
        lstat(path, &info) != 0 || !S_ISREG(info.st_mode) || (info.st_mode & 0222))
        return -1;
#if defined(__APPLE__)
    const struct timespec timestamp = info.st_mtimespec;
#else
    const struct timespec timestamp = info.st_mtim;
#endif
    if (timestamp.tv_sec != PIN_TIMESTAMP || timestamp.tv_nsec != 0 ||
        read_iso(path, -1, digest) != 0)
        return -1;
    return strncmp(digest, relative + sizeof BEBOX_GUEST_TOOLS_PIN_PREFIX - 1, 64) == 0 ? 0 : -1;
}

int bebox_guest_tools_restore(const char *source, const char *instance_dir, const char *relative,
                              char *error, size_t error_size)
{
    if (error && error_size) error[0] = 0;
    if (!source || !instance_dir || !bebox_guest_tools_is_pinned_path(relative))
        return report_error(error, error_size, "The checkpoint does not name a Guest Tools disc.");
    char directory[PATH_MAX], destination[PATH_MAX], digest[65];
    if (path_join(directory, sizeof directory, instance_dir, BEBOX_GUEST_TOOLS_PIN_DIR) != 0 ||
        path_join(destination, sizeof destination, instance_dir, relative) != 0)
        return report_error(error, error_size, "The Guest Tools path is too long.");
    struct stat info;
    const int created = mkdir(directory, 0700) == 0;
    if ((!created && errno != EEXIST) ||
        lstat(directory, &info) != 0 || !S_ISDIR(info.st_mode))
        return report_error(error, error_size, "Could not open the instance's Guest Tools folder.");

    char expected[65] = "";
    memcpy(expected, relative + sizeof BEBOX_GUEST_TOOLS_PIN_PREFIX - 1, 64);
    const int result = copy_iso(source, directory, destination, digest, expected, error, error_size);
    if (result != 0 && created) rmdir(directory);
    return result;
}

int bebox_guest_tools_pin(const bebox_guest_tools *tools, const char *instance_dir,
                          char *relative, size_t capacity, char *error, size_t error_size)
{
    if (error && error_size) error[0] = 0;
    if (!tools || !instance_dir || !relative || capacity == 0 || !valid_hash(tools->sha256))
        return report_error(error, error_size, "Could not identify the Guest Tools disc.");

    char path[PIN_PATH_SIZE];
    const int length = snprintf(path, sizeof path, "%s%s.iso", BEBOX_GUEST_TOOLS_PIN_PREFIX, tools->sha256);
    if (length < 0 || (size_t)length >= capacity)
        return report_error(error, error_size, "The Guest Tools path is too long.");

    if (bebox_guest_tools_check_pin(instance_dir, path) != 0 &&
        bebox_guest_tools_restore(tools->path, instance_dir, path, error, error_size) != 0)
        return -1;
    strcpy(relative, path);
    return 0;
}

int bebox_guest_tools_pin_shared(const bebox_guest_tools *tools, char *absolute, size_t capacity,
                                 char *error, size_t error_size)
{
    char directory[PATH_MAX], relative[PIN_PATH_SIZE];
    if (!absolute || !capacity || app_tools_directory(directory, sizeof directory) != 0)
        return report_error(error, error_size, "Could not open the Guest Tools folder.");
    if (strlen(directory) + 1 + PIN_PATH_SIZE > capacity)
        return report_error(error, error_size, "The Guest Tools path is too long.");
    if (ensure_directory(directory) != 0)
        return report_error(error, error_size, "Could not open the Guest Tools folder.");
    if (bebox_guest_tools_pin(tools, directory, relative, sizeof relative, error, error_size) != 0)
        return -1;
    if (path_join(absolute, capacity, directory, relative) != 0)
        return report_error(error, error_size, "The Guest Tools path is too long.");
    return 0;
}
