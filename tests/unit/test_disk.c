/* Disk image and optical media geometry. */

#include "disk/disk.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static void test_path_is_cd(void)
{
    CHECK(bebox_path_is_cd("zero.iso") == 1);
    CHECK(bebox_path_is_cd("z.ISO") == 1);
    CHECK(bebox_path_is_cd("a.b.cue") == 1);
    CHECK(bebox_path_is_cd("x.CUE") == 1);
    CHECK(bebox_path_is_cd("zero.img") == 0);
    CHECK(bebox_path_is_cd("z.IMG") == 0);
    CHECK(bebox_path_is_cd("noext") == 0);
    CHECK(bebox_path_is_cd("iso") == 0);
    CHECK(bebox_path_is_cd("") == 0);
    CHECK(bebox_path_is_cd(NULL) == 0);
    CHECK(bebox_path_is_cd("isodir/zero.img") == 0);
}

static void test_msf(void)
{
    CHECK(bebox_cue_msf_to_sector("00:00:00") == 0);
    CHECK(bebox_cue_msf_to_sector("04:02:08") == 18158);
    CHECK(bebox_cue_msf_to_sector("41:06:62") == 185012);
    CHECK(bebox_cue_msf_to_sector("00:01:00") == 75);
    CHECK(bebox_cue_msf_to_sector("00:02:00") == 150);
    CHECK(bebox_cue_msf_to_sector("") < 0);
    CHECK(bebox_cue_msf_to_sector("abc") < 0);
    CHECK(bebox_cue_msf_to_sector("00:00") < 0);
}

static void test_data_offset(void)
{
    CHECK(bebox_cue_data_offset(BEBOX_CUE_MODE1_2352) == 16);
    CHECK(bebox_cue_data_offset(BEBOX_CUE_MODE2_2352) == 24);
    CHECK(bebox_cue_data_offset(BEBOX_CUE_MODE1_2048) == 0);
    CHECK(bebox_cue_data_offset(BEBOX_CUE_MODE_UNKNOWN) < 0);
}

static void test_cue_parse(void)
{
    bebox_cue_mode m;
    uint64_t start;
    char ref[1024];

    CHECK(bebox_cue_parse("FILE \"t.bin\" BINARY\n"
                          "  TRACK 01 MODE1/2352\n"
                          "    INDEX 01 00:00:00\n",
                          &m, &start, ref, sizeof(ref)) == 0);
    CHECK(m == BEBOX_CUE_MODE1_2352);
    CHECK(start == 0);
    CHECK(strcmp(ref, "t.bin") == 0);

    /* MODE2 */
    CHECK(bebox_cue_parse("FILE \"t.bin\" BINARY\n"
                          "  TRACK 01 MODE2/2352\n"
                          "    INDEX 01 00:00:00\n",
                          &m, &start, ref, sizeof(ref)) == 0);
    CHECK(m == BEBOX_CUE_MODE2_2352);

    /* MODE1/2048 */
    CHECK(bebox_cue_parse("FILE \"t.bin\" BINARY\n"
                          "  TRACK 01 MODE1/2048\n"
                          "    INDEX 01 00:00:00\n",
                          &m, &start, ref, sizeof(ref)) == 0);
    CHECK(m == BEBOX_CUE_MODE1_2048);

    /* Select the first data track even when it follows audio. */
    CHECK(bebox_cue_parse("FILE \"m.bin\" BINARY\n"
                          "  TRACK 01 AUDIO\n"
                          "    INDEX 01 00:00:00\n"
                          "  TRACK 02 MODE1/2352\n"
                          "    INDEX 01 00:01:00\n",
                          &m, &start, ref, sizeof(ref)) == 0);
    CHECK(start == 75);

    /* Track number does not override track type. */
    CHECK(bebox_cue_parse("FILE \"m.bin\" BINARY\n"
                          "  TRACK 01 AUDIO\n"
                          "    INDEX 01 00:02:00\n"
                          "  TRACK 02 MODE1/2352\n"
                          "    INDEX 01 00:01:00\n",
                          &m, &start, ref, sizeof(ref)) == 0);
    CHECK(start == 75);

    CHECK(bebox_cue_parse("FILE \"m.bin\" BINARY\n"
                          "  TRACK 01 MODE1/2352\n"
                          "    INDEX 01 00:01:00\n"
                          "  TRACK 02 MODE1/2352\n"
                          "    INDEX 01 00:02:00\n",
                          &m, &start, ref, sizeof(ref)) == 0);
    CHECK(start == 75);

    CHECK(bebox_cue_parse("FILE \"m.bin\" BINARY\n"
                          "  TRACK 01 AUDIO\n"
                          "    INDEX 01 00:01:00\n",
                          &m, &start, ref, sizeof(ref)) != 0);

    /* MODE1 with only INDEX 00 has no data track. */
    CHECK(bebox_cue_parse("FILE \"m.bin\" BINARY\n"
                          "  TRACK 01 MODE1/2352\n"
                          "    INDEX 00 00:01:00\n",
                          &m, &start, ref, sizeof(ref)) != 0);

    CHECK(bebox_cue_parse("FILE \"t.bin\" BINARY\n"
                          "  TRACK 01 MODE1/2352\n",
                          &m, &start, ref, sizeof(ref)) != 0);

    CHECK(bebox_cue_parse("", &m, &start, ref, sizeof(ref)) != 0);
  }

