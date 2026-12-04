#include "core/scsi.h"
#include "core/native_state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;
static int checks;

#define CHECK(cond)                                                       \
    do {                                                                  \
        checks++;                                                         \
        if (!(cond)) {                                                    \
            failures++;                                                   \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                 \
    } while (0)

#define CHECK_EQ(a, b)                                                    \
    do {                                                                  \
        checks++;                                                         \
        long va_ = (long)(a), vb_ = (long)(b);                            \
        if (va_ != vb_) {                                                 \
            failures++;                                                   \
            printf("FAIL %s:%d: got %ld want %ld\n",                      \
                   __FILE__, __LINE__, va_, vb_);                         \
        }                                                                 \
    } while (0)

static void run_cdb(scsi_bus *b, const uint8_t *cdb, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        scsi_io_write(b, (uint16_t)(SCSI_IO_BASE + 6), cdb[i]);
    scsi_io_write(b, (uint16_t)(SCSI_IO_BASE + 0x0b), 0x00);
}

static bebox_disk g_disk;

static void setup(scsi_bus *b)
{
    memset(b, 0, sizeof(*b));
    scsi_reset(b);
    scsi_attach(b, 0, &g_disk);
    b->ctrl.sel_id = 0;
}

static void test_ports(void)
{
    CHECK_EQ(scsi_claims(SCSI_IO_BASE), 1);
    CHECK_EQ(scsi_claims((uint16_t)(SCSI_IO_BASE + SCSI_REG_COUNT - 1)), 1);
    CHECK_EQ(scsi_claims((uint16_t)(SCSI_IO_BASE + SCSI_REG_COUNT)), 0);
    CHECK_EQ(scsi_claims(0x0000), 0);
    CHECK_EQ(scsi_claims(0x01f0), 0);
    CHECK_EQ(scsi_claims(0x03f8), 0);
}

static void test_no_media(void)
{
    scsi_bus b;
    memset(&b, 0, sizeof b);
    scsi_reset(&b);
    b.ctrl.sel_id = 0;

    uint8_t tur[10] = {0};
    run_cdb(&b, tur, 10);
    CHECK(b.ctrl.status != 0);          /* Missing media must prevent GOOD status. */
    CHECK_EQ(b.ctrl.irq_pending, 1);
}

static void test_ready_and_capacity(void)
{
    scsi_bus b;

    setup(&b);
    uint8_t inq[6] = {0x12, 0x00, 0x00, 0x00, 0x24, 0x00};
    run_cdb(&b, inq, 6);
    CHECK_EQ(b.ctrl.status, 0x00);
    CHECK_EQ(b.ctrl.data_len, 36);
    CHECK_EQ(b.ctrl.irq_pending, 1);

    setup(&b);
    uint8_t tur[10] = {0};
    run_cdb(&b, tur, 10);
    CHECK_EQ(b.ctrl.status, 0x00);
    CHECK_EQ(b.ctrl.data_len, 0);

    setup(&b);
    uint8_t cap[10] = {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    run_cdb(&b, cap, 10);
    CHECK_EQ(b.ctrl.status, 0x00);
    CHECK_EQ(b.ctrl.data_len, 8);
    CHECK_EQ(memcmp(b.ctrl.data, (const uint8_t[]){0, 0, 0, 7, 0, 0, 2, 0}, 8), 0);
}

static void test_inquiry_string(void)
{
    scsi_bus b;
    setup(&b);
    uint8_t inq[6] = {0x12, 0x00, 0x00, 0x00, 0x24, 0x00};
    run_cdb(&b, inq, 6);
    CHECK(b.ctrl.data_len >= 36);

    int found = 0;
    for (unsigned i = 0; i + 8 <= b.ctrl.data_len; i++) {
        if (memcmp(&b.ctrl.data[i], "EMULATED", 8) == 0) { found = 1; break; }
    }
    CHECK(found);
}

static void test_read6(void)
{
    scsi_bus b;
    setup(&b);
    uint8_t rd[6] = {0x08, 0x00, 0x00, 0x00, 0x01, 0x00};
    run_cdb(&b, rd, 6);
    CHECK_EQ(b.ctrl.status, 0x00);
    CHECK_EQ(b.ctrl.data_len, 512);
}

static void test_write_rejected(void)
{
    scsi_bus b;
    setup(&b);
    uint8_t wr[10] = {0x2a, 0, 0, 0, 0, 0, 0, 0, 1, 0};
    run_cdb(&b, wr, 10);
    CHECK(b.ctrl.status != 0);
}

static void put_le32(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; i++) p[i] = (uint8_t)(value >> (8 * i));
}

static void test_cd_mode_commands(void)
{
    scsi_bus b;
    scsi_reset(&b);
    bebox_disk disk = {.kind = BEBOX_MEDIA_CDROM, .read_only = 1, .blocks = 64,
                       .block_size = 2048, .size_bytes = 64 * 2048};
    scsi_attach(&b, 0, &disk);
    b.ctrl.sel_id = 0;
    const uint8_t sense6[] = {0x1a, 0, 0x0e, 0, 64, 0};
    const uint8_t audio[] = {0x0e, 14, 4, 0, 0, 0, 0, 0, 1, 255, 2, 255, 0, 0, 0, 0};
    const uint8_t header[] = {27, 0, 0x80, 8, 0, 0, 0, 64, 0, 0, 8, 0};
    run_cdb(&b, sense6, sizeof sense6);
    CHECK_EQ(b.ctrl.status, 0);
    CHECK_EQ(b.ctrl.data_len, sizeof header + sizeof audio);
    CHECK(memcmp(b.ctrl.data, header, sizeof header) == 0);
    CHECK(memcmp(b.ctrl.data + sizeof header, audio, sizeof audio) == 0);

    const uint8_t sense10[] = {0x5a, 8, 0x3f, 0, 0, 0, 0, 0, 12, 0};
    const uint8_t short_header[] = {0, 22, 0, 0x80, 0, 0, 0, 0};
    run_cdb(&b, sense10, sizeof sense10);
    CHECK_EQ(b.ctrl.status, 0);
    CHECK_EQ(b.ctrl.data_len, 12);
    CHECK(memcmp(b.ctrl.data, short_header, sizeof short_header) == 0);
    CHECK(memcmp(b.ctrl.data + sizeof short_header, audio, 4) == 0);

    /* The parameter list arrives in two DATA OUT moves. */
    uint8_t ram[256] = {0};
    const uint32_t script[][2] = {
        {0x40000000u, 0},           {0x02000006u, 0x80000080u},
        {0x00000007u, 0x80000090u}, {0x00000005u, 0x80000097u},
        {0x03000001u, 0x800000c0u}, {0x07000001u, 0x800000c1u},
        {0x48000000u, 0},           /* WAIT DISCONNECT */
        {0x98080000u, 0x12345678u},
    };
    for (unsigned i = 0; i < sizeof script / sizeof script[0]; i++) {
        put_le32(ram + 8 + i * 8, script[i][0]);
        put_le32(ram + 12 + i * 8, script[i][1]);
    }
    const uint8_t select[] = {0x15, 0x10, 0, 0, 12, 0};
    const uint8_t params[] = {0, 0, 0, 8, 0, 0, 0, 0, 0, 0, 2, 0};
    memcpy(ram + 0x80, select, sizeof select);
    memcpy(ram + 0x90, params, sizeof params);
    ram[0xc0] = ram[0xc1] = 0xff;
    b.ctrl.sel_id = -1; /* Leave the direct CDB harness before starting SCRIPTS. */
    scsi_set_dma_ram(&b, ram, sizeof ram);
    scsi_reg_write(&b, 0x2c, 8);
    scsi_reg_write(&b, 0x2f, 0x80);
    CHECK_EQ(ram[0xc0], 0);
    CHECK_EQ(ram[0xc1], 0);
    CHECK(memcmp(ram + 0x90, params, sizeof params) == 0);
    CHECK_EQ(disk.block_size, 512);
    CHECK_EQ(disk.blocks, 256);

    ram[0x9a] = 4; /* Unsupported 1024-byte block size. */
    scsi_reg_write(&b, 0x2c, 8);
    scsi_reg_write(&b, 0x2f, 0x80);
    CHECK_EQ(ram[0xc0], 2);
    CHECK_EQ(b.ctrl.sense[12], 0x26);
    CHECK_EQ(disk.block_size, 512);
}

static void test_maintenance_commands(void)
{
    scsi_bus b;
    scsi_reset(&b);
    bebox_disk disk = {.kind = BEBOX_MEDIA_DISK, .blocks = 2048, .block_size = 512};
    scsi_attach(&b, 0, &disk);
    b.ctrl.sel_id = 0;
    /* The same commands completed with GOOD in the Win32 SCRIPTS probe. */
    const uint8_t commands[] = {1, 4, 0x0b, 0x16, 0x17, 0x1d, 0x2b, 0x2f, 0x35};
    for (unsigned i = 0; i < sizeof commands; ++i) {
        const uint8_t cdb[10] = {commands[i]};
        run_cdb(&b, cdb, commands[i] < 0x20 ? 6 : 10);
        CHECK_EQ(b.ctrl.status, 0);
        CHECK_EQ(b.ctrl.data_len, 0);
    }
    const uint8_t vpd[] = {0x12, 1, 0, 0, 36, 0};
    run_cdb(&b, vpd, sizeof vpd);
    CHECK_EQ(b.ctrl.status, 2);
    CHECK_EQ(b.ctrl.data_len, 0);
    CHECK_EQ(b.ctrl.sense[2], 5);
    CHECK_EQ(b.ctrl.sense[12], 0x24);
}

static void test_synchronize_cache(void)
{
    const uint8_t sync[10] = {0x35};
    const uint8_t request_sense[6] = {0x03, 0, 0, 0, 18, 0};
    scsi_bus b;
    setup(&b);
    run_cdb(&b, sync, sizeof sync);
    CHECK_EQ(b.ctrl.status, 0);

    FILE *file = tmpfile();
    CHECK(file != NULL);
    if (!file) return;
    bebox_disk disk = {.fh = file, .kind = BEBOX_MEDIA_DISK, .blocks = 1, .block_size = 512};
    scsi_attach(&b, 0, &disk);
    run_cdb(&b, sync, sizeof sync);
    CHECK_EQ(b.ctrl.status, 0);
    fclose(file);

    /* A pipe gives the disk a valid stream whose descriptor cannot be synced. */
    int ends[2];
    const int opened = pipe(ends);
    CHECK_EQ(opened, 0);
    if (opened != 0) return;
    disk.fh = fdopen(ends[1], "wb");
    CHECK(disk.fh != NULL);
    if (disk.fh) {
        run_cdb(&b, sync, sizeof sync);
        CHECK_EQ(b.ctrl.status, 2);
        run_cdb(&b, request_sense, sizeof request_sense);
        CHECK_EQ(b.ctrl.data[2], 3);
        CHECK_EQ(b.ctrl.data[12], 0x0c);
        fclose(disk.fh);
    } else {
        close(ends[1]);
    }
    close(ends[0]);
}

static void test_cd_read_toc(void)
{
    scsi_bus b;
    scsi_reset(&b);
    bebox_disk disk = {.kind = BEBOX_MEDIA_CDROM, .read_only = 1, .blocks = 143496,
                       .block_size = 2048};
    scsi_attach(&b, 3, &disk);
    b.ctrl.sel_id = 3;
    uint8_t toc[] = {0x43, 2, 0, 0, 0, 0, 1, 0, 4, 0};
    const uint8_t expected[] = {0, 18, 1, 1,
                                0, 0x14, 1, 0, 0, 0, 2, 0,
                                0, 0x14, 0xaa, 0, 0, 31, 55, 21};
    run_cdb(&b, toc, sizeof toc);
    CHECK_EQ(b.ctrl.status, 0);
    CHECK_EQ(b.ctrl.data_len, 4);
    CHECK(memcmp(b.ctrl.data, expected, 4) == 0);
    toc[8] = sizeof expected;
    run_cdb(&b, toc, sizeof toc);
    CHECK_EQ(b.ctrl.status, 0);
    CHECK_EQ(b.ctrl.data_len, sizeof expected);
    CHECK(memcmp(b.ctrl.data, expected, sizeof expected) == 0);
    toc[1] = 0;
    toc[6] = 0xaa;
    run_cdb(&b, toc, sizeof toc);
    CHECK_EQ(b.ctrl.data_len, 12);
    CHECK_EQ(b.ctrl.data[6], 0xaa);
    CHECK(memcmp(b.ctrl.data + 8, "\0\2\60\210", 4) == 0);
    toc[6] = 2;
    run_cdb(&b, toc, sizeof toc);
    CHECK_EQ(b.ctrl.status, 2);
    CHECK_EQ(b.ctrl.sense[12], 0x24);
}

static void test_multitrack_cd_dma(bebox_disk *disk)
{
    enum { DATA = 0x100, SPLIT = 1023, LENGTH = 4096 };
    uint8_t ram[DATA + LENGTH] = {0};
    const uint32_t script[][2] = {
        {0x40000000u, 0}, {0x0200000au, 0x80000080u},
        {0x01000000u | SPLIT, 0x80000000u + DATA},
        {0x01000000u | (LENGTH - SPLIT), 0x80000000u + DATA + SPLIT},
        {0x03000001u, 0x800000c0u}, {0x07000001u, 0x800000c1u},
        {0x98080000u, 0},
    };
    for (unsigned i = 0; i < sizeof script / sizeof script[0]; ++i) {
        put_le32(ram + i * 8, script[i][0]);
        put_le32(ram + i * 8 + 4, script[i][1]);
    }
    const uint8_t read[] = {0x28, 0, 0, 0, 0, 4, 0, 0, 2, 0};
    memcpy(ram + 0x80, read, sizeof read);
    ram[0xc0] = 0xff;
    scsi_bus b;
    scsi_reset(&b);
    scsi_attach(&b, 0, disk);
    scsi_set_dma_ram(&b, ram, sizeof ram);
    scsi_reg_write(&b, 0x2f, 0x80);
    CHECK_EQ(ram[0xc0], 0);
    uint8_t expected[LENGTH];
    memset(expected, 0x32, 2048);
    memset(expected + 2048, 0x41, 2048);
    CHECK(memcmp(ram + DATA, expected, LENGTH) == 0);
    scsi_free(&b);
}

static void test_multitrack_cd(void)
{
    char directory[] = "/tmp/bebox-scsi-cue.XXXXXX";
    if (!mkdtemp(directory)) { CHECK(0); return; }
    char audio[256], data[256], xa[256], cue[256];
    snprintf(audio, sizeof audio, "%s/audio.bin", directory);
    snprintf(data, sizeof data, "%s/data tracks.bin", directory);
    snprintf(xa, sizeof xa, "%s/xa.bin", directory);
    snprintf(cue, sizeof cue, "%s/mixed.cue", directory);
    FILE *file = fopen(audio, "wb");
    CHECK(file != NULL);
    if (!file) goto cleanup;
    CHECK(ftruncate(fileno(file), 2 * 2352) == 0);
    CHECK(fclose(file) == 0);
    file = fopen(data, "wb");
    CHECK(file != NULL);
    if (!file) goto cleanup;
    uint8_t sector[2352];
    for (unsigned i = 0; i < 2; ++i) {
        memset(sector, 0x31 + i, 2048);
        CHECK_EQ(fwrite(sector, 1, 2048, file), 2048);
    }
    for (unsigned i = 0; i < 2; ++i) {
        memset(sector, 0xff, sizeof sector);
        memset(sector + 24, 0x41 + i, 2048);
        CHECK_EQ(fwrite(sector, 1, sizeof sector, file), sizeof sector);
    }
    CHECK(fclose(file) == 0);
    file = fopen(xa, "wb");
    CHECK(file != NULL);
    if (!file) goto cleanup;
    memset(sector, 0xff, 2336);
    memset(sector + 8, 0x51, 2048);
    CHECK_EQ(fwrite(sector, 1, 2336, file), 2336);
    CHECK(fclose(file) == 0);
    file = fopen(cue, "wb");
    CHECK(file != NULL);
    if (!file) goto cleanup;
    CHECK(fputs("FILE audio.bin BINARY\n"
                "  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"
                "FILE \"data tracks.bin\" BINARY\n"
                "  TRACK 02 MODE1/2048\n"
                "    PREGAP 00:00:01\n    INDEX 01 00:00:00\n"
                "  TRACK 03 MODE2/2352\n    INDEX 01 00:00:02\n"
                "FILE xa.bin BINARY\n"
                "  TRACK 04 MODE2/2336\n    INDEX 01 00:00:00\n", file) >= 0);
    CHECK(fclose(file) == 0);
    bebox_disk disk;
    const int opened = bebox_disk_open_cd(&disk, cue);
    CHECK_EQ(opened, 0);
    if (opened != 0) goto cleanup;
    CHECK_EQ(disk.blocks, 2);
    CHECK_EQ(bebox_disk_cd_file_count(&disk), 3);
    const char *backing_path = NULL;
    void *backing_file = NULL;
    CHECK_EQ(bebox_disk_cd_file_at(&disk, 0, &backing_path, &backing_file), 0);
    CHECK(backing_path && strcmp(backing_path, audio) == 0);
    CHECK(backing_file && backing_file != disk.fh);
    CHECK_EQ(bebox_disk_cd_file_at(&disk, 1, &backing_path, &backing_file), 0);
    CHECK(backing_path && strcmp(backing_path, data) == 0);
    CHECK(backing_file && backing_file == disk.fh);
    const bebox_cd_track *track = bebox_disk_cd_track_at(&disk, 2);
    CHECK(track && track->file_index == 1 && track->file_offset == 4096);

    scsi_bus b;
    scsi_reset(&b);
    scsi_attach(&b, 0, &disk);
    b.ctrl.sel_id = 0;
    const uint8_t capacity[10] = {0x25};
    run_cdb(&b, capacity, sizeof capacity);
    CHECK(memcmp(b.ctrl.data, "\0\0\0\7\0\0\10\0", 8) == 0);

    uint8_t toc[] = {0x43, 0, 0, 0, 0, 0, 0, 0, 64, 0};
    const uint8_t expected[] = {0, 42, 1, 4,
                                0, 0x10, 1, 0, 0, 0, 0, 0,
                                0, 0x14, 2, 0, 0, 0, 0, 3,
                                0, 0x14, 3, 0, 0, 0, 0, 5,
                                0, 0x14, 4, 0, 0, 0, 0, 7,
                                0, 0x14, 0xaa, 0, 0, 0, 0, 8};
    run_cdb(&b, toc, sizeof toc);
    CHECK_EQ(b.ctrl.data_len, sizeof expected);
    CHECK(memcmp(b.ctrl.data, expected, sizeof expected) == 0);
    toc[6] = 2;
    toc[1] = 2; /* MSF starts at 00:02:00 for LBA zero. */
    run_cdb(&b, toc, sizeof toc);
    CHECK_EQ(b.ctrl.data_len, 36);
    CHECK_EQ(b.ctrl.data[6], 2);
    CHECK(memcmp(b.ctrl.data + 8, "\0\0\2\3", 4) == 0);
    toc[2] = 1; /* One session beginning at track 1. */
    run_cdb(&b, toc, sizeof toc);
    CHECK_EQ(b.ctrl.data_len, 12);
    CHECK(memcmp(b.ctrl.data, "\0\12\1\1\0\20\1\0\0\0\2\0", 12) == 0);
    toc[2] = 2;
    toc[6] = 0;
    toc[8] = 90;
    run_cdb(&b, toc, sizeof toc);
    CHECK_EQ(b.ctrl.data_len, 81);
    CHECK_EQ(b.ctrl.data[7], 0xa0);
    CHECK_EQ(b.ctrl.data[12], 1);
    CHECK_EQ(b.ctrl.data[18], 0xa1);
    CHECK_EQ(b.ctrl.data[23], 4);
    CHECK_EQ(b.ctrl.data[29], 0xa2);
    CHECK(memcmp(b.ctrl.data + 34, "\0\2\10", 3) == 0);
    CHECK_EQ(b.ctrl.data[38], 0x10);
    CHECK_EQ(b.ctrl.data[62], 3);

    const uint8_t read6[] = {0x08, 0, 0, 6, 1, 0};
    run_cdb(&b, read6, sizeof read6);
    CHECK_EQ(b.ctrl.status, 0);
    CHECK_EQ(b.ctrl.data_len, 2048);
    memset(sector, 0x42, 2048);
    CHECK(memcmp(b.ctrl.data, sector, 2048) == 0);

    uint8_t read10[] = {0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0};
    for (unsigned i = 0; i < 3; ++i) {
        read10[5] = i;
        run_cdb(&b, read10, sizeof read10);
        CHECK_EQ(b.ctrl.status, 2);
        CHECK_EQ(b.ctrl.data_len, 0);
        CHECK_EQ(b.ctrl.sense[12], 0x11);
    }
    read10[5] = 8;
    run_cdb(&b, read10, sizeof read10);
    CHECK_EQ(b.ctrl.status, 2);
    CHECK_EQ(b.ctrl.sense[12], 0x21);

    read10[5] = 6;
    read10[8] = 2;
    run_cdb(&b, read10, sizeof read10);
    CHECK_EQ(b.ctrl.status, 0);
    CHECK_EQ(b.ctrl.data_len, 4096);
    CHECK(memcmp(b.ctrl.data, sector, 2048) == 0); /* Final sector in data tracks.bin */
    memset(sector, 0x51, 2048);
    CHECK(memcmp(b.ctrl.data + 2048, sector, 2048) == 0); /* First sector in xa.bin */

    test_multitrack_cd_dma(&disk);

    disk.block_size = 512;
    disk.blocks = bebox_disk_logical_size(&disk) / 512;
    read10[5] = 0;
    read10[8] = 1;
    run_cdb(&b, read10, sizeof read10);
    CHECK_EQ(b.ctrl.status, 0);
    CHECK_EQ(b.ctrl.data_len, 512);
    memset(sector, 0x31, 512);
    CHECK(memcmp(b.ctrl.data, sector, 512) == 0);

    /* A hybrid installer can expose a volume as a new optical LBA zero. */
    disk.block_size = 2048;
    disk.logical_offset = 2048;
    disk.blocks = bebox_disk_logical_size(&disk) / disk.block_size;
    run_cdb(&b, capacity, sizeof capacity);
    CHECK_EQ(b.ctrl.status, 0);
    CHECK(memcmp(b.ctrl.data, "\0\0\0\0\0\0\10\0", 8) == 0);

    const uint8_t view_toc[] = {0x43, 0, 0, 0, 0, 0, 0, 0, 64, 0};
    const uint8_t view_toc_expected[] = {0, 18, 1, 1,
                                        0, 0x14, 1, 0, 0, 0, 0, 0,
                                        0, 0x14, 0xaa, 0, 0, 0, 0, 1};
    run_cdb(&b, view_toc, sizeof view_toc);
    CHECK_EQ(b.ctrl.status, 0);
    CHECK_EQ(b.ctrl.data_len, sizeof view_toc_expected);
    CHECK(memcmp(b.ctrl.data, view_toc_expected, sizeof view_toc_expected) == 0);

    run_cdb(&b, read10, sizeof read10);
    CHECK_EQ(b.ctrl.status, 0);
    CHECK_EQ(b.ctrl.data_len, 2048);
    memset(sector, 0x32, 2048);
    CHECK(memcmp(b.ctrl.data, sector, 2048) == 0);
    read10[5] = 1;
    run_cdb(&b, read10, sizeof read10);
    CHECK_EQ(b.ctrl.sense[12], 0x21);
    bebox_disk_close(&disk);

cleanup:
    unlink(cue);
    unlink(xa);
    unlink(data);
    unlink(audio);
    CHECK(rmdir(directory) == 0);
}

static void capture_dma_io(void *user, uint32_t port, uint8_t value)
{
    uint8_t *bytes = user;
    const unsigned base = bytes[4] ? 0x02000034u : 0xf034u;
    if (port >= base && port < base + 4) bytes[port - base] = value;
}

static void test_scripts_memory_to_io(void)
{
    uint8_t ram[32] = {0}, bytes[5] = {0};
    scsi_bus b;
    scsi_reset(&b);
    scsi_set_dma_ram(&b, ram, sizeof ram);
    b.dma_io_write = capture_dma_io;
    b.dma_io_user = bytes;
    put_le32(ram, 0xc0000004u);
    put_le32(ram + 4, 0x80000018u);
    put_le32(ram + 8, 0x0000f034u);
    put_le32(ram + 12, 0x98080000u);
    put_le32(ram + 24, 0x12345678u);
    scsi_reg_write(&b, 0x38, 0x10); /* DMODE.DIOM */
    scsi_reg_write(&b, 0x2f, 0x80);
    CHECK(memcmp(bytes, ram + 24, 4) == 0);
    CHECK_EQ(scsi_reg_read(&b, 0x0c), 0x84);
    memset(bytes, 0, 4);
    bytes[4] = 1;
    put_le32(ram + 8, 0x02000034u);
    scsi_reg_write(&b, 0x2c, 0);
    scsi_reg_write(&b, 0x2f, 0x80);
    CHECK(memcmp(bytes, ram + 24, 4) == 0);
    CHECK_EQ(scsi_reg_read(&b, 0x0c), 0x84);
}

static void test_scripts_register_alu(void)
{
    /* Win32 probe results for SCRATCHA0, SFBR and the carry-dependent INT. */
    const struct {
        uint32_t instruction;
        uint8_t scratch, sfbr, carry_in;
        uint8_t result_scratch, result_sfbr, carry_out;
    } cases[] = {
        {0x79340000, 0x80, 0x37, 1, 0x01, 0x37, 1}, /* SHL */
        {0x7d340000, 0x01, 0x37, 1, 0x80, 0x37, 1}, /* SHR */
        {0x79340000, 0x01, 0x37, 0, 0x02, 0x37, 0},
        {0x7d340000, 0x80, 0x37, 1, 0xc0, 0x37, 0},
        {0x7e342000, 0xf0, 0x37, 0, 0x10, 0x37, 1}, /* ADD */
        {0x7e340200, 0x05, 0x37, 1, 0x07, 0x37, 0},
        {0x7f340000, 0xff, 0x37, 1, 0x00, 0x37, 1}, /* ADDC */
        {0x7f340200, 0x05, 0x37, 0, 0x07, 0x37, 0},
        {0x7a348000, 0x0f, 0x37, 1, 0x8f, 0x37, 1}, /* OR */
        {0x7b34ff00, 0xf0, 0x37, 1, 0x0f, 0x37, 1}, /* XOR */
        {0x7c340300, 0x0f, 0x37, 1, 0x03, 0x37, 1}, /* AND */
        {0x78343600, 0x12, 0x37, 1, 0x36, 0x37, 1}, /* MOVE immediate to register */
        {0x68344400, 0x13, 0xa5, 1, 0xa5, 0xa5, 1}, /* MOVE SFBR to register */
        {0x70344400, 0x69, 0x37, 1, 0x69, 0x69, 1}, /* MOVE register to SFBR */
        {0x6e342800, 0x13, 0xfc, 0, 0x24, 0xfc, 1},
        {0x77340200, 0xfe, 0x37, 1, 0xfe, 0x01, 1},
    };
    uint8_t ram[40] = {0};
    scsi_bus bus;
    scsi_reset(&bus);
    scsi_set_dma_ram(&bus, ram, sizeof ram);
    put_le32(ram + 16, 0x80280000); /* JUMP IF CARRY */
    put_le32(ram + 20, 0x80000020);
    put_le32(ram + 24, 0x98080000);
    put_le32(ram + 32, 0x98080000);
    put_le32(ram + 36, 1);
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        /* Start with the opposite carry so each SET/CLEAR has an effect. */
        bus.ctrl.carry = !cases[i].carry_in;
        put_le32(ram, cases[i].carry_in ? 0x58000400 : 0x60000400);
        put_le32(ram + 8, cases[i].instruction);
        scsi_reg_write(&bus, 0x34, cases[i].scratch);
        scsi_reg_write(&bus, 0x08, cases[i].sfbr);
        scsi_reg_write(&bus, 0x2c, 0);
        scsi_reg_write(&bus, 0x2f, 0x80);
        CHECK_EQ(scsi_reg_read(&bus, 0x34), cases[i].result_scratch);
        CHECK_EQ(scsi_reg_read(&bus, 0x08), cases[i].result_sfbr);
        CHECK_EQ(scsi_reg_read(&bus, 0x30), cases[i].carry_out);
        CHECK_EQ(scsi_reg_read(&bus, 0x0c), 0x84);
    }
}

