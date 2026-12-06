#include "config/guest_tools.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); ++failures; \
} } while (0)

static int write_iso(const char *path, int variation)
{
    unsigned char image[19 * 2048] = {0};
    unsigned char *primary = image + 16 * 2048;
    memcpy(primary, "\001CD001\001", 7);
    memset(primary + 40, ' ', 32);
    memcpy(primary + 40, "BLINK603_TOOLS", 14);
    primary[80] = primary[87] = 19;
    primary[129] = primary[130] = 8;
    primary[156] = 34;
    primary[158] = primary[165] = 18;
    primary[167] = primary[172] = 8;
    primary[181] = 2;
    if (variation == 2)
        memcpy(primary + 574, "BLINK603_TOOLS 1.1.0", sizeof "BLINK603_TOOLS 1.1.0" - 1);
    memcpy(image + 17 * 2048, "\377CD001\001", 7);
    image[sizeof image - 1] = (unsigned char)variation;
    FILE *file = fopen(path, "wb");
    if (!file) return -1;
    const int written = fwrite(image, 1, sizeof image, file) == sizeof image;
    return fclose(file) == 0 && written ? 0 : -1;
}

static const char image_hash[] = "8c3b8a1bd0a44b5462fd0caced7df007584ea56e6e926bc640b133072c41be5d";

static void check_bundled(const char *temp)
{
    static const char *const directories[] = {
        "app",
#if defined(__APPLE__)
        "app/Contents", "app/Contents/MacOS", "app/Contents/Resources", "app/Contents/Resources/GuestTools",
#else
        "app/share", "app/share/blink603", "app/share/blink603/guest-tools",
#endif
    };
#if defined(__APPLE__)
    const char *executable_dir = "app/Contents/MacOS";
#else
    const char *executable_dir = "app";
#endif
    for (size_t i = 0; i < sizeof directories / sizeof *directories; ++i)
        CHECK(mkdir(directories[i], 0700) == 0);

    char app_dir[PATH_MAX], image[PATH_MAX], manifest[PATH_MAX];
    const char *resources = directories[sizeof directories / sizeof *directories - 1];
    snprintf(app_dir, sizeof app_dir, "%s/%s", temp, executable_dir);
    snprintf(image, sizeof image, "%s/Blink603-Guest-Tools.iso", resources);
    snprintf(manifest, sizeof manifest, "%s/manifest.txt", resources);
    FILE *file = fopen(manifest, "w");
    CHECK(file != NULL);
    if (file) {
        CHECK(fprintf(file, "version=1.0.0-pre+verified\nsha256=%s\n", image_hash) > 0);
        CHECK(fclose(file) == 0);
    }

    bebox_guest_tools tools = {0};
    char error[160];
    CHECK(write_iso(image, 0) == 0);
    CHECK(bebox_guest_tools_find(app_dir, NULL, &tools, error, sizeof error) == 0);
    CHECK(tools.bundled && strcmp(tools.version, "1.0.0-pre+verified") == 0);
    CHECK(strcmp(tools.sha256, image_hash) == 0);

    bebox_guest_tools imported = {0};
    CHECK(write_iso("older.iso", 1) == 0);
    CHECK(bebox_guest_tools_import("older.iso", &imported, error, sizeof error) == 0);
    CHECK(unlink("older.iso") == 0);
    char pinned[sizeof BEBOX_GUEST_TOOLS_PIN_PREFIX + 64 + sizeof ".iso"];
    snprintf(pinned, sizeof pinned, "%s%s.iso", BEBOX_GUEST_TOOLS_PIN_PREFIX, imported.sha256);
    CHECK(bebox_guest_tools_find(app_dir, pinned, &tools, error, sizeof error) == 0);
    CHECK(!tools.bundled && strcmp(tools.sha256, imported.sha256) == 0);
    CHECK(bebox_guest_tools_find(app_dir, NULL, &tools, error, sizeof error) == 0);
    CHECK(tools.bundled && strcmp(tools.sha256, image_hash) == 0);

    CHECK(write_iso(image, 1) == 0);
    CHECK(bebox_guest_tools_find(app_dir, NULL, &tools, error, sizeof error) == 0);
    CHECK(!tools.bundled && strcmp(tools.sha256, imported.sha256) == 0);
    CHECK(unlink(tools.path) == 0);
    CHECK(bebox_guest_tools_find(app_dir, NULL, &tools, error, sizeof error) == -1);
    CHECK(error[0] != 0 && tools.path[0] == 0);
    CHECK(unlink(image) == 0);
    CHECK(unlink(manifest) == 0);
    for (size_t i = sizeof directories / sizeof *directories; i != 0; --i)
        CHECK(rmdir(directories[i - 1]) == 0);
}

