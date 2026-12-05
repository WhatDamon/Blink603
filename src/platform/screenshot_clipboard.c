#include "plat.h"

#if defined(BEBOX_HAVE_SDL3)
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static const char *const png_mime = "image/png";

typedef struct {
    size_t size;
    uint8_t png[];
} screenshot_clipboard;

static void write_be32(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

/* Payload starts eight bytes after the chunk header. */
static uint8_t *finish_chunk(uint8_t *chunk, const char *type, uint32_t size)
{
    write_be32(chunk, size);
    memcpy(chunk + 4, type, 4);
    write_be32(chunk + 8 + size, (uint32_t)crc32(0, chunk + 4, 4 + size));
    return chunk + 12 + size;
}

static const void *SDLCALL clipboard_png(void *userdata, const char *mime, size_t *size)
{
    const screenshot_clipboard *image = userdata;
    if (!mime || strcmp(mime, png_mime) != 0) {
        *size = 0;
        return NULL;
    }
    *size = image->size;
    return image->png;
}

static void SDLCALL clipboard_cleanup(void *userdata)
{
    free(userdata);
}
#endif

int plat_video_copy_screenshot(const uint32_t *pixels, unsigned width, unsigned height)
{
#if defined(BEBOX_HAVE_SDL3)
    /* Both guest backends bound scanout to 2048 pixels per axis. */
    if (!pixels || !width || !height || width > 2048 || height > 2048 ||
        !SDL_WasInit(SDL_INIT_VIDEO))
        return -1;

    const size_t row_size = 1 + (size_t)width * 3;
    const size_t raw_size = row_size * height;
    uint8_t *raw = malloc(raw_size);
    if (!raw) return -1;

    for (unsigned y = 0; y < height; ++y) {
        uint8_t *row = raw + row_size * y;
        *row++ = 0; /* No PNG row filter. */
        for (unsigned x = 0; x < width; ++x) {
            const uint32_t pixel = *pixels++;
            *row++ = (uint8_t)(pixel >> 16);
            *row++ = (uint8_t)(pixel >> 8);
            *row++ = (uint8_t)pixel;
        }
    }

    static const uint8_t signature[] = {137, 'P', 'N', 'G', 13, 10, 26, 10};
    enum { IHDR_SIZE = 13, CHUNK_OVERHEAD = 12 };
    uLongf compressed_size = compressBound((uLong)raw_size);
    screenshot_clipboard *image = malloc(sizeof *image + sizeof signature + IHDR_SIZE +
                                         3 * CHUNK_OVERHEAD + compressed_size);
    if (!image) {
        free(raw);
        return -1;
    }

    memcpy(image->png, signature, sizeof signature);
    uint8_t *header = image->png + sizeof signature;
    write_be32(header + 8, width);
    write_be32(header + 12, height);
    memcpy(header + 16, (const uint8_t[]){8, 2, 0, 0, 0}, 5); /* RGB888. */
    uint8_t *data = finish_chunk(header, "IHDR", IHDR_SIZE);
    const int result = compress2(data + 8, &compressed_size, raw, (uLong)raw_size, Z_BEST_SPEED);
    free(raw);
    if (result != Z_OK) {
        free(image);
        return -1;
    }
    uint8_t *end = finish_chunk(data, "IDAT", (uint32_t)compressed_size);
    image->size = (size_t)(finish_chunk(end, "IEND", 0) - image->png);

    const char *types[] = {png_mime};
    /* With a live video backend and valid arguments, SDL adopts the callbacks
     * before attempting to publish. Clear them if publishing fails. */
    if (!SDL_SetClipboardData(clipboard_png, clipboard_cleanup, image, types, 1)) {
        SDL_ClearClipboardData();
        return -1;
    }
    return 0;
#else
    return -1;
#endif
}
