/* BeBox 2D accelerator register and command handling. */
#include "core/bbvideo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Use 640x480x8 until the guest programs a mode. */
void bbvideo_reset(bbvideo_dev *b)
{
    if (!b) return;

    uint8_t *vram = b->vram;
    uint32_t vsz  = b->vram_size;
    int      present = b->present;

    memset(b, 0, sizeof(*b));

    b->vram      = vram;      /* VRAM survives reset. */
    b->vram_size = vsz;
    b->present   = present;

    b->index      = 0;
    b->byte_phase = 0;
    b->pending    = 0;

    b->regs[BBV_REG_WIDTH]  = 640;
    b->regs[BBV_REG_HEIGHT] = 480;
    b->regs[BBV_REG_DEPTH]  = 8;
    b->regs[BBV_REG_PITCH]  = 640;
    b->regs[BBV_REG_ENABLE] = 0;
    b->regs[BBV_REG_START]  = 0;
    b->regs[BBV_REG_VRAM]   = BBVIDEO_VRAM_SIZE;
    b->regs[BBV_REG_CAPS]   = BBV_CAP_2D | BBV_CAP_CURSOR;
}

int bbvideo_alloc_vram(bbvideo_dev *b)
{
    if (!b) return -1;

    /* Reuse a full-size VRAM allocation. */
    if (b->vram && b->vram_size == BBVIDEO_VRAM_SIZE) return 0;

    free(b->vram);
    b->vram      = NULL;
    b->vram_size = 0;

    b->vram = (uint8_t *)calloc(1, BBVIDEO_VRAM_SIZE);
    if (!b->vram) return -1;

    b->vram_size = BBVIDEO_VRAM_SIZE;
    return 0;
}

void bbvideo_free(bbvideo_dev *b)
{
    if (!b) return;
    free(b->vram);
    b->vram      = NULL;
    b->vram_size = 0;
    b->present   = 0;
}

int bbvideo_claims(uint16_t port)
{
    return port >= BBVIDEO_IO_BASE && port < BBVIDEO_IO_BASE + BBVIDEO_IO_SIZE;
}

static int bbv_bytes_per_pixel(uint32_t depth)
{
    switch (depth) {
    case 8:  return 1;
    case 15:
    case 16: return 2;
    case 32: return 4;
    default: return 0;
    }
}

/* Colors are palette indices at 8 bpp, RGB555/RGB565 at 15/16 bpp, and direct at 32 bpp. */
static void bbv_put_pixel(bbvideo_dev *b, const bbvideo_mode *m,
                          int x, int y, uint32_t color)
{
    const int bpp = bbv_bytes_per_pixel(m->depth);
    if (bpp == 0) return;
    if (x < 0 || y < 0 || (uint32_t)x >= m->width || (uint32_t)y >= m->height) return;

    uint64_t off = (uint64_t)m->start
                 + (uint64_t)m->pitch * (uint64_t)y
                 + (uint64_t)bpp * (uint64_t)x;
    if (off + (uint64_t)bpp > b->vram_size) return;

    uint8_t *p = b->vram + off;
    /* Accelerator commands store the packed color in bus byte order. */
    for (int i = 0; i < bpp; i++)
        p[i] = (uint8_t)(color >> (8 * (bpp - 1 - i)));
}

static int bbv_clip(const bbvideo_mode *m, int left, int top, int right, int bottom,
                    int *l, int *t, int *r, int *bo)
{
    if (left   < 0) left = 0;
    if (top    < 0) top  = 0;
    if (right  >= (int)m->width)  right  = (int)m->width  - 1;
    if (bottom >= (int)m->height) bottom = (int)m->height - 1;

    if (left > right || top > bottom) return 0;

    *l = left; *t = top; *r = right; *bo = bottom;
    return 1;
}

static void bbv_cmd_fill(bbvideo_dev *b, const bbvideo_mode *m,
                         int left, int top, int right, int bottom, uint32_t color)
{
    int l, t, r, bo;
    if (!bbv_clip(m, left, top, right, bottom, &l, &t, &r, &bo)) return;

    for (int y = t; y <= bo; y++)
        for (int x = l; x <= r; x++)
            bbv_put_pixel(b, m, x, y, color);
}

