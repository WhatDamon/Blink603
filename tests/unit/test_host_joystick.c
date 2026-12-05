#include "platform/input_joystick.h"

#include <stdio.h>

#ifdef BEBOX_HAVE_SDL3
#include <SDL3/SDL.h>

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
    if (!SDL_InitSubSystem(SDL_INIT_JOYSTICK)) return 77;
    int result = 1;
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = 2;
    desc.nbuttons = 2;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    SDL_Joystick *virtual_device = NULL;
    SDL_JoystickID *devices = NULL;
    plat_joystick *ports = NULL;
    if (!id) goto cleanup;
    virtual_device = SDL_OpenJoystick(id);
    if (!virtual_device) goto cleanup;
    int count = 0;
    devices = SDL_GetJoysticks(&count);
    if (!devices) goto cleanup;
    int index = 0;
    while (index < count && devices[index] != id) ++index;
    if (index == count) goto cleanup;
    char mapping[64];
    snprintf(mapping, sizeof mapping, "-,-,%d,-", index);
    ports = plat_joystick_open(mapping);
    if (!ports) goto cleanup;
    if (!SDL_SetJoystickVirtualAxis(virtual_device, 0, 12345) ||
        !SDL_SetJoystickVirtualAxis(virtual_device, 1, -23456) ||
        !SDL_SetJoystickVirtualButton(virtual_device, 1, true)) goto cleanup;
    struct input_sample slots[4] = {{0}};
    plat_joystick_poll(ports, save_sample, slots);
    if (slots[2].x != 12345 || slots[2].y != -23456 || slots[2].buttons != 2 ||
        slots[0].x || slots[0].y || slots[0].buttons) goto cleanup;
    if (!SDL_DetachVirtualJoystick(id)) goto cleanup;
    id = 0;
    SDL_CloseJoystick(virtual_device);
    virtual_device = NULL;
    plat_joystick_poll(ports, save_sample, slots);
    if (slots[2].x || slots[2].y || slots[2].buttons) goto cleanup;

    id = SDL_AttachVirtualJoystick(&desc);
    if (!id) goto cleanup;
    virtual_device = SDL_OpenJoystick(id);
    if (!virtual_device || !SDL_SetJoystickVirtualAxis(virtual_device, 0, -100)) goto cleanup;
    plat_joystick_poll(ports, save_sample, slots);
    if (slots[2].x == -100 && !slots[2].y && !slots[2].buttons) result = 0;
cleanup:
    plat_joystick_close(ports);
    SDL_free(devices);
    if (virtual_device) SDL_CloseJoystick(virtual_device);
    if (id) SDL_DetachVirtualJoystick(id);
    SDL_QuitSubSystem(SDL_INIT_JOYSTICK);
    if (result == 1) fprintf(stderr, "Virtual joystick mapping failed: %s\n", SDL_GetError());
    return result;
}
#endif

int main(void)
{
    if (plat_joystick_validate("0,1,-,-") != 0 || plat_joystick_validate("") != 0 ||
        plat_joystick_validate("0,") == 0 || plat_joystick_validate("0,1,2,3,4") == 0) return 1;
#ifdef BEBOX_HAVE_SDL3
    return verify_virtual_joystick();
#else
    return 77;
#endif
}
