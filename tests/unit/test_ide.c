/*
 * IDE register and PIO expectations come from original probes. Ports 0x1f0-0x1f7
 * and 0x170-0x177 share register dispatch via (port & 7).
 */

#include "core/ide.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;
static int checks;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
        checks++;                                                            \
    } while (0)

#define CHECK_EQ(got, want)                                                  \
    do {                                                                     \
        long long g = (long long)(got);                                       \
        long long w = (long long)(want);                                      \
        if (g != w) {                                                        \
            fprintf(stderr, "FAIL %s:%d: got %lld want %lld\n",               \
                    __FILE__, __LINE__, g, w);                               \
            failures++;                                                      \
        }                                                                    \
        checks++;                                                            \
    } while (0)

typedef struct {
    bebox_disk m;
    FILE      *fh;
} fake_media;

/* Use a file-backed disk to exercise normal PIO reads. */
static int make_media(fake_media *fm, unsigned sectors, uint8_t fill)
{
    char path[] = "/tmp/bebox_ide_XXXXXX";
    const int fd = mkstemp(path);
    if (fd < 0) return -1;

    uint8_t sec[512];
    memset(sec, fill, sizeof(sec));
    int ok = 1;
    for (unsigned i = 0; i < sectors; i++)
        if (write(fd, sec, sizeof(sec)) != (ssize_t)sizeof(sec)) { ok = 0; break; }
    close(fd);
    if (!ok) { unlink(path); return -1; }

    memset(&fm->m, 0, sizeof(fm->m));
    if (bebox_disk_open(&fm->m, path) != 0) { unlink(path); return -1; }
    return 0;
}

static void test_claims(void)
{
    for (unsigned p = 0x1f0; p <= 0x1f7; p++) CHECK(ide_claims((uint16_t)p));
    CHECK(!ide_claims(0x1f8));
    CHECK(!ide_claims(0x1ef));
    /* The original claims 0x1f7 and logs "io: unmapped read 01f8" for 0x1f8. */
    CHECK(!ide_claims(0x170));
    CHECK(!ide_claims(0x20));
}

static void test_reset_baseline(void)
{
    ide_dev d;
    ide_reset(&d);

    CHECK_EQ(d.status, 0x50);
    CHECK_EQ(d.error, 0x01);
    CHECK_EQ(d.count, 0x01);
    /*
     * After reset the effective LBA is zero, even though port 0x1f3 initially
     * mirrors the sector count.
     */
    CHECK_EQ(d.lba[0], 0x00);
    CHECK_EQ(d.lba[1], 0x00);
    CHECK_EQ(d.lba[2], 0x00);

    uint8_t r0 = 0;
    ide_io_read(&d, 0x1f3, &r0, 0);
    CHECK_EQ(r0, 0x01);
    CHECK_EQ(d.drive, 0x00);
    CHECK_EQ(d.present, 0);
}

static void test_registers(void)
{
    ide_dev d;
    ide_reset(&d);

    ide_io_write(&d, 0x1f2, 0x02, 0);
    ide_io_write(&d, 0x1f3, 0x11, 0);
    ide_io_write(&d, 0x1f4, 0x22, 0);
    ide_io_write(&d, 0x1f5, 0x33, 0);
    ide_io_write(&d, 0x1f6, 0xe0, 0);

    uint8_t v;
    ide_io_read(&d, 0x1f2, &v, 0); CHECK_EQ(v, 0x02);
    ide_io_read(&d, 0x1f3, &v, 0); CHECK_EQ(v, 0x11);
    ide_io_read(&d, 0x1f4, &v, 0); CHECK_EQ(v, 0x22);
    ide_io_read(&d, 0x1f5, &v, 0); CHECK_EQ(v, 0x33);

    /* Device writes force bits 7 and 5 on. A zero write exposes the forced bits. */
    CHECK_EQ(d.drive, 0xe0);
    ide_io_write(&d, 0x1f6, 0x00, 0);
    CHECK_EQ(d.drive, 0xa0);

    ide_io_write(&d, 0x1f1, 0x7f, 0);
    ide_io_read(&d, 0x1f1, &v, 0); CHECK_EQ(v, 0x7f);
}

