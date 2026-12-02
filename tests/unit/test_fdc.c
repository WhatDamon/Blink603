/*
 * Original I/O traces show MSR=0x80 at reset (RQM), followed by 0x90 (RQM|CB) when
 * the FIFO accepts command byte 0x13.
 */
#include "core/fdc.h"

#include <stdio.h>
#include <string.h>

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

static void test_orig_sequence(void)
{
    fdc_dev d;
    uint8_t v = 0;

    fdc_reset(&d);

    CHECK_EQ(fdc_io_read(&d, 0x3f4, &v), 1);
    CHECK_EQ(v, 0x80);

    CHECK_EQ(fdc_io_write(&d, 0x3f5, 0x13), 1);

    /*
     * Busy may clear when a command completes. The old incorrect value 0xa0
     * indicated a spurious NDMA bit.
     */
    CHECK_EQ(fdc_io_read(&d, 0x3f4, &v), 1);
    CHECK_EQ(v, 0x90);
    CHECK_EQ(v & 0x20, 0);
}

static void test_ports(void)
{
    fdc_dev d;
    uint8_t v;
    fdc_reset(&d);

    for (unsigned p = 0x3f0; p <= 0x3f7; p++)
        CHECK_EQ(fdc_io_read(&d, (uint16_t)p, &v), 1);

    CHECK_EQ(fdc_io_read(&d, 0x3f8, &v), 0);
    CHECK_EQ(fdc_io_read(&d, 0x2f8, &v), 0);
    CHECK_EQ(fdc_io_write(&d, 0x3e8, 0x00), 0);
}

static void test_dor_reset(void)
{
    fdc_dev d;
    uint8_t v;
    fdc_reset(&d);

    /* The falling edge leaves the command phase accessible. */
    fdc_io_write(&d, 0x3f2, 0x00);
    CHECK_EQ(fdc_io_read(&d, 0x3f4, &v), 1);
    CHECK_EQ(v, FDC_MSR_RQM);

    /* DOR bit 2 releases reset. */
    fdc_io_write(&d, 0x3f2, 0x0c);
    CHECK_EQ(fdc_io_read(&d, 0x3f4, &v), 1);
    CHECK_EQ(v & 0x20, 0);
    CHECK(v & FDC_MSR_RQM);
}

static void test_no_ndma_ever(void)
{
    fdc_dev d;
    uint8_t v;
    static const uint8_t cmds[] = {0x03, 0x04, 0x07, 0x08, 0x0a, 0x13, 0x0f};

    for (unsigned i = 0; i < sizeof cmds; i++) {
        fdc_reset(&d);
        fdc_io_write(&d, 0x3f5, cmds[i]);
        v = 0;
        fdc_io_read(&d, 0x3f4, &v);
        CHECK_EQ(v & 0x20, 0);
    }
}

static uint8_t read_reg(fdc_dev *d, unsigned offset)
{
    uint8_t value = 0;
    CHECK_EQ(fdc_io_read(d, FDC_PORT_BASE + offset, &value), 1);
    return value;
}

static void command(fdc_dev *d, const uint8_t *bytes, size_t size)
{
    for (size_t i = 0; i < size; ++i)
        CHECK_EQ(fdc_io_write(d, FDC_PORT_BASE + 5, bytes[i]), 1);
}

static void result(fdc_dev *d, const uint8_t *expected, size_t size)
{
    CHECK_EQ(read_reg(d, 4), 0xd0);
    for (size_t i = 0; i < size; ++i) CHECK_EQ(read_reg(d, 5), expected[i]);
    CHECK_EQ(read_reg(d, 4), 0x80);
    CHECK_EQ(read_reg(d, 5), 0xff);
}

#define COMMAND(d, ...) command((d), (const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__}))
#define RESULT(d, ...) result((d), (const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__}))

