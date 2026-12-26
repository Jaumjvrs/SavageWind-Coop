// Steam Input's virtual controllers made up for the tests, over SDL's virtual gamepads: what the kernel and Steam say of them.
// Included before runtime/hle/input.c. A controller that isn't in dev[] is what SDL says it is. (tests/test_steam_pads.c,
// tests/test_split_join.c)
#pragma once
#include <SDL3/SDL.h>
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

// slot: the place in Steam of a virtual one, -1 for a controller itself. known: SDL has read which controller it stands for
typedef struct { SDL_JoystickID id; int event, slot; bool known; Uint16 vendor, product; SDL_Joystick *joy; } Dev;
static Dev dev[8];
static int devs;
static Dev *dev_of(SDL_JoystickID id) {
    for (int i = 0; i < devs; i++) if (dev[i].id == id) return &dev[i];
    return NULL;
}
static const char *dev_path(SDL_JoystickID id) {
    static char out[4][32];
    static int next;
    Dev *d = dev_of(id);
    if (!d) return SDL_GetGamepadPathForID(id);
    char *path = out[next++ % 4];
    snprintf(path, sizeof *out, "/dev/input/event%d", d->event);
    return path;
}
#ifdef __linux__
static FILE *dev_sys(const char *path, const char *mode) {  // /sys/class/input/event<n>/device/{name,id/vendor,id/product}
    static char line[64];
    int event = -1;
    char file[32] = "";
    if (sscanf(path, "/sys/class/input/event%d/device/%31s", &event, file) != 2) return fopen(path, mode);
    for (int i = 0; i < devs; i++) {
        if (dev[i].event != event) continue;
        bool steam = dev[i].slot >= 0;
        if (!strcmp(file, "name")) snprintf(line, sizeof line, steam ? "Microsoft X-Box 360 pad %d\n" : "Some Controller\n", dev[i].slot);
        else snprintf(line, sizeof line, "%04x\n", !strcmp(file, "id/vendor") ? (steam ? 0x28de : dev[i].vendor) : steam ? 0x11ff : dev[i].product);
        return fmemopen(line, strlen(line), "r");
    }
    return NULL;
}
#define fopen dev_sys
#endif
static Uint16 dev_ids(SDL_JoystickID id, bool vendor) {
    Dev *d = dev_of(id);
    if (!d) return vendor ? SDL_GetGamepadVendorForID(id) : SDL_GetGamepadProductForID(id);
    if (d->slot >= 0 && !d->known) return vendor ? 0x28de : 0x11ff;
    return vendor ? d->vendor : d->product;
}
static Uint64 dev_handle(SDL_Gamepad *p) {
    Dev *d = dev_of(SDL_GetGamepadID(p));
    return d && d->slot >= 0 && d->known ? 100 + (Uint64)d->slot : 0;
}
#define SDL_GetGamepadPathForID dev_path
#define SDL_GetGamepadSteamHandle dev_handle
#define SDL_GetGamepadVendorForID(id) dev_ids(id, true)
#define SDL_GetGamepadProductForID(id) dev_ids(id, false)
#define SDL_GetGamepadVendor(p) dev_ids(SDL_GetGamepadID(p), true)
#define SDL_GetGamepadProduct(p) dev_ids(SDL_GetGamepadID(p), false)

static void pump(void);  // tools/test_input_focus.c
void input_handle_event(const SDL_Event *e);
static SDL_JoystickID dev_plug(int event, int slot, bool known, Uint16 vendor, Uint16 product) {
    SDL_VirtualJoystickDesc d = {0};
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD, d.name = slot < 0 ? "Itself" : "Steam's";
    d.naxes = SDL_GAMEPAD_AXIS_COUNT, d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1, d.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    assert(id && devs < 8);
    dev[devs++] = (Dev){id, event, slot, known, vendor, product, SDL_OpenJoystick(id)};
    pump();
    return id;
}
static void dev_unplug(SDL_JoystickID id) {
    Dev *d = dev_of(id);
    assert(d && SDL_DetachVirtualJoystick(id));
    SDL_CloseJoystick(d->joy);
    pump();
    *d = dev[--devs];
}
static void dev_known(SDL_JoystickID id) {  // (up to 3 seconds after it appears)
    dev_of(id)->known = true;
    SDL_Event e = {0};
    e.type = SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED, e.gdevice.which = id;
    input_handle_event(&e);
}
static void dev_button(SDL_JoystickID id, int button, bool down) {
    assert(SDL_SetJoystickVirtualButton(dev_of(id)->joy, button, down));
}
