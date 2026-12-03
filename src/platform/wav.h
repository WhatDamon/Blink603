#ifndef BEEBOX_PLATFORM_WAV_H
#define BEEBOX_PLATFORM_WAV_H

#include <stdint.h>
#include <stdio.h>

#define WAV_HEADER_BYTES   44u
#define WAV_CHANNELS       2u
#define WAV_BITS           16u
#define WAV_RATE           44100u
#define WAV_BLOCK_ALIGN    (WAV_CHANNELS * WAV_BITS / 8u)     /* 4 */
#define WAV_BYTE_RATE      (WAV_RATE * WAV_BLOCK_ALIGN)       /* 176400 */

typedef struct {
    FILE    *fp;
    uint32_t frames;
    int      failed;
} wav_writer;

/* Write a 44-byte RIFF header for an empty recording. Returns 0 on success. */
int  wav_open(wav_writer *w, const char *path);

/* Append interleaved 16-bit stereo PCM (four bytes per frame).
 * Returns 0 on success or -1 and sets failed on a write error or RIFF size limit. */
int  wav_append(wav_writer *w, const int16_t *pcm, uint32_t frames);

/* Finalize the RIFF and data sizes, close the stream, and return the frame count.
 * Check failed afterwards for recording and finalization errors. */
uint32_t wav_close(wav_writer *w);

#endif /* BEEBOX_PLATFORM_WAV_H */
