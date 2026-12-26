/*
 * Run PowerPC code from ROM through the interpreter, physical bus, and device I/O
 * aperture at 0x80000000 + port.
 */

#include "core/machine.h"
#include "core/native_state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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
        unsigned long long g = (unsigned long long)(got);                    \
        unsigned long long w = (unsigned long long)(want);                   \
        if (g != w) {                                                        \
            fprintf(stderr, "FAIL %s:%d: got %llx want %llx\n",               \
                    __FILE__, __LINE__, g, w);                               \
            failures++;                                                      \
        }                                                                    \
        checks++;                                                            \
    } while (0)

#define LI(rd, imm)      (0x38000000u | ((uint32_t)(rd) << 21) | ((uint32_t)(imm) & 0xffffu))
#define LIS(rd, imm)     (0x3c000000u | ((uint32_t)(rd) << 21) | ((uint32_t)(imm) & 0xffffu))
#define ORI(ra, rs, imm) (0x60000000u | ((uint32_t)(rs) << 21) | ((uint32_t)(ra) << 16) | ((uint32_t)(imm) & 0xffffu))
#define STB(rs, ra, d)   (0x98000000u | ((uint32_t)(rs) << 21) | ((uint32_t)(ra) << 16) | ((uint32_t)(d) & 0xffffu))
#define STW(rs, ra, d)   (0x90000000u | ((uint32_t)(rs) << 21) | ((uint32_t)(ra) << 16) | ((uint32_t)(d) & 0xffffu))
#define LWZ(rd, ra, d)   (0x80000000u | ((uint32_t)(rd) << 21) | ((uint32_t)(ra) << 16) | ((uint32_t)(d) & 0xffffu))
#define LBZ(rd, ra, d)   (0x88000000u | ((uint32_t)(rd) << 21) | ((uint32_t)(ra) << 16) | ((uint32_t)(d) & 0xffffu))

static void load(machine *m, const uint32_t *prog, unsigned n)
{
    uint8_t img[BEBUS_ROM_SIZE];
    memset(img, 0, sizeof(img));

    for (unsigned i = 0; i < n; i++) {
        img[0x100 + i * 4 + 0] = (uint8_t)(prog[i] >> 24);
        img[0x100 + i * 4 + 1] = (uint8_t)(prog[i] >> 16);
        img[0x100 + i * 4 + 2] = (uint8_t)(prog[i] >> 8);
        img[0x100 + i * 4 + 3] = (uint8_t)(prog[i]);
    }
    bebus_set_rom(&m->bus, img, sizeof(img));
}

static void put_port(uint32_t *p, unsigned *n, unsigned port, uint8_t val)
{
    const uint32_t addr = MACH_IO_BASE + port;
    p[(*n)++] = LIS(3, (addr >> 16) & 0xffff);
    p[(*n)++] = ORI(3, 3, addr & 0xffff);
    p[(*n)++] = LI(5, val);
    p[(*n)++] = STB(5, 3, 0);
}

static void test_dr6_rom_pci_handoff(void)
{
    enum { ENTRY = 0x42cc, DESCRIPTOR = 0x36ed0, V2_KEY = 0x38cf0,
           ITEM = 0x700000, NAME = ITEM + 0x10, DATA = ITEM + 0x20 };
    static const uint8_t v5[120] = {
        [0] = 0x10, [3] = 1, [5] = 12, [7] = 2, [10] = 1, [15] = 0x81,
        [24] = 0xc2, [26] = 0x20, [30] = 0x08,
        [36] = 0x80, [38] = 0xf0, [40] = 0xd1, [62] = 0xf0, [86] = 1,
        [108] = 1, [114] = 20, [115] = 1
    };
    static const uint8_t v2[112] = {
        [1] = 12, [3] = 0x81, [4] = 0x10, [7] = 1, [8] = 2, [11] = 1,
        [16] = 0xc2, [18] = 0x20, [22] = 0x08,
        [28] = 0x80, [30] = 0xf0, [32] = 0xd1, [54] = 0xf0, [78] = 1,
        [100] = 1, [106] = 20, [107] = 1
    };
    enum { CONVERT, INVALID_SIZE, HLE, UNKNOWN_KERNEL, EXISTING_V2, CYCLIC, WRONG_PC };
    for (unsigned scenario = CONVERT; scenario <= WRONG_PC; scenario++) {
        machine m;
        if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
        m.bus.rom_present = scenario != HLE;
        uint8_t *ram = m.bus.ram;
        bebus_write(&m.bus, 0x3014, 4, 0xfeedbabe);
        bebus_write(&m.bus, 0x3018, 4, DESCRIPTOR);
        bebus_write(&m.bus, 0x301c, 4, ITEM);
        bebus_write(&m.bus, DESCRIPTOR, 4, ENTRY);
        bebus_write(&m.bus, DESCRIPTOR + 4, 4, 0x36d90);
        bebus_write(&m.bus, ENTRY, 4, 0x4800000d);
        bebus_write(&m.bus, ENTRY + 4, 4, 0);
        bebus_write(&m.bus, ENTRY + 8, 4, 0);
        bebus_write(&m.bus, ENTRY + 12, 4, 0x7c6802a6);
        bebus_write(&m.bus, ENTRY + 16, 4, 0xc8030000);
        bebus_write(&m.bus, ENTRY + 20, 4, 0xfdfe058e);
        bebus_write(&m.bus, ENTRY + 24, 4, 0x480065a8);
        bebus_write(&m.bus, ENTRY - 4, 4, 0x60000000);
        if (scenario != UNKNOWN_KERNEL) memcpy(ram + V2_KEY, "pci_table_v2", 13);
        bebus_write(&m.bus, ITEM + 4, 4, NAME);
        bebus_write(&m.bus, ITEM + 8, 4, scenario == INVALID_SIZE ? 239 : 240);
        bebus_write(&m.bus, ITEM + 12, 4, DATA);
        if (scenario == CYCLIC) bebus_write(&m.bus, ITEM, 4, ITEM);
        if (scenario == EXISTING_V2) {
            bebus_write(&m.bus, ITEM, 4, ITEM + 0x140);
            bebus_write(&m.bus, ITEM + 0x144, 4, ITEM + 0x150);
            memcpy(ram + ITEM + 0x150, "pci_table_v2", 13);
        }
        memcpy(ram + NAME, "pci_table_v5", 13);
        memcpy(ram + DATA, v5, sizeof v5);
        memcpy(ram + DATA + sizeof v5, v5, sizeof v5);
        ram[DATA + sizeof v5 + 5] = 13;
        ram[DATA + 240] = 0x94;
        uint8_t original[0x160];
        memcpy(original, ram + ITEM, sizeof original);

        machine_set_entry(&m, scenario == WRONG_PC ? ENTRY - 4 : ENTRY);
        CHECK_EQ(scenario == CONVERT ? machine_step_sliced(&m, 1) : machine_step(&m), 1);
        if (scenario == CONVERT) {
            uint32_t size;
            CHECK_EQ(bebus_read(&m.bus, ITEM + 8, 4, &size), BEBUS_OK);
            CHECK_EQ(size, 224);
            CHECK(strcmp((const char *)ram + NAME, "pci_table_v2") == 0);
            CHECK(memcmp(ram + DATA, v2, sizeof v2) == 0);
            uint8_t second[sizeof v2];
            memcpy(second, v2, sizeof second);
            second[1] = 13;
            CHECK(memcmp(ram + DATA + sizeof v2, second, sizeof second) == 0);
            CHECK_EQ(ram[DATA + 240], 0x94);
        } else {
            CHECK(memcmp(ram + ITEM, original, sizeof original) == 0);
        }
        machine_free(&m);
    }
}

static void test_ram_roundtrip(void)
{
    machine m;
    CHECK(machine_init(&m, 32, NULL, 0) == 0);
    CHECK_EQ(m.ram_mb, 32);

    const uint32_t prog[] = {
        LI(3, 0x1234),
        STW(3, 0, 0x100),
        LWZ(4, 0, 0x100),
        0x48000000,            /* b . */
    };
    load(&m, prog, 4);

    CHECK_EQ(machine_run(&m, 4), 4u);
    CHECK_EQ(m.cpu.gpr[4], 0x1234);

    uint32_t v;
    CHECK(bebus_read(&m.bus, 0x100, 4, &v) == BEBUS_OK);
    CHECK_EQ(v, 0x1234);

    machine_free(&m);
}

static void test_pic_via_ports(void)
{
    machine m;
    CHECK(machine_init(&m, 32, NULL, 0) == 0);

    uint32_t prog[64];
    unsigned n = 0;

    put_port(prog, &n, 0x20, 0x11);   /* ICW1 */
    put_port(prog, &n, 0x21, 0x20);   /* ICW2 */
    put_port(prog, &n, 0x21, 0x04);   /* ICW3 */
    put_port(prog, &n, 0x21, 0x01);   /* ICW4 */
    put_port(prog, &n, 0x21, 0xfe);

    prog[n++] = 0x48000000;           /* b . */
    load(&m, prog, n);

    CHECK_EQ(machine_run(&m, n), (uint64_t)n);

    CHECK_EQ(m.pic.pic[0].icw1, 0x11);
    CHECK_EQ(m.pic.pic[0].icw2, 0x20);
    CHECK_EQ(m.pic.pic[0].icw3, 0x04);
    CHECK_EQ(m.pic.pic[0].icw4, 0x01);
    CHECK_EQ(m.pic.pic[0].imr, 0xfe);
    CHECK_EQ(m.pic.pic[0].init, 0);

    CHECK_EQ(m.io_stats.io_unmapped_writes, 0);

    machine_free(&m);
}

static void test_pit_via_ports(void)
{
    machine m;
    CHECK(machine_init(&m, 32, NULL, 0) == 0);

    uint32_t prog[64];
    unsigned n = 0;

    put_port(prog, &n, 0x43, 0x34);   /* Channel 0, LSB then MSB, mode 2. */
    put_port(prog, &n, 0x40, 0x9b);
    put_port(prog, &n, 0x40, 0x2e);

    prog[n++] = 0x48000000;
    load(&m, prog, n);

    machine_run(&m, n);

    CHECK_EQ(m.pit.ch[0].mode, PIT_MODE2);
    CHECK_EQ(m.pit.ch[0].divisor, 0x2e9b);

    machine_free(&m);
}

static void test_pit_clock_rates(void)
{
    const uint32_t clocks[] = {BEBUS_CLOCK_HZ_603, BEBUS_CLOCK_HZ_603E};
    for (unsigned i = 0; i < sizeof clocks / sizeof *clocks; ++i) {
        for (unsigned sliced = 0; sliced < 2; ++sliced) {
            machine m;
            if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
            const uint32_t code[] = {0x48000000u};
            load(&m, code, 1);
            m.cpu.msr = 0;
            m.clock_hz = clocks[i];
            m.slice_clocks = sliced ? 1000 : 0;
            machine_io_write(&m, 0x43, 0x34, 0);
            machine_io_write(&m, 0x40, 100, 0);
            machine_io_write(&m, 0x40, 0, 0);
            machine_io_write(&m, 0x21, 0xfe, 0);
            const unsigned base = i ? 8 : 17;
            CHECK_EQ(machine_run(&m, 1000), 1000);
            CHECK_EQ(m.pit.ticks, base);
            CHECK_EQ(m.pit.ch[0].counter, 100 - base);
            CHECK_EQ(m.irq.lines & 1u, 0);
            CHECK_EQ(machine_run(&m, 11000), 11000);
            const unsigned total = i ? 107 : 214;
            CHECK_EQ(m.pit.ticks, total);
            CHECK_EQ(m.pit.ch[0].counter, 100 - total % 100);
            CHECK_EQ(m.irq.lines, 1u << 5);
            CHECK_EQ(pic_acknowledge(&m.pic), 0);
            machine_io_write(&m, 0x20, 0x20, 0);
            CHECK_EQ(m.irq.lines, 0);
            CHECK_EQ(machine_run(&m, 12000), 12000);
            CHECK_EQ(m.irq.lines, 1u << 5);
            machine_free(&m);
        }
    }
}

static void test_pit_speaker_gate(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    machine_io_write(&m, 0x61, 1, 0);
    machine_io_write(&m, 0x43, 0xb6, 0);
    machine_io_write(&m, 0x42, 0, 0);
    machine_io_write(&m, 0x42, 0x10, 0);
    pit_tick(&m.pit, 2505);
    machine_io_write(&m, 0x61, 0xfe, 0);
    uint8_t value = 0;
    machine_io_read(&m, 0x61, &value, 0);
    CHECK_EQ(value, 0x0e);
    machine_io_read(&m, 0x61, &value, 0);
    CHECK_EQ(value, 0x1e);
    CHECK_EQ(m.pit.ch[2].counter, 0x637);
    pit_tick(&m.pit, 287);
    CHECK_EQ(m.pit.ch[2].counter, 0x637);
    machine_io_write(&m, 0x61, 3, 0);
    pit_tick(&m.pit, 286);
    CHECK_EQ(m.pit.ch[2].counter, 0xee2);
    machine_io_read(&m, 0x61, &value, 0);
    CHECK_EQ(value, 0x33);
    machine_io_read(&m, 0x61, &value, 0);
    CHECK_EQ(value, 0x23);
    machine_io_write(&m, 0x61, 1, 0);
    CHECK_EQ(m.pit.ch[2].counter, 0xee2);
    machine_free(&m);
}

static void test_unmapped_ports(void)
{
    machine m;
    CHECK(machine_init(&m, 32, NULL, 0) == 0);

    uint32_t prog[32];
    unsigned n = 0;

    put_port(prog, &n, 0x66, 0xaa);
    put_port(prog, &n, 0x70, 0x12);
    prog[n++] = 0x48000000;
    load(&m, prog, n);

    machine_run(&m, n);

    /* The RTC claims index port 0x70, leaving 0x66 as the only unmapped write. */
    CHECK_EQ(m.io_stats.io_unmapped_writes, 1);
    CHECK_EQ(m.io_stats.last_port, 0x66);
    CHECK_EQ(m.io_stats.last_value, 0xaa);

    CHECK_EQ(m.rtc.index, 0x12);
    CHECK_EQ(m.rtc.writes, 0);        /* An RTC index write is separate from a data write. */

    CHECK_EQ(m.pic.pic[0].imr, 0xff);
    CHECK_EQ(m.pit.writes, 0);

    machine_free(&m);
}

static void test_port_read(void)
{
    machine m;
    CHECK(machine_init(&m, 32, NULL, 0) == 0);

    uint32_t prog[32];
    unsigned n = 0;
    const uint32_t addr = MACH_IO_BASE + 0x21;
    prog[n++] = LIS(3, (addr >> 16) & 0xffff);
    prog[n++] = ORI(3, 3, addr & 0xffff);
    prog[n++] = LBZ(4, 3, 0);
    prog[n++] = 0x48000000;
    load(&m, prog, n);

    machine_run(&m, n);
    CHECK_EQ(m.cpu.gpr[4], 0xff);

    machine_free(&m);
}