static void test_cmd_read(void)
{
    fake_media fm;
    if (make_media(&fm, 4, 0xaa) != 0) {
        fprintf(stderr, "FAIL cannot create media\n");
        failures++; checks++;
        return;
    }

    ide_dev d;
    ide_reset(&d);
    ide_attach(&d, &fm.m);
    CHECK_EQ(d.present, 1);

    /* Original READ sequence: drive=e0, count=1, lba=0, cmd=20. */
    ide_io_write(&d, 0x1f6, 0xe0, 0);
    ide_io_write(&d, 0x1f2, 0x01, 0);
    ide_io_write(&d, 0x1f7, IDE_CMD_READ, 0);

    CHECK_EQ(d.cmd, IDE_CMD_READ);
    CHECK_EQ(d.status, 0x58);
    CHECK_EQ(d.remaining, 0);      /* count=1 -> remaining=0 */

    uint8_t v;
    ide_io_read(&d, 0x1f0, &v, 0);
    CHECK_EQ(v, 0xaa);
    ide_io_read(&d, 0x1f0, &v, 0);
    CHECK_EQ(v, 0xaa);

    bebox_disk_close(&fm.m);
}

static void test_multi_sector(void)
{
    fake_media fm;
    if (make_media(&fm, 8, 0xbb) != 0) { failures++; checks++; return; }

    ide_dev d;
    ide_reset(&d);
    ide_attach(&d, &fm.m);

    ide_io_write(&d, 0x1f6, 0xe0, 0);
    ide_io_write(&d, 0x1f2, 0x02, 0);
    ide_io_write(&d, 0x1f7, IDE_CMD_READ, 0);
    CHECK_EQ(d.remaining, 1);
    uint8_t value;
    ide_io_read(&d, 0x1f7, &value, 0);
    CHECK_EQ(d.irq_pending, 0);
    for (unsigned i = 0; i < 512; i++) ide_io_read(&d, 0x1f0, &value, 0);
    CHECK_EQ(d.remaining, 0);
    CHECK_EQ(d.buf_pos, 0);
    CHECK_EQ(d.status, 0x58);
    CHECK_EQ(d.irq_pending, 1);
    ide_io_read(&d, 0x1f7, &value, 0);
    for (unsigned i = 0; i < 512; i++) ide_io_read(&d, 0x1f0, &value, 0);
    CHECK_EQ(d.status, 0x50);
    CHECK_EQ(d.irq_pending, 0);


    bebox_disk_close(&fm.m);
}

static void test_task_file_address(void)
{
    fake_media fm;
    if (make_media(&fm, 4, 0) != 0) { CHECK(0); return; }
    ide_dev d;
    ide_reset(&d);
    ide_attach(&d, &fm.m);
    const struct { uint8_t drive, low, mid, high; uint32_t lba; } cases[] = {
        {0xe1, 0x23, 0x45, 0x67, 0x01674523},
        {0xa3, 5, 2, 0, (2 * 16 + 3) * 63 + 4},
        {0xa0, 0, 0, 0, 0},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        ide_io_write(&d, 0x1f6, cases[i].drive, 0);
        ide_io_write(&d, 0x1f3, cases[i].low, 0);
        ide_io_write(&d, 0x1f4, cases[i].mid, 0);
        ide_io_write(&d, 0x1f5, cases[i].high, 0);
        ide_io_write(&d, 0x1f7, IDE_CMD_READ, 0);
        CHECK_EQ(d.lba_addr, cases[i].lba);
    }
    unlink(fm.m.path);
    bebox_disk_close(&fm.m);
}

