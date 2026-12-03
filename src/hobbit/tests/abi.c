#include "hobbit.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "line %d: %s (backend error: %s)\n", \
                __LINE__, #condition, error); \
        exit(1); \
    } \
} while (0)

static char error[256];

static void be16(uint8_t *p, unsigned n)
{
    p[0] = (uint8_t)(n >> 8);
    p[1] = (uint8_t)n;
}

static void be32(uint8_t *p, uint32_t n)
{
    be16(p, n >> 16);
    be16(p + 2, n);
}

static unsigned emit(uint8_t *code, unsigned at, unsigned op,
        uint32_t src, uint32_t dst)
{
    be16(code + at, op);
    be32(code + at + 2, src);
    be32(code + at + 6, dst);
    return at + 10;
}

#define PORT(n) (0x00800003u + 4u * (n))

static unsigned make_kernel(uint8_t *elf, uint8_t marker)
{
    const uint32_t entry = 0x08000100;
    memcpy(elf, "\x7f" "ELF\x01\x02\x01", 7);
    be16(elf + 16, 2);
    be16(elf + 18, 0x39d);
    be32(elf + 20, 1);
    be32(elf + 24, entry);
    be32(elf + 28, 52);
    be16(elf + 40, 52);
    be16(elf + 42, 32);
    be16(elf + 44, 1);
    be32(elf + 52, 1);
    be32(elf + 56, 84);
    be32(elf + 60, entry);
    be32(elf + 64, entry);

    uint8_t *code = elf + 84;
    unsigned at = 0;
    /* MOV immediate to byte-wide device. */
    at = emit(code, at, 0xc6f0, 1, PORT(0x3fa)); /* UART TX FIFO */
    at = emit(code, at, 0xc6f0, marker, PORT(0x3f8));
    at = emit(code, at, 0xc6f0, marker, PORT(0x2f8));
    at = emit(code, at, 0xc6f0, 0x38, PORT(0x70));
    at = emit(code, at, 0xc6f0, 0x5a, PORT(0x71));
    at = emit(code, at, 0xc6f0, 0xd4, PORT(0x64));
    at = emit(code, at, 0xc6f0, 0xf4, PORT(0x60));

    unsigned loop = at;
    /* Poll KBC output-full, and echo each byte to serial port 0. */
    at = emit(code, at, 0xc61d, PORT(0x64), 8);
    at = emit(code, at, 0xc2fd, 1, 8); /* ANDI $1,R8 */
    be16(code + at, 0x4002);           /* CMPEQ $0,R8 */
    at += 2;
    be16(code + at, 0x1806);           /* JMPT over next MOV instruction */
    at += 2;
    at = emit(code, at, 0xc610, PORT(0x60), PORT(0x3f8));
    /* Poll serial port 1 and echo a received byte on the same port. */
    at = emit(code, at, 0xc61d, PORT(0x2fd), 8);
    at = emit(code, at, 0xc2fd, 1, 8);
    be16(code + at, 0x4002);
    at += 2;
    be16(code + at, 0x1806);
    at += 2;
    at = emit(code, at, 0xc610, PORT(0x2f8), PORT(0x2f8));
    be16(code + at, 0x0c00 | (((loop - at) >> 1) & 0x3ff));
    at += 2;
    be32(elf + 68, at);
    be32(elf + 72, at);
    be32(elf + 76, 7);
    return 84 + at;
}

static void write_file(const char *path, const void *data, size_t size)
{
    FILE *file = fopen(path, "wb");
    CHECK(file);
    CHECK(fwrite(data, 1, size, file) == size);
    CHECK(fclose(file) == 0);
}

static void directory_entry(uint8_t *entry, const char *name,
        uint32_t first, unsigned count, uint32_t type, unsigned size)
{
    memcpy(entry, name, strlen(name));
    be32(entry + 32, first);
    be32(entry + 36, count);
    be32(entry + 40, type);
    be32(entry + 52, size);
    be32(entry + 56, count * 512);
}