int main(void)
{
    char temp[] = "/tmp/blink603-guest-tools.XXXXXX";
    if (!mkdtemp(temp) || chdir(temp) != 0) return 1;
    CHECK(setenv("HOME", temp, 1) == 0);
    CHECK(setenv("XDG_DATA_HOME", temp, 1) == 0);
    bebox_guest_tools selected;
    char error[160], relative[PATH_MAX];
    CHECK(bebox_guest_tools_find("", NULL, &selected, error, sizeof error) == 1);
    CHECK(write_iso("source.iso", 0) == 0);
    CHECK(write_iso("different.iso", 1) == 0);
    CHECK(bebox_guest_tools_import("missing.iso", &selected, error, sizeof error) == -1);
    CHECK(error[0] != 0);
    CHECK(bebox_guest_tools_import("source.iso", &selected, error, sizeof error) == 0);
    CHECK(strcmp(selected.sha256, image_hash) == 0);
    CHECK(!selected.bundled && selected.path[0] == '/');
    CHECK(unlink("source.iso") == 0);
    CHECK(bebox_guest_tools_find("", NULL, &selected, error, sizeof error) == 0);
    CHECK(strcmp(selected.sha256, image_hash) == 0);
    char shared[PATH_MAX];
    CHECK(bebox_guest_tools_pin_shared(&selected, shared, sizeof shared, error, sizeof error) == 0);
    CHECK(shared[0] == '/');
    CHECK(bebox_guest_tools_import("different.iso", &selected, error, sizeof error) == 0);
    CHECK(strcmp(selected.sha256, image_hash) != 0 && access(shared, R_OK) == 0);
    CHECK(bebox_guest_tools_import(shared, &selected, error, sizeof error) == 0);
    CHECK(strcmp(selected.sha256, image_hash) == 0);
    char version[64];
    CHECK(bebox_guest_tools_disc_version(shared, version) == 0 && version[0] == 0);
    CHECK(write_iso("versioned.iso", 2) == 0);
    CHECK(bebox_guest_tools_disc_version("versioned.iso", version) == 0 && strcmp(version, "1.1.0") == 0);
    CHECK(bebox_guest_tools_import("versioned.iso", &selected, error, sizeof error) == 0);
    CHECK(strcmp(selected.version, "1.1.0") == 0);
    CHECK(unlink("versioned.iso") == 0);
    CHECK(bebox_guest_tools_import(shared, &selected, error, sizeof error) == 0);
    CHECK(unlink(shared) == 0);
    char *last_slash = strrchr(shared, '/');
    if (last_slash) {
        *last_slash = 0;
        CHECK(rmdir(shared) == 0);
    }

    CHECK(mkdir("instance", 0700) == 0);
    CHECK(chdir("instance") == 0);
    CHECK(bebox_guest_tools_pin(&selected, ".", relative, sizeof relative, error, sizeof error) == 0);
    CHECK(bebox_guest_tools_is_pinned_path(relative));
    CHECK(strcmp(relative, BEBOX_GUEST_TOOLS_PIN_PREFIX
                 "8c3b8a1bd0a44b5462fd0caced7df007584ea56e6e926bc640b133072c41be5d.iso") == 0);
    CHECK(!bebox_guest_tools_is_pinned_path("../guest-tools/fake.iso"));
    struct stat before = {0}, after;
    CHECK(stat(relative, &before) == 0);
    CHECK(!(before.st_mode & 0222));
    CHECK(bebox_guest_tools_check_pin(".", relative) == 0);
    CHECK(chmod(relative, 0600) == 0);
    CHECK(write_iso(relative, 1) == 0);
    CHECK(chmod(relative, 0400) == 0);
    const struct timespec saved_time[2] = {{before.st_mtime, 0}, {before.st_mtime, 0}};
    CHECK(utimensat(AT_FDCWD, relative, saved_time, 0) == 0);
    CHECK(bebox_guest_tools_check_pin(".", relative) == -1);
    CHECK(bebox_guest_tools_restore(selected.path, ".", relative, error, sizeof error) == 0);
    CHECK(bebox_guest_tools_check_pin(".", relative) == 0);
    CHECK(unlink(relative) == 0);
    CHECK(bebox_guest_tools_restore("../different.iso", ".", relative, error, sizeof error) == -1);
    CHECK(access(relative, F_OK) != 0);
    CHECK(bebox_guest_tools_restore(selected.path, ".", relative, error, sizeof error) == 0);
    CHECK(stat(relative, &after) == 0 && before.st_mtime == after.st_mtime);
    CHECK(bebox_guest_tools_check_pin(".", relative) == 0);
    CHECK(unlink(relative) == 0);
    CHECK(rmdir(BEBOX_GUEST_TOOLS_PIN_DIR) == 0);
    CHECK(chdir("..") == 0);
    CHECK(rmdir("instance") == 0);
    CHECK(unlink("different.iso") == 0);
    check_bundled(temp);
#if defined(__APPLE__)
    CHECK(rmdir("Library/Application Support/Blink603/GuestTools") == 0);
    CHECK(rmdir("Library/Application Support/Blink603") == 0);
    CHECK(rmdir("Library/Application Support") == 0);
    CHECK(rmdir("Library") == 0);
#else
    CHECK(rmdir("blink603/guest-tools") == 0);
    CHECK(rmdir("blink603") == 0);
#endif
    CHECK(chdir("/") == 0 && rmdir(temp) == 0);
    return failures != 0;
}