static void test_irq_path(void)
{
    machine m;
    CHECK(machine_init(&m, 32, NULL, 0) == 0);

    pic_io_write(&m.pic, PIC0_CMD, 0x11);
    pic_io_write(&m.pic, PIC0_DATA, 0x20);
    pic_io_write(&m.pic, PIC0_DATA, 0x04);
    pic_io_write(&m.pic, PIC0_DATA, 0x01);
    pic_io_write(&m.pic, PIC0_DATA, 0xfe);

    irq_set_imask(&m.irq, 0, 1u);

    /* Reset MSR 0xa000 already includes EE. */
    /*
     * irq_ready considers either CPU. CPU 1 still has EE set, so test CPU 0
     * directly.
     */
    m.cpu.msr &= ~PPC_MSR_EE;
    irq_line(&m.irq, 0, 1);
    CHECK_EQ(irq_ready_cpu(&m.irq, 0), 0);
    CHECK_EQ(m.cpu.pc, BEBUS_RESET_PC);

    m.cpu.msr |= PPC_MSR_EE;
    CHECK_EQ(irq_ready_cpu(&m.irq, 0), 1);

    m.cpu.pc = 0xdead0000;
    machine_step(&m);
    /*
     * machine_step delivers the interrupt before executing the instruction at
     * 0x500.
     */
    CHECK(m.cpu.srr0 == 0xdead0000);

    machine_free(&m);
}

static void test_isa_interrupt_acknowledge(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    const uint32_t code[] = {0x48000000u};
    load(&m, code, 1);
    CHECK_EQ(bebus_write(&m.bus, PPC_VEC_EXTERNAL, 4, code[0]), BEBUS_OK);
    const uint8_t ports[] = {0x20, 0x21, 0x21, 0x21, 0x21, 0xa0, 0xa1, 0xa1, 0xa1, 0xa1};
    const uint8_t values[] = {0x11, 0, 4, 3, 0xf9, 0x11, 8, 2, 3, 0xef};
    for (unsigned i = 0; i < sizeof ports; i++) machine_io_write(&m, ports[i], values[i], 0);
    irq_set_imask(&m.irq, 0, 1u << 5);
    machine_io_write(&m, KBC_PORT_CMD, 0x60, 0);
    machine_io_write(&m, KBC_PORT_DATA, 0x47, 0);
    machine_io_write(&m, KBC_PORT_CMD, 0xd2, 0);
    machine_io_write(&m, KBC_PORT_DATA, 0x1e, 0);
    machine_io_write(&m, KBC_PORT_CMD, 0xd3, 0);
    machine_io_write(&m, KBC_PORT_DATA, 0x08, 0);
    CHECK_EQ(m.irq.lines & (1u << 5), 1u << 5);
    m.cpu.msr = PPC_MSR_EE;
    machine_step(&m);
    CHECK_EQ(m.pic.pic[0].irr, 2);
    uint32_t vector = 0;
    CHECK_EQ(m.cpu.bus.read(m.cpu.bus.user, 0xbffffff0u, 1, &vector), 0);
    CHECK_EQ(vector, 1);
    CHECK_EQ(m.pic.pic[0].irr, 0);
    CHECK_EQ(m.irq.lines & (1u << 5), 0);
    m.cpu.bus.read(m.cpu.bus.user, 0xbffffff0u, 1, &vector);
    CHECK_EQ(vector, 7);
    uint8_t byte = 0;
    machine_io_read(&m, KBC_PORT_DATA, &byte, 0);
    CHECK_EQ(byte, 0x1e);
    machine_step(&m);
    CHECK_EQ(m.pic.pic[1].irr, 0x10);
    m.cpu.bus.read(m.cpu.bus.user, 0xbffffff0u, 1, &vector);
    CHECK_EQ(vector, 12);
    machine_io_read(&m, KBC_PORT_DATA, &byte, 0);
    CHECK_EQ(byte, 0x08);
    machine_free(&m);
}

static void test_reset(void)
{
    machine m;
    CHECK(machine_init(&m, 32, NULL, 0) == 0);

    pic_io_write(&m.pic, PIC0_CMD, 0x11);
    CHECK_EQ(m.pic.pic[0].init, 1);

    m.cpu.pc = 0x1234;
    machine_reset(&m);

    CHECK_EQ(m.cpu.pc, BEBUS_RESET_PC);
    CHECK_EQ(m.pic.pic[0].init, 0);
    CHECK_EQ(m.pic.pic[0].imr, 0xff);
    CHECK_EQ(m.pit.writes, 0);
    CHECK_EQ(m.stop, 0);

    machine_free(&m);
}

static void test_wide_isa_interrupt_acknowledge(void)
{
    for (unsigned size = 2; size <= 4; size *= 2) {
        machine m;
        if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
        pic_io_write(&m.pic, PIC0_CMD, 0x11);
        pic_io_write(&m.pic, PIC0_DATA, 0x20);
        pic_io_write(&m.pic, PIC0_DATA, 0x04); /* Slave on IRQ2. */
        pic_io_write(&m.pic, PIC0_DATA, 0x03); /* Auto EOI. */
        pic_io_write(&m.pic, PIC0_DATA, 0xf5);
        pic_raise(&m.pic, 1, 1);
        pic_raise(&m.pic, 3, 1);

        uint32_t vector = 0;
        CHECK_EQ(m.cpu.bus.read(m.cpu.bus.user, 0xbffffff0u, size, &vector), 0);
        CHECK_EQ(vector, 0x21u << (8 * (size - 1)));
        CHECK_EQ(m.pic.pic[0].irr, 1u << 3);
        CHECK_EQ(m.cpu.bus.read(m.cpu.bus.user, 0xbffffff0u, 1, &vector), 0);
        CHECK_EQ(vector, 0x23);
        CHECK_EQ(m.pic.pic[0].irr, 0);
        machine_free(&m);
    }
}

static void test_cpu_model_pvr(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    const uint32_t mfpvr = 0x7c7f42a6u; /* mfspr r3,287 */
    const uint32_t mtpvr = 0x7c9f43a6u; /* mtspr 287,r4 */
    CHECK_EQ(ppc_execute(&m.cpu, mfpvr), 1);
    CHECK_EQ(m.cpu.gpr[3], 0x00030001u);
    CHECK_EQ(ppc_execute(&m.cpu1, mfpvr), 1);
    CHECK_EQ(m.cpu1.gpr[3], 0x00030001u);

    machine_set_cpu_model(&m, 1);
    CHECK_EQ(m.clock_hz, BEBUS_CLOCK_HZ_603E);
    CHECK_EQ(ppc_execute(&m.cpu, mfpvr), 1);
    CHECK_EQ(m.cpu.gpr[3], 0x00060100u);
    CHECK_EQ(ppc_execute(&m.cpu1, mfpvr), 1);
    CHECK_EQ(m.cpu1.gpr[3], 0x00060100u);

    m.cpu.gpr[4] = 0x12345678u;
    ppc_execute(&m.cpu, mtpvr);
    CHECK_EQ(ppc_execute(&m.cpu, mfpvr), 1);
    CHECK_EQ(m.cpu.gpr[3], 0x00060100u);

    machine_reset(&m);
    CHECK_EQ(ppc_execute(&m.cpu, mfpvr), 1);
    CHECK_EQ(m.cpu.gpr[3], 0x00060100u);
    const uint32_t reset = MACH_MB_BASE + MACH_MB_CPU1_RESET;
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, reset, 4, 0x20000000u), 0);
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, reset, 4, 0xa0000000u), 0);
    CHECK_EQ(m.cpu1_started, 1);
    CHECK_EQ(ppc_execute(&m.cpu1, mfpvr), 1);
    CHECK_EQ(m.cpu1.gpr[3], 0x00060100u);
    machine_free(&m);
}

static void test_ram_rounding(void)
{
    static const struct { unsigned in, out; } t[] = {
        {  17,  16 }, {  33,  32 }, { 100,  96 }, { 300, 256 },
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        machine m;
        CHECK(machine_init(&m, t[i].in, NULL, 0) == 0);
        CHECK_EQ(m.ram_mb, t[i].out);
        CHECK_EQ(m.bus.ram_size, (uint32_t)t[i].out << 20);
        machine_free(&m);
    }
}

static void test_ide_capacity(void)
{
    char path[] = "/tmp/bebox_capacity_XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    machine m;
    CHECK(machine_init(&m, 16, NULL, 0) == 0);
    const off_t limit = (off_t)1 << 37;
    CHECK(ftruncate(fd, limit + 2048) == 0);
    CHECK_EQ(machine_attach_ide_cd(&m, 0, path, 0), MACHINE_IDE_TOO_LARGE);
    CHECK(!m.ide[0].present && !m.ide_media[0].fh);
    machine_free(&m);
    CHECK(machine_init(&m, 16, NULL, 0) == 0);
    CHECK_EQ(machine_attach_ide_cd(&m, 0, path, 4), 0);
    machine_free(&m);
    CHECK(machine_init(&m, 16, NULL, 0) == 0);
    CHECK(ftruncate(fd, limit + 512) == 0);
    CHECK_EQ(machine_attach_ide(&m, 0, path), MACHINE_IDE_TOO_LARGE);
    CHECK(!m.ide[0].present && !m.ide_media[0].fh);
    machine_free(&m);
    CHECK(ftruncate(fd, limit) == 0);
    close(fd);
    CHECK(machine_init(&m, 16, NULL, 0) == 0);
    CHECK(machine_attach_ide(&m, 0, path) == 0);
    machine_free(&m);
    unlink(path);
}

static void test_ide_end_to_end(void)
{
    char path[] = "/tmp/bebox_mach_XXXXXX";
    const int fd = mkstemp(path);
    if (fd < 0) { failures++; checks++; return; }
    uint8_t sec[512];
    memset(sec, 0xaa, sizeof(sec));
    sec[1] = 0x12; sec[2] = 0x34; sec[3] = 0x56; sec[4] = 0x78; sec[5] = 0x9a; sec[6] = 0xbc;
    const int wr_ok = (write(fd, sec, sizeof(sec)) == (ssize_t)sizeof(sec));
    close(fd);
    if (!wr_ok) { unlink(path); failures++; checks++; return; }

    machine m;
    CHECK(machine_init(&m, 32, NULL, 0) == 0);
    CHECK(machine_attach_ide(&m, 0, path) == 0);
    CHECK_EQ(m.ide[0].present, 1);

    uint32_t prog[64];
    unsigned n = 0;
    put_port(prog, &n, 0x1f6, 0xe0);
    put_port(prog, &n, 0x1f2, 0x01);
    put_port(prog, &n, 0x1f3, 0x00);   /* LBA 0 */
    put_port(prog, &n, 0x1f7, 0x20);   /* READ */

    const uint32_t addr = MACH_IO_BASE + 0x1f0;
    prog[n++] = LIS(3, (addr >> 16) & 0xffff);
    prog[n++] = ORI(3, 3, addr & 0xffff);
    prog[n++] = LBZ(4, 3, 0);
    prog[n++] = 0xa0a30000; /* lhz r5,0(r3) */
    prog[n++] = LWZ(6, 3, 0);
    prog[n++] = 0x48000000;
    load(&m, prog, n);

    /*
     * The bare ROM lacks a handler at 0x500. Clear MSR[EE] so IDE IRQ14 stays
     * pending while the test checks the PIO data path. test_irq covers delivery.
     */
    m.cpu.msr &= ~PPC_MSR_EE;

    machine_run(&m, n);

    CHECK_EQ(m.ide[0].cmd, 0x20);
    CHECK_EQ(m.ide[0].status, 0x58);
    CHECK_EQ(m.cpu.gpr[4], 0xaa);
    CHECK_EQ(m.cpu.gpr[5], 0x1234);
    CHECK_EQ(m.cpu.gpr[6], 0x56789abc);
    CHECK_EQ(m.ide[0].buf_pos, 7);
    uint8_t alternate;
    CHECK_EQ(machine_io_read(&m, 0x3f6, &alternate, 0), 1);
    CHECK_EQ(alternate, 0x58);
    CHECK_EQ(m.ide[0].irq_pending, 1); /* Alternate status leaves IRQ asserted. */
    CHECK_EQ(m.irq.lines & ((1u << 7) | (1u << 14)), 1u << 7);
    CHECK_EQ(m.pic.pic[1].lines & (1u << 6), 1u << 6);
    CHECK_EQ(machine_io_read(&m, 0x1f7, &alternate, 0), 1);
    CHECK_EQ(m.irq.lines & (1u << 7), 0);

    CHECK_EQ(machine_io_write(&m, 0x3f6, 4, 0), 1);
    CHECK_EQ(machine_io_read(&m, 0x3f6, &alternate, 0), 1);
    CHECK_EQ(alternate, 0x80);
    CHECK_EQ(machine_io_write(&m, 0x3f6, 0, 0), 1);
    CHECK_EQ(m.ide[0].status, 0x50);
    CHECK_EQ(m.ide[0].buf_len, 0);

    CHECK_EQ(m.io_stats.io_unmapped_writes, 0);
    CHECK_EQ(m.io_stats.io_unmapped_reads, 0);

    unlink(path);
    machine_free(&m);
}

static void put_guest_words(machine *m, uint32_t at, const uint32_t *words, unsigned count)
{
    for (unsigned i = 0; i < count; i++)
        CHECK_EQ(bebus_write(&m->bus, at + 4 * i, 4, words[i]), BEBUS_OK);
}

enum ide_loop_mode {
    IDE_LOOP_FAST, IDE_LOOP_SLOW, IDE_LOOP_SHORT_SLICE, IDE_LOOP_BAD_LINK,
    IDE_LOOP_BUFFER_ALIAS, IDE_LOOP_DEC_DEADLINE, IDE_LOOP_SINGLE_STEP,
    IDE_LOOP_BAT, IDE_LOOP_BAD_MAPPING, IDE_LOOP_TLB, IDE_LOOP_TLB_MISS,
    IDE_LOOP_BAD_PORT, IDE_LOOP_RUN_TAIL, IDE_LOOP_NO_OPT_IN
};

static void put_ide_tlb(ppc_state *cpu, uint32_t ea, uint32_t pa, int instruction)
{
    const unsigned set = (ea >> 12) & (PPC_TLB_SETS - 1);
    cpu->tlb[instruction][set][0].compare = 0x80000000u | ((ea >> 22) & 0x3fu);
    cpu->tlb[instruction][set][0].effective_page = ea & ~0xfffu;
    cpu->tlb[instruction][set][0].rpa = (pa & ~0xfffu) | 0x82;
}

