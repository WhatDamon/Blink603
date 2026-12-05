#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif

#include "serial_backend.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

enum serial_kind {
    SERIAL_INACTIVE,
    SERIAL_FILE,
    SERIAL_PTY,
    SERIAL_DEVICE,
    SERIAL_TCP_LISTEN,
    SERIAL_TCP_CONNECT,
};

struct serial_spec {
    enum serial_kind kind;
    const char *path;
    struct sockaddr_in address;
};

struct plat_serial {
    enum serial_kind kind;
    int fd;
    int slave_fd;
    int listener_fd;
    struct termios original_tty;
    struct sockaddr_in address;
    int connecting;
    uint64_t retry_at_ms;

    uint8_t tx[4096];
    size_t tx_head, tx_count;
    uint8_t rx[512];
    size_t rx_pos, rx_end;
};

static int parse_spec(const char *spec, struct serial_spec *parsed)
{
    if (!spec) return -1;

    if (!*spec || strcmp(spec, "off") == 0) {
        parsed->kind = SERIAL_INACTIVE;
        return 0;
    }
    if (strcmp(spec, "pty") == 0) {
        parsed->kind = SERIAL_PTY;
        return 0;
    }
    if (strncmp(spec, "file:", sizeof("file:") - 1) == 0) {
        parsed->kind = SERIAL_FILE;
        parsed->path = spec + sizeof("file:") - 1;
        return *parsed->path ? 0 : -1;
    }
    if (strncmp(spec, "device:", sizeof("device:") - 1) == 0) {
        parsed->kind = SERIAL_DEVICE;
        parsed->path = spec + sizeof("device:") - 1;
        return *parsed->path ? 0 : -1;
    }

    const char *host;
    if (strncmp(spec, "tcp-listen:", sizeof("tcp-listen:") - 1) == 0) {
        parsed->kind = SERIAL_TCP_LISTEN;
        host = spec + sizeof("tcp-listen:") - 1;
    } else if (strncmp(spec, "tcp-connect:", sizeof("tcp-connect:") - 1) == 0) {
        parsed->kind = SERIAL_TCP_CONNECT;
        host = spec + sizeof("tcp-connect:") - 1;
    } else {
        return -1;
    }
    char ipv4[INET_ADDRSTRLEN];
    const char *colon = strchr(host, ':');
    if (!colon || colon - host >= (ptrdiff_t)sizeof(ipv4)) return -1;
    size_t length = (size_t)(colon - host);
    memcpy(ipv4, host, length);
    ipv4[length] = '\0';

    unsigned port = 0;
    for (const char *p = colon + 1; *p; ++p) {
        if (*p < '0' || *p > '9') return -1;
        port = port * 10 + (unsigned)(*p - '0');
        if (port > UINT16_MAX) return -1;
    }
    if (!port || inet_pton(AF_INET, ipv4, &parsed->address.sin_addr) != 1) return -1;
    parsed->address.sin_family = AF_INET;
    parsed->address.sin_port = htons((uint16_t)port);
    return 0;
}

int plat_serial_validate(const char *spec)
{
    struct serial_spec parsed = {0};
    return parse_spec(spec, &parsed);
}

int plat_serial_read_fields(const char *spec, plat_serial_fields *fields)
{
    struct serial_spec parsed = {0};
    if (parse_spec(spec, &parsed) != 0) return -1;
    memset(fields, 0, sizeof *fields);
    static const plat_serial_mode modes[] = {
        [SERIAL_INACTIVE] = PLAT_SERIAL_OFF, [SERIAL_FILE] = PLAT_SERIAL_FILE,
        [SERIAL_PTY] = PLAT_SERIAL_PTY, [SERIAL_DEVICE] = PLAT_SERIAL_DEVICE,
        [SERIAL_TCP_LISTEN] = PLAT_SERIAL_TCP_LISTEN, [SERIAL_TCP_CONNECT] = PLAT_SERIAL_TCP_CONNECT
    };
    fields->mode = *spec ? modes[parsed.kind] : PLAT_SERIAL_INHERIT;
    if (parsed.path) {
        const int n = snprintf(fields->path, sizeof fields->path, "%s", parsed.path);
        if (n < 0 || (size_t)n >= sizeof fields->path) return -1;
    } else if (fields->mode >= PLAT_SERIAL_TCP_LISTEN) {
        if (!inet_ntop(AF_INET, &parsed.address.sin_addr, fields->address, sizeof fields->address)) return -1;
        fields->port = ntohs(parsed.address.sin_port);
    }
    return 0;
}

