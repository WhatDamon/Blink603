#ifndef BEEBOX_PLATFORM_SERIAL_BACKEND_H
#define BEEBOX_PLATFORM_SERIAL_BACKEND_H

#include <stddef.h>
#include <stdint.h>

typedef struct plat_serial plat_serial;

/* Syntax only. Returns 0 for valid specs (including "" and "off"), -1 otherwise.
 * TCP endpoints use numeric IPv4 addresses and decimal ports in 1..65535. */
int plat_serial_validate(const char *spec);

typedef enum {
    PLAT_SERIAL_INHERIT, PLAT_SERIAL_OFF, PLAT_SERIAL_PTY, PLAT_SERIAL_FILE,
    PLAT_SERIAL_DEVICE, PLAT_SERIAL_TCP_LISTEN, PLAT_SERIAL_TCP_CONNECT, PLAT_SERIAL_MODES
} plat_serial_mode;
typedef struct {
    plat_serial_mode mode;
    char path[1024], address[16];
    unsigned port;
} plat_serial_fields;
int plat_serial_read_fields(const char *spec, plat_serial_fields *fields);
int plat_serial_write_fields(char *spec, size_t size, const plat_serial_fields *fields);

/* Open one endpoint. The caller handles "" (inherit) and "off" (disabled).
 * append only affects file:PATH (a regular file). A TCP connector may open
 * before its peer. Host ttys use raw 8N1 at the existing line speed.
 * An optional description receives the path or TCP spec, or an empty string
 * on failure. Open returns NULL and sets errno on failure. */
plat_serial *plat_serial_open(const char *spec, int append,
                              char *description, size_t size);
void plat_serial_close(plat_serial *serial);

/* Use from one thread. Calls service the endpoint without waiting for a peer
 * or buffer space. TX drops new bytes when full or when there is no peer.
 * A TCP connection in progress can queue bytes. RX writes to byte only
 * when returning 1. */
void plat_serial_tx(plat_serial *serial, uint8_t byte);
int plat_serial_rx(plat_serial *serial, uint8_t *byte);

#endif /* BEEBOX_PLATFORM_SERIAL_BACKEND_H */