static void bbv_cmd_invert(bbvideo_dev *b, const bbvideo_mode *m,
                           int left, int top, int right, int bottom)
{
    int l, t, r, bo;
    if (!bbv_clip(m, left, top, right, bottom, &l, &t, &r, &bo)) return;

    const int bpp = bbv_bytes_per_pixel(m->depth);
    if (bpp == 0) return;

    for (int y = t; y <= bo; y++) {
        for (int x = l; x <= r; x++) {
            uint64_t off = (uint64_t)m->start
                         + (uint64_t)m->pitch * (uint64_t)y
                         + (uint64_t)bpp * (uint64_t)x;
            if (off + (uint64_t)bpp > b->vram_size) continue;
            for (int i = 0; i < bpp; i++) b->vram[off + i] = (uint8_t)~b->vram[off + i];
        }
    }
}

/* Clip the shared interval, so a pixel retains the same source-to-destination offset. */
static int bbv_blit_clip_axis(int *src, int *dst, int64_t count, int limit)
{
    int64_t first = 0;
    int64_t end = count;
    const int64_t src_first = -(int64_t)*src;
    const int64_t dst_first = -(int64_t)*dst;
    const int64_t src_end = (int64_t)limit - *src;
    const int64_t dst_end = (int64_t)limit - *dst;

    if (src_first > first) first = src_first;
    if (dst_first > first) first = dst_first;
    if (src_end < end) end = src_end;
    if (dst_end < end) end = dst_end;
    if (first >= end) return 0;

    *src = (int)((int64_t)*src + first);
    *dst = (int)((int64_t)*dst + first);
    return (int)(end - first);
}

static void bbv_cmd_blit(bbvideo_dev *b, const bbvideo_mode *m,
                         int sx, int sy, int dx, int dy, int last_x, int last_y)
{
    const int bpp = bbv_bytes_per_pixel(m->depth);
    if (bpp == 0 || last_x < 0 || last_y < 0) return;

    /* The command gives inclusive offsets. Zero covers one pixel on that axis. */
    const int w = bbv_blit_clip_axis(&sx, &dx, (int64_t)last_x + 1, (int)m->width);
    const int h = bbv_blit_clip_axis(&sy, &dy, (int64_t)last_y + 1, (int)m->height);
    if (!w || !h) return;

    /* Copy downward moves bottom-up before their destination overwrites a source row.
     * memmove handles overlapping pixels within a single row. */
    const int bottom_up = dy > sy && dy < sy + h;
    const size_t bytes = (size_t)bpp * w;
    for (int i = 0; i < h; i++) {
        const int row = bottom_up ? h - 1 - i : i;
        const size_t src = m->start + (size_t)m->pitch * (sy + row) + (size_t)bpp * sx;
        const size_t dst = m->start + (size_t)m->pitch * (dy + row) + (size_t)bpp * dx;
        memmove(b->vram + dst, b->vram + src, bytes);
    }
}

static void bbv_cmd_line(bbvideo_dev *b, const bbvideo_mode *m,
                         int x1, int y1, int x2, int y2, uint32_t color,
                         int clip, int cl, int ct, int cr, int cb)
{
    int dx = x2 > x1 ? x2 - x1 : x1 - x2;
    int dy = y2 > y1 ? y2 - y1 : y1 - y2;
    int sx = x1 < x2 ? 1 : -1;
    int sy = y1 < y2 ? 1 : -1;
    int err = dx - dy;

    /* The original card rejects lines longer than 0x2001 on either axis. */
    if (dx > 0x2001 || dy > 0x2001) return;

    for (;;) {
        int px = x1, py = y1;

        if (clip) {
            if (px < cl) px = cl;
            if (px > cr) px = cr;
            if (py < ct) py = ct;
            if (py > cb) py = cb;
            if (x1 < cl || x1 > cr || y1 < ct || y1 > cb) {
            } else {
                bbv_put_pixel(b, m, px, py, color);
            }
        } else {
            bbv_put_pixel(b, m, px, py, color);
        }

        if (x1 == x2 && y1 == y2) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x1 += sx; }
        if (e2 <  dx) { err += dx; y1 += sy; }
    }
}

