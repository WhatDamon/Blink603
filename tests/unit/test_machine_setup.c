#include "config/bebox_cfg.h"
#include "config/machine_setup.h"
#include "config/instances.h"
#include "disk/bfs.h"
#include "hobbit/hobbit.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%d: %s\n", __LINE__, #expr); return 1; } } while (0)

enum { BLOCK_SIZE = 2048, BLOCKS = 16 };

static void write_be(uint8_t *dest, uint64_t value, unsigned bytes)
{
    while (bytes) {
        dest[--bytes] = (uint8_t)value;
        value >>= 8;
    }
}

static void directory(uint8_t *image, unsigned block, const char *key, unsigned child)
{
    uint8_t *inode = image + block * BLOCK_SIZE;
    write_be(inode, BFS_INODE_MAGIC, 4);
    write_be(inode + 0x14, 0040755, 4);
    write_be(inode + 0x4c, block + 1, 2);
    write_be(inode + 0x4e, 1, 2);
    write_be(inode + 0xd0, BLOCK_SIZE, 8);

    uint8_t *tree = inode + BLOCK_SIZE;
    write_be(tree, BFS_BTREE_MAGIC, 4);
    write_be(tree + 4, 1024, 4);
    write_be(tree + 8, 1, 4);
    write_be(tree + 16, 1024, 8);
    write_be(tree + 24, UINT64_MAX, 8);
    write_be(tree + 32, BLOCK_SIZE, 8);
    uint8_t *leaf = tree + 1024;
    memset(leaf, 0xff, 24);
    const size_t length = strlen(key);
    const size_t offsets = (28 + length + 7) & ~(size_t)7;
    write_be(leaf + 24, 1, 2);
    write_be(leaf + 26, length, 2);
    memcpy(leaf + 28, key, length);
    write_be(leaf + offsets, length, 2);
    write_be(leaf + offsets + 2, child, 8);
}

/* Supply just enough BFS metadata for the setup wizard's boot-volume check. */
static int create_boot_image(const char *path)
{
    uint8_t image[BLOCKS * BLOCK_SIZE] = {0};
    memcpy(image, "Setup test", sizeof "Setup test");
    write_be(image + 0x20, BFS_SUPER_MAGIC_BE, 4);
    write_be(image + 0x24, BFS_BYTE_ORDER_BE, 4);
    write_be(image + 0x28, BLOCK_SIZE, 4);
    write_be(image + 0x2c, 11, 4);
    write_be(image + 0x30, BLOCKS, 8);
    write_be(image + 0x40, BLOCK_SIZE, 4);
    write_be(image + 0x44, BFS_MAGIC2, 4);
    write_be(image + 0x4c, 4, 4);
    write_be(image + 0x70, BFS_MAGIC3, 4);
    write_be(image + 0x78, 1, 2);
    write_be(image + 0x7a, 1, 2);
    directory(image, 1, "beos", 3);
    directory(image, 3, "system", 5);
    directory(image, 5, "kernel_joe", 7);
    uint8_t *kernel = image + 7 * BLOCK_SIZE;
    write_be(kernel, BFS_INODE_MAGIC, 4);
    write_be(kernel + 0x14, 0100644, 4);
    write_be(kernel + 0x4c, 8, 2);
    write_be(kernel + 0x4e, 1, 2);
    write_be(kernel + 0xd0, 4, 8);
    memcpy(image + 8 * BLOCK_SIZE, "Joy!", 4);

    FILE *file = fopen(path, "wb");
    if (!file) return -1;
    const int written = fwrite(image, 1, sizeof image, file) == sizeof image;
    const int closed = fclose(file) == 0;
    return written && closed ? 0 : -1;
}

struct import_observation {
    uint64_t copied, total;
    int cancel, observations, published_early;
};

