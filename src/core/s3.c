/*
 * S3 Vision864 device extensions.
 * Register, aperture and engine behavior based on S3Vision864 and VgaCore
 * from the BeBox emulator. Copyright (c) 2026 The BeBox emulator authors.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "core/s3.h"

#include <string.h>

enum {
    SUBSYSTEM = 0x42e8, DISPLAY_CONTROL = 0x46e8, ADVFUNC = 0x4ae8,
    CUR_Y = 0x82e8, CUR_X = 0x86e8, DEST_Y = 0x8ae8, DEST_X = 0x8ee8,
    ERR_TERM = 0x92e8, MAJOR = 0x96e8, COMMAND = 0x9ae8, SHORT_STROKE = 0x9ee8,
    BG_COLOR = 0xa2e8, FG_COLOR = 0xa6e8, WRITE_MASK = 0xaae8,
    READ_MASK = 0xaee8, COLOR_COMPARE = 0xb2e8, BG_MIX = 0xb6e8, FG_MIX = 0xbae8,
    MULTIFUNC = 0xbee8, PIX_TRANS = 0xe2e8
};

void s3_reset(s3_dev *s)
{
    memset(s, 0, sizeof(*s));
    s->cr[0x2d] = 0x88;
    s->cr[0x2e] = s->cr[0x30] = 0xc0;
    s->cr[0x36] = 0x0e; /* 4 MiB, fast page DRAM, PCI */
    s->cr[0x37] = 0xe5;
    s->cr[0x68] = 0x0f;
    s->engine.write_mask = s->engine.read_mask = UINT32_MAX;
    s->engine.right = s->engine.bottom = 0xfff;
    s->engine.fg_mix = 0x27;
    s->engine.bg_mix = 0x07;
}

static unsigned cursor_stack_next(uint8_t *index)
{
    const unsigned current = *index & 3u;
    *index = (uint8_t)((current + 1) & 3);
    return current;
}

static uint8_t crtc_read(s3_dev *s, const vga_dev *v)
{
    const unsigned reg = v->cr_index;
    if (reg < 0x2d) return v->cr[reg];
    switch (reg) {
    case 0x45:
        s->cursor_fg_index = s->cursor_bg_index = 0;
        break;
    case 0x4a: return s->cursor_fg[cursor_stack_next(&s->cursor_fg_index)];
    case 0x4b: return s->cursor_bg[cursor_stack_next(&s->cursor_bg_index)];
    case 0x59: return (uint8_t)(v->bar0 >> 24);
    case 0x5a: return (uint8_t)((s->cr[reg] & 0x7f) | ((v->bar0 >> 16) & 0x80));
    }
    return s->cr[reg];
}

static void crtc_write(s3_dev *s, vga_dev *v, uint8_t value)
{
    const unsigned reg = v->cr_index;
    if (reg < 0x2d) {
        if (reg > 7 || !(v->cr[0x11] & 0x80))
            v->cr[reg] = value;
        else if (reg == 7)
            v->cr[7] = (uint8_t)((v->cr[7] & 0xef) | (value & 0x10));
        return;
    }
    if (reg == 0x38 || reg == 0x39) {
        s->cr[reg] = value;
        return;
    }
    if (reg <= 0x30 || reg == 0x36 || reg == 0x37) return;
    if (reg < 0x40 ? (s->cr[0x38] & 0xcc) != 0x48 :
                     (s->cr[0x39] & 0xe0) != 0xa0) return;
    switch (reg) {
    case 0x4a: s->cursor_fg[cursor_stack_next(&s->cursor_fg_index)] = value; return;
    case 0x4b: s->cursor_bg[cursor_stack_next(&s->cursor_bg_index)] = value; return;
    case 0x59:
        v->bar0 = ((uint32_t)value << 24) | (v->bar0 & 0x00800000u);
        break;
    case 0x5a:
        v->bar0 = (v->bar0 & 0xff000000u) | ((uint32_t)(value & 0x80) << 16);
        break;
    }
    s->cr[reg] = value;
    if (reg == 0x35 || reg == 0x51)
        s->bank = (uint8_t)((s->cr[0x35] & 0x0f) | ((s->cr[0x51] & 0x0c) << 2));
    else if (reg == 0x6a)
        s->bank = value & 0x7f;
}

static int dac_rs2(const s3_dev *s)
{
    return (s->cr[0x55] & 3) ? (s->cr[0x55] & 1) : (s->cr[0x43] & 2);
}

static uint8_t dac_mask_read(s3_dev *s, const vga_dev *v)
{
    if (dac_rs2(s)) return s->dac_command;
    switch (s->dac_reads++) {
    case 4: return s->dac_command;
    case 5: return 0x84;
    case 6: s->dac_reads = 0; return 0x98;
    default: return v->pal_mask;
    }
}

static unsigned engine_bpp(const s3_dev *s)
{
    return ((s->cr[0x50] >> 4) & 3) + 1u;
}

static uint32_t engine_pitch(const s3_dev *s)
{
    static const uint16_t pixels[] = {0, 1152, 640, 0, 800, 1600, 1280, 0};
    const unsigned select = ((s->cr[0x50] & 0xc0) >> 5) | (s->cr[0x50] & 1);
    const unsigned width = pixels[select];
    return (width ? width : ((s->cr[0x31] & 2) ? 2048u : 1024u)) * engine_bpp(s);
}

