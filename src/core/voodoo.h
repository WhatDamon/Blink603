#ifndef BEBOX_VOODOO_H
#define BEBOX_VOODOO_H

#include <stddef.h>
#include <stdint.h>

#define VOODOO_BAR_SIZE 0x01000000u
#define VOODOO_FB_PIXELS 0x00200000u
#define VOODOO_TEXTURE_BYTES 0x00400000u
#define VOODOO_FIFO_LIMIT 65536u
/* A single PowerPC store-multiple can finish posting up to 128 bytes
 * before the scheduler can stall the next instruction. */
#define VOODOO_QUEUE_LIMIT (VOODOO_FIFO_LIMIT + 128u)
#define VOODOO_FOG_FIRST_REG (0x160u / 4u)
#define VOODOO_FOG_WORDS 32u

struct voodoo_write_entry {
    uint32_t offset, value, mask;
};

typedef struct voodoo_state {
    uint32_t fbi[0xc0];
    uint32_t fog_table[VOODOO_FOG_WORDS];  /* Effective lookup, including chip aliases. */
    uint32_t tmu[2][0x40];
    uint32_t texture_palette[2][256];
    uint32_t ncc_coefficients[2][2][8];
    /* Signed subpixel vertices and 12-fractional-bit R, G, B, Z, A planes. */
    int32_t vertex[3][2];
    int32_t plane[3][5];  /* start, dX, dY */
    double w_plane[3];           /* FBI start, dX, dY */
    double texture_plane[2][3][3];  /* TMU, start/dX/dY, S/T/W */
    uint16_t *framebuffer;
    uint8_t *texture_ram[2];
    unsigned front_buffer;
    uint64_t clocks, frame_start, next_retrace;
    unsigned frame_period;
    unsigned retraces_to_swap;
    uint8_t retraces_since_swap;
    uint8_t clut_programmed;
    uint32_t clut[33];
    size_t queue_head, queue_count, queue_capacity, queued_swaps;
    size_t memory_entries; /* Oldest writes have spilled from PCI to the memory FIFO. */
    struct voodoo_write_entry *queue;
    uint8_t dac[8];
    uint8_t dac_indexed[32];
    unsigned dac_write_pos, dac_read_pos;
    uint8_t dac_readback;
    void (*buffer_swapped)(void *user);
    void *buffer_swapped_user;
} voodoo_state;

/* Front-buffer scanout when the video output is enabled. */
int voodoo_display_mode(const voodoo_state *v, unsigned *width, unsigned *height);
/* Returns -1 if no valid mode or if the output stride is too small. */
int voodoo_render(const voodoo_state *v, uint32_t *argb, size_t stride_px);

/* Device reset preserves framebuffer and texture RAM contents. */
void voodoo_reset(voodoo_state *v);
/* Advance to the end of one machine scheduling interval. */
void voodoo_tick(voodoo_state *v, unsigned clocks, unsigned clock_hz,
                 uint8_t init_enable, unsigned tmu_count);
/* Restore an already normalized FIFO entry, without executing it. */
int voodoo_restore_queued_write(voodoo_state *v, uint32_t offset, uint32_t value, uint32_t mask);
/* Bus values are in PowerPC byte order. The bus retries a pending LFB
 * read before sampling the device. Status reads remain available. */
int voodoo_read_pending(const voodoo_state *v, uint32_t offset, unsigned size);
uint32_t voodoo_read(const voodoo_state *v, uint32_t offset, unsigned size,
                     uint8_t init_enable);
uint32_t voodoo_status(const voodoo_state *v);
int voodoo_fifo_full(const voodoo_state *v);
int voodoo_write(voodoo_state *v, uint32_t offset, unsigned size,
                 uint32_t value, uint8_t init_enable, unsigned tmu_count);

#endif
