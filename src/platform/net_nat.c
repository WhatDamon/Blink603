#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "net_nat.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { NAT_MAX_FORWARDS = PLAT_NET_MAX_FORWARDS };

struct nat_forward {
    struct in_addr bind;
    int host_port;
    int guest_port;
    int udp;
};

static const char *skip_space(const char *p)
{
    while (isspace((unsigned char)*p)) p++;
    return p;
}

static int parse_port(const char *start, const char *end)
{
    unsigned port = 0;

    for (; start < end; start++) {
        if (*start < '0' || *start > '9') return -1;
        port = port * 10 + (unsigned)(*start - '0');
        if (port > 65535) return -1;
    }
    return port ? (int)port : -1;
}

static int parse_forward(const char *start, const char *end, struct nat_forward *rule)
{
    rule->udp = 0;
    rule->bind.s_addr = inet_addr("127.0.0.1");
    if (end - start >= 4) {
        if (!memcmp(start, "udp:", 4)) {
            rule->udp = 1;
            start += 4;
        } else if (!memcmp(start, "tcp:", 4)) {
            start += 4;
        }
    }

    const char *colon = memchr(start, ':', (size_t)(end - start));
    if (!colon) return -1;
    const char *next = memchr(colon + 1, ':', (size_t)(end - colon - 1));
    if (next) {
        char addr[INET_ADDRSTRLEN];
        size_t len = (size_t)(colon - start);
        if (len >= sizeof addr) return -1;
        memcpy(addr, start, len);
        addr[len] = '\0';
        if (inet_pton(AF_INET, addr, &rule->bind) != 1) return -1;
        start = colon + 1;
        colon = next;
    }
    rule->host_port = parse_port(start, colon);
    rule->guest_port = parse_port(colon + 1, end);
    return (rule->host_port < 0 || rule->guest_port < 0) ? -1 : 0;
}

/* Parse the whole list before binding any ports. Return the number of rules. */
static int parse_forwards(const char *text, struct nat_forward rules[NAT_MAX_FORWARDS])
{
    if (!text || !*(text = skip_space(text))) return 0;

    int count = 0;
    for (;;) {
        const char *comma = strchr(text, ',');
        const char *end = comma ? comma : text + strlen(text);
        while (end > text && isspace((unsigned char)end[-1])) end--;

        if (count == NAT_MAX_FORWARDS || parse_forward(text, end, &rules[count]) < 0)
            break;

        const struct nat_forward *rule = &rules[count];
        for (int i = 0; i < count; i++) {
            if (rules[i].udp == rule->udp && rules[i].host_port == rule->host_port &&
                (rules[i].bind.s_addr == rule->bind.s_addr ||
                 rules[i].bind.s_addr == INADDR_ANY || rule->bind.s_addr == INADDR_ANY)) {
                errno = EINVAL;
                return -1;
            }
        }
        count++;
        if (!comma) return count;
        text = skip_space(comma + 1);
    }

    errno = EINVAL;
    return -1;
}

int plat_net_nat_validate_forwards(const char *forwards)
{
    struct nat_forward rules[NAT_MAX_FORWARDS];
    return parse_forwards(forwards, rules) < 0 ? -1 : 0;
}

int plat_net_nat_read_forwards(const char *text, plat_net_forward rules[PLAT_NET_MAX_FORWARDS])
{
    struct nat_forward parsed[NAT_MAX_FORWARDS];
    const int count = parse_forwards(text, parsed);
    for (int i = 0; i < count; ++i) {
        rules[i] = (plat_net_forward){.host_port = parsed[i].host_port,
            .guest_port = parsed[i].guest_port, .udp = parsed[i].udp};
        if (!inet_ntop(AF_INET, &parsed[i].bind, rules[i].address, sizeof rules[i].address)) return -1;
    }
    return count;
}

int plat_net_nat_write_forwards(char *text, size_t size, const plat_net_forward *rules, unsigned count)
{
    if (!size || count > NAT_MAX_FORWARDS) return -1;
    *text = 0;
    size_t used = 0;
    for (unsigned i = 0; i < count; ++i) {
        const plat_net_forward *rule = &rules[i];
        const int is_default = !*rule->address || strcmp(rule->address, "127.0.0.1") == 0;
        const int n = snprintf(text + used, size - used, "%s%s:%s%s%u:%u",
            i ? "," : "", rule->udp ? "udp" : "tcp", is_default ? "" : rule->address,
            is_default ? "" : ":", rule->host_port, rule->guest_port);
        if (n < 0 || (size_t)n >= size - used) return -1;
        used += (size_t)n;
    }
    return plat_net_nat_validate_forwards(text);
}