static uint32_t pixel_read(const vga_dev *v, uint32_t address, unsigned bytes)
{
    const uint32_t mask = v->vram_size - 1;
    uint32_t result = 0;
    for (unsigned i = 0; i < bytes; ++i)
        result |= (uint32_t)v->vram[(address + i) & mask] << (i * 8);
    return result;
}

static uint32_t engine_pixel_read(const s3_dev *s, const vga_dev *v, int x, int y)
{
    if (!v->vram || !v->vram_size || x < 0 || y < 0) return 0;
    const unsigned bytes = engine_bpp(s);
    return pixel_read(v, (uint32_t)y * engine_pitch(s) + (uint32_t)x * bytes, bytes);
}

static uint32_t raster_op(unsigned mix, uint32_t source, uint32_t dest)
{
    switch (mix & 15) {
    case 0: return ~dest;
    case 1: return 0;
    case 2: return UINT32_MAX;
    case 3: return dest;
    case 4: return ~source;
    case 5: return source ^ dest;
    case 6: return ~(source ^ dest);
    case 7: return source;
    case 8: return ~(source & dest);
    case 9: return ~source | dest;
    case 10: return source | ~dest;
    case 11: return source | dest;
    case 12: return source & dest;
    case 13: return source & ~dest;
    case 14: return ~source & dest;
    default: return ~(source | dest);
    }
}

static void engine_pixel_write(const s3_dev *s, vga_dev *v, int x, int y,
                               uint32_t source, int foreground)
{
    const s3_engine *e = &s->engine;
    if (!v->vram || !v->vram_size || x < 0 || y < 0) return;
    const int inside = x >= e->left && x <= e->right && y >= e->top && y <= e->bottom;
    if (inside == ((e->misc & 0x20) != 0)) return;
    const unsigned mix = foreground ? e->fg_mix : e->bg_mix;
    switch ((mix >> 5) & 3) {
    case 0: source = e->bg; break;
    case 1: source = e->fg; break;
    }
    const unsigned bytes = engine_bpp(s);
    if (e->misc & 0x100) {
        const uint32_t pixel_mask = UINT32_MAX >> (32 - 8 * bytes);
        const int equal = ((source ^ e->compare) & pixel_mask) == 0;
        if (equal != ((e->misc & 0x80) != 0)) return;
    }
    const uint32_t address = (uint32_t)y * engine_pitch(s) + (uint32_t)x * bytes;
    const uint32_t dest = pixel_read(v, address, bytes);
    const uint32_t result = (raster_op(mix, source, dest) & e->write_mask) |
                            (dest & ~e->write_mask);
    for (unsigned i = 0; i < bytes; ++i)
        v->vram[(address + i) & (v->vram_size - 1)] = (uint8_t)(result >> (i * 8));
}

static int signed_field(unsigned value, unsigned sign)
{
    return (int)(value & (sign - 1)) - (int)(value & sign);
}

static int coordinate(unsigned value)
{
    return signed_field(value, 0x800);
}

static void engine_rectangle(s3_dev *s, vga_dev *v, unsigned opcode, unsigned cmd)
{
    s3_engine *e = &s->engine;
    const int dx = (cmd & 0x20) ? 1 : -1;
    const int dy = (cmd & 0x80) ? 1 : -1;
    const int width = (e->major & 0xfff) + 1;
    const int height = (e->minor & 0xfff) + 1;
    const int src_x = coordinate(e->cur_x), src_y = coordinate(e->cur_y);
    const int dst_x = opcode == 2 ? src_x : coordinate(e->dest_x);
    const int dst_y = opcode == 2 ? src_y : coordinate(e->dest_y);
    const int bitmap_mix = ((e->pixel_control >> 6) & 3) == 3;

    if ((cmd & 0x10) && v->vram_size) {
        for (int row = 0; row < height; ++row) {
            const int y = row * dy;
            for (int col = 0; col < width; ++col) {
                const int x = col * dx;
                uint32_t source = 0;
                if (opcode == 6)
                    source = engine_pixel_read(s, v, src_x + x, src_y + y);
                else if (opcode == 7)
                    source = engine_pixel_read(s, v, src_x + (x & 7), src_y + (y & 7));
                engine_pixel_write(s, v, dst_x + x, dst_y + y, source,
                                   !bitmap_mix || (source & e->read_mask));
            }
        }
    }
    e->cur_y = (uint16_t)((src_y + height * dy) & 0xfff);
    if (opcode != 2) e->dest_y = (uint16_t)((dst_y + height * dy) & 0xfff);
}

static const int direction_x[8] = {1, 1, 0, -1, -1, -1, 0, 1};
static const int direction_y[8] = {0, -1, -1, -1, 0, 1, 1, 1};