/* Command words are big-endian, independent of the register byte order. */
static uint32_t bbv_rd_be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16)
         | ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static void bbv_exec_command(bbvideo_dev *b)
{
    if (!b->vram || b->vram_size < BBVIDEO_CMD_OFFSET + BBVIDEO_CMD_WORDS * 4)
        return;

    const uint8_t *page = b->vram + BBVIDEO_CMD_OFFSET;
    for (int i = 0; i < BBVIDEO_CMD_WORDS; i++)
        b->cmd[i] = bbv_rd_be(page + i * 4);

    const uint32_t id = b->cmd[0];
    bbvideo_mode m;
    if (id <= BBV_CMD_LINE && bbvideo_mode_of(b, &m) != 0) return;

    switch (id) {
    case BBV_CMD_FILL:
        b->stat_fill++;
        bbv_cmd_fill(b, &m, (int)b->cmd[1], (int)b->cmd[2],
                     (int)b->cmd[3], (int)b->cmd[4], b->cmd[5]);
        break;
    case BBV_CMD_BLIT:
        b->stat_blit++;
        bbv_cmd_blit(b, &m, (int)b->cmd[1], (int)b->cmd[2],
                     (int)b->cmd[3], (int)b->cmd[4],
                     (int)b->cmd[5], (int)b->cmd[6]);
        break;
    case BBV_CMD_INVERT:
        b->stat_invert++;
        bbv_cmd_invert(b, &m, (int)b->cmd[1], (int)b->cmd[2],
                       (int)b->cmd[3], (int)b->cmd[4]);
        break;
    case BBV_CMD_LINE:
        b->stat_line++;
        bbv_cmd_line(b, &m, (int)b->cmd[1], (int)b->cmd[2],
                     (int)b->cmd[3], (int)b->cmd[4], b->cmd[5],
                     (int)b->cmd[6], (int)b->cmd[7], (int)b->cmd[8],
                     (int)b->cmd[9], (int)b->cmd[10]);
        break;
    case BBV_CMD_CURSOR_SHAPE: {
        b->stat_cursor_shape++;
        const uint32_t width = b->cmd[1], height = b->cmd[2];
        if (!width || width > BBVIDEO_CURSOR_MAX ||
            !height || height > BBVIDEO_CURSOR_MAX) break;
        const size_t bytes = ((width + 7) / 8) * height;
        if (b->vram_size < BBVIDEO_CURSOR_MASKS_OFF + 2 * bytes) break;
        const uint8_t *masks = b->vram + BBVIDEO_CURSOR_MASKS_OFF;
        memcpy(b->cursor_masks[0], masks, bytes);
        memcpy(b->cursor_masks[1], masks + bytes, bytes);
        b->cursor_w = (int)width;
        b->cursor_h = (int)height;
        b->cursor_hx = (int32_t)b->cmd[3];
        b->cursor_hy = (int32_t)b->cmd[4];
        break;
    }
    case BBV_CMD_CURSOR_MOVE:
        b->stat_cursor_move++;
        b->cursor_x = (int32_t)b->cmd[1];
        b->cursor_y = (int32_t)b->cmd[2];
        break;
    case BBV_CMD_CURSOR_SHOW:
        b->stat_cursor_show++;
        b->cursor_on = (b->cmd[1] != 0);
        break;
    default:
        b->unhandled++;
        break;
    }
}

