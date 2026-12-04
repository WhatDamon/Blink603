#include "core/vga.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int vga_claims(uint16_t port)
{
    switch (port) {
    case VGA_CRTC_INDEX: case VGA_CRTC_INDEX2:
    case VGA_CRTC_DATA:  case VGA_CRTC_DATA2:
    case VGA_STATUS_MONO: case VGA_STATUS_CGA: case VGA_STATUS_COLOR:
    case VGA_ATTR_INDEX: case VGA_ATTR_DATA:
    case VGA_MISC_OUT:
    case VGA_SEQ_INDEX: case VGA_SEQ_DATA:
    case VGA_DAC_MASK: case VGA_DAC_READ: case VGA_DAC_WRITE: case VGA_DAC_DATA:
    case VGA_GFX_INDEX: case VGA_GFX_DATA:
        return 1;
    default:
        return 0;
    }
}

void vga_reset(vga_dev *v)
{
    /* Preserve the backing store of an initialized or zeroed device. */
    uint8_t *vram = NULL;
    uint32_t vsz = 0;
    uint32_t reads = 0;
    uint32_t writes = 0;
    if (v->vram && v->vram_size == VGA_VRAM_SIZE) {
        vram   = v->vram;
        vsz    = v->vram_size;
        reads  = v->vram_reads;
        writes = v->vram_writes;
    }

    memset(v, 0, sizeof(*v));

    v->vram      = vram;
    v->vram_size = vsz;
    v->vram_reads  = reads;
    v->vram_writes = writes;

    /* Cirrus register defaults at reset. */
    v->sr[6]  = 0x0f;
    v->sr[15] = 0x98;
    v->sr[21] = 0x03;
    v->sr[23] = 0x20;
    v->sr[31] = 0x22;

    v->cr[39] = 0xa8;
    v->gr[6]  = 0x05;

    v->pal_mask = 0xff;
    v->misc = 0x01;
    /* VRAM BAR0 and I/O/memory decoding start disabled until guest PCI setup. */
    v->bar0    = 0x00000000u;
    v->pci_cmd = 0x0000u;

    /* Initial monochrome/color status reads are 0xff and 0x09. */
    v->status_mono  = 0xff;
    v->status_color = 0;

    if (v->vram) memset(v->vram, 0, v->vram_size);
}

int vga_alloc_vram(vga_dev *v)
{
    /* Reuse VRAM only when the allocation has the expected size. */
    if (v->vram && v->vram_size == VGA_VRAM_SIZE) return 0;
    if (v->vram) { free(v->vram); v->vram = NULL; v->vram_size = 0; }
    v->vram = calloc(1, VGA_VRAM_SIZE);
    if (!v->vram) return -1;
    v->vram_size = VGA_VRAM_SIZE;
    return 0;
}

void vga_free(vga_dev *v)
{
    free(v->vram);
    v->vram = NULL;
    v->vram_size = 0;
}

static uint8_t *dac_entry(vga_dev *v, uint8_t index)
{
    if ((v->sr[0x12] & 2) && (index == 0 || index == 15 || index == 255))
        return v->cursor_palette[index & 15];
    return v->palette[index];
}

static uint8_t blt_rop(uint8_t op, uint8_t src, uint8_t dst)
{
    switch (op) {
    case 0x00: return 0;
    case 0x05: return src & dst;
    case 0x06: return dst;
    case 0x09: return src & ~dst;
    case 0x0b: return (uint8_t)~dst;
    case 0x0e: return 0xff;
    case 0x50: return ~src & dst;
    case 0x59: return src ^ dst;
    case 0x6d: return src | dst;
    case 0x90: return (uint8_t)~(src & dst);
    case 0x95: return (uint8_t)~(src ^ dst);
    case 0xad: return src | ~dst;
    case 0xd0: return (uint8_t)~src;
    case 0xd6: return ~src | dst;
    case 0xda: return (uint8_t)~(src | dst);
    default: return src;
    }
}

static const unsigned blt_fg[] = {1, 0x11, 0x13, 0x15};
static const unsigned blt_bg[] = {0, 0x10, 0x12, 0x14};

static unsigned host_blt_row_size(unsigned width, unsigned mode)
{
    const unsigned pixel_bytes = ((mode >> 4) & 3u) + 1;
    const unsigned bytes = mode & 0x80 ? (width / pixel_bytes + 7) / 8 : width;
    return (bytes + 3) & ~3u;
}

