// Steam Input's virtual controllers in split screen (Linux, Gaming Mode): the number each one gets, and one that comes back
// while playing, by itself first and then as Steam's. In player 2's game (SAVAGEWIND_PAD=2), and with "one" in a game alone.
// SDL's virtual gamepads; what the kernel and Steam say of them is made up here. No game files. make test-steam-pads
#include <stdio.h>
#ifndef __linux__
int main(void) { puts("test_steam_pads: skipped, Linux only"); return 0; }
#else
#include "fake_steam_pads.h"
#define main focus_main
#include "../tools/test_input_focus.c"
#undef main
static bool handheld_pc;
bool settings_handheld(void) { return handheld_pc; }

static SDL_JoystickID in_use(void) { return pad ? SDL_GetGamepadID(pad) : 0; }
static void press(SDL_JoystickID id) {
    dev_button(id, SDL_GAMEPAD_BUTTON_SOUTH, true), pump();
    dev_button(id, SDL_GAMEPAD_BUTTON_SOUTH, false), pump();
}
static void key(void) {
    SDL_Event e = {0};
    e.type = SDL_EVENT_KEY_DOWN, e.key.scancode = SDL_SCANCODE_W, e.key.down = true;
    test_now_ns += 1000000, input_handle_event(&e);
    e.type = SDL_EVENT_KEY_UP, e.key.down = false, input_handle_event(&e);
}
static void mouse(void) {  // (held for the camera, no controller used for a while)
    SDL_Event e = {0};
    e.type = SDL_EVENT_MOUSE_MOTION, e.motion.xrel = 12;
    mouse_held = true, test_now_ns += 3000000000, input_handle_event(&e), mouse_held = false;
}
static void number(SDL_JoystickID id, int want) {  // the same in every player's game. 0: none
    SDL_JoystickID ids[8], table[PADS_MAX + 1];
    bool virt[PADS_MAX];
    int got = 0;
    for (int i = 0; i < devs; i++) ids[i] = dev[i].id;
    pad_table(ids, devs, table, virt);
    for (int c = 1; c <= PADS_MAX; c++) if (table[c] == id) got = c;
    if (got != want) fprintf(stderr, "    controller %d expected, got %d\n", want, got);
    assert(got == want);
}