static const char *tmpfile_of(const char *name, uint64_t bytes)
{
    static char buf[1024];
    snprintf(buf, sizeof(buf), "/tmp/bebox-disk-test-%s", name);
    FILE *f = fopen(buf, "wb");
    if (!f) return NULL;
    if (bytes) {
        if (fseeko(f, (off_t)bytes - 1, SEEK_SET) == 0) {
            fputc(0, f);
        }
    }
    fclose(f);
    return buf;
}

static void test_disk_open(void)
{
    bebox_disk d;
    const char *p;

    p = tmpfile_of("a.img", 10 * 1024 * 1024);
    CHECK(p != NULL);
    CHECK(bebox_disk_open(&d, p) == 0);
    CHECK(d.kind == BEBOX_MEDIA_DISK);
    CHECK(d.block_size == 512);
    CHECK(d.blocks == 20480);
    CHECK(d.read_only == 0);
    CHECK(d.data_offset == 0);
    bebox_disk_close(&d);

    /* Disk image capacity truncates partial sectors. */
    p = tmpfile_of("odd.img", 10 * 1024 * 1024 + 300);
    CHECK(bebox_disk_open(&d, p) == 0);
    CHECK(d.blocks == 20480);
    bebox_disk_close(&d);

    p = tmpfile_of("tiny.img", 1024);
    CHECK(bebox_disk_open(&d, p) == 0);
    CHECK(d.blocks == 2);
    bebox_disk_close(&d);

    p = tmpfile_of("empty.img", 0);
    CHECK(bebox_disk_open(&d, p) == 0);
    CHECK(d.blocks == 0);
    bebox_disk_close(&d);

    /* A zero-byte ISO is rejected. */
    p = tmpfile_of("empty.iso", 0);
    CHECK(bebox_disk_open(&d, p) != 0);

    /* A nonempty ISO smaller than one sector opens with zero blocks. */
    p = tmpfile_of("one.iso", 1);
    CHECK(bebox_disk_open(&d, p) == 0);
    CHECK(d.blocks == 0);
    bebox_disk_close(&d);

    p = tmpfile_of("a.iso", 10 * 1024 * 1024);
    CHECK(bebox_disk_open(&d, p) == 0);
    CHECK(d.kind == BEBOX_MEDIA_CDROM);
    CHECK(d.block_size == 2048);
    CHECK(d.blocks == 5120);
    CHECK(d.read_only == 1);
    bebox_disk_close(&d);

    p = tmpfile_of("z.IMG", 10 * 1024 * 1024);
    CHECK(bebox_disk_open(&d, p) == 0);
    CHECK(d.kind == BEBOX_MEDIA_DISK);
    bebox_disk_close(&d);
}