int vga_host_blt_valid(const vga_host_blt *blt)
{
    if (!blt->rows) return 1;
    return blt->rows <= 2048 && blt->pitch <= 8191 && blt->width <= 8192 &&
           (blt->mode & 4) && blt->cursor < blt->row_size &&
           blt->row_size <= sizeof blt->source &&
           blt->row_size == host_blt_row_size(blt->width, blt->mode);
}

static void vga_blt_finish(vga_dev *v)
{
    v->host_blt.rows = v->host_blt.cursor = 0;
    v->gr[0x31] &= (uint8_t)~3u;
}

static void vga_blt_color_row(vga_dev *v, const uint8_t *source, uint32_t dest,
                              unsigned width, uint8_t mode, uint8_t rop)
{
    const uint32_t mask = v->vram_size - 1;
    const int transparent = (mode & 8) != 0;
    const unsigned unit = transparent ? ((mode >> 4) & 3u) + 1 : 1;
    for (unsigned x = 0; x + unit <= width; x += unit) {
        if (transparent && source[x] == v->gr[0x34] &&
            (unit == 1 || source[x + 1] == v->gr[0x35])) continue;
        for (unsigned byte = 0; byte < unit; ++byte) {
            const uint32_t address = (dest + x + byte) & mask;
            v->vram[address] = blt_rop(rop, source[x + byte], v->vram[address]);
        }
    }
}

static void vga_blt_upload_byte(vga_dev *v, uint32_t offset, uint8_t value)
{
    vga_host_blt *blt = &v->host_blt;
    blt->source[(blt->cursor & ~3u) | (offset & 3u)] = value;
    if (++blt->cursor < blt->row_size) return;
    const unsigned pixel_bytes = ((blt->mode >> 4) & 3u) + 1;
    const uint32_t mask = v->vram_size - 1;
    if (blt->mode & 0x80) {
        for (unsigned x = 0; x < blt->width / pixel_bytes; ++x) {
            unsigned bits = blt->source[x / 8];
            if (v->gr[0x33] & 2) bits ^= 0xff;
            const int foreground = (bits & (0x80u >> (x & 7))) != 0;
            if (!foreground && (blt->mode & 8)) continue;
            const unsigned *colors = foreground ? blt_fg : blt_bg;
            for (unsigned byte = 0; byte < pixel_bytes; ++byte) {
                const uint32_t address = (blt->dest + x * pixel_bytes + byte) & mask;
                v->vram[address] = blt_rop(blt->rop, v->gr[colors[byte]], v->vram[address]);
            }
        }
    } else {
        vga_blt_color_row(v, blt->source, blt->dest, blt->width, blt->mode, blt->rop);
    }
    blt->dest = (blt->dest + blt->pitch) & mask;
    blt->cursor = 0;
    if (!--blt->rows) vga_blt_finish(v);
}