#if defined(BEBOX_HAVE_SLIRP) && BEBOX_HAVE_SLIRP

#include <limits.h>
#include <poll.h>
#include <stdlib.h>
#include <time.h>

#include <slirp/libslirp.h>

enum {
    NAT_ETH_HEADER = 14,
    NAT_FRAME_SIZE = 1600,
    NAT_RX_CAPACITY = 64
};

struct nat_frame {
    uint8_t bytes[NAT_FRAME_SIZE];
    size_t len;
};

struct plat_net_nat {
    Slirp *slirp;
    struct nat_frame rx[NAT_RX_CAPACITY];
    size_t rx_first;
    size_t rx_count;
    struct pollfd *fds;
    size_t nfds;
    size_t fd_capacity;
    int poll_alloc_error;
};

static ssize_t enqueue_frame(const void *buf, size_t len, void *opaque)
{
    plat_net_nat *nat = opaque;

    /* Model NIC loss when overwhelmed. Keep the oldest complete frames. */
    if (len >= NAT_ETH_HEADER && len <= NAT_FRAME_SIZE &&
        nat->rx_count < NAT_RX_CAPACITY) {
        struct nat_frame *frame = &nat->rx[(nat->rx_first + nat->rx_count) %
                                           NAT_RX_CAPACITY];
        memcpy(frame->bytes, buf, len);
        frame->len = len;
        nat->rx_count++;
    }
    return (ssize_t)len;
}

static int64_t clock_ns(void *opaque)
{
    struct timespec now;
    (void)opaque;
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) return 0;
    return (int64_t)now.tv_sec * INT64_C(1000000000) + now.tv_nsec;
}

static void ignore_guest_error(const char *message, void *opaque)
{
    (void)message;
    (void)opaque;
}

/* The emulator calls recv periodically on the same thread. */
static void notify(void *opaque)
{
    (void)opaque;
}

/* The full set of sockets is requested on every poll. */
static void poll_registration(int fd, void *opaque)
{
    (void)fd;
    (void)opaque;
}

static const SlirpCb callbacks = {
    .send_packet = enqueue_frame,
    .guest_error = ignore_guest_error,
    .clock_get_ns = clock_ns,
#if SLIRP_CONFIG_VERSION_MAX >= 6
    .register_poll_socket = poll_registration,
    .unregister_poll_socket = poll_registration,
#else
    .register_poll_fd = poll_registration,
    .unregister_poll_fd = poll_registration,
#endif
    .notify = notify
};

static int add_poll_fd(int fd, int events, void *opaque)
{
    plat_net_nat *nat = opaque;
    if (nat->poll_alloc_error) return -1;
    if (nat->nfds == nat->fd_capacity) {
        size_t capacity = nat->fd_capacity ? nat->fd_capacity * 2 : 16;
        if (capacity > INT_MAX || capacity > SIZE_MAX / sizeof *nat->fds) {
            nat->poll_alloc_error = EOVERFLOW;
            return -1;
        }
        struct pollfd *fds = realloc(nat->fds, capacity * sizeof *fds);
        if (!fds) {
            nat->poll_alloc_error = ENOMEM;
            return -1;
        }
        nat->fds = fds;
        nat->fd_capacity = capacity;
    }

    short mask = 0;
    if (events & SLIRP_POLL_IN) mask |= POLLIN;
    if (events & SLIRP_POLL_OUT) mask |= POLLOUT;
    if (events & SLIRP_POLL_PRI) mask |= POLLPRI;
    /* poll reports error and hangup even if they are absent from events. */
    int index = (int)nat->nfds++;
    nat->fds[index] = (struct pollfd){ .fd = fd, .events = mask };
    return index;
}

static int get_poll_events(int index, void *opaque)
{
    const plat_net_nat *nat = opaque;
    if (index < 0 || (size_t)index >= nat->nfds) return 0;

    short ready = nat->fds[index].revents;
    int events = 0;
    if (ready & POLLIN) events |= SLIRP_POLL_IN;
    if (ready & POLLOUT) events |= SLIRP_POLL_OUT;
    if (ready & POLLPRI) events |= SLIRP_POLL_PRI;
    if (ready & (POLLERR | POLLNVAL)) events |= SLIRP_POLL_ERR;
    if (ready & POLLHUP) events |= SLIRP_POLL_HUP;
    return events;
}

