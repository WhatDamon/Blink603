#ifndef BEBOX_NET_NAT_H
#define BEBOX_NET_NAT_H

#include <stddef.h>

typedef struct plat_net_nat plat_net_nat;

/*
 * Up to 32 comma-separated [tcp:|udp:][HOST_IPV4:]HOST_PORT:GUEST_PORT rules.
 * Protocol and bind address default to TCP and 127.0.0.1. Explicit 0.0.0.0
 * listens on all IPv4 interfaces. All rules target the DHCP guest (10.0.2.15).
 * NULL and blank strings mean no forwards. Returns 0 or -1 (EINVAL).
 * Validation is available without libslirp and does not bind sockets.
 */
int plat_net_nat_validate_forwards(const char *forwards);

enum { PLAT_NET_MAX_FORWARDS = 32 };
typedef struct {
    char address[16];
    unsigned host_port, guest_port;
    int udp;
} plat_net_forward;
int plat_net_nat_read_forwards(const char *text, plat_net_forward rules[PLAT_NET_MAX_FORWARDS]);
int plat_net_nat_write_forwards(char *text, size_t size, const plat_net_forward *rules, unsigned count);

/*
 * Single-threaded Ethernet backend. Returns NULL and sets errno on failure.
 * A build without libslirp returns ENOTSUP for a valid forward list.
 */
plat_net_nat *plat_net_nat_open(const char *forwards);

/* Send one Ethernet frame (without FCS). Returns bytes accepted or -1. */
int plat_net_nat_send(plat_net_nat *nat, const void *buf, size_t len);

/*
 * Poll without waiting. Returns one complete frame's length, 0 if none,
 * or -1 on error. A frame too large for buf is discarded with EMSGSIZE.
 */
int plat_net_nat_recv(plat_net_nat *nat, void *buf, size_t len);

void plat_net_nat_close(plat_net_nat *nat);

#endif