static void vga_bitblt(vga_dev *v)
{
    const uint8_t *g = v->gr;
    const unsigned mode = g[0x30];
    if (!v->vram || !v->vram_size) return;
    const unsigned width = (g[0x20] | ((g[0x21] & 31u) << 8)) + 1;
    const unsigned height = (g[0x22] | ((g[0x23] & 7u) << 8)) + 1;
    const unsigned pixel_bytes = ((mode >> 4) & 3u) + 1;
    const uint32_t dst_pitch = g[0x24] | ((g[0x25] & 31u) << 8);
    const uint32_t src_pitch = g[0x26] | ((g[0x27] & 31u) << 8);
    const uint32_t dst = g[0x28] | ((uint32_t)g[0x29] << 8) | ((g[0x2a] & 63u) << 16);
    const uint32_t src = g[0x2c] | ((uint32_t)g[0x2d] << 8) | ((g[0x2e] & 63u) << 16);
    const uint32_t mask = v->vram_size - 1;
    const int pattern = (mode & 0x40) != 0;
    if (mode & 4) {
        const unsigned row_size = host_blt_row_size(width, mode);
        if (!row_size) return;
        vga_host_blt *blt = &v->host_blt;
        blt->dest = dst;
        blt->pitch = (uint16_t)dst_pitch;
        blt->width = (uint16_t)width;
        blt->rows = (uint16_t)height;
        blt->row_size = (uint16_t)row_size;
        blt->cursor = 0;
        blt->mode = (uint8_t)mode;
        blt->rop = g[0x32];
        v->gr[0x31] |= 1;
        return;
    }
    if (mode & 0x80) {
        const unsigned pixels = width / pixel_bytes;
        const unsigned row_bytes = (pixels + 7) / 8;
        const int solid = (g[0x33] & 4) != 0;
        uint8_t tile[8];
        if (pattern && !solid)
            for (unsigned row = 0; row < 8; ++row)
                tile[row] = v->vram[((src & ~7u) + row) & mask];
        for (unsigned y = 0; y < height; y++) {
            for (unsigned x = 0; x < pixels; x++) {
                int foreground = 1;
                if (!solid) {
                    unsigned bits = pattern ? tile[(src + y) & 7] :
                        v->vram[(src + y * row_bytes + x / 8) & mask];
                    if (g[0x33] & 2) bits ^= 0xff;
                    foreground = (bits & (0x80u >> (x & 7))) != 0;
                }
                if (!foreground && (mode & 8)) continue;
                for (unsigned byte = 0; byte < pixel_bytes; byte++) {
                    const uint32_t address = (dst + y * dst_pitch + x * pixel_bytes + byte) & mask;
                    const uint8_t color = g[foreground ? blt_fg[byte] : blt_bg[byte]];
                    v->vram[address] = blt_rop(g[0x32], color, v->vram[address]);
                }
            }
        }
    } else if (pattern) {
        /* The low source bits choose the first of eight rows. A 24-bit
         * tile has 24 color bytes per row stored at a 32-byte pitch. */
        const unsigned tile_width = pixel_bytes * 8;
        const unsigned tile_pitch = pixel_bytes == 3 ? 32 : tile_width;
        for (unsigned y = 0; y < height; ++y) {
            const uint32_t row = (src & ~7u) + ((src + y) & 7) * tile_pitch;
            for (unsigned x = 0; x < width; ++x) {
                const uint32_t address = (dst + y * dst_pitch + x) & mask;
                const uint8_t color = v->vram[(row + x % tile_width) & mask];
                v->vram[address] = blt_rop(g[0x32], color, v->vram[address]);
            }
        }
    } else if (mode & 1) {
        for (unsigned y = 0; y < height; y++) {
            for (unsigned x = 0; x < width; x++) {
                const uint32_t s = y * src_pitch + x, d = y * dst_pitch + x;
                const uint32_t address = (dst - d) & mask;
                const uint8_t color = v->vram[(src - s) & mask];
                v->vram[address] = blt_rop(g[0x32], color, v->vram[address]);
            }
        }
    } else {
        /* Stage each row so forward copies within a row may overlap. */
        uint8_t source[VGA_BLT_ROW_MAX];
        for (unsigned y = 0; y < height; ++y) {
            const uint32_t row = (src + y * src_pitch) & mask;
            const unsigned available = v->vram_size - row;
            const unsigned first = width < available ? width : available;
            memcpy(source, v->vram + row, first);
            if (first != width) memcpy(source + first, v->vram, width - first);
            vga_blt_color_row(v, source, dst + y * dst_pitch, width, (uint8_t)mode, g[0x32]);
        }
    }
}

/* The high bits of the sequencer index supply the low coordinate bits. */
static unsigned vga_seq_register(uint8_t index)
{
    const unsigned base = index & 0x1f;
    return base == 0x10 || base == 0x11 ? base : index;
}