static void test_drive_state_and_results(void)
{
    fdc_dev d;
    fdc_reset(&d);
    CHECK_EQ(read_reg(&d, 0), 0xff);
    CHECK_EQ(read_reg(&d, 1), 0xff);
    CHECK_EQ(read_reg(&d, 2), 0);
    fdc_io_write(&d, 0x3f7, 3);
    CHECK_EQ(read_reg(&d, 7), 0);
    fdc_io_write(&d, 0x3f2, 0x0e);
    CHECK_EQ(read_reg(&d, 2), 0x0e);
    fdc_tick(&d, 999);
    CHECK_EQ(d.irq_pending, 0);
    fdc_tick(&d, 1);
    CHECK_EQ(d.irq_pending, 1);
    for (unsigned drive = 0; drive < 4; ++drive) {
        COMMAND(&d, 8);
        CHECK_EQ(d.irq_pending, 0);
        RESULT(&d, 0xc0 + drive, 0);
    }
    COMMAND(&d, 8);
    RESULT(&d, 0xc0, 0);
    COMMAND(&d, 8);
    RESULT(&d, 0x80);

    COMMAND(&d, 0x0f, 1, 42);
    CHECK_EQ(read_reg(&d, 4), 0x80);
    fdc_tick(&d, 19999);
    CHECK_EQ(d.irq_pending, 0);
    fdc_tick(&d, 1);
    CHECK_EQ(d.irq_pending, 1);
    COMMAND(&d, 8);
    RESULT(&d, 0x21, 42);
    COMMAND(&d, 0x0f, 0, 7);
    COMMAND(&d, 8);
    RESULT(&d, 0x20, 7);
    fdc_tick(&d, 20000);
    CHECK_EQ(d.irq_pending, 0);
    COMMAND(&d, 0x0e);
    RESULT(&d, 7, 42, 0, 0, 0, 0, 0, 0, 0, 0);
    COMMAND(&d, 4, 2);
    RESULT(&d, 0x32);
    COMMAND(&d, 4, 1);
    RESULT(&d, 0x21);

    COMMAND(&d, 0x46, 1, 0x12, 1, 5, 2, 0x12, 0x1b, 0xff);
    CHECK_EQ(d.irq_pending, 1);
    COMMAND(&d, 0x10);
    CHECK_EQ(read_reg(&d, 5), 0x41);
    CHECK_EQ(d.irq_pending, 0);
    RESULT(&d, 1, 0, 0x12, 1, 5, 2);
    COMMAND(&d, 0x4a, 2);
    RESULT(&d, 0x42, 1, 0, 0x12, 1, 5, 2);
    COMMAND(&d, 0x14);
    RESULT(&d, 0);
    COMMAND(&d, 0x94);
    RESULT(&d, 0x10);
    COMMAND(&d, 0xf1);
    RESULT(&d, 0x80);

    COMMAND(&d, 7, 1);
    COMMAND(&d, 8);
    RESULT(&d, 0x21, 0);
    fdc_io_write(&d, 0x3f4, 0x80);
    COMMAND(&d, 8);
    RESULT(&d, 0xc0, 7);

    /* A recalibration started with reset polling pending needs its own IRQ edge. */
    fdc_io_write(&d, 0x3f2, 0);
    fdc_io_write(&d, 0x3f2, 0x0d);
    fdc_tick(&d, 1000);
    CHECK_EQ(d.irq_pending, 1);
    COMMAND(&d, 0x07, 1);
    CHECK_EQ(d.irq_pending, 0);
    fdc_tick(&d, 19999);
    CHECK_EQ(d.irq_pending, 0);
    fdc_tick(&d, 1);
    CHECK_EQ(d.irq_pending, 1);
}

enum { SECTOR_SIZE = 512, DMA_PAGE = 0x10000 };
static uint8_t floppy_hd[80 * 2 * 18 * SECTOR_SIZE];
static uint8_t floppy_dd[80 * 2 * 9 * SECTOR_SIZE];

/* One DMA page with a guard for incorrect page addressing. */
static uint8_t ram[DMA_PAGE];

static int bus_read(void *user, uint32_t address, uint8_t *out)
{
    if (address < DMA_PAGE || address >= DMA_PAGE + sizeof ram) return -1;
    *out = ((uint8_t *)user)[address - DMA_PAGE];
    return 0;
}