int plat_serial_write_fields(char *spec, size_t size, const plat_serial_fields *fields)
{
    static const char *const prefixes[] = {"", "off", "pty", "file:", "device:", "tcp-listen:", "tcp-connect:"};
    if ((unsigned)fields->mode >= PLAT_SERIAL_MODES) return -1;
    const char *prefix = prefixes[fields->mode];
    int n;
    switch (fields->mode) {
    case PLAT_SERIAL_FILE:
    case PLAT_SERIAL_DEVICE:
        if (strpbrk(fields->path, "\r\n")) return -1;
        n = snprintf(spec, size, "%s%s", prefix, fields->path);
        break;
    case PLAT_SERIAL_TCP_LISTEN:
    case PLAT_SERIAL_TCP_CONNECT:
        n = snprintf(spec, size, "%s%s:%u", prefix, fields->address, fields->port);
        break;
    default:
        n = snprintf(spec, size, "%s", prefix);
        break;
    }
    return n >= 0 && (size_t)n < size ? plat_serial_validate(spec) : -1;
}

static int set_nonblocking_cloexec(int fd)
{
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return -1;
    return fcntl(fd, F_SETFD, FD_CLOEXEC);
}

static int open_file(const char *path, int append)
{
    int flags = O_WRONLY | O_CREAT | O_CLOEXEC | O_NONBLOCK | O_NOCTTY;
    int fd = open(path, flags | (append ? O_APPEND : 0), 0666);
    if (fd < 0) return -1;

    /* Verify the target before truncating it. A FIFO can raise SIGPIPE. */
    struct stat st;
    int error = 0;
    if (fstat(fd, &st) < 0) {
        error = errno;
    } else if (!S_ISREG(st.st_mode)) {
        error = EINVAL;
    } else if (!append && ftruncate(fd, 0) < 0) {
        error = errno;
    }
    if (!error) return fd;
    close(fd);
    errno = error;
    return -1;
}

static int make_raw_tty(int fd, struct termios *original)
{
    if (tcgetattr(fd, original) < 0) return -1;
    struct termios raw = *original;
    cfmakeraw(&raw);
    raw.c_iflag &= ~(IXOFF | IXANY);
    raw.c_cflag &= ~CSTOPB;
#ifdef CRTSCTS
    raw.c_cflag &= ~CRTSCTS;
#endif
    raw.c_cflag |= CLOCAL | CREAD;
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    return tcsetattr(fd, TCSANOW, &raw);
}

/* Linux uses a per-send flag and macOS supports suppressing SIGPIPE per socket. */
#ifdef SO_NOSIGPIPE
#define SERIAL_SEND_FLAGS 0
#else
#define SERIAL_SEND_FLAGS MSG_NOSIGNAL
#endif

static int configure_peer(int fd)
{
    if (set_nonblocking_cloexec(fd) < 0) return -1;
    int one = 1;
#ifdef SO_NOSIGPIPE
    if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)) < 0) return -1;
#endif
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return 0;
}

static uint64_t monotonic_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) return 0;
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
}

static void disconnect_peer(plat_serial *serial)
{
    if (serial->fd >= 0) close(serial->fd);
    serial->fd = -1;
    serial->connecting = 0;
    serial->tx_head = serial->tx_count = 0;
    if (serial->kind == SERIAL_TCP_CONNECT) {
        /* Avoid hammering a missing peer at UART polling frequency. */
        serial->retry_at_ms = monotonic_ms() + 250;
    }
}

static void service_connection(plat_serial *serial)
{
    if (serial->fd < 0) {
        if (serial->kind == SERIAL_TCP_LISTEN) {
            serial->fd = accept(serial->listener_fd, NULL, NULL);
            if (serial->fd >= 0 && configure_peer(serial->fd) < 0) {
                disconnect_peer(serial);
            }
        } else if (serial->kind == SERIAL_TCP_CONNECT &&
                   monotonic_ms() >= serial->retry_at_ms) {
            serial->fd = socket(AF_INET, SOCK_STREAM, 0);
            if (serial->fd < 0 || configure_peer(serial->fd) < 0) {
                disconnect_peer(serial);
            } else if (connect(serial->fd, (struct sockaddr *)&serial->address,
                               sizeof(serial->address)) < 0) {
                if (errno == EINPROGRESS || errno == EINTR) {
                    serial->connecting = 1;
                } else {
                    disconnect_peer(serial);
                }
            }
        }
        return;
    }

    if (serial->connecting) {
        struct pollfd ready = { .fd = serial->fd, .events = POLLOUT };
        if (poll(&ready, 1, 0) <= 0) return;
        int error = 0;
        socklen_t size = sizeof(error);
        if (getsockopt(serial->fd, SOL_SOCKET, SO_ERROR, &error, &size) < 0 || error) {
            disconnect_peer(serial);
        } else {
            serial->connecting = 0;
        }
    }
}