static void test_read_sector_errors(void)
{
    fake_media fm;
    if (make_media(&fm, 2, 0x59) != 0) { CHECK(0); return; }
    const int truncated = truncate(fm.m.path, 512 + 16);
    CHECK_EQ(truncated, 0);
    unlink(fm.m.path);
    if (truncated != 0) {
        bebox_disk_close(&fm.m);
        return;
    }

    ide_dev d;
    uint8_t value;
    ide_reset(&d);
    ide_attach(&d, &fm.m);
    ide_io_write(&d, 0x1f6, 0xe0, 0);
    ide_io_write(&d, 0x1f3, 1, 0);
    ide_io_write(&d, 0x1f7, IDE_CMD_READ, 0);
    CHECK_EQ(d.irq_pending, 1);
    ide_io_read(&d, 0x1f7, &value, 0);
    CHECK_EQ(value, 0x51);
    ide_io_read(&d, 0x1f1, &value, 0);
    CHECK_EQ(value, 0x40);
    ide_io_read(&d, 0x1f0, &value, 0);
    CHECK_EQ(value, 0xff);

    ide_io_write(&d, 0x1f3, 0, 0);
    ide_io_write(&d, 0x1f2, 2, 0);
    ide_io_write(&d, 0x1f7, 0x21, 0);
    ide_io_read(&d, 0x1f7, &value, 0);
    CHECK_EQ(value, 0x58);
    for (unsigned i = 0; i < 512; ++i) {
        ide_io_read(&d, 0x1f0, &value, 0);
        if (value != 0x59) { CHECK_EQ(value, 0x59); break; }
    }
    CHECK_EQ(d.irq_pending, 1);
    ide_io_read(&d, 0x1f7, &value, 0);
    CHECK_EQ(value, 0x51);
    ide_io_read(&d, 0x1f1, &value, 0);
    CHECK_EQ(value, 0x40);
    ide_io_read(&d, 0x1f3, &value, 0);
    CHECK_EQ(value, 1);
    ide_io_read(&d, 0x1f0, &value, 0);
    CHECK_EQ(value, 0xff);
    CHECK_EQ(d.remaining, 0);

    ide_io_write(&d, 0x1f3, 2, 0);
    ide_io_write(&d, 0x1f7, IDE_CMD_READ, 0);
    ide_io_read(&d, 0x1f7, &value, 0);
    CHECK_EQ(value, 0x51);
    ide_io_read(&d, 0x1f1, &value, 0);
    CHECK_EQ(value, 0x10);
    bebox_disk_close(&fm.m);
}

static void test_cmd_identify(void)
{
    fake_media fm;
    if (make_media(&fm, 4, 0) != 0) { CHECK(0); return; }
    ide_dev d;
    ide_reset(&d);
    ide_attach(&d, &fm.m);
    ide_io_write(&d, 0x1f7, 0xa1, 0); /* Probe for an ATAPI device on an ATA disk. */
    CHECK_EQ(d.status, 0x51);
    CHECK_EQ(d.error, 4);
    ide_io_write(&d, 0x1f2, 0x00, 0);
    ide_io_write(&d, 0x1f7, IDE_CMD_IDENTIFY, 0);
    CHECK_EQ(d.status, 0x58);
    CHECK_EQ(d.remaining, 0);
    CHECK_EQ(d.buf[0], 0x40);
    CHECK_EQ(d.buf[120], 4);
    CHECK_EQ(d.buf[167] & 0xd0, 0x50);
    CHECK(memcmp(d.buf + 54, "EBOB XMELUTADED SI K", 20) == 0);
    for (unsigned i = 0; i < 512; i++) {
        uint8_t byte;
        ide_io_read(&d, 0x1f0, &byte, 0);
    }
    CHECK_EQ(d.status, 0x50);
    unlink(fm.m.path);
    bebox_disk_close(&fm.m);
}

/* The original leaves ERR clear for a probe of an empty slot. */

static void test_bad_command(void)
{
    ide_dev d;
    ide_reset(&d);

    ide_io_write(&d, 0x1f7, 0x99, 0);

    CHECK_EQ(d.cmd, 0x99);
    CHECK_EQ(d.status, 0x50);
    CHECK_EQ(d.error, 0x00);
    CHECK_EQ(d.remaining, 0);
}

static void test_attached_command_completion(void)
{
    uint8_t sector[512] = {0};
    bebox_disk media;
    CHECK_EQ(bebox_disk_open_writable_memory(&media, "pio", sector, sizeof sector), 0);
    ide_dev d;
    ide_reset(&d);
    ide_attach(&d, &media);
    /* Exercise the entire command byte, including DMA, PACKET and LBA48.
     * Commands with their own data, mode or flush tests are covered separately. */
    for (unsigned op = 0; op <= 0xff; ++op) {
        switch (op) {
        case 0x20: case 0x21: case 0x30: case 0x31:
        case 0xc4: case 0xc5: case 0xc6: case 0xe7: case 0xec: case 0xef:
            continue;
        }
        ide_io_write(&d, 0x1f7, 0xec, 0);
        uint8_t status;
        ide_io_read(&d, 0x1f7, &status, 0);
        ide_io_write(&d, 0x1f7, op, 0);
        CHECK_EQ(d.status, 0x51);
        CHECK_EQ(d.error, 4);
        CHECK_EQ(d.irq_pending, 1);
        CHECK_EQ(d.buf_len, 0);
        CHECK_EQ(d.remaining, 0);
    }
    for (unsigned mode = 0; mode <= 255; ++mode) {
        const int pio = mode < 2 || (mode >= 8 && mode <= 10);
        ide_io_write(&d, 0x1f1, 3, 0);
        ide_io_write(&d, 0x1f2, mode, 0);
        ide_io_write(&d, 0x1f7, 0xef, 0);
        CHECK_EQ(d.status, pio ? 0x50 : 0x51);
        CHECK_EQ(d.error, pio ? 0 : 4);
    }
    ide_io_write(&d, IDE_DEVCTL_PORT, 2, 0);
    ide_io_write(&d, 0x1f1, 2, 0);
    ide_io_write(&d, 0x1f7, 0xef, 0);
    CHECK_EQ(d.error, 4);
    CHECK_EQ(d.irq_pending, 0);
    bebox_disk_close(&media);
}