static void engine_line(s3_dev *s, vga_dev *v, unsigned cmd)
{
    s3_engine *e = &s->engine;
    const int count = (e->major & 0xfff) + 1;
    const unsigned direction = (cmd >> 5) & 7;
    const int dx = (cmd & 0x20) ? 1 : -1, dy = (cmd & 0x80) ? 1 : -1;
    const int axial = signed_field(e->dest_y, 0x2000);
    const int diagonal = signed_field(e->dest_x, 0x2000);
    const int y_major = (cmd & 0x40) != 0;
    int error = signed_field(e->err_term, 0x2000);
    int x = coordinate(e->cur_x), y = coordinate(e->cur_y);
    for (int i = 0; i < count; ++i) {
        if ((cmd & 0x10) && (!(cmd & 4) || i != count - 1))
            engine_pixel_write(s, v, x, y, 0, 1);
        if (i == count - 1) break;
        if (cmd & 8) {
            x += direction_x[direction];
            y += direction_y[direction];
        } else {
            const int step_minor = error >= 0;
            x += (!y_major || step_minor) ? dx : 0;
            y += (y_major || step_minor) ? dy : 0;
            error += step_minor ? diagonal : axial;
        }
    }
    if (!(cmd & 8)) e->err_term = (uint16_t)(error & 0x3fff);
    e->cur_x = (uint16_t)(x & 0xfff);
    e->cur_y = (uint16_t)(y & 0xfff);
}

static void engine_stroke(s3_dev *s, vga_dev *v, uint8_t vector)
{
    s3_engine *e = &s->engine;
    const unsigned direction = vector >> 5;
    int x = coordinate(e->cur_x), y = coordinate(e->cur_y);
    for (unsigned i = 0; i < (vector & 15u); ++i) {
        if (vector & e->command & 0x10) engine_pixel_write(s, v, x, y, 0, 1);
        x += direction_x[direction];
        y += direction_y[direction];
    }
    e->cur_x = (uint16_t)(x & 0xfff);
    e->cur_y = (uint16_t)(y & 0xfff);
}

static void engine_command(s3_dev *s, vga_dev *v)
{
    const s3_engine *e = &s->engine;
    const unsigned cmd = e->command;
    const unsigned opcode = cmd >> 13;
    s->transfer.active = 0;
    if (opcode == 1) {
        engine_line(s, v, cmd);
    } else if (opcode == 2 || opcode == 6 || opcode == 7) {
        if (cmd & 0x100) {
            const int x = coordinate(opcode == 2 ? e->cur_x : e->dest_x);
            const unsigned bus = (cmd >> 9) & 3;
            s->transfer = (s3_transfer){
                .x = x, .y = coordinate(opcode == 2 ? e->cur_y : e->dest_y),
                .start_x = x, .width = (e->major & 0xfff) + 1,
                .height = (e->minor & 0xfff) + 1, .dx = (cmd & 0x20) ? 1 : -1,
                .dy = (cmd & 0x80) ? 1 : -1, .active = 1,
                .mono = ((e->pixel_control >> 6) & 3) == 2,
                .word_bytes = bus == 0 ? 1 : bus == 1 ? 2 : 4
            };
        } else {
            engine_rectangle(s, v, opcode, cmd);
        }
    }
}

static void transfer_pixel(s3_dev *s, vga_dev *v, uint32_t source, int foreground)
{
    s3_transfer *t = &s->transfer;
    s3_engine *e = &s->engine;
    if (e->command & 0x10) {
        const unsigned mix = foreground ? e->fg_mix : e->bg_mix;
        if (((mix >> 5) & 3) == 3) source = engine_pixel_read(s, v, t->x, t->y);
        engine_pixel_write(s, v, t->x, t->y, source, foreground);
    }
    t->x += t->dx;
    if (++t->column != t->width) return;
    t->x = t->start_x;
    t->column = 0;
    t->y += t->dy;
    if (++t->row != t->height) return;
    t->active = 0;
    if ((e->command >> 13) == 2) e->cur_y = (uint16_t)(t->y & 0xfff);
    else e->dest_y = (uint16_t)(t->y & 0xfff);
}

static void transfer_byte(s3_dev *s, vga_dev *v, uint8_t value)
{
    s3_transfer *t = &s->transfer;
    if (!t->active) return;
    t->word |= (uint32_t)value << (t->count * 8);
    if (++t->count != t->word_bytes) return;
    const uint32_t word = t->word;
    t->count = 0;
    t->word = 0;
    const int row = t->row;
    for (unsigned i = 0; i < t->word_bytes && t->active && t->row == row; ++i) {
        const unsigned lane = (t->word_bytes == 1 || (s->engine.command & 0x1000)) ? i : i ^ 1;
        const uint8_t byte = (uint8_t)(word >> (lane * 8));
        if (t->mono) {
            for (unsigned mask = 0x80; mask && t->row == row; mask >>= 1)
                transfer_pixel(s, v, 0, (byte & mask) != 0);
        } else {
            t->pixel |= (uint32_t)byte << (t->pixel_bytes * 8);
            if (++t->pixel_bytes >= engine_bpp(s)) {
                transfer_pixel(s, v, t->pixel, 1);
                t->pixel = 0;
                t->pixel_bytes = 0;
            }
        }
    }
}

static uint16_t *engine_word(s3_engine *e, uint16_t base)
{
    switch (base) {
    case SUBSYSTEM: return &e->subsystem;
    case ADVFUNC: return &e->adv_func;
    case CUR_X: return &e->cur_x;
    case CUR_Y: return &e->cur_y;
    case DEST_X: return &e->dest_x;
    case DEST_Y: return &e->dest_y;
    case ERR_TERM: return &e->err_term;
    case MAJOR: return &e->major;
    case BG_MIX: return &e->bg_mix;
    case FG_MIX: return &e->fg_mix;
    default: return NULL;
    }
}