static void test_multitrack_cue_view(void)
{
    char directory[] = "/tmp/bebox-cue-view.XXXXXX";
    if (!mkdtemp(directory)) { CHECK(0); return; }
    char bin[256], cue[256];
    snprintf(bin, sizeof bin, "%s/mixed.bin", directory);
    snprintf(cue, sizeof cue, "%s/mixed.cue", directory);
    FILE *file = fopen(bin, "wb");
    CHECK(file != NULL);
    if (!file) goto cleanup;
    uint8_t audio[2352], data[2048];
    memset(audio, 0x22, sizeof audio);
    memset(data, 0x42, sizeof data);
    CHECK(fwrite(audio, 1, sizeof audio, file) == sizeof audio);
    CHECK(fwrite(audio, 1, sizeof data, file) == sizeof data); /* Track 2 INDEX 00 */
    CHECK(fwrite(data, 1, sizeof data, file) == sizeof data);
    CHECK(fclose(file) == 0);

    file = fopen(cue, "wb");
    CHECK(file != NULL);
    if (!file) goto cleanup;
    CHECK(fputs("FILE mixed.bin BINARY\n"
                "  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"
                "  TRACK 02 MODE1/2048\n"
                "    INDEX 00 00:00:01\n    INDEX 01 00:00:02\n", file) >= 0);
    CHECK(fclose(file) == 0);
    bebox_disk disk;
    const int opened = bebox_disk_open(&disk, cue);
    CHECK(opened == 0);
    if (opened == 0) {
        uint8_t bytes[2048];
        CHECK(disk.blocks == 1);
        CHECK(disk.track_start == 2);
        CHECK(bebox_disk_read(&disk, 0, bytes, sizeof bytes) == sizeof bytes);
        CHECK(memcmp(bytes, data, sizeof bytes) == 0);
        CHECK(bebox_disk_cd_track_count(&disk) == 2);
        CHECK(bebox_disk_cd_leadout(&disk) == 3);
        CHECK(bebox_disk_cd_read(&disk, 1, bytes, sizeof bytes) == -1);
        CHECK(bebox_disk_cd_read(&disk, 2, bytes, sizeof bytes) == sizeof bytes);
        CHECK(memcmp(bytes, data, sizeof bytes) == 0);
        bebox_disk view = disk; /* Borrowed view, owning media closes once. */
        CHECK(bebox_disk_set_ide_view(&view, 1) == 0);
        CHECK(view.blocks == 3);
        CHECK(bebox_disk_read(&view, 2, bytes, 512) == 512);
        CHECK(memcmp(bytes, data, 512) == 0);
        bebox_disk_close(&disk);
        bebox_disk_close(&disk);
        CHECK(bebox_disk_cd_file_count(&disk) == 0);
    }

    /* Win32 accepts this reversed INDEX ordering as a first-data-only CUE. */
    file = fopen(bin, "wb");
    CHECK(file != NULL);
    if (!file) goto cleanup;
    CHECK(ftruncate(fileno(file), 3 * 2352) == 0);
    CHECK(fclose(file) == 0);
    file = fopen(cue, "wb");
    CHECK(file != NULL);
    if (!file) goto cleanup;
    CHECK(fputs("FILE mixed.bin BINARY\n"
                "  TRACK 01 AUDIO\n    INDEX 01 00:00:02\n"
                "  TRACK 02 MODE1/2352\n    INDEX 01 00:00:01\n", file) >= 0);
    CHECK(fclose(file) == 0);
    const int legacy = bebox_disk_open(&disk, cue);
    CHECK(legacy == 0);
    if (legacy == 0) {
        CHECK(disk.blocks == 2);
        CHECK(disk.track_start == 1);
        CHECK(bebox_disk_cd_track_count(&disk) == 0);
        bebox_disk_close(&disk);
    }

    file = fopen(cue, "wb");
    CHECK(file != NULL);
    if (!file) goto cleanup;
    CHECK(fputs("FILE mixed.bin BINARY\n"
                "  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n"
                "FILE missing.bin BINARY\n"
                "  TRACK 02 AUDIO\n    INDEX 01 00:00:00\n", file) >= 0);
    CHECK(fclose(file) == 0);
    CHECK(bebox_disk_open(&disk, cue) == -1);
    CHECK(strstr(disk.err, "missing.bin") != NULL);
    CHECK(disk.fh == NULL);
    CHECK(bebox_disk_cd_file_count(&disk) == 0);
    bebox_disk_close(&disk);

cleanup:
    unlink(cue);
    unlink(bin);
    CHECK(rmdir(directory) == 0);
}