int vga_io_write(vga_dev *v, uint16_t port, uint8_t val)
{
    switch (port) {
    case VGA_CRTC_INDEX2:
        v->cr_index = val;
        return 1;

    case VGA_CRTC_DATA2:
        /* Ignore CRTC writes to indices 0x24-0x27. */
        if (v->cr_index == 0x27 || v->cr_index == 0x24 ||
            v->cr_index == 0x25 || v->cr_index == 0x26) {
            return 1;
        }
        if (v->cr_index == 7) {
            /* With SR7 bit 7 set, only CRTC register 7 bit 4 is writable here. */
            if (v->sr[7] & 0x80) {
                v->cr[7] = (uint8_t)(v->cr[7] ^ ((v->cr[7] ^ val) & 0x10u));
                return 1;
            }
        }
        if (v->cr_index < VGA_CR_COUNT) v->cr[v->cr_index] = val;
        return 1;

    case VGA_CRTC_INDEX:
    case VGA_CRTC_DATA:
        /* Monochrome CRTC writes are ignored by this model. */
        return 1;

    case VGA_ATTR_INDEX:
    case VGA_ATTR_DATA:
        /* The attribute controller flip-flop alternates index and data writes. */
        if (!v->ar_flip) {
            v->ar_flip  = 1;
            v->ar_index = val & 0x3fu;
        } else {
            if ((v->ar_index & 0x1fu) < VGA_AR_COUNT)
                v->ar[(v->ar_index & 0x1fu)] = val;
            v->ar_flip ^= 1;
        }
        return 1;

    case VGA_MISC_OUT:
        v->misc = val;
        return 1;

    case VGA_SEQ_INDEX:
        v->sr_index = val;
        return 1;

    case VGA_SEQ_DATA: {
        if (v->sr_index == 6) {
            /* The extension lock accepts 0x12 under mask 0x17 and reads as 0x0f
             * otherwise. */
            v->sr[6] = (uint8_t)((((val & 0x17u) != 0x12u) ? 0xfdu : 0u) + 0x12u);
            return 1;
        }
        const unsigned reg = vga_seq_register(v->sr_index);
        if (reg == 0x10) v->cursor_x_low = v->sr_index >> 5;
        if (reg == 0x11) v->cursor_y_low = v->sr_index >> 5;
        if (reg < VGA_SR_COUNT) v->sr[reg] = val;
        return 1;
    }

    case VGA_GFX_INDEX:
        v->gr_index = val;
        return 1;

    case VGA_GFX_DATA:
        v->gr[v->gr_index] = val;
        if (v->gr_index == 0x31) {
            if (val & 4) vga_blt_finish(v);
            else if (val & 2) {
                v->host_blt.rows = 0;
                vga_bitblt(v);
                if (!v->host_blt.rows) vga_blt_finish(v);
            }
        }
        return 1;

    case VGA_DAC_MASK:
        if (v->dac_mask_reads == 4) v->hidden_dac = val;
        else v->pal_mask = val;
        v->dac_mask_reads = 0;
        return 1;

    case VGA_DAC_READ:
        v->dac_mask_reads = 0;
        v->dac_read = val;
        v->dac_component = 0;
        v->dac_read_mode = 1;
        return 1;

    case VGA_DAC_WRITE:
        v->dac_mask_reads = 0;
        v->dac_write = val;
        v->dac_component = 0;
        v->dac_read_mode = 0;
        return 1;

    case VGA_DAC_DATA:
        v->dac_mask_reads = 0;
        v->dac_staging[v->dac_component++] = val & 0x3f;
        if (v->dac_component == 3) {
            memcpy(dac_entry(v, v->dac_write++), v->dac_staging, 3);
            v->dac_component = 0;
        }
        return 1;

    case VGA_STATUS_MONO:
    case VGA_STATUS_CGA:
    case VGA_STATUS_COLOR:
        return 1;

    default:
        return 0;
    }
}

typedef struct {
    unsigned line_characters, frame_lines;
    unsigned horizontal_start, horizontal_end;
    unsigned vertical_start, vertical_end;
    unsigned sync_start, sync_end;
    unsigned dot_hz, character_dots, scanline_divisor;
} vga_timing;

static unsigned vga_video_clock(const vga_dev *v)
{
    const unsigned clock = (v->misc >> 2) & 3u;
    unsigned numerator = v->sr[0x0b + clock] & 127u;
    unsigned divider = v->sr[0x1b + clock];
    const unsigned denominator_mask = clock == 0 && (divider & 128u) ? 63u : 31u;
    unsigned denominator = (divider >> 1) & denominator_mask;

    if (v->sr[0x1f] & 0x40) {
        /* MCLK can bypass the VCLK synthesizer. Its step is 14.31818 MHz / 8. */
        numerator = v->sr[0x1f] & 63u;
        denominator = 8;
        divider = v->sr[0x1e];
    } else if (!numerator || !denominator) {
        static const uint8_t reset_n[] = {102, 91, 69, 126};
        static const uint8_t reset_d[] = {0x3b, 0x2f, 0x30, 0x33};
        numerator = reset_n[clock];
        divider = reset_d[clock];
        denominator = divider >> 1;
    }

    return (14318180u * numerator) / (denominator << (divider & 1u));
}