static int bus_write(void *user, uint32_t address, uint8_t value)
{
    if (address < DMA_PAGE || address >= DMA_PAGE + sizeof ram) return -1;
    ((uint8_t *)user)[address - DMA_PAGE] = value;
    return 0;
}

static void dma_reg(dma_dev *dma, unsigned offset, unsigned value)
{
    CHECK_EQ(dma_io_write(dma, 0x0c, 0), 1);
    CHECK_EQ(dma_io_write(dma, offset, value & 0xff), 1);
    CHECK_EQ(dma_io_write(dma, offset, value >> 8), 1);
}

static unsigned dma_read_reg(dma_dev *dma, unsigned offset)
{
    uint8_t low = 0, high = 0;
    CHECK_EQ(dma_io_write(dma, 0x0c, 0), 1);
    CHECK_EQ(dma_io_read(dma, offset, &low), 1);
    CHECK_EQ(dma_io_read(dma, offset, &high), 1);
    return low | ((unsigned)high << 8);
}

static void dma_program(dma_dev *dma, unsigned mode, unsigned address, unsigned length)
{
    CHECK_EQ(dma_io_write(dma, 0x0a, 6), 1);
    CHECK_EQ(dma_io_write(dma, 0x81, 1), 1);
    CHECK_EQ(dma_io_write(dma, 0x0b, mode | 2), 1);
    dma_reg(dma, 4, address);
    dma_reg(dma, 5, length - 1);
}

static void dma_run(fdc_dev *fdc, dma_dev *dma)
{
    fdc_run_dma(fdc, dma, bus_read, bus_write, ram);
}

static void test_media_status_and_read_id(void)
{
    bebox_disk disk;
    fdc_dev fdc;
    fdc_reset(&fdc);
    CHECK_EQ(bebox_disk_open_memory(&disk, "720K", floppy_dd, sizeof floppy_dd), 0);
    CHECK(fdc_accepts_media(&disk));
    CHECK(!fdc_accepts_media(NULL));
    disk.size_bytes -= SECTOR_SIZE;
    CHECK(!fdc_accepts_media(&disk));
    disk.size_bytes += SECTOR_SIZE;
    fdc_attach(&fdc, &disk);

    fdc_io_write(&fdc, 0x3f2, 0x0c);
    COMMAND(&fdc, 0x4a, 0);
    RESULT(&fdc, 0x40, 1, 0, 0, 0, 0, 2);
    fdc_io_write(&fdc, 0x3f2, 0x1d);
    CHECK_EQ(read_reg(&fdc, 7), 0);
    COMMAND(&fdc, 0x4a, 0);
    RESULT(&fdc, 0x40, 1, 0, 0, 0, 0, 2);
    fdc_io_write(&fdc, 0x3f2, 0x1c);
    CHECK_EQ(read_reg(&fdc, 7), 0x80);
    COMMAND(&fdc, 0x04, 4);
    RESULT(&fdc, 0x7c);
    COMMAND(&fdc, 0x07, 0);
    CHECK_EQ(read_reg(&fdc, 7), 0x80);
    COMMAND(&fdc, 0x0f, 0, 12);
    CHECK_EQ(read_reg(&fdc, 7), 0);
    fdc_io_write(&fdc, 0x3f7, 2);
    COMMAND(&fdc, 0x4a, 4);
    CHECK_EQ(fdc.irq_pending, 1);
    RESULT(&fdc, 0x04, 0, 0, 12, 1, 1, 2);
    CHECK_EQ(fdc.irq_pending, 0);

    fdc_attach(&fdc, NULL);
    CHECK_EQ(read_reg(&fdc, 7), 0x80);
    COMMAND(&fdc, 0x0f, 0, 0);
    CHECK_EQ(read_reg(&fdc, 7), 0x80);
    bebox_disk_close(&disk);
}