static void test_cue_file_paths(void)
{
    char directory[] = "/tmp/bebox-cue-paths.XXXXXX";
    if (!mkdtemp(directory)) { CHECK(0); return; }
    char track[256], cue[256];
    snprintf(track, sizeof track, "%s/disc.bin", directory);
    snprintf(cue, sizeof cue, "%s/disc.cue", directory);
    FILE *file = fopen(track, "wb");
    CHECK(file != NULL);
    if (file) {
        CHECK(ftruncate(fileno(file), 2352 * 4) == 0);
        CHECK(fclose(file) == 0);
    }

    char moved[256];
    snprintf(moved, sizeof moved, "%s/old/disc.bin", directory);
    const char *const references[] = {"disc.bin", track, moved};
    for (unsigned i = 0; i < sizeof references / sizeof references[0]; ++i) {
        file = fopen(cue, "wb");
        CHECK(file != NULL);
        if (!file) break;
        CHECK(fprintf(file, "FILE %s BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:01\n",
                      references[i]) > 0);
        CHECK(fclose(file) == 0);
        bebox_disk disk;
        const int opened = bebox_disk_open(&disk, cue);
        CHECK(opened == 0);
        if (opened == 0) {
            CHECK(disk.blocks == 3);
            bebox_disk_close(&disk);
        }
    }

    file = fopen(cue, "wb");
    CHECK(file != NULL);
    if (file) {
        CHECK(fprintf(file, "FILE \"%s\" BINARY\n  TRACK 01 MODE1/2352\n"
                    "    INDEX 01 00:00:00\n  TRACK 02 MODE1/2352\n    INDEX 01 00:00:02\n",
                    moved) > 0);
        CHECK(fclose(file) == 0);
        bebox_disk disk;
        const int opened = bebox_disk_open(&disk, cue);
        CHECK(opened == 0);
        if (opened == 0) {
            const char *resolved = NULL;
            CHECK(bebox_disk_cd_track_count(&disk) == 2);
            CHECK(bebox_disk_cd_file_at(&disk, 0, &resolved, NULL) == 0);
            CHECK(resolved && strcmp(resolved, track) == 0);
            bebox_disk_close(&disk);
        }
    }

    CHECK(unlink(cue) == 0);
    CHECK(unlink(track) == 0);
    CHECK(rmdir(directory) == 0);
}

/* CHS uses 16 heads and 63 sectors, clamping cylinders to [1, 0x3fff]. */
static void test_geometry(void)
{
    bebox_disk d;
    const char *p = tmpfile_of("geo.img", 10 * 1024 * 1024);
    CHECK(bebox_disk_open(&d, p) == 0);
    CHECK(d.heads == 16);
    CHECK(d.sectors == 63);
    /* 20480 / (16*63) = 20 */
    CHECK(d.cylinders == 20);
    bebox_disk_close(&d);

    p = tmpfile_of("geo0.img", 0);
    CHECK(bebox_disk_open(&d, p) == 0);
    CHECK(d.cylinders == 1);
    bebox_disk_close(&d);
}