static void test_ide_loop(int write_loop, enum ide_loop_mode mode)
{
    /* The reference PEF loop, its linkage glue and the resolved bus-zero
     * leaf are all placed at unrelated addresses. The BL is re-encoded. */
    enum { GLUE = 0xa000, RESOLVE_BUS = 0xb030, LEAF = 0x90f0, TOC = 0x10500,
           TABLE = 0x6200, DESCRIPTOR = 0x6800, IOMAP = 0x7300,
           IOBASES = 0x7600, BUFFER = 0x5240, STACK = 0xd0a0 };
    static const uint32_t read_ops[] = {
        0x8082b19c, 0x387f0000, 0x81840018, 0, 0x80410014,
        0xb07e0000, 0x3bde0002, 0x7c1ee840, 0x4180ffe0
    };
    static const uint32_t write_ops[] = {
        0x80a2b19c, 0x387f0000, 0xa09e0000, 0x3bde0002, 0x8185001c,
        0, 0x80410014, 0x7c1ee840, 0x4180ffe0
    };
    static const uint32_t glue[] = { 0x800c0000, 0x90410014, 0x7c0903a6, 0x804c0004, 0x4e800420 };
    static const uint32_t read_leaf[] = {
        0x7c0802a6, 0x93e1fffc, 0x90010008, 0x9421ffc0, 0x3be30000, 0,
        0x2c030000, 0x4080000c, 0x38600000, 0x48000020, 0x808282f8,
        0x54632036, 0x57e0043e, 0x80840000, 0x7c64182e, 0x7c63022e,
        0x7c0006ac, 0x80010048, 0x38210040, 0x7c0803a6, 0x83e1fffc, 0x4e800020
    };
    static const uint32_t write_leaf[] = {
        0x7c0802a6, 0xbfc1fff8, 0x90010008, 0x9421ffc0, 0x3bc30000, 0x3be40000,
        0, 0x2c030000, 0x41800020, 0x808282f8, 0x54632036, 0x57c0043e,
        0x80840000, 0x7c64182e, 0x7fe3032e, 0x7c0006ac, 0x80010048, 0x38210040,
        0x7c0803a6, 0xbbc1fff8, 0x4e800020
    };
    static const uint32_t resolve[] = { 0x38600000, 0x4e800020 }; /* li r3,0; blr */
    const uint32_t head = write_loop ? 0x4900 : 0x3440;
    const int paged = mode == IDE_LOOP_TLB || mode == IDE_LOOP_TLB_MISS;
    const uint32_t alias = paged || mode == IDE_LOOP_BAT || mode == IDE_LOOP_BAD_MAPPING
                         ? 0x10000000u : 0;
    const uint32_t io_base = alias ? 0x20000000u : MACH_IO_BASE;
    const unsigned link = write_loop ? 5 : 3;
    const unsigned leaf_link = write_loop ? 6 : 5;
    const uint32_t buffer = mode == IDE_LOOP_BUFFER_ALIAS ? head : BUFFER;
    uint32_t loop[9], leaf[22];
    const unsigned leaf_count = write_loop ? sizeof write_leaf / 4 : sizeof read_leaf / 4;
    memcpy(loop, write_loop ? write_ops : read_ops, sizeof loop);
    memcpy(leaf, write_loop ? write_leaf : read_leaf, leaf_count * 4);
    loop[link] = 0x48000001 | ((GLUE - (head + link * 4)) & 0x03fffffc);
    leaf[leaf_link] = 0x48000001 | ((RESOLVE_BUS - (LEAF + leaf_link * 4)) & 0x03fffffc);
    machine m;
    CHECK_EQ(machine_init(&m, 16, NULL, 0), 0);
    put_guest_words(&m, head, loop, 9);
    put_guest_words(&m, head + sizeof loop, (uint32_t[]){ 0x48000000 }, 1);
    put_guest_words(&m, GLUE, glue, sizeof glue / 4);
    put_guest_words(&m, LEAF, leaf, leaf_count);
    put_guest_words(&m, RESOLVE_BUS, resolve, sizeof resolve / 4);
    put_guest_words(&m, TOC - 20068, (uint32_t[]){ alias + TABLE }, 1);
    put_guest_words(&m, TABLE + (write_loop ? 28 : 24), (uint32_t[]){ alias + DESCRIPTOR }, 1);
    put_guest_words(&m, DESCRIPTOR, (uint32_t[]){ alias + LEAF, alias + TOC }, 2);
    put_guest_words(&m, TOC - 32008, (uint32_t[]){ alias + IOMAP }, 1);
    put_guest_words(&m, IOMAP, (uint32_t[]){ alias + IOBASES }, 1);
    put_guest_words(&m, IOBASES, (uint32_t[]){ mode == IDE_LOOP_BAD_PORT ? 0 : io_base }, 1);
    if (mode == IDE_LOOP_BAD_LINK)
        put_guest_words(&m, GLUE + 8, (uint32_t[]){ 0x60000000 }, 1);

    uint8_t image[512];
    memset(image, 0x5a, sizeof image);
    image[508] = 0x12;
    image[509] = 0x34;
    image[510] = 0x56;
    image[511] = 0x78;
    CHECK_EQ(bebox_disk_open_writable_memory(&m.ide_media[0], "ide-loop", image, sizeof image), 0);
    ide_attach(&m.ide[0], &m.ide_media[0]);
    CHECK_EQ(machine_io_write(&m, 0x1f6, 0xe0, 0), 1);
    CHECK_EQ(machine_io_write(&m, 0x1f2, 1, 0), 1);
    CHECK_EQ(machine_io_write(&m, 0x1f7, write_loop ? IDE_CMD_WRITE : IDE_CMD_READ, 0), 1);
    m.ide[0].buf_pos = 508;
    m.ide[0].slowide = mode == IDE_LOOP_SLOW;
    /* Command IRQ acknowledged. The final write word raises a fresh IRQ. */
    uint8_t status;
    CHECK_EQ(machine_io_read(&m, 0x1f7, &status, 0), 1);
    CHECK_EQ(m.ide[0].irq_pending, 0);
    if (write_loop) put_guest_words(&m, buffer, (uint32_t[]){ 0xcafe80eeu }, 1);
    m.cpu.pc = alias + head;
    m.cpu.msr = 0;
    if (paged) {
        m.cpu.msr = PPC_MSR_IR | PPC_MSR_DR;
        m.cpu.mmu_603 = 1;
        const uint32_t code[] = { head, GLUE, LEAF, RESOLVE_BUS };
        const uint32_t data[] = { TOC - 20068, TABLE, DESCRIPTOR, TOC - 32008,
                                  IOMAP, IOBASES, STACK };
        for (unsigned i = 0; i < sizeof code / sizeof code[0]; i++)
            put_ide_tlb(&m.cpu, alias + code[i], code[i], 1);
        for (unsigned i = 0; i < sizeof data / sizeof data[0]; i++)
            put_ide_tlb(&m.cpu, alias + data[i], data[i], 0);
        if (mode != IDE_LOOP_TLB_MISS) put_ide_tlb(&m.cpu, alias + BUFFER, BUFFER, 0);
        put_ide_tlb(&m.cpu, io_base + IDE_PORT_BASE, MACH_IO_BASE + IDE_PORT_BASE, 0);
    } else if (alias) {
        m.cpu.msr = PPC_MSR_IR | PPC_MSR_DR;
        m.cpu.spr[PPC_SPR_IBAT0U] = alias | 2u;
        m.cpu.spr[PPC_SPR_IBAT0U + 1] = 2u;
        m.cpu.spr[PPC_SPR_DBAT0U] = alias | 2u;
        m.cpu.spr[PPC_SPR_DBAT0U + 1] = mode == IDE_LOOP_BAD_MAPPING ? 1u : 2u;
        m.cpu.spr[PPC_SPR_DBAT0U + 2] = io_base | 2u;
        m.cpu.spr[PPC_SPR_DBAT0U + 3] = MACH_IO_BASE | 2u;
    }
    m.cpu.gpr[1] = alias + STACK;
    m.cpu.gpr[2] = alias + TOC;
    m.cpu.gpr[3] = 0x3333;
    m.cpu.gpr[4] = 0x4444;
    m.cpu.gpr[12] = 0x1212;
    m.cpu.gpr[29] = alias + buffer + 4;
    m.cpu.gpr[30] = alias + buffer;
    m.cpu.gpr[31] = 0x1f0;
    m.cpu.lr = 0x1234;
    m.cpu.ctr = 0x5678;
    m.cpu.cr = 0x856789abu;
    m.cpu.xer = PPC_XER_SO;
    m.cpu.tb_clock_remainder = 6;
    m.cpu.dec = 100;
    if (mode == IDE_LOOP_DEC_DEADLINE) {
        m.cpu.msr |= PPC_MSR_EE;
        m.cpu.dec = 0;
        put_guest_words(&m, PPC_VEC_DECREMENTER, (uint32_t[]){ 0x48000000 }, 1);
    }

    if (mode == IDE_LOOP_NO_OPT_IN) m.disable_ide_shortcut = 1;
    if (mode == IDE_LOOP_SINGLE_STEP) {
        CHECK_EQ(machine_step(&m), 1);
        CHECK_EQ(m.cpu.pc, head + 4);
        CHECK_EQ(m.ide[0].buf_pos, 508);
    } else if (mode == IDE_LOOP_DEC_DEADLINE) {
        CHECK_EQ(machine_step_sliced(&m, 3), 3);
        CHECK_EQ(m.cpu.pc, PPC_VEC_DECREMENTER);
        CHECK_EQ(m.cpu.srr0, head + 8);
        CHECK_EQ(m.cpu.dec_pending, 0);
        CHECK_EQ(m.ide[0].buf_pos, 508);
    } else if (mode == IDE_LOOP_RUN_TAIL) {
        m.slice_clocks = 100;
        CHECK_EQ(machine_run(&m, 2), 2);
        CHECK_EQ(m.cpu.pc, head + 8);
        CHECK_EQ(m.ide[0].buf_pos, 508);
    } else if (mode == IDE_LOOP_FAST || mode == IDE_LOOP_BAT || mode == IDE_LOOP_SLOW ||
               mode == IDE_LOOP_TLB || mode == IDE_LOOP_NO_OPT_IN) {
        const int fast = mode != IDE_LOOP_SLOW && mode != IDE_LOOP_NO_OPT_IN;
        /* Two words plus one dispatch clock, or 36/37 ordinary instructions per word. */
        const unsigned clocks = fast ? 3 : 2 * (write_loop ? 37 : 36);
        CHECK_EQ(machine_step_sliced(&m, clocks), clocks);
        CHECK_EQ(m.cpu.pc, alias + head + sizeof loop);
        CHECK_EQ(m.cpu.insn_count, clocks);
        CHECK_EQ(m.cpu.tb_ticks, (clocks + 6) / 8);
        CHECK_EQ(m.cpu.tb_clock_remainder, (clocks + 6) % 8);
        CHECK_EQ(m.cpu.dec, 100 - (clocks + 6) / 8);
        CHECK_EQ(m.cpu.gpr[30], alias + buffer + 4);
        CHECK_EQ(m.cpu.cr, 0x356789abu);
        CHECK_EQ(m.cpu.lr, fast ? 0x1234 : head + 4 * (link + 1));
        CHECK_EQ(m.cpu.ctr, fast ? 0x5678 : LEAF);
        CHECK_EQ(m.cpu.gpr[12], fast ? 0x1212 : DESCRIPTOR);
        CHECK_EQ(m.cpu.gpr[2], alias + TOC);
        CHECK_EQ(m.cpu.gpr[3], write_loop ? (fast ? 0x3333 : io_base) : 0x5678);
        CHECK_EQ(m.cpu.gpr[4], fast ? (write_loop ? 0x80ee : 0x4444) : IOBASES);
        CHECK_EQ(m.ide[0].status, 0x50);
        CHECK_EQ(m.ide[0].buf_pos, 512);
        CHECK_EQ(m.ide[0].irq_pending, write_loop);
        CHECK_EQ(m.irq.lines & (1u << BEBUS_IRQ_LINE_IDE), write_loop ? (1u << BEBUS_IRQ_LINE_IDE) : 0);
        uint32_t value;
        CHECK_EQ(bebus_read(&m.bus, buffer, 4, &value), BEBUS_OK);
        CHECK_EQ(value, write_loop ? 0xcafe80eeu : 0x12345678u);
        CHECK_EQ(memcmp(image + 508, write_loop ? "\xca\xfe\x80\xee" : "\x12\x34\x56\x78", 4), 0);
        CHECK_EQ(bebus_read(&m.bus, STACK + 20, 4, &value), BEBUS_OK);
        CHECK_EQ(value, fast ? 0 : TOC);
        if (paged) {
            CHECK_EQ(m.cpu.tlb_next_way[1][(head >> 12) & (PPC_TLB_SETS - 1)], 0);
            CHECK_EQ(m.cpu.tlb_next_way[0][(BUFFER >> 12) & (PPC_TLB_SETS - 1)], 0);
        }
    } else {
        const unsigned clocks = mode == IDE_LOOP_SHORT_SLICE ? 2 : 3;
        CHECK_EQ(machine_step_sliced(&m, clocks), clocks);
        CHECK_EQ(m.cpu.pc, alias + head + clocks * 4);
        CHECK_EQ(m.cpu.insn_count, clocks);
        CHECK_EQ(m.cpu.lr, 0x1234);
        CHECK_EQ(m.cpu.ctr, 0x5678);
        CHECK_EQ(m.ide[0].buf_pos, 508);
    }
    machine_free(&m);
}

static void test_ide_fast_slice(void)
{
    for (int write_loop = 0; write_loop < 2; write_loop++) {
        test_ide_loop(write_loop, IDE_LOOP_FAST);
        test_ide_loop(write_loop, IDE_LOOP_SLOW);
        test_ide_loop(write_loop, IDE_LOOP_NO_OPT_IN);
        test_ide_loop(write_loop, IDE_LOOP_SHORT_SLICE);
        test_ide_loop(write_loop, IDE_LOOP_BAD_LINK);
        test_ide_loop(write_loop, IDE_LOOP_SINGLE_STEP);
        test_ide_loop(write_loop, IDE_LOOP_BAT);
        test_ide_loop(write_loop, IDE_LOOP_TLB);
        test_ide_loop(write_loop, IDE_LOOP_BAD_PORT);
    }
    test_ide_loop(0, IDE_LOOP_BUFFER_ALIAS);
    test_ide_loop(0, IDE_LOOP_DEC_DEADLINE);
    test_ide_loop(0, IDE_LOOP_BAD_MAPPING);
    test_ide_loop(0, IDE_LOOP_TLB_MISS);
    test_ide_loop(0, IDE_LOOP_RUN_TAIL);
}

static void test_smp_reservation(void)
{
    machine m;
    if (machine_init(&m, 32, NULL, 0) != 0) { CHECK(0); return; }
    const uint32_t code[] = {
        0x7ca01828u,  /* lwarx r5,0,r3 */
        0x7cc0192du,  /* stwcx. r6,0,r3 */
    };
    load(&m, code, 2);
    m.cpu.gpr[3] = 0x1000;
    m.cpu.gpr[6] = 0x12345678;
    m.cpu.spr[PPC_SPR_EAR] = 0x80000000;
    m.cpu.xer = PPC_XER_SO;
    CHECK_EQ(ppc_step(&m.cpu), 1);
    m.cur_cpu = 1;
    CHECK_EQ(m.cpu1.bus.write(m.cpu1.bus.user, 0x101f, 1, 0x44), 0);
    m.cur_cpu = 0;
    CHECK_EQ(ppc_step(&m.cpu), 1);
    CHECK_EQ(m.cpu.cr >> 28, 1);
    CHECK_EQ(m.cpu.spr[PPC_SPR_EAR], 0x80000000);
    uint32_t word = 0;
    CHECK_EQ(bebus_read(&m.bus, 0x1000, 4, &word), BEBUS_OK);
    CHECK_EQ(word, 0);

    m.cpu.pc = BEBUS_RESET_PC;
    CHECK_EQ(ppc_step(&m.cpu), 1);
    m.cur_cpu = 1;
    CHECK_EQ(m.cpu1.bus.write(m.cpu1.bus.user, 0x1020, 4, 0xaabbccdd), 0);
    m.cur_cpu = 0;
    CHECK_EQ(ppc_step(&m.cpu), 1);
    CHECK_EQ(m.cpu.cr >> 28, 3);
    CHECK_EQ(bebus_read(&m.bus, 0x1000, 4, &word), BEBUS_OK);
    CHECK_EQ(word, 0x12345678);
    machine_free(&m);
}