static int engine_strobe(uint16_t base)
{
    return base == COMMAND || base == SHORT_STROKE || base == MULTIFUNC;
}

static uint32_t *engine_color(s3_engine *e, uint16_t base)
{
    switch (base) {
    case BG_COLOR: return &e->bg;
    case FG_COLOR: return &e->fg;
    case WRITE_MASK: return &e->write_mask;
    case READ_MASK: return &e->read_mask;
    case COLOR_COMPARE: return &e->compare;
    default: return NULL;
    }
}

static void multifunction_write(s3_engine *e, unsigned value)
{
    const uint16_t data = value & 0xfff;
    switch (value >> 12) {
    case 0: e->minor = data; break;
    case 1: e->top = data; break;
    case 2: e->left = data; break;
    case 3: e->bottom = data; break;
    case 4: e->right = data; break;
    case 10: e->pixel_control = data; break;
    case 13: e->misc2 = data; break;
    case 14:
        e->misc = data;
        e->high_half = (data & 0x10) != 0;
        break;
    case 15: e->read_select = data; break;
    }
}

static uint16_t multifunction_read(s3_engine *e)
{
    const unsigned select = e->read_select & 15;
    e->read_select = (uint16_t)((e->read_select & 0xff0) | ((select + 1) & 15));
    switch (select) {
    case 0: return e->minor;
    case 1: return 0x1000 | e->top;
    case 2: return 0x2000 | e->left;
    case 3: return 0x3000 | e->bottom;
    case 4: return 0x4000 | e->right;
    case 5: return 0xa000 | e->pixel_control;
    case 6: return 0xe000 | e->misc;
    case 7: return 0x0400;
    case 8: return 0x0080;
    case 10: return 0xd000 | e->misc2;
    default: return 0;
    }
}

static int engine_read(s3_dev *s, uint16_t port, uint8_t *out)
{
    s3_engine *e = &s->engine;
    const uint16_t wide = port & 0xfffcu;
    const uint16_t base = port & 0xfffeu;
    const unsigned lane = port & 3;
    uint32_t *color = engine_color(e, wide);
    uint16_t *word = engine_word(e, base);
    if (!color && !word && !engine_strobe(base) && wide != PIX_TRANS &&
        base != DISPLAY_CONTROL) return 0;
    *out = 0xff;
    if (!(s->cr[0x40] & 1) && base != ADVFUNC) return 1;
    if (color) {
        if (lane == 0 || (lane == 1 && e->color_port != wide)) {
            const int split = engine_bpp(s) == 4 && !(e->misc & 0x200);
            e->color_read_latch = (uint16_t)(*color >> (split && e->high_half ? 16 : 0));
            e->color_port = wide;
            if (split && lane == 1) e->high_half ^= 1;
        } else if (lane == 1 && engine_bpp(s) == 4 && !(e->misc & 0x200)) {
            e->high_half ^= 1;
        }
        *out = lane < 2 ? (uint8_t)(e->color_read_latch >> (lane * 8)) :
                         (uint8_t)(*color >> (lane * 8));
        if (lane != 0) e->color_port = 0;
        return 1;
    }
    uint16_t value;
    switch (base) {
    case SUBSYSTEM: value = 0x0080; break;
    case COMMAND: value = 0x0400; break;
    case MULTIFUNC:
        if (!(port & 1) || !e->read_pending) e->read_latch = multifunction_read(e);
        e->read_pending = !(port & 1);
        value = e->read_latch;
        break;
    default: value = word ? *word : 0xffff; break;
    }
    *out = (uint8_t)(value >> ((port & 1) * 8));
    return 1;
}

static int engine_write(s3_dev *s, vga_dev *v, uint16_t port, uint8_t value)
{
    s3_engine *e = &s->engine;
    const uint16_t wide = port & 0xfffcu;
    const uint16_t base = port & 0xfffeu;
    const unsigned lane = port & 3;
    uint32_t *color = engine_color(e, wide);
    uint16_t *word = engine_word(e, base);
    const int strobe = engine_strobe(base);
    if (!color && !word && !strobe && wide != PIX_TRANS && base != DISPLAY_CONTROL) return 0;
    if (!(s->cr[0x40] & 1) && base != ADVFUNC && base != DISPLAY_CONTROL) return 1;
    if (wide == PIX_TRANS) {
        transfer_byte(s, v, value);
    } else if (color) {
        const int split = engine_bpp(s) == 4 && !(e->misc & 0x200);
        const unsigned shift = (lane + (split && e->high_half && lane < 2 ? 2 : 0)) * 8;
        *color = (*color & ~(0xffu << shift)) | ((uint32_t)value << shift);
        if (split && lane == 1) e->high_half ^= 1;
    } else if (strobe) {
        if (!(port & 1)) {
            e->pending_port = base;
            e->pending_low = value;
            return 1;
        }
        const uint8_t low = e->pending_port == base ? e->pending_low : 0;
        e->pending_port = 0;
        const uint16_t data = (uint16_t)(low | (value << 8));
        switch (base) {
        case COMMAND:
            e->command = data;
            engine_command(s, v);
            break;
        case SHORT_STROKE:
            e->stroke = data;
            engine_stroke(s, v, low);
            engine_stroke(s, v, value);
            break;
        case MULTIFUNC:
            e->multifunction = data;
            e->read_pending = 0;
            multifunction_write(e, data);
            break;
        }
    } else if (word) {
        const unsigned shift = (port & 1) * 8;
        *word = (uint16_t)((*word & ~(0xffu << shift)) | ((unsigned)value << shift));
        if (base == SUBSYSTEM && (port & 1) && (*word & 0xc000) == 0x8000) {
            s->transfer.active = 0;
            e->pending_port = 0;
        }
    }
    return 1;
}