static void test_read_data_dma(void)
{
    bebox_disk disk;
    fdc_dev fdc;
    dma_dev dma;
    const unsigned lba = 2 * 18 + 17; /* C=1 H=0 R=18, followed by H=1 R=1 */
    for (unsigned i = 0; i < 2 * SECTOR_SIZE; ++i)
        floppy_hd[lba * SECTOR_SIZE + i] = (uint8_t)(i * 17 + i / SECTOR_SIZE);
    CHECK_EQ(bebox_disk_open_writable_memory(&disk, "1440K", floppy_hd, sizeof floppy_hd), 0);
    fdc_reset(&fdc);
    fdc_attach(&fdc, &disk);
    fdc_io_write(&fdc, 0x3f2, 0x1c);
    dma_reset(&dma);
    dma_program(&dma, 0x44, 0xfe00, 2 * SECTOR_SIZE);
    memset(ram, 0x55, sizeof ram);

    COMMAND(&fdc, 0xc6, 0, 1, 0, 18, 2, 18, 0x1b, 0xff);
    dma_run(&fdc, &dma);
    CHECK_EQ(read_reg(&fdc, 4), FDC_MSR_CB);
    CHECK_EQ(fdc.irq_pending, 0);
    CHECK_EQ(ram[0xfe00], 0x55);
    CHECK_EQ(dma_io_write(&dma, 0x0a, 2), 1);
    dma_run(&fdc, &dma);
    CHECK_EQ(fdc.irq_pending, 1);
    RESULT(&fdc, 0, 0, 0, 1, 1, 2, 2);
    CHECK_EQ(fdc.irq_pending, 0);
    CHECK(memcmp(ram + 0xfe00, floppy_hd + lba * SECTOR_SIZE, SECTOR_SIZE) == 0);
    CHECK(memcmp(ram, floppy_hd + (lba + 1) * SECTOR_SIZE, SECTOR_SIZE) == 0);
    CHECK_EQ(ram[SECTOR_SIZE], 0x55);
    CHECK_EQ(dma_read_reg(&dma, 4), SECTOR_SIZE);
    CHECK_EQ(dma_read_reg(&dma, 5), 0xffff);
    CHECK(!dma_channel_unmasked(&dma, 2));
    uint8_t status = 0;
    CHECK_EQ(dma_io_read(&dma, 8, &status), 1);
    CHECK_EQ(status & 0x0f, 4);
    CHECK_EQ(dma_io_read(&dma, 8, &status), 1);
    CHECK_EQ(status & 0x0f, 0);
    CHECK_EQ(disk.read_ops, 2);
    bebox_disk_close(&disk);
}

static void test_read_dma_terminal_and_eot(void)
{
    bebox_disk disk;
    fdc_dev fdc;
    dma_dev dma;
    memset(floppy_hd, 0x6b, SECTOR_SIZE);
    CHECK_EQ(bebox_disk_open_memory(&disk, "1440K", floppy_hd, sizeof floppy_hd), 0);
    fdc_reset(&fdc);
    fdc_attach(&fdc, &disk);
    fdc_io_write(&fdc, 0x3f2, 0x1c);
    dma_reset(&dma);
    dma_program(&dma, 0x54, 0, 64);
    CHECK_EQ(dma_io_write(&dma, 0x0a, 2), 1);
    memset(ram, 0x55, 2 * SECTOR_SIZE);

    COMMAND(&fdc, 0x46, 0, 0, 0, 1, 2, 18, 0x1b, 0xff);
    dma_run(&fdc, &dma);
    RESULT(&fdc, 0, 0, 0, 0, 0, 2, 2);
    CHECK(memcmp(ram, floppy_hd, 64) == 0);
    CHECK_EQ(ram[64], 0x55);
    CHECK_EQ(dma_read_reg(&dma, 4), 0);
    CHECK_EQ(dma_read_reg(&dma, 5), 63);

    /* The previous TC bit is still latched, but this command reaches EOT
     * with one sector remaining in its newly programmed DMA count. */
    dma_program(&dma, 0x44, 0, 2 * SECTOR_SIZE);
    CHECK_EQ(dma_io_write(&dma, 0x0a, 2), 1);
    COMMAND(&fdc, 0x46, 0, 0, 0, 1, 2, 1, 0x1b, 0xff);
    dma_run(&fdc, &dma);
    RESULT(&fdc, 0x40, 0x80, 0, 1, 0, 1, 2);
    CHECK(memcmp(ram, floppy_hd, SECTOR_SIZE) == 0);
    CHECK_EQ(ram[SECTOR_SIZE], 0x55);
    CHECK_EQ(dma_read_reg(&dma, 4), SECTOR_SIZE);
    CHECK_EQ(dma_read_reg(&dma, 5), SECTOR_SIZE - 1);
    CHECK(dma_channel_unmasked(&dma, 2));
    bebox_disk_close(&disk);
}