plat_serial *plat_serial_open(const char *spec, int append,
                              char *description, size_t size)
{
    if (description && size) *description = '\0';
    struct serial_spec parsed = {0};
    if (parse_spec(spec, &parsed) < 0 || parsed.kind == SERIAL_INACTIVE) {
        errno = EINVAL;
        return NULL;
    }

    plat_serial *serial = calloc(1, sizeof(*serial));
    if (!serial) return NULL;
    serial->kind = parsed.kind;
    serial->fd = serial->slave_fd = serial->listener_fd = -1;

    const char *label = parsed.path ? parsed.path : spec;
    switch (serial->kind) {
    case SERIAL_FILE:
        serial->fd = open_file(label, append);
        if (serial->fd < 0) goto fail;
        break;
    case SERIAL_PTY: {
        serial->fd = posix_openpt(O_RDWR | O_NOCTTY);
        if (serial->fd < 0 || set_nonblocking_cloexec(serial->fd) < 0 ||
            grantpt(serial->fd) < 0 || unlockpt(serial->fd) < 0) goto fail;
        label = ptsname(serial->fd);
        if (!label) goto fail;

        /* Keep the slave open so clients can detach and reattach. Configure
         * it before advertising the path to the user. */
        serial->slave_fd = open(label, O_RDWR | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
        if (serial->slave_fd < 0 ||
            make_raw_tty(serial->slave_fd, &serial->original_tty) < 0) goto fail;
        break;
    }
    case SERIAL_DEVICE: {
        int fd = open(label, O_RDWR | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) goto fail;
        if (make_raw_tty(fd, &serial->original_tty) < 0) {
            int error = errno;
            close(fd);
            errno = error;
            goto fail;
        }
        serial->fd = fd;
        break;
    }
    case SERIAL_TCP_LISTEN: {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) goto fail;
        serial->listener_fd = fd;
        int one = 1;
        if (set_nonblocking_cloexec(fd) < 0 ||
            setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) < 0 ||
            bind(fd, (struct sockaddr *)&parsed.address, sizeof(parsed.address)) < 0 ||
            listen(fd, 1) < 0) goto fail;
        break;
    }
    case SERIAL_TCP_CONNECT:
        serial->address = parsed.address;
        service_connection(serial);
        break;
    case SERIAL_INACTIVE:
        break;
    }

    if (description && size) snprintf(description, size, "%s", label);
    return serial;

fail: {
        int error = errno;
        plat_serial_close(serial);
        errno = error;
        return NULL;
    }
}

static int is_tcp(const plat_serial *serial)
{
    return serial->kind == SERIAL_TCP_LISTEN || serial->kind == SERIAL_TCP_CONNECT;
}

static int would_retry(void)
{
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

static void flush_tx(plat_serial *serial)
{
    if (serial->fd < 0 || serial->connecting || !serial->tx_count) return;

    size_t count = sizeof(serial->tx) - serial->tx_head;
    if (count > serial->tx_count) count = serial->tx_count;
    const uint8_t *data = serial->tx + serial->tx_head;
    ssize_t sent = is_tcp(serial) ? send(serial->fd, data, count, SERIAL_SEND_FLAGS)
                                  : write(serial->fd, data, count);
    if (sent > 0) {
        serial->tx_head = (serial->tx_head + (size_t)sent) % sizeof(serial->tx);
        serial->tx_count -= (size_t)sent;
    } else if (sent < 0 && !would_retry()) {
        if (is_tcp(serial)) {
            disconnect_peer(serial);
        } else {
            serial->tx_head = serial->tx_count = 0;
        }
    }
}

void plat_serial_close(plat_serial *serial)
{
    if (!serial) return;
    if (serial->fd >= 0) {
        flush_tx(serial);
        if (serial->fd >= 0) {
            if (serial->kind == SERIAL_DEVICE) {
                (void)tcsetattr(serial->fd, TCSANOW, &serial->original_tty);
            }
            close(serial->fd);
        }
    }
    if (serial->listener_fd >= 0) close(serial->listener_fd);
    if (serial->slave_fd >= 0) close(serial->slave_fd);
    free(serial);
}

void plat_serial_tx(plat_serial *serial, uint8_t byte)
{
    if (!serial) return;
    if (is_tcp(serial)) service_connection(serial);
    if (serial->fd < 0) return;

    if (serial->tx_count == sizeof(serial->tx)) flush_tx(serial);
    if (serial->fd < 0 || serial->tx_count == sizeof(serial->tx)) return;
    size_t tail = (serial->tx_head + serial->tx_count) % sizeof(serial->tx);
    serial->tx[tail] = byte;
    ++serial->tx_count;
    flush_tx(serial);
}

int plat_serial_rx(plat_serial *serial, uint8_t *byte)
{
    if (!serial || !byte) return 0;

    const int tcp = is_tcp(serial);
    if (tcp) service_connection(serial);
    if (serial->rx_pos == serial->rx_end && serial->fd >= 0 &&
        !serial->connecting && serial->kind != SERIAL_FILE) {
        ssize_t got = tcp ? recv(serial->fd, serial->rx, sizeof(serial->rx), 0)
                          : read(serial->fd, serial->rx, sizeof(serial->rx));
        if (got > 0) {
            serial->rx_pos = 0;
            serial->rx_end = (size_t)got;
        } else if (tcp && (got == 0 || !would_retry())) {
            disconnect_peer(serial);
        }
    }

    flush_tx(serial);
    if (serial->rx_pos == serial->rx_end) return 0;
    *byte = serial->rx[serial->rx_pos++];
    return 1;
}