static void test_cpu_timebase_divider(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    const uint32_t code[] = {0x48000000u}; /* b . */
    load(&m, code, 1);
    m.cpu.msr = 0;
    m.cpu.dec = 1;
    CHECK_EQ(machine_run(&m, 7), 7);
    CHECK_EQ(m.cpu.tb_ticks, 0);
    CHECK_EQ(m.cpu.dec, 1);
    CHECK_EQ(machine_run(&m, 1), 1);
    CHECK_EQ(m.cpu.tb_ticks, 1);
    CHECK_EQ(m.cpu.dec, 0);
    CHECK_EQ(machine_run(&m, 8), 8);
    CHECK_EQ(m.cpu.tb_ticks, 2);
    CHECK_EQ(m.cpu.dec, UINT32_MAX);
    CHECK_EQ(m.cpu.dec_pending, 1);
    machine_free(&m);
}

static void test_floppy_reset_interrupt(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    const uint32_t code[] = {0x48000000u};
    load(&m, code, 1);
    m.cpu.msr = 0;
    machine_io_write(&m, 0x3f2, 0x0c, 0);
    machine_io_write(&m, 0x3f2, 0x0d, 0);
    CHECK_EQ(machine_run(&m, 999), 999);
    CHECK_EQ(m.irq.lines, 0);
    CHECK_EQ(machine_run(&m, 1), 1);
    CHECK_EQ(m.irq.lines, 1u << 13);
    CHECK_EQ(m.pic.pic[0].irr, 1u << 6);
    machine_io_write(&m, 0x3f5, 0x08, 0);
    CHECK_EQ(m.irq.lines & (1u << 13), 0);
    uint8_t value = 0;
    machine_io_read(&m, 0x3f5, &value, 0);
    CHECK_EQ(value, 0xc0);
    machine_io_read(&m, 0x3f5, &value, 0);
    CHECK_EQ(value, 0);
    machine_free(&m);
}

static void test_front_panel_cpu_activity(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    m.cpu1_started = 1;
    const uint64_t window = m.clock_hz / 4;
    m.run_clocks = window;
    m.cpu.insn_count = m.cpu1.insn_count = window;
    CHECK_EQ(machine_sample_panel_leds(&m), 0);

    m.run_clocks += window;
    m.cpu.insn_count += window;
    m.cpu1.insn_count += window;
    m.cpu1.idle_insns += window;
    CHECK_EQ(machine_sample_panel_leds(&m), 0xf0);
    CHECK_EQ(machine_sample_panel_leds(&m), 0xf0);

    m.run_clocks += window;
    m.cpu.insn_count += window;
    m.cpu.idle_insns += window;
    m.cpu1.insn_count += window;
    CHECK_EQ(machine_sample_panel_leds(&m), 0x0f);

    uint8_t latch = 0xff;
    CHECK_EQ(machine_io_read(&m, 0x0c00, &latch, 0), 1);
    CHECK_EQ(latch, 0);
    CHECK_EQ(machine_io_write(&m, 0x0c00, 0x56, 0), 1);
    CHECK_EQ(machine_sample_panel_leds(&m), 0x56);
    CHECK_EQ(machine_io_write(&m, 0x0c00, 0, 0), 1);
    CHECK_EQ(machine_sample_panel_leds(&m), 0);
    machine_free(&m);
}

static void test_voodoo_bus_wait(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    CHECK_EQ(machine_enable_voodoo(&m, 2), 0);
    CHECK_EQ(machine_pci_boot_init(&m), 0);
    m.pci.fn[m.voodoo_slot].cfg[0x40] = 3;
    const ppc_bus bus = m.cpu.bus;
    const uint32_t program[] = {
        0xbfc30000, /* stmw r30,0(r3) */
        LWZ(4, 3, 0), LWZ(5, 3, 4), 0x48000000
    };
    load(&m, program, 4);
    m.cpu.gpr[3] = 0xd1400000;
    m.cpu.gpr[30] = 0x11223344;
    m.cpu.gpr[31] = 0x55667788;
    const uint32_t start = m.cpu.pc;
    CHECK_EQ(bus.write(bus.user, 0xd1000128, 4, 0x03000000), 0);
    for (unsigned i = 0; i < 63; ++i)
        CHECK_EQ(bus.write(bus.user, 0xd1000148, 4, i), 0);
    CHECK_EQ(machine_step(&m), 1);
    CHECK_EQ(m.voodoo.front_buffer, 0);
    CHECK_EQ(m.voodoo.retraces_to_swap, 2);
    CHECK_EQ(m.cpu.pc, start + 4);
    m.slice_clocks = 1000;
    CHECK_EQ(machine_run(&m, m.clock_hz / 60), m.clock_hz / 60);
    CHECK_EQ(m.voodoo.front_buffer, 0);
    CHECK_EQ(machine_run(&m, m.clock_hz / 60), m.clock_hz / 60);
    CHECK_EQ(m.cpu.gpr[4], 0x11223344);
    CHECK_EQ(m.cpu.gpr[5], 0x55667788);

    /* A read behind a single posted write waits even with free PCI slots. */
    m.cpu.pc = start + 4;
    CHECK_EQ(bus.write(bus.user, 0xd1000128, 4, 0x01000000), 0);
    CHECK_EQ(bus.write(bus.user, 0xd1400000, 4, 0x89abcdef), 0);
    CHECK_EQ(machine_step_sliced(&m, 2000), 2000);
    CHECK_EQ(m.cpu.pc, start + 4);
    CHECK_EQ(m.cpu.gpr[4], 0x11223344);
    CHECK_EQ(machine_run(&m, m.clock_hz / 60), m.clock_hz / 60);
    CHECK_EQ(m.cpu.gpr[4], 0x89abcdef);
    machine_free(&m);
}

static void test_voodoo_fifo_checkpoint(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    CHECK_EQ(machine_enable_voodoo(&m, 2), 0);
    CHECK_EQ(machine_pci_boot_init(&m), 0);
    const uint32_t program[] = { LI(5, 42), 0x48000000 };
    load(&m, program, 2);
    const ppc_bus bus = m.cpu.bus;
    m.pci.fn[m.voodoo_slot].cfg[0x40] = 3;
    voodoo_tick(&m.voodoo, m.clock_hz / 60, m.clock_hz, 3, 2);
    CHECK_EQ(bus.write(bus.user, 0xd1000228, 4, 0x56341207), 0);
    CHECK_EQ(bus.write(bus.user, 0xd1000128, 4, 0x01000000), 0);
    for (unsigned i = 0; i < 64; ++i)
        CHECK_EQ(bus.write(bus.user, 0xd1000148, 4, i + 1), 0);
    const uint32_t pc = m.cpu.pc;
    CHECK_EQ(machine_step(&m), 1);
    CHECK_EQ(machine_step_sliced(&m, 999), 999);
    CHECK_EQ(m.cpu.pc, pc);
    CHECK_EQ(m.cpu.tb_ticks, 125);
    CHECK_EQ(m.voodoo.queue_count, 64);
    char path[] = "/tmp/blink603-voodoo.XXXXXX";
    const int fd = mkstemp(path);
    if (fd < 0) { CHECK(0); machine_free(&m); return; }
    close(fd);
    CHECK_EQ(native_state_save(path, &m), 0);
    machine_free(&m);
    FILE *file = fopen(path, "rb");
    native_state_info info;
    if (file && native_state_probe(file, &info) == 0 &&
        machine_init(&m, info.ram_mb, NULL, 0) == 0) {
        CHECK_EQ(machine_enable_voodoo(&m, info.tmu_count), 0);
        CHECK_EQ(native_state_load(file, &m, &info), 0);
        CHECK_EQ(m.voodoo.queue_count, 64);
        CHECK_EQ(m.voodoo.retraces_since_swap, 1);
        CHECK_EQ(m.voodoo.clut_programmed, 1);
        CHECK_EQ(m.voodoo.clut[7], 0x123456);
        CHECK_EQ(m.cpu.pc, pc);
        m.slice_clocks = 4096;
        CHECK_EQ(machine_run(&m, m.clock_hz / 60), m.clock_hz / 60);
        CHECK_EQ(m.voodoo.queue_count, 0);
        CHECK_EQ(m.voodoo.front_buffer, 1);
        CHECK_EQ(m.cpu.gpr[5], 42);
        CHECK_EQ(voodoo_read(&m.voodoo, 0x148, 4, 3), 64);
        machine_free(&m);
    } else {
        CHECK(0);
    }
    if (file) fclose(file);
    unlink(path);
}

static void test_voodoo_triple_checkpoint(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    CHECK_EQ(machine_enable_voodoo(&m, 1), 0);
    voodoo_state *v = &m.voodoo;
    voodoo_write(v, 0x218, 4, 0x10080000, 3, 1); /* Three buffers, one page each */
    voodoo_write(v, 0x128, 4, 0x01000000, 3, 1);
    voodoo_write(v, 0x128, 4, 0x01000000, 3, 1);
    voodoo_write(v, 0x148, 4, 0x01020304, 3, 1);
    voodoo_write(v, 0x128, 4, 0x01000000, 3, 1);
    voodoo_write(v, 0x148, 4, 0x05060708, 3, 1);
    voodoo_tick(v, m.clock_hz / 60, m.clock_hz, 3, 1);
    CHECK_EQ(v->front_buffer, 1);
    CHECK_EQ(v->queue_count, 2);
    CHECK_EQ(voodoo_read(v, 0x148, 4, 3), 0x01020304);
    char path[] = "/tmp/blink603-triple.XXXXXX";
    const int fd = mkstemp(path);
    if (fd < 0) { CHECK(0); machine_free(&m); return; }
    close(fd);
    CHECK_EQ(native_state_save(path, &m), 0);
    machine_free(&m);
    FILE *file = fopen(path, "rb");
    native_state_info info;
    if (file && native_state_probe(file, &info) == 0 &&
        machine_init(&m, info.ram_mb, NULL, 0) == 0) {
        CHECK_EQ(machine_enable_voodoo(&m, info.tmu_count), 0);
        CHECK_EQ(native_state_load(file, &m, &info), 0);
        CHECK_EQ(voodoo_status(v) >> 28, 2);
        voodoo_tick(v, m.clock_hz / 60, m.clock_hz, 3, 1);
        CHECK_EQ(v->front_buffer, 2);
        CHECK_EQ(voodoo_read(v, 0x148, 4, 3), 0x05060708);
        CHECK_EQ(voodoo_status(v) >> 28, 1);
        voodoo_tick(v, m.clock_hz / 60, m.clock_hz, 3, 1);
        CHECK_EQ(v->front_buffer, 0);
        CHECK_EQ(voodoo_status(v) >> 28, 0);
        machine_free(&m);
    } else {
        CHECK(0);
    }
    if (file) fclose(file);
    unlink(path);
}

static void test_front_panel_checkpoint(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    uint8_t value = 0xff;
    CHECK_EQ(machine_io_read(&m, 0x0c00, &value, 0), 1);
    CHECK_EQ(value, 0);
    CHECK_EQ(machine_io_write(&m, 0x0c00, 0xa5, 0), 1);
    CHECK_EQ(machine_io_read(&m, 0x0c00, &value, 0), 1);
    CHECK_EQ(value, 0xa5);
    char path[] = "/tmp/blink603-leds.XXXXXX";
    const int fd = mkstemp(path);
    if (fd < 0) { CHECK(0); machine_free(&m); return; }
    close(fd);
    const int saved = native_state_save(path, &m);
    CHECK_EQ(saved, 0);
    machine_free(&m);
    FILE *file = saved == 0 ? fopen(path, "rb") : NULL;
    CHECK(file != NULL);
    if (file) {
        native_state_info info;
        if (native_state_probe(file, &info) != 0 || machine_init(&m, info.ram_mb, NULL, 0) != 0) {
            CHECK(0);
        } else {
            CHECK_EQ(native_state_load(file, &m, &info), 0);
            CHECK_EQ(machine_io_read(&m, 0x0c00, &value, 0), 1);
            CHECK_EQ(value, 0xa5);
            CHECK_EQ(machine_sample_panel_leds(&m), 0xa5);
            machine_free(&m);
        }
        fclose(file);
    }
    unlink(path);
}

static void test_kbc_timed_checkpoint(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    m.kbc.clock_hz = m.clock_hz;
    CHECK_EQ(machine_io_write(&m, KBC_PORT_CMD, 0x20, 0), 1);
    kbc_tick(&m.kbc, 300);
    const uint32_t remaining = m.kbc.input_clocks;
    CHECK(remaining > 0);

    char path[] = "/tmp/blink603-kbc.XXXXXX";
    const int fd = mkstemp(path);
    if (fd < 0) { CHECK(0); machine_free(&m); return; }
    close(fd);
    const int saved = native_state_save(path, &m);
    CHECK_EQ(saved, 0);
    machine_free(&m);

    FILE *file = saved == 0 ? fopen(path, "rb") : NULL;
    CHECK(file != NULL);
    if (file) {
        native_state_info info;
        if (native_state_probe(file, &info) != 0 || machine_init(&m, info.ram_mb, NULL, 0) != 0) {
            CHECK(0);
        } else {
            CHECK_EQ(native_state_load(file, &m, &info), 0);
            CHECK_EQ(m.kbc.clock_hz, m.clock_hz);
            CHECK_EQ(m.kbc.input_clocks, remaining);
            kbc_tick(&m.kbc, remaining);
            CHECK_EQ(m.kbc.status & (KBC_STATUS_IBF | KBC_STATUS_OBF), 0);
            kbc_tick(&m.kbc, (m.clock_hz + 9999) / 10000);
            uint8_t value = 0;
            CHECK_EQ(machine_io_read(&m, KBC_PORT_DATA, &value, 0), 1);
            CHECK_EQ(value, KBC_RESET_CMD_BYTE);
            machine_free(&m);
        }
        fclose(file);
    }
    unlink(path);
}

static void test_floppy_seek_checkpoint(void)
{
    char path[] = "/tmp/bebox-fdc-state.XXXXXX";
    const int fd = mkstemp(path);
    if (fd < 0) { CHECK(0); return; }
    close(fd);

    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); goto cleanup; }
    const uint32_t code[] = {0x48000000u};
    load(&m, code, 1);
    m.cpu.msr = 0;
    machine_io_write(&m, 0x3f2, 0x0c, 0);
    for (unsigned i = 0; i < 5; ++i) {
        uint8_t ignored = 0;
        machine_io_write(&m, 0x3f5, 8, 0);
        machine_io_read(&m, 0x3f5, &ignored, 0);
        machine_io_read(&m, 0x3f5, &ignored, 0);
    }
    const uint8_t seeks[] = {0x0f, 0, 7, 0x0f, 1, 42};
    for (unsigned i = 0; i < sizeof seeks; ++i)
        machine_io_write(&m, 0x3f5, seeks[i], 0);
    CHECK_EQ(machine_run(&m, 5000), 5000);
    CHECK_EQ(m.irq.lines, 0);
    const int saved = native_state_save(path, &m);
    CHECK_EQ(saved, 0);
    machine_free(&m);
    if (saved != 0) goto cleanup;

    FILE *file = fopen(path, "rb");
    if (!file) { CHECK(0); goto cleanup; }
    native_state_info info;
    if (native_state_probe(file, &info) != 0 || machine_init(&m, info.ram_mb, NULL, 0) != 0) {
        CHECK(0);
    } else {
        CHECK_EQ(native_state_load(file, &m, &info), 0);
        CHECK_EQ(machine_run(&m, 14999), 14999);
        CHECK_EQ(m.irq.lines, 0);
        CHECK_EQ(machine_run(&m, 1), 1);
        CHECK_EQ(m.irq.lines, 1u << 13);
        uint8_t value = 0;
        machine_io_write(&m, 0x3f5, 8, 0);
        machine_io_read(&m, 0x3f5, &value, 0);
        CHECK_EQ(value, 0x21);
        machine_io_read(&m, 0x3f5, &value, 0);
        CHECK_EQ(value, 42);
        machine_io_write(&m, 0x3f5, 0x0e, 0);
        machine_io_read(&m, 0x3f5, &value, 0);
        CHECK_EQ(value, 7);
        machine_free(&m);
    }
    fclose(file);

