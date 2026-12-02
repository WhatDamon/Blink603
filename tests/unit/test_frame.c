/* The headless machine loop presents at 60 Hz of guest time. */

#include "core/machine.h"
#include "../support/pef_fixture.h"

#include <stdio.h>

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define CHECK_EQ(got, want)                                                  \
    do {                                                                     \
        long long g_ = (long long)(got);                                     \
        long long w_ = (long long)(want);                                    \
        if (g_ != w_) {                                                      \
            fprintf(stderr, "FAIL %s:%d: got %lld want %lld\n",             \
                    __FILE__, __LINE__, g_, w_);                             \
            failures++;                                                      \
        }                                                                    \
    } while (0)

enum { EXPECTED_FRAMES = 30 };
static uint64_t frame_clocks[EXPECTED_FRAMES];
static unsigned frame_count;

static void record_frame(void *user)
{
    const machine *m = user;
    if (frame_count < EXPECTED_FRAMES) frame_clocks[frame_count] = m->run_clocks;
    frame_count++;
}

/* Both CPUs enter the synthetic program through the normal HLE loader. */
static int load_machine(machine *m)
{
    const int init = machine_init(m, 32, NULL, 0);
    CHECK_EQ(init, 0);
    if (init != 0) return 0;

    uint8_t kernel[PEF_FIXTURE_SIZE];
    pef_fixture_build(kernel, PEF_FIXTURE_CODE_SIZE);
    const int loaded = machine_load_kernel(m, kernel, sizeof kernel, NULL, 0) == 0 &&
                       machine_load_kernel_resident(m, kernel, sizeof kernel) == 0 &&
                       machine_build_boot_params(m, MACH_BOOT_SCSI, 0) == 0;
    CHECK(loaded);
    if (!loaded) machine_free(m);
    return loaded;
}

static void check_progress(const machine *m, uint64_t budget)
{
    CHECK_EQ(m->run_clocks, budget);
    CHECK_EQ(m->cpu.insn_count, budget);
    CHECK_EQ(m->cpu1.insn_count, budget);
    CHECK_EQ(m->cpu.pc, MACH_PEF_CODE_ADDR + PEF_FIXTURE_LOOP_OFFSET);
    CHECK_EQ(m->cpu1.pc, MACH_PEF_CODE_ADDR + PEF_FIXTURE_LOOP_OFFSET);
    CHECK_EQ(m->cpu.gpr[5], 1);
    CHECK_EQ(m->cpu1.gpr[5], 1);
}

static void test_frame_rate(void)
{
    machine m;
    if (!load_machine(&m)) return;

    frame_count = 0;
    m.present_frame = record_frame;
    m.poll_input = NULL;

    const uint64_t period = m.clock_hz / 60u;
    const uint64_t budget = EXPECTED_FRAMES * period;
    CHECK_EQ(machine_run(&m, budget), budget);
    check_progress(&m, budget);
    CHECK_EQ(frame_count, EXPECTED_FRAMES);
    /* Single-instruction mode services the initial frame after clock 1. */
    for (unsigned i = 0; i < frame_count && i < EXPECTED_FRAMES; ++i)
        CHECK_EQ(frame_clocks[i], 1 + i * period);

    machine_free(&m);
}

/* Model a frontend that returns immediately before programming a video mode. */
static void early_return_frame(void *user)
{
    (void)user;
}

static void test_hook_progress(void (*hook)(void *))
{
    machine m;
    if (!load_machine(&m)) return;

    m.present_frame = hook;
    m.poll_input = NULL;
    const uint64_t budget = m.clock_hz / 20u;
    CHECK_EQ(machine_run(&m, budget), budget);
    check_progress(&m, budget);

    machine_free(&m);
}

static void test_hle_secondary_entry(void)
{
    machine m;
    if (!load_machine(&m)) return;

    const uint32_t entry = MACH_PEF_CODE_ADDR + PEF_FIXTURE_ENTRY_OFFSET;
    const uint32_t toc = MACH_PEF_DATA_ADDR + PEF_FIXTURE_TOC_OFFSET;
    const uint32_t trampoline = 0x400000;
    CHECK_EQ(m.hle_entry, entry);
    CHECK_EQ(m.cpu.pc, entry);
    CHECK_EQ(m.cpu.gpr[1], 0x01fffd90);
    CHECK_EQ(m.cpu.gpr[2], toc);
    CHECK_EQ(m.cpu.gpr[4], UINT32_MAX);
    CHECK_EQ(m.cpu1_started, 1);
    CHECK_EQ(m.cpu1.pc, trampoline);
    CHECK_EQ(m.cpu1.ctr, 460000);
    CHECK_EQ(m.cpu1.gpr[1], 0x01ffdfa0);
    CHECK_EQ(m.cpu1.gpr[2], toc);
    CHECK_EQ(m.cpu1.gpr[4], 0x80000000u);
    CHECK_EQ(m.cpu1.msr, 0x2000);

    m.cur_cpu = 1;
    CHECK_EQ(ppc_run(&m.cpu1, 459999), 459999);
    CHECK_EQ(m.cpu1.pc, trampoline);
    CHECK_EQ(m.cpu1.ctr, 1);
    CHECK_EQ(ppc_run(&m.cpu1, 1), 1);
    CHECK_EQ(m.cpu1.pc, trampoline + 4);
    CHECK_EQ(m.cpu1.ctr, 0);
    CHECK_EQ(ppc_run(&m.cpu1, 1), 1);
    CHECK_EQ(m.cpu1.pc, entry);

    CHECK_EQ(ppc_run(&m.cpu1, 8), 8);
    CHECK_EQ(m.cpu1.pc, MACH_PEF_CODE_ADDR + PEF_FIXTURE_LOOP_OFFSET);
    CHECK_EQ(m.cpu1.gpr[3], 1);
    CHECK_EQ(m.cpu1.gpr[5], 1);
    machine_free(&m);
}

int main(void)
{
    test_hle_secondary_entry();
    test_frame_rate();
    test_hook_progress(NULL);
    test_hook_progress(early_return_frame);

    if (failures) {
        fprintf(stderr, "test_frame: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_frame: all checks passed\n");
    return 0;
}
