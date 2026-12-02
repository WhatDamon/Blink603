/*
 * Audio pipeline coverage: codec clock (original 0x4276f0), PCM decoding and ring
 * writes (0x427350), and linear resampling (0x4278b0). The original SDL callback
 * wraps the pipeline at 0x410580.
 */
#include "core/cs4231.h"
#include "core/dma.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define CHECK_EQ(got, want)                                                   \
    do {                                                                     \
        long long g_ = (long long)(got);                                     \
        long long w_ = (long long)(want);                                    \
        if (g_ != w_) {                                                      \
            fprintf(stderr, "FAIL %s:%d: got %lld want %lld\n",              \
                    __FILE__, __LINE__, g_, w_);                             \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static void test_decode_formats(void)
{
    static cs4231_dev c;
    cs4231_reset(&c);
    uint32_t used = 0;

    c.regs[8] = 0u << 5;
    CHECK_EQ(cs4231_decode_sample(&c, (const uint8_t[]){ 0x80 }, 1, &used), 0);
    CHECK_EQ(used, 1u);
    CHECK_EQ(cs4231_decode_sample(&c, (const uint8_t[]){ 0xff }, 1, &used), 0x7f00);
    CHECK_EQ(cs4231_decode_sample(&c, (const uint8_t[]){ 0x00 }, 1, &used), -0x8000);

    c.regs[8] = 2u << 5;
    CHECK_EQ(cs4231_decode_sample(&c, (const uint8_t[]){ 0x00, 0x20 }, 2, &used), 0x2000);
    CHECK_EQ(used, 2u);
    CHECK_EQ(cs4231_decode_sample(&c, (const uint8_t[]){ 0x00, 0xe0 }, 2, &used), -0x2000);

    c.regs[8] = 6u << 5;
    CHECK_EQ(cs4231_decode_sample(&c, (const uint8_t[]){ 0x20, 0x00 }, 2, &used), 0x2000);

    c.regs[8] = 2u << 5;
    CHECK_EQ(cs4231_decode_sample(&c, (const uint8_t[]){ 0x00 }, 1, &used), 0);
    CHECK_EQ(used, 0u);
}

/* Silence codes are 0xff for mu-law and 0xd5 for A-law (near zero). */
static void test_decode_companded(void)
{
    static cs4231_dev c;
    cs4231_reset(&c);
    uint32_t used = 0;

    c.regs[8] = 1u << 5;                       /* mu-law */
    CHECK_EQ(cs4231_decode_sample(&c, (const uint8_t[]){ 0xff }, 1, &used), 0);
    CHECK_EQ(used, 1u);
    /*
     * Mu-law extrema have opposite polarity: 0x00 decodes to -32124 and 0x80 to
     * 32124.
     */
    const int16_t mu_neg = cs4231_decode_sample(&c, (const uint8_t[]){ 0x00 }, 1, &used);
    const int16_t mu_pos = cs4231_decode_sample(&c, (const uint8_t[]){ 0x80 }, 1, &used);
    CHECK(mu_neg <= -30000);
    CHECK(mu_pos >= 30000);

    c.regs[8] = 3u << 5;                       /* A-law */
    const int16_t a_zero = cs4231_decode_sample(&c, (const uint8_t[]){ 0xd5 }, 1, &used);
    CHECK(a_zero >= -16 && a_zero <= 16);
}

static void test_ring(void)
{
    static cs4231_dev c;
    cs4231_reset(&c);

    CHECK_EQ(cs4231_ring_avail(&c), 0u);

    cs4231_put_frame(&c, 100, -100);
    cs4231_put_frame(&c, 200, -200);
    CHECK_EQ(cs4231_ring_avail(&c), 2u);

    /* The original drops incoming frames when the ring fills. */
    for (int i = 0; i < 32768; i++) cs4231_put_frame(&c, 1, 1);
    CHECK_EQ(cs4231_ring_avail(&c), 32768u);
}

/* An empty ring produces silence and records one underrun. */
static void test_fill_underrun(void)
{
    static cs4231_dev c;
    cs4231_reset(&c);
    c.rate = 8000;

    static int16_t out[64 * 2];
    for (int i = 0; i < 64 * 2; i++) out[i] = 0x7fff;
    const uint32_t got = cs4231_fill_s16_stereo(&c, out, 64, 44100);

    CHECK_EQ(got, 0u);
    for (int i = 0; i < 64 * 2; i++) CHECK_EQ(out[i], 0);
    CHECK_EQ(c.ring_underruns, 1u);
    CHECK_EQ(c.ring_started, 0);
}

/* Playback waits until the ring has at least rate/16 frames. */
static void test_fill_partial(void)
{
    static cs4231_dev c;
    cs4231_reset(&c);
    c.ring_started = 1;
    cs4231_put_frame(&c, 100, -100);
    cs4231_put_frame(&c, 200, -200);
    int16_t out[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    CHECK_EQ(cs4231_fill_s16_stereo(&c, out, 4, 8000), 1);
    CHECK_EQ(out[0], 100);
    CHECK_EQ(out[1], -100);
    for (unsigned i = 2; i < 8; i++) CHECK_EQ(out[i], 0);
    CHECK_EQ(cs4231_ring_avail(&c), 1);
}

static void test_fill_delayed_start(void)
{
    static cs4231_dev c;
    cs4231_reset(&c);
    c.rate = 8000;                            /* rate/16 = 500 */

    for (int i = 0; i < 100; i++) cs4231_put_frame(&c, 1000, 1000);
    static int16_t out[64 * 2];
    CHECK_EQ(cs4231_fill_s16_stereo(&c, out, 64, 44100), 0u);
    CHECK_EQ(c.ring_started, 0);

    for (int i = 0; i < 600; i++) cs4231_put_frame(&c, 1000, 1000);
    CHECK_EQ(cs4231_fill_s16_stereo(&c, out, 64, 44100), 64u);
    CHECK_EQ(c.ring_started, 1);
}

static void test_fill_same_rate(void)
{
    static cs4231_dev c;
    cs4231_reset(&c);
    c.rate = 8000;

    for (int i = 0; i < 600; i++) cs4231_put_frame(&c, (int16_t)(i * 10), (int16_t)(-i * 10));

    static int16_t out[128 * 2];
    CHECK_EQ(cs4231_fill_s16_stereo(&c, out, 128, 8000), 128u);

    for (int i = 0; i < 128; i++) {
        CHECK_EQ(out[i * 2], (int16_t)(i * 10));
        CHECK_EQ(out[i * 2 + 1], (int16_t)(-i * 10));
    }
}

static void test_fill_backlog_after_output(void)
{
    /* Win32 emits the current sample before checking the remaining backlog. */
    static cs4231_dev c;
    for (unsigned backlog = 4001; backlog <= 4002; ++backlog) {
        cs4231_reset(&c);
        c.rate = 8000;
        for (unsigned i = 0; i < backlog; ++i)
            cs4231_put_frame(&c, (int16_t)i, (int16_t)-(int)i);
        int16_t out[4];
        CHECK_EQ(cs4231_fill_s16_stereo(&c, out, 2, 8000), 2);
        CHECK_EQ(out[0], 0);
        CHECK_EQ(out[1], 0);
        const int second = backlog == 4001 ? 1 : 3002;
        CHECK_EQ(out[2], second);
        CHECK_EQ(out[3], -second);
    }
}

/*
 * A ramp resampled from 8000 to 44100 Hz tests that linear interpolation stays
 * between neighboring frames.
 */
static void test_fill_upsample(void)
{
    static cs4231_dev c;
    cs4231_reset(&c);
    c.rate = 8000;

    for (int i = 0; i < 600; i++) cs4231_put_frame(&c, (int16_t)(i * 8), (int16_t)(i * 8));

    static int16_t out[256 * 2];
    CHECK_EQ(cs4231_fill_s16_stereo(&c, out, 256, 44100), 256u);

    int monotone = 1;
    for (int i = 1; i < 256; i++)
        if (out[i * 2] < out[(i - 1) * 2]) monotone = 0;
    CHECK(monotone);

    CHECK(out[0] >= 0 && out[0] <= 16);
}

static void test_end_to_end(void)
{
    static cs4231_dev c;
    cs4231_reset(&c);
    c.rate = 8000;
    c.regs[8] = 2u << 5;

    /* Feed PCM directly to the codec. test_dma_audio covers DMA transport. */
    for (int i = 0; i < 600; i++) {
        const int16_t v = ((i / 32) & 1) ? 0x2000 : -0x2000;
        cs4231_put_frame(&c, v, v);
    }

    static int16_t out[512 * 2];
    CHECK_EQ(cs4231_fill_s16_stereo(&c, out, 512, 44100), 512u);

    unsigned nonzero = 0;
    for (int i = 0; i < 512 * 2; i++) if (out[i] != 0) nonzero++;
    CHECK(nonzero > 0);

    int in_range = 1;
    for (int i = 0; i < 512 * 2; i++) {
        const int v = out[i];
        if (v != 0 && !(v >= -0x2100 && v <= 0x2100)) in_range = 0;
    }
    CHECK(in_range);
}

static void test_null(void)
{
    uint32_t used = 123;
    CHECK_EQ(cs4231_decode_sample(NULL, (const uint8_t[]){ 0 }, 1, &used), 0);
    cs4231_put_frame(NULL, 1, 1);
    CHECK_EQ(cs4231_ring_avail(NULL), 0u);

    static int16_t out[8];
    CHECK_EQ(cs4231_fill_s16_stereo(NULL, out, 4, 44100), 0u);
    static cs4231_dev c;
    cs4231_reset(&c);
    CHECK_EQ(cs4231_fill_s16_stereo(&c, NULL, 4, 44100), 0u);
    CHECK_EQ(cs4231_fill_s16_stereo(&c, out, 0, 44100), 0u);
}

static void test_output_activity(void)
{
    static cs4231_dev c;
    cs4231_reset(&c);
    c.regs[9] = 1;
    c.pcm[0] = 0xff;
    c.pcm_count = 1;
    cs4231_play_frame(&c);
    CHECK_EQ(cs4231_output_active(&c), 0); /* DAC muted. */

    c.regs[6] = c.regs[7] = 0;
    c.pcm[0] = 0xff;
    c.pcm_count = 1;
    cs4231_play_frame(&c);
    CHECK_EQ(cs4231_output_active(&c), 1);
    c.regs[9] = 0;
    CHECK_EQ(cs4231_output_active(&c), 0);
    c.regs[9] = 1;

    for (unsigned i = 0; i < 15999; ++i) {
        c.pcm[0] = 0x80;
        c.pcm_count = 1;
        cs4231_play_frame(&c);
    }
    CHECK_EQ(cs4231_output_active(&c), 1);
    c.pcm[0] = 0x80;
    c.pcm_count = 1;
    cs4231_play_frame(&c);
    CHECK_EQ(cs4231_output_active(&c), 0);
}

int main(void)
{
    test_decode_formats();
    test_decode_companded();
    test_ring();
    test_output_activity();
    test_fill_underrun();
    test_fill_delayed_start();
    test_fill_partial();
    test_fill_same_rate();
    test_fill_backlog_after_output();
    test_fill_upsample();
    test_end_to_end();
    test_null();

    if (failures) {
        fprintf(stderr, "test_audio_chain: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_audio_chain: all checks passed\n");
    return 0;
}