static void test_scripts_live_registers(void)
{
    const uint32_t script[][2] = {
        {0x98080000, 0}, /* Leave SIR pending. */
        {0x700c0000, 0}, /* Read DSTAT into SFBR. */
        {0x68340000, 0}, /* Keep the first result. */
        {0x700c0000, 0}, /* The earlier read cleared SIR. */
        {0x780c0000, 0}, /* Writes to DSTAT are ignored. */
        {0x98080000, 0},
    };
    uint8_t ram[sizeof script];
    for (unsigned i = 0; i < sizeof script / sizeof script[0]; ++i) {
        put_le32(ram + 8 * i, script[i][0]);
        put_le32(ram + 8 * i + 4, script[i][1]);
    }
    scsi_bus bus;
    scsi_reset(&bus);
    scsi_set_dma_ram(&bus, ram, sizeof ram);
    scsi_reg_write(&bus, 0x2f, 0x80);
    scsi_reg_write(&bus, 0x3b, 4);
    CHECK_EQ(scsi_reg_read(&bus, 0x34), 0x84);
    CHECK_EQ(scsi_reg_read(&bus, 0x08), 0x80);
    CHECK_EQ(scsi_reg_read(&bus, 0x0c), 0x84);
}

static void test_scripts_wait_sigp(void)
{
    /* A signal may already be latched when WAIT RESELECT executes. */
    enum { HOST_SIGNAL, HOST_WRITE_ZERO, HOST_ACK, SCRIPT_SIGNAL };
    for (unsigned scenario = HOST_SIGNAL; scenario <= SCRIPT_SIGNAL; ++scenario) {
        uint8_t ram[40] = {0};
        put_le32(ram, scenario == SCRIPT_SIGNAL ? 0x78142000 : 0x7834ee00);
        put_le32(ram + 8, 0x50000000); /* WAIT RESELECT */
        put_le32(ram + 12, 0x80000018);
        put_le32(ram + 16, 0x98080000); /* Fallthrough must not execute. */
        put_le32(ram + 24, 0x78345a00);
        put_le32(ram + 32, 0x98080000);
        scsi_bus bus;
        scsi_reset(&bus);
        scsi_set_dma_ram(&bus, ram, sizeof ram);
        if (scenario != SCRIPT_SIGNAL) scsi_reg_write(&bus, 0x14, 0x20);
        if (scenario == HOST_WRITE_ZERO) scsi_reg_write(&bus, 0x14, 0);
        if (scenario == HOST_ACK) scsi_reg_read(&bus, 0x1a);
        scsi_reg_write(&bus, 0x2f, 0x80);
        if (scenario == HOST_ACK) {
            CHECK_EQ(scsi_reg_read(&bus, 0x34), 0xee);
            CHECK_EQ(scsi_reg_read(&bus, 0x14), 0);
            scsi_reg_write(&bus, 0x14, 0x20);
        }
        CHECK_EQ(scsi_reg_read(&bus, 0x34), 0x5a);
        CHECK_EQ(scsi_reg_read(&bus, 0x14), 0x21);
        scsi_reg_read(&bus, 0x1a); /* CTEST2 acknowledges SIGP only. */
        CHECK_EQ(scsi_reg_read(&bus, 0x14), 1);
    }
}