static unsigned vga_timing_frame(const vga_dev *v, unsigned clock_hz, vga_timing *t)
{
    const uint8_t *cr = v->cr;
    if (!(cr[0x17] & 0x80) || !clock_hz) return 0;

    /* CR7 and CR9 carry the overflow bits of the VGA scanline counters. */
    t->line_characters = cr[0] + 5u;
    t->frame_lines = (cr[6] | ((cr[7] & 1u) << 8) | ((cr[7] & 0x20u) << 4)) + 2u;
    t->horizontal_start = cr[2];
    t->vertical_start = cr[0x15] | ((cr[7] & 8u) << 5) | ((cr[9] & 0x20u) << 4);
    t->sync_start = cr[0x10] | ((cr[7] & 4u) << 6) | ((cr[7] & 0x80u) << 2);
    t->sync_end = t->sync_start + ((cr[0x11] - t->sync_start) & 15u);

    const int extended = (cr[0x1b] & 0xa0) != 0;
    unsigned horizontal_end = (cr[3] & 31u) | ((cr[5] & 0x80u) >> 2);
    unsigned vertical_end = cr[0x16];
    if (extended) {
        horizontal_end |= (cr[0x1a] & 0x30u) << 2;
        vertical_end |= (cr[0x1a] & 0xc0u) << 2;
    }
    t->horizontal_end = t->horizontal_start +
        ((horizontal_end - t->horizontal_start) & (extended ? 255u : 63u));
    t->vertical_end = t->vertical_start +
        ((vertical_end - t->vertical_start) & (extended ? 1023u : 255u));

    t->dot_hz = vga_video_clock(v);
    t->character_dots = (v->sr[1] & 1u ? 8u : 9u) << ((v->sr[1] >> 3) & 1u);
    t->scanline_divisor = cr[0x17] & 4u ? 2u : 1u;
    if (!t->dot_hz || t->horizontal_start >= t->line_characters ||
        t->vertical_start >= t->frame_lines || t->sync_start >= t->frame_lines)
        return 0;

    const uint64_t frame_dots = (uint64_t)t->line_characters * t->character_dots *
                                t->frame_lines * t->scanline_divisor;
    const uint64_t frame = (frame_dots * clock_hz + t->dot_hz - 1) / t->dot_hz;
    return frame <= UINT_MAX ? (unsigned)frame : 0;
}

static uint8_t vga_timing_status(const vga_dev *v, const vga_timing *t,
                                 unsigned phase, unsigned clock_hz)
{
    const uint64_t dots = (uint64_t)phase * t->dot_hz / clock_hz;
    const uint64_t characters = dots / t->character_dots;
    const unsigned line = (unsigned)(characters / t->line_characters) / t->scanline_divisor;
    const unsigned column = (unsigned)(characters % t->line_characters);
    const int sync = line >= t->sync_start && line < t->sync_end;
    const int blank = (v->sr[1] & 0x20) ||
                      (line >= t->vertical_start && line < t->vertical_end) ||
                      (column >= t->horizontal_start && column < t->horizontal_end);
    return (uint8_t)((sync ? 8 : 0) | blank);
}

