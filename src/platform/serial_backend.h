#ifndef BEEBOX_PLATFORM_SERIAL_BACKEND_H
#define BEEBOX_PLATFORM_SERIAL_BACKEND_H

#include <stddef.h>
#include <stdint.h>

typedef struct plat_serial plat_serial;

/* Syntax only. Returns 0 for valid specs (including "" and "off"), -1 otherwise.
 * TCP endpoints use numeric IPv4 addresses and decimal ports in 1..65535. */
int plat_serial_validate(const char *spec);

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