cleanup:
    unlink(path);
}

static void test_floppy_media_checkpoint(void)
{
    char image[] = "/tmp/blink603-floppy.XXXXXX";
    char checkpoint[] = "/tmp/blink603-floppy-save.XXXXXX";
    const int image_fd = mkstemp(image);
    const int save_fd = mkstemp(checkpoint);
    if (save_fd >= 0) close(save_fd);
    if (image_fd < 0 || save_fd < 0) {
        CHECK(0);
        if (image_fd >= 0) { close(image_fd); unlink(image); }
        if (save_fd >= 0) unlink(checkpoint);
        return;
    }
    const uint8_t marker = 0xa6;
    CHECK_EQ(ftruncate(image_fd, 1440 * 1024), 0);
    CHECK_EQ(write(image_fd, &marker, 1), 1);
    close(image_fd);

    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) {
        CHECK(0);
    } else {
        CHECK_EQ(machine_attach_floppy(&m, image), 0);
        machine_io_write(&m, 0x3f2, 0x1c, 0);
        const uint8_t read[] = {0x46, 0, 0, 0, 1, 2, 18, 0x1b, 0xff};
        for (unsigned i = 0; i < sizeof read; ++i)
            machine_io_write(&m, 0x3f5, read[i], 0);
        CHECK_EQ(m.fdc.dma_pending, 1);
        CHECK_EQ(native_state_save(checkpoint, &m), 0);
        machine_free(&m);
        FILE *file = fopen(checkpoint, "rb");
        native_state_info info;
        if (!file || native_state_probe(file, &info) != 0 ||
            machine_init(&m, 16, NULL, 0) != 0) {
            CHECK(0);
        } else {
            CHECK(!strcmp(info.floppy, image));
            CHECK_EQ(machine_attach_floppy(&m, info.floppy), 0);
            CHECK_EQ(native_state_load(file, &m, &info), 0);
            CHECK_EQ(m.fdc.dma_pending, 1);
            /* Address 0x1000, one sector in DMA channel 2. */
            const uint8_t ports[][2] = {{0x0c, 0}, {4, 0}, {4, 0x10}, {5, 0xff}, {5, 1},
                                       {0x81, 0}, {0x0b, 0x46}, {0x0a, 2}};
            for (unsigned i = 0; i < sizeof ports / sizeof ports[0]; ++i)
                machine_io_write(&m, ports[i][0], ports[i][1], 0);
            uint32_t value = 0;
            CHECK_EQ(m.fdc.dma_pending, 0);
            CHECK_EQ(bebus_read(&m.bus, 0x1000, 1, &value), BEBUS_OK);
            CHECK_EQ(value, marker);
            CHECK_EQ(m.irq.lines & (1u << 13), 1u << 13);
            machine_free(&m);
        }
        if (file) fclose(file);
    }
    unlink(image);
    unlink(checkpoint);
}

static void codec_write(machine *m, uint8_t reg, uint8_t value)
{
    machine_io_write(m, CS4231_BASE, reg, 0);
    machine_io_write(m, CS4231_BASE + 1, value, 0);
}

static void test_codec_playback_dma(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    const uint32_t code[] = {0x48000000u};
    load(&m, code, 1);
    m.cpu.msr = 0;
    CHECK_EQ(bebus_write(&m.bus, 0x2000, 4, 0x0080ff40u), BEBUS_OK);
    machine_io_write(&m, 0xd8, 0, 0); /* clear high/low latch */
    machine_io_write(&m, 0xc8, 0, 0);
    machine_io_write(&m, 0xc8, 0x10, 0); /* word address 0x1000 */
    machine_io_write(&m, 0xca, 1, 0);
    machine_io_write(&m, 0xca, 0, 0); /* two words */
    machine_io_write(&m, 0xd6, 0x4a, 0); /* channel 6, memory to device */
    machine_io_write(&m, 0xd4, 2, 0);
    CHECK_EQ(machine_run(&m, 17000), 17000);
    CHECK_EQ(m.cs4231.frames, 0);
    CHECK_EQ(m.dma.slave.addr[6], 0x1000);
    codec_write(&m, 6, 0);
    codec_write(&m, 7, 0x80); /* right DAC muted */
    codec_write(&m, 8, 0x10); /* unsigned 8-bit stereo */
    codec_write(&m, 15, 1);
    codec_write(&m, 14, 0);
    codec_write(&m, 10, 2);
    codec_write(&m, 9, 1);
    CHECK_EQ(machine_run(&m, 17000), 17000);
    CHECK_EQ(m.cs4231.frames, 2);
    CHECK_EQ(m.cs4231.ring[0], -32768);
    CHECK_EQ(m.cs4231.ring[1], 0);
    CHECK_EQ(m.cs4231.ring[2], 32512);
    CHECK_EQ(m.cs4231.ring[3], 0);
    CHECK_EQ(m.dma.slave.mask & 4, 4);
    CHECK_EQ(m.dma.slave.status & 4, 4);
    CHECK_EQ(m.irq.lines, 1u << 17);
    machine_io_write(&m, CS4231_BASE + 2, 0, 0);
    CHECK_EQ(m.irq.lines, 0);
    machine_free(&m);
}

static void test_codec_playback_restart(void)
{
    for (unsigned batch = 0; batch < 2; batch++) {
        machine m;
        if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
        const uint32_t code[] = {0x48000000u};
        load(&m, code, 1);
        m.cpu.msr = 0;
        CHECK_EQ(bebus_write(&m.bus, 0x2000, 2, 0x0080u), BEBUS_OK);
        machine_io_write(&m, 0xd8, 0, 0);
        machine_io_write(&m, 0xc8, 0, 0);
        machine_io_write(&m, 0xc8, 0x10, 0); /* DMA6 word address 0x1000. */
        machine_io_write(&m, 0xca, 0, 0);
        machine_io_write(&m, 0xca, 0, 0);
        machine_io_write(&m, 0xd6, 0x4a, 0);
        machine_io_write(&m, 0xd4, 2, 0);
        codec_write(&m, 8, 0x10); /* 8000 Hz, unsigned 8-bit stereo. */
        codec_write(&m, 9, 1);

        const uint32_t period = (m.clock_hz + 7999u) / 8000u;
        const uint32_t half = period / 2;
        CHECK_EQ(machine_run(&m, half), half);
        CHECK_EQ(m.dma.slave.addr[6], 0x1000);

        /* Let the scheduler observe the disabled interval before restarting. */
        codec_write(&m, 9, 0x41); /* Playback enabled with PIO selected. */
        if (batch) CHECK_EQ(machine_run(&m, half), half);
        else CHECK_EQ(machine_step(&m), 1);
        CHECK_EQ(m.dma.slave.addr[6], 0x1000);

        codec_write(&m, 9, 1);
        CHECK_EQ(machine_run(&m, period - 1), period - 1);
        CHECK_EQ(m.dma.slave.addr[6], 0x1000);
        CHECK_EQ(m.cs4231.frames, 0);
        CHECK_EQ(machine_run(&m, 1), 1);
        CHECK_EQ(m.dma.slave.addr[6], 0x1001);
        CHECK_EQ(m.cs4231.frames, 1);
        machine_free(&m);
    }
}

/* The BeOS driver selects byte transfers on the secondary DMA controller. */
static void test_codec_playback_extended_dma(void)
{
    machine m;
    if (machine_init(&m, 32, NULL, 0) != 0) { CHECK(0); return; }
    const uint32_t code[] = {0x48000000u};
    load(&m, code, 1);
    m.cpu.msr = 0;

    CHECK_EQ(bebus_write(&m.bus, 0x010c2020, 4, 0x1234abcdu), BEBUS_OK);
    CHECK_EQ(machine_io_write(&m, 0x4d6, 0x32, 0), 1);
    CHECK_EQ(machine_io_write(&m, 0x489, 0x81, 0), 1);
    uint8_t high_page = 0;
    CHECK_EQ(machine_io_read(&m, 0x489, &high_page, 0), 1);
    CHECK_EQ(high_page, 0x81);
    machine_io_write(&m, 0x89, 0x0c, 0);
    machine_io_write(&m, 0xd8, 0, 0);
    machine_io_write(&m, 0xc8, 0x20, 0);
    machine_io_write(&m, 0xc8, 0x20, 0);
    machine_io_write(&m, 0xca, 3, 0);
    machine_io_write(&m, 0xca, 0, 0);
    machine_io_write(&m, 0xd6, 0x0a, 0);
    machine_io_write(&m, 0xd4, 2, 0);
    CHECK_EQ(dma_channel_phys(&m.dma.slave, 6), 0x010c2020);

    codec_write(&m, 6, 0);
    codec_write(&m, 7, 0);
    codec_write(&m, 8, 0xdb); /* signed big-endian 16-bit stereo */
    codec_write(&m, 10, 2);
    codec_write(&m, 9, 1);
    machine_run(&m, 2000);
    CHECK_EQ(m.cs4231.frames, 1);
    CHECK_EQ((uint16_t)m.cs4231.ring[0], 0x1234);
    CHECK_EQ((uint16_t)m.cs4231.ring[1], 0xabcd);
    CHECK_EQ(m.dma.slave.addr[6], 0x2024);
    CHECK_EQ(m.dma.slave.status & 4, 4);
    CHECK_EQ(m.irq.lines, 1u << 17);
    machine_free(&m);
}

static void test_codec_capture_dma(void)
{
    const struct { uint8_t format, control; int masked; uint32_t sample; } cases[] = {
        {0x00, 0x02, 0, 0x80808080u}, /* zero capture format falls back to playback */
        {0x20, 0x02, 0, 0xffffffffu}, /* mu-law */
        {0x60, 0x02, 0, 0xd5d5d5d5u}, /* A-law */
        {0xc0, 0x02, 0, 0x00000000u}, /* signed PCM */
        {0x00, 0x02, 1, 0x11223344u}, /* masked DMA */
        {0x00, 0x82, 0, 0x11223344u}, /* PIO capture */
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        machine m;
        if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
        const uint32_t code[] = {0x48000000u};
        load(&m, code, 1);
        m.cpu.msr = 0;
        CHECK_EQ(bebus_write(&m.bus, 0x2000, 4, 0x11223344u), BEBUS_OK);
        CHECK_EQ(bebus_write(&m.bus, 0x2004, 4, 0xaabbccddu), BEBUS_OK);
        machine_io_write(&m, 0xd8, 0, 0);
        machine_io_write(&m, 0xcc, 0, 0);
        machine_io_write(&m, 0xcc, 0x10, 0);
        machine_io_write(&m, 0xce, 1, 0);
        machine_io_write(&m, 0xce, 0, 0);
        machine_io_write(&m, 0xd6, 0x47, 0);
        if (!cases[i].masked) machine_io_write(&m, 0xd4, 3, 0);
        codec_write(&m, 12, 0x40);
        codec_write(&m, 8, 0x10);
        codec_write(&m, 28, cases[i].format);
        codec_write(&m, 31, 1);
        codec_write(&m, 30, 0);
        codec_write(&m, 10, 2);
        codec_write(&m, 9, cases[i].control);
        const int transfers = !cases[i].masked && cases[i].control == 2;
        CHECK_EQ(machine_run(&m, 8300), 8300);
        CHECK_EQ(m.dma.slave.addr[7], 0x1000);
        CHECK_EQ(machine_run(&m, 8700), 8700);
        uint32_t sample;
        CHECK_EQ(bebus_read(&m.bus, 0x2000, 4, &sample), BEBUS_OK);
        CHECK_EQ(sample, cases[i].sample);
        CHECK_EQ(bebus_read(&m.bus, 0x2004, 4, &sample), BEBUS_OK);
        CHECK_EQ(sample, 0xaabbccddu);
        CHECK_EQ(m.dma.slave.addr[7], transfers ? 0x1002 : 0x1000);
        CHECK_EQ(m.dma.slave.count[7], transfers ? 0xffff : 1);
        CHECK_EQ(m.dma.slave.status & 8, transfers ? 8 : 0);
        CHECK_EQ(m.cs4231.regs[24] & 0x70, transfers ? 0x20 : 0);
        CHECK_EQ(m.irq.lines, transfers ? (1u << 17) : 0);
        uint8_t status;
        CHECK_EQ(machine_io_read(&m, CS4231_BASE + 2, &status, 0), 1);
        CHECK_EQ(status, transfers ? 3 : 2);
        machine_io_write(&m, CS4231_BASE + 2, 0, 0);
        CHECK_EQ(m.irq.lines, 0);
        CHECK_EQ(machine_io_read(&m, CS4231_BASE + 2, &status, 0), 1);
        CHECK_EQ(status, 2);
        machine_free(&m);
    }
}

static void test_capture_dma_invalidates_reservations(void)
{
    const unsigned slices[] = {0, 7, 1000};
    const uint32_t reserve[] = {0x7ca01828u, 0x48000000u}; /* lwarx r5,0,r3; b . */
    const uint32_t conditional_store = 0x7cc0192du; /* stwcx. r6,0,r3 */
    for (unsigned model = 0; model < 2; ++model) {
        for (unsigned mode = 0; mode < sizeof slices / sizeof slices[0]; ++mode) {
            machine m;
            if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
            machine_set_cpu_model(&m, model);
            m.slice_clocks = slices[mode];
            m.cpu1_started = 1;
            m.cpu.pc = 0x4000;
            m.cpu1.pc = 0x5000;
            m.cpu.msr = m.cpu1.msr = 0;
            put_guest_words(&m, m.cpu.pc, reserve, 2);
            put_guest_words(&m, m.cpu1.pc, reserve, 2);
            m.cpu.gpr[3] = m.cpu1.gpr[3] = 0x2004;
            CHECK_EQ(bebus_write(&m.bus, 0x2000, 4, 0x11223344u), BEBUS_OK);
            CHECK_EQ(machine_run(&m, 2), 2);
            CHECK_EQ(m.cpu.reserve_ea, 0x2004);
            CHECK_EQ(m.cpu1.reserve_ea, 0x2004);

            /* Capture writes the next two stereo samples into the reserved block. */
            const uint8_t ports[][2] = {
                {0xd8, 0}, {0xcc, 0}, {0xcc, 0x10}, {0xce, 1},
                {0xce, 0}, {0xd6, 0x47}, {0xd4, 3},
            };
            for (unsigned i = 0; i < sizeof ports / sizeof ports[0]; ++i)
                machine_io_write(&m, ports[i][0], ports[i][1], 0);
            codec_write(&m, 12, 0x40);
            codec_write(&m, 8, 0x10);
            codec_write(&m, 31, 1);
            codec_write(&m, 30, 0);
            codec_write(&m, 10, 2);
            codec_write(&m, 9, 2);
            CHECK_EQ(machine_run(&m, 36000), 36000);
            CHECK_EQ(m.dma.slave.status & 8, 8);
            CHECK_EQ(m.irq.lines & (1u << 17), 1u << 17);
            uint32_t sample = 0;
            CHECK_EQ(bebus_read(&m.bus, 0x2000, 4, &sample), BEBUS_OK);
            CHECK_EQ(sample, 0x80808080);
            CHECK_EQ(m.cpu.reserve_ea, UINT32_MAX);
            CHECK_EQ(m.cpu1.reserve_ea, UINT32_MAX);

            put_guest_words(&m, m.cpu.pc, &conditional_store, 1);
            put_guest_words(&m, m.cpu1.pc, &conditional_store, 1);
            m.cpu.gpr[6] = m.cpu1.gpr[6] = 0x12345678;
            CHECK_EQ(machine_run(&m, 1), 1);
            CHECK_EQ(m.cpu.cr >> 28, 0);
            CHECK_EQ(m.cpu1.cr >> 28, 0);
            CHECK_EQ(bebus_read(&m.bus, 0x2004, 4, &sample), BEBUS_OK);
            CHECK_EQ(sample, 0);
            machine_free(&m);
        }
    }
}

