#ifndef BEBUS_GAMEPORT_H
#define BEBUS_GAMEPORT_H

#include <stdint.h>

typedef struct {
    uint32_t clocks_remaining;
    uint16_t mux;
    uint16_t result;
    uint8_t control;
    uint8_t done;

    int16_t axes[4][2];
    uint8_t buttons; /* Active-low guest register. */
} gameport_dev;

/* Cancel the conversion, clear the registers, and restore neutral host input. */
void gameport_reset(gameport_dev *dev);

/* Absolute ISA byte ports. Return 1 for a decoded port, 0 otherwise.
 * Reads leave *out unchanged on a miss. Writes to read-only ports are handled.
 * A control write starts or restarts the conversion at the supplied clock_hz.
 * The previous result stays readable until the conversion completes. */
int gameport_read(gameport_dev *dev, uint16_t port, uint8_t *out);
int gameport_write(gameport_dev *dev, uint16_t port, uint8_t value,
                   uint32_t clock_hz);

/* Sticks 0..3, axes INT16_MIN..INT16_MAX (0 is center).
 * Button bits 0 and 1 are set when pressed. Invalid stick indices are ignored. */
void gameport_set_stick(gameport_dev *dev, unsigned stick,
                        int16_t x, int16_t y, unsigned buttons);

/* Advance by machine clocks. Completion samples the current mux and axes. */
void gameport_tick(gameport_dev *dev, uint32_t clocks);

#endif /* BEBUS_GAMEPORT_H */