static void test_flush_cache(void)
{
    fake_media fm;
    if (make_media(&fm, 2, 0) != 0) { CHECK(0); return; }
    unlink(fm.m.path);
    ide_dev d;
    ide_reset(&d);
    ide_attach(&d, &fm.m);
    ide_io_write(&d, 0x1f7, 0xe7, 0);
    CHECK_EQ(d.status, 0x50);
    CHECK_EQ(d.error, 0);
    CHECK_EQ(d.irq_pending, 1);
    ide_io_write(&d, IDE_DEVCTL_PORT, 2, 0);
    ide_io_write(&d, 0x1f7, 0xe7, 0);
    CHECK_EQ(d.irq_pending, 0);
    bebox_disk_close(&fm.m);

    /* A pipe accepts buffered output but cannot sync it to a disk. */
    int fds[2];
    if (pipe(fds) != 0) { CHECK(0); return; }
    FILE *sink = fdopen(fds[1], "wb");
    CHECK(sink != NULL);
    if (sink) {
        bebox_disk disk = {.fh = sink, .kind = BEBOX_MEDIA_DISK};
        ide_attach(&d, &disk);
        ide_io_write(&d, IDE_DEVCTL_PORT, 0, 0);
        ide_io_write(&d, 0x1f7, 0xe7, 0);
        CHECK_EQ(d.status, 0x51);
        CHECK_EQ(d.error, 4);
        CHECK_EQ(d.irq_pending, 1);
        bebox_disk_close(&disk);
    } else close(fds[1]);
    close(fds[0]);
}

static void test_no_media(void)
{
    ide_dev d;
    ide_reset(&d);
    CHECK_EQ(d.present, 0);

    uint8_t v;
    ide_io_read(&d, 0x1f0, &v, 0);
    CHECK_EQ(v, 0xff);

    ide_io_write(&d, 0x1f7, IDE_CMD_READ, 0);
    CHECK_EQ(d.status, 0x51);
    CHECK_EQ(d.error, 0x04);
}

static void test_foreign_ports(void)
{
    ide_dev d;
    ide_reset(&d);

    CHECK_EQ(ide_io_write(&d, 0x1f8, 0xff, 0), 0);
    CHECK_EQ(ide_io_write(&d, 0x20, 0xff, 0), 0);

    uint8_t v = 0;
    CHECK_EQ(ide_io_read(&d, 0x1f8, &v, 0), 0);
    CHECK_EQ(v, 0);   /* An unclaimed read leaves the caller's output untouched. */
}

static void test_cmd_write(void)
{
    fake_media fm;
    if (make_media(&fm, 4, 0x00) != 0) { failures++; checks++; return; }

    ide_dev d;
    ide_reset(&d);
    ide_attach(&d, &fm.m);

    ide_io_write(&d, 0x1f6, 0xe0, 0);
    ide_io_write(&d, 0x1f2, 0x01, 0);
    ide_io_write(&d, 0x1f7, IDE_CMD_WRITE, 0);

    CHECK_EQ(d.cmd, IDE_CMD_WRITE);
    CHECK_EQ(d.status, 0x58);
    /* The original starts WRITE remaining at count and READ remaining at count - 1. */
    CHECK_EQ(d.remaining, 1);
    CHECK_EQ(d.buf_len, 512);

    ide_io_write(&d, 0x1f0, 0x5a, 0);
    CHECK_EQ(d.buf[0], 0x5a);

    bebox_disk_close(&fm.m);
}

