#include "platform/guest_bridge.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); ++failures; } } while (0)

static void guest_send(guest_bridge *bridge, int kind, unsigned session, unsigned sequence,
                       const unsigned char *text, size_t length)
{
    unsigned char bytes[GUEST_LINK_WIRE_LIMIT];
    const size_t size = guest_link_encode(bytes, kind, session, sequence, text, length);
    for (size_t i = 0; i < size; ++i) guest_bridge_rx(bridge, bytes[i]);
}

static int guest_read(guest_bridge *bridge, guest_link_frame *frame)
{
    unsigned char byte;
    while (guest_bridge_tx(bridge, &byte))
        if (guest_link_receive(frame, byte)) return frame->type;
    return 0;
}

static void test_shutdown(void)
{
    guest_bridge host;
    guest_link_frame outbound = {0};
    guest_bridge_init(&host, 27);
    guest_send(&host, GUEST_LINK_DISCOVER, 7, 0, NULL, 0);
    guest_bridge_step(&host, 100, 0);
    CHECK(guest_read(&host, &outbound) == GUEST_LINK_HELLO);
    const unsigned session = outbound.session;
    guest_send(&host, GUEST_LINK_READY, session, outbound.sequence, NULL, 0);
    CHECK(!guest_bridge_shutdown(&host));
    guest_send(&host, GUEST_LINK_DISCOVER, 7, GUEST_LINK_CAP_SHUTDOWN, NULL, 0);
    guest_send(&host, GUEST_LINK_SHUTDOWN_FINISH, session, 1, NULL, 0);
    CHECK(host.shutdown == GUEST_SHUTDOWN_IDLE);
    CHECK(guest_bridge_shutdown(&host));
    CHECK(!guest_bridge_shutdown(&host));
    CHECK(guest_read(&host, &outbound) == GUEST_LINK_SHUTDOWN);
    const unsigned request = outbound.sequence;
    guest_send(&host, GUEST_LINK_ACK, session, request, NULL, 0);
    CHECK(host.shutdown == GUEST_SHUTDOWN_ACCEPTED);
    guest_bridge_step(&host, 22000, 0);
    CHECK(!host.online && host.shutdown == GUEST_SHUTDOWN_ACCEPTED);
    guest_send(&host, GUEST_LINK_SHUTDOWN_FINISH, session + 1, request, NULL, 0);
    guest_send(&host, GUEST_LINK_SHUTDOWN_FINISH, session, request + 1, NULL, 0);
    CHECK(host.shutdown == GUEST_SHUTDOWN_ACCEPTED);
    guest_send(&host, GUEST_LINK_SHUTDOWN_FINISH, session, request, NULL, 0);
    CHECK(host.shutdown == GUEST_SHUTDOWN_FINISHING);
    guest_send(&host, GUEST_LINK_DISCOVER, 8, GUEST_LINK_CAP_SHUTDOWN, NULL, 0);
    guest_bridge_step(&host, 22200, 0);
    CHECK(host.shutdown == GUEST_SHUTDOWN_IDLE);
    guest_send(&host, GUEST_LINK_SHUTDOWN_FINISH, session, request, NULL, 0);
    CHECK(host.shutdown == GUEST_SHUTDOWN_IDLE);

    CHECK(guest_read(&host, &outbound) == GUEST_LINK_HELLO);
    guest_send(&host, GUEST_LINK_READY, outbound.session, outbound.sequence, NULL, 0);
    CHECK(guest_bridge_shutdown(&host));
    CHECK(guest_read(&host, &outbound) == GUEST_LINK_SHUTDOWN);
    guest_send(&host, GUEST_LINK_REJECT, outbound.session, outbound.sequence, NULL, 0);
    CHECK(host.shutdown == GUEST_SHUTDOWN_REJECTED);
    CHECK(guest_bridge_shutdown(&host));
    CHECK(guest_read(&host, &outbound) == GUEST_LINK_SHUTDOWN);
    guest_bridge_step(&host, 45000, 0);
    CHECK(host.shutdown == GUEST_SHUTDOWN_UNCONFIRMED);
    guest_send(&host, GUEST_LINK_SHUTDOWN_FINISH, outbound.session, outbound.sequence, NULL, 0);
    CHECK(host.shutdown == GUEST_SHUTDOWN_UNCONFIRMED);

    guest_send(&host, GUEST_LINK_DISCOVER, 8, GUEST_LINK_CAP_SHUTDOWN, NULL, 0);
    guest_bridge_step(&host, 46000, 0);
    CHECK(guest_read(&host, &outbound) == GUEST_LINK_HELLO);
    guest_send(&host, GUEST_LINK_READY, outbound.session, outbound.sequence, NULL, 0);
    CHECK(guest_bridge_shutdown(&host));
    CHECK(guest_read(&host, &outbound) == GUEST_LINK_SHUTDOWN);
    guest_send(&host, GUEST_LINK_ACK, outbound.session, outbound.sequence, NULL, 0);
    CHECK(host.shutdown == GUEST_SHUTDOWN_ACCEPTED);
    guest_send(&host, GUEST_LINK_REJECT, outbound.session, outbound.sequence, NULL, 0);
    CHECK(host.shutdown == GUEST_SHUTDOWN_REJECTED);
    CHECK(guest_bridge_shutdown(&host));
    CHECK(guest_read(&host, &outbound) == GUEST_LINK_SHUTDOWN);
    guest_send(&host, GUEST_LINK_ACK, outbound.session, outbound.sequence, NULL, 0);
    guest_bridge_cancel_shutdown(&host);
    guest_send(&host, GUEST_LINK_SHUTDOWN_FINISH, outbound.session, outbound.sequence, NULL, 0);
    CHECK(host.shutdown == GUEST_SHUTDOWN_IDLE);
    guest_bridge_restart(&host);
    CHECK(!host.online && host.shutdown == GUEST_SHUTDOWN_IDLE);
    guest_send(&host, GUEST_LINK_SHUTDOWN_FINISH, outbound.session, outbound.sequence, NULL, 0);
    CHECK(host.shutdown == GUEST_SHUTDOWN_IDLE);
}

