#ifndef BEBOX_S3_H
#define BEBOX_S3_H

#ifndef BEBOX_VGA_H
#include "vga.h"
#endif

#define S3_BAR_SIZE 0x00800000u

typedef struct {
    uint16_t cur_x, cur_y, dest_x, dest_y, err_term, major, minor;
    uint16_t top, left, bottom, right;
    uint16_t pixel_control, misc, misc2, read_select;
    uint16_t bg_mix, fg_mix, command, subsystem, adv_func;
    uint32_t bg, fg, write_mask, read_mask, compare;
    uint8_t high_half;
    uint16_t color_port, color_read_latch, read_latch, multifunction, stroke;
    uint16_t pending_port;
    uint8_t pending_low, read_pending;
} s3_engine;

typedef struct {
    int x, y, start_x, width, height, column, row, dx, dy;
    uint32_t word, pixel;
    uint8_t active, mono, word_bytes, count, pixel_bytes;
} s3_transfer;

typedef struct {
    uint8_t cr[256];             /* Extended CRTC registers, starting at 0x2d */
    uint8_t bank, dac_command, dac_reads, feature, latch[4];
    uint8_t cursor_fg[4], cursor_bg[4], cursor_fg_index, cursor_bg_index;
    s3_engine engine;
    s3_transfer transfer;
} s3_dev;

/* VRAM and standard VGA state belong to vga_dev. Reset both devices. */
void s3_reset(s3_dev *s);

/* Returns 1 for a claimed port, 0 for an unrelated port. The 8514
 * registers are little endian. Send the low lane first for word accesses. */
int s3_io_read(s3_dev *s, vga_dev *v, uint16_t port, uint8_t *out);
int s3_io_write(s3_dev *s, vga_dev *v, uint16_t port, uint8_t value);

/* Offsets are relative to the PCI BAR (linear) or VGA A0000 aperture.
 * The machine decodes PCI enables and the base. Disabled or unmapped
 * portions of a claimed aperture read as 0xff. */
int s3_vram_read(s3_dev *s, vga_dev *v, uint32_t offset, int linear, uint8_t *out);
int s3_vram_write(s3_dev *s, vga_dev *v, uint32_t offset, int linear, uint8_t value);

/* Mode and render return 0 on success, -1 when unavailable.
 * bpp 0 denotes VGA text, bpp 4 denotes planar graphics. In those modes
 * start and stride are in VGA addressing units, not packed byte offsets. */
int s3_mode_of(const s3_dev *s, const vga_dev *v, vga_mode *out);
int s3_render(const s3_dev *s, const vga_dev *v, const vga_mode *mode, uint32_t *argb);

#endif
