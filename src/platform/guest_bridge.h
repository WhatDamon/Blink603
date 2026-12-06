#ifndef BLINK603_GUEST_BRIDGE_H
#define BLINK603_GUEST_BRIDGE_H

#include "guest_link.h"
#include <stdint.h>

typedef enum {
    GUEST_SHUTDOWN_IDLE, GUEST_SHUTDOWN_REQUESTED, GUEST_SHUTDOWN_ACCEPTED,
    GUEST_SHUTDOWN_FINISHING, GUEST_SHUTDOWN_REJECTED, GUEST_SHUTDOWN_UNCONFIRMED
} guest_shutdown_status;

typedef struct {
    guest_link_frame frame;
    unsigned char wire[GUEST_LINK_WIRE_LIMIT];
    char incoming[GUEST_LINK_TEXT_LIMIT + 1];
    char version[GUEST_LINK_VERSION_LIMIT + 1];
    size_t wire_pos, wire_size, incoming_length;
    uint64_t now, hello_at, ready_at, send_at, discover_at;
    unsigned session, sequence, pending, hello, peer, last_incoming;
    int online, sync, hello_sync, reset, result, manual;
    unsigned capabilities, shutdown_session, shutdown_request;
    uint64_t shutdown_deadline;
    guest_shutdown_status shutdown;
} guest_bridge;

void guest_bridge_init(guest_bridge *bridge, unsigned session);
void guest_bridge_restart(guest_bridge *bridge);
void guest_bridge_rx(void *bridge, uint8_t byte);
int guest_bridge_tx(void *bridge, uint8_t *byte);
void guest_bridge_step(guest_bridge *bridge, uint64_t milliseconds, int sync);
int guest_bridge_can_shutdown(const guest_bridge *bridge);
int guest_bridge_shutdown(guest_bridge *bridge);
void guest_bridge_cancel_shutdown(guest_bridge *bridge);
int guest_bridge_send(guest_bridge *bridge, const char *text, size_t length, int manual);

#endif
