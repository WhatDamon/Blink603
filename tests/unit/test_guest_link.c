#include "guest_link.h"
#include <stdio.h>

static int failures;
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); ++failures; } } while (0)
#define CHECK_EQ(a, b) CHECK((a) == (b))

#include <string.h>

static unsigned decode(guest_link_frame *frame, const unsigned char *bytes, size_t count)
{
    unsigned messages = 0;
    for (size_t i = 0; i < count; ++i)
        messages += guest_link_receive(frame, bytes[i]);
    return messages;
}

int main(void)
{
    static const unsigned char sample[] = "中文テスト 한글\n~}";
    unsigned char wire[GUEST_LINK_WIRE_LIMIT];
    guest_link_frame frame = {0};
    size_t n = guest_link_encode(wire, GUEST_LINK_TEXT, 0x12345678u, 42, sample, sizeof sample - 1);
    CHECK(n > sizeof sample);
    CHECK_EQ(decode(&frame, wire, n), 1);
    CHECK_EQ(frame.type, GUEST_LINK_TEXT);
    CHECK_EQ(frame.session, 0x12345678u);
    CHECK_EQ(frame.sequence, 42);
    CHECK_EQ(frame.length, sizeof sample - 1);
    CHECK(memcmp(guest_link_payload(&frame), sample, sizeof sample - 1) == 0);
    CHECK(guest_link_valid_text(sample, sizeof sample - 1));
    CHECK(!guest_link_valid_text((const unsigned char *)"\xc0\x80", 2));
    CHECK(!guest_link_valid_text((const unsigned char *)"\xed\xa0\x80", 3));
    CHECK(!guest_link_valid_text((const unsigned char *)"a\0b", 3));
    if (n > 5) {
        wire[4] ^= 1;
        CHECK_EQ(decode(&frame, wire, n), 0);
        wire[4] ^= 1;
        CHECK_EQ(decode(&frame, wire, n / 2), 0);
        CHECK_EQ(decode(&frame, wire, n), 1);
    }
    return failures != 0;
}