/* Pitch is derived from width and depth and rounded to eight bytes. */
static uint32_t bbv_reg_read(const bbvideo_dev *b, uint8_t idx)
{
    switch (idx) {
    case BBV_REG_ID:
        return BBVIDEO_ID_VALUE;
    case BBV_REG_VRAM:
        return BBVIDEO_VRAM_SIZE;
    case BBV_REG_CAPS:
        return b->regs[BBV_REG_CAPS];
    case BBV_REG_PITCH: {
        const unsigned bytes = bbv_bytes_per_pixel(b->regs[BBV_REG_DEPTH]);
        return (b->regs[BBV_REG_WIDTH] * bytes + 7u) & ~7u;
    }
    default:
        if (idx < BBV_REG_COUNT) return b->regs[idx];
        return 0;
    }
}

static void bbv_reg_write(bbvideo_dev *b, unsigned index, uint32_t value)
{
    switch (index) {
    case BBV_REG_WIDTH: b->regs[index] = value > 1600 ? 1600 : value; break;
    case BBV_REG_HEIGHT: b->regs[index] = value > 1200 ? 1200 : value; break;
    case BBV_REG_DEPTH: b->regs[index] = value; break;
    case BBV_REG_ENABLE: b->regs[index] = value != 0; break;
    case BBV_REG_START: b->regs[index] = value < BBVIDEO_VRAM_SIZE ? value & ~3u : 0; break;
    case BBV_REG_PAL_INDEX: b->regs[index] = value & 0xff; break;
    case BBV_REG_PAL_DATA: {
        const unsigned entry = b->regs[BBV_REG_PAL_INDEX];
        b->palette[entry] = value & 0xffffffu;
        b->regs[BBV_REG_PAL_INDEX] = (entry + 1u) & 0xff;
        break;
    }
    default: break;
    }
}

int bbvideo_io_write(bbvideo_dev *b, uint16_t port, uint8_t val)
{
    if (!b || !bbvideo_claims(port)) return 0;

    const uint16_t off = (uint16_t)(port - BBVIDEO_IO_BASE);

    switch (off) {
    case 0:
        b->index      = val;
        b->byte_phase = 0;
        b->pending    = 0;
        break;

    case 1: case 2: case 3: case 4: {
        const unsigned lane = off - 1;
        const unsigned shift = lane * 8;
        b->pending = (b->pending & ~(0xffu << shift)) | (uint32_t)val << shift;
        b->byte_phase |= 1u << lane;
        if (b->byte_phase == 15) {
            bbv_reg_write(b, b->index, b->pending);
            b->byte_phase = 0;
            b->pending = 0;
        }
        break;
    }

    case 5:
        /* Run the command synchronously before the port write returns. */
        bbv_exec_command(b);
        break;

    case 15: {
        if (val == '\n') {
            b->log_buf[b->log_len] = 0;
            if (b->log_len > 0 && b->log_lines < 64) {
                printf("bbvideo add-on: %s\n", b->log_buf);
                b->log_lines++;
            }
            b->log_len = 0;
        } else if (b->log_len < (int)sizeof(b->log_buf) - 1) {
            b->log_buf[b->log_len++] = (char)val;
        }
        break;
    }

    default:
        /* Ports 0xbb6-0xbbe are undefined. */
        break;
    }

    return 1;
}

int bbvideo_io_read(bbvideo_dev *b, uint16_t port, uint8_t *out)
{
    if (!b || !out || !bbvideo_claims(port)) return 0;

    const uint16_t off = (uint16_t)(port - BBVIDEO_IO_BASE);
    const uint32_t v   = bbv_reg_read(b, b->index);

    switch (off) {
    case 0:
        *out = b->index;
        break;
    case 1: case 2: case 3: case 4:
        *out = (uint8_t)((v >> ((off - 1) * 8)) & 0xffu);
        break;
    case 15:
        *out = 0xff;    /* The write-only debug port reads back 0xff. */
        break;
    default:
        *out = 0xff;
        break;
    }

    return 1;
}