static void test_scripts_inquiry(void)
{
    uint8_t ram[256] = {0};
    scsi_bus b;
    scsi_reset(&b);
    bebox_disk disk = { .kind = BEBOX_MEDIA_DISK, .block_size = 512 };
    scsi_attach(&b, 0, &disk);
    const uint32_t script[][2] = {
        {0x40000000u, 0},          /* select target 0 */
        {0x02000006u, 0x80000080u},       /* command */
        {0x01000024u, 0x80000090u},       /* data in */
        {0x03000001u, 0x800000c0u},       /* status */
        {0x07000001u, 0x800000c1u},       /* message in */
        {0x98080000u, 0x12345678}, /* interrupt */
    };
    for (unsigned i = 0; i < sizeof script / sizeof script[0]; i++) {
        put_le32(ram + 8 + i * 8, script[i][0]);
        put_le32(ram + 12 + i * 8, script[i][1]);
    }
    ram[0x80] = 0x12;
    ram[0x84] = 36;
    ram[0xc0] = ram[0xc1] = 0xff;
    scsi_set_dma_ram(&b, ram, sizeof ram);
    scsi_io_write(&b, SCSI_IO_BASE + 0x39, 4); /* DIEN.SIR */
    scsi_io_write(&b, SCSI_IO_BASE + 0x2c, 8);
    scsi_io_write(&b, SCSI_IO_BASE + 0x2f, 0x80); /* DSP high byte starts execution */
    CHECK(memcmp(ram + 0xa0, "EMULATED DISK", 13) == 0);
    CHECK_EQ(ram[0xc0], 0);
    CHECK_EQ(ram[0xc1], 0);
    CHECK_EQ(b.ctrl.irq_pending, 1);
    uint8_t value = 0;
    scsi_io_read(&b, SCSI_IO_BASE + 0x14, &value);
    CHECK_EQ(value & 9, 9);
    CHECK_EQ(scsi_reg_read(&b, 0x0b), 0xa7);
    scsi_io_read(&b, SCSI_IO_BASE + 0x0c, &value);
    CHECK_EQ(value, 0x84);
    CHECK_EQ(b.ctrl.irq_pending, 0);

    /* SELECT is ignored while the target remains connected. Clearing ACK
     * after the completion message finally makes the bus free. */
    const unsigned tail = 8 + sizeof script;
    put_le32(ram + tail, 0x40010000u);
    put_le32(ram + tail + 8, 0x60000040u);
    put_le32(ram + tail + 16, 0x98080000u);
    scsi_reg_write(&b, 0x3b, 4);
    CHECK_EQ(scsi_reg_read(&b, 0x42), 0);
    CHECK_EQ(scsi_reg_read(&b, 0x43), 0);
    CHECK_EQ(scsi_reg_read(&b, 0x0b), 0);
    CHECK_EQ(scsi_reg_read(&b, 0x14) & 8, 0);
}

