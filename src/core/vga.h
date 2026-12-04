/* Cirrus Logic GD5434 VGA controller. The 16 MiB PCI BAR exposes four views
 * of the same 4 MiB of physical VRAM. */

#ifndef BEBOX_VGA_H
#define BEBOX_VGA_H

#include <stdint.h>

#define VGA_CRTC_INDEX   0x3b4u
#define VGA_CRTC_INDEX2  0x3d4u
#define VGA_CRTC_DATA    0x3b5u
#define VGA_CRTC_DATA2   0x3d5u
#define VGA_STATUS_MONO  0x3bau
#define VGA_STATUS_CGA   0x3cau
#define VGA_STATUS_COLOR 0x3dau
#define VGA_ATTR_INDEX   0x3c0u
#define VGA_ATTR_DATA    0x3c1u
#define VGA_MISC_OUT     0x3c2u
#define VGA_SEQ_INDEX    0x3c4u
#define VGA_SEQ_DATA     0x3c5u
#define VGA_DAC_MASK     0x3c6u
#define VGA_DAC_READ     0x3c7u
#define VGA_DAC_WRITE    0x3c8u
#define VGA_DAC_DATA     0x3c9u
#define VGA_GFX_INDEX    0x3ceu
#define VGA_GFX_DATA     0x3cfu

#define VGA_SR_COUNT 32u
/* Keep the dump at 40 CRTC bytes while storing the extended registers
 * used for scanout, including CR[0x28]. */
#define VGA_CR_COUNT 48u
#define VGA_CR_DUMP  40u
#define VGA_GR_COUNT 16u
#define VGA_AR_COUNT 21u

#define VGA_A0000_BASE 0x000a0000u
#define VGA_A0000_SIZE 0x00020000u      /* 128 KB */
#define VGA_BAR_SIZE   0x01000000u      /* Four 4 MiB aperture views */
#define VGA_VRAM_SIZE  0x00400000u      /* Physical VRAM */
#define VGA_BLT_ROW_MAX 8192u

typedef struct {
    uint32_t dest;
    uint16_t pitch, width, rows, row_size, cursor;
    uint8_t mode, rop;
    uint8_t source[VGA_BLT_ROW_MAX];
} vga_host_blt;

int vga_host_blt_valid(const vga_host_blt *blt);

typedef struct {
    uint8_t  sr[VGA_SR_COUNT];
    uint8_t  cr[VGA_CR_COUNT];      /* CRTC */
    uint8_t  gr[256];
    uint8_t  ar[VGA_AR_COUNT];
    uint8_t  misc;                 /* 0x3c2 */
    uint8_t  pal_mask;              /* 0x3c6 */
    uint8_t  hidden_dac;
    uint8_t  dac_mask_reads;
    uint8_t  dac_read;              /* 0x3c7 */
    uint8_t  dac_write;             /* 0x3c8 */
    uint8_t  dac_component;         /* next RGB component at 0x3c9 */
    uint8_t  dac_staging[3];
    uint8_t  dac_read_mode;
    uint8_t  cursor_palette[16][3];
    uint8_t  cursor_x_low, cursor_y_low;
    vga_host_blt host_blt;

    uint8_t  sr_index;
    uint8_t  cr_index;
    uint8_t  gr_index;
    uint8_t  ar_index;
    int      ar_flip;               /* The attribute controller alternates index/data on writes to 0x3c0. */

    uint8_t  status_mono;           /* 0x3ba */
    uint8_t  status_color;          /* Last input status sampled by the video tick. */
    uint16_t status_reads;
    uint32_t retrace_clocks;

    /* 256 RGB palette entries. */
    uint8_t  palette[256][3];

    uint8_t *vram;
    uint32_t vram_size;

    /* Guest-programmed PCI BAR and COMMAND values. */
    uint32_t bar0;
    uint16_t pci_cmd;

    uint16_t width;
    uint16_t height;
    uint8_t  bpp;

    uint32_t vram_reads;
    uint32_t vram_writes;
} vga_dev;

void vga_retrace_tick(vga_dev *v, unsigned clocks, unsigned clock_hz);

/* Zero-initialize before the first reset. Reset preserves allocated VRAM. */
void vga_reset(vga_dev *v);

/* Allocate/free VRAM. Allocation returns -1 on failure. */
int  vga_alloc_vram(vga_dev *v);
void vga_free(vga_dev *v);

/* Port accesses return 1 when claimed. */
int  vga_io_write(vga_dev *v, uint16_t port, uint8_t val);
int  vga_io_read(vga_dev *v, uint16_t port, uint8_t *out);
/* Read status at the given number of guest clocks past the last video tick. */
int  vga_io_read_timed(vga_dev *v, uint16_t port, uint8_t *out,
                       unsigned elapsed, unsigned clock_hz);

int  vga_claims(uint16_t port);

/* VRAM offsets are relative to the selected aperture. Return 1 if claimed. */
int  vga_vram_read(vga_dev *v, uint32_t offset, uint8_t *out);
int  vga_vram_write(vga_dev *v, uint32_t offset, uint8_t val);

void vga_dump(const vga_dev *v, void (*emit)(const char *line));

/* Scanout derives geometry and pitch from the CRTC. SR7 selects the
 * pixel format, and the hidden DAC distinguishes RGB555 from RGB565.
 * 8 bpp scanout uses the DAC palette. */

typedef struct {
    uint16_t width;
    uint16_t height;
    uint16_t stride;      /* Bytes per scanline. */
    uint8_t  bpp;         /* 8 / 15 / 16 / 24 / 32 */
    uint32_t start;
} vga_mode;

/* Derive the current mode. Return -1 when the registers do not describe
 * a displayable mode. */
int vga_mode_of(const vga_dev *v, vga_mode *out);

/* Render into a caller-provided width * height buffer of 0xFFRRGGBB
 * pixels. Return 0 on success. */
int vga_render(const vga_dev *v, const vga_mode *m, uint32_t *argb);

#endif /* BEBOX_VGA_H */