static int pump(plat_net_nat *nat)
{
    uint32_t timeout = 0;
    nat->nfds = 0;
    nat->poll_alloc_error = 0;
#if SLIRP_CONFIG_VERSION_MAX >= 6
    slirp_pollfds_fill_socket(nat->slirp, &timeout, add_poll_fd, nat);
#else
    slirp_pollfds_fill(nat->slirp, &timeout, add_poll_fd, nat);
#endif
    int error = poll(nat->fds, (nfds_t)nat->nfds, 0) < 0 ? errno : 0;
    /* This also runs libslirp's internal IPv4 timers, even without I/O. */
    slirp_pollfds_poll(nat->slirp, error != 0, get_poll_events, nat);
    if (error && error != EINTR) return error;
    return nat->poll_alloc_error;
}

plat_net_nat *plat_net_nat_open(const char *forwards)
{
    struct nat_forward rules[NAT_MAX_FORWARDS];
    int count = parse_forwards(forwards, rules);
    if (count < 0) return NULL;

    plat_net_nat *nat = calloc(1, sizeof *nat);
    if (!nat) return NULL;

    /* IPv4 only. Libslirp's callback timers are for IPv6 router adverts. */
    SlirpConfig config = {
#if SLIRP_CONFIG_VERSION_MAX >= 6
        .version = 6,
#else
        .version = 1,
#endif
        .in_enabled = 1,
        .vnetwork.s_addr = inet_addr("10.0.2.0"),
        .vnetmask.s_addr = inet_addr("255.255.255.0"),
        .vhost.s_addr = inet_addr("10.0.2.2"),
        .vdhcp_start.s_addr = inet_addr("10.0.2.15"),
        .vnameserver.s_addr = inet_addr("10.0.2.3"),
        .vhostname = "bebox"
    };
    nat->slirp = slirp_new(&config, &callbacks, nat);
    if (!nat->slirp) {
        free(nat);
        errno = EIO;
        return NULL;
    }

    for (int i = 0; i < count; i++) {
        const struct nat_forward *rule = &rules[i];
        errno = 0;
        if (slirp_add_hostfwd(nat->slirp, rule->udp, rule->bind, rule->host_port,
                             config.vdhcp_start, rule->guest_port) < 0) {
            int error = errno ? errno : EIO;
            plat_net_nat_close(nat);
            errno = error;
            return NULL;
        }
    }
    return nat;
}

int plat_net_nat_send(plat_net_nat *nat, const void *buf, size_t len)
{
    if (!nat || !buf || len < NAT_ETH_HEADER) {
        errno = EINVAL;
        return -1;
    }
    if (len > NAT_FRAME_SIZE) {
        errno = EMSGSIZE;
        return -1;
    }
    slirp_input(nat->slirp, buf, (int)len);
    return (int)len;
}

int plat_net_nat_recv(plat_net_nat *nat, void *buf, size_t len)
{
    if (!nat || !buf || !len) {
        errno = EINVAL;
        return -1;
    }

    int error = pump(nat);
    if (!nat->rx_count) {
        if (!error) return 0;
        errno = error;
        return -1;
    }

    const struct nat_frame *frame = &nat->rx[nat->rx_first];
    nat->rx_first = (nat->rx_first + 1) % NAT_RX_CAPACITY;
    nat->rx_count--;
    if (len < frame->len) {
        errno = EMSGSIZE;
        return -1;
    }
    memcpy(buf, frame->bytes, frame->len);
    return (int)frame->len;
}

void plat_net_nat_close(plat_net_nat *nat)
{
    if (!nat) return;
    slirp_cleanup(nat->slirp);
    free(nat->fds);
    free(nat);
}

#else

plat_net_nat *plat_net_nat_open(const char *forwards)
{
    if (plat_net_nat_validate_forwards(forwards) == 0) errno = ENOTSUP;
    return NULL;
}

int plat_net_nat_send(plat_net_nat *nat, const void *buf, size_t len)
{
    (void)nat;
    (void)buf;
    (void)len;
    errno = ENOTSUP;
    return -1;
}

int plat_net_nat_recv(plat_net_nat *nat, void *buf, size_t len)
{
    (void)nat;
    (void)buf;
    (void)len;
    errno = ENOTSUP;
    return -1;
}

void plat_net_nat_close(plat_net_nat *nat)
{
    (void)nat;
}

#endif
