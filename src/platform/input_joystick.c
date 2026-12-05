#include "platform/input_joystick.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>

#ifdef BEBOX_HAVE_SDL3
#include <SDL3/SDL.h>
#endif

enum { GAMEPORT_SLOTS = 4 };

static int parse_mapping(const char *text, int indices[GAMEPORT_SLOTS])
{
    for (unsigned i = 0; i < GAMEPORT_SLOTS; ++i) indices[i] = -1;
    if (!text || !*text) return 0;
    for (unsigned i = 0; i < GAMEPORT_SLOTS; ++i) {
        if (*text == '-') {
            ++text;
        } else {
            if (*text < '0' || *text > '9') return -1;
            char *end;
            errno = 0;
            const long index = strtol(text, &end, 10);
            if (errno == ERANGE || index > INT_MAX) return -1;
            indices[i] = (int)index;
            text = end;
        }
        if (!*text) return 0;
        if (*text++ != ',') return -1;
    }
    return -1;
}

int plat_joystick_validate(const char *mapping)
{
    int indices[GAMEPORT_SLOTS];
    return parse_mapping(mapping, indices);
}

#ifdef BEBOX_HAVE_SDL3
struct plat_joystick {
    int indices[GAMEPORT_SLOTS];
    SDL_Joystick *devices[GAMEPORT_SLOTS];
};
#endif

plat_joystick *plat_joystick_open(const char *mapping)
{
#ifdef BEBOX_HAVE_SDL3
    int indices[GAMEPORT_SLOTS];
    if (parse_mapping(mapping, indices) != 0) { errno = EINVAL; return NULL; }
    plat_joystick *ports = calloc(1, sizeof *ports);
    if (!ports) return NULL;
    if (!SDL_InitSubSystem(SDL_INIT_JOYSTICK)) {
        free(ports);
        errno = ENODEV;
        return NULL;
    }
    for (unsigned i = 0; i < GAMEPORT_SLOTS; ++i) ports->indices[i] = indices[i];
    return ports;
#else
    (void)mapping;
    errno = ENOSYS;
    return NULL;
#endif
}

void plat_joystick_poll(plat_joystick *ports, plat_joystick_sample sample, void *user)
{
#ifdef BEBOX_HAVE_SDL3
    if (!ports || !sample) return;
    SDL_UpdateJoysticks();
    SDL_JoystickID *ids = NULL;
    int connected = 0;
    int enumerated = 0;
    for (unsigned i = 0; i < GAMEPORT_SLOTS; ++i) {
        SDL_Joystick *device = ports->devices[i];
        if (device && !SDL_JoystickConnected(device)) {
            SDL_CloseJoystick(device);
            ports->devices[i] = device = NULL;
        }
        const int index = ports->indices[i];
        if (!device && index >= 0) {
            if (!enumerated) {
                ids = SDL_GetJoysticks(&connected);
                enumerated = 1;
            }
            if (ids && index < connected)
                ports->devices[i] = device = SDL_OpenJoystick(ids[index]);
        }
        if (!device) {
            sample(user, i, 0, 0, 0);
            continue;
        }
        const int axes = SDL_GetNumJoystickAxes(device);
        const int buttons = SDL_GetNumJoystickButtons(device);
        const unsigned pressed = (buttons > 0 && SDL_GetJoystickButton(device, 0)) |
            ((unsigned)(buttons > 1 && SDL_GetJoystickButton(device, 1)) << 1);
        sample(user, i, axes > 0 ? SDL_GetJoystickAxis(device, 0) : 0,
               axes > 1 ? SDL_GetJoystickAxis(device, 1) : 0, pressed);
    }
    SDL_free(ids);
#else
    (void)ports;
    (void)sample;
    (void)user;
#endif
}

void plat_joystick_close(plat_joystick *ports)
{
#ifdef BEBOX_HAVE_SDL3
    if (!ports) return;
    for (unsigned i = 0; i < GAMEPORT_SLOTS; ++i)
        if (ports->devices[i]) SDL_CloseJoystick(ports->devices[i]);
    SDL_QuitSubSystem(SDL_INIT_JOYSTICK);
    free(ports);
#else
    (void)ports;
#endif
}