static void test_read(void)
{
    const char *p = tmpfile_of("rd.img", 4096);
    FILE *f = fopen(p, "r+b");
    CHECK(f != NULL);
    if (f) {
        const char *sig = "BEBOX EMULATED DISK";
        fwrite(sig, 1, strlen(sig), f);
        fclose(f);
    }

    bebox_disk d;
    CHECK(bebox_disk_open(&d, p) == 0);

    char buf[32] = {0};
    CHECK(bebox_disk_read(&d, 0, buf, 19) == 19);
    CHECK(memcmp(buf, "BEBOX EMULATED DISK", 19) == 0);

    CHECK(bebox_disk_read(&d, 1000, buf, 16) < 0);

    bebox_disk_close(&d);
}

static void test_write(void)
{
    char img[] = "/tmp/bebox-wr-XXXXXX";
    int fd = mkstemp(img);
    CHECK(fd >= 0);
    if (fd < 0) return;
    {
        static char z[1 << 20];
        memset(z, 0, sizeof z);
        CHECK(write(fd, z, sizeof z) == (ssize_t)sizeof z);
    }
    close(fd);

    bebox_disk d;
    CHECK(bebox_disk_open(&d, img) == 0);
    CHECK(bebox_disk_writable(&d) == 1);

    unsigned char w[512], r[512];
    for (int i = 0; i < 512; i++) w[i] = (unsigned char)(i & 0xff);

    CHECK(bebox_disk_write(&d, 2, w, 512) == 512);
    memset(r, 0, sizeof r);
    CHECK(bebox_disk_read(&d, 2, r, 512) == 512);
    CHECK(memcmp(w, r, 512) == 0);

    /* Verify writes stay within the requested block. */
    memset(r, 0xaa, sizeof r);
    CHECK(bebox_disk_read(&d, 1, r, 512) == 512);
    {
        int all_zero = 1;
        for (int i = 0; i < 512; i++) if (r[i] != 0) { all_zero = 0; break; }
        CHECK(all_zero);
    }

    CHECK(bebox_disk_write(&d, 999999, w, 512) < 0);
    CHECK(bebox_disk_write(&d, (uint64_t)1 << 40, w, 512) < 0);

    CHECK(bebox_disk_write(NULL, 0, w, 512) < 0);
    CHECK(bebox_disk_write(&d, 0, NULL, 512) < 0);

    bebox_disk_close(&d);
    unlink(img);
}

static void test_write_cd_rejected(void)
{
    char iso[] = "/tmp/bebox-wrcd-XXXXXX";
    int fd = mkstemp(iso);
    CHECK(fd >= 0);
    if (fd < 0) return;
    {
        static char z[8192];
        memset(z, 0, sizeof z);
        CHECK(write(fd, z, sizeof z) == (ssize_t)sizeof z);
    }
    close(fd);

    /* Rename the temporary image so suffix detection sees it as a CD-ROM. */
    char isoname[] = "/tmp/bebox-wrcd-XXXXXX.iso";
    (void)isoname;
    bebox_disk d;
    char iso2[64];
    snprintf(iso2, sizeof iso2, "%s.iso", iso);
    CHECK(rename(iso, iso2) == 0);

    CHECK(bebox_disk_open(&d, iso2) == 0);
    CHECK(d.kind == BEBOX_MEDIA_CDROM);
    CHECK(bebox_disk_writable(&d) == 0);

    unsigned char w[512];
    memset(w, 0x5a, sizeof w);
    CHECK(bebox_disk_write(&d, 0, w, 512) < 0);

    bebox_disk_close(&d);
    unlink(iso2);
}

static void test_missing(void)
{
    bebox_disk d;
    CHECK(bebox_disk_open(&d, "/tmp/bebox-does-not-exist.img") != 0);
    CHECK(d.err[0] != '\0');
    CHECK(bebox_disk_open(&d, NULL) != 0);
}

int main(void)
{
    test_path_is_cd();
    test_msf();
    test_data_offset();
    test_cue_parse();
    test_disk_open();
    test_cue_file_paths();
    test_multitrack_cue_view();
    test_geometry();
    test_read();
    test_write();
    test_write_cd_rejected();
    test_missing();

    if (failures) {
        fprintf(stderr, "test_disk: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_disk: all checks passed\n");
    return 0;
}
