#include "system_text.h"

#include <pango/pangocairo.h>
#include <math.h>
#include <string.h>

unsigned host_system_line(const char *text, size_t length, int title, uint32_t ink,
                         uint32_t *pixels, unsigned stride, unsigned width, unsigned height, unsigned scale)
{
    if (!g_utf8_validate(text, (gssize)length, NULL)) return 0;
    PangoContext *context = pango_font_map_create_context(pango_cairo_font_map_get_default());
    PangoLayout *layout = pango_layout_new(context);
    PangoFontDescription *font = pango_font_description_new();
    pango_font_description_set_family(font, "sans-serif");
    pango_font_description_set_weight(font, title ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_font_description_set_absolute_size(font, (title ? 19 : 13) * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    pango_layout_set_single_paragraph_mode(layout, TRUE);
    pango_layout_set_text(layout, text, (int)length);
    int advance, line_height;
    pango_layout_get_pixel_size(layout, &advance, &line_height);

    if (pixels && width && height) {
        cairo_surface_t *surface = cairo_image_surface_create_for_data((unsigned char *)pixels,
            CAIRO_FORMAT_RGB24, (int)(width * scale), (int)(height * scale), (int)(stride * 4));
        cairo_t *cr = cairo_create(surface);
        cairo_scale(cr, scale, scale);
        cairo_set_source_rgb(cr, ((ink >> 16) & 255) / 255.0, ((ink >> 8) & 255) / 255.0, (ink & 255) / 255.0);
        cairo_move_to(cr, 0, ((title ? 24 : 16) - line_height) / 2.0);
        pango_cairo_show_layout(cr, layout);
        cairo_destroy(cr);
        cairo_surface_destroy(surface);
    }
    g_object_unref(layout);
    g_object_unref(context);
    return (unsigned)advance;
}

size_t host_system_grapheme(const char *text, size_t offset, int direction)
{
    if (!g_utf8_validate(text, -1, NULL)) return offset;
    const int count = (int)g_utf8_strlen(text, -1);
    int index = (int)g_utf8_pointer_to_offset(text, text + offset);
    if ((!index && direction < 0) || (index >= count && direction > 0)) return offset;
    PangoLogAttr *attrs = g_new0(PangoLogAttr, count + 1);
    pango_get_log_attrs(text, -1, -1, pango_language_get_default(), attrs, count + 1);
    do { index += direction; } while (index > 0 && index < count && !attrs[index].is_cursor_position);
    g_free(attrs);
    return (size_t)(g_utf8_offset_to_pointer(text, index) - text);
}

static char *fold_text(const char *text)
{
    if (!g_utf8_validate(text, -1, NULL)) return NULL;
    char *folded = g_utf8_casefold(text, -1);
    char *normalized = g_utf8_normalize(folded, -1, G_NORMALIZE_DEFAULT_COMPOSE);
    g_free(folded);
    return normalized;
}

int host_system_text_contains(const char *text, const char *query)
{
    char *line = fold_text(text), *needle = fold_text(query);
    const int found = line && needle && strstr(line, needle) != NULL;
    g_free(needle);
    g_free(line);
    return found;
}