static void test_codec_duplex_dma(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    const uint32_t code[] = {0x48000000u};
    load(&m, code, 1);
    m.cpu.msr = 0;
    CHECK_EQ(bebus_write(&m.bus, 0x2000, 4, 0x1080f090u), BEBUS_OK);
    CHECK_EQ(bebus_write(&m.bus, 0x2004, 4, 0x1080f090u), BEBUS_OK);
    machine_io_write(&m, 0xd8, 0, 0);
    machine_io_write(&m, 0xc8, 0, 0);
    machine_io_write(&m, 0xc8, 0x10, 0);
    machine_io_write(&m, 0xca, 3, 0);
    machine_io_write(&m, 0xca, 0, 0);
    machine_io_write(&m, 0xd6, 0x4a, 0);
    machine_io_write(&m, 0xcc, 0, 0);
    machine_io_write(&m, 0xcc, 0x18, 0);
    machine_io_write(&m, 0xce, 3, 0);
    machine_io_write(&m, 0xce, 0, 0);
    machine_io_write(&m, 0xd6, 0x47, 0);
    machine_io_write(&m, 0xd4, 2, 0);
    machine_io_write(&m, 0xd4, 3, 0);
    codec_write(&m, 12, 0x40);
    codec_write(&m, 6, 0);
    codec_write(&m, 7, 0);
    codec_write(&m, 8, 0x10);
    codec_write(&m, 15, 4);
    codec_write(&m, 14, 0);
    codec_write(&m, 10, 2);
    codec_write(&m, 9, 3);

    /* Win32 completes both DMA channels with the first capture IRQ unacknowledged. */
    CHECK_EQ(machine_run(&m, 43000), 43000);
    CHECK_EQ(m.irq.lines & (1u << 17), 1u << 17);
    CHECK_EQ(m.cs4231.regs[24] & 0x30, 0x20);
    CHECK_EQ(m.cs4231.frames, 4);
    CHECK_EQ(m.cs4231.play_count, 0);
    CHECK_EQ(m.dma.slave.addr[6], 0x1004);
    CHECK_EQ(m.dma.slave.addr[7], 0x1804);
    CHECK_EQ(m.dma.slave.status & 12, 12);
    uint32_t capture;
    CHECK_EQ(bebus_read(&m.bus, 0x3000, 4, &capture), BEBUS_OK);
    CHECK_EQ(capture, 0x80808080u);
    CHECK_EQ(bebus_read(&m.bus, 0x3004, 4, &capture), BEBUS_OK);
    CHECK_EQ(capture, 0x80808080u);
    CHECK_EQ(m.cs4231.ring[0], -28672);
    CHECK_EQ(m.cs4231.ring[1], 0);
    machine_free(&m);
}

static void test_mpc105_processor_id(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    const uint32_t address = MACH_IO_BASE + 0xcf8;
    const uint32_t data = MACH_IO_BASE + 0xcfc;
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, address, 4, 0xa8000080u), 0);
    /* PICR1's CPU identity is bit 15 in PCI byte ordering. */
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, data + 1, 1, 0xc2), 0);
    uint32_t value = 0;
    for (unsigned i = 0; i < 2; ++i) {
        m.cur_cpu = i;
        CHECK_EQ(m.cpu.bus.read(m.cpu.bus.user, data + 1, 1, &value), 0);
        CHECK_EQ(value & 0x80, i ? 0x80 : 0);
        CHECK_EQ(m.cpu.bus.read(m.cpu.bus.user, data, 4, &value), 0);
        CHECK_EQ(value & 0x00800000u, i ? 0x00800000u : 0);
    }
    machine_free(&m);
}

static void test_firmware_pci_bars(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    const uint32_t address = MACH_IO_BASE + 0xcf8;
    const uint32_t data = MACH_IO_BASE + 0xcfc;
    static const struct { uint32_t selector, readback; } probes[] = {
        {0x10000080u, 0},          /* MPC105 has no BAR. */
        {0x10580080u, 0},          /* ISA bridge has no BAR. */
        {0x10600080u, 0x01ffffffu}, /* NCR I/O, 256 bytes. */
        {0x14600080u, 0x00ffffffu}, /* NCR memory, 256 bytes. */
        {0x18600080u, 0},          /* NCR has only two BARs. */
        {0x10680080u, 0x080000ffu}, /* Cirrus prefetchable memory, 16 MiB. */
    };
    for (size_t i = 0; i < sizeof probes / sizeof probes[0]; ++i) {
        uint32_t value = 0;
        CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, address, 4, probes[i].selector), 0);
        CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, data, 4, UINT32_MAX), 0);
        CHECK_EQ(m.cpu.bus.read(m.cpu.bus.user, data, 4, &value), 0);
        CHECK_EQ(value, probes[i].readback);
    }
    machine_free(&m);
}

static void test_s3_pci_bars(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    CHECK_EQ(machine_enable_s3(&m), 0);
    CHECK_EQ(m.pci.count, 4);
    const uint32_t address = MACH_IO_BASE + 0xcf8, data = MACH_IO_BASE + 0xcfc;
    uint32_t value = 0;
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, address, 4, 0x00680080u), 0);
    CHECK_EQ(m.cpu.bus.read(m.cpu.bus.user, data, 4, &value), 0);
    CHECK_EQ(value, 0x3353c088u);
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, address, 4, 0x10680080u), 0);
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, data, 4, UINT32_MAX), 0);
    CHECK_EQ(m.cpu.bus.read(m.cpu.bus.user, data, 4, &value), 0);
    CHECK_EQ(value, 0x000080ffu);
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, data, 4, 0x00000001u), 0);
    CHECK_EQ(m.vga.bar0, 0x01000000u);
    machine_free(&m);
}

static void test_rom_empty_ide_status(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    for (unsigned firmware = 0; firmware < 2; ++firmware) {
        m.bus.rom_present = (int)firmware;
        for (unsigned drive = 0; drive < 2; ++drive) {
            machine_io_write(&m, 0x1f6, (uint8_t)(0xa0 | (drive << 4)), 0);
            for (unsigned i = 0; i < 2; ++i) {
                uint8_t value = 0x55;
                CHECK_EQ(machine_io_read(&m, i ? 0x3f6 : 0x1f7, &value, 0), 1);
                CHECK_EQ(value, firmware ? 0 : 0xff);
            }
        }
    }
    machine_free(&m);
}

static void test_ne2000_interrupt_route(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    CHECK_EQ(machine_enable_net(&m), 0);
    const unsigned line = 1u << BEBUS_IRQ_LINE_NET;
    const uint16_t base = 0x340;
    uint8_t value;
    machine_io_read(&m, NE2000_IO_BASE, &value, 0);
    CHECK_EQ(value, 0xff);
    m.cpu.bus.write(m.cpu.bus.user, MACH_IO_BASE + 0xcf8, 4, 0x10780080u);
    m.cpu.bus.write(m.cpu.bus.user, MACH_IO_BASE + 0xcfc, 4, 0x41030000u);
    machine_io_read(&m, base, &value, 0);
    CHECK_EQ(value, 0xff);
    m.cpu.bus.write(m.cpu.bus.user, MACH_IO_BASE + 0xcf8, 4, 0x04780080u);
    m.cpu.bus.write(m.cpu.bus.user, MACH_IO_BASE + 0xcfc, 4, 0x01000000u);
    machine_io_read(&m, base, &value, 0);
    CHECK_EQ(value, 0x21);
    machine_io_write(&m, base + 15, 0x40, 0);
    machine_io_write(&m, base, 0x0a, 0); /* STA + empty remote read */
    CHECK_EQ(m.irq.lines & line, line);
    machine_io_write(&m, base + 7, 0x40, 0);
    CHECK_EQ(m.irq.lines & line, 0);
    machine_free(&m);
}

static void test_uart_interrupt_routes(void)
{
    const uint16_t ports[] = {0x3f8, 0x2f8, 0x380, 0x388};
    const unsigned pic_inputs[] = {4, 3, 0, 0};
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    for (unsigned i = 0; i < 4; ++i) {
        const uint16_t port = ports[i];
        const uint32_t line = 1u << (27 - i);
        uint8_t value = 0;
        machine_io_write(&m, port + 1, 2, 0);
        CHECK_EQ(m.irq.lines & line, 0);
        machine_io_write(&m, port + 4, 8, 0);
        CHECK_EQ(m.irq.lines & line, line);
        CHECK_EQ(m.pic.pic[0].irr & 0x18, i < 2 ? 1u << pic_inputs[i] : 0);
        CHECK(machine_io_read(&m, port + 2, &value, 0));
        CHECK_EQ(value, 2);
        CHECK_EQ(m.irq.lines & line, 0);
        CHECK_EQ(m.pic.pic[0].irr & 0x18, 0);
        machine_io_write(&m, port, 'A', 0);
        CHECK_EQ(m.irq.lines & line, line);
        machine_io_write(&m, port + 4, 0, 0);
        CHECK_EQ(m.irq.lines & line, 0);
    }
    machine_free(&m);
}

static void test_codec_timer(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    const uint32_t code[] = {0x48000000u};
    load(&m, code, 1);
    m.cpu.msr = 0;
    codec_write(&m, 12, 0x40);
    codec_write(&m, 20, 6);
    codec_write(&m, 21, 0);
    codec_write(&m, 10, 2);
    codec_write(&m, 16, 0x40);

    CHECK_EQ(machine_run(&m, 3999), 3999);
    CHECK_EQ(m.cs4231.regs[24], 0);
    CHECK_EQ(machine_run(&m, 1), 1);
    CHECK_EQ(m.cs4231.regs[24], 0x40);
    CHECK_EQ(m.irq.lines & (1u << 17), 1u << 17);
    CHECK_EQ(m.cs4231.frames, 0);
    machine_io_write(&m, CS4231_BASE + 2, 0, 0);
    CHECK_EQ(m.irq.lines & (1u << 17), 0);
    CHECK_EQ(machine_run(&m, 4000), 4000);
    CHECK_EQ(m.cs4231.regs[24], 0x40);
    codec_write(&m, 16, 0);
    codec_write(&m, 24, 0x30);
    CHECK_EQ(machine_run(&m, 5000), 5000);
    CHECK_EQ(m.cs4231.regs[24], 0);
    CHECK_EQ(m.irq.lines & (1u << 17), 0);
    machine_free(&m);
}

static void test_codec_checkpoint(void)
{
    char directory[] = "/tmp/bebox-capture.XXXXXX";
    if (!mkdtemp(directory)) { CHECK(0); return; }
    char path[sizeof directory + sizeof "/state"];
    snprintf(path, sizeof path, "%s/state", directory);
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); goto cleanup; }
    const uint32_t code[] = {0x48000000u};
    load(&m, code, 1);
    m.cpu.msr = 0;
    machine_io_write(&m, 0xd8, 0, 0);
    machine_io_write(&m, 0xcc, 0, 0);
    machine_io_write(&m, 0xcc, 0x10, 0);
    machine_io_write(&m, 0xce, 2, 0);
    machine_io_write(&m, 0xce, 0, 0);
    machine_io_write(&m, 0xd4, 3, 0);
    codec_write(&m, 12, 0x40);
    codec_write(&m, 8, 0x10);
    codec_write(&m, 31, 1);
    codec_write(&m, 30, 0);
    codec_write(&m, 10, 2);
    codec_write(&m, 9, 2);
    codec_write(&m, 20, 15);
    codec_write(&m, 21, 0);
    codec_write(&m, 16, 0x40);
    CHECK_EQ(machine_run(&m, 9500), 9500);
    CHECK_EQ(m.dma.slave.addr[7], 0x1001);
    CHECK_EQ(m.cs4231.capture_count, 0);
    CHECK_EQ(m.irq.lines, 0);
    const int saved = native_state_save(path, &m);
    CHECK_EQ(saved, 0);
    machine_free(&m);
    if (saved != 0) goto cleanup;

    FILE *file = fopen(path, "rb");
    CHECK(file != NULL);
    if (!file) goto cleanup;
    native_state_info info;
    const int probed = native_state_probe(file, &info);
    CHECK_EQ(probed, 0);
    if (probed == 0) {
        if (machine_init(&m, info.ram_mb, NULL, 0) != 0) CHECK(0);
        else {
            const int restored = native_state_load(file, &m, &info);
            CHECK_EQ(restored, 0);
            if (restored == 0) {
                CHECK_EQ(machine_run(&m, 499), 499);
                CHECK_EQ(m.cs4231.regs[24], 0);
                CHECK_EQ(machine_run(&m, 1), 1);
                CHECK_EQ(m.cs4231.regs[24], 0x40);
                CHECK_EQ(m.irq.lines, 1u << 17);
                codec_write(&m, 16, 0);
                machine_io_write(&m, CS4231_BASE + 2, 0, 0);
                CHECK_EQ(machine_run(&m, 7000), 7000);
                uint32_t sample;
                CHECK_EQ(bebus_read(&m.bus, 0x2000, 4, &sample), BEBUS_OK);
                CHECK_EQ(sample, 0x80808080u);
                CHECK_EQ(m.dma.slave.addr[7], 0x1002);
                CHECK_EQ(m.cs4231.capture_count, 1);
                CHECK_EQ(m.irq.lines, 1u << 17);
            }
            machine_free(&m);
        }
    }
    fclose(file);
cleanup:
    unlink(path);
    rmdir(directory);
}

static void test_ram_read_dispatch(void)
{
    machine m;
    if (machine_init(&m, 144, NULL, 0) != 0) { CHECK(0); return; }
    /* The low device backing window overlaps RAM on large configurations. */
    const uint32_t overlap = 0x08000001u;
    const uint32_t end = m.bus.ram_size;
    uint32_t value = 0;
    CHECK_EQ(bebus_write(&m.bus, overlap, 4, 0x1248abefu), BEBUS_OK);
    CHECK_EQ(m.cpu.bus.read(m.cpu.bus.user, overlap, 1, &value), 0);
    CHECK_EQ(value, 0x12u);
    CHECK_EQ(m.cpu.bus.read(m.cpu.bus.user, overlap, 2, &value), 0);
    CHECK_EQ(value, 0x1248u);
    CHECK_EQ(m.cpu.bus.read(m.cpu.bus.user, overlap, 4, &value), 0);
    CHECK_EQ(value, 0x1248abefu);
    CHECK_EQ(bebus_write(&m.bus, end - 4, 4, 0x12345678u), BEBUS_OK);
    CHECK_EQ(m.cpu.bus.read(m.cpu.bus.user, end - 4, 4, &value), 0);
    CHECK_EQ(value, 0x12345678u);
    const uint64_t misses = m.bus.unmapped_reads;
    CHECK_EQ(m.cpu.bus.read(m.cpu.bus.user, end - 3, 4, &value), 0);
    CHECK_EQ(value, BEBUS_FILL_RAM_TOP);
    CHECK_EQ(m.bus.unmapped_reads, misses + 1);
    machine_free(&m);
}

