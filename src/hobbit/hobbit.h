#ifndef BLINK603_HOBBIT_H
#define BLINK603_HOBBIT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct blink_hobbit blink_hobbit;

/* Check a raw hard disk candidate for the setup wizard without writing to it. */
int blink_hobbit_check_disk(const char *path, char *error, size_t size);
int blink_hobbit_check_floppy(const char *path, int boot, char *error, size_t size);
int blink_hobbit_format_target(int fd, uint64_t bytes);

typedef struct {
    unsigned ram_mb;
    const char *scsi[7];
    const char *floppy, *kernel, *nvram;
    void (*serial)(void *, unsigned port, uint8_t);
    void *user;
    int (*serial_rx)(void *, unsigned port, uint8_t *);
} blink_hobbit_config;

/* Paths are copied. Serial ports are zero-based (0 and 1).
 * Callbacks are optional and run synchronously. serial_rx returns 1 and
 * fills the byte on success. Use this API from a single thread. */
blink_hobbit *blink_hobbit_create(const blink_hobbit_config *, char *, size_t);
void blink_hobbit_destroy(blink_hobbit *);
/* Boot or restart from the currently configured media. */
int blink_hobbit_boot(blink_hobbit *, char *, size_t);
/* Persist modified RTC/NVRAM state. */
int blink_hobbit_save(blink_hobbit *, char *, size_t);
void blink_hobbit_run(blink_hobbit *, uint64_t ticks);
uint64_t blink_hobbit_ticks_per_second(const blink_hobbit *);
/* The returned 0xAARRGGBB buffer is borrowed until the next run or boot. */
int blink_hobbit_frame(const blink_hobbit *, unsigned *w, unsigned *h,
    const uint32_t **pixels);
/* Set-1 make bytes, with E0 for extended and F0 for release. */
int blink_hobbit_key(blink_hobbit *, uint8_t byte);
/* Positive Y points up. Button bits 0, 1 and 2 are left, right and middle. */
int blink_hobbit_mouse(blink_hobbit *, int dx, int dy_up, unsigned buttons);
/* NULL ejects. A failed insertion leaves the previous disk in place. */
int blink_hobbit_floppy(blink_hobbit *, const char *path, char *, size_t);

#ifdef __cplusplus
}
#endif

#endif