static void test_write_data_dma(void)
{
    bebox_disk disk;
    fdc_dev fdc;
    dma_dev dma;
    const unsigned lba = 9 + 2; /* C=0 H=1 R=3 on the DD geometry. */
    const unsigned address = 0x2000;
    uint8_t expected[SECTOR_SIZE];
    CHECK_EQ(bebox_disk_open_writable_memory(&disk, "720K", floppy_dd, sizeof floppy_dd), 0);
    memset(floppy_dd + (lba - 1) * SECTOR_SIZE, 0x77, 3 * SECTOR_SIZE);
    for (unsigned i = 0; i < SECTOR_SIZE; ++i) {
        expected[i] = (uint8_t)(i * 13 + (i >> 8));
        ram[address + SECTOR_SIZE - 1 - i] = expected[i];
    }
    fdc_reset(&fdc);
    fdc_attach(&fdc, &disk);
    fdc_io_write(&fdc, 0x3f2, 0x14); /* DMA gate disabled */
    fdc_io_write(&fdc, 0x3f7, 2);
    dma_reset(&dma);
    dma_program(&dma, 0x78, address + SECTOR_SIZE - 1, SECTOR_SIZE); /* decrement + auto-init */
    CHECK_EQ(dma_io_write(&dma, 0x0a, 2), 1);

    COMMAND(&fdc, 0x45, 4, 0, 1, 3, 2, 9, 0x1b, 0xff);
    dma_run(&fdc, &dma);
    CHECK_EQ(read_reg(&fdc, 4), FDC_MSR_CB);
    CHECK_EQ(disk.write_ops, 0);
    fdc_io_write(&fdc, 0x3f2, 0x1c);
    dma_run(&fdc, &dma);
    RESULT(&fdc, 4, 0, 0, 0, 1, 4, 2);
    CHECK(memcmp(floppy_dd + lba * SECTOR_SIZE, expected, sizeof expected) == 0);
    CHECK_EQ(floppy_dd[lba * SECTOR_SIZE - 1], 0x77);
    CHECK_EQ(floppy_dd[(lba + 1) * SECTOR_SIZE], 0x77);
    CHECK_EQ(disk.write_ops, 1);
    CHECK(disk.memory_changed);
    CHECK_EQ(dma_read_reg(&dma, 4), address + SECTOR_SIZE - 1);
    CHECK_EQ(dma_read_reg(&dma, 5), SECTOR_SIZE - 1);
    CHECK(dma_channel_unmasked(&dma, 2));
    uint8_t status = 0;
    CHECK_EQ(dma_io_read(&dma, 8, &status), 1);
    CHECK_EQ(status & 0x0f, 4);

    dma_program(&dma, 0x48, address, SECTOR_SIZE - 1);
    CHECK_EQ(dma_io_write(&dma, 0x0a, 2), 1);
    COMMAND(&fdc, 0x45, 4, 0, 1, 4, 2, 9, 0x1b, 0xff);
    dma_run(&fdc, &dma);
    RESULT(&fdc, 0x44, 0x10, 0, 0, 1, 4, 2);
    CHECK_EQ(disk.write_ops, 1);
    CHECK_EQ(floppy_dd[(lba + 1) * SECTOR_SIZE], 0x77);

    disk.read_only = 1;
    dma_program(&dma, 0x48, address, SECTOR_SIZE);
    CHECK_EQ(dma_io_write(&dma, 0x0a, 2), 1);
    COMMAND(&fdc, 0x45, 4, 0, 1, 4, 2, 9, 0x1b, 0xff);
    dma_run(&fdc, &dma);
    RESULT(&fdc, 0x44, 2, 0, 0, 1, 4, 2);
    CHECK_EQ(disk.write_ops, 1);
    CHECK_EQ(dma_read_reg(&dma, 5), SECTOR_SIZE - 1);
    bebox_disk_close(&disk);
}