static int inactive_crtc(const vga_dev *v, uint16_t port)
{
    return ((port >= 0x3b0 && port <= 0x3bf) && (v->misc & 1)) ||
           ((port >= 0x3d0 && port <= 0x3df) && !(v->misc & 1));
}

int s3_io_read(s3_dev *s, vga_dev *v, uint16_t port, uint8_t *out)
{
    if (!s || !v || !out) return 0;
    if (port < 0x3b0 || port > 0x3df) return engine_read(s, port, out);
    *out = 0xff;
    if (inactive_crtc(v, port)) return 1;
    switch (port) {
    case VGA_CRTC_DATA: case VGA_CRTC_DATA2: *out = crtc_read(s, v); break;
    case VGA_ATTR_INDEX: *out = v->ar_index; break;
    case VGA_MISC_OUT: *out = 0x10; break;
    case VGA_STATUS_CGA: *out = s->feature; break;
    case 0x3c3: *out = 1; break;
    case 0x3cc: *out = v->misc; break;
    case VGA_SEQ_DATA: *out = v->sr_index < VGA_SR_COUNT ? v->sr[v->sr_index] : 0; break;
    case VGA_GFX_DATA: *out = v->gr[v->gr_index]; break;
    case VGA_DAC_MASK: *out = dac_mask_read(s, v); break;
    case VGA_DAC_READ:
        s->dac_reads = 0;
        *out = v->dac_read_mode ? 3 : 0;
        break;
    case VGA_DAC_WRITE:
        s->dac_reads = 0;
        *out = v->dac_write;
        break;
    case VGA_DAC_DATA:
        s->dac_reads = 0;
        *out = v->palette[v->dac_read][v->dac_component];
        if (!(s->dac_command & 2)) *out &= 0x3f;
        if (++v->dac_component == 3) {
            v->dac_component = 0;
            ++v->dac_read;
        }
        break;
    default: vga_io_read(v, port, out); break;
    }
    return 1;
}

int s3_io_write(s3_dev *s, vga_dev *v, uint16_t port, uint8_t value)
{
    if (!s || !v) return 0;
    if (port < 0x3b0 || port > 0x3df) return engine_write(s, v, port, value);
    if (inactive_crtc(v, port)) return 1;
    switch (port) {
    case VGA_CRTC_INDEX: case VGA_CRTC_INDEX2: v->cr_index = value; break;
    case VGA_CRTC_DATA: case VGA_CRTC_DATA2: crtc_write(s, v, value); break;
    case VGA_STATUS_MONO: case VGA_STATUS_COLOR: s->feature = value; break;
    case VGA_ATTR_DATA: break;
    case VGA_SEQ_DATA:
        if (v->sr_index < VGA_SR_COUNT) v->sr[v->sr_index] = value;
        break;
    case VGA_GFX_DATA: v->gr[v->gr_index] = value; break;
    case VGA_DAC_MASK:
        if (dac_rs2(s) || s->dac_reads == 4) s->dac_command = value;
        else v->pal_mask = value;
        s->dac_reads = 0;
        break;
    case VGA_DAC_READ: case VGA_DAC_WRITE:
        s->dac_reads = 0;
        vga_io_write(v, port, value);
        break;
    case VGA_DAC_DATA:
        s->dac_reads = 0;
        v->palette[v->dac_write][v->dac_component] = (s->dac_command & 2) ? value : value & 0x3f;
        if (++v->dac_component == 3) {
            v->dac_component = 0;
            ++v->dac_write;
        }
        break;
    default: vga_io_write(v, port, value); break;
    }
    return 1;
}

static uint32_t linear_size(const s3_dev *s)
{
    static const uint32_t sizes[] = {0, 0x100000, 0x200000, S3_BAR_SIZE};
    return (s->cr[0x58] & 0x10) || (s->engine.adv_func & 0x10) ?
           sizes[s->cr[0x58] & 3] : 0;
}

static int mmio_enabled(const s3_dev *s)
{
    return (s->cr[0x53] & 0x10) || (s->engine.adv_func & 0x20);
}

/* Report a VGA address relative to the selected GR6 window. */
static int legacy_window(const vga_dev *v, uint32_t *offset)
{
    static const uint32_t bases[] = {0, 0, 0x10000, 0x18000};
    static const uint32_t sizes[] = {0x20000, 0x10000, 0x8000, 0x8000};
    const unsigned map = (v->gr[6] >> 2) & 3;
    if (*offset < bases[map] || *offset >= bases[map] + sizes[map]) return 0;
    *offset -= bases[map];
    return 1;
}