static int observe_import(void *context, bebox_setup_phase phase, uint64_t copied, uint64_t total)
{
    struct import_observation *observation = context;
    bebox_instance *instances = NULL;
    size_t count = 0;
    if (bebox_instances_list("instances", &instances, &count) != 0 || count != 0)
        observation->published_early = 1;
    free(instances);
    if (phase == BEBOX_SETUP_COPYING) {
        if (observation->observations && (copied < observation->copied || total != observation->total))
            observation->published_early = 1;
        observation->copied = copied;
        observation->total = total;
        ++observation->observations;
        if (copied && copied < total && observation->cancel) return 1;
    }
    return 0;
}

static int test_cancellable_import(void)
{
    CHECK(mkdir("instances", 0700) == 0);
    CHECK(create_boot_image("import.img") == 0);
    FILE *source = fopen("import.img", "r+b");
    CHECK(source != NULL);
    CHECK(ftruncate(fileno(source), 320 * 1024) == 0 && fclose(source) == 0);
    bebox_machine_setup setup = {.disk_mb = 512, .ram_mb = 32};
    strcpy(setup.image, "import.img");
    char id[BEBOX_INSTANCE_ID_SIZE] = "", error[128] = "";
    setup.source = BEBOX_SETUP_SOURCE_CD;
    CHECK(bebox_instance_create("instances", "Wrong source", &setup, id, error, sizeof error) != 0);
    CHECK(strstr(error, "ISO or CUE") != NULL);
    setup.source = BEBOX_SETUP_SOURCE_DISK;
    bebox_setup_media reviewed;
    CHECK(bebox_setup_inspect_media(&setup, &reviewed, error, sizeof error) == 0);
    CHECK(rename("import.img", "previous.img") == 0 && create_boot_image("import.img") == 0);
    struct import_observation unchanged = {0};
    const bebox_setup_progress reviewed_progress = {
        .report = observe_import, .context = &unchanged, .reviewed_media = &reviewed
    };
    CHECK(bebox_instance_create_progress("instances", "Replaced disk", &setup, &reviewed_progress,
                                         id, error, sizeof error) == BEBOX_SETUP_MEDIA_CHANGED);
    CHECK(!*id && unchanged.observations == 0);
    CHECK(rename("previous.img", "import.img") == 0);
    CHECK(link("import.img", "mounted.img") == 0);
    bebox_disk mounted;
    CHECK(bebox_disk_open(&mounted, "mounted.img") == 0);
    const int busy = bebox_instance_create("instances", "Active disk", &setup, id, error, sizeof error);
    bebox_disk_close(&mounted);
    CHECK(unlink("mounted.img") == 0);
    CHECK(busy != 0 && strstr(error, "in use") != NULL && !*id);
    struct import_observation observation = {.cancel = 1};
    const bebox_setup_progress progress = {.report = observe_import, .context = &observation};

    CHECK(bebox_instance_create_progress("instances", "Cancelled import", &setup, &progress,
                                         id, error, sizeof error) == BEBOX_SETUP_CANCELLED);
    CHECK(observation.observations >= 2 && observation.copied > 0 &&
          observation.copied < observation.total && !observation.published_early);
    CHECK(!*id);
    DIR *directory = opendir("instances");
    CHECK(directory != NULL);
    int empty = 1;
    for (const struct dirent *entry = readdir(directory); entry; entry = readdir(directory)) {
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) empty = 0;
    }
    closedir(directory);
    CHECK(empty);

    observation = (struct import_observation){0};
    CHECK(bebox_instance_create_progress("instances", "Imported disk", &setup, &progress,
                                         id, error, sizeof error) == 0);
    CHECK(observation.copied == 320 * 1024 && observation.total == observation.copied &&
          !observation.published_early);
    bebox_instance *instances = NULL;
    size_t count = 0;
    CHECK(bebox_instances_list("instances", &instances, &count) == 0);
    CHECK(count == 1 && !strcmp(instances[0].id, id) && !strcmp(instances[0].name, "Imported disk"));
    free(instances);
    char managed_disk[PATH_MAX];
    CHECK(snprintf(managed_disk, sizeof managed_disk, "instances/%s/beos.img", id) < (int)sizeof managed_disk);
    struct stat original, copy;
    CHECK(stat("import.img", &original) == 0 && stat(managed_disk, &copy) == 0);
    CHECK(original.st_size == copy.st_size && original.st_ino != copy.st_ino);
    char remaining[BEBOX_INSTANCE_ID_SIZE];
    CHECK(bebox_instance_delete("instances", id, "Imported disk", remaining) == 0);
    CHECK(unlink("import.img") == 0 && rmdir("instances") == 0);
    return 0;
}

