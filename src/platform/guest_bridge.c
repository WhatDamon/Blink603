#include "platform/guest_bridge.h"

#include <string.h>

enum {
    GUEST_SHUTDOWN_REPLY_TIMEOUT_MS = 20000,
    GUEST_SHUTDOWN_FINISH_TIMEOUT_MS = 10 * 60 * 1000
};

static void queue(guest_bridge *bridge, int type, unsigned sequence, const unsigned char *text, size_t length)
{
    bridge->wire_pos = 0;
    bridge->wire_size = guest_link_encode(bridge->wire, type, bridge->session, sequence, text, length);
}

static unsigned next_sequence(guest_bridge *bridge)
{
    if (++bridge->sequence == 0) ++bridge->sequence;
    return bridge->sequence;
}

void guest_bridge_init(guest_bridge *bridge, unsigned session)
{
    memset(bridge, 0, sizeof *bridge);
    bridge->session = session ? session : 1;
}

void guest_bridge_rx(void *user, uint8_t byte)
{
    guest_bridge *bridge = user;
    guest_link_frame *frame = &bridge->frame;
    if (!guest_link_receive(frame, byte)) return;
    if (frame->type == GUEST_LINK_DISCOVER && frame->session &&
        (!frame->length || guest_link_valid_version(guest_link_payload(frame), frame->length))) {
        if (bridge->peer != frame->session) {
            bridge->reset = 1;
            bridge->shutdown = GUEST_SHUTDOWN_IDLE;
            bridge->shutdown_request = 0;
            bridge->version[0] = 0;
        }
        if (frame->length) {
            memcpy(bridge->version, guest_link_payload(frame), frame->length);
            bridge->version[frame->length] = 0;
        }
        bridge->capabilities = frame->sequence;
        bridge->peer = frame->session;
        bridge->discover_at = bridge->now + 1;
        return;
    }
    if (!bridge->reset && bridge->shutdown_request && !frame->length &&
        frame->session == bridge->shutdown_session && frame->sequence == bridge->shutdown_request) {
        if (frame->type == GUEST_LINK_SHUTDOWN_FINISH) {
            bridge->shutdown = GUEST_SHUTDOWN_FINISHING;
            bridge->shutdown_request = 0;
            return;
        }
        if (frame->type == GUEST_LINK_ACK) {
            if (bridge->shutdown == GUEST_SHUTDOWN_REQUESTED) {
                bridge->shutdown = GUEST_SHUTDOWN_ACCEPTED;
                bridge->shutdown_deadline = bridge->now + GUEST_SHUTDOWN_FINISH_TIMEOUT_MS;
            }
            return;
        }
        if (frame->type == GUEST_LINK_REJECT) {
            bridge->shutdown = GUEST_SHUTDOWN_REJECTED;
            bridge->shutdown_request = 0;
            return;
        }
    }
    if (bridge->reset || frame->session != bridge->session) return;
    if (frame->type == GUEST_LINK_READY && bridge->hello && frame->sequence == bridge->hello &&
        !frame->length) {
        bridge->ready_at = bridge->now + 1;
        bridge->online = 1;
    } else if (bridge->pending && frame->sequence == bridge->pending && !frame->length &&
               (frame->type == GUEST_LINK_ACK || frame->type == GUEST_LINK_REJECT)) {
        bridge->pending = 0;
        bridge->result = frame->type == GUEST_LINK_ACK ? 1 : -1;
    } else if (frame->type == GUEST_LINK_TEXT && bridge->online && bridge->sync &&
               frame->sequence && frame->sequence != bridge->last_incoming &&
               guest_link_valid_text(guest_link_payload(frame), frame->length)) {
        bridge->last_incoming = frame->sequence;
        memcpy(bridge->incoming, guest_link_payload(frame), frame->length);
        bridge->incoming_length = frame->length;
        bridge->incoming[frame->length] = 0;
    }
}