static void test_write_protected_media(void)
{
    uint8_t sector[512] = {0x5a};
    bebox_disk disk;
    CHECK_EQ(bebox_disk_open_memory(&disk, "protected.img", sector, sizeof sector), 0);
    ide_dev d;
    ide_reset(&d);
    ide_attach(&d, &disk);
    ide_io_write(&d, 0x1f6, 0xe0, 0);
    ide_io_write(&d, 0x1f7, IDE_CMD_WRITE, 0);
    CHECK_EQ(d.status, 0x58);
    for (unsigned i = 0; i < sizeof sector; i++) ide_io_write(&d, 0x1f0, 0x12, 0);
    CHECK_EQ(d.status, 0x51);
    CHECK_EQ(d.error, 4);
    CHECK_EQ(d.remaining, 0);
    CHECK_EQ(d.irq_pending, 1);
    CHECK_EQ(sector[0], 0x5a);
    bebox_disk_close(&disk);
}

static void test_block_pio(void)
{
    fake_media media;
    if (make_media(&media, 32, 0x71) != 0) { CHECK(0); return; }
    ide_dev d;
    ide_reset(&d);
    ide_attach(&d, &media.m);
    ide_io_write(&d, 0x1f6, 0xe0, 0);
    ide_io_write(&d, 0x1f3, 8, 0);
    ide_io_write(&d, 0x1f2, 4, 0);
    ide_io_write(&d, 0x1f7, 0xc6, 0); /* SET MULTIPLE MODE */
    uint8_t value = 0;
    ide_io_read(&d, 0x1f7, &value, 0);
    CHECK_EQ(value, 0x50);
    ide_io_write(&d, 0x1f2, 5, 0);
    ide_io_write(&d, 0x1f7, 0xc4, 0);
    CHECK_EQ(d.buf_len, 2048);
    CHECK_EQ(d.remaining, 1);
    CHECK_EQ(d.lba[0], 11);
    ide_io_read(&d, 0x1f7, &value, 0);
    for (unsigned i = 0; i < 2048; ++i) {
        ide_io_read(&d, 0x1f0, &value, 0);
        if (value != 0x71) { CHECK_EQ(value, 0x71); break; }
        if (i == 511) CHECK_EQ(d.irq_pending, 0);
    }
    CHECK_EQ(d.irq_pending, 1);
    CHECK_EQ(d.buf_len, 512);
    CHECK_EQ(d.lba[0], 12);

    ide_io_write(&d, 0x1f3, 8, 0);
    ide_io_write(&d, 0x1f2, 5, 0);
    ide_io_read(&d, 0x1f7, &value, 0);
    ide_io_write(&d, 0x1f7, 0xc5, 0);
    CHECK_EQ(d.irq_pending, 0);
    for (unsigned i = 0; i < 2048; ++i) ide_io_write(&d, 0x1f0, 0xa5, 0);
    CHECK_EQ(d.irq_pending, 1);
    CHECK_EQ(d.buf_len, 512);
    CHECK_EQ(d.lba[0], 11);
    for (unsigned i = 0; i < 512; ++i) ide_io_write(&d, 0x1f0, 0xf6, 0);
    CHECK_EQ(d.status, 0x50);
    uint8_t sectors[2560];
    CHECK_EQ(bebox_disk_read(&media.m, 8, sectors, sizeof sectors), sizeof sectors);
    for (unsigned i = 0; i < sizeof sectors; ++i) {
        const uint8_t expected = i < 2048 ? 0xa5 : 0xf6;
        if (sectors[i] != expected) { CHECK_EQ(sectors[i], expected); break; }
    }
    unlink(media.m.path);
    bebox_disk_close(&media.m);
}

int main(void)
{
    test_claims();
    test_reset_baseline();
    test_registers();
    test_cmd_read();
    test_multi_sector();
    test_read_sector_errors();
    test_cmd_identify();
    test_task_file_address();
    test_bad_command();
    test_flush_cache();
    test_attached_command_completion();
    test_no_media();
    test_foreign_ports();
    test_cmd_write();
    test_write_protected_media();
    test_block_pio();

    if (failures) {
        fprintf(stderr, "test_ide: %d failure(s) out of %d checks\n",
                failures, checks);
        return 1;
    }
    printf("test_ide: all %d checks passed\n", checks);
    return 0;
}