static uint8_t legacy_read(s3_dev *s, const vga_dev *v, uint32_t offset, uint32_t bank)
{
    const uint32_t mask = v->vram_size - 1;
    if (!legacy_window(v, &offset)) return 0xff;
    if (v->sr[4] & 8) return v->vram[(offset + bank) & mask];
    if (v->gr[5] & 0x10) {
        const unsigned plane = (v->gr[4] & 2) | (offset & 1);
        return v->vram[(((offset & ~1u) * 2 | plane) + bank * 4) & mask];
    }
    const uint32_t addr = ((offset + bank) * 4) & mask;
    for (unsigned plane = 0; plane < 4; ++plane)
        s->latch[plane] = v->vram[(addr + plane) & mask];
    if (!(v->gr[5] & 8)) return s->latch[v->gr[4] & 3];
    uint8_t matches = 0xff;
    for (unsigned plane = 0; plane < 4; ++plane) {
        const unsigned bit = 1u << plane;
        if (v->gr[7] & bit)
            matches &= (v->gr[2] & bit) ? s->latch[plane] : (uint8_t)~s->latch[plane];
    }
    return matches;
}

static void legacy_write(const s3_dev *s, vga_dev *v, uint32_t offset,
                         uint32_t bank, uint8_t value)
{
    if (!legacy_window(v, &offset)) return;
    const uint32_t mask = v->vram_size - 1;
    const unsigned planes = v->sr[2];
    if (v->sr[4] & 8) {
        const uint32_t addr = (offset + bank) & mask;
        if (planes & (1u << (addr & 3))) v->vram[addr] = value;
        return;
    }
    if (v->gr[5] & 0x10) {
        const uint32_t addr = (offset & ~1u) * 2 + bank * 4;
        for (unsigned plane = offset & 1; plane < 4; plane += 2)
            if (planes & (1u << plane)) v->vram[(addr + plane) & mask] = value;
        return;
    }
    const unsigned mode = v->gr[5] & 3;
    const unsigned rotate = v->gr[3] & 7;
    const uint8_t rotated = (uint8_t)((value >> rotate) | (value << (8 - rotate)));
    const uint8_t bitmask = (mode == 3) ? (v->gr[8] & rotated) : v->gr[8];
    const uint32_t addr = ((offset + bank) * 4) & mask;
    for (unsigned plane = 0; plane < 4; ++plane) {
        const unsigned bit = 1u << plane;
        if (!(planes & bit)) continue;
        uint8_t result = s->latch[plane];
        if (mode != 1) {
            if (mode == 0 && !(v->gr[1] & bit)) result = rotated;
            else result = ((mode == 2 ? value : v->gr[0]) & bit) ? 0xff : 0;
            switch ((v->gr[3] >> 3) & 3) {
            case 1: result &= s->latch[plane]; break;
            case 2: result |= s->latch[plane]; break;
            case 3: result ^= s->latch[plane]; break;
            }
            result = (result & bitmask) | (s->latch[plane] & (uint8_t)~bitmask);
        }
        v->vram[(addr + plane) & mask] = result;
    }
}

int s3_vram_read(s3_dev *s, vga_dev *v, uint32_t offset, int linear, uint8_t *out)
{
    if (offset >= (linear ? S3_BAR_SIZE : VGA_A0000_SIZE)) return 0;
    ++v->vram_reads;
    *out = 0xff;
    if (!linear && offset < 0x10000 && mmio_enabled(s)) {
        if (offset < 0x8000) *out = 0;
        else engine_read(s, (uint16_t)offset, out);
        return 1;
    }
    if (!v->vram || !v->vram_size) return 1;
    const uint32_t bank = (s->cr[0x31] & 1) ? (uint32_t)s->bank << 16 : 0;
    if (linear) {
        if (offset < linear_size(s)) *out = v->vram[offset & (v->vram_size - 1)];
    } else if (s->cr[0x31] & 8) {
        if (offset < 0x10000) *out = v->vram[(offset + bank) & (v->vram_size - 1)];
    } else {
        *out = legacy_read(s, v, offset, bank);
    }
    return 1;
}

int s3_vram_write(s3_dev *s, vga_dev *v, uint32_t offset, int linear, uint8_t value)
{
    if (offset >= (linear ? S3_BAR_SIZE : VGA_A0000_SIZE)) return 0;
    ++v->vram_writes;
    if (!linear && offset < 0x10000 && mmio_enabled(s)) {
        if (offset < 0x8000) transfer_byte(s, v, value);
        else engine_write(s, v, (uint16_t)offset, value);
        return 1;
    }
    if (!v->vram || !v->vram_size) return 1;
    const uint32_t bank = (s->cr[0x31] & 1) ? (uint32_t)s->bank << 16 : 0;
    if (linear) {
        if (offset < linear_size(s)) v->vram[offset & (v->vram_size - 1)] = value;
    } else if (s->cr[0x31] & 8) {
        if (offset < 0x10000) v->vram[(offset + bank) & (v->vram_size - 1)] = value;
    } else {
        legacy_write(s, v, offset, bank, value);
    }
    return 1;
}

static int enhanced_mode(const s3_dev *s)
{
    return (s->engine.adv_func & 1) || (s->cr[0x3a] & 0x10);
}

static unsigned horizontal_factor(const s3_dev *s)
{
    switch (s->cr[0x67] >> 4) {
    case 3: case 5: return 2;
    case 7: case 13: return 4;
    }
    switch (s->dac_command >> 4) {
    case 1: case 3: case 6: return 2;
    case 5: return 4;
    default: return 1;
    }
}

