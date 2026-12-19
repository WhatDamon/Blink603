#include "core/voodoo.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    REG_STATUS = 0x000 / 4,
    REG_TRIANGLE = 0x080 / 4,
    REG_FTRIANGLE = 0x100 / 4,
    REG_COLOR_PATH = 0x104 / 4,
    REG_FOG_MODE = 0x108 / 4,
    REG_ALPHA_MODE = 0x10c / 4,
    REG_FBZ_MODE = 0x110 / 4,
    REG_LFB_MODE = 0x114 / 4,
    REG_CLIP_X = 0x118 / 4,
    REG_CLIP_Y = 0x11c / 4,
    REG_NOP = 0x120 / 4,
    REG_FASTFILL = 0x124 / 4,
    REG_SWAP = 0x128 / 4,
    REG_FOG_COLOR = 0x12c / 4,
    REG_ZA_COLOR = 0x130 / 4,
    REG_CHROMA_KEY = 0x134 / 4,
    REG_STIPPLE = 0x140 / 4,
    REG_COLOR0 = 0x144 / 4,
    REG_COLOR1 = 0x148 / 4,
    REG_PIXELS_IN = 0x14c / 4,
    REG_CHROMA_FAIL = 0x150 / 4,
    REG_DEPTH_FAIL = 0x154 / 4,
    REG_ALPHA_FAIL = 0x158 / 4,
    REG_PIXELS_OUT = 0x15c / 4,
    REG_FBI_INIT4 = 0x200 / 4,
    REG_VRETRACE = 0x204 / 4,
    REG_BACK_PORCH = 0x208 / 4,
    REG_VIDEO_DIMENSIONS = 0x20c / 4,
    REG_VSYNC = 0x224 / 4,
    REG_FBI_INIT0 = 0x210 / 4,
    REG_FBI_INIT1 = 0x214 / 4,
    REG_FBI_INIT2 = 0x218 / 4,
    REG_FBI_INIT3 = 0x21c / 4,
    REG_HSYNC = 0x220 / 4,
    REG_CLUT = 0x228 / 4,
    REG_DAC = 0x22c / 4,
    REG_TMU_FIRST = 0x300 / 4,
    TMU_MODE = 0,
    TMU_LOD = 1,
    TMU_BASE = 3,
    TMU_BASE_1 = 4,
    TMU_BASE_2 = 5,
    TMU_BASE_3_8 = 6,
    TMU_INIT1 = 8,
    TMU_INIT1_DISABLE = 1u << 18,
    TMU_NCC0 = 9,
    TMU_NCC_WORDS = 12,
};

enum { LFB_BASE = 0x400000, TEXTURE_BASE = 0x800000 };

enum {
    INIT_WRITE_ENABLE = 1u,
    INIT_PCI_FIFO_ENABLE = 2u,
    FBI_GRAPHICS_RESET = 1u << 1,
    FBI_FIFO_RESET = 1u << 2,
    FBI_SWIZZLE_WRITES = 1u << 3,
    FBI_VIDEO_BLANK = 1u << 12,
    FBI_MEM_LFB = 1u << 11,
    FBI_MEM_TEXTURE = 1u << 12,
    FBI_MEM_FIFO = 1u << 13,
    PCI_ENTRIES = 64,
};

void voodoo_reset(voodoo_state *v)
{
    uint16_t *framebuffer = v->framebuffer;
    uint8_t *texture0 = v->texture_ram[0];
    uint8_t *texture1 = v->texture_ram[1];
    void (*buffer_swapped)(void *) = v->buffer_swapped;
    void *buffer_swapped_user = v->buffer_swapped_user;
    free(v->queue);
    memset(v, 0, sizeof(*v));
    v->framebuffer = framebuffer;
    v->texture_ram[0] = texture0;
    v->texture_ram[1] = texture1;
    v->buffer_swapped = buffer_swapped;
    v->buffer_swapped_user = buffer_swapped_user;
    v->fbi[REG_FBI_INIT1] = 0xa0;
    v->fbi[REG_FBI_INIT2] = 0x4b000;
    for (unsigned i = 0; i < 32; ++i) v->clut[i] = i * 0x080808u;
    v->clut[32] = 0xffffff;
    v->dac_indexed[2] = 0x55;
    v->dac_indexed[14] = 0x71;
    v->dac_indexed[22] = 0x79;
}

static unsigned buffer_count(const voodoo_state *v)
{
    return (v->fbi[REG_FBI_INIT2] & 0x10) ? 3 : 2;
}

static void swap_buffers(voodoo_state *v)
{
    v->retraces_since_swap = 0;
    v->front_buffer = (v->front_buffer + 1) % buffer_count(v);
    if (v->buffer_swapped) v->buffer_swapped(v->buffer_swapped_user);
}

static unsigned stride(const voodoo_state *v)
{
    const unsigned tiles = (v->fbi[REG_FBI_INIT1] >> 4) & 15;
    return tiles ? tiles * 64 : 640;
}

static unsigned buffer_offset(const voodoo_state *v, unsigned buffer)
{
    const unsigned pages = (v->fbi[REG_FBI_INIT2] >> 11) & 0x1ff;
    return buffer * (pages ? pages : 150) * 0x800;
}

int voodoo_display_mode(const voodoo_state *v, unsigned *width, unsigned *height)
{
    if (!v->framebuffer || !(v->fbi[REG_FBI_INIT0] & 1) ||
        (v->fbi[REG_FBI_INIT1] & 0x100)) return -1;
    const uint32_t dimensions = v->fbi[REG_VIDEO_DIMENSIONS];
    unsigned w = (dimensions & 0x3ff) + 1;
    unsigned h = (dimensions >> 16) & 0x3ff;
    if (w < 2 || h == 0) return -1;
    const unsigned pitch = stride(v);
    if (w > pitch) w = pitch;
    const unsigned base = buffer_offset(v, v->front_buffer);
    if (base >= VOODOO_FB_PIXELS || w > VOODOO_FB_PIXELS - base) return -1;
    const unsigned rows = 1 + (VOODOO_FB_PIXELS - base - w) / pitch;
    if (h > rows) h = rows;
    *width = w;
    *height = h;
    return 0;
}

static uint32_t clut_channel(const voodoo_state *v, unsigned value, unsigned shift)
{
    if (!v->clut_programmed) return value << shift;
    const unsigned index = value >> 3;
    const unsigned weight = value & 7;
    const unsigned a = (v->clut[index] >> shift) & 255;
    const unsigned b = (v->clut[index + 1] >> shift) & 255;
    return ((a * (8 - weight) + b * weight + 4) >> 3) << shift;
}

int voodoo_render(const voodoo_state *v, uint32_t *argb, size_t stride_px)
{
    unsigned width, height;
    if (!argb || voodoo_display_mode(v, &width, &height) != 0 || stride_px < width)
        return -1;
    const unsigned pitch = stride(v);
    const uint16_t *front = v->framebuffer + buffer_offset(v, v->front_buffer);
    const int blank = (v->fbi[REG_FBI_INIT1] & FBI_VIDEO_BLANK) != 0;
    uint32_t red[32], green[64], blue[32];
    for (unsigned i = 0; i < 32; ++i) {
        const unsigned value = (i << 3) | (i >> 2);
        red[i] = clut_channel(v, value, 16);
        blue[i] = clut_channel(v, value, 0);
    }
    for (unsigned i = 0; i < 64; ++i)
        green[i] = clut_channel(v, (i << 2) | (i >> 4), 8);
    for (unsigned y = 0; y < height; y++) {
        for (unsigned x = 0; x < width; x++) {
            const uint16_t pixel = front[y * pitch + x];
            const uint32_t rgb = red[pixel >> 11] | green[(pixel >> 5) & 63] | blue[pixel & 31];
            argb[y * stride_px + x] = 0xff000000u | (blank ? 0 : rgb);
        }
    }
    return 0;
}

static unsigned lfb_pixel(const voodoo_state *v, uint32_t offset, unsigned buffer)
{
    const unsigned row_stride = stride(v);
    const unsigned x = (offset >> 1) & 0x3fe;
    unsigned y = (offset >> 11) & 0x3ff;
    if (v->fbi[REG_LFB_MODE] & 0x2000)
        y = (v->fbi[REG_FBI_INIT3] >> 22) - y;
    if (x >= row_stride || y >= 1024)
        return VOODOO_FB_PIXELS;
    return buffer_offset(v, buffer) + y * row_stride + x;
}

enum {
    FBZ_CLIP = 1u,
    FBZ_CHROMA_KEY = 1u << 1,
    FBZ_STIPPLE = 1u << 2,
    FBZ_W_DEPTH = 1u << 3,
    FBZ_DEPTH_TEST = 1u << 4,
    FBZ_DITHER = 1u << 8,
    FBZ_COLOR_WRITE = 1u << 9,
    FBZ_AUX_WRITE = 1u << 10,
    FBZ_DITHER_2X2 = 1u << 11,
    FBZ_STIPPLE_PATTERN = 1u << 12,
    FBZ_ALPHA_MASK = 1u << 13,
    FBZ_DRAW_BUFFER_MASK = 3u << 14,
    FBZ_DRAW_BACK = 1u << 14,
    FBZ_DEPTH_BIAS = 1u << 16,
    FBZ_Y_INVERT = 1u << 17,
    FBZ_ALPHA_PLANES = 1u << 18,
    FBZ_COMPARE_CONSTANT = 1u << 20,
};