static void test_scripts_message_out(void)
{
    const uint32_t script[][2] = {
        {0x41000000u, 0},             /* SELECT with ATN */
        {0x60000008u, 0},             /* CLEAR ATN before the last MOVE */
        {0x06000000u, 0x80000040u},   /* MOVE MESSAGE OUT */
        {0x98080000u, 0},
    };
    const struct {
        uint8_t message[17];
        unsigned size;
        int phase, lun, residual, mismatch;
    } cases[] = {
        {{0x80, 0x20, 0x86, 0x82, 0x08}, 5, 2, 2, 0, 0},
        {{0x80, 0x06}, 2, -1, 0, 0, 0x04},
        {{0x80, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8}, 17, 2, 0, 1, 0x80},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        uint8_t ram[128] = {0};
        scsi_bus bus;
        scsi_reset(&bus);
        bebox_disk disk = {.kind = BEBOX_MEDIA_DISK, .block_size = 512};
        scsi_attach(&bus, 0, &disk);
        scsi_set_dma_ram(&bus, ram, 0x50); /* 16 mapped bytes from the DMA source. */
        for (unsigned j = 0; j < sizeof script / sizeof script[0]; ++j) {
            put_le32(ram + 8 * j, script[j][0]);
            put_le32(ram + 8 * j + 4, script[j][1]);
        }
        ram[16] = cases[i].size;
        if (cases[i].phase < 0) {
            put_le32(ram + 24, 0x02000006); /* COMMAND MOVE after ABORT. */
            put_le32(ram + 28, 0x80000040);
        }
        memcpy(ram + 0x40, cases[i].message, cases[i].size);
        scsi_reg_write(&bus, 0x2f, 0x80);
        CHECK_EQ(bus.ctrl.phase, cases[i].phase);
        CHECK_EQ(bus.ctrl.lun, cases[i].lun);
        CHECK_EQ(scsi_reg_read(&bus, 0x42), cases[i].mismatch);
        if (cases[i].residual) {
            CHECK_EQ(scsi_reg_read(&bus, 0x24), cases[i].residual);
            CHECK_EQ(scsi_reg_read(&bus, 0x28), 0x50);
        }
    }
}