int s3_mode_of(const s3_dev *s, const vga_dev *v, vga_mode *out)
{
    const uint8_t *cr = v->cr;
    unsigned chars = cr[1];
    unsigned lines = cr[0x12] | ((cr[7] & 2u) << 7) | ((cr[7] & 0x40u) << 3);
    const unsigned repeat = ((cr[9] & 31u) + 1) * ((cr[9] & 0x80) ? 2 : 1);
    uint32_t start = ((uint32_t)cr[0x0c] << 8) | cr[0x0d];
    unsigned stride = cr[0x13], width, height, bpp;

    if (enhanced_mode(s)) {
        chars |= (s->cr[0x5d] & 2u) << 7;
        lines |= (s->cr[0x5e] & 2u) << 9;
        width = (chars + 1) * ((s->cr[0x43] & 0x80) ? 16u : 8u) / horizontal_factor(s);
        height = (lines + 1) / repeat;
        unsigned high_start = s->cr[0x69] & 31;
        if (!high_start) high_start = ((s->cr[0x31] >> 4) & 3) | ((s->cr[0x51] & 3) << 2);
        start = (start | (high_start << 16)) * 4;
        stride |= (s->cr[0x51] & 0x30) ? ((s->cr[0x51] & 0x30u) << 4) :
                                         ((s->cr[0x43] & 4u) << 6);
        stride *= 8;
        switch (s->dac_command >> 4) {
        case 1: bpp = 15; break;
        case 3: case 6: bpp = 16; break;
        case 5: bpp = 32; break;
        default: bpp = 8; break;
        }
    } else if (!(v->gr[6] & 1)) {
        width = (chars + 1) * ((v->sr[1] & 1) ? 8u : 9u);
        height = lines + 1;
        stride *= 2;
        bpp = 0; /* VGA text */
    } else {
        const unsigned unit = (cr[0x14] & 0x40) ? 4 : (cr[0x17] & 0x40) ? 1 : 2;
        width = (chars + 1) * 8;
        height = (lines + 1) / repeat;
        stride *= 2 * unit;
        bpp = (v->gr[5] & 0x40) ? 8 : 4;
        if (bpp == 8) start *= unit;
    }

    if (!width || !height || width > 2048 || height > 2048) return -1;
    *out = (vga_mode){.width = (uint16_t)width, .height = (uint16_t)height,
                      .stride = (uint16_t)stride, .bpp = (uint8_t)bpp, .start = start};
    return 0;
}

static uint32_t palette_color(const s3_dev *s, const vga_dev *v, unsigned index)
{
    const uint8_t *rgb = v->palette[index];
    uint32_t color = 0xff;
    for (unsigned i = 0; i < 3; ++i) {
        const unsigned c = rgb[i] & 0x3f;
        color = (color << 8) | ((s->dac_command & 2) ? rgb[i] : ((c << 2) | (c >> 4)));
    }
    return color;
}

static uint32_t rgb_color(uint32_t value, unsigned bpp)
{
    if (bpp != 15 && bpp != 16) return 0xff000000u | (value & 0xffffffu);
    const unsigned r = (value >> (bpp - 5)) & 31;
    const unsigned g = (value >> 5) & (bpp == 16 ? 63u : 31u);
    const unsigned b = value & 31;
    const unsigned g8 = bpp == 16 ? ((g << 2) | (g >> 4)) : ((g << 3) | (g >> 2));
    return 0xff000000u | (((r << 3) | (r >> 2)) << 16) | (g8 << 8) | ((b << 3) | (b >> 2));
}

static uint8_t attribute_color(const vga_dev *v, unsigned index)
{
    const uint8_t value = v->ar[index] & 0x3f;
    const unsigned color_select = v->ar[0x14];
    return (uint8_t)((v->ar[0x10] & 0x80) ?
                     (value & 15u) | ((color_select & 15u) << 4) :
                     value | ((color_select & 12u) << 4));
}

static void render_text(const s3_dev *s, const vga_dev *v, const vga_mode *mode,
                        uint32_t *frame)
{
    const unsigned char_width = (v->sr[1] & 1) ? 8 : 9;
    const unsigned char_height = (v->cr[9] & 31) + 1;
    const unsigned map = v->sr[3];
    const unsigned font_a = (((map >> 2) & 3) | ((map >> 3) & 4)) * 0x4000u;
    const unsigned font_b = ((map & 3) | ((map >> 2) & 4)) * 0x4000u;
    const unsigned mask = v->vram_size - 1;
    const unsigned cursor = ((unsigned)v->cr[0x0e] << 8) | v->cr[0x0f];
    const int blink = (v->retrace_clocks >> 22) & 1;
    uint32_t colors[16];
    for (unsigned i = 0; i < 16; ++i)
        colors[i] = palette_color(s, v, attribute_color(v, i) & v->pal_mask);
    for (unsigned y = 0; y < mode->height; ++y) {
        const unsigned row = y / char_height;
        const unsigned line = y % char_height;
        for (unsigned x = 0; x < mode->width; x += char_width) {
            const unsigned cell = mode->start + row * (mode->stride / 2) + x / char_width;
            const unsigned code = v->vram[(cell * 4) & mask];
            const unsigned attr = v->vram[(cell * 4 + 1) & mask];
            const unsigned font = (attr & 8) ? font_a : font_b;
            const unsigned bits = v->vram[((font + code * 32 + line) * 4 + 2) & mask];
            const unsigned bg = (attr >> 4) & ((v->ar[0x10] & 8) ? 7u : 15u);
            const unsigned fg = (v->ar[0x10] & 8) && (attr & 0x80) && blink ? bg : attr & 15;
            const int cursor_line = cursor == cell && blink && !(v->cr[0x0a] & 0x20) &&
                                    line >= (v->cr[0x0a] & 31u) && line <= (v->cr[0x0b] & 31u);
            for (unsigned col = 0; col < char_width && x + col < mode->width; ++col) {
                const int on = col < 8 ? (bits & (0x80u >> col)) != 0 :
                                         code >= 0xc0 && code <= 0xdf && (bits & 1);
                frame[(size_t)y * mode->width + x + col] = colors[on || cursor_line ? fg : bg];
            }
        }
    }
}

