#include "platform/wav.h"

#include <string.h>

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void build_header(uint8_t *h, uint32_t frames)
{
    memset(h, 0, WAV_HEADER_BYTES);

    const uint32_t data_bytes = frames * WAV_BLOCK_ALIGN;

    memcpy(h + 0x00, "RIFF", 4);
    put_le32(h + 0x04, data_bytes + 36u);      /* RIFF size = data + 36 */
    memcpy(h + 0x08, "WAVE", 4);

    memcpy(h + 0x0c, "fmt ", 4);
    put_le32(h + 0x10, 16u);                   /* fmt chunk size */
    h[0x14] = 1;                               /* PCM           */
    h[0x15] = 0;
    h[0x16] = (uint8_t)WAV_CHANNELS;           /* 2             */
    h[0x17] = 0;
    put_le32(h + 0x18, WAV_RATE);              /* 44100         */
    put_le32(h + 0x1c, WAV_BYTE_RATE);         /* 176400        */
    h[0x20] = (uint8_t)WAV_BLOCK_ALIGN;        /* 4             */
    h[0x21] = 0;
    h[0x22] = (uint8_t)WAV_BITS;               /* 16            */
    h[0x23] = 0;

    memcpy(h + 0x24, "data", 4);
    put_le32(h + 0x28, data_bytes);
}

int wav_open(wav_writer *w, const char *path)
{
    if (!w) return -1;
    w->fp = NULL;
    w->frames = 0;
    w->failed = 0;
    if (!path || !*path) return -1;

    w->fp = fopen(path, "wb");
    if (!w->fp) return -1;

    uint8_t h[WAV_HEADER_BYTES];
    build_header(h, 0);
    if (fwrite(h, 1, sizeof h, w->fp) != sizeof h) {
        fclose(w->fp);
        w->fp = NULL;
        w->failed = 1;
        return -1;
    }
    /* Flush the header so an interrupted recording still has a RIFF header. */
    fflush(w->fp);
    return 0;
}

int wav_append(wav_writer *w, const int16_t *pcm, uint32_t frames)
{
    if (!w || !w->fp || !pcm || frames == 0) return 0;
    if (w->failed) return -1;

    /* Supported hosts are little-endian, so host PCM is already in WAV byte order. */
    const size_t n = (size_t)frames * WAV_BLOCK_ALIGN;
    if (fwrite(pcm, 1, n, w->fp) != n) {
        w->failed = 1;
        return -1;
    }
    w->frames += frames;
    return 0;
}

uint32_t wav_close(wav_writer *w)
{
    if (!w || !w->fp) return w ? w->frames : 0;

    /* Finalize the RIFF and data chunk sizes. */
    if (!w->failed) {
        uint8_t h[WAV_HEADER_BYTES];
        build_header(h, w->frames);
        if (fseek(w->fp, 0, SEEK_SET) == 0)
            (void)!fwrite(h, 1, sizeof h, w->fp);
        (void)fseek(w->fp, 0, SEEK_END);
    }

    fclose(w->fp);
    w->fp = NULL;
    return w->frames;
}