int main(void)
{
    static const unsigned char sample[] = "中文テスト 한글";
    guest_bridge host, other;
    guest_link_frame outbound = {0};
    guest_bridge_init(&host, 23);
    guest_bridge_init(&other, 24);
    guest_bridge_step(&host, 100, 0);
    CHECK(!guest_read(&host, &outbound));
    guest_send(&host, GUEST_LINK_DISCOVER, 7, 0, NULL, 0);
    guest_bridge_step(&host, 200, 0);
    CHECK(guest_read(&host, &outbound) == GUEST_LINK_HELLO);
    const unsigned session = outbound.session;
    guest_send(&host, GUEST_LINK_READY, session, outbound.sequence, NULL, 0);
    guest_bridge_step(&host, 300, 0);
    CHECK(host.online && !other.online);
    CHECK(host.version[0] == 0);
    static const unsigned char version[] = "1.1.0";
    guest_send(&host, GUEST_LINK_DISCOVER, 7, GUEST_LINK_CAP_SHUTDOWN, version, sizeof version - 1);
    guest_send(&host, GUEST_LINK_DISCOVER, 7, GUEST_LINK_CAP_SHUTDOWN, NULL, 0);
    CHECK(host.online && strcmp(host.version, "1.1.0") == 0);
    guest_send(&host, GUEST_LINK_DISCOVER, 8, 0, (const unsigned char *)"bad version", 11);
    CHECK(host.online && host.peer == 7 && strcmp(host.version, "1.1.0") == 0);
    CHECK(guest_bridge_send(&host, (const char *)sample, sizeof sample - 1, 1));
    CHECK(guest_read(&host, &outbound) == GUEST_LINK_TEXT);
    const unsigned sequence = outbound.sequence;
    guest_send(&host, GUEST_LINK_ACK, session + 1, sequence, NULL, 0);
    CHECK(host.pending == sequence);
    guest_send(&host, GUEST_LINK_ACK, session, sequence, NULL, 0);
    CHECK(host.result == 1 && !host.pending);
    guest_send(&host, GUEST_LINK_TEXT, session, 17, sample, sizeof sample - 1);
    CHECK(!host.incoming_length);
    guest_bridge_step(&host, 400, 1);
    CHECK(guest_read(&host, &outbound) == GUEST_LINK_HELLO);
    guest_send(&host, GUEST_LINK_READY, session, outbound.sequence, NULL, 0);
    guest_send(&host, GUEST_LINK_TEXT, session, 17, sample, sizeof sample - 1);
    CHECK(host.incoming_length == sizeof sample - 1);
    CHECK(strcmp(host.incoming, (const char *)sample) == 0);
    guest_bridge_step(&host, 500, 0);
    CHECK(!host.incoming_length);
    guest_bridge_step(&host, 7000, 0);
    CHECK(!host.online);
    guest_send(&host, GUEST_LINK_TEXT, session, 18, sample, sizeof sample - 1);
    CHECK(!host.incoming_length);
    test_shutdown();
    return failures != 0;
}
