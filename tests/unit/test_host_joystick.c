#include "platform/input_joystick.h"

#include <stdio.h>

#ifdef BEBOX_HAVE_SDL2
#include <SDL2/SDL.h>
#endif

#ifdef BEBOX_HAVE_SDL2
#if SDL_VERSION_ATLEAST(2, 0, 14)
struct input_sample {
    int16_t x, y;
    unsigned buttons;
};

static void save_sample(void *user, unsigned slot, int16_t x, int16_t y, unsigned buttons)
{
    struct input_sample *slots = user;
    slots[slot] = (struct input_sample){x, y, buttons};
}

static int verify_virtual_joystick(void)
{
    if (SDL_InitSubSystem(SDL_INIT_JOYSTICK) != 0) return 77;
    int result = 1;
    int index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 2, 2, 0);
    SDL_Joystick *virtual_device = NULL;
    plat_joystick *ports = NULL;
    if (index < 0) goto cleanup;
    virtual_device = SDL_JoystickOpen(index);
    if (!virtual_device) goto cleanup;
    char mapping[64];
    snprintf(mapping, sizeof mapping, "-,-,%d,-", index);
    ports = plat_joystick_open(mapping);
    if (!ports) goto cleanup;
    if (SDL_JoystickSetVirtualAxis(virtual_device, 0, 12345) != 0 ||
        SDL_JoystickSetVirtualAxis(virtual_device, 1, -23456) != 0 ||
        SDL_JoystickSetVirtualButton(virtual_device, 1, 1) != 0) goto cleanup;
    struct input_sample slots[4] = {{0}};
    plat_joystick_poll(ports, save_sample, slots);
    if (slots[2].x != 12345 || slots[2].y != -23456 || slots[2].buttons != 2 ||
        slots[0].x || slots[0].y || slots[0].buttons) goto cleanup;
    if (SDL_JoystickDetachVirtual(index) != 0) goto cleanup;
    index = -1;
    plat_joystick_poll(ports, save_sample, slots);
    if (!slots[2].x && !slots[2].y && !slots[2].buttons) result = 0;
cleanup:
    plat_joystick_close(ports);
    if (virtual_device) SDL_JoystickClose(virtual_device);
    if (index >= 0) SDL_JoystickDetachVirtual(index);
    SDL_QuitSubSystem(SDL_INIT_JOYSTICK);
    if (result == 1) fprintf(stderr, "Virtual joystick mapping failed: %s\n", SDL_GetError());
    return result;
}
#endif
#endif

int main(void)
{
    if (plat_joystick_validate("0,1,-,-") != 0 || plat_joystick_validate("") != 0 ||
        plat_joystick_validate("0,") == 0 || plat_joystick_validate("0,1,2,3,4") == 0) return 1;
#ifdef BEBOX_HAVE_SDL2
#if SDL_VERSION_ATLEAST(2, 0, 14)
    return verify_virtual_joystick();
#endif
#endif
    return 77;
}