static void make_volume(const char *path, unsigned sectors, uint8_t marker)
{
    const size_t size = sectors * 512u;
    uint8_t *disk = calloc(1, size);
    CHECK(disk);
    be32(disk, 0x00010000);
    be32(disk + 0x10, 8);
    be32(disk + 0x14, sectors);
    be32(disk + 0x18, 512);
    memcpy(disk + 0x2c, "test", 4);
    directory_entry(disk + 8 * 512 + 64, "system", 16, 8, UINT32_MAX, 0);
    const unsigned elf_size = make_kernel(disk + 24 * 512, marker);
    directory_entry(disk + 16 * 512 + 64, "kernel",
            0x80000000u | 24, 1, 0, elf_size);
    write_file(path, disk, size);
    free(disk);
}

struct serial {
    uint8_t bytes[2][32];
    unsigned count[2];
    unsigned pending;
};

static void tx(void *user, unsigned port, uint8_t byte)
{
    struct serial *s = user;
    CHECK(port < 2);
    CHECK(s->count[port] < sizeof s->bytes[port]);
    s->bytes[port][s->count[port]++] = byte;
}

static int rx(void *user, unsigned port, uint8_t *byte)
{
    struct serial *s = user;
    CHECK(port < 2);
    if (port != 1 || !s->pending)
        return 0;
    s->pending = 0;
    *byte = 'R';
    return 1;
}