static void test_scripts_disk_transfer(void)
{
    enum { TRANSFER = 32 * 1024, DATA = 0x100, SPLIT = 6001 };
    static uint8_t ram[DATA + TRANSFER], expected[TRANSFER];
    FILE *file = tmpfile();
    CHECK(file != NULL);
    if (!file) return;
    for (unsigned i = 0; i < sizeof expected; i++)
        expected[i] = (uint8_t)(i ^ (i >> 9));
    CHECK_EQ(fwrite(expected, 1, sizeof expected, file), sizeof expected);
    bebox_disk disk = {
        .kind = BEBOX_MEDIA_DISK, .fh = file, .block_size = 512,
        .blocks = TRANSFER / 512, .size_bytes = TRANSFER,
    };
    for (unsigned write = 0; write < 2; write++) {
        scsi_bus b;
        scsi_reset(&b);
        scsi_attach(&b, 0, &disk);
        scsi_set_dma_ram(&b, ram, sizeof ram);
        const uint32_t phase = write ? 0 : 0x01000000u;
        const uint32_t script[][2] = {
            {0x40000000u, 0}, {0x02000006u, 0x80000080u},
            {phase | SPLIT, 0x80000000u + DATA},
            {0x98080000u, 0x11223344},
            {phase | (TRANSFER - SPLIT), 0x80000000u + DATA + SPLIT},
            {0x03000001u, 0x800000c0u}, {0x07000001u, 0x800000c1u},
            {0x98080000u, 0x12345678},
        };
        for (unsigned i = 0; i < sizeof script / sizeof script[0]; i++) {
            put_le32(ram + i * 8, script[i][0]);
            put_le32(ram + i * 8 + 4, script[i][1]);
        }
        ram[0x80] = write ? 0x0a : 0x08;
        ram[0x84] = TRANSFER / 512;
        ram[0xc0] = 0xff;
        if (write) {
            for (unsigned i = 0; i < sizeof expected; i++) expected[i] ^= 0xff;
            memcpy(ram + DATA, expected, sizeof expected);
        }
        scsi_reg_write(&b, 0x2f, 0x80);
        CHECK_EQ(scsi_reg_read(&b, 0x0c), 0x84);
        CHECK_EQ(ram[0xc0], 0xff);
        if (write) {
            uint8_t unchanged[TRANSFER];
            CHECK_EQ(bebox_disk_read(&disk, 0, unchanged, TRANSFER), TRANSFER);
            for (unsigned i = 0; i < TRANSFER; i++)
                unchanged[i] ^= 0xff;
            CHECK(memcmp(unchanged, expected, sizeof expected) == 0);
        }
        scsi_reg_write(&b, 0x3b, 4);
        CHECK_EQ(scsi_reg_read(&b, 0x0c), 0x84);
        CHECK_EQ(ram[0xc0], 0);
        if (write) {
            CHECK_EQ(bebox_disk_read(&disk, 0, ram + DATA, TRANSFER), TRANSFER);
        }
        CHECK(memcmp(ram + DATA, expected, sizeof expected) == 0);
    }
    fclose(file);
}