static int test_hobbit_install_target(void)
{
    FILE *target = tmpfile();
    CHECK(target != NULL);
    const off_t size = 120 * 1024 * 1024;
    CHECK(ftruncate(fileno(target), size) == 0);
    CHECK(blink_hobbit_format_target(fileno(target), size) == 0);
    unsigned char sectors[1024];
    CHECK(fread(sectors, 1, sizeof sectors, target) == sizeof sectors);
    const unsigned char header[] = {0, 1, 0, 0};
    const unsigned char layout[] = {0,0,0,1, 0,0,0,60, 0,0,0,61, 0,3,191,255, 0,0,2,0};
    const unsigned char bitmap[] = {255,255,255,255,255,255,255,255,31,0};
    CHECK(!memcmp(sectors, header, sizeof header));
    CHECK(!memcmp(sectors + 8, layout, sizeof layout));
    CHECK(!memcmp(sectors + 512, bitmap, sizeof bitmap));
    CHECK(fclose(target) == 0);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--write-boot-image")) {
        CHECK(create_boot_image(argv[2]) == 0);
        return 0;
    }
    CHECK(argc == 1);
    CHECK(test_hobbit_install_target() == 0);
    char directory[] = "/tmp/bebox-setup.XXXXXX";
    CHECK(mkdtemp(directory) && chdir(directory) == 0);
    CHECK(test_cancellable_import() == 0);
    CHECK(bebox_cfg_create_default("bebox.cfg") == 0);
    CHECK(create_boot_image("installer.iso") == 0);
    CHECK(create_boot_image("existing.img") == 0);
    bebox_machine_setup setup = {.disk_mb = 512, .ram_mb = 64, .cpu_603e = 1, .nosound = 1,
                                 .display = BEBOX_DISPLAY_BBVIDEO, .voodoo_tmu_count = 1};
    char error[128];
    strcpy(setup.image, "missing.iso");
    CHECK(bebox_setup_apply("bebox.cfg", &setup, error, sizeof error) != 0);
    CHECK(access("beos.img", F_OK) != 0);
    FILE *cue = fopen("missing-track.cue", "wb");
    CHECK(cue && fputs("FILE \"lost.bin\" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n", cue) >= 0);
    CHECK(fclose(cue) == 0);
    strcpy(setup.image, "missing-track.cue");
    CHECK(bebox_setup_apply("bebox.cfg", &setup, error, sizeof error) != 0);
    CHECK(strstr(error, "lost.bin") != NULL && access("beos.img", F_OK) != 0);
    CHECK(unlink("missing-track.cue") == 0);
    strcpy(setup.image, "existing.img");
    bebox_setup_media media;
    CHECK(bebox_setup_check(&setup, &media, error, sizeof error) == 0);
    CHECK(!strcmp(media.volume, "Setup test") && media.size_bytes == BLOCKS * BLOCK_SIZE);
    CHECK(access("beos.img", F_OK) != 0);
    strcpy(setup.image, "installer.iso");
    CHECK(bebox_setup_apply("missing.cfg", &setup, error, sizeof error) != 0);
    CHECK(access("beos.img", F_OK) != 0);
    const int applied = bebox_setup_apply("bebox.cfg", &setup, error, sizeof error);
    if (applied != 0) fprintf(stderr, "%s\n", error);
    CHECK(applied == 0);
    struct stat disk;
    CHECK(stat("beos.img", &disk) == 0 && disk.st_size == 512 * 1024 * 1024);
    CHECK(disk.st_blocks < 2048);
    CHECK(bebox_setup_apply("bebox.cfg", &setup, error, sizeof error) != 0);
    bebox_cfg cfg;
    bebox_cfg_init(&cfg);
    CHECK(bebox_cfg_parse_file(&cfg, "bebox.cfg") == 0);
    CHECK(!strcmp(cfg.scsi[0], "beos.img") && !strcmp(cfg.scsi[3], "installer.iso"));
    CHECK(cfg.ram_mb == 64 && cfg.cpu_603e && cfg.bbvideo && cfg.voodoo && cfg.nosound);
    CHECK(!cfg.s3 && cfg.voodoo1tmu && !*cfg.rom);

    static const char previous[] = "# Keep this comment\r\nSCsi3 = old.iso\r\n"
                                   "scsi0 = beos.img\r\nram = 128\r\nfast = yes";
    FILE *settings = fopen("recovery.cfg", "wb");
    CHECK(settings && fputs(previous, settings) >= 0 && fclose(settings) == 0);
    CHECK(bebox_setup_replace_install_cd("recovery.cfg", "missing.iso", error, sizeof error) != 0);
    CHECK(bebox_setup_replace_install_cd("recovery.cfg", "beos.img", error, sizeof error) != 0);
    char contents[256] = {0};
    settings = fopen("recovery.cfg", "rb");
    CHECK(settings && fread(contents, 1, sizeof contents, settings) == strlen(previous));
    CHECK(fclose(settings) == 0 && strcmp(contents, previous) == 0);
    CHECK(bebox_setup_replace_install_cd("missing.cfg", "installer.iso", error, sizeof error) != 0);
    CHECK(bebox_setup_replace_install_cd("recovery.cfg", "installer.iso", error, sizeof error) == 0);
    settings = fopen("recovery.cfg", "rb");
    CHECK(settings && fread(contents, 1, sizeof contents, settings) < sizeof contents);
    CHECK(fclose(settings) == 0 && !strncmp(contents, previous, strlen(previous)));
    bebox_cfg_init(&cfg);
    CHECK(bebox_cfg_parse_file(&cfg, "recovery.cfg") == 0);
    CHECK(!strcmp(cfg.scsi[3], "installer.iso") && !strcmp(cfg.scsi[0], "beos.img"));
    CHECK(cfg.ram_mb == 128 && cfg.fast);
    const bebox_live_settings live = {.fast = 0, .sound = 0, .volume = 30};
    CHECK(bebox_setup_save_live_settings("recovery.cfg", &live) == 0);
    bebox_cfg_init(&cfg);
    CHECK(bebox_cfg_parse_file(&cfg, "recovery.cfg") == 0);
    CHECK(!cfg.fast && cfg.nosound && cfg.volume == 30 && cfg.ram_mb == 128);
    CHECK(!strcmp(cfg.scsi[3], "installer.iso"));
    bebox_hardware_settings hardware = {.ram_mb = 48, .s3 = 1, .voodoo_tmu_count = 1, .net = 1,
        .cdoffset = 24, .sharefree = 96, .slowide = 1, .stoponpanic = 1};
    strcpy(hardware.hd[1], "disk image.img");
    strcpy(hardware.scsi[0], "beos.img");
    strcpy(hardware.tap, "127.0.0.1:50777");
    strcpy(hardware.cdide, "other CD.cue");
    strcpy(hardware.share, "Shared files");
    strcpy(hardware.netforward, "tcp:2323:23");
    strcpy(hardware.joystick, "0,1,-,-");
    strcpy(hardware.serial_port[0], "file:serial1.log");
    strcpy(hardware.serial_port[1], "pty");
    strcpy(hardware.serial_port[2], "tcp-listen:127.0.0.1:2323");
    strcpy(hardware.serial_port[3], "off");
    CHECK(bebox_setup_save_hardware_settings("recovery.cfg", &hardware) == 0);
    bebox_cfg_init(&cfg);
    CHECK(bebox_cfg_parse_file(&cfg, "recovery.cfg") == 0);
    CHECK(cfg.ram_mb == 48 && !cfg.cpu_603e && !cfg.bbvideo && cfg.s3 && cfg.voodoo && cfg.voodoo1tmu);
    CHECK(!strcmp(cfg.scsi[0], "beos.img") && !cfg.scsi[3][0] && !strcmp(cfg.hd[1], "disk image.img"));
    CHECK(cfg.net && !strcmp(cfg.tap, "127.0.0.1:50777") && cfg.nosound && cfg.volume == 30);
    CHECK(!strcmp(cfg.cdide, "other CD.cue") && cfg.cdoffset == 24);
    CHECK(!strcmp(cfg.share, "Shared files") && cfg.sharefree == 96);
    CHECK(cfg.slowide && cfg.stoponpanic);
    CHECK(!strcmp(cfg.netforward, hardware.netforward) && !strcmp(cfg.joystick, hardware.joystick));
    for (unsigned i = 0; i < 4; ++i)
        CHECK(!strcmp(cfg.serial_port[i], hardware.serial_port[i]));
    struct stat before, repeated;
    CHECK(stat("recovery.cfg", &before) == 0);
    CHECK(bebox_setup_save_live_settings("recovery.cfg", &live) == 0);
    CHECK(bebox_setup_stage_settings("recovery.cfg", &hardware) == 0);
    CHECK(bebox_setup_finish_pending("recovery.cfg", 1) == 0);
    CHECK(stat("recovery.cfg", &repeated) == 0 && before.st_size == repeated.st_size);
    for (unsigned repeat = 0; repeat < 100; ++repeat)
        CHECK(bebox_setup_save_settings("recovery.cfg", &hardware, &live) == 0);
    CHECK(stat("recovery.cfg", &repeated) == 0 && before.st_size == repeated.st_size);
    bebox_hardware_settings loaded;
    bebox_live_settings runtime;
    CHECK(bebox_setup_load_settings("recovery.cfg", &loaded, &runtime) == 0);
    CHECK(loaded.s3 && !loaded.bbvideo);
    CHECK(!strcmp(loaded.netforward, hardware.netforward) && !strcmp(loaded.joystick, hardware.joystick));
    CHECK(!strcmp(loaded.serial_port[3], "off"));
    strcpy(hardware.scsi[0], "beos.img\nram = 16");
    CHECK(bebox_setup_save_hardware_settings("recovery.cfg", &hardware) != 0);
    bebox_cfg_init(&cfg);
    CHECK(bebox_cfg_parse_file(&cfg, "recovery.cfg") == 0 && cfg.ram_mb == 48);
    struct stat after;
    CHECK(stat("beos.img", &after) == 0 && after.st_ino == disk.st_ino &&
          after.st_size == disk.st_size && after.st_blocks == disk.st_blocks);
    CHECK(unlink("recovery.cfg") == 0);

    CHECK(bebox_cfg_create_default("existing.cfg") == 0);
    strcpy(setup.image, "existing.img");
    CHECK(bebox_setup_apply("existing.cfg", &setup, error, sizeof error) == 0);
    bebox_cfg_init(&cfg);
    CHECK(bebox_cfg_parse_file(&cfg, "existing.cfg") == 0);
    CHECK(!strcmp(cfg.scsi[0], "existing.img") && !cfg.scsi[3][0]);
    CHECK(mkdir("instances", 0700) == 0);
    char id[BEBOX_INSTANCE_ID_SIZE], instance[PATH_MAX];
    strcpy(setup.image, "installer.iso");
    setup.display = BEBOX_DISPLAY_S3;
    setup.voodoo_tmu_count = 2;
    strcpy(setup.firmware, "Test Firmware");
    CHECK(mkdir(setup.firmware, 0700) == 0);
    error[0] = 0;
    CHECK(bebox_instance_create("instances", "Installer", &setup, id, error, sizeof error) != 0);
    CHECK(strstr(error, "bootnub.rom") != NULL);
    FILE *nub = fopen("Test Firmware/bootnub.rom", "wb");
    FILE *main_rom = fopen("Test Firmware/bootmain.rom", "wb");
    CHECK(nub && ftruncate(fileno(nub), 0x4000) == 0 && fclose(nub) == 0);
    CHECK(main_rom && fputs("test", main_rom) >= 0 && fclose(main_rom) == 0);
    error[0] = 0;
    CHECK(bebox_instance_create("instances", "Installer", &setup, id, error, sizeof error) == 0);
    CHECK(bebox_instance_path(instance, sizeof instance, "instances", id) == 0);
    char config[PATH_MAX + 16], managed_disk[PATH_MAX + 16], name_file[PATH_MAX + 16];
    snprintf(config, sizeof config, "%s/bebox.cfg", instance);
    snprintf(managed_disk, sizeof managed_disk, "%s/beos.img", instance);
    snprintf(name_file, sizeof name_file, "%s/name", instance);
    bebox_cfg_init(&cfg);
    CHECK(bebox_cfg_parse_file(&cfg, config) == 0 && !strcmp(cfg.scsi[0], "beos.img") &&
          cfg.scsi[3][0] == '/' && strstr(cfg.scsi[3], "/installer.iso"));
    char firmware_path[PATH_MAX];
    CHECK(realpath(setup.firmware, firmware_path) && strcmp(cfg.rom, firmware_path) == 0);
    bebox_hardware_settings boot_draft;
    bebox_live_settings boot_runtime;
    CHECK(bebox_setup_load_settings(config, &boot_draft, &boot_runtime) == 0);
    CHECK(boot_draft.boot == BEBOX_BOOT_ROM && strcmp(boot_draft.rom, firmware_path) == 0);
    boot_draft.boot_disk_only = 1;
    CHECK(bebox_setup_save_settings(config, &boot_draft, &boot_runtime) == 0);
    bebox_cfg_init(&cfg);
    CHECK(bebox_cfg_parse_file(&cfg, config) == 0 && cfg.boot_disk_only && !cfg.hle && cfg.s3);
    CHECK(cfg.s3 && !cfg.bbvideo && cfg.voodoo && !cfg.voodoo1tmu);
    CHECK(stat(managed_disk, &after) == 0 && after.st_size == 512 * 1024 * 1024 &&
          after.st_blocks < 2048 && after.st_ino != disk.st_ino);

    /* The same readable BeOS media can boot either way with the default display. */
    setup.display = BEBOX_DISPLAY_CIRRUS;
    setup.boot = BEBOX_BOOT_ROM;
    CHECK(bebox_setup_apply("existing.cfg", &setup, error, sizeof error) != 0); /* target disk exists */
    strcpy(setup.image, "existing.img");
    CHECK(bebox_setup_apply("existing.cfg", &setup, error, sizeof error) == 0);
    bebox_cfg_init(&cfg);
    CHECK(bebox_cfg_parse_file(&cfg, "existing.cfg") == 0 && !cfg.hle && !strcmp(cfg.rom, firmware_path));
    setup.boot = BEBOX_BOOT_DIRECT;
    CHECK(bebox_setup_apply("existing.cfg", &setup, error, sizeof error) == 0);
    bebox_cfg_init(&cfg);
    CHECK(bebox_cfg_parse_file(&cfg, "existing.cfg") == 0 && cfg.hle && !*cfg.rom);
    setup.display = BEBOX_DISPLAY_S3;
    CHECK(bebox_setup_check(&setup, &media, error, sizeof error) != 0);

    /* Firmware can inspect a readable disc whose filesystem Blink603 does not know. */
    const unsigned char unknown_media[4096] = "Unknown filesystem";
    FILE *unknown = fopen("firmware-only.iso", "wb");
    CHECK(unknown && fwrite(unknown_media, 1, sizeof unknown_media, unknown) == sizeof unknown_media);
    CHECK(fclose(unknown) == 0);

    strcpy(setup.image, "firmware-only.iso");
    setup.display = BEBOX_DISPLAY_CIRRUS;
    CHECK(bebox_setup_check(&setup, &media, error, sizeof error) == BEBOX_SETUP_NEEDS_FIRMWARE);
    setup.boot = BEBOX_BOOT_ROM;
    CHECK(bebox_setup_check(&setup, &media, error, sizeof error) == 0 && media.requires_firmware);
    setup.boot = BEBOX_BOOT_DEFAULT;
    setup.firmware[0] = 0;
    CHECK(bebox_setup_check(&setup, &media, error, sizeof error) == BEBOX_SETUP_NEEDS_FIRMWARE);
    CHECK(media.requires_firmware && !*media.volume && strstr(error, "firmware") != NULL);
    CHECK(bebox_setup_replace_install_cd(config, setup.image, error, sizeof error) != 0);

    strcpy(setup.firmware, "Test Firmware");
    CHECK(bebox_setup_check(&setup, &media, error, sizeof error) == 0 && media.requires_firmware);
    char fallback_id[BEBOX_INSTANCE_ID_SIZE], fallback_path[PATH_MAX];
    CHECK(bebox_instance_create("instances", "Firmware boot", &setup, fallback_id, error, sizeof error) == 0);
    CHECK(bebox_instance_path(fallback_path, sizeof fallback_path, "instances", fallback_id) == 0);
    char fallback_config[PATH_MAX + 16], fallback_disk[PATH_MAX + 16], fallback_name[PATH_MAX + 16];
    snprintf(fallback_config, sizeof fallback_config, "%s/bebox.cfg", fallback_path);
    snprintf(fallback_disk, sizeof fallback_disk, "%s/beos.img", fallback_path);
    snprintf(fallback_name, sizeof fallback_name, "%s/name", fallback_path);
    bebox_cfg_init(&cfg);
    CHECK(bebox_cfg_parse_file(&cfg, fallback_config) == 0 && !cfg.s3 && !cfg.bbvideo &&
          strcmp(cfg.rom, firmware_path) == 0 && strcmp(cfg.scsi[0], "beos.img") == 0 &&
          cfg.scsi[3][0] == '/' && strstr(cfg.scsi[3], "/firmware-only.iso"));
    CHECK(unlink(fallback_config) == 0 && unlink(fallback_disk) == 0 && unlink(fallback_name) == 0 &&
          rmdir(fallback_path) == 0 && unlink("firmware-only.iso") == 0);

    FILE *empty = fopen("empty.iso", "wb");
    CHECK(empty && fclose(empty) == 0);
    strcpy(setup.image, "empty.iso");
    CHECK(bebox_setup_check(&setup, &media, error, sizeof error) != 0 && !media.requires_firmware);
    CHECK(unlink("empty.iso") == 0);

    strcpy(setup.image, "installer.iso");
    setup.hobbit = 1;
    setup.ram_mb = 20;
    error[0] = 0;
    CHECK(bebox_instance_create("instances", "Hobbit ISO", &setup, id, error, sizeof error) != 0);
    CHECK(strstr(error, "raw Hobbit disk image") != NULL);

    CHECK(unlink(config) == 0 && unlink(managed_disk) == 0 && unlink(name_file) == 0 &&
          rmdir(instance) == 0 && rmdir("instances") == 0);
    CHECK(unlink("Test Firmware/bootnub.rom") == 0 && unlink("Test Firmware/bootmain.rom") == 0 &&
          rmdir(setup.firmware) == 0);
    CHECK(unlink("beos.img") == 0 && unlink("installer.iso") == 0 && unlink("bebox.cfg") == 0);
    CHECK(unlink("existing.cfg") == 0 && unlink("existing.img") == 0 && chdir("/") == 0 && rmdir(directory) == 0);
    return 0;
}
