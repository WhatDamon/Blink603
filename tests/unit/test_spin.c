/* A self-branch idles until an interrupt becomes pending. */
#include "cpu/ppc.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>

static int failures = 0;
static int checks = 0;

#define CHECK_EQ(got, want) do { \
    checks++; \
    long long _g = (long long)(got), _w = (long long)(want); \
    if (_g != _w) { failures++; \
        printf("FAIL %s:%d  got %lld want %lld\n", __FILE__, __LINE__, _g, _w); } \
} while (0)

static uint8_t mem[65536];
static int flat_read(void *u, uint32_t ea, unsigned size, uint32_t *out)
{
    (void)u;
    if (ea + size > sizeof mem) return -1;
    uint32_t v = 0;
    for (unsigned i = 0; i < size; i++) v = (v << 8) | mem[ea + i];
    *out = v;
    return 0;
}
static int flat_write(void *u, uint32_t ea, unsigned size, uint32_t val)
{
    (void)u;
    if (ea + size > sizeof mem) return -1;
    for (unsigned i = 0; i < size; i++)
        mem[ea + size - 1 - i] = (uint8_t)(val >> (8 * i));
    return 0;
}

/*
 * Reset clears the bus callbacks along with the rest of CPU state. Reattach the bus
 * afterward.
 */
static void setup(ppc_state *s, ppc_bus *b)
{
    memset(&mem, 0, sizeof mem);
    ppc_reset(s);
    memset(b, 0, sizeof *b);
    b->read = flat_read;
    b->write = flat_write;
    s->bus = *b;
    s->msr = PPC_MSR_EE;
    s->pc = 0;
}

/*
 * The relative branch 'b .' (0x48000000) keeps the PC unchanged and triggers
 * same-address spin detection.
 */
#define SELF_LOOP 0x48000000u

int main(void)
{
    ppc_state s; ppc_bus b;

    setup(&s, &b);
    flat_write(NULL, 0, 4, SELF_LOOP);
    CHECK_EQ(s.spin_pc, 0);
    CHECK_EQ(s.spin_count, 0);

    ppc_step(&s);
    CHECK_EQ(s.spin_pc, 0);
    CHECK_EQ(s.spin_count, 1);

    ppc_step(&s);
    CHECK_EQ(s.spin_count, 2);

    ppc_step(&s);
    CHECK_EQ(s.spin_count, 3);

    flat_write(NULL, 0, 4, 0x38000001u);
    ppc_step(&s);
    CHECK_EQ(s.spin_pc, 0);
    CHECK_EQ(s.spin_count, 0);

    setup(&s, &b);
    flat_write(NULL, 4, 4, SELF_LOOP);
    s.pc = 4;
    ppc_step(&s);
    CHECK_EQ(s.spin_pc, 4);
    CHECK_EQ(s.spin_count, 1);
    ppc_step(&s);
    CHECK_EQ(s.spin_count, 2);

    s.spin_pc = 0x1234;
    s.spin_count = 99;
    ppc_reset(&s);
    CHECK_EQ(s.spin_pc, 0);
    CHECK_EQ(s.spin_count, 0);

    printf("test_spin: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