static void test_scripts_write_abort_and_suspend(void)
{
    char image[] = "/tmp/bebox-scsi-image-XXXXXX";
    char save[] = "/tmp/bebox-scsi-save-XXXXXX";
    const int image_fd = mkstemp(image);
    const int save_fd = mkstemp(save);
    machine *m = calloc(1, sizeof *m);
    CHECK(image_fd >= 0 && save_fd >= 0 && m);
    if (image_fd >= 0 && save_fd >= 0 && m && ftruncate(image_fd, 1024) == 0 &&
        machine_init(m, 16, NULL, 0) == 0) {
        const int attached = machine_attach_scsi(m, 0, image) == 0;
        CHECK(attached);
        if (attached) {
            uint8_t *ram = m->bus.ram;
            scsi_bus *bus = &m->scsi;
            const uint32_t script[][2] = {
                {0x40000000, 0}, {0x02000006, 0x80000080},
                {700, 0x80000100}, {0x50000000, 0x80000038}, /* WAIT RESELECT */
                {0x58000008, 0}, {0x98080000, 0x11223344}, /* SET ATN, then stop */
                {0x06000001, 0x80000090}, {0x98080000, 0}, /* Unsupported message. */
                {0x07000001, 0x800000a0}, {0x98080000, 0x55667788},
            };
            for (unsigned i = 0; i < sizeof script / sizeof script[0]; ++i) {
                put_le32(ram + i * 8, script[i][0]);
                put_le32(ram + i * 8 + 4, script[i][1]);
            }
            ram[0x80] = 0x0a;
            ram[0x84] = 2;
            memset(ram + 0x100, 0xee, 1024);
            scsi_reg_write(bus, 0x2f, 0x80);
            scsi_reg_write(bus, 0x14, 0x80); /* ABRT */
            scsi_reg_write(bus, 0x14, 0x20); /* SIGP must not resume the aborted wait. */
            uint8_t unchanged[1024] = {0};
            uint8_t disk[sizeof unchanged];
            CHECK_EQ(pread(image_fd, disk, sizeof disk, 0), sizeof disk);
            CHECK(memcmp(disk, unchanged, sizeof disk) == 0);

            /* Start over with SET ATN after the first MOVE. The selected
             * target can request MESSAGE OUT while the write is pending. */
            put_le32(ram + 24, 0x80080000);
            put_le32(ram + 28, 0x80000020);
            scsi_reg_write(bus, 1, 8);
            scsi_reg_write(bus, 1, 0); /* Release the target before selecting again. */
            scsi_reg_write(bus, 0x2c, 0);
            scsi_reg_write(bus, 0x2f, 0x80);
            CHECK_EQ(scsi_reg_read(bus, 0x0e), 6);
            CHECK_EQ(native_state_save(save, m), 0);
            ram[0x90] = 1;
            scsi_reg_write(bus, 0x3b, 4);
            CHECK_EQ(scsi_reg_read(bus, 0x0e), 7);
            const int saved = native_state_save(save, m);
            CHECK_EQ(saved, 0);
            if (saved == 0) {
                FILE *file = fopen(save, "rb");
                CHECK(file != NULL);
                if (file) {
                    native_state_info info;
                    machine_free(m);
                    const int loaded = native_state_probe(file, &info) == 0 &&
                        machine_init(m, 16, NULL, 0) == 0 &&
                        machine_attach_scsi(m, 0, image) == 0 && native_state_load(file, m, &info) == 0;
                    CHECK(loaded);
                    if (loaded) {
                        scsi_reg_write(&m->scsi, 0x3b, 4);
                        CHECK_EQ(m->bus.ram[0xa0], 7);
                        CHECK_EQ(scsi_reg_read(&m->scsi, 0x0e), 2);
                        CHECK_EQ(m->scsi.ctrl.data_pos, 700);
                    }
                    fclose(file);
                }
            }
            CHECK_EQ(pread(image_fd, disk, sizeof disk, 0), sizeof disk);
            CHECK(memcmp(disk, unchanged, sizeof disk) == 0);
        }
        machine_free(m);
    } else {
        CHECK(0);
    }
    free(m);
    if (image_fd >= 0) { close(image_fd); unlink(image); }
    if (save_fd >= 0) { close(save_fd); unlink(save); }
}

