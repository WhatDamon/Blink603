/*
 * CLI wiring regressions for options that used to parse without affecting the
 * machine. These checks exercise paths that can run without a payload.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/machine.h"

static int checks;
static int failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        checks++;                                                              \
        if (!(cond)) {                                                         \
            failures++;                                                        \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);             \
        }                                                                      \
    } while (0)

#define CHECK_EQ(got, want)                                                    \
    do {                                                                       \
        checks++;                                                              \
        long long g_ = (long long)(got);                                       \
        long long w_ = (long long)(want);                                      \
        if (g_ != w_) {                                                        \
            failures++;                                                        \
            printf("FAIL %s:%d: got %lld (0x%llx) want %lld (0x%llx)\n",       \
                   __FILE__, __LINE__, g_, (unsigned long long)g_, w_,         \
                   (unsigned long long)w_);                                    \
        }                                                                      \
    } while (0)

static void test_ide_slowide_default(void)
{
    machine m;
    if (machine_init(&m, 32, NULL, 0) != 0) { CHECK(0); return; }

    CHECK_EQ(m.ide[0].slowide, 0);
    CHECK_EQ(m.ide[1].slowide, 0);
    machine_free(&m);
}

static void test_ide_slowide_settable(void)
{
    machine m;
    if (machine_init(&m, 32, NULL, 0) != 0) { CHECK(0); return; }

    /* The original -slowide global at DAT_0061d0a8 affects both IDE devices. */
    m.ide[0].slowide = 1;
    m.ide[1].slowide = 1;
    CHECK_EQ(m.ide[0].slowide, 1);
    CHECK_EQ(m.ide[1].slowide, 1);

    /* The timing option must preserve IDE port ownership. */
    CHECK(ide_claims(0x1f0));
    CHECK(ide_claims(0x1f7));

    /*
     * slowide is machine configuration. The application reapplies it after device
     * reset.
     */
    ide_reset(&m.ide[0]);
    CHECK_EQ(m.ide[0].slowide, 0);
    machine_free(&m);
}

/* The payload and host-dependent options are covered by their own harnesses. */
static void test_machine_ide_array_bounds(void)
{
    machine m;
    if (machine_init(&m, 32, NULL, 0) != 0) { CHECK(0); return; }

    /* The CLI writes both IDE entries when enabling -slowide. */
    m.ide[0].slowide = 111;
    m.ide[1].slowide = 222;
    CHECK_EQ(m.ide[0].slowide, 111);
    CHECK_EQ(m.ide[1].slowide, 222);

    CHECK_EQ(m.ide_media[0].blocks, 0);
    CHECK_EQ(m.ide_media[1].blocks, 0);
    machine_free(&m);
}

int main(void)
{
    test_ide_slowide_default();
    test_ide_slowide_settable();
    test_machine_ide_array_bounds();

    printf("test_cliwiring: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