int vga_io_read_timed(vga_dev *v, uint16_t port, uint8_t *out,
                      unsigned elapsed, unsigned clock_hz)
{
    switch (port) {
    case VGA_CRTC_INDEX:
    case VGA_CRTC_INDEX2:
        *out = v->cr_index;
        return 1;

    case VGA_CRTC_DATA:
    case VGA_CRTC_DATA2:
        *out = v->cr_index < VGA_CR_COUNT ? v->cr[v->cr_index] : 0x00;
        return 1;

    case VGA_ATTR_INDEX:
    case VGA_ATTR_DATA:
        *out = (v->ar_index & 0x1fu) < VGA_AR_COUNT
             ? v->ar[v->ar_index & 0x1fu] : 0x00;
        return 1;

    case VGA_MISC_OUT:
        *out = v->misc;
        return 1;

    case VGA_SEQ_INDEX:
        *out = v->sr_index;
        return 1;

    case VGA_SEQ_DATA: {
        const unsigned reg = vga_seq_register(v->sr_index);
        *out = reg < VGA_SR_COUNT ? v->sr[reg] : 0;
        return 1;
    }

    case VGA_GFX_INDEX:
        *out = v->gr_index;
        return 1;

    case VGA_GFX_DATA:
        *out = v->gr[v->gr_index];
        if (v->gr_index == 0x31)
            *out = (*out & (uint8_t)~9u) | (v->host_blt.rows ? 9u : 0u);
        return 1;

    case VGA_DAC_MASK:
        if (v->dac_mask_reads == 4) {
            *out = v->hidden_dac;
            v->dac_mask_reads = 0;
        } else {
            *out = v->pal_mask;
            ++v->dac_mask_reads;
        }
        return 1;

    case VGA_DAC_READ:
        *out = v->dac_read_mode ? 0 : 3;
        return 1;

    case VGA_DAC_WRITE:
        *out = v->dac_write;
        return 1;

    case VGA_DAC_DATA:
        v->dac_mask_reads = 0;
        *out = dac_entry(v, v->dac_read)[v->dac_component++];
        if (v->dac_component == 3) {
            v->dac_read++;
            v->dac_component = 0;
        }
        return 1;

    case VGA_STATUS_CGA:
        *out = v->status_mono;
        return 1;

    case VGA_STATUS_MONO:
    case VGA_STATUS_COLOR: {
        if (((v->misc & 1) != 0) != (port == VGA_STATUS_COLOR)) {
            *out = 0xff;
            return 1;
        }
        v->ar_flip = 0;
        vga_timing timing;
        const unsigned frame = vga_timing_frame(v, clock_hz, &timing);
        if (frame) {
            const unsigned phase = (unsigned)(((uint64_t)v->retrace_clocks + elapsed) % frame);
            *out = vga_timing_status(v, &timing, phase, clock_hz);
            return 1;
        }
        if (v->cr[0x17] & 0x80) {
            *out = v->status_color;
            return 1;
        }
        v->status_reads = (v->status_reads + 1) & 0x1ff;
        *out = v->status_reads < 32 ? 9 : (v->status_color & 8) | (v->status_reads & 1);
        return 1;
    }

    default:
        return 0;
    }
}

int vga_io_read(vga_dev *v, uint16_t port, uint8_t *out)
{
    return vga_io_read_timed(v, port, out, 0, 0);
}

void vga_retrace_tick(vga_dev *v, unsigned clocks, unsigned clock_hz)
{
    vga_timing timing;
    const unsigned programmed = vga_timing_frame(v, clock_hz, &timing);
    const unsigned frame = programmed ? programmed : clock_hz / 60u;
    if (!frame) return;
    v->retrace_clocks = (uint32_t)(((uint64_t)v->retrace_clocks + clocks) % frame);
    v->status_color = programmed ? vga_timing_status(v, &timing, v->retrace_clocks, clock_hz)
                                 : v->retrace_clocks < frame / 20 ? 8 : 0;
}

/* The PCI BAR contains four 4 MiB views of the same linear VRAM. */
static uint32_t vga_linear_offset(uint32_t offset)
{
    static const uint8_t lane_xor[] = {0, 1, 3, 0};
    return (offset & (VGA_VRAM_SIZE - 1)) ^ lane_xor[offset >> 22];
}

static uint32_t vga_linear_address(const vga_dev *v, uint32_t offset)
{
    const unsigned extended = v->gr[0x0b];
    if ((extended & 0x14) == 0x14) offset <<= 4;
    else if (extended & 2) offset <<= 3;
    return offset & (v->vram_size - 1);
}

int vga_vram_read(vga_dev *v, uint32_t offset, uint8_t *out)
{
    v->vram_reads++;

    if (!v->vram) { *out = 0xff; return 1; }

    if (offset >= VGA_BAR_SIZE) { *out = 0xff; return 1; }
    *out = v->vram[vga_linear_address(v, vga_linear_offset(offset))];
    return 1;
}

int vga_vram_write(vga_dev *v, uint32_t offset, uint8_t val)
{
    v->vram_writes++;

    if (!v->vram || offset >= VGA_BAR_SIZE) return 1;
    const uint32_t lane = vga_linear_offset(offset);
    if (v->host_blt.rows) {
        vga_blt_upload_byte(v, lane, val);
    } else {
        const uint32_t address = vga_linear_address(v, lane);
        const unsigned mode = v->gr[5] & 7;
        if ((v->gr[0x0b] & 4) && (mode == 4 || mode == 5)) {
            const unsigned pixel_bytes = (v->gr[0x0b] & 0x14) == 0x14 ? 2 : 1;
            const uint32_t mask = v->vram_size - 1;
            for (unsigned x = 0; x < 8; ++x) {
                const int foreground = (val & (0x80u >> x)) != 0;
                if (!foreground && mode == 4) continue;
                const unsigned *colors = foreground ? blt_fg : blt_bg;
                for (unsigned byte = 0; byte < pixel_bytes; ++byte)
                    v->vram[(address + x * pixel_bytes + byte) & mask] = v->gr[colors[byte]];
            }
        } else {
            v->vram[address] = val;
        }
    }
    return 1;
}

