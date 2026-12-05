#ifndef BEBOX_SYSTEM_TEXT_H
#define BEBOX_SYSTEM_TEXT_H

#include <stddef.h>
#include <stdint.h>

#ifdef BEBOX_HAVE_SYSTEM_TEXT
/* A null destination measures the line in logical pixels. */
unsigned host_system_line(const char *text, size_t length, int title, uint32_t ink,
                          uint32_t *pixels, unsigned stride, unsigned width, unsigned height, unsigned scale);
size_t host_system_grapheme(const char *text, size_t offset, int direction);
int host_system_text_contains(const char *text, const char *query);
#endif

#endif
