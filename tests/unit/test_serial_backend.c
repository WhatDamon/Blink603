#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif

#include "platform/serial_backend.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

#define CHECK(cond)                                                           \
    do {                                                                      \
        if (!(cond)) {                                                        \
            fprintf(stderr, "FAIL %s:%d: %s (errno %d)\n",                     \
                    __FILE__, __LINE__, #cond, errno);                         \
            exit(EXIT_FAILURE);                                               \
        }                                                                     \
    } while (0)

static const uint8_t raw_bytes[] = {0, '\r', '\n', 0x03, 0x11, 0x13, 0x7f, 0xff};

static void test_specs(void)
{
    const char *valid[] = {
        "", "off", "file:relative:name", "device:/dev/tty", "pty",
        "tcp-listen:0.0.0.0:1", "tcp-connect:127.0.0.1:65535",
    };
    const char *invalid[] = {
        NULL, "none", "pty:", "file:", "device:", "tcp-listen:1234",
        "tcp-connect:localhost:5000", "tcp-connect:127.0.0.1:0",
        "tcp-connect:127.0.0.1:65536", "tcp-connect:127.0.0.1:999999999999",
        "tcp-connect:127.0.0.1:", "tcp-connect:127.0.0.1:+1",
        "tcp-connect:127.0.0.1: 1", "tcp-connect:127.0.0.1:1 ",
        "tcp-listen:127.0.0.256:1", "tcp-listen:127.0.0.1:1:2",
    };
    for (size_t i = 0; i < sizeof(valid) / sizeof(*valid); ++i) {
        CHECK(plat_serial_validate(valid[i]) == 0);
    }
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        char description[] = "stale";
        CHECK(plat_serial_validate(invalid[i]) == -1);
        errno = 0;
        CHECK(plat_serial_open(invalid[i], 0, description, sizeof(description)) == NULL);
        CHECK(description[0] == '\0' && errno == EINVAL);
    }
    CHECK(plat_serial_open("", 0, NULL, 0) == NULL);
    CHECK(plat_serial_open("off", 0, NULL, 0) == NULL);
    plat_serial_close(NULL);
    plat_serial_tx(NULL, 0xff);
    uint8_t byte = 42;
    CHECK(plat_serial_rx(NULL, &byte) == 0 && byte == 42);
}

enum { PORT_COUNT = 4 };
static char log_paths[PORT_COUNT][sizeof("/tmp/blink603-serial-XXXXXX")];
static size_t log_count;

static void cleanup_logs(void)
{
    for (size_t i = 0; i < log_count; ++i) {
        unlink(log_paths[i]);
    }
}

static void test_files(void)
{
    char specs[PORT_COUNT][sizeof(log_paths[0]) + sizeof("file:")];
    plat_serial *ports[PORT_COUNT];
    CHECK(atexit(cleanup_logs) == 0);
    for (size_t i = 0; i < PORT_COUNT; ++i) {
        strcpy(log_paths[i], "/tmp/blink603-serial-XXXXXX");
        int fd = mkstemp(log_paths[i]);
        CHECK(fd >= 0);
        ++log_count;
        CHECK(write(fd, "old log contents", 16) == 16);
        CHECK(close(fd) == 0);
        snprintf(specs[i], sizeof(specs[i]), "file:%s", log_paths[i]);

        char description[128];
        ports[i] = plat_serial_open(specs[i], 0, description, sizeof(description));
        CHECK(ports[i] != NULL && strcmp(description, log_paths[i]) == 0);
        uint8_t byte = 42;
        CHECK(plat_serial_rx(ports[i], &byte) == 0 && byte == 42);
    }
    for (size_t i = 0; i < sizeof(raw_bytes); ++i) {
        for (size_t port = 0; port < PORT_COUNT; ++port) {
            plat_serial_tx(ports[port], (uint8_t)(raw_bytes[i] + port));
        }
    }
    for (size_t port = 0; port < PORT_COUNT; ++port) {
        plat_serial_close(ports[port]);
        char tiny[1] = {'?'};
        ports[port] = plat_serial_open(specs[port], 1, tiny, sizeof(tiny));
        CHECK(ports[port] != NULL && tiny[0] == '\0');
        plat_serial_tx(ports[port], (uint8_t)port);
        plat_serial_close(ports[port]);

        FILE *log = fopen(log_paths[port], "rb");
        CHECK(log != NULL);
        for (size_t i = 0; i < sizeof(raw_bytes); ++i) {
            CHECK(fgetc(log) == (uint8_t)(raw_bytes[i] + port));
        }
        CHECK(fgetc(log) == (int)port);
        CHECK(fgetc(log) == EOF && feof(log));
        CHECK(fclose(log) == 0);
    }
    CHECK(plat_serial_open("file:/dev/null", 0, NULL, 0) == NULL);
    char device_spec[sizeof(log_paths[0]) + sizeof("device:")];
    snprintf(device_spec, sizeof(device_spec), "device:%s", log_paths[0]);
    CHECK(plat_serial_open(device_spec, 0, NULL, 0) == NULL && errno == ENOTTY);
    puts("PASS four independent file logs, truncate and append");
}

