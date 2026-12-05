#include "host_instance_icons_data.inc"

enum { INSTANCE_ICON_SIZE = 26, INSTANCE_ICON_NATIVE_SIZE = 2 * INSTANCE_ICON_SIZE };

static void draw_instance_icon(struct panel p, unsigned x, unsigned y,
                               bebox_instance_icon icon, int hobbit, int cpu_603e)
{
    if (x + INSTANCE_ICON_SIZE > p.width || y + INSTANCE_ICON_SIZE > p.height) return;
    if (icon == BEBOX_ICON_AUTOMATIC || (unsigned)icon >= BEBOX_ICON_COUNT)
        icon = hobbit ? BEBOX_ICON_HOBBIT : cpu_603e ? BEBOX_ICON_PPC_603E : BEBOX_ICON_PPC_603;
    if (icon == BEBOX_ICON_CLASSIC) {
        const unsigned inset = (INSTANCE_ICON_SIZE - TOOLBAR_ICON_SIZE) / 2;
        dialog_box(p, x, y, INSTANCE_ICON_SIZE, INSTANCE_ICON_SIZE, dialog_border, dialog_bg);
        draw_toolbar_icon(p, x + inset, y + inset, ICON_WINDOW, dialog_accent);
        return;
    }

    /* Each run holds a count in the high byte and an RGB color in the low bytes. */
    uint32_t pixels[INSTANCE_ICON_NATIVE_SIZE][INSTANCE_ICON_NATIVE_SIZE];
    const uint32_t *runs = instance_icon_pixels[icon];
    unsigned count = 0;
    uint32_t color = 0;
    for (unsigned row = 0; row < INSTANCE_ICON_NATIVE_SIZE; ++row) {
        for (unsigned column = 0; column < INSTANCE_ICON_NATIVE_SIZE; ++column) {
            if (!count) {
                count = *runs >> 24;
                color = *runs++ | 0xff000000u;
            }
            pixels[row][column] = color;
            --count;
        }
    }
    if (p.scale == 2) {
        for (unsigned row = 0; row < INSTANCE_ICON_NATIVE_SIZE; ++row)
            memcpy(p.pixels + ((size_t)y * 2 + row) * p.stride + x * 2,
                   pixels[row], sizeof pixels[row]);
    } else {
        for (unsigned row = 0; row < INSTANCE_ICON_SIZE; ++row) {
            uint32_t *out = p.pixels + (size_t)(y + row) * p.stride + x;
            for (unsigned column = 0; column < INSTANCE_ICON_SIZE; ++column) {
                uint32_t rgb = 0xff000000u;
                for (unsigned shift = 0; shift < 24; shift += 8) {
                    const uint32_t a = pixels[2 * row][2 * column] >> shift & 255;
                    const uint32_t b = pixels[2 * row][2 * column + 1] >> shift & 255;
                    const uint32_t c = pixels[2 * row + 1][2 * column] >> shift & 255;
                    const uint32_t d = pixels[2 * row + 1][2 * column + 1] >> shift & 255;
                    rgb |= ((a + b + c + d + 2) / 4) << shift;
                }
                out[column] = rgb;
            }
        }
    }
}
