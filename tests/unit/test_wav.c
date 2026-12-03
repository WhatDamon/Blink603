/*
 * Validate the original 44-byte stereo PCM header layout. The port also patches the
 * RIFF and data lengths on close, which the original leaves at 36 and 0.
 */
#include "platform/wav.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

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
            fprintf(stderr, "FAIL %s:%d: got %lld want %lld\n",              \
                    __FILE__, __LINE__, g_, w_);                             \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static long slurp(const char *path, uint8_t **out)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return -1; }
    uint8_t *b = malloc((size_t)n ? (size_t)n : 1u);
    if (!b) { fclose(f); return -1; }
    if (n > 0 && fread(b, 1, (size_t)n, f) != (size_t)n) {
        free(b); fclose(f); return -1;
    }
    fclose(f);
    *out = b;
    return n;
}

static void test_header_fields(void)
{
    const char *path = "header.wav";

    wav_writer w;
    CHECK_EQ(wav_open(&w, path), 0);
    /* One stereo frame adds four bytes to the data chunk. */
    const int16_t one[2] = { 0x1234, -0x1234 };
    CHECK_EQ(wav_append(&w, one, 1), 0);
    CHECK_EQ(wav_close(&w), 1u);

    uint8_t *d = NULL;
    const long n = slurp(path, &d);
    CHECK_EQ(n, (long)(WAV_HEADER_BYTES + 4));
    if (n != (long)(WAV_HEADER_BYTES + 4)) {
        free(d);
        remove(path);
        return;
    }

    /* 0x00 RIFF */
    CHECK(memcmp(d + 0x00, "RIFF", 4) == 0);
    /* RIFF size omits the first eight bytes of the file. */
    CHECK_EQ(le32(d + 0x04), 1u * 4u + 36u);
    /* 0x08 WAVE */
    CHECK(memcmp(d + 0x08, "WAVE", 4) == 0);
    /* The fmt chunk ID ends in a space. */
    CHECK(memcmp(d + 0x0c, "fmt ", 4) == 0);
    CHECK_EQ(le32(d + 0x10), 16u);
    /* 0x14 PCM = 1 */
    CHECK_EQ(d[0x14], 1);
    CHECK_EQ(d[0x15], 0);
    CHECK_EQ(d[0x16], 2);
    CHECK_EQ(d[0x17], 0);
    CHECK_EQ(le32(d + 0x18), 44100u);
    CHECK_EQ(d[0x18], 0x44);
    CHECK_EQ(d[0x19], 0xac);
    CHECK_EQ(le32(d + 0x1c), 176400u);
    CHECK_EQ(d[0x1c], 0x10);
    CHECK_EQ(d[0x1d], 0xb1);
    CHECK_EQ(d[0x1e], 0x02);
    CHECK_EQ(d[0x20], 4);
    CHECK_EQ(d[0x21], 0);
    CHECK_EQ(d[0x22], 16);
    CHECK_EQ(d[0x23], 0);
    /* 0x24 "data" */
    CHECK(memcmp(d + 0x24, "data", 4) == 0);
    CHECK_EQ(le32(d + 0x28), 4u);

    CHECK_EQ((int16_t)((uint16_t)d[44] | ((uint16_t)d[45] << 8)), 0x1234);
    CHECK_EQ((int16_t)((uint16_t)d[46] | ((uint16_t)d[47] << 8)), -0x1234);

    free(d);
    remove(path);
}

static void test_size_patched_on_close(void)
{
    const char *path = "size.wav";

    wav_writer w;
    CHECK_EQ(wav_open(&w, path), 0);

    /* Before the first write, the header uses RIFF size 36 and data size zero. */
    {
        uint8_t *d = NULL;
        const long n = slurp(path, &d);
        CHECK_EQ(n, (long)WAV_HEADER_BYTES);
        if (n == (long)WAV_HEADER_BYTES) {
            CHECK_EQ(le32(d + 0x04), 36u);
            CHECK_EQ(le32(d + 0x28), 0u);
        }
        free(d);
    }

    static int16_t pcm[400 * 2];
    for (int i = 0; i < 400 * 2; i++) pcm[i] = (int16_t)(i * 7);
    CHECK_EQ(wav_append(&w, pcm, 400), 0);
    CHECK_EQ(wav_close(&w), 400u);

    uint8_t *d = NULL;
    const long n = slurp(path, &d);
    CHECK_EQ(n, (long)(WAV_HEADER_BYTES + 400 * 4));
    if (n == (long)(WAV_HEADER_BYTES + 400 * 4)) {
        CHECK_EQ(le32(d + 0x04), 400u * 4u + 36u);
        CHECK_EQ(le32(d + 0x28), 400u * 4u);
        CHECK_EQ(le32(d + 0x04), (uint32_t)(n - 8));
        CHECK_EQ(le32(d + 0x28), (uint32_t)(n - 44));
    }
    free(d);
    remove(path);
}

