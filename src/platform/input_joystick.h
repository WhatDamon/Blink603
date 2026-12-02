#ifndef BEBOX_INPUT_JOYSTICK_H
#define BEBOX_INPUT_JOYSTICK_H

#include <stdint.h>

typedef struct plat_joystick plat_joystick;
typedef void (*plat_joystick_sample)(void *user, unsigned slot, int16_t x, int16_t y,
                                     unsigned buttons);

/* Up to four decimal SDL device indices or "-" (unassigned). */
int plat_joystick_validate(const char *mapping);
plat_joystick *plat_joystick_open(const char *mapping);
void plat_joystick_poll(plat_joystick *ports, plat_joystick_sample sample, void *user);
void plat_joystick_close(plat_joystick *ports);

#endif