static int pty_unavailable(int error)
{
    return error == ENOENT || error == ENODEV || error == ENXIO ||
           error == ENOSYS || error == ENOTSUP || error == ENOSPC ||
           error == EACCES || error == EPERM;
}

static void exchange_tty_bytes(plat_serial *serial, int peer)
{
    for (size_t i = 0; i < sizeof(raw_bytes); ++i) {
        plat_serial_tx(serial, raw_bytes[i]);
    }
    for (size_t i = 0; i < sizeof(raw_bytes); ++i) {
        struct pollfd ready = { .fd = peer, .events = POLLIN };
        uint8_t byte;
        CHECK(poll(&ready, 1, 2000) == 1);
        CHECK(read(peer, &byte, 1) == 1 && byte == raw_bytes[i]);
    }

    CHECK(write(peer, raw_bytes, sizeof(raw_bytes)) == (ssize_t)sizeof(raw_bytes));
    size_t received = 0;
    for (int attempt = 0; attempt < 2000 && received < sizeof(raw_bytes); ++attempt) {
        uint8_t byte;
        if (plat_serial_rx(serial, &byte)) {
            CHECK(byte == raw_bytes[received++]);
        } else {
            poll(NULL, 0, 1);
        }
    }
    CHECK(received == sizeof(raw_bytes));
    uint8_t byte = 42;
    CHECK(plat_serial_rx(serial, &byte) == 0 && byte == 42);
}

static uint8_t tty_pattern(size_t offset)
{
    return (uint8_t)(offset * 37 + offset / 251);
}

static void test_pty_backpressure(plat_serial *serial, int peer)
{
    const size_t offered = 128 * 1024;
    for (size_t i = 0; i < offered; ++i) {
        plat_serial_tx(serial, tty_pattern(i));
    }

    size_t received = 0;
    for (;;) {
        uint8_t byte, chunk[512];
        CHECK(plat_serial_rx(serial, &byte) == 0); /* Also pumps pending TX. */
        struct pollfd ready = { .fd = peer, .events = POLLIN };
        int result = poll(&ready, 1, 20);
        if (result == 0) break;
        CHECK(result == 1);
        ssize_t count = read(peer, chunk, sizeof(chunk));
        CHECK(count > 0 && received + (size_t)count <= offered);
        for (ssize_t i = 0; i < count; ++i) {
            CHECK(chunk[i] == tty_pattern(received++));
        }
    }
    CHECK(received > 0 && received < offered);
    exchange_tty_bytes(serial, peer);
}

static void test_ptys(void)
{
    int master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (master < 0 && pty_unavailable(errno)) {
        printf("SKIP PTY and tty device roundtrip (%s)\n", strerror(errno));
        return;
    }
    CHECK(master >= 0);
    CHECK(grantpt(master) == 0 && unlockpt(master) == 0);

    char description[128];
    plat_serial *serial = plat_serial_open("pty", 0, description, sizeof(description));
    CHECK(serial != NULL && strncmp(description, "/dev/", 5) == 0);
    uint8_t byte = 42;
    CHECK(plat_serial_rx(serial, &byte) == 0 && byte == 42);
    int slave = open(description, O_RDWR | O_NOCTTY | O_NONBLOCK);
    CHECK(slave >= 0);
    exchange_tty_bytes(serial, slave);
    CHECK(close(slave) == 0);
    slave = open(description, O_RDWR | O_NOCTTY | O_NONBLOCK);
    CHECK(slave >= 0);
    exchange_tty_bytes(serial, slave);
    test_pty_backpressure(serial, slave);
    plat_serial_close(serial);
    CHECK(close(slave) == 0);
    puts("PASS PTY raw roundtrip, slave reattach, and TX backpressure");

    const char *device = ptsname(master);
    CHECK(device != NULL);
    char spec[sizeof(description) + sizeof("device:")];
    CHECK(strlen(device) < sizeof(description));
    snprintf(spec, sizeof(spec), "device:%s", device);
    slave = open(device, O_RDWR | O_NOCTTY | O_NONBLOCK);
    CHECK(slave >= 0);
    struct termios original, restored;
    CHECK(tcgetattr(slave, &original) == 0);
    serial = plat_serial_open(spec, 0, description, sizeof(description));
    CHECK(serial != NULL && strcmp(description, spec + sizeof("device:") - 1) == 0);
    exchange_tty_bytes(serial, master);
    plat_serial_close(serial);
    CHECK(tcgetattr(slave, &restored) == 0);
    CHECK(original.c_iflag == restored.c_iflag && original.c_oflag == restored.c_oflag);
    CHECK(original.c_cflag == restored.c_cflag);
    tcflag_t lflag_mask = (tcflag_t)-1;
#ifdef PENDIN
    /* Darwin sets PENDIN when canonical mode is restored. This is tty state. */
    lflag_mask &= ~PENDIN;
#endif
    CHECK((original.c_lflag & lflag_mask) == (restored.c_lflag & lflag_mask));
    CHECK(memcmp(original.c_cc, restored.c_cc, sizeof(original.c_cc)) == 0);
    CHECK(close(slave) == 0 && close(master) == 0);
    puts("PASS tty device raw roundtrip and termios restoration");
}