/* Compare a long idle window with and without batched execution. CPU0 and
 * CPU1 wake at different clocks, and CPU1 overwrites CPU0's branch in RAM. */
static void test_idle_batches(void)
{
    for (unsigned variant = 0; variant < 2; variant++) {
        machine fast, slow;
        if (machine_init(&fast, 16, NULL, 0) != 0) { CHECK(0); return; }
        if (machine_init(&slow, 16, NULL, 0) != 0) {
            machine_free(&fast);
            CHECK(0);
            return;
        }
        machine *machines[] = {&fast, &slow};
        for (unsigned i = 0; i < 2; i++) {
            machine *m = machines[i];
            if (variant) m->clock_hz = BEBUS_CLOCK_HZ_603E;
            m->cpu1_started = 1;
            m->cpu.pc = 0x2000;
            m->cpu1.pc = 0x3000;
            m->cpu.msr = m->cpu1.msr = PPC_MSR_EE;
            m->cpu.dec = 1900;
            m->cpu1.dec = 1700;
            bebus_write(&m->bus, 0x2000, 4, 0x48000000u);
            bebus_write(&m->bus, 0x2004, 4, 0x48000000u);
            bebus_write(&m->bus, 0x3000, 4, 0x48000000u);
            /* CPU1 is the first to run the DEC handler. */
            bebus_write(&m->bus, PPC_VEC_DECREMENTER, 4, LIS(3, 0x3860));
            bebus_write(&m->bus, PPC_VEC_DECREMENTER + 4, 4, ORI(3, 3, 42));
            bebus_write(&m->bus, PPC_VEC_DECREMENTER + 8, 4, STW(3, 0, 0x2000));
            bebus_write(&m->bus, PPC_VEC_DECREMENTER + 12, 4, 0x48000000u);
            machine_io_write(m, 0x43, 0x34, 0);
            machine_io_write(m, 0x40, 143, 0);
            machine_io_write(m, 0x40, 0, 0);
        }
        const uint32_t count = 31023;
        CHECK_EQ(machine_run(&fast, count), count);
        for (uint32_t i = 0; i < count; i++) machine_step(&slow);
        CHECK_EQ(fast.cpu.srr0, 0x2004);
        CHECK_EQ(fast.cpu1.srr0, 0x3000);
        for (unsigned cpu = 0; cpu < 2; cpu++) {
            const ppc_state *a = cpu ? &fast.cpu1 : &fast.cpu;
            const ppc_state *b = cpu ? &slow.cpu1 : &slow.cpu;
            CHECK_EQ(a->pc, b->pc);
            CHECK_EQ(a->insn_count, b->insn_count);
            CHECK_EQ(a->idle_insns, b->idle_insns);
            CHECK_EQ(a->spin_count, b->spin_count);
            CHECK_EQ(a->tb_ticks, b->tb_ticks);
            CHECK_EQ(a->tb_clock_remainder, b->tb_clock_remainder);
            CHECK_EQ(a->dec, b->dec);
            CHECK_EQ(fast.dec_irqs[cpu], slow.dec_irqs[cpu]);
        }
        CHECK_EQ(fast.cpu1_spin_steps, slow.cpu1_spin_steps);
        CHECK_EQ(fast.pit.ticks, slow.pit.ticks);
        CHECK_EQ(fast.pit.ch[0].counter, slow.pit.ch[0].counter);
        CHECK_EQ(fast.pit_phase, slow.pit_phase);
        CHECK_EQ(fast.pic.pic[0].irr, slow.pic.pic[0].irr);
        CHECK(fast.idle_batch_clocks > 0);
        machine_free(&fast);
        machine_free(&slow);
    }
}

static unsigned idle_trace_count;

static void test_external_interrupt_before_decrementer(void)
{
    char directory[] = "/tmp/bebox-interrupt-priority.XXXXXX";
    if (!mkdtemp(directory)) { CHECK(0); return; }
    char checkpoint[128];
    snprintf(checkpoint, sizeof checkpoint, "%s/checkpoint", directory);
    const unsigned slices[] = {0, 7, 1000};
    const uint32_t code[] = {
        0x60000000u, /* nop, during which DEC underflows */
        0x7c600124u, /* mtmsr r3, enabling both interrupt sources */
        0x48000000u,
    };
    const uint32_t external[] = {LI(4, 0x500), 0x48000000u};
    const uint32_t decrementer[] = {LI(4, 0x900), 0x48000000u};
    machine m;
    for (unsigned model = 0; model < 2; ++model) {
        if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); break; }
        machine_set_cpu_model(&m, model != 0);
        m.cpu1_started = 1;
        put_guest_words(&m, 0x2000, code, sizeof code / sizeof code[0]);
        put_guest_words(&m, PPC_VEC_EXTERNAL, external, sizeof external / sizeof external[0]);
        put_guest_words(&m, PPC_VEC_DECREMENTER, decrementer,
                        sizeof decrementer / sizeof decrementer[0]);
        ppc_state *cpus[] = {&m.cpu, &m.cpu1};
        for (unsigned index = 0; index < 2; ++index) {
            ppc_state *cpu = cpus[index];
            cpu->pc = 0x2000;
            cpu->msr = 0;
            cpu->mmu_603 = 1;
            cpu->gpr[3] = PPC_MSR_EE;
            cpu->dec = 0;
            cpu->tb_clock_remainder = model ? 15 : 7;
            irq_set_imask(&m.irq, index, 1u << 21);
        }
        irq_line_routed(&m.irq, 21, -1, 1);
        CHECK_EQ(machine_run(&m, 1), 1);
        CHECK(m.cpu.dec_pending && m.cpu1.dec_pending);
        const int saved = native_state_save(checkpoint, &m);
        CHECK_EQ(saved, 0);
        machine_free(&m);
        if (saved != 0) break;

        for (unsigned i = 0; i < sizeof slices / sizeof slices[0]; ++i) {
            FILE *file = fopen(checkpoint, "rb");
            if (!file) { CHECK(0); break; }
            native_state_info info;
            if (native_state_probe(file, &info) != 0 || machine_init(&m, info.ram_mb, NULL, 0) != 0) {
                CHECK(0);
                fclose(file);
                break;
            }
            machine_set_cpu_model(&m, model != 0);
            const int loaded = native_state_load(file, &m, &info);
            fclose(file);
            CHECK_EQ(loaded, 0);
            if (loaded == 0) {
                m.slice_clocks = slices[i];
                CHECK_EQ(machine_run(&m, 1000), 1000);
                for (unsigned index = 0; index < 2; ++index) {
                    CHECK_EQ(cpus[index]->gpr[4], 0x500);
                    CHECK_EQ(cpus[index]->srr0, 0x2008);
                    CHECK_EQ(cpus[index]->dec_pending, 1);
                }
                irq_line_routed(&m.irq, 21, -1, 0);
                CHECK_EQ(bebus_write(&m.bus, PPC_VEC_EXTERNAL + 4, 4, 0x4c000064u), BEBUS_OK); /* rfi */
                CHECK_EQ(machine_run(&m, 2), 2);
                for (unsigned index = 0; index < 2; ++index) {
                    CHECK_EQ(cpus[index]->gpr[4], 0x900);
                    CHECK_EQ(cpus[index]->srr0, 0x2008);
                    CHECK_EQ(cpus[index]->dec_pending, 0);
                }
            }
            machine_free(&m);
        }
    }
    unlink(checkpoint);
    rmdir(directory);
}

static void test_sliced_cpu_order(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    m.cpu1_started = 1;
    m.cpu.pc = 0x2000;
    m.cpu1.pc = 0x3000;
    m.cpu.msr = m.cpu1.msr = 0;
    put_guest_words(&m, 0x2000, (uint32_t[]){LI(3, 17), STW(3, 0, 0x4000), 0x48000000}, 3);
    put_guest_words(&m, 0x3000, (uint32_t[]){LWZ(4, 0, 0x4000), 0x48000000}, 2);

    /* Win32 completes CPU0's turn before CPU1 reads shared RAM. */
    CHECK_EQ(machine_step_sliced(&m, 1000), 1000);
    CHECK_EQ(m.cpu1.gpr[4], 17);
    CHECK_EQ(m.cpu.insn_count, 1000);
    CHECK_EQ(m.cpu1.insn_count, 1000);
    machine_free(&m);
}

static unsigned stop_audio_calls;
static uint64_t stop_audio_clock;

static void count_stop_audio(void *user, uint64_t clocks)
{
    (void)user;
    stop_audio_calls++;
    stop_audio_clock = clocks;
}

static void test_sliced_stop_clock(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    m.slice_clocks = 1000;
    m.cpu.pc = 0x2000;
    m.cpu.msr = 0;
    m.audio_tick = count_stop_audio;
    m.audio_tick_hz = m.clock_hz / 10;
    stop_audio_calls = 0;
    stop_audio_clock = 0;
    put_guest_words(&m, 0x2000, (uint32_t[]){LI(3, 17)}, 1);
    for (unsigned i = 1; i < 25; ++i)
        put_guest_words(&m, 0x2000 + 4 * i, (uint32_t[]){0x60000000}, 1);
    put_guest_words(&m, 0x2000 + 4 * 25, (uint32_t[]){0x04000000}, 1);
    CHECK_EQ(machine_run(&m, 2000), 25);
    CHECK_EQ(m.run_clocks, 25);
    CHECK_EQ(m.cpu.insn_count, 25);
    CHECK_EQ(m.pit_phase, 25 * MACH_PIT_HZ);
    CHECK_EQ(m.cpu.gpr[3], 17);
    CHECK_EQ(stop_audio_calls, 2);
    /* Deadlines round up because the CPU frequency is not divisible by ten. */
    CHECK_EQ(stop_audio_clock, 21);
    machine_free(&m);
}

static void count_idle_trace(void *user, const ppc_state *cpu, uint32_t instruction)
{
    machine *m = user;
    if (cpu == &m->cpu && instruction == 0x48000000u) idle_trace_count++;
}

static void test_scalar_idle_trace(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    m.cpu.pc = 0x2000;
    m.cpu.bus.instruction_trace = count_idle_trace;
    put_guest_words(&m, 0x2000, (uint32_t[]){0x48000000}, 1);
    idle_trace_count = 0;
    CHECK_EQ(machine_run(&m, 1000), 1000);
    CHECK_EQ(idle_trace_count, 1000);
    machine_free(&m);
}

static void test_sliced_idle_batch(void)
{
    machine m;
    for (unsigned traced = 0; traced < 2; traced++) {
        if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
        m.cpu.pc = 0x2000;
        m.cpu.msr = PPC_MSR_EE;
        m.cpu.dec = 10;
        m.cpu.tb_clock_remainder = 2;
        m.slice_clocks = 1000;
        idle_trace_count = 0;
        if (traced) m.cpu.bus.instruction_trace = count_idle_trace;
        put_guest_words(&m, 0x2000, (uint32_t[]){0x48000000u}, 1);
        put_guest_words(&m, PPC_VEC_DECREMENTER,
                        (uint32_t[]){LI(3, 42), 0x48000000u}, 2);

        /* DEC expires after clock 86. Deliver it before instruction 87. */
        CHECK_EQ(machine_run(&m, 86), 86);
        CHECK_EQ(m.cpu.pc, 0x2000);
        CHECK_EQ(m.cpu.insn_count, 86);
        CHECK_EQ(m.cpu.idle_insns, 86);
        CHECK_EQ(m.cpu.spin_count, 86);
        CHECK_EQ(m.cpu.dec_pending, 1);
        CHECK_EQ(m.dec_irqs[0], 1);
        CHECK_EQ(machine_run(&m, 1), 1);
        CHECK_EQ(m.cpu.pc, PPC_VEC_DECREMENTER + 4);
        CHECK_EQ(m.cpu.srr0, 0x2000);
        CHECK_EQ(m.cpu.gpr[3], 42);
        CHECK_EQ(m.cpu.tb_ticks, 11);
        CHECK_EQ(m.cpu.tb_clock_remainder, 1);
        CHECK_EQ(idle_trace_count, traced ? 86 : 0);
        CHECK((m.idle_batch_clocks > 0) == !traced);
        machine_free(&m);
    }
}

static void test_rtc_interrupt(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    const uint32_t loop[] = {0x48000000u};
    load(&m, loop, 1);
    m.cpu.msr = 0;
    machine_io_write(&m, 0x70, 0x0a, 0);
    uint8_t value = 0;
    machine_io_read(&m, 0x71, &value, 0);
    CHECK_EQ(value, 0xa6);
    machine_io_read(&m, 0x71, &value, 0);
    CHECK_EQ(value, 0x26);
    machine_io_write(&m, 0x70, 0x0b, 0);
    machine_io_write(&m, 0x71, 0x42, 0);
    CHECK_EQ(machine_run(&m, 65999), 65999);
    CHECK_EQ(m.irq.lines & (1u << 15), 0);
    CHECK_EQ(machine_run(&m, 1), 1);
    CHECK_EQ(m.irq.lines & (1u << 15), 1u << 15);
    CHECK_EQ(m.pic.pic[1].irr & 1, 1);
    machine_io_write(&m, 0x70, 0x0c, 0);
    machine_io_read(&m, 0x71, &value, 0);
    CHECK_EQ(value, 0xc0);
    CHECK_EQ(m.irq.lines & (1u << 15), 0);
    CHECK_EQ(m.pic.pic[1].irr & 1, 0);
    machine_io_read(&m, 0x71, &value, 0);
    CHECK_EQ(value, 0);
    machine_free(&m);
}