static void test_inquiry_unconfigured_lun(void)
{
    scsi_bus b;
    setup(&b);
    const uint8_t cdb[] = {0x12, 0x20, 0, 0, 36, 0};
    run_cdb(&b, cdb, sizeof cdb);
    CHECK_EQ(b.ctrl.status, 0);
    CHECK_EQ(b.ctrl.data_len, 36);
    CHECK_EQ(b.ctrl.data[0], 0x7f);
}

static void test_cd_media_change(void)
{
    scsi_bus b;
    scsi_reset(&b);
    bebox_disk first = { .kind = BEBOX_MEDIA_CDROM, .block_size = 2048, .blocks = 12 };
    bebox_disk second = { .kind = BEBOX_MEDIA_CDROM, .block_size = 2048, .blocks = 25 };
    const uint8_t inquiry[] = {0x12, 0, 0, 0, 36, 0};
    const uint8_t ready[6] = {0};
    const uint8_t sense[] = {3, 0, 0, 0, 18, 0};
    const uint8_t eject[] = {0x1b, 0, 0, 0, 2, 0};
    const uint8_t capacity[10] = {0x25};
    scsi_attach(&b, 1, &first);
    b.ctrl.sel_id = 1;
    run_cdb(&b, ready, sizeof ready);
    CHECK_EQ(b.ctrl.status, 0);

    run_cdb(&b, eject, sizeof eject);
    CHECK_EQ(b.ctrl.status, 0);
    run_cdb(&b, capacity, sizeof capacity);
    CHECK_EQ(b.ctrl.status, 2);
    CHECK_EQ(b.ctrl.data_len, 0);
    run_cdb(&b, sense, sizeof sense);
    CHECK_EQ(b.ctrl.data[2], 2);
    CHECK_EQ(b.ctrl.data[12], 0x3a);
    run_cdb(&b, inquiry, sizeof inquiry);
    CHECK_EQ(b.ctrl.data[0], 5);
    CHECK_EQ(b.ctrl.data[1], 0x80);

    b.ctrl.sel_id = -1;
    CHECK_EQ(scsi_change_cd(&b, 1, &second), 0);
    b.ctrl.sel_id = 1;
    run_cdb(&b, inquiry, sizeof inquiry);
    CHECK_EQ(b.ctrl.status, 0);
    run_cdb(&b, ready, sizeof ready);
    CHECK_EQ(b.ctrl.status, 2);
    run_cdb(&b, sense, sizeof sense);
    CHECK_EQ(b.ctrl.data[2], 6);
    CHECK_EQ(b.ctrl.data[12], 0x28);
    run_cdb(&b, capacity, sizeof capacity);
    CHECK_EQ(b.ctrl.status, 0);
    CHECK_EQ(b.ctrl.data[3], 24);

    b.ctrl.phase = 1;
    CHECK_EQ(scsi_change_cd(&b, 1, &first), -1);
    CHECK(b.tgt[1].disk == &second);
}

int main(void)
{
    static const uint8_t disk_bytes[8 * 512] = {0x12, 0x34};
    if (bebox_disk_open_memory(&g_disk, "readonly.img", disk_bytes, sizeof disk_bytes) != 0)
        return 1;

    test_ports();
    test_scripts_inquiry();
    test_scripts_message_out();
    test_scripts_memory_to_io();
    test_scripts_register_alu();
    test_scripts_live_registers();
    test_scripts_wait_sigp();
    test_scripts_disk_transfer();
    test_scripts_write_abort_and_suspend();
    test_inquiry_unconfigured_lun();
    test_no_media();
    test_cd_media_change();
    test_cd_mode_commands();
    test_maintenance_commands();
    test_synchronize_cache();
    test_cd_read_toc();
    test_multitrack_cd();
    test_ready_and_capacity();
    test_inquiry_string();
    test_read6();
    test_write_rejected();

    bebox_disk_close(&g_disk);

    printf("test_scsi: %d checks, %d failures\n",
           checks, failures);
    return failures ? 1 : 0;
}
