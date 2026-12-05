/* Optional BeBeX 2D accelerator. BeOS uses Cirrus by default.
 *
 * The guest writes a register index to 0xbb0, then four value bytes to
 * 0xbb1-0xbb4, least significant first. Reads use the same byte order.
 * The command page occupies the last 4 KiB of VRAM. The guest writes 11
 * big-endian words there and triggers synchronous execution through 0xbb5.
 * Port 0xbbf accepts one debug log character per write. */
#ifndef BEBOX_CORE_BBVIDEO_H
#define BEBOX_CORE_BBVIDEO_H

#include <stdint.h>

#define BBVIDEO_IO_BASE   0x0bb0u
#define BBVIDEO_IO_SIZE   16u

#define BBVIDEO_VENDOR    0xbebeu
#define BBVIDEO_DEVICE    0x0001u

#define BBVIDEO_VRAM_SIZE 0x01000000u
#define BBVIDEO_CMD_OFFSET (BBVIDEO_VRAM_SIZE - 4096u)   /* 0xfff000 */

/* Cursor masks live in the command page. */
#define BBVIDEO_CURSOR_MASKS_OFF 0xfff100u
#define BBVIDEO_CURSOR_MAX       64

enum bbvideo_reg {
    BBV_REG_ID = 0,
    BBV_REG_WIDTH,
    BBV_REG_HEIGHT,
    BBV_REG_DEPTH,
    BBV_REG_PITCH,
    BBV_REG_ENABLE,
    BBV_REG_START,
    BBV_REG_VRAM,
    BBV_REG_PAL_INDEX,
    BBV_REG_PAL_DATA,
    BBV_REG_CAPS,
    BBV_REG_COUNT
};

#define BBV_CAP_2D     0x1u
#define BBV_CAP_CURSOR 0x2u

/* 'BBV1' */
#define BBVIDEO_ID_VALUE 0x42425631u

enum bbvideo_cmd {
    BBV_CMD_FILL = 1,
    BBV_CMD_BLIT, /* sx, sy, dx, dy, inclusive last x and y offsets */
    BBV_CMD_INVERT,
    BBV_CMD_LINE,
    BBV_CMD_CURSOR_SHAPE,
    BBV_CMD_CURSOR_MOVE,
    BBV_CMD_CURSOR_SHOW
};

/* Opcode plus ten parameters. */
#define BBVIDEO_CMD_WORDS 11

typedef struct {
    uint8_t  index;
    uint32_t regs[BBV_REG_COUNT];
    unsigned byte_phase;              /* Bitmask of bytes received. */
    uint32_t palette[256];
    uint32_t pending;

    uint32_t cmd[BBVIDEO_CMD_WORDS];   /* Last command in host byte order. */

    int      cursor_on;
    int      cursor_w, cursor_h;
    int32_t  cursor_x, cursor_y, cursor_hx, cursor_hy;
    uint8_t  cursor_masks[2][BBVIDEO_CURSOR_MAX * ((BBVIDEO_CURSOR_MAX + 7) / 8)];

    char     log_buf[256];
    int      log_len;
    int      log_lines;

    /* Per-command counters. */
    uint32_t stat_fill, stat_blit, stat_invert, stat_line;
    uint32_t stat_cursor_shape, stat_cursor_move, stat_cursor_show;
    uint32_t unhandled;

    int      present;

    uint8_t *vram;
    uint32_t vram_size;
} bbvideo_dev;

void bbvideo_reset(bbvideo_dev *b);

/* Allocate VRAM. Return -1 on failure. */
int  bbvideo_alloc_vram(bbvideo_dev *b);
void bbvideo_free(bbvideo_dev *b);

int  bbvideo_claims(uint16_t port);

/* Port accesses return 1 when claimed. */
int  bbvideo_io_write(bbvideo_dev *b, uint16_t port, uint8_t val);
int  bbvideo_io_read(bbvideo_dev *b, uint16_t port, uint8_t *out);

typedef struct {
    uint32_t width, height, depth, pitch, start;
} bbvideo_mode;

int  bbvideo_mode_of(const bbvideo_dev *b, bbvideo_mode *out);

/* Render scanout pixels as 0xFFRRGGBB. */
int  bbvideo_render(const bbvideo_dev *b, const bbvideo_mode *m, uint32_t *argb);

#endif /* BEBOX_CORE_BBVIDEO_H */