static void test_dma_failures_and_reset(void)
{
    bebox_disk disk;
    fdc_dev fdc;
    dma_dev dma;
    CHECK_EQ(bebox_disk_open_memory(&disk, "1440K", floppy_hd, sizeof floppy_hd), 0);
    fdc_reset(&fdc);
    fdc_attach(&fdc, &disk);
    fdc_io_write(&fdc, 0x3f2, 0x1c);
    dma_reset(&dma);
    dma_program(&dma, 0x44, 0, SECTOR_SIZE);

    COMMAND(&fdc, 0x46, 0, 0, 0, 19, 2, 19, 0x1b, 0xff);
    RESULT(&fdc, 0x40, 4, 0, 0, 0, 19, 2);
    fdc_io_write(&fdc, 0x3f7, 2);
    COMMAND(&fdc, 0x46, 0, 0, 0, 1, 2, 18, 0x1b, 0xff);
    RESULT(&fdc, 0x40, 1, 0, 0, 0, 1, 2);
    fdc_io_write(&fdc, 0x3f7, 0);
    COMMAND(&fdc, 3, 0, 1);
    COMMAND(&fdc, 0x46, 0, 0, 0, 1, 2, 18, 0x1b, 0xff);
    RESULT(&fdc, 0x40, 4, 0, 0, 0, 1, 2);
    COMMAND(&fdc, 3, 0, 0);

    COMMAND(&fdc, 0x46, 0, 0, 0, 1, 2, 18, 0x1b, 0xff);
    dma_run(&fdc, &dma);
    CHECK_EQ(read_reg(&fdc, 4), FDC_MSR_CB);
    fdc_io_write(&fdc, 0x3f2, 0);
    CHECK_EQ(dma_io_write(&dma, 0x0a, 2), 1);
    dma_run(&fdc, &dma);
    CHECK_EQ(read_reg(&fdc, 4), FDC_MSR_RQM);
    CHECK_EQ(disk.read_ops, 0);

    fdc_io_write(&fdc, 0x3f2, 0x1c);
    dma_program(&dma, 0x48, 0, SECTOR_SIZE);
    CHECK_EQ(dma_io_write(&dma, 0x0a, 2), 1);
    COMMAND(&fdc, 0x46, 0, 0, 0, 1, 2, 18, 0x1b, 0xff);
    dma_run(&fdc, &dma);
    RESULT(&fdc, 0x40, 0x10, 0, 0, 0, 1, 2);
    CHECK_EQ(dma_read_reg(&dma, 5), SECTOR_SIZE - 1);

    dma_program(&dma, 0x44, 0, SECTOR_SIZE);
    COMMAND(&fdc, 0x46, 0, 0, 0, 1, 2, 18, 0x1b, 0xff);
    CHECK_EQ(read_reg(&fdc, 4), FDC_MSR_CB);
    const uint64_t reads = disk.read_ops;
    fdc_attach(&fdc, NULL);
    CHECK_EQ(dma_io_write(&dma, 0x0a, 2), 1);
    dma_run(&fdc, &dma);
    RESULT(&fdc, 0x40, 1, 0, 0, 0, 1, 2);
    CHECK_EQ(disk.read_ops, reads);
    CHECK_EQ(dma_read_reg(&dma, 5), SECTOR_SIZE - 1);
    bebox_disk_close(&disk);
}

int main(void)
{
    test_orig_sequence();
    test_ports();
    test_dor_reset();
    test_no_ndma_ever();
    test_drive_state_and_results();
    test_media_status_and_read_id();
    test_read_data_dma();
    test_read_dma_terminal_and_eot();
    test_write_data_dma();
    test_dma_failures_and_reset();

    printf("test_fdc: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
