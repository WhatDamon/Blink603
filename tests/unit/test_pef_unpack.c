/* Synthetic PEF pattern-initialized data streams. */

#include "core/pef_unpack.h"

#include <stdio.h>
#include <string.h>

static int failures;
static int checks;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define CHECK_EQ(got, want)                                                  \
    do {                                                                     \
        const long g_ = (long)(got), w_ = (long)(want);                      \
        checks++;                                                            \
        if (g_ != w_) {                                                      \
            fprintf(stderr, "FAIL %s:%d: got %ld want %ld\n", __FILE__,      \
                    __LINE__, g_, w_);                                       \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static void test_decompress(void)
{
    static const uint8_t packed[] = {
        0x22, 'P', 'I',           /* Two literal bytes. */
        0x42, 0x02, 'a', 'b',     /* Two repeats after the initial copy. */
        0x00, 0x81, 0x02,        /* Extended length: 130 zero bytes. */
        0x21, '!',               /* Resume decoding after the extended length. */
    };
    static const uint8_t expected[139] = {
        'P', 'I', 'a', 'b', 'a', 'b', 'a', 'b',
        [138] = '!',
    };
    uint8_t dst[sizeof expected + 1];
    size_t produced = 0;

    memset(dst, 0xa5, sizeof dst);
    CHECK_EQ(bebox_pef_unpack(packed, sizeof packed, dst, sizeof expected,
                              sizeof expected, &produced), PEF_UNPACK_OK);
    CHECK_EQ(produced, sizeof expected);
    CHECK(memcmp(dst, expected, sizeof expected) == 0);
    CHECK_EQ(dst[sizeof expected], 0xa5);
}

static void test_interleave(void)
{
    static const uint8_t repeat[] = {0x62, 1, 2, 'a', 'b', 'x', 'y'};
    static const uint8_t repeat_want[] = {'a', 'b', 'x', 'a', 'b', 'y', 'a', 'b'};
    static const uint8_t zero[] = {0x82, 1, 2, 'x', 'y'};
    static const uint8_t zero_want[] = {0, 0, 'x', 0, 0, 'y', 0, 0};
    uint8_t dst[8];
    size_t produced = 0;

    memset(dst, 0xff, sizeof dst);
    CHECK_EQ(bebox_pef_unpack(repeat, sizeof repeat, dst, sizeof dst,
                              sizeof repeat_want, &produced), PEF_UNPACK_OK);
    CHECK_EQ(produced, sizeof repeat_want);
    CHECK(memcmp(dst, repeat_want, sizeof dst) == 0);

    memset(dst, 0xff, sizeof dst);
    CHECK_EQ(bebox_pef_unpack(zero, sizeof zero, dst, sizeof dst,
                              sizeof zero_want, &produced), PEF_UNPACK_OK);
    CHECK_EQ(produced, sizeof zero_want);
    CHECK(memcmp(dst, zero_want, sizeof dst) == 0);
    CHECK_EQ(bebox_pef_unpack(zero, sizeof zero, dst, sizeof dst - 1,
                              sizeof zero_want, NULL), PEF_UNPACK_ERR_OVERRUN);
    CHECK_EQ(bebox_pef_unpack(zero, sizeof zero - 1, dst, sizeof dst,
                              sizeof zero_want, NULL), PEF_UNPACK_ERR_TRUNCATED);

    static const uint8_t common_only[] = {0x62, 1, 0, 'a', 'b'};
    CHECK_EQ(bebox_pef_unpack(common_only, sizeof common_only, dst, sizeof dst,
                              2, &produced), PEF_UNPACK_OK);
    CHECK_EQ(produced, 2);
    CHECK(dst[0] == 'a' && dst[1] == 'b');
}

static void test_errors(void)
{
    uint8_t out[64];
    size_t produced = 0;

    /*
     * Opcode 1 with length four requires four literal bytes. The truncated input
     * supplies only one.
     */
    const uint8_t trunc[2] = { 0x24, 0x41 };
    CHECK(bebox_pef_unpack(trunc, 2, out, sizeof out, 4, &produced) ==
          PEF_UNPACK_ERR_TRUNCATED);
    CHECK_EQ(produced, 0);

    const uint8_t bad[4] = { 0xa0, 0x00, 0x00, 0x00 };
    CHECK(bebox_pef_unpack(bad, 4, out, sizeof out, 1, &produced) ==
          PEF_UNPACK_ERR_BAD_OP);

    const uint8_t zeros[1] = { 0x04 };
    produced = 0;
    CHECK(bebox_pef_unpack(zeros, 1, out, sizeof out, 4, &produced) ==
          PEF_UNPACK_OK);
    CHECK_EQ(produced, 4);
    CHECK(out[0] == 0 && out[3] == 0);

    const uint8_t missing_count[] = {0};
    CHECK_EQ(bebox_pef_unpack(missing_count, sizeof missing_count, out,
                              sizeof out, 1, NULL), PEF_UNPACK_ERR_TRUNCATED);

    const uint8_t trailing[] = {0x04, 0xa1};
    CHECK_EQ(bebox_pef_unpack(trailing, sizeof trailing, out, sizeof out,
                              4, NULL), PEF_UNPACK_ERR_BAD_OP);

    CHECK_EQ(bebox_pef_unpack(zeros, sizeof zeros, out, 2, 4, &produced),
             PEF_UNPACK_ERR_OVERRUN);
    CHECK_EQ(bebox_pef_unpack(zeros, sizeof zeros, out, sizeof out, 5, &produced),
             PEF_UNPACK_ERR_SIZE);
    CHECK_EQ(produced, 4);
}

int main(void)
{
    test_decompress();
    test_interleave();
    test_errors();

    if (failures) {
        fprintf(stderr, "test_pef_unpack: %d failure(s) out of %d checks\n",
                failures, checks);
        return 1;
    }
    printf("test_pef_unpack: all %d checks passed\n", checks);
    return 0;
}