static void test_append_accumulates(void)
{
    const char *path = "append.wav";

    wav_writer w;
    CHECK_EQ(wav_open(&w, path), 0);

    static int16_t a[4] = { 1, 2, 3, 4 };
    static int16_t b[4] = { 5, 6, 7, 8 };
    CHECK_EQ(wav_append(&w, a, 2), 0);
    CHECK_EQ(wav_append(&w, b, 2), 0);
    CHECK_EQ(w.frames, 4u);
    CHECK_EQ(wav_close(&w), 4u);

    uint8_t *d = NULL;
    const long n = slurp(path, &d);
    CHECK_EQ(n, (long)(WAV_HEADER_BYTES + 16));
    if (n == (long)(WAV_HEADER_BYTES + 16)) {
        int16_t got[8];
        memcpy(got, d + 44, 16);
        CHECK_EQ(got[0], 1); CHECK_EQ(got[1], 2);
        CHECK_EQ(got[2], 3); CHECK_EQ(got[3], 4);
        CHECK_EQ(got[4], 5); CHECK_EQ(got[5], 6);
        CHECK_EQ(got[6], 7); CHECK_EQ(got[7], 8);
    }
    free(d);
    remove(path);
}

/* Closing an empty recording leaves a valid header-only WAV. */
static void test_empty_recording(void)
{
    const char *path = "empty.wav";

    wav_writer w;
    CHECK_EQ(wav_open(&w, path), 0);
    CHECK_EQ(wav_close(&w), 0u);

    uint8_t *d = NULL;
    const long n = slurp(path, &d);
    CHECK_EQ(n, (long)WAV_HEADER_BYTES);
    if (n == (long)WAV_HEADER_BYTES) {
        CHECK_EQ(le32(d + 0x04), 36u);
        CHECK_EQ(le32(d + 0x28), 0u);
    }
    free(d);
    remove(path);
}

static void test_riff_size_limit(void)
{
    const char *path = "limit.wav";
    wav_writer w;
    const int opened = wav_open(&w, path);
    CHECK_EQ(opened, 0);
    if (opened != 0) return;

    /* Use a sparse prefix to reach the last complete frame without writing 4 GB. */
    const uint32_t max_frames = (UINT32_MAX - 36u) / WAV_BLOCK_ALIGN;
    const off_t data_end = WAV_HEADER_BYTES + (off_t)max_frames * WAV_BLOCK_ALIGN;
    CHECK_EQ(fseeko(w.fp, data_end - WAV_BLOCK_ALIGN, SEEK_SET), 0);
    w.frames = max_frames - 1;
    const int16_t sample[2] = { 123, -456 };
    CHECK_EQ(wav_append(&w, sample, 1), 0);
    CHECK_EQ(wav_append(&w, sample, 1), -1);
    CHECK_EQ(wav_close(&w), max_frames);
    CHECK(w.failed);

    struct stat info;
    const int stat_result = stat(path, &info);
    CHECK_EQ(stat_result, 0);
    if (stat_result == 0) CHECK_EQ(info.st_size, data_end);
    FILE *file = fopen(path, "rb");
    CHECK(file != NULL);
    if (file) {
        uint8_t header[WAV_HEADER_BYTES];
        if (fread(header, 1, sizeof header, file) == sizeof header) {
            CHECK_EQ(le32(header + 4), (uint32_t)(data_end - 8));
            CHECK_EQ(le32(header + 40), max_frames * WAV_BLOCK_ALIGN);
        } else CHECK(0 && "could not read WAV header");
        fclose(file);
    }
    remove(path);
}

static void test_finalize_error(void)
{
    const char *path = "finalize.wav";
    wav_writer w;
    const int opened = wav_open(&w, path);
    CHECK_EQ(opened, 0);
    if (opened != 0) return;

    struct rlimit original;
    void (*old_signal)(int) = signal(SIGXFSZ, SIG_IGN);
    if (old_signal != SIG_ERR && getrlimit(RLIMIT_FSIZE, &original) == 0) {
        struct rlimit limited = original;
        limited.rlim_cur = 0;
        if (setrlimit(RLIMIT_FSIZE, &limited) == 0) {
            wav_close(&w);
            CHECK_EQ(setrlimit(RLIMIT_FSIZE, &original), 0);
            CHECK(w.failed);
            CHECK(w.fp == NULL);
        } else CHECK(0 && "could not limit WAV writes");
    } else CHECK(0 && "could not set up WAV finalization failure");
    if (old_signal != SIG_ERR) signal(SIGXFSZ, old_signal);
    if (w.fp) wav_close(&w);
    remove(path);
}

static void test_null(void)
{
    wav_writer w;
    CHECK(wav_open(NULL, "invalid.wav") != 0);
    remove("invalid.wav");

    CHECK(wav_open(&w, NULL) != 0);
    CHECK(wav_open(&w, "") != 0);

    memset(&w, 0, sizeof w);
    static int16_t s[2] = { 1, 2 };
    CHECK_EQ(wav_append(&w, s, 1), 0);
    CHECK_EQ(wav_close(&w), 0u);
}

int main(void)
{
    char scratch[] = "/tmp/blink603-wav.XXXXXX";
    if (!mkdtemp(scratch)) {
        perror("mkdtemp");
        return 1;
    }
    if (chdir(scratch) != 0) {
        perror("chdir");
        rmdir(scratch);
        return 1;
    }
    test_header_fields();
    test_size_patched_on_close();
    test_append_accumulates();
    test_empty_recording();
    test_riff_size_limit();
    test_finalize_error();
    test_null();

    if (chdir("/") != 0 || rmdir(scratch) != 0) {
        perror("test_wav cleanup");
        return 1;
    }
    if (failures) {
        fprintf(stderr, "test_wav: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_wav: all checks passed\n");
    return 0;
}
