/* Drive the production host bridge over the emulator's serial port 2 PTY. */
#include "platform/guest_bridge.h"

#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint64_t milliseconds(void)
{
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

int main(int argc, char **argv)
{
    const int clipboard_only = argc == 3 && !strcmp(argv[2], "--clipboard-only");
    if (argc != 2 && !clipboard_only) return 2;
    int fd = open(argv[1], O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) { perror("open serial2"); return 1; }
    guest_bridge bridge;
    guest_bridge_init(&bridge, 1503);
    const char reply[] = "Guest: Blink603 \xe2\x9c\x93";
    const char *text = reply + strlen("Guest: ");
    int sent = 0, received = 0, accepted = 0;
    const uint64_t start = milliseconds();
    while (milliseconds() - start < 220000) {
        guest_bridge_step(&bridge, milliseconds() - start, 1);
        if (!sent) sent = guest_bridge_send(&bridge, text, strlen(text), 1);
        if (!received && bridge.result == 1 && !strcmp(bridge.incoming, reply)) {
            if (clipboard_only) {
                printf("Clipboard round trip completed with %s\n", bridge.version);
                close(fd);
                return 0;
            }
            received = guest_bridge_shutdown(&bridge);
        }
        uint8_t byte;
        while (guest_bridge_tx(&bridge, &byte))
            if (write(fd, &byte, 1) != 1) { perror("write serial2"); close(fd); return 1; }
        struct pollfd input = {.fd = fd, .events = POLLIN};
        int ready = poll(&input, 1, 10);
        if (ready == 0) continue;
        if (ready < 0 || !(input.revents & POLLIN)) break;
        unsigned char buffer[1024];
        ssize_t count = read(fd, buffer, sizeof buffer);
        if (count <= 0) break;
        for (ssize_t i = 0; i < count; ++i) {
            guest_bridge_rx(&bridge, buffer[i]);
            if (bridge.shutdown == GUEST_SHUTDOWN_ACCEPTED) accepted = 1;
        }
        if (bridge.shutdown == GUEST_SHUTDOWN_FINISHING) break;
    }
    close(fd);
    printf("daemon %s, send %d, clipboard reply %d, shutdown accepted %d, final state %d\n",
           bridge.version, bridge.result, received, accepted, bridge.shutdown);
    return !(sent && received && accepted && bridge.shutdown == GUEST_SHUTDOWN_FINISHING);
}
