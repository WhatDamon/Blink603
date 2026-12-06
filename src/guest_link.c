#include "guest_link.h"

enum { FLAG = 0x7e, ESCAPE = 0x7d };

static void put32(unsigned char *dst, unsigned value)
{
    for (unsigned i = 0; i < 4; ++i) dst[i] = (unsigned char)(value >> (24 - 8 * i));
}

static unsigned get32(const unsigned char *src)
{
    unsigned value = 0;
    for (unsigned i = 0; i < 4; ++i) value = (value << 8) | src[i];
    return value;
}

static unsigned crc_byte(unsigned crc, unsigned char byte)
{
    crc ^= (unsigned)byte << 8;
    for (unsigned i = 0; i < 8; ++i)
        crc = ((crc << 1) ^ (crc & 0x8000 ? 0x1021 : 0)) & 0xffff;
    return crc;
}

static void emit(unsigned char **out, unsigned char byte)
{
    if (byte == ESCAPE || byte == FLAG) {
        *(*out)++ = ESCAPE;
        byte ^= 0x20;
    }
    *(*out)++ = byte;
}

size_t guest_link_encode(unsigned char *out, int type, unsigned session, unsigned sequence,
                         const unsigned char *payload, size_t length)
{
    if (length > GUEST_LINK_TEXT_LIMIT || (length && !payload)) return 0;
    unsigned char header[GUEST_LINK_HEADER] = {'B', '6', 1, (unsigned char)type};
    put32(header + 4, session);
    put32(header + 8, sequence);
    /* Length is derived from the delimiters. The final header byte is reserved. */
    unsigned char *next = out;
    *next++ = FLAG;
    unsigned crc = 0xffff;
    for (size_t i = 0; i < sizeof header + length; ++i) {
        const unsigned char byte = i < sizeof header ? header[i] : payload[i - sizeof header];
        crc = crc_byte(crc, byte);
        emit(&next, byte);
    }
    emit(&next, (unsigned char)(crc >> 8));
    emit(&next, (unsigned char)crc);
    *next++ = FLAG;
    return (size_t)(next - out);
}

int guest_link_receive(guest_link_frame *in, unsigned char byte)
{
    if (byte == FLAG) {
        const size_t count = in->active && !in->escaped ? in->used : 0;
        in->active = 1;
        in->escaped = 0;
        in->used = 0;
        const unsigned char *data = in->bytes;
        if (count < GUEST_LINK_HEADER + 2 || data[0] != 'B' || data[1] != '6' ||
            data[2] != 1 || data[12] != 0) return 0;
        unsigned crc = 0xffff;
        for (size_t i = 0; i < count; ++i) crc = crc_byte(crc, data[i]);
        if (crc) return 0;
        in->type = data[3];
        in->session = get32(data + 4);
        in->sequence = get32(data + 8);
        in->length = count - GUEST_LINK_HEADER - 2;
        return 1;
    }
    if (!in->active) return 0;
    if (!in->escaped && byte == ESCAPE) {
        in->escaped = 1;
    } else if (in->used == sizeof in->bytes) {
        in->active = 0;
    } else {
        in->bytes[in->used++] = in->escaped ? byte ^ 0x20 : byte;
        in->escaped = 0;
    }
    return 0;
}

int guest_link_valid_text(const unsigned char *text, size_t length)
{
    if (!text || !length || length > GUEST_LINK_TEXT_LIMIT) return 0;
    size_t i = 0;
    while (i < length) {
        unsigned scalar = text[i++];
        if (scalar == 0) return 0;
        if (scalar < 0x80) continue;
        unsigned tail, min;
        if (scalar >= 0xc2 && scalar <= 0xdf) {
            tail = 1; min = 0x80; scalar &= 0x1f;
        } else if (scalar >= 0xe0 && scalar <= 0xef) {
            tail = 2; min = 0x800; scalar &= 0xf;
        } else if (scalar >= 0xf0 && scalar <= 0xf4) {
            tail = 3; min = 0x10000; scalar &= 7;
        } else return 0;
        if (tail > length - i) return 0;
        while (tail--) {
            if ((text[i] & 0xc0) != 0x80) return 0;
            scalar = (scalar << 6) | (text[i++] & 0x3f);
        }
        if (scalar < min || scalar > 0x10ffff || (scalar >= 0xd800 && scalar <= 0xdfff)) return 0;
    }
    return 1;
}

int guest_link_valid_version(const unsigned char *text, size_t length)
{
    if (!text || !length || length > GUEST_LINK_VERSION_LIMIT) return 0;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char c = text[i];
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
            continue;
        if (!i || (c != '.' && c != '_' && c != '+' && c != '-')) return 0;
    }
    return 1;
}