int bbvideo_mode_of(const bbvideo_dev *b, bbvideo_mode *out)
{
    if (!b || !out || !b->vram) return -1;
    if (!b->regs[BBV_REG_ENABLE]) return -1;

    const uint32_t width = b->regs[BBV_REG_WIDTH];
    const uint32_t height = b->regs[BBV_REG_HEIGHT];
    const uint32_t depth = b->regs[BBV_REG_DEPTH];
    if (!width || width > 1600 || !height || height > 1200 || !bbv_bytes_per_pixel(depth)) return -1;

    const uint32_t pitch = bbv_reg_read(b, BBV_REG_PITCH);
    const uint32_t start = b->regs[BBV_REG_START];
    const uint64_t end = (uint64_t)start + (uint64_t)pitch * height;
    /* Scanout and drawing commands must leave the command and cursor page intact. */
    if (end > BBVIDEO_CMD_OFFSET || end > b->vram_size) return -1;
    *out = (bbvideo_mode){.width = width, .height = height, .depth = depth, .pitch = pitch, .start = start};
    return 0;
}

static void bbv_render_cursor(const bbvideo_dev *b, const bbvideo_mode *m, uint32_t *argb)
{
    if (!b->cursor_on || !b->cursor_w) return;
    const int64_t left = (int64_t)b->cursor_x - b->cursor_hx;
    const int64_t top = (int64_t)b->cursor_y - b->cursor_hy;
    const unsigned stride = ((unsigned)b->cursor_w + 7) / 8;
    for (int y = 0; y < b->cursor_h; y++) {
        const int64_t row = top + y;
        if (row < 0 || row >= m->height) continue;
        for (int x = 0; x < b->cursor_w; x++) {
            const int64_t col = left + x;
            if (col < 0 || col >= m->width) continue;
            const unsigned index = (unsigned)y * stride + (unsigned)x / 8;
            const unsigned bit = 0x80u >> (x & 7);
            uint32_t *pixel = argb + (size_t)row * m->width + (size_t)col;
            const int keep = (b->cursor_masks[0][index] & bit) != 0;
            const int invert = (b->cursor_masks[1][index] & bit) != 0;
            const uint32_t color = keep ? *pixel & 0xffffffu : 0xffffffu;
            *pixel = 0xff000000u | (color ^ (invert ? 0xffffffu : 0));
        }
    }
}

int bbvideo_render(const bbvideo_dev *b, const bbvideo_mode *m, uint32_t *argb)
{
    if (!b || !m || !argb || !b->vram) return -1;

    const int bpp = bbv_bytes_per_pixel(m->depth);
    if (bpp == 0) return -1;

    for (uint32_t y = 0; y < m->height; y++) {
        for (uint32_t x = 0; x < m->width; x++) {
            uint64_t off = (uint64_t)m->start
                         + (uint64_t)m->pitch * (uint64_t)y
                         + (uint64_t)bpp * (uint64_t)x;
            uint32_t c = 0;

            if (off + (uint64_t)bpp <= b->vram_size) {
                const uint8_t *p = b->vram + off;
                switch (m->depth) {
                case 8:
                    c = 0xff000000u | b->palette[p[0]];
                    break;
                case 15: {
                    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8);
                    uint32_t r = (v >> 10) & 0x1f, g = (v >> 5) & 0x1f, bl = v & 0x1f;
                    c = 0xff000000u | ((r << 3 | r >> 2) << 16)
                                    | ((g << 3 | g >> 2) << 8)
                                    | (bl << 3 | bl >> 2);
                    break;
                }
                case 16: {
                    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8);
                    uint32_t r = (v >> 11) & 0x1f, g = (v >> 5) & 0x3f, bl = v & 0x1f;
                    c = 0xff000000u | ((r << 3 | r >> 2) << 16)
                                    | ((g << 2 | g >> 4) << 8)
                                    | (bl << 3 | bl >> 2);
                    break;
                }
                default:
                    /* 32-bit VRAM pixels are stored as B, G, R, X bytes. */
                    c = 0xff000000u
                      | ((uint32_t)p[2] << 16)
                      | ((uint32_t)p[1] << 8)
                      | (uint32_t)p[0];
                    break;
                }
            }
            argb[(size_t)y * m->width + x] = c;
        }
    }

    bbv_render_cursor(b, m, argb);
    return 0;
}
