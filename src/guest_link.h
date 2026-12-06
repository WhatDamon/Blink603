#ifndef BLINK603_GUEST_LINK_H
#define BLINK603_GUEST_LINK_H

#include <stddef.h>

#define BLINK603_GUEST_TOOLS_VERSION "1.1.0"
#define BLINK603_GUEST_TOOLS_DISC_PREFIX "BLINK603_TOOLS "
#define BLINK603_GUEST_TOOLS_DISC_ID BLINK603_GUEST_TOOLS_DISC_PREFIX BLINK603_GUEST_TOOLS_VERSION
#define BLINK603_GUEST_DAEMON_SIGNATURE "application/x-vnd.Blink603-Bridge"
#define BLINK603_GUEST_DAEMON_STATUS 'b6st'

enum {
    GUEST_LINK_HELLO = 1, GUEST_LINK_READY, GUEST_LINK_TEXT, GUEST_LINK_ACK,
    GUEST_LINK_REJECT, GUEST_LINK_DISCOVER, GUEST_LINK_SHUTDOWN, GUEST_LINK_SHUTDOWN_FINISH,
    GUEST_LINK_CAP_SHUTDOWN = 1,
    GUEST_LINK_VERSION_LIMIT = 63, GUEST_LINK_TEXT_LIMIT = 8192, GUEST_LINK_HEADER = 13,
    GUEST_LINK_FRAME_LIMIT = GUEST_LINK_HEADER + GUEST_LINK_TEXT_LIMIT + 2,
    GUEST_LINK_WIRE_LIMIT = 2 * GUEST_LINK_FRAME_LIMIT + 2
};

typedef struct {
    unsigned char bytes[GUEST_LINK_FRAME_LIMIT];
    size_t used, length;
    unsigned session, sequence;
    int type, active, escaped;
} guest_link_frame;

#ifdef __cplusplus
extern "C" {
#endif

size_t guest_link_encode(unsigned char *out, int type, unsigned session, unsigned sequence,
                         const unsigned char *payload, size_t length);
int guest_link_receive(guest_link_frame *in, unsigned char byte);
int guest_link_valid_text(const unsigned char *text, size_t length);
int guest_link_valid_version(const unsigned char *text, size_t length);

#ifdef __cplusplus
}
#endif

#define guest_link_payload(frame) ((frame)->bytes + GUEST_LINK_HEADER)

#endif