int main(int argc, char **argv) {
    setbuf(stdout, NULL);  // (which one failed)
    bool alone = argc > 1 && !strcmp(argv[1], "one");
    if (alone) unsetenv("SAVAGEWIND_PAD");
    else setenv("SAVAGEWIND_PAD", "2", 1);
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "0"), SDL_SetHint(SDL_HINT_JOYSTICK_LINUX_CLASSIC, "0");
    assert(SDL_Init(SDL_INIT_GAMEPAD));
    { int n = 0; SDL_JoystickID *ids = SDL_GetGamepads(&n); SDL_free(ids); if (n) { puts("test_steam_pads: skipped, a controller is connected"); return 0; } }
    for (int i = 0; i < BIND_PAD_COUNT; i++) g_bind_pad[i] = -1;
    const Uint16 V = 0x18d1, P = 0x9400;  // player 2's controller
    focus(true);

    if (alone) {
        puts("  one player: a controller connected while playing, by itself, then as Steam's: never without buttons");
        SDL_JoystickID first = dev_plug(12, -1, true, V, P);
        assert(in_use() == first);
        SDL_JoystickID second = dev_plug(8, 0, false, V, P);
        assert(in_use() && npads == 2);
        dev_known(second), assert(in_use() == second);
        dev_unplug(first), assert(in_use() == second);

        puts("  ... beside the console's own: still that one, once SDL knows whose Steam's is");
        SDL_JoystickID console = dev_plug(9, 1, true, 0x28de, 0x12fe), late = dev_plug(14, -1, true, 0x45e, 0xb13);
        press(late), assert(in_use() == late && input_pad_number() == 3);
        SDL_JoystickID late_steam = dev_plug(15, 2, false, 0x45e, 0xb13);
        assert(in_use() == late);
        dev_known(late_steam), assert(in_use() == late_steam && input_pad_number() == 3);

        puts("  the controller player 1 uses, for split screen: none after a key. Not for the mouse moving, nor on a handheld");
        press(console), assert(in_use() == console && input_pad_number() == 2);
        mouse(), assert(last_device == DEVICE_KEYBOARD && input_pad_number() == 2);
        key(), assert(!input_pad_number());
        handheld_pc = true, assert(input_pad_number() == 2), handheld_pc = false;
        press(console), assert(input_pad_number() == 2);
        user_touched_kbd = false;
        dev_unplug(late), dev_unplug(late_steam), press(second), dev_unplug(console), assert(in_use() == second);

        puts("  player 2 joins, with a controller of the same model: player 1's goes, player 2's isn't read here");
        first = dev_plug(13, -1, true, V, P);
        SDL_JoystickID other = dev_plug(14, 1, true, V, P), other_itself = dev_plug(15, -1, true, V, P);
        assert(in_use() == second && npads == 4);
        test_host_pad = 1, input_split_pad_update();
        assert(in_use() == second);
        for (int i = 0; i < npads; i++) assert(SDL_GetGamepadID(pads[i]) != other);
        dev_unplug(second), assert(!pad && !npads);
        dev_unplug(first), assert(!pad && !npads);
        first = dev_plug(16, -1, true, V, P), assert(in_use() != other && in_use() != other_itself);
        second = dev_plug(17, 0, false, V, P), assert(in_use() == second);
        dev_known(second), assert(in_use() == second);
        puts("test_steam_pads one: ok");
        return 0;
    }

    puts("  no Steam: numbered by their path; player 1's goes and player 2 keeps theirs, now the first one");
    SDL_JoystickID plain = dev_plug(3, -1, true, 0x45e, 0xb13), mine = dev_plug(4, -1, true, V, P);
    number(plain, 1), number(mine, 2), assert(in_use() == mine);
    dev_unplug(plain), number(mine, 1), assert(in_use() == mine);
    dev_unplug(mine), assert(!pad);

    puts("  numbered by their place in Steam, not by their path; the controller itself has none");
    SDL_JoystickID one = dev_plug(9, 0, true, 0x28de, 0x12fe), itself = dev_plug(7, -1, true, V, P), two = dev_plug(10, 1, true, V, P);
    number(one, 1), number(two, 2), number(itself, 0);
    assert(in_use() == two);

    puts("  player 2's goes: player 1's isn't taken");
    dev_unplug(itself), dev_unplug(two), assert(!pad), number(one, 1);

    puts("  it comes back by itself, then as Steam's: that one at once, and still once SDL knows whose it is");
    itself = dev_plug(12, -1, true, V, P), number(itself, 2), assert(in_use() == itself);
    two = dev_plug(8, 1, false, V, P), number(one, 1), number(two, 2), assert(in_use() == two);
    dev_known(two), number(two, 2), number(itself, 0), assert(in_use() == two);

    puts("  player 1's goes and comes back: player 2 keeps theirs");
    dev_unplug(one), assert(in_use() == two), number(two, 2);
    SDL_JoystickID other = dev_plug(6, -1, true, 0x45e, 0xb13);
    number(other, 1), assert(in_use() == two);
    one = dev_plug(5, 0, false, 0x45e, 0xb13), number(one, 1), number(two, 2), assert(in_use() == two);
    dev_known(one), number(one, 1), number(other, 0), assert(in_use() == two);

    puts("  two of the same model: each its own");
    SDL_JoystickID third = dev_plug(4, 2, true, V, P), third_itself = dev_plug(3, -1, true, V, P);
    number(third, 3), number(third_itself, 0), number(two, 2), assert(in_use() == two);
    dev_unplug(itself), dev_unplug(two), assert(!pad);

    puts("test_steam_pads: ok");
    return 0;
}
#endif