/* dump */

static void vga_dump_array(const uint8_t *a, unsigned n,
                           char *line, size_t cap, const char *label)
{
    size_t used = (size_t)snprintf(line, cap, "  %s:", label);
    for (unsigned i = 0; i < n && used + 4 < cap; i++) {
        const int w = snprintf(line + used, cap - used, " %02x", a[i]);
        if (w < 0) break;
        used += (size_t)w;
    }
}

void vga_dump(const vga_dev *v, void (*emit)(const char *line))
{
    char line[512];

    snprintf(line, sizeof(line), "vga: misc=%02x bar0=%08x cmd=%04x",
             v->misc, v->bar0, v->pci_cmd);
    emit(line);

    vga_dump_array(v->sr, VGA_SR_COUNT, line, sizeof(line), "sr");
    emit(line);
    /* Keep the CRTC dump at 40 bytes to match the original output. */
    vga_dump_array(v->cr, VGA_CR_DUMP, line, sizeof(line), "cr");
    emit(line);
    vga_dump_array(v->gr, VGA_GR_COUNT, line, sizeof(line), "gr");
    emit(line);
    vga_dump_array(v->ar, VGA_AR_COUNT, line, sizeof(line), "ar");
    emit(line);

    snprintf(line, sizeof(line), "  hdr=%02x pal0=%06x pal1=%06x pal255=%06x",
             (unsigned)v->hidden_dac,
             (unsigned)((v->palette[0][0] << 16) | (v->palette[0][1] << 8) | v->palette[0][2]),
             (unsigned)((v->palette[1][0] << 16) | (v->palette[1][1] << 8) | v->palette[1][2]),
             (unsigned)((v->palette[255][0] << 16) | (v->palette[255][1] << 8) | v->palette[255][2]));
    emit(line);
}

int vga_mode_of(const vga_dev *v, vga_mode *out)
{
    if (!v || !out) return -1;

    const uint32_t hdisp = (uint32_t)v->cr[0x01] + 1u;
    uint32_t vdisp = ((uint32_t)v->cr[0x12] |
                            (((uint32_t)v->cr[0x07] & 0x02u) << 7) |
                            (((uint32_t)v->cr[0x07] & 0x40u) << 3)) + 1u;
    uint32_t stride = (uint32_t)v->cr[0x13] |
                      (((uint32_t)v->cr[0x1b] & 0x10u) << 4);

    if (v->cr[0x1a] & 1) vdisp *= 2;
    unsigned bpp = 8, px = 1;
    switch (v->sr[7] & 0x0fu) {
    case 3:
    case 7:
        bpp = (v->hidden_dac & 0xcfu) == 0xc1u ? 16 : 15;
        px = 2;
        break;
    case 5: bpp = 24; px = 3; break;
    case 9: bpp = 32; px = 4; break;
    }

    out->width  = (uint16_t)(hdisp * 8u);
    out->height = (uint16_t)vdisp;
    out->bpp    = (uint8_t)bpp;

    /* Use the visible row width when the CRTC stride is zero. */
    stride *= bpp == 32 ? 16 : 8;
    if (stride == 0) stride = (uint32_t)out->width * px;
    out->start = (((uint32_t)v->cr[0x0c] << 8) | v->cr[0x0d] |
                  ((uint32_t)(v->cr[0x1b] & 1) << 16) |
                  ((uint32_t)(v->cr[0x1b] & 0x0c) << 15) |
                  ((uint32_t)(v->cr[0x1d] & 0x80) << 12)) * 4;
    out->stride = (uint16_t)(stride > 0xffffu ? 0xffffu : stride);

    if (out->width == 0 || out->height == 0 || out->width > 2048 ||
        out->height > 2048)
        return -1;
    return 0;
}