static void test_cd_replacement(void)
{
    char directory[] = "/tmp/bebox-mmc.XXXXXX";
    char first[sizeof directory + 6], second[sizeof directory + 6];
    if (!mkdtemp(directory)) { CHECK(0); return; }
    snprintf(first, sizeof first, "%s/a.iso", directory);
    snprintf(second, sizeof second, "%s/b.iso", directory);
    const char *paths[] = {first, second};
    for (unsigned i = 0; i < 2; ++i) {
        FILE *file = fopen(paths[i], "wb");
        CHECK(file != NULL);
        if (file) {
            uint8_t sector[2048] = {(uint8_t)(i + 1)};
            CHECK_EQ(fwrite(sector, 1, sizeof sector, file), sizeof sector);
            fclose(file);
        }
    }
    machine m;
    if (machine_init(&m, 16, NULL, 0) == 0) {
        CHECK_EQ(machine_attach_scsi(&m, 1, first), 0);
        CHECK_EQ(machine_change_scsi_cd(&m, 1, "/nonexistent.iso"), -1);
        uint8_t sector[2048];
        CHECK_EQ(bebox_disk_read(&m.scsi_media[1], 0, sector, sizeof sector), sizeof sector);
        CHECK_EQ(sector[0], 1);
        m.scsi.ctrl.sel_id = 1;
        m.scsi.ctrl.phase = 1;
        CHECK_EQ(machine_change_scsi_cd(&m, 1, second), -1);
        m.scsi.ctrl.sel_id = m.scsi.ctrl.phase = -1;
        CHECK_EQ(machine_change_scsi_cd(&m, 1, second), 0);
        CHECK(m.scsi.tgt[1].disk == &m.scsi_media[1]);
        CHECK_EQ(bebox_disk_read(&m.scsi_media[1], 0, sector, sizeof sector), sizeof sector);
        CHECK_EQ(sector[0], 2);
        machine_scsi_media mounted;
        machine_detach_scsi_media(&m, &mounted);
        machine_free(&m);
        if (machine_init(&m, 16, NULL, 0) != 0) {
            CHECK(0);
            machine_close_scsi_media(&mounted);
            goto cleanup;
        }
        machine_reattach_scsi_media(&m, &mounted);
        CHECK(m.scsi.tgt[1].disk == &m.scsi_media[1]);
        CHECK_EQ(bebox_disk_read(&m.scsi_media[1], 0, sector, sizeof sector), sizeof sector);
        CHECK_EQ(sector[0], 2);
        CHECK_EQ(machine_attach_scsi(&m, 3, first), 0);
        CHECK_EQ(machine_change_scsi_cd(&m, 3, NULL), 0);
        char checkpoint[sizeof directory + sizeof "/state"];
        snprintf(checkpoint, sizeof checkpoint, "%s/state", directory);
        CHECK_EQ(native_state_save(checkpoint, &m), 0);
        machine_free(&m);

        FILE *save = fopen(checkpoint, "rb");
        native_state_info info;
        CHECK(save != NULL);
        const int opened = save && native_state_probe(save, &info) == 0;
        CHECK(opened);
        if (opened && machine_init(&m, 16, NULL, 0) == 0) {
            CHECK_EQ(native_state_attach_scsi(&m, 1, first, &info), 0);
            CHECK_EQ(native_state_attach_scsi(&m, 3, first, &info), 0);
            CHECK_EQ(native_state_load(save, &m, &info), 0);
            CHECK_EQ(bebox_disk_read(&m.scsi_media[1], 0, sector, sizeof sector), sizeof sector);
            CHECK_EQ(sector[0], 2);
            CHECK_EQ(m.scsi.tgt[3].present, 1);
            CHECK_EQ(m.scsi.tgt[3].media_present, 0);
            CHECK(m.scsi_media[3].fh == NULL);
            CHECK_EQ(machine_change_scsi_cd(&m, 1, NULL), 0);
        } else {
            CHECK(0);
            if (save) fclose(save);
            unlink(checkpoint);
            goto cleanup;
        }
        fclose(save);
        unlink(checkpoint);
        CHECK_EQ(m.scsi.tgt[1].present, 1);
        CHECK_EQ(m.scsi.tgt[1].media_present, 0);
        CHECK(m.scsi_media[1].fh == NULL);
        machine_free(&m);
    } else {
        CHECK(0);
    }
cleanup:
    unlink(first);
    unlink(second);
    rmdir(directory);
}

static void test_cd_checkpoint(void)
{
    char directory[] = "/tmp/bebox-cd-checkpoint.XXXXXX";
    if (!mkdtemp(directory)) { CHECK(0); return; }
    char image[sizeof directory + sizeof "/boot.iso"];
    char checkpoint[sizeof directory + sizeof "/state"];
    snprintf(image, sizeof image, "%s/boot.iso", directory);
    snprintf(checkpoint, sizeof checkpoint, "%s/state", directory);

    FILE *media = fopen(image, "wb");
    CHECK(media != NULL);
    if (!media) goto cleanup;
    const uint8_t sector[2048] = {0x11};
    CHECK_EQ(fwrite(sector, 1, sizeof sector, media), sizeof sector);
    CHECK_EQ(fclose(media), 0);

    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); goto cleanup; }
    CHECK_EQ(machine_attach_scsi(&m, 3, image), 0);
    m.scsi_media[3].block_size = 512;
    m.scsi_media[3].blocks = 4;
    const int saved = native_state_save(checkpoint, &m);
    CHECK_EQ(saved, 0);
    machine_free(&m);
    if (saved != 0) goto cleanup;

    FILE *file = fopen(checkpoint, "rb");
    CHECK(file != NULL);
    if (!file) goto cleanup;
    native_state_info info;
    const int probed = native_state_probe(file, &info);
    CHECK_EQ(probed, 0);
    if (probed == 0 && machine_init(&m, info.ram_mb, NULL, 0) == 0) {
        CHECK_EQ(machine_attach_scsi(&m, 3, image), 0);
        CHECK_EQ(m.scsi_media[3].block_size, 2048);
        CHECK_EQ(native_state_load(file, &m, &info), 0);
        CHECK_EQ(m.scsi_media[3].block_size, 512);
        CHECK_EQ(m.scsi_media[3].blocks, 4);
        uint8_t data[512];
        CHECK_EQ(bebox_disk_read(&m.scsi_media[3], 3, data, sizeof data), sizeof data);
        machine_free(&m);
    } else {
        CHECK(0);
    }
    fclose(file);

cleanup:
    unlink(checkpoint);
    unlink(image);
    rmdir(directory);
}

static void test_hle_reset_vector(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    machine_install_hle_firmware(&m);
    machine_set_entry(&m, BEBUS_ROM_BASE + 0x100u);
    CHECK_EQ(machine_run(&m, 100), 1);
    CHECK_EQ(m.restart_requested, 1);
    machine_free(&m);

    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    machine_install_hle_firmware(&m);
    CHECK_EQ(bebus_write(&m.bus, 0x100u, 4, 0x04000001u), BEBUS_OK);
    machine_set_entry(&m, 0x100u);
    CHECK_EQ(machine_run(&m, 100), 0);
    CHECK_EQ(m.restart_requested, 0);
    machine_free(&m);

    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    machine_install_hle_firmware(&m);
    CHECK_EQ(bebus_write(&m.bus, 0x100u, 4, 0x48000000u), BEBUS_OK);
    machine_set_entry(&m, 0x100u);
    m.cpu1_started = 1;
    m.cpu1.pc = 0x400000u;
    m.cpu1.ctr = 460000;
    m.cpu1.gpr[7] = 0x1234u;
    const uint32_t reset = MACH_MB_BASE + MACH_MB_CPU1_RESET;
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, reset, 4, 0xa0000000u), 0);
    CHECK_EQ(m.cpu1.pc, 0x400000u);
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, reset, 4, 0x20000000u), 0);
    CHECK_EQ(m.cpu1_started, 0);
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, reset, 4, 0xa0000000u), 0);
    CHECK_EQ(m.cpu1.pc, BEBUS_ROM_BASE + 0x100u);
    CHECK_EQ(m.cpu1.msr, PPC_MSR_IP);
    CHECK_EQ(m.cpu1.ctr, 0);
    CHECK_EQ(m.cpu1.gpr[7], 0);
    CHECK_EQ(machine_run(&m, 100), 100);
    CHECK_EQ(m.restart_requested, 0);
    CHECK_EQ(m.cpu1_started, 1);
    CHECK_EQ(m.cpu1.pc, BEBUS_ROM_BASE + 0x100u);
    machine_free(&m);
}

static void test_kbc_cpu_reset(void)
{
    for (unsigned use_latch = 0; use_latch < 2; ++use_latch) {
        machine m;
        if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
        const uint32_t stop[] = {0x48000000u};
        load(&m, stop, 1);
        CHECK_EQ(bebus_write(&m.bus, 0x2000u, 4, 0x1234u), BEBUS_OK);
        m.cpu.gpr[3] = 0xbeefu;
        m.cpu1.gpr[3] = 0xdeadu;
        if (use_latch) {
            CHECK_EQ(machine_io_write(&m, KBC_PORT_CMD, 0xd1, 0), 1);
            CHECK_EQ(machine_io_write(&m, KBC_PORT_DATA, 0, 0), 1);
        } else {
            CHECK_EQ(machine_io_write(&m, KBC_PORT_CMD, 0xfe, 0), 1);
        }
        CHECK_EQ(machine_run(&m, 1), 1);
        CHECK_EQ(m.cpu.pc, 0xfff00100u);
        CHECK_EQ(m.cpu.msr, PPC_MSR_IP);
        CHECK_EQ(m.cpu.gpr[3], 0);
        CHECK_EQ(m.cpu1.gpr[3], 0xdeadu);
        uint32_t saved = 0;
        CHECK_EQ(bebus_read(&m.bus, 0x2000u, 4, &saved), BEBUS_OK);
        CHECK_EQ(saved, 0x1234u);
        machine_free(&m);
    }
}

static void test_hold_f1_clock(void)
{
    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    const uint32_t stop[] = {0x48000000u};
    load(&m, stop, 1);
    m.hold_f1_clocks = m.clock_hz / 50u;
    machine_run(&m, m.clock_hz / 200u);
    CHECK_EQ(kbc_pending(&m.kbc), 0);
    machine_run(&m, m.clock_hz / 50u);
    CHECK_EQ(m.hold_f1_clocks, 0);
    CHECK_EQ(kbc_pending(&m.kbc), 3);
    const uint8_t expected[] = {0x05, 0xf0, 0x05};
    for (unsigned i = 0; i < sizeof expected; ++i) {
        uint8_t value = 0;
        CHECK_EQ(machine_io_read(&m, KBC_PORT_DATA, &value, 0), 1);
        CHECK_EQ(value, expected[i]);
    }
    machine_free(&m);
}

static void test_multitrack_checkpoint(void)
{
    char directory[] = "/tmp/blink603-cd-save.XXXXXX";
    if (!mkdtemp(directory)) { CHECK(0); return; }
    char cue[128], data[128], next[128], audio[128], save[128];
    snprintf(cue, sizeof cue, "%s/mixed.cue", directory);
    snprintf(data, sizeof data, "%s/data.bin", directory);
    snprintf(next, sizeof next, "%s/next.bin", directory);
    snprintf(audio, sizeof audio, "%s/audio.bin", directory);
    snprintf(save, sizeof save, "%s/checkpoint", directory);
    const char *paths[] = {data, next, audio};
    const unsigned sizes[] = {2048, 2048, 2352};
    for (unsigned i = 0; i < 3; ++i) {
        FILE *file = fopen(paths[i], "wb");
        if (!file) { CHECK(0); goto cleanup; }
        CHECK_EQ(ftruncate(fileno(file), sizes[i]), 0);
        if (i == 1) CHECK_EQ(fputc(0x2d, file), 0x2d);
        CHECK_EQ(fclose(file), 0);
    }
    FILE *file = fopen(cue, "wb");
    if (!file) { CHECK(0); goto cleanup; }
    fputs("FILE data.bin BINARY\nTRACK 01 MODE1/2048\nINDEX 01 00:00:00\n"
          "FILE next.bin BINARY\nTRACK 02 MODE1/2048\nINDEX 01 00:00:00\n"
          "FILE audio.bin BINARY\nTRACK 03 AUDIO\nINDEX 01 00:00:00\n", file);
    CHECK_EQ(fclose(file), 0);

    machine m;
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); goto cleanup; }
    CHECK_EQ(machine_attach_empty_cd(&m, 1, 2048), 0);
    CHECK_EQ(machine_change_scsi_cd(&m, 1, cue), 0);
    bebox_disk *disk = &m.scsi_media[1];
    CHECK_EQ(bebox_disk_cd_track_count(disk), 3);
    uint8_t boundary[2] = {0xff, 0xff};
    CHECK_EQ(bebox_disk_read_at(disk, 2047, boundary, sizeof boundary), sizeof boundary);
    CHECK_EQ(boundary[0], 0);
    CHECK_EQ(boundary[1], 0x2d);
    CHECK_EQ(native_state_save(save, &m), 0);
    machine_free(&m);
    for (int changed = 0; changed <= 1; ++changed) {
        if (changed) {
            /* A same-size modification to the non-data BIN. */
            file = fopen(audio, "r+b");
            if (!file) { CHECK(0); goto cleanup; }
            struct stat info;
            if (fstat(fileno(file), &info) != 0) { CHECK(0); fclose(file); goto cleanup; }
            const struct timespec times[] = {{info.st_mtime + 10, 0}, {info.st_mtime + 10, 0}};
            CHECK_EQ(futimens(fileno(file), times), 0);
            CHECK_EQ(fclose(file), 0);
        }
        file = fopen(save, "rb");
        if (!file) { CHECK(0); goto cleanup; }
        native_state_info info;
        if (native_state_probe(file, &info) != 0 || machine_init(&m, 16, NULL, 0) != 0) {
            CHECK(0);
            fclose(file);
            goto cleanup;
        }
        CHECK_EQ(native_state_attach_scsi(&m, 1, cue, &info), 0);
        CHECK_EQ(native_state_load(file, &m, &info), changed ? -1 : 0);
        if (!changed) {
            CHECK_EQ(bebox_disk_cd_track_count(disk), 3);
            CHECK_EQ(bebox_disk_logical_size(disk), 4096);
        }
        fclose(file);
        machine_free(&m);
    }
cleanup:
    unlink(save);
    unlink(cue);
    unlink(audio);
    unlink(next);
    unlink(data);
    rmdir(directory);
}

int main(void)
{
    test_dr6_rom_pci_handoff();
    test_ram_roundtrip();
    test_ram_read_dispatch();
    test_idle_batches();
    test_sliced_idle_batch();
    test_sliced_cpu_order();
    test_sliced_stop_clock();
    test_scalar_idle_trace();
    test_pic_via_ports();
    test_pit_via_ports();
    test_pit_clock_rates();
    test_pit_speaker_gate();
    test_unmapped_ports();
    test_port_read();
    test_irq_path();
    test_external_interrupt_before_decrementer();
    test_isa_interrupt_acknowledge();
    test_wide_isa_interrupt_acknowledge();
    test_reset();
    test_cpu_model_pvr();
    test_ram_rounding();
    test_ide_capacity();
    test_ide_end_to_end();
    test_ide_fast_slice();
    test_smp_reservation();
    test_cpu_timebase_divider();
    test_floppy_reset_interrupt();
    test_front_panel_cpu_activity();
    test_front_panel_checkpoint();
    test_voodoo_fifo_checkpoint();
    test_voodoo_bus_wait();
    test_voodoo_triple_checkpoint();
    test_kbc_timed_checkpoint();
    test_floppy_seek_checkpoint();
    test_floppy_media_checkpoint();
    test_rtc_interrupt();
    test_cd_replacement();
    test_cd_checkpoint();
    test_multitrack_checkpoint();
    test_hle_reset_vector();
    test_kbc_cpu_reset();
    test_hold_f1_clock();
    test_codec_playback_dma();
    test_codec_playback_restart();
    test_codec_playback_extended_dma();
    test_codec_capture_dma();
    test_capture_dma_invalidates_reservations();
    test_codec_duplex_dma();
    test_uart_interrupt_routes();
    test_mpc105_processor_id();
    test_firmware_pci_bars();
    test_s3_pci_bars();
    test_rom_empty_ide_status();
    test_ne2000_interrupt_route();
    test_codec_timer();
    test_codec_checkpoint();

    if (failures) {
        fprintf(stderr, "test_machine: %d failure(s) out of %d checks\n",
                failures, checks);
        return 1;
    }
    printf("test_machine: all %d checks passed\n", checks);
    return 0;
}