int main(void)
{
    char tmp[] = "/tmp/blink603-hobbit-test.XXXXXX";
    CHECK(mkdtemp(tmp));
    char kernel[128], floppy[128], scsi[128], nvram[128], missing[128];
    snprintf(kernel, sizeof kernel, "%s/kernel", tmp);
    snprintf(floppy, sizeof floppy, "%s/floppy.img", tmp);
    snprintf(scsi, sizeof scsi, "%s/scsi.img", tmp);
    snprintf(nvram, sizeof nvram, "%s/nvram", tmp);
    snprintf(missing, sizeof missing, "%s/missing", tmp);
    uint8_t elf[512] = {0};
    unsigned elf_size = make_kernel(elf, 'K');
    write_file(kernel, elf, elf_size);
    make_volume(floppy, 2880, 'F');
    make_volume(scsi, 128, 'S');

    struct serial serial = {0};
    blink_hobbit_config config = {
        .ram_mb = 4, .kernel = kernel, .nvram = nvram,
        .serial = tx, .user = &serial, .serial_rx = rx,
    };
    blink_hobbit *h = blink_hobbit_create(&config, error, sizeof error);
    CHECK(h);
    CHECK(blink_hobbit_ticks_per_second(h) == 100000000);
    unsigned w = 0, height = 0;
    const uint32_t *pixels = NULL;
    CHECK(!blink_hobbit_frame(h, &w, &height, &pixels));
    CHECK(blink_hobbit_boot(h, error, sizeof error) == 0);
    blink_hobbit_run(h, 2500000);
    CHECK(serial.count[0] == 2 && serial.bytes[0][0] == 'K'
            && serial.bytes[0][1] == 0xfa);
    CHECK(serial.count[1] == 1 && serial.bytes[1][0] == 'K');
    CHECK(blink_hobbit_frame(h, &w, &height, &pixels) == 1);
    CHECK(w && height && pixels && pixels[0] == 0xff000000);

    CHECK(blink_hobbit_key(h, 0x1e) == 1);
    blink_hobbit_run(h, 250000);
    CHECK(blink_hobbit_key(h, 0xf0) == 1);
    CHECK(blink_hobbit_key(h, 0x1e) == 1);
    blink_hobbit_run(h, 250000);
    CHECK(blink_hobbit_key(h, 0xe0) == 1);
    CHECK(blink_hobbit_key(h, 0x53) == 1);
    blink_hobbit_run(h, 250000);
    CHECK(blink_hobbit_key(h, 0xe0) == 1);
    CHECK(blink_hobbit_key(h, 0xf0) == 1);
    CHECK(blink_hobbit_key(h, 0x53) == 1);
    blink_hobbit_run(h, 250000);
    CHECK(blink_hobbit_mouse(h, -3, 5, 5) == 1);
    serial.pending = 1;
    blink_hobbit_run(h, 2500000);
    const uint8_t expected[] = {'K', 0xfa, 0x1e, 0x9e, 0xe0, 0x53,
        0xe0, 0xd3, 0x1d, 0xfd, 0x05};
    CHECK(serial.count[0] == sizeof expected);
    CHECK(memcmp(serial.bytes[0], expected, sizeof expected) == 0);
    CHECK(serial.count[1] == 2 && serial.bytes[1][1] == 'R');

    CHECK(blink_hobbit_key(h, 0xf0) == 1);
    CHECK(blink_hobbit_boot(h, error, sizeof error) == 0);
    CHECK(!blink_hobbit_frame(h, &w, &height, &pixels));
    CHECK(blink_hobbit_key(h, 0x1e) == 1);
    blink_hobbit_run(h, 2500000);
    CHECK(serial.count[0] == sizeof expected + 3);
    CHECK(serial.bytes[0][sizeof expected] == 'K');
    CHECK(serial.bytes[0][sizeof expected + 1] == 0x1e);
    CHECK(serial.bytes[0][sizeof expected + 2] == 0xfa);
    CHECK(blink_hobbit_save(h, error, sizeof error) == 0);
    FILE *saved = fopen(nvram, "rb");
    CHECK(saved);
    CHECK(fseek(saved, 0x38, SEEK_SET) == 0 && fgetc(saved) == 0x5a);
    CHECK(fclose(saved) == 0);
    blink_hobbit_destroy(h);

    config = (blink_hobbit_config){.ram_mb = 4};
    h = blink_hobbit_create(&config, error, sizeof error);
    CHECK(h);
    CHECK(blink_hobbit_boot(h, error, sizeof error) != 0);
    CHECK(strstr(error, "no boot volume"));
    CHECK(blink_hobbit_floppy(h, missing, error, sizeof error) != 0);
    CHECK(strstr(error, missing));
    CHECK(blink_hobbit_floppy(h, floppy, error, sizeof error) == 0);
    CHECK(blink_hobbit_boot(h, error, sizeof error) == 0);
    CHECK(blink_hobbit_floppy(h, scsi, error, sizeof error) != 0);
    CHECK(strstr(error, "floppy image size"));
    CHECK(blink_hobbit_boot(h, error, sizeof error) == 0);
    CHECK(blink_hobbit_floppy(h, NULL, error, sizeof error) == 0);
    CHECK(blink_hobbit_boot(h, error, sizeof error) != 0);
    blink_hobbit_destroy(h);

    memset(&serial, 0, sizeof serial);
    config.floppy = floppy;
    config.scsi[6] = scsi;
    config.serial = tx;
    config.user = &serial;
    h = blink_hobbit_create(&config, error, sizeof error);
    CHECK(h && blink_hobbit_boot(h, error, sizeof error) == 0);
    blink_hobbit_run(h, 2500000);
    CHECK(serial.bytes[0][0] == 'F');
    CHECK(blink_hobbit_floppy(h, NULL, error, sizeof error) == 0);
    CHECK(blink_hobbit_boot(h, error, sizeof error) == 0);
    blink_hobbit_run(h, 2500000);
    CHECK(serial.bytes[0][2] == 'S');
    blink_hobbit_destroy(h);

    /* A volume with an invalid kernel is skipped in favor of the next disk. */
    FILE *invalid = fopen(floppy, "r+b");
    CHECK(invalid);
    CHECK(fseek(invalid, 24 * 512, SEEK_SET) == 0 && fputc(0, invalid) == 0);
    CHECK(fclose(invalid) == 0);
    memset(&serial, 0, sizeof serial);
    h = blink_hobbit_create(&config, error, sizeof error);
    CHECK(h && blink_hobbit_boot(h, error, sizeof error) == 0);
    blink_hobbit_run(h, 2500000);
    CHECK(serial.count[0] == 2 && serial.bytes[0][0] == 'S');
    blink_hobbit_destroy(h);

    config.scsi[2] = missing;
    h = blink_hobbit_create(&config, error, sizeof error);
    CHECK(h);
    CHECK(blink_hobbit_boot(h, error, sizeof error) != 0);
    CHECK(strstr(error, missing));
    blink_hobbit_destroy(h);

    CHECK(unlink(kernel) == 0);
    CHECK(unlink(floppy) == 0);
    CHECK(unlink(scsi) == 0);
    CHECK(unlink(nvram) == 0);
    CHECK(rmdir(tmp) == 0);
    return 0;
}