static unsigned available_tcp_port(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    struct sockaddr_in address = {
        .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
    };
    socklen_t size = sizeof(address);
    CHECK(bind(fd, (struct sockaddr *)&address, sizeof(address)) == 0);
    CHECK(getsockname(fd, (struct sockaddr *)&address, &size) == 0);
    CHECK(close(fd) == 0);
    return ntohs(address.sin_port);
}

static void exchange_tcp_bytes(plat_serial *server, plat_serial *client)
{
    const uint8_t ping = 0x5a;
    uint8_t byte;
    int ready = 0;
    for (int attempt = 0; attempt < 4000; ++attempt) {
        plat_serial_tx(client, ping);
        if (plat_serial_rx(server, &byte)) {
            CHECK(byte == ping);
            ready = 1;
            break;
        }
        CHECK(plat_serial_rx(client, &byte) == 0);
        poll(NULL, 0, 1);
    }
    CHECK(ready);
    for (size_t i = 0; i < sizeof(raw_bytes); ++i) {
        plat_serial_tx(server, raw_bytes[i]);
        plat_serial_tx(client, raw_bytes[sizeof(raw_bytes) - i - 1]);
    }

    size_t server_count = 0, client_count = 0;
    for (int attempt = 0; attempt < 2000; ++attempt) {
        if (plat_serial_rx(server, &byte)) {
            /* Multiple pings may have been sent while connecting. */
            if (server_count > 0 || byte != ping) {
                CHECK(server_count < sizeof(raw_bytes));
                CHECK(byte == raw_bytes[sizeof(raw_bytes) - server_count - 1]);
                ++server_count;
            }
        }
        if (plat_serial_rx(client, &byte)) {
            CHECK(client_count < sizeof(raw_bytes));
            CHECK(byte == raw_bytes[client_count++]);
        }
        if (server_count == sizeof(raw_bytes) && client_count == sizeof(raw_bytes)) {
            return;
        }
        poll(NULL, 0, 1);
    }
    CHECK(server_count == sizeof(raw_bytes) && client_count == sizeof(raw_bytes));
}

static void test_tcp(void)
{
    char listen_spec[64], connect_spec[64], description[64];
    unsigned port = 0;
    plat_serial *server = NULL;
    for (int attempt = 0; attempt < 8 && !server; ++attempt) {
        port = available_tcp_port();
        snprintf(listen_spec, sizeof(listen_spec), "tcp-listen:127.0.0.1:%u", port);
        server = plat_serial_open(listen_spec, 0, description, sizeof(description));
        CHECK(server != NULL || errno == EADDRINUSE);
    }
    CHECK(server != NULL && strcmp(description, listen_spec) == 0);
    uint8_t byte = 42;
    CHECK(plat_serial_rx(server, &byte) == 0 && byte == 42);
    plat_serial_tx(server, 0xaa);

    snprintf(connect_spec, sizeof(connect_spec), "tcp-connect:127.0.0.1:%u", port);
    plat_serial *client = plat_serial_open(connect_spec, 0, description, sizeof(description));
    CHECK(client != NULL && strcmp(description, connect_spec) == 0);
    exchange_tcp_bytes(server, client);

    plat_serial_close(server);
    for (int i = 0; i < 10; ++i) {
        plat_serial_tx(client, 0xff);
        CHECK(plat_serial_rx(client, &byte) == 0);
        poll(NULL, 0, 1);
    }
    server = plat_serial_open(listen_spec, 0, NULL, 0);
    CHECK(server != NULL);
    exchange_tcp_bytes(server, client);
    puts("PASS TCP binary roundtrip and connector retry");

    plat_serial_close(client);
    CHECK(plat_serial_rx(server, &byte) == 0);
    client = plat_serial_open(connect_spec, 0, NULL, 0);
    CHECK(client != NULL);
    exchange_tcp_bytes(server, client);
    puts("PASS TCP listener accepts a replacement peer");
    plat_serial_close(client);
    plat_serial_close(server);
}

int main(void)
{
    alarm(20);
    test_specs();
    test_files();
    test_ptys();
    test_tcp();
    return EXIT_SUCCESS;
}