static unsigned dither_channel(unsigned component, unsigned bits, unsigned threshold)
{
    return ((component << (bits - 4)) + (component >> (12 - bits)) +
            threshold - (component >> 4)) >> 4;
}

static uint16_t rgb565(uint32_t mode, unsigned r, unsigned g, unsigned b,
                       unsigned x, unsigned y)
{
    static const uint8_t matrix4[4][4] = {
        { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 },
    };
    static const uint8_t matrix2[2][2] = {{ 2, 10 }, { 14, 6 }};
    if (mode & FBZ_DITHER) {
        const unsigned threshold = (mode & FBZ_DITHER_2X2)
                                 ? matrix2[y & 1][x & 1] : matrix4[y & 3][x & 3];
        r = dither_channel(r, 5, threshold);
        g = dither_channel(g, 6, threshold);
        b = dither_channel(b, 5, threshold);
    } else {
        r >>= 3;
        g >>= 2;
        b >>= 3;
    }
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static unsigned back_buffer(const voodoo_state *v)
{
    const unsigned count = buffer_count(v);
    const unsigned pending = count == 3 && v->retraces_to_swap;
    return (v->front_buffer + 1 + pending) % count;
}

static unsigned draw_buffer(const voodoo_state *v, uint32_t mode)
{
    return (mode & FBZ_DRAW_BUFFER_MASK) == FBZ_DRAW_BACK
         ? back_buffer(v) : v->front_buffer;
}

static void fastfill(voodoo_state *v)
{
    const uint32_t mode = v->fbi[REG_FBZ_MODE];
    const unsigned left = (v->fbi[REG_CLIP_X] >> 16) & 0x3ff;
    unsigned right = v->fbi[REG_CLIP_X] & 0x3ff;
    const unsigned top = (v->fbi[REG_CLIP_Y] >> 16) & 0x3ff;
    const unsigned bottom = v->fbi[REG_CLIP_Y] & 0x3ff;
    const unsigned pitch = stride(v);
    if (right > pitch) right = pitch;
    if (left >= right || top >= bottom)
        return;

    const unsigned buffers = buffer_count(v);
    const unsigned color_base = buffer_offset(v, draw_buffer(v, mode));
    const unsigned aux_base = buffer_offset(v, buffers);
    const uint32_t za = v->fbi[REG_ZA_COLOR];
    const uint16_t aux = (uint16_t)((mode & FBZ_ALPHA_PLANES) ? za >> 24 : za);

    const uint32_t color = v->fbi[REG_COLOR1];
    const unsigned red = (color >> 16) & 0xff;
    const unsigned green = (color >> 8) & 0xff;
    const unsigned blue = color & 0xff;
    uint16_t pattern[4][4];
    for (unsigned y = 0; y < 4; y++) {
        for (unsigned x = 0; x < 4; x++)
            pattern[y][x] = rgb565(mode, red, green, blue, x, y);
    }

    const unsigned origin = v->fbi[REG_FBI_INIT3] >> 22;
    for (unsigned y = top; y < bottom; y++) {
        const unsigned row = (mode & FBZ_Y_INVERT) ? origin - y : y;
        if (row >= 1024) continue;
        const unsigned row_offset = row * pitch;
        v->fbi[REG_PIXELS_OUT] += right - left;
        for (unsigned x = left; x < right; x++) {
            const unsigned color_pixel = color_base + row_offset + x;
            const unsigned aux_pixel = aux_base + row_offset + x;
            if ((mode & FBZ_COLOR_WRITE) && color_pixel < VOODOO_FB_PIXELS)
                v->framebuffer[color_pixel] = pattern[y & 3][x & 3];
            if ((mode & FBZ_AUX_WRITE) && aux_pixel < VOODOO_FB_PIXELS)
                v->framebuffer[aux_pixel] = aux;
        }
    }
}

static int32_t signed_field(uint32_t value, unsigned bits)
{
    const uint32_t sign = UINT32_C(1) << (bits - 1);
    return (int32_t)((int64_t)(value & (sign - 1)) - (value & sign));
}

static int32_t float_setup(uint32_t bits, double scale)
{
    float number;
    memcpy(&number, &bits, sizeof(number));
    const double value = (double)number * scale;
    if (value >= INT32_MAX) return INT32_MAX;
    if (!(value >= INT32_MIN)) return INT32_MIN;  /* Also covers NaN. */
    return (int32_t)value;
}

static void triangle_setup(voodoo_state *v, unsigned reg, uint32_t value,
                           unsigned chips, unsigned tmu_count)
{
    const int floating = reg >= 0x22;
    if (floating) reg -= 0x20;
    if (reg < 8) {
        if (!(chips & 1)) return;
        const unsigned coordinate = reg - 2;
        v->vertex[coordinate / 2][coordinate % 2] =
            floating ? float_setup(value, 16) : signed_field(value, 16);
        return;
    }
    const unsigned component = reg & 7;
    const unsigned plane = (reg - 8) / 8;
    if (component < 5) {
        if (!(chips & 1)) return;
        v->plane[plane][component] = floating ? float_setup(value, 4096)
                                 : signed_field(value, component == 3 ? 32 : 24);
        return;
    }
    double coordinate;
    if (floating) {
        float f;
        memcpy(&f, &value, sizeof f);
        coordinate = isfinite(f) ? f : 0;
        if (coordinate < -2147483648.0) coordinate = -2147483648.0;
        if (coordinate > 2147483647.0) coordinate = 2147483647.0;
        coordinate = trunc(coordinate * 0x1p32) * 0x1p-32;
    } else {
        coordinate = ldexp(signed_field(value, 32), component == 7 ? -30 : -18);
    }
    if (component == 7 && (chips & 1)) v->w_plane[plane] = coordinate;
    for (unsigned unit = 0; unit < tmu_count; unit++) {
        if (chips & (2u << unit)) v->texture_plane[unit][plane][component - 5] = coordinate;
    }
}

/* Ceil(numerator / denominator) for a positive denominator. */
static int64_t ceil_ratio(int64_t numerator, int64_t denominator)
{
    return numerator / denominator + (numerator % denominator > 0);
}

static int64_t edge_column(const int32_t *low, const int32_t *high, int32_t center_y)
{
    const int64_t dy = (int64_t)high[1] - low[1];
    const int64_t weight = (int64_t)center_y - low[1];
    /* Both weights are nonnegative and sum to dy. Interpolate before
     * subtracting the half-pixel offset to keep extreme setup values in range. */
    const int64_t numerator = low[0] * (dy - weight) + high[0] * weight;
    int64_t x = numerator / dy;
    int64_t remainder = numerator % dy;
    if (remainder < 0) {
        x--;
        remainder += dy;
    }
    return ceil_ratio(x - 8, 16) + (remainder != 0 && (x - 8) % 16 == 0);
}

static uint32_t plane_at(const voodoo_state *v, unsigned component, int64_t dx, int64_t dy)
{
    const int64_t gx = v->plane[1][component] * dx;
    const int64_t gy = v->plane[2][component] * dy;
    /* The fixed-point sum can exceed int64 with saturated float setup.
     * Divide each term first, then apply one rounding step to their remainders. */
    const int64_t remainder = gx % 16 + gy % 16;
    const int64_t offset = gx / 16 + gy / 16 - ceil_ratio(-remainder, 16);
    return (uint32_t)(v->plane[0][component] + offset);
}

static unsigned clamp_fixed(uint32_t plane, unsigned limit)
{
    const int32_t value = signed_field(plane, 32);
    if (value <= 0) return 0;
    if (value >= (int64_t)limit * 4096) return limit;
    return (unsigned)(value / 4096);
}

static int depth_passes(unsigned function, unsigned source, unsigned dest)
{
    const unsigned comparison = source < dest ? 1u : (source == dest ? 2u : 4u);
    return (function & comparison) != 0;
}

struct texture_level {
    uint32_t base;
    unsigned width, height;
};

struct texture_stage {
    const uint8_t *ram;
    const uint32_t *palette, *ncc_y, *ncc_coefficients;
    uint32_t mode, lod;
    struct texture_level levels[9];
};

static unsigned mip_dimension(unsigned base, unsigned level);
static uint32_t texture_level_base(const uint32_t *regs, unsigned level,
                                   unsigned width, unsigned height, unsigned texel_bytes);

static void texture_dimensions(uint32_t lod, unsigned *width, unsigned *height)
{
    const unsigned short_side = 256u >> ((lod >> 21) & 3);
    *width = (lod & 0x100000) ? 256 : short_side;
    *height = (lod & 0x100000) ? short_side : 256;
}

static unsigned expand_channel(unsigned value, unsigned shift, unsigned bits)
{
    value = (value >> shift) & ((1u << bits) - 1);
    const unsigned expanded = value << (8 - bits);
    if (bits == 2) return value * 85;
    if (bits == 3) return expanded | (value << 2) | (value >> 1);
    return expanded | (value >> (2 * bits - 8));
}

static unsigned clamp_byte(int value);

static uint32_t ncc_color(const struct texture_stage *stage, unsigned texel)
{
    const unsigned y_index = (texel >> 4) & 15;
    const unsigned y = (stage->ncc_y[y_index / 4] >> ((y_index & 3) * 8)) & 255;
    const uint32_t i = stage->ncc_coefficients[(texel >> 2) & 3];
    const uint32_t q = stage->ncc_coefficients[4 + (texel & 3)];
    uint32_t rgb = 0;
    for (unsigned channel = 0; channel < 3; channel++) {
        const unsigned shift = channel * 9;
        const int component = (int)y + signed_field(i >> shift, 9) + signed_field(q >> shift, 9);
        rgb |= clamp_byte(component) << (channel * 8);
    }
    return rgb;
}

static uint32_t texture_texel(const struct texture_stage *stage, unsigned level,
                              double s, double t)
{
    const struct texture_level *image = &stage->levels[level];
    const unsigned dimensions[2] = {image->width, image->height};
    double coordinates[2] = {s, t};
    for (unsigned axis = 0; axis < 2; axis++) {
        const unsigned size = dimensions[axis];
        if (stage->mode & (0x40u << axis)) {
            if (coordinates[axis] < 0) coordinates[axis] = 0;
            if (coordinates[axis] >= size) coordinates[axis] = size - 1;
        } else if (coordinates[axis] < 0 || coordinates[axis] >= size) {
            coordinates[axis] = fmod(coordinates[axis], size);
            if (coordinates[axis] < 0) coordinates[axis] += size;
        }
    }

    const unsigned format = (stage->mode >> 8) & 15;
    const unsigned offset = (image->base + ((unsigned)coordinates[1] * image->width +
                             (unsigned)coordinates[0]) * (format < 8 ? 1u : 2u)) &
                            (VOODOO_TEXTURE_BYTES - 1);
    const unsigned v = stage->ram[offset] | (format >= 8 ? (unsigned)stage->ram[offset + 1] << 8 : 0);
    unsigned a = 255, r, g, b;
    switch (format) {
    case 8: a = v >> 8; /* fall through */
    case 0:
        r = expand_channel(v, 5, 3); g = expand_channel(v, 2, 3); b = expand_channel(v, 0, 2);
        break;
    case 2: a = v; r = g = b = v; break;
    case 3: r = g = b = v; break;
    case 4: a = (v >> 4) * 17; r = g = b = (v & 15) * 17; break;
    case 1: case 9:
        return ncc_color(stage, v) | ((format == 9 ? v >> 8 : 255u) << 24);
    case 5: case 14:
        return stage->palette[v & 255] | ((format == 14 ? v >> 8 : 255u) << 24);
    case 6: {
        const uint32_t entry = stage->palette[v];
        a = expand_channel(entry, 18, 6);
        r = expand_channel(entry, 12, 6);
        g = expand_channel(entry, 6, 6);
        b = expand_channel(entry, 0, 6);
        break;
    }
    case 10:
        r = expand_channel(v, 11, 5); g = expand_channel(v, 5, 6); b = expand_channel(v, 0, 5);
        break;
    case 11:
        a = (v & 0x8000) ? 255 : 0;
        r = expand_channel(v, 10, 5); g = expand_channel(v, 5, 5); b = expand_channel(v, 0, 5);
        break;
    case 12:
        a = (v >> 12) * 17;
        r = (v >> 8 & 15) * 17; g = (v >> 4 & 15) * 17; b = (v & 15) * 17;
        break;
    case 13: a = v >> 8; r = g = b = v & 255; break;
    default: return UINT32_MAX;
    }
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static uint32_t texture_lerp(uint32_t first, uint32_t second, unsigned weight)
{
    uint32_t result = 0;
    for (unsigned shift = 0; shift < 32; shift += 8) {
        const unsigned a = (first >> shift) & 255, b = (second >> shift) & 255;
        result |= ((a * (256 - weight) + b * weight) >> 8) << shift;
    }
    return result;
}

/* Approximate log2 over the normalized mantissa. Retain
 * its fractional term so a signed quarter-level bias moves the thresholds. */
static double texture_log2(double slope)
{
    if (slope <= 0 || !isfinite(slope)) return -16;
    int exponent;
    const double mantissa = 2 * frexp(slope, &exponent);
    const double ratio = (mantissa - 1) / (mantissa + 1);
    const double squared = ratio * ratio;
    const double correction = ((squared / 7 + 0.2) * squared + 1.0 / 3) * squared + 1;
    return (exponent - 1) + (ratio * 2.8853900817779268) * correction;
}

static uint32_t texture_sample(const struct texture_stage *stage, const double stw[3],
                               const double dx[3], const double dy[3])
{
    double s = stw[0], t = stw[1];
    double dsdx = dx[0], dsdy = dy[0], dtdx = dx[1], dtdy = dy[1];
    if (stage->mode & 1) {
        const double reciprocal = stw[2] == 0 ? 0x1p16 : 1 / stw[2];
        s *= reciprocal;
        t *= reciprocal;
        dsdx = (dx[0] - dx[2] * s) * reciprocal;
        dsdy = (dy[0] - dy[2] * s) * reciprocal;
        dtdx = (dx[1] - dx[2] * t) * reciprocal;
        dtdy = (dy[1] - dy[2] * t) * reciprocal;
    }
    if ((stage->mode & 8) && stw[2] < 0) s = t = 0;
    if (!isfinite(s) || !isfinite(t)) s = t = 0;
    const unsigned min_quarters = stage->lod & 63;
    unsigned max_quarters = (stage->lod >> 6) & 63;
    if (max_quarters > 32) max_quarters = 32;
    const unsigned min_filter = (stage->mode >> 1) & 1;
    const unsigned mag_filter = (stage->mode >> 2) & 1;
    unsigned level = max_quarters >> 2;
    unsigned filter = min_filter;
    if (min_quarters < max_quarters || min_filter != mag_filter) {
        const double slope = fmax(fmax(fabs(dsdx), fabs(dsdy)), fmax(fabs(dtdx), fabs(dtdy)));
        const int bias = signed_field(stage->lod >> 12, 6);
        const double lod = texture_log2(slope) + bias * 0.25;
        filter = lod >= min_quarters * 0.25 ? min_filter : mag_filter;
        level = (unsigned)fmin(fmax(lod, min_quarters * 0.25), max_quarters * 0.25);
    }
    s = ldexp(s, -(int)level);
    t = ldexp(t, -(int)level);
    if (!filter) return texture_texel(stage, level, floor(s), floor(t));

    s -= 0.5;
    t -= 0.5;
    const double x = floor(s), y = floor(t);
    const unsigned fx = (unsigned)((s - x) * 256), fy = (unsigned)((t - y) * 256);
    const uint32_t top = texture_lerp(texture_texel(stage, level, x, y),
                                      texture_texel(stage, level, x + 1, y), fx);
    const uint32_t bottom = texture_lerp(texture_texel(stage, level, x, y + 1),
                                         texture_texel(stage, level, x + 1, y + 1), fx);
    return texture_lerp(top, bottom, fy);
}

static unsigned combine_channel(unsigned equation, unsigned local, unsigned other,
                                unsigned local_alpha, unsigned factor, int alpha)
{
    if (!(equation & 0x20)) factor ^= 255;
    int value = (equation & 1) ? 0 : (int)other;
    if (equation & 2) value -= (int)local;
    value = value * (int)(factor + 1);
    value = value / 256 - (value % 256 < 0);
    if ((equation & 0x40) || (alpha && (equation & 0x80))) value += (int)local;
    else if (equation & 0x80) value += (int)local_alpha;
    if (value < 0) value = 0;
    if (value > 255) value = 255;
    return (unsigned)value ^ ((equation & 0x100) ? 255u : 0);
}

static uint32_t texture_combine(uint32_t mode, uint32_t local, uint32_t other)
{
    const unsigned a = local >> 24, b = other >> 24;
    const unsigned alpha_select = (mode >> 23) & 7;
    const unsigned alpha_factor = alpha_select == 2 ? b :
                                  (alpha_select == 1 || alpha_select == 3) ? a : 0;
    uint32_t result = combine_channel(mode >> 21, a, b, a, alpha_factor, 1) << 24;
    for (unsigned shift = 0; shift < 24; shift += 8) {
        const unsigned component = local >> shift & 255;
        const unsigned factors[] = {0, component, b, a, 0, 0, 0, 0};
        result |= combine_channel(mode >> 12, component, (other >> shift) & 255,
                                  a, factors[(mode >> 14) & 7], 0) << shift;
    }
    return result;
}

static uint32_t fbi_combine(uint32_t path, uint32_t iterated, uint32_t texel,
                            uint32_t color0, uint32_t other, unsigned other_alpha,
                            unsigned z, unsigned w)
{
    const unsigned local_alphas[] = {iterated >> 24, color0 >> 24, z >> 8, w};
    const unsigned local_alpha = local_alphas[(path >> 5) & 3];
    const int use_color0 = (path & 0x80) ? (texel >> 31) != 0 : (path & 0x10) != 0;
    const uint32_t local = use_color0 ? color0 : iterated;
    const unsigned texel_alpha = texel >> 24;
    const unsigned alpha_factors[] = {0, local_alpha, other_alpha, local_alpha, texel_alpha, 0, 0, 0};
    uint32_t result = combine_channel(path >> 17, local_alpha, other_alpha, local_alpha,
                                      alpha_factors[(path >> 19) & 7], 1) << 24;
    for (unsigned shift = 0; shift < 24; shift += 8) {
        const unsigned component = local >> shift & 255;
        const unsigned factors[] = {0, component, other_alpha, local_alpha, texel_alpha, texel >> shift & 255, 0, 0};
        result |= combine_channel(path >> 8, component, (other >> shift) & 255,
                                  local_alpha, factors[(path >> 10) & 7], 0) << shift;
    }
    return result;
}

/* Convert 32.32 W, retaining the carry out of the 16-bit encoding. */
static unsigned w_depth(double w)
{
    if (w < 0 || w >= 1) return 0;
    const uint32_t fixed = (uint32_t)(w * 0x1p32);
    if (fixed < 0x10000) return 0xffff;
    unsigned exponent = 0;
    for (uint32_t normalized = fixed; normalized < 0x80000000; normalized <<= 1)
        exponent++;
    return ((exponent << 12) | ((~fixed >> (19 - exponent)) & 0xfff)) + 1;
}

static unsigned clamp_byte(int value)
{
    if (value < 0) return 0;
    return value > 255 ? 255 : (unsigned)value;
}

static uint32_t fog_pixel(const voodoo_state *v, uint32_t color, uint32_t iterated_z,
                          uint16_t fog_w)
{
    const unsigned mode = v->fbi[REG_FOG_MODE];
    const uint32_t fog_color = v->fbi[REG_FOG_COLOR];
    unsigned factor = 0;
    if (!(mode & 0x20)) {
        if (mode & 0x10) {
            factor = iterated_z >> 20 & 255;
        } else if (mode & 8) {
            factor = color >> 24;
        } else {
            const unsigned index = fog_w >> 10;
            const unsigned table = v->fog_table[index / 2] >> ((index & 1) * 16);
            factor = (table >> 8 & 255) + ((table & 255) * (fog_w >> 2 & 255) >> 10);
            if (factor > 255) factor = 255;
        }
    }

    uint32_t result = color & 0xff000000u;
    for (unsigned shift = 0; shift < 24; shift += 8) {
        const int source = (color >> shift) & 255;
        const int fog = (fog_color >> shift) & 255;
        int value;
        if (mode & 0x20) {
            value = source + fog;
        } else {
            const int base = (mode & 2) ? 0 : fog;
            const int contribution = (base - ((mode & 4) ? 0 : source)) * (int)(factor + 1);
            value = source + contribution / 256 - (contribution % 256 < 0);
        }
        result |= clamp_byte(value) << shift;
    }
    return result;
}

static unsigned blend_factor(unsigned function, unsigned src_alpha, unsigned dst_alpha,
                             unsigned other_color, unsigned special)
{
    switch (function) {
    case 1: return src_alpha + 1;
    case 2: return other_color + 1;
    case 3: return dst_alpha + 1;
    case 4: return 256;
    case 5: return 256 - src_alpha;
    case 6: return 256 - other_color;
    case 7: return 256 - dst_alpha;
    case 15: return special;
    default: return 0;
    }
}

static uint32_t blend_pixel(uint32_t mode, uint32_t source, uint32_t before_fog,
                            uint16_t rgb565_dest, unsigned dest_alpha)
{
    const unsigned src_alpha = source >> 24;
    const unsigned alpha_room = 255 - dest_alpha;
    const unsigned src_special = 1 + (src_alpha < alpha_room ? src_alpha : alpha_room);
    const unsigned alpha_src = blend_factor(mode >> 16 & 15, src_alpha, dest_alpha,
                                            dest_alpha, src_special);
    const unsigned alpha_dst = blend_factor(mode >> 20 & 15, src_alpha, dest_alpha,
                                            src_alpha, src_alpha + 1);
    const unsigned alpha = (src_alpha * alpha_src >> 8) + (dest_alpha * alpha_dst >> 8);
    uint32_t result = (alpha > 255 ? 255u : alpha) << 24;
    unsigned src_mode = mode >> 8 & 15;
    if (src_mode >= 8 && src_mode <= 14) src_mode = 4;
    for (unsigned channel = 0; channel < 3; channel++) {
        const unsigned shift = channel * 8;
        const unsigned src = source >> shift & 255;
        const unsigned dst = expand_channel(rgb565_dest, channel == 0 ? 0 : channel == 1 ? 5 : 11,
                                            channel == 1 ? 6 : 5);
        const unsigned src_factor = blend_factor(src_mode, src_alpha, dest_alpha, dst, src_special);
        const unsigned unfogged = before_fog >> shift & 255;
        const unsigned dst_factor = blend_factor(mode >> 12 & 15, src_alpha, dest_alpha,
                                                 src, unfogged + 1);
        const unsigned out = (src * src_factor >> 8) + (dst * dst_factor >> 8);
        result |= (out > 255 ? 255 : out) << shift;
    }
    return result;
}

static int stipple_passes(voodoo_state *v, uint32_t mode, unsigned x, unsigned y)
{
    if (!(mode & FBZ_STIPPLE)) return 1;

    const uint32_t pattern = v->fbi[REG_STIPPLE];
    if (mode & FBZ_STIPPLE_PATTERN)
        return (pattern >> (((y & 3) << 3) | (~x & 7))) & 1;

    /* Test the high bit, then rotate the register for the next pixel. */
    const unsigned high = pattern >> 31;
    v->fbi[REG_STIPPLE] = (pattern << 1) | high;
    return high;
}

static void shade_fragment(voodoo_state *v, uint32_t mode, uint32_t path,
                           uint32_t iterated, uint32_t texel,
                           unsigned z, uint32_t fixed_z, unsigned depth, unsigned encoded_w,
                           unsigned w, unsigned color_pixel, unsigned aux_pixel,
                           unsigned x, unsigned y)
{
    const uint32_t sources[] = {iterated, texel, v->fbi[REG_COLOR1], 0};
    const uint32_t other_rgb = sources[path & 3];
    const unsigned other_alpha = sources[(path >> 2) & 3] >> 24;
    if ((mode & FBZ_CHROMA_KEY) && ((other_rgb ^ v->fbi[REG_CHROMA_KEY]) & 0xffffffu) == 0) {
        v->fbi[REG_CHROMA_FAIL]++;
        return;
    }

    uint32_t color = fbi_combine(path, iterated, texel, v->fbi[REG_COLOR0], other_rgb, other_alpha, z, w);
    const uint32_t alpha_mode = v->fbi[REG_ALPHA_MODE];
    if (((mode & FBZ_ALPHA_MASK) && !(color & 0x01000000u)) ||
        ((alpha_mode & 1) && !depth_passes((alpha_mode >> 1) & 7, color >> 24, alpha_mode >> 24))) {
        v->fbi[REG_ALPHA_FAIL]++;
        return;
    }

    const int valid_color = color_pixel < VOODOO_FB_PIXELS;
    const int valid_aux = aux_pixel < VOODOO_FB_PIXELS;
    const uint32_t before_fog = color;
    if (v->fbi[REG_FOG_MODE] & 1) color = fog_pixel(v, color, fixed_z, (uint16_t)encoded_w);
    if (alpha_mode & 0x10) {
        const unsigned dst_alpha = (mode & FBZ_ALPHA_PLANES) && valid_aux ? v->framebuffer[aux_pixel] & 255 : 255;
        color = blend_pixel(alpha_mode, color, before_fog,
                            valid_color ? v->framebuffer[color_pixel] : 0, dst_alpha);
    }
    if ((mode & FBZ_COLOR_WRITE) && valid_color)
        v->framebuffer[color_pixel] = rgb565(mode, (color >> 16) & 255, (color >> 8) & 255, color & 255, x, y);
    if ((mode & FBZ_AUX_WRITE) && valid_aux)
        v->framebuffer[aux_pixel] = (uint16_t)((mode & FBZ_ALPHA_PLANES) ? color >> 24 : depth);
    v->fbi[REG_PIXELS_OUT]++;
}

static void draw_triangle(voodoo_state *v, unsigned tmu_count)
{
    const uint32_t mode = v->fbi[REG_FBZ_MODE];
    const uint32_t path = v->fbi[REG_COLOR_PATH];
    unsigned units = (path & (1u << 27)) ? tmu_count : 0;
    uint32_t disabled_texel = 0;
    if (units) {
        const unsigned diagnostic_blue = tmu_count > 1 ? 0xd1 : 0x11;
        if (v->tmu[0][TMU_INIT1] & TMU_INIT1_DISABLE) {
            units = 0;
            disabled_texel = diagnostic_blue;
        } else if (units == 2 && (v->tmu[1][TMU_INIT1] & TMU_INIT1_DISABLE)) {
            units = 1;
            disabled_texel = diagnostic_blue;
        }
    }
    const unsigned fog_mode = v->fbi[REG_FOG_MODE];
    const int use_w_depth = (mode & FBZ_W_DEPTH) || ((fog_mode & 0x39) == 1);
    const int use_w = use_w_depth || ((path >> 5 & 3) == 3);

    const unsigned pitch = stride(v);
    const int origin = (int)(v->fbi[REG_FBI_INIT3] >> 22);
    int left = 0, right = (int)pitch, top = 0, bottom = 1024;
    if (mode & FBZ_CLIP) {
        left = (int)(v->fbi[REG_CLIP_X] >> 16) & 0x3ff;
        const int clip_right = (int)(v->fbi[REG_CLIP_X] & 0x3ff);
        if (right > clip_right) right = clip_right;
        top = (int)(v->fbi[REG_CLIP_Y] >> 16) & 0x3ff;
        bottom = (int)(v->fbi[REG_CLIP_Y] & 0x3ff);
        if (mode & FBZ_Y_INVERT) {
            /* Clip coordinates are always relative to the top of the display. */
            const int first = origin + 1 - bottom;
            bottom = origin + 1 - top;
            top = first < 0 ? 0 : first;
        }
    }
    int32_t min_y = v->vertex[0][1], max_y = min_y;
    for (unsigned i = 1; i < 3; i++) {
        if (v->vertex[i][1] < min_y) min_y = v->vertex[i][1];
        if (v->vertex[i][1] > max_y) max_y = v->vertex[i][1];
    }
    const int64_t first_row = ceil_ratio((int64_t)min_y - 8, 16);
    const int64_t last_row = ceil_ratio((int64_t)max_y - 8, 16);
    if (first_row > top) top = (int)first_row;
    if (last_row < bottom) bottom = (int)last_row;
    if (left >= right || top >= bottom) return;

    const unsigned color_base = buffer_offset(v, draw_buffer(v, mode));
    const unsigned aux_base = buffer_offset(v, buffer_count(v));
    struct texture_stage stages[2];
    for (unsigned unit = 0; unit < units; unit++) {
        const uint32_t *regs = v->tmu[unit];
        struct texture_stage *stage = &stages[unit];
        stage->ram = v->texture_ram[unit];
        stage->mode = regs[TMU_MODE];
        stage->lod = regs[TMU_LOD];
        const unsigned ncc_bank = (stage->mode >> 5) & 1;
        stage->ncc_y = regs + TMU_NCC0 + ncc_bank * TMU_NCC_WORDS;
        stage->ncc_coefficients = v->ncc_coefficients[unit][ncc_bank];
        stage->palette = v->texture_palette[unit];
        unsigned width, height;
        texture_dimensions(stage->lod, &width, &height);
        const unsigned bytes = stage->mode & 0x800 ? 2 : 1;
        for (unsigned level = 0; level < 9; level++) {
            stage->levels[level] = (struct texture_level){
                texture_level_base(regs, level, width, height, bytes),
                mip_dimension(width, level), mip_dimension(height, level),
            };
        }
    }
    for (int y = top; y < bottom; y++) {
        const int32_t center_y = y * 16 + 8;
        int64_t crossings[3];
        unsigned count = 0;
        for (unsigned edge = 0; edge < 3; edge++) {
            const int32_t *a = v->vertex[edge];
            const int32_t *b = v->vertex[(edge + 1) % 3];
            if (a[1] > b[1]) {
                const int32_t *tmp = a;
                a = b;
                b = tmp;
            }
            if (center_y < a[1] || center_y >= b[1]) continue;
            crossings[count++] = edge_column(a, b, center_y);
        }
        if (count != 2) continue;
        int64_t start = crossings[0], end = crossings[1];
        if (start > end) {
            start = crossings[1];
            end = crossings[0];
        }
        if (start < left) start = left;
        if (end > right) end = right;
        if (start >= end) continue;

        const unsigned row = (mode & FBZ_Y_INVERT) ? origin - (unsigned)y : (unsigned)y;
        v->fbi[REG_PIXELS_IN] += (uint32_t)(end - start);
        if (row >= 1024) continue;
        const unsigned row_offset = row * pitch;
        const int64_t dy = (int64_t)center_y - v->vertex[0][1];
        const int64_t dx = start * 16 + 8 - v->vertex[0][0];
        uint32_t interpolant[5];
        for (unsigned c = 0; c < 5; c++)
            interpolant[c] = plane_at(v, c, dx, dy);
        double w = 0;
        if (use_w) w = v->w_plane[0] + (v->w_plane[1] * dx + v->w_plane[2] * dy) / 16;
        double stw[2][3];
        for (unsigned unit = 0; unit < units; unit++) {
            const double (*plane)[3] = v->texture_plane[unit];
            for (unsigned c = 0; c < 3; c++)
                stw[unit][c] = plane[0][c] + (plane[1][c] * dx + plane[2][c] * dy) / 16;
        }
        for (unsigned x = (unsigned)start; x < (unsigned)end; x++) {
            if (stipple_passes(v, mode, x, (unsigned)y)) {
                const unsigned aux_pixel = aux_base + row_offset + x;
                const unsigned z = clamp_fixed(interpolant[3], 0xffff);
                const unsigned encoded_w = use_w_depth ? w_depth(w) : 0;
                /* Compare unbiased W with the carry intact. The
                 * auxiliary write truncates it, and only biasing saturates. */
                unsigned depth = (mode & FBZ_W_DEPTH) ? encoded_w : z;
                if (mode & FBZ_DEPTH_BIAS) {
                    int biased_depth = (int)depth + signed_field(v->fbi[REG_ZA_COLOR], 16);
                    if (biased_depth < 0) biased_depth = 0;
                    if (biased_depth > 0xffff) biased_depth = 0xffff;
                    depth = (unsigned)biased_depth;
                }
                if (!(mode & FBZ_DEPTH_TEST) || depth_passes((mode >> 5) & 7,
                    (mode & FBZ_COMPARE_CONSTANT) ? v->fbi[REG_ZA_COLOR] & 0xffff : depth,
                    aux_pixel < VOODOO_FB_PIXELS ? v->framebuffer[aux_pixel] : 0xffff)) {
                    uint32_t texel = disabled_texel;
                    for (unsigned stage = units; stage > 0; stage--) {
                        const unsigned u = stage - 1;
                        const double (*plane)[3] = v->texture_plane[u];
                        const uint32_t local = texture_sample(&stages[u], stw[u], plane[1], plane[2]);
                        texel = texture_combine(stages[u].mode, local, texel);
                    }
                    const uint32_t iterated = (clamp_fixed(interpolant[4], 255) << 24) |
                        (clamp_fixed(interpolant[0], 255) << 16) |
                        (clamp_fixed(interpolant[1], 255) << 8) | clamp_fixed(interpolant[2], 255);
                    shade_fragment(v, mode, path, iterated, texel, z, interpolant[3], depth,
                                   encoded_w, (unsigned)fmin(fmax(w, 0), 255),
                                   color_base + row_offset + x, aux_pixel, x, (unsigned)y);
                } else {
                    v->fbi[REG_DEPTH_FAIL]++;
                }
            }
            for (unsigned c = 0; c < 5; c++) interpolant[c] += (uint32_t)v->plane[1][c];
            if (use_w) w += v->w_plane[1];
            for (unsigned unit = 0; unit < units; unit++)
                for (unsigned c = 0; c < 3; c++) stw[unit][c] += v->texture_plane[unit][1][c];
        }
    }
}

static uint32_t reverse_bytes(uint32_t value, unsigned size)
{
    uint32_t result = 0;
    for (unsigned i = 0; i < size; i++) {
        result = (result << 8) | (value & 0xffu);
        value >>= 8;
    }
    return result;
}

/* SST-1 exposes word and byte swapping independently for each direction. */
static uint32_t lfb_swizzle(uint32_t value, unsigned swap)
{
    if (swap & 1) value = (value << 16) | (value >> 16);
    if (swap & 2) value = reverse_bytes(value, 4);
    return value;
}

static uint32_t lfb_read(const voodoo_state *v, uint32_t offset)
{
    const uint32_t mode = v->fbi[REG_LFB_MODE];
    const unsigned select = (mode >> 6) & 3;
    unsigned buffer = v->front_buffer;
    if (select == 1) buffer = back_buffer(v);
    if (select == 2) buffer = buffer_count(v);
    const unsigned pixel = lfb_pixel(v, offset, buffer);
    if (pixel >= VOODOO_FB_PIXELS - 1) return UINT32_MAX;
    uint32_t value = v->framebuffer[pixel] | (uint32_t)v->framebuffer[pixel + 1] << 16;
    if (select != 2 && (mode & (1u << 9))) {
        /* Select BGR565 in both pixels before word and byte swapping. */
        value = ((value & 0x001f001fu) << 11) | (value & 0x07e007e0u) |
                ((value & 0xf800f800u) >> 11);
    }
    return lfb_swizzle(value, mode >> 15);
}

static uint32_t lfb_decode_color(unsigned format, unsigned order, uint32_t value)
{
    unsigned alpha = 255;
    unsigned red, green, blue;
    if (format == 4 || format == 5) {
        if (order & 2) value = (value >> 8) | (value << 24);
        red = (value >> 16) & 255;
        green = (value >> 8) & 255;
        blue = value & 255;
        if (format == 5) alpha = value >> 24;
    } else {
        const int is565 = format == 0 || format == 12;
        if (!is565 && (order & 2))
            value = (value >> 1) | ((value & 1) << 15);
        red = expand_channel(value, is565 ? 11 : 10, 5);
        green = expand_channel(value, 5, is565 ? 6 : 5);
        blue = expand_channel(value, 0, 5);
        if (format == 2 || format == 14) alpha = (value & 0x8000) ? 255 : 0;
    }
    if (order & 1) {
        const unsigned saved = red;
        red = blue;
        blue = saved;
    }
    return (alpha << 24) | (red << 16) | (green << 8) | blue;
}

static void lfb_write(voodoo_state *v, uint32_t offset, uint32_t value, uint32_t mask)
{
    const uint32_t mode = v->fbi[REG_LFB_MODE];
    const uint32_t fbz = v->fbi[REG_FBZ_MODE];
    const unsigned format = mode & 15;
    const int paired = format <= 2 || format == 15;
    const int packed_depth = format >= 12 && format <= 14;
    if (!paired && !packed_depth && format != 4 && format != 5) return;

    const int pipeline = (mode & 0x100) != 0;
    const unsigned order = (mode >> 9) & 3;
    const unsigned row_shift = paired ? 11 : 12;
    const unsigned x = paired ? (offset >> 1) & 0x3fe : (offset >> 2) & 0x3ff;
    const unsigned y = (offset >> row_shift) & 0x3ff;
    const unsigned origin = v->fbi[REG_FBI_INIT3] >> 22;
    const int invert_y = pipeline ? (fbz & FBZ_Y_INVERT) != 0 : (mode & 0x2000) != 0;
    const unsigned row = invert_y ? origin - y : y;
    const unsigned pitch = stride(v);
    if (row >= 1024 || x >= pitch) return;

    unsigned buffer = v->front_buffer;
    if (pipeline) buffer = draw_buffer(v, fbz);
    else if ((mode & 0x30) == 0x10) buffer = back_buffer(v);
    const unsigned color_base = buffer_offset(v, buffer) + row * pitch + x;
    const unsigned aux_base = buffer_offset(v, buffer_count(v)) + row * pitch + x;
    /* Single RGB888 and ARGB8888 pixels ignore the word swap bit. */
    const unsigned swap = (mode >> 11) & (paired || packed_depth ? 3u : 2u);
    value = lfb_swizzle(value, swap);
    mask = lfb_swizzle(mask, swap);

    for (unsigned lane = 0; lane < (paired ? 2u : 1u) && x + lane < pitch; lane++) {
        const unsigned shift = lane * 16;
        const unsigned color_pixel = color_base + lane;
        const unsigned aux_pixel = aux_base + lane;
        const int color_present = format != 15 &&
            (paired || packed_depth ? (mask & (0xffffu << shift)) != 0 : mask != 0);
        const int depth_present = (packed_depth && (mask >> 16) != 0) ||
                                  (format == 15 && (mask & (0xffffu << shift)) != 0);
        const unsigned z = depth_present ? value >> (packed_depth ? 16 : shift) & 0xffff :
                                           v->fbi[REG_ZA_COLOR] & 0xffff;
        const uint32_t sample = paired || packed_depth ? value >> shift & 0xffff : value;
        if (!color_present && !depth_present) continue;
        const int has_alpha = color_present && (format == 2 || format == 5 || format == 14);
        uint32_t color = color_present ? lfb_decode_color(format, order, sample) : v->fbi[REG_COLOR1];
        if (!has_alpha)
            color = (color & 0xffffffu) | (v->fbi[REG_ZA_COLOR] & 0xff000000u);
        if (!pipeline) {
            if (color_present && color_pixel < VOODOO_FB_PIXELS) {
                if (format == 0 && !(order & 1) && !(fbz & FBZ_DITHER)) {
                    v->framebuffer[color_pixel] = (uint16_t)sample;
                } else {
                    v->framebuffer[color_pixel] = rgb565(fbz, color >> 16 & 255, color >> 8 & 255,
                                                       color & 255, x + lane, y);
                }
            }
            if (aux_pixel < VOODOO_FB_PIXELS) {
                if (fbz & FBZ_ALPHA_PLANES) {
                    if (has_alpha)
                        v->framebuffer[aux_pixel] = (uint16_t)(color >> 24);
                } else if (depth_present) {
                    v->framebuffer[aux_pixel] = (uint16_t)z;
                }
            }
            v->fbi[REG_PIXELS_OUT]++;
            continue;
        }
        if (fbz & FBZ_CLIP) {
            const uint32_t horizontal = v->fbi[REG_CLIP_X];
            const uint32_t vertical = v->fbi[REG_CLIP_Y];
            if (x + lane < ((horizontal >> 16) & 1023) || x + lane >= (horizontal & 1023) ||
                row < ((vertical >> 16) & 1023) || row >= (vertical & 1023)) continue;
        }
        if (!stipple_passes(v, fbz, x + lane, y)) continue;
        const unsigned w = (mode & 0x4000) ? v->fbi[REG_ZA_COLOR] & 0xffff : z;
        const unsigned encoded_w = w_depth(w / 65536.0);
        int depth = (int)z;
        if (fbz & FBZ_DEPTH_BIAS) depth += signed_field(v->fbi[REG_ZA_COLOR], 16);
        if (depth < 0) depth = 0;
        if (depth > 0xffff) depth = 0xffff;
        const unsigned compared = (fbz & FBZ_COMPARE_CONSTANT) ? v->fbi[REG_ZA_COLOR] & 0xffff : (unsigned)depth;
        if ((fbz & FBZ_DEPTH_TEST) && !depth_passes((fbz >> 5) & 7, compared,
            aux_pixel < VOODOO_FB_PIXELS ? v->framebuffer[aux_pixel] : 0xffff)) {
            v->fbi[REG_DEPTH_FAIL]++;
            continue;
        }
        /* LFB pixels already supply the combined color. */
        shade_fragment(v, fbz, 0, color, 0, z, z << 12, (unsigned)depth, encoded_w, 0,
                       color_pixel, aux_pixel, x + lane, y);
    }
}

static void dac_write(voodoo_state *v, uint32_t value)
{
    const unsigned reg = (value >> 8) & 7;
    const uint8_t byte = (uint8_t)value;
    if (value & 0x800) {
        switch (reg) {
        case 4: v->dac_readback = (uint8_t)((v->dac_write_pos / 2) & 15); break;
        case 5: v->dac_readback = v->dac_indexed[v->dac_read_pos++ & 31]; break;
        case 7: v->dac_readback = (uint8_t)((v->dac_read_pos / 2) & 15); break;
        default: v->dac_readback = v->dac[reg]; break;
        }
    } else {
        switch (reg) {
        case 4: v->dac_write_pos = (byte & 15u) * 2; break;
        case 5: v->dac_indexed[v->dac_write_pos++ & 31] = byte; break;
        case 7: v->dac_read_pos = (byte & 15u) * 2; break;
        default: v->dac[reg] = byte; break;
        }
    }
}

static unsigned visible_lines(const voodoo_state *v)
{
    const unsigned lines = (v->fbi[REG_VIDEO_DIMENSIONS] >> 16) & 0x3ff;
    return lines ? lines : 480;
}

static unsigned total_lines(const voodoo_state *v, unsigned visible)
{
    const uint32_t vsync = v->fbi[REG_VSYNC];
    const unsigned sync = (vsync >> 16) & 0xfff;
    const unsigned total = sync ? (vsync & 0xfff) + sync
                                : visible + ((v->fbi[REG_BACK_PORCH] >> 16) & 0xff) + 20;
    return total > visible ? total : visible + 45;
}

/* Scan line zero is the top of the image. The DAC sync pulse begins
 * after the front porch and ends at the start of the back porch. */
static unsigned sync_start(const voodoo_state *v, unsigned visible)
{
    const unsigned off = (v->fbi[REG_VSYNC] >> 16) & 0xfff;
    const unsigned porch = (v->fbi[REG_BACK_PORCH] >> 16) & 255;
    if (!(v->fbi[REG_VSYNC] & 0xfff) || off < visible + porch) return visible;
    return off - porch;
}

static unsigned sync_end(const voodoo_state *v, unsigned total)
{
    const unsigned on = v->fbi[REG_VSYNC] & 0xfff;
    const unsigned start = sync_start(v, visible_lines(v));
    return on && start + on <= total ? start + on : total;
}

static unsigned video_frame_period(const voodoo_state *v, unsigned clock_hz, unsigned lines)
{
    const unsigned hsync = v->fbi[REG_HSYNC];
    const unsigned vsync = v->fbi[REG_VSYNC];
    const unsigned pll_control = v->dac_indexed[28];
    /* Glide programs the ICS DAC's VCLK0 slot for the active video mode. */
    if (hsync && vsync && (pll_control & 0x27) == 0x20) {
        const unsigned columns = (hsync & 0xff) + ((hsync >> 16) & 0x3ff) + 2;
        const unsigned m = (v->dac_indexed[0] & 0x7f) + 2;
        const unsigned n = (v->dac_indexed[1] & 0x1f) + 2;
        const unsigned p = (v->dac_indexed[1] >> 5) & 3;
        const unsigned divisor = (v->dac[6] & 0x20) ? 2 : 1;
        const uint64_t numerator = (uint64_t)clock_hz * columns * lines * n * (1u << p) * divisor;
        const uint64_t period = numerator / (14318180u * (uint64_t)m);
        if (period >= clock_hz / 240 && period <= clock_hz / 20)
            return (unsigned)period;
    }
    return clock_hz / 60;
}

static unsigned scanline(const voodoo_state *v, unsigned total)
{
    if (!v->frame_period) return 0;
    const uint64_t phase = (v->clocks - v->frame_start) % v->frame_period;
    return (unsigned)(phase * total / v->frame_period);
}

static unsigned memory_fifo_capacity(const voodoo_state *v)
{
    if (!(v->fbi[REG_FBI_INIT0] & FBI_MEM_FIFO)) return 0;
    const uint32_t layout = v->fbi[REG_FBI_INIT4];
    const unsigned first = (layout >> 8) & 1023;
    const unsigned last = (layout >> 18) & 1023;
    if (last < first) return 0;
    /* Each 4 KiB page stores 512 address/data pairs. */
    const unsigned entries = (last - first + 1) * 512;
    return entries > VOODOO_FIFO_LIMIT ? VOODOO_FIFO_LIMIT : entries;
}

int voodoo_fifo_full(const voodoo_state *v)
{
    return v->queue_count >= VOODOO_FIFO_LIMIT ||
           v->queue_count - v->memory_entries >= PCI_ENTRIES;
}

uint32_t voodoo_status(const voodoo_state *v)
{
    const unsigned visible = visible_lines(v);
    const unsigned total = total_lines(v, visible);
    const size_t pending = v->queued_swaps + (v->retraces_to_swap != 0);
    const size_t pci_used = v->queue_count - v->memory_entries;
    const unsigned capacity = memory_fifo_capacity(v);
    const unsigned free_entries = capacity - (unsigned)v->memory_entries;
    const uint32_t fifo_free = capacity && free_entries < 0xffff ? free_entries : 0xffff;
    uint32_t status = voodoo_fifo_full(v) ? 0 : PCI_ENTRIES - (unsigned)pci_used;
    if (status > 63) status = 63;
    const unsigned line = scanline(v, total);
    if (line < sync_start(v, visible) || line >= sync_end(v, total)) status |= 0x40;
    if (v->retraces_to_swap || v->queue_count) status |= 0x380;
    return status | v->front_buffer << 10 | fifo_free << 12 |
           (uint32_t)(pending > 7 ? 7 : pending) << 28;
}

static uint32_t register_read(const voodoo_state *v, unsigned reg, uint8_t init_enable)
{
    if (reg >= REG_TMU_FIRST) return v->tmu[0][reg - REG_TMU_FIRST];
    switch (reg) {
    case REG_STATUS:
        return voodoo_status(v);
    case REG_VRETRACE: {
        const unsigned visible = visible_lines(v);
        const unsigned total = total_lines(v, visible);
        const unsigned line = scanline(v, total);
        if (line >= sync_start(v, visible) && line < sync_end(v, total)) return 0;
        return ((total - sync_end(v, total) + line) % total) & 0xfff;
    }
    case REG_FBI_INIT2:
        if (init_enable & 4) return v->dac_readback;
        break;
    case REG_FBI_INIT3:
        if (init_enable & 4) return 0;
        break;
    default:
        if (reg >= REG_PIXELS_IN && reg < REG_PIXELS_IN + 5)
            return v->fbi[reg] & 0x00ffffffu;
        break;
    }
    return v->fbi[reg];
}

static unsigned register_address(const voodoo_state *v, uint32_t offset)
{
    unsigned reg = (offset >> 2) & 0xff;
    /* With triRegisterRemap enabled, the alternate write aperture groups
     * each interpolant with its X and Y derivatives. Reads keep native order. */
    if ((offset & 0x200000u) && (v->fbi[REG_FBI_INIT3] & 1) && reg < 0x40) {
        const unsigned component_group = reg & 0x1f;
        if (component_group >= 8) {
            const unsigned slot = component_group - 8;
            reg = (reg & 0x20) + 8 + slot / 3 + (slot % 3) * 8;
        }
    }
    return (offset & 0x3c00u) | (reg << 2);
}

static void spill_pci_fifo(voodoo_state *v);

static void register_write(voodoo_state *v, uint32_t offset, uint32_t value,
                           uint8_t init_enable, unsigned tmu_count)
{
    const unsigned reg = (offset >> 2) & 0xff;
    const unsigned selector = (offset >> 10) & 15;
    const unsigned chips = selector ? selector : 15;
    if (reg >= REG_TMU_FIRST) {
        for (unsigned unit = 0; unit < tmu_count; unit++) {
            if (!(chips & (2u << unit))) continue;
            const unsigned index = reg - REG_TMU_FIRST;
            v->tmu[unit][index] = value;
            if (index < TMU_NCC0 || index >= TMU_NCC0 + 2 * TMU_NCC_WORDS) continue;
            const unsigned table = (index - TMU_NCC0) / TMU_NCC_WORDS;
            const unsigned slot = (index - TMU_NCC0) % TMU_NCC_WORDS;
            if (slot < 4) continue;
            /* Palette uploads share the NCC0 I/Q ports but leave the
             * coefficients intact. The raw bus value is still latched. */
            if (table == 0 && (value >> 31)) {
                const unsigned entry = ((value >> 23) & 0xfe) | (slot & 1);
                v->texture_palette[unit][entry] = value & 0xffffffu;
            } else {
                v->ncc_coefficients[unit][table][slot - 4] = value;
            }
        }
        return;
    }
    if ((reg >= 2 && reg < 0x20) || (reg >= 0x22 && reg < 0x40)) {
        triangle_setup(v, reg, value, chips, tmu_count);
        return;
    }
    if (!(chips & 1)) return;
    switch (reg) {
    case REG_STATUS: case REG_VRETRACE:
        return;
    case REG_TRIANGLE: case REG_FTRIANGLE:
        draw_triangle(v, tmu_count);
        return;
    case REG_FASTFILL:
        fastfill(v);
        return;
    case REG_SWAP:
        if (value & 1) {
            const unsigned interval = (value >> 1) & 0xff;
            v->retraces_to_swap = interval > v->retraces_since_swap
                                ? interval + 1 - v->retraces_since_swap : 1;
        } else {
            v->retraces_to_swap = 0;
            swap_buffers(v);
        }
        return;
    case REG_NOP:
        if (value & 1) memset(&v->fbi[REG_PIXELS_IN], 0, 5 * sizeof(uint32_t));
        return;
    case REG_FBI_INIT0: case REG_FBI_INIT1: case REG_FBI_INIT2:
    case REG_FBI_INIT3: case REG_FBI_INIT4:
        if (!(init_enable & INIT_WRITE_ENABLE)) return;
        v->fbi[reg] = value;
        if (reg == REG_FBI_INIT0) {
            if (value & (FBI_GRAPHICS_RESET | FBI_FIFO_RESET))
                v->queue_head = v->queue_count = v->queued_swaps = v->memory_entries = 0;
            if (value & FBI_GRAPHICS_RESET) {
                v->retraces_to_swap = 0;
                v->retraces_since_swap = 0;
                memset(&v->fbi[REG_PIXELS_IN], 0, 5 * sizeof(uint32_t));
            }
        }
        if (v->front_buffer >= buffer_count(v)) v->front_buffer = 0;
        if (reg == REG_FBI_INIT0 || reg == REG_FBI_INIT4) {
            v->memory_entries = 0;
            spill_pci_fifo(v);
        }
        return;
    case REG_CLUT: {
        const unsigned index = (value >> 24) & 63;
        if (index <= 32 && !(v->fbi[REG_FBI_INIT1] & 0x100)) {
            v->clut_programmed = 1;
            v->clut[index] = value & 0xffffff;
        }
        return;
    }
    case REG_DAC:
        dac_write(v, value);
        v->fbi[reg] = value;
        return;
    default:
        if (reg >= REG_PIXELS_IN && reg < REG_PIXELS_IN + 5) return;
        if (reg >= VOODOO_FOG_FIRST_REG && reg < VOODOO_FOG_FIRST_REG + VOODOO_FOG_WORDS)
            v->fog_table[reg - VOODOO_FOG_FIRST_REG] = value;
        v->fbi[reg] = value;
        return;
    }
}

static int is_swap(uint32_t offset)
{
    const unsigned selector = (offset >> 10) & 15;
    return offset < LFB_BASE && (!selector || (selector & 1)) && ((offset >> 2) & 0xff) == REG_SWAP;
}

static int immediate_register(uint32_t offset)
{
    if (offset >= LFB_BASE) return 0;
    switch ((offset >> 2) & 0xff) {
    case REG_FBI_INIT0: case REG_FBI_INIT1: case REG_FBI_INIT2:
    case REG_FBI_INIT3: case REG_FBI_INIT4:
    case REG_BACK_PORCH: case REG_VIDEO_DIMENSIONS: case REG_HSYNC: case REG_VSYNC:
    case REG_CLUT: case REG_DAC:
        return 1;
    default:
        return 0;
    }
}

static unsigned mip_dimension(unsigned base, unsigned level)
{
    const unsigned dimension = base >> level;
    return dimension ? dimension : 1;
}

static uint32_t texture_level_base(const uint32_t *regs, unsigned level,
                                   unsigned width, unsigned height, unsigned texel_bytes)
{
    const uint32_t lod = regs[TMU_LOD];
    const unsigned split = (lod >> 19) & 1;
    const unsigned parity = (lod >> 18) & 1;
    static const unsigned base_register[] = {
        TMU_BASE, TMU_BASE_1, TMU_BASE_2, TMU_BASE_3_8,
    };
    const unsigned base_index = (lod & (1u << 24)) ? (level < 3 ? level : 3) : 0;
    uint32_t base = (regs[base_register[base_index]] & 0x7ffff) * 8;
    /* Split chains consume space only for their selected parity. The
     * aperture still accepts writes for either parity at the computed base. */
    for (unsigned i = 0; i < level; i++) {
        if (split && (i & 1) != parity) continue;
        unsigned texels = mip_dimension(width, i) * mip_dimension(height, i);
        if (texels < 4) texels = 4;
        base += texels * texel_bytes;
    }
    return base;
}

static void texture_write(voodoo_state *v, struct voodoo_write_entry entry,
                          unsigned tmu_count)
{
    const unsigned unit = (entry.offset >> 21) & 3;
    const unsigned level = (entry.offset >> 17) & 15;
    if (unit >= 2 || unit >= tmu_count || level > 8) return;
    uint8_t *ram = v->texture_ram[unit];
    if (!ram) return;

    const uint32_t *regs = v->tmu[unit];
    const uint32_t lod = regs[TMU_LOD];
    const uint32_t mode = regs[TMU_MODE];
    const unsigned texel_bytes = (mode & 0x800) ? 2 : 1;
    unsigned width, height;
    texture_dimensions(lod, &width, &height);
    const unsigned row = (entry.offset >> 9) & 0xff;
    unsigned x = (entry.offset >> 2) & 0x7f;
    if (texel_bytes == 1)
        x = (mode & 0x80000000u) ? (x & 0x3f) * 4 : (x & 0x7e) * 2;
    else
        x *= 2;

    const uint32_t base = texture_level_base(regs, level, width, height, texel_bytes);
    const uint32_t dest = base + (row * mip_dimension(width, level) + x) * texel_bytes;
    uint32_t value = entry.value;
    if (lod & 0x02000000u) value = reverse_bytes(value, 4);
    if (lod & 0x04000000u) value = (value << 16) | (value >> 16);

    /* The uploader writes a complete dword. Narrow bus writes have
     * already zeroed the unused lanes and the access mask is ignored here. */
    for (unsigned byte = 0; byte < 4; byte++)
        ram[(dest + byte) & (VOODOO_TEXTURE_BYTES - 1)] = (uint8_t)(value >> (8 * byte));
}

static void execute_write(voodoo_state *v, struct voodoo_write_entry entry,
                          uint8_t init_enable, unsigned tmu_count)
{
    if (entry.offset < LFB_BASE)
        register_write(v, entry.offset, entry.value, init_enable, tmu_count);
    else if (entry.offset < TEXTURE_BASE)
        lfb_write(v, entry.offset, entry.value, entry.mask);
    else if (entry.offset < VOODOO_BAR_SIZE)
        texture_write(v, entry, tmu_count);
}

/* Derive the split from the ordered writes and active register values so
 * replaying a checkpoint reconstructs the same PCI and memory free space. */
static void spill_pci_fifo(voodoo_state *v)
{
    const uint32_t control = v->fbi[REG_FBI_INIT0];
    const unsigned capacity = memory_fifo_capacity(v);
    if (!capacity) return;
    const uint32_t layout = v->fbi[REG_FBI_INIT4];
    const unsigned threshold = (layout >> 2) & 63;
    const unsigned burst = PCI_ENTRIES - threshold;
    const size_t target = v->queue_count / burst * burst;
    while (v->memory_entries < target && v->memory_entries < capacity) {
        const size_t index = (v->queue_head + v->memory_entries) % v->queue_capacity;
        const uint32_t offset = v->queue[index].offset;
        if (offset >= TEXTURE_BASE) {
            if (!(control & FBI_MEM_TEXTURE)) break;
        } else if (offset >= LFB_BASE && !(control & FBI_MEM_LFB)) {
            break;
        }
        ++v->memory_entries;
    }
}

static int enqueue_write(voodoo_state *v, struct voodoo_write_entry entry)
{
    if (v->queue_count >= VOODOO_QUEUE_LIMIT) return -1;
    if (v->queue_count == v->queue_capacity) {
        size_t capacity = v->queue_capacity ? v->queue_capacity * 2 : PCI_ENTRIES;
        if (capacity > VOODOO_QUEUE_LIMIT) capacity = VOODOO_QUEUE_LIMIT;
        struct voodoo_write_entry *queue = malloc(capacity * sizeof(entry));
        if (!queue) return -1;
        for (size_t i = 0; i < v->queue_count; i++)
            queue[i] = v->queue[(v->queue_head + i) % v->queue_capacity];
        free(v->queue);
        v->queue = queue;
        v->queue_capacity = capacity;
        v->queue_head = 0;
    }
    const size_t tail = (v->queue_head + v->queue_count) % v->queue_capacity;
    v->queue[tail] = entry;
    v->queue_count++;
    spill_pci_fifo(v);
    if (is_swap(entry.offset)) v->queued_swaps++;
    return 0;
}

int voodoo_restore_queued_write(voodoo_state *v, uint32_t offset, uint32_t value, uint32_t mask)
{
    if (offset >= VOODOO_BAR_SIZE || (offset & 3u)) return -1;
    return enqueue_write(v, (struct voodoo_write_entry){offset, value, mask});
}

static int swap_blocks(const voodoo_state *v, uint32_t offset)
{
    /* A third buffer can accept drawing until a second swap reaches the FIFO. */
    return v->retraces_to_swap && (buffer_count(v) == 2 || is_swap(offset));
}

static void retrace(voodoo_state *v, uint8_t init_enable, unsigned tmu_count)
{
    if (v->retraces_since_swap < 255) ++v->retraces_since_swap;
    if (v->retraces_to_swap) {
        if (--v->retraces_to_swap) return;
        swap_buffers(v);
    }
    while (v->queue_count) {
        const struct voodoo_write_entry entry = v->queue[v->queue_head];
        if (swap_blocks(v, entry.offset)) break;
        v->queue_head = (v->queue_head + 1) % v->queue_capacity;
        v->queue_count--;
        if (v->memory_entries) --v->memory_entries;
        if (is_swap(entry.offset)) v->queued_swaps--;
        execute_write(v, entry, init_enable, tmu_count);
    }
    if (v->queue_count) {
        v->memory_entries = 0;
        spill_pci_fifo(v);
    }
}

void voodoo_tick(voodoo_state *v, unsigned clocks, unsigned clock_hz,
                 uint8_t init_enable, unsigned tmu_count)
{
    const uint64_t end = v->clocks + clocks;
    while (v->next_retrace <= end) {
        const unsigned visible = visible_lines(v);
        const unsigned total = total_lines(v, visible);
        const unsigned period = video_frame_period(v, clock_hz, total);
        if (!period) break;
        if (v->next_retrace) {
            v->clocks = v->next_retrace;
            retrace(v, init_enable, tmu_count);
        }
        v->frame_period = period;
        const uint64_t sync = ((uint64_t)sync_start(v, visible) * period + total - 1) / total;
        v->frame_start = v->clocks - v->clocks % period;
        v->next_retrace = v->frame_start + sync;
        if (v->next_retrace <= v->clocks) v->next_retrace += period;
    }
    v->clocks = end;
}

uint32_t voodoo_read(const voodoo_state *v, uint32_t offset, unsigned size,
                     uint8_t init_enable)
{
    if (size != 1 && size != 2 && size != 4) return UINT32_MAX;
    if (offset & (size - 1u)) {
        uint32_t result = 0;
        const unsigned half = size / 2;
        for (unsigned i = 0; i < size; i += half)
            result = (result << (half * 8)) | voodoo_read(v, offset + i, half, init_enable);
        return result;
    }
    uint32_t value = UINT32_MAX;
    if (offset < LFB_BASE)
        value = register_read(v, (offset >> 2) & 0xff, init_enable);
    else if (offset < TEXTURE_BASE)
        value = lfb_read(v, offset);
    return reverse_bytes(value >> ((offset & 3u) * 8), size);
}

int voodoo_read_pending(const voodoo_state *v, uint32_t offset, unsigned size)
{
    return (v->queue_count || v->retraces_to_swap) && offset < TEXTURE_BASE &&
           offset + size > LFB_BASE;
}

int voodoo_write(voodoo_state *v, uint32_t offset, unsigned size,
                 uint32_t value, uint8_t init_enable, unsigned tmu_count)
{
    if (size != 1 && size != 2 && size != 4) return -1;
    if (offset & (size - 1u)) {
        const unsigned half = size / 2;
        if (voodoo_write(v, offset, half, value >> (half * 8), init_enable, tmu_count)) return -1;
        return voodoo_write(v, offset + half, half, value, init_enable, tmu_count);
    }
    const unsigned shift = (offset & 3u) * 8;
    struct voodoo_write_entry entry = {
        .offset = offset & ~3u,
        .value = reverse_bytes(value, size) << shift,
        .mask = (UINT32_MAX >> ((4 - size) * 8)) << shift,
    };
    if (offset < LFB_BASE) {
        /* Resolve both SST-1 address aliases when the PCI write is accepted. */
        if ((offset & 0x200000u) && (v->fbi[REG_FBI_INIT0] & FBI_SWIZZLE_WRITES))
            entry.value = reverse_bytes(entry.value, 4);
        entry.offset = register_address(v, offset);
    }
    if ((init_enable & INIT_PCI_FIFO_ENABLE) && !immediate_register(entry.offset) &&
        (swap_blocks(v, entry.offset) || v->queue_count))
        return enqueue_write(v, entry);
    execute_write(v, entry, init_enable, tmu_count);
    return 0;
}