static uint32_t vga_pixel(const vga_dev *v, const vga_mode *m, uint32_t x,
                          uint32_t y)
{
    const uint32_t base = m->start + y * m->stride;
    switch (m->bpp) {
    case 8: {
        const uint32_t off = base + x;
        if (!v->vram || off >= v->vram_size) return 0;
        const uint8_t i = v->vram[off] & v->pal_mask;
        const uint32_t r = v->palette[i][0], g = v->palette[i][1], b = v->palette[i][2];
        return 0xff000000u | (((r << 2) | (r >> 4)) << 16) |
               (((g << 2) | (g >> 4)) << 8) | ((b << 2) | (b >> 4));
    }
    case 15: {
        const uint32_t off = base + x * 2u;
        if (!v->vram || off + 1 >= v->vram_size) return 0;
        const uint32_t p = v->vram[off] | ((uint32_t)v->vram[off + 1] << 8);
        const uint32_t r = (p >> 10) & 0x1f, g = (p >> 5) & 0x1f, b = p & 0x1f;
        return 0xff000000u | ((r << 3) | (r >> 2)) << 16 |
               (((g << 3) | (g >> 2)) << 8) | ((b << 3) | (b >> 2));
    }
    case 16: {
        const uint32_t off = base + x * 2u;
        if (!v->vram || off + 1 >= v->vram_size) return 0;
        const uint32_t p = v->vram[off] | ((uint32_t)v->vram[off + 1] << 8);
        const uint32_t r = (p >> 11) & 0x1f, g = (p >> 5) & 0x3f, b = p & 0x1f;
        return 0xff000000u | ((r << 3) | (r >> 2)) << 16 |
               (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
    }
    default: {
        const uint32_t off = base + x * (m->bpp / 8u);
        if (!v->vram || off + 2 >= v->vram_size) return 0;
        return 0xff000000u | ((uint32_t)v->vram[off + 2] << 16) |
               ((uint32_t)v->vram[off + 1] << 8) | v->vram[off];
    }
    }
}

static uint32_t vga_cursor_color(const uint8_t rgb[3])
{
    const unsigned r = rgb[0], g = rgb[1], b = rgb[2];
    return 0xff000000u | (((r << 2) | (r >> 4)) << 16) |
           (((g << 2) | (g >> 4)) << 8) | ((b << 2) | (b >> 4));
}

static void vga_render_cursor(const vga_dev *v, const vga_mode *m, uint32_t *argb)
{
    if (!(v->sr[0x12] & 1) || !(v->sr[7] & 1)) return;

    const int wide = (v->sr[0x12] & 4) != 0;
    const unsigned extent = wide ? 64 : 32;
    const unsigned x_origin = (unsigned)v->sr[0x10] * 8 + v->cursor_x_low;
    const unsigned y_origin = (unsigned)v->sr[0x11] * 8 + v->cursor_y_low;
    const unsigned bank_end = (v->sr[0x0f] & 0x80) ? VGA_VRAM_SIZE : VGA_VRAM_SIZE / 2;
    const unsigned slot = v->sr[0x13] & (wide ? 0x3c : 0x3f);
    const uint8_t *pattern = v->vram + bank_end - 0x4000 + slot * 256;
    const uint32_t background = vga_cursor_color(v->cursor_palette[0]);
    const uint32_t foreground = vga_cursor_color(v->cursor_palette[15]);

    for (unsigned y = 0; y < extent && y_origin + y < m->height; y++) {
        const uint8_t *plane0 = pattern + y * (wide ? 16 : 4);
        const uint8_t *plane1 = plane0 + (wide ? 8 : 128);
        uint32_t *row = argb + (size_t)(y_origin + y) * m->width;
        for (unsigned x = 0; x < extent && x_origin + x < m->width; x++) {
            const unsigned bit = 0x80u >> (x & 7);
            const int low = (plane0[x / 8] & bit) != 0;
            const int high = (plane1[x / 8] & bit) != 0;
            uint32_t *pixel = &row[x_origin + x];
            if (high) *pixel = low ? foreground : background;
            else if (low) *pixel ^= 0xffffffu;
        }
    }
}

int vga_render(const vga_dev *v, const vga_mode *m, uint32_t *argb)
{
    if (!v || !m || !argb) return -1;
    if (!v->vram) return -1;
    for (uint32_t y = 0; y < m->height; y++)
        for (uint32_t x = 0; x < m->width; x++)
            argb[(size_t)y * m->width + x] = vga_pixel(v, m, x, y);
    vga_render_cursor(v, m, argb);
    return 0;
}