int guest_bridge_tx(void *user, uint8_t *byte)
{
    guest_bridge *bridge = user;
    if (bridge->wire_pos == bridge->wire_size) return 0;
    *byte = bridge->wire[bridge->wire_pos++];
    return 1;
}

static void disconnect(guest_bridge *bridge)
{
    bridge->online = 0;
    bridge->ready_at = bridge->hello = 0;
    bridge->wire_size = bridge->wire_pos = 0;
    bridge->incoming_length = bridge->last_incoming = 0;
    if (bridge->pending) bridge->result = -1;
    bridge->pending = 0;
    if (++bridge->session == 0) ++bridge->session;
}

void guest_bridge_step(guest_bridge *bridge, uint64_t now, int sync)
{
    bridge->now = now;
    if (bridge->shutdown_request && now >= bridge->shutdown_deadline) {
        bridge->shutdown = GUEST_SHUTDOWN_UNCONFIRMED;
        bridge->shutdown_request = 0;
        if (bridge->wire_pos < bridge->wire_size) disconnect(bridge);
    }
    if (bridge->reset || (bridge->ready_at && now >= bridge->ready_at + 5000)) {
        disconnect(bridge);
        bridge->reset = 0;
    }
    if (bridge->pending && now - bridge->send_at >= 5000) disconnect(bridge);
    bridge->sync = sync != 0;
    if (!bridge->sync) bridge->incoming_length = 0;
    if (bridge->shutdown_request || !bridge->peer || now >= bridge->discover_at + 5000) return;
    if (bridge->wire_size != bridge->wire_pos || bridge->pending) return;
    if (!bridge->hello || bridge->hello_sync != bridge->sync || now - bridge->hello_at >= 1000) {
        const unsigned char enabled = (unsigned char)bridge->sync;
        bridge->hello = next_sequence(bridge);
        bridge->hello_sync = bridge->sync;
        bridge->hello_at = now;
        queue(bridge, GUEST_LINK_HELLO, bridge->hello, &enabled, 1);
    }
}

void guest_bridge_restart(guest_bridge *bridge)
{
    const unsigned session = bridge->session + 1;
    guest_bridge_init(bridge, session);
}

int guest_bridge_can_shutdown(const guest_bridge *bridge)
{
    return bridge->online && !bridge->reset && !bridge->shutdown_request &&
        bridge->shutdown != GUEST_SHUTDOWN_FINISHING && !bridge->pending &&
        (bridge->capabilities & GUEST_LINK_CAP_SHUTDOWN);
}

int guest_bridge_shutdown(guest_bridge *bridge)
{
    if (!guest_bridge_can_shutdown(bridge) || bridge->wire_pos != bridge->wire_size) return 0;
    bridge->shutdown_session = bridge->session;
    bridge->shutdown_request = next_sequence(bridge);
    bridge->shutdown_deadline = bridge->now + GUEST_SHUTDOWN_REPLY_TIMEOUT_MS;
    bridge->shutdown = GUEST_SHUTDOWN_REQUESTED;
    bridge->incoming_length = 0;
    queue(bridge, GUEST_LINK_SHUTDOWN, bridge->shutdown_request, NULL, 0);
    return 1;
}

void guest_bridge_cancel_shutdown(guest_bridge *bridge)
{
    if (!bridge->shutdown_request) return;
    if (bridge->wire_pos < bridge->wire_size) disconnect(bridge);
    bridge->shutdown_request = 0;
    bridge->shutdown = GUEST_SHUTDOWN_IDLE;
}

int guest_bridge_send(guest_bridge *bridge, const char *text, size_t length, int manual)
{
    if (!bridge->online || bridge->shutdown_request || bridge->pending || bridge->wire_pos != bridge->wire_size ||
        !guest_link_valid_text((const unsigned char *)text, length)) return 0;
    bridge->pending = next_sequence(bridge);
    bridge->send_at = bridge->now;
    bridge->result = 0;
    bridge->manual = manual;
    queue(bridge, GUEST_LINK_TEXT, bridge->pending, (const unsigned char *)text, length);
    return 1;
}