static void render_cursor(const s3_dev *s, const vga_dev *v, const vga_mode *mode,
                          uint32_t *frame)
{
    const uint8_t *cr = s->cr;
    if (!(cr[0x45] & 1)) return;
    const unsigned units = horizontal_factor(s) > 1 ? 2 : 1;
    const unsigned x = ((cr[0x46] & 7u) << 8) | cr[0x47];
    const unsigned y = ((cr[0x48] & 7u) << 8) | cr[0x49];
    const unsigned left = cr[0x4e] & 63, top = cr[0x4f] & 63;
    const uint32_t start = (((cr[0x4c] & 31u) << 8) | cr[0x4d]) * 1024;
    const uint32_t mask = v->vram_size - 1;
    const uint8_t *colors[2] = {s->cursor_bg, s->cursor_fg};
    uint32_t argb[2];
    for (unsigned i = 0; i < 2; ++i) {
        const uint8_t *c = colors[i];
        argb[i] = mode->bpp >= 15 ? rgb_color(c[0] | ((uint32_t)c[1] << 8) |
                                             ((uint32_t)c[2] << 16), mode->bpp) :
                                     palette_color(s, v, c[0]);
    }
    for (unsigned row = top; row < 64 && y + row - top < mode->height; ++row) {
        uint32_t *line = frame + (size_t)(y + row - top) * mode->width;
        for (unsigned col = left; col < 64; ++col) {
            const unsigned position = x + col - left;
            if (position % units) continue;
            const unsigned pixel = position / units;
            if (pixel >= mode->width) break;
            const uint32_t addr = start + row * 16 + (col / 16) * 4 + (col & 15) / 8;
            const unsigned bit = 0x80u >> (col & 7);
            const int a = (v->vram[addr & mask] & bit) != 0;
            const int b = (v->vram[(addr + 2) & mask] & bit) != 0;
            if (cr[0x55] & 0x10) {
                if (a) line[pixel] = argb[b];
            } else if (!a) {
                line[pixel] = argb[b];
            } else if (b) {
                line[pixel] ^= 0xffffffu;
            }
        }
    }
}

int s3_render(const s3_dev *s, const vga_dev *v, const vga_mode *mode, uint32_t *argb)
{
    if (!v->vram || !v->vram_size || !argb || !mode || !mode->width || !mode->height ||
        mode->width > 2048 || mode->height > 2048) return -1;
    if (mode->bpp == 0) {
        render_text(s, v, mode, argb);
    } else {
        const int doubled = mode->bpp == 8 && !enhanced_mode(s);
        const unsigned bytes = (mode->bpp + 7u) / 8;
        if (mode->bpp != 4 && mode->bpp != 8 && mode->bpp != 15 &&
            mode->bpp != 16 && mode->bpp != 24 && mode->bpp != 32) return -1;
        const uint64_t extent = mode->start + (uint64_t)(mode->height - 1) * mode->stride +
                                mode->width * bytes;
        if (mode->bpp >= 15 && extent <= v->vram_size && !(v->sr[0x12] & 1)) {
            vga_render(v, mode, argb);
        } else {
            const uint32_t mask = v->vram_size - 1;
            uint32_t palette[256];
            if (mode->bpp <= 8)
                for (unsigned i = 0; i < 256; ++i)
                    palette[i] = palette_color(s, v, i & v->pal_mask);
            for (unsigned y = 0; y < mode->height; ++y) {
                const uint32_t row = mode->start + y * (uint32_t)mode->stride;
                uint32_t *dest = argb + (size_t)y * mode->width;
                for (unsigned x = 0; x < mode->width; ++x) {
                    if (mode->bpp == 4) {
                        const uint32_t addr = (row + x / 8) * 4;
                        const unsigned bit = 7 - (x & 7);
                        unsigned index = 0;
                        for (unsigned p = 0; p < 4; ++p)
                            index |= ((v->vram[(addr + p) & mask] >> bit) & 1u) << p;
                        dest[x] = palette[attribute_color(v, index & v->ar[0x12] & 15)];
                    } else if (mode->bpp == 8) {
                        dest[x] = palette[v->vram[(row + (doubled ? x / 2 : x)) & mask]];
                    } else {
                        dest[x] = rgb_color(pixel_read(v, row + x * bytes, bytes), mode->bpp);
                    }
                }
            }
        }
    }
    render_cursor(s, v, mode, argb);
    return 0;
}
