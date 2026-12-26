// Split screen joined from a controller (Co-op > Split screen > Join with a controller): who gets which controller, with
// real SDL virtual gamepads, no game files. make test-split-join
#include "fake_steam_pads.h"
static Uint64 test_ticks = 1000000000;
#define SDL_GetTicksNS() test_ticks
#define main focus_main
#include "../tools/test_input_focus.c"
#undef main

// ---- the co-op process manager (runtime/coop_split*.c*), the menu and the settings, as far as the gesture uses them
static struct { int host, layout, pad, n; } joined;
static int guests[4], nguests, notice;
static bool asked_for, fails, handheld_pc, runs;
bool coop_split_available(void) { return true; }
bool coop_split_pending(void) { return asked_for; }
bool coop_split_failed(void) { return fails; }
int coop_split_count(void) { return nguests; }
int coop_split_max(void) { return 3; }
int coop_split_next_player(void) { return nguests + 2; }
int coop_split_players(int *pads, int max, int *layout) {
    (void)layout;
    for (int i = 0; i < nguests && i < max; i++) pads[i] = guests[i];
    return nguests;
}
bool coop_split_join(int host, int layout, int n) {
    joined.host = host, joined.layout = layout, joined.pad = n, joined.n++;
    return asked_for = true;
}
static void request_done(void) {  // (coop_split_poll: the window loop calls it before the controllers, which never see a request pending)
    if (!asked_for) return;
    asked_for = false;
    if (fails) return;
    if (!nguests) test_host_pad = joined.host;
    assert(joined.pad != test_host_pad);  // (start() would take another number than the one held)
    for (int i = 0; i < nguests; i++) assert(joined.pad != guests[i]);
    guests[nguests++] = joined.pad;
}
void coop_split_host_pad_set(int n) { test_host_pad = n; }
bool coop_net_on(void) { return nguests > 0; }
bool coop_net_split_peer(char *peer, size_t peer_n, char *code, size_t code_n) { (void)peer; (void)peer_n; (void)code; (void)code_n; return true; }
bool coop_game_runs(void) { return runs; }
bool settings_handheld(void) { return handheld_pc; }
void menu_split_join_notice(int player) { notice = player; }

// ---- up to four controllers. c[1..4]: the one of each number
static SDL_JoystickID c[5];
static SDL_Joystick *joy[5];
static char model[5][32];  // its name
static int again[5];       // DS4Windows, DSX: the same controller has this number too

static SDL_JoystickID attach(const char *name) {
    SDL_VirtualJoystickDesc d = {0};
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD, d.name = name;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT, d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1, d.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    assert(id);
    return id;
}
static void unplug(int n) {
    if (joy[n]) SDL_CloseJoystick(joy[n]);
    if (c[n]) assert(SDL_DetachVirtualJoystick(c[n]));
    joy[n] = NULL, c[n] = 0;
}
static void plug(int n) {  // (the same one again: a new id, the same number)
    c[n] = attach(model[n]), joy[n] = SDL_OpenJoystick(c[n]);
    assert(joy[n]);
}

static int step = 50;
static void tick(int ms) {  // the window loop
    for (; ms > 0; ms -= step) {
        test_ticks += (Uint64)step * 1000000, test_now_ns += (uint64_t)step * 1000000;
        pump();
        notice = 0;
        request_done();
        input_split_pad_update();
        input_split_join_update();
    }
}
static void hold(int n, SDL_GamepadButton b, bool down) {
    assert(SDL_SetJoystickVirtualButton(joy[n], b, down));
    if (again[n]) assert(SDL_SetJoystickVirtualButton(joy[again[n]], b, down));
}
static void press(int n, SDL_GamepadButton b) { hold(n, b, true), tick(100), hold(n, b, false), tick(100); }
static void key(void) {
    SDL_Event e = {0};
    e.type = SDL_EVENT_KEY_DOWN, e.key.scancode = SDL_SCANCODE_W, e.key.down = true;
    test_now_ns += 1000000, input_handle_event(&e);
    e.type = SDL_EVENT_KEY_UP, e.key.down = false, input_handle_event(&e);
}
static void mouse(void) {  // (held for the camera while the game starts)
    SDL_Event e = {0};
    e.type = SDL_EVENT_MOUSE_MOTION, e.motion.xrel = 12;
    mouse_held = true, test_now_ns += 1000000, input_handle_event(&e), mouse_held = false;
}
static void l_r(int n, int ms) {
    hold(n, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true), hold(n, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true);
    tick(ms);
    hold(n, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, false), hold(n, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, false);
    tick(100);
}
static int in_use(void) {  // the number of the controller the game reads
    for (int i = 1; i < 5; i++)
        if (pad && c[i] == SDL_GetGamepadID(pad)) return i;
    return 0;
}

// A game just started, with n controllers
static void fresh(const char *what, int n, bool title, bool on_handheld) {
    if (what) printf("  %s\n", what);
    for (int i = 1; i < 5; i++) unplug(i), again[i] = 0;
    while (devs) dev_unplug(dev[0].id);
    test_host_pad = -2, nguests = 0, memset(&joined, 0, sizeof joined);
    g_settings.split_join = false, tick(100);  // (the seats closed)
    assert(!npads && !pad);
    g_settings.split_join = true, g_settings.split_pad1 = 0;
    title_ui = title, handheld_pc = on_handheld, runs = true, test_presents = 1000;
    user_touched_kbd = false, keys_used_ns = pad_used_ns = 0, last_device = 0, test_twins[0] = test_twins[1] = 0;
    SDL_JoystickID ids[4], table[PADS_MAX + 1];
    bool virt[PADS_MAX];
    static const char *const names[4] = {"Handheld", "Pad A", "Pad B", "Pad C"};
    for (int i = 0; i < n; i++) ids[i] = attach(names[i]);
    pad_table(ids, n, table, virt);
    for (int i = 1; i <= n; i++) {
        c[i] = table[i], joy[i] = SDL_OpenJoystick(c[i]);
        assert(c[i] && joy[i]);
        snprintf(model[i], sizeof model[i], "%s", SDL_GetGamepadNameForID(c[i]));
    }
    focus(true);
    tick(600);
    assert(npads == n && (pad || !n));  // (the first one SDL shows is in use; nobody has pressed it)
}
static void expect(int host, int player2) {
    if (joined.n != 1 || joined.host != host || joined.pad != player2)
        fprintf(stderr, "    expected player 2 on %d, player 1 on %d; got %d joined, %d and %d\n", player2, host, joined.n, joined.pad, joined.host);
    assert(joined.n == 1 && joined.host == host && joined.pad == player2);
}
static void expect_none(void) { assert(!joined.n && test_host_pad == -2); }
static void expect_more(int n, int last, int host) {  // more players: n joined in all
    tick(100);
    if (joined.n != n || joined.pad != last || test_host_pad != host)
        fprintf(stderr, "    expected %d joined, last on %d, player 1 on %d; got %d, %d and %d\n", n, last, host, joined.n, joined.pad, test_host_pad);
    assert(joined.n == n && joined.pad == last && test_host_pad == host);
}

#ifdef __linux__
// ---- Gaming Mode: a controller switched on while the game runs comes by itself, then as Steam's virtual pad, which has its
// buttons a moment later; SDL knows whose that is later still
static struct { SDL_JoystickID own, steam; int comes, known; bool down[SDL_GAMEPAD_BUTTON_COUNT]; Uint64 at[SDL_GAMEPAD_BUTTON_COUNT]; } late;
static void late_tick(int ms) {
    for (; ms > 0; ms -= step) {
        if (!late.steam && (late.comes -= step) <= 0) late.steam = dev_plug(14, 1, false, 0x18d1, 0x9400);
        else if (late.steam && !dev_of(late.steam)->known && (late.known -= step) <= 0) dev_known(late.steam);
        for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT && late.steam; b++)
            if (late.at[b] && test_ticks >= late.at[b]) dev_button(late.steam, b, late.down[b]), late.at[b] = 0;
        tick(step);
    }
}
static void late_button(int b, bool down) { dev_button(late.own, b, down), late.down[b] = down, late.at[b] = test_ticks + 8000000; }
static void late_press(int b) { late_button(b, true), late_tick(80), late_button(b, false), late_tick(80); }
static void late_l_r(bool down) { late_button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, down), late_button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, down); }
static SDL_JoystickID handheld(const char *what, bool title, bool pressed) {  // with its own controls only, Steam's virtual pad 0
    fresh(what, 0, title, true);
    SDL_JoystickID own = dev_plug(9, 0, true, 0x28de, 0x12fe);
    tick(600);
    if (pressed) dev_button(own, SDL_GAMEPAD_BUTTON_SOUTH, true), tick(80), dev_button(own, SDL_GAMEPAD_BUTTON_SOUTH, false), tick(80);
    return own;
}
static void switched_on(int comes, int known) {
    memset(&late, 0, sizeof late);
    late.comes = comes, late.known = known, late.own = dev_plug(12, -1, true, 0x18d1, 0x9400);
}
static void switched_on_and_joins(bool title, bool pressed, int hold_at, int comes, int known) {
    SDL_JoystickID own = handheld(NULL, title, pressed);
    switched_on(comes, known), late_tick(hold_at);
    late_l_r(true);
    for (int ms = 0; !joined.n && ms < 6000; ms += step) late_tick(step);
    expect(1, 2);
    late_tick(200), late_l_r(false), late_tick(200);
    late_press(SDL_GAMEPAD_BUTTON_SOUTH), assert(test_host_pad == 1);
    late_tick(4000), assert(dev_of(late.steam)->known && joined.n == 1 && test_host_pad == 1);
    dev_button(own, SDL_GAMEPAD_BUTTON_SOUTH, true), tick(80), assert(test_host_pad == 1 && SDL_GetGamepadID(pad) == own);
    late_press(SDL_GAMEPAD_BUTTON_SOUTH), assert(test_host_pad == 1 && SDL_GetGamepadID(pad) == own);
}
static void gaming_mode(void) {
    step = 4;
    puts("  Gaming Mode: a controller switched on joins at once, whenever Steam's virtual pad for it comes");
    static const int holds[] = {100, 700, 1500, 2500}, comes[] = {150, 450, 1200, 2000}, known[] = {300, 1500, 3000};
    for (int i = 0; i < 4 * 4 * 3 * 3; i++)  // (at the start screen; there and in the game, player 1 having pressed a button)
        switched_on_and_joins(i % 3 != 2, i % 3 != 0, holds[i / 3 % 4], comes[i / 12 % 4], known[i / 48]);

    for (int first = 0; first < 2; first++) {  // (pressed once Steam's is there, or before)
        SDL_JoystickID own = handheld("... in the game, after a button on it: player 1's until they press one on theirs", false, true);
        switched_on(first ? 1500 : 450, 3000), late_tick(first ? 200 : 1000), late_press(SDL_GAMEPAD_BUTTON_SOUTH);
        late_l_r(true), late_tick(3500), expect_none(), late_l_r(false), late_tick(100);
        dev_button(own, SDL_GAMEPAD_BUTTON_SOUTH, true), late_tick(80), dev_button(own, SDL_GAMEPAD_BUTTON_SOUTH, false), late_tick(80);
        late_l_r(true), late_tick(1200), late_l_r(false), expect(1, 2);
    }
    step = 50;
}
#endif

int main(void) {
    setbuf(stdout, NULL);  // (which one failed)
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "0"), SDL_SetHint(SDL_HINT_JOYSTICK_LINUX_CLASSIC, "0");
    assert(SDL_Init(SDL_INIT_GAMEPAD));
    { int n = 0; SDL_JoystickID *ids = SDL_GetGamepads(&n); SDL_free(ids); if (n) { puts("test_split_join: skipped, a controller is connected"); return 0; } }
    for (int i = 0; i < BIND_PAD_COUNT; i++) g_bind_pad[i] = -1;
    const SDL_GamepadButton A = SDL_GAMEPAD_BUTTON_SOUTH;

    fresh("start screen, nobody pressed anything: player 1's is the first one pressed", 3, true, true);
    int first = in_use(), other = first == 1 ? 2 : 1, third = 6 - first - other;
    assert(notice == 2);  // ("Player 2: hold L + R")
    l_r(other, 1200), expect(first, other);
    press(other, A), assert(test_host_pad == first);  // (player 2's own buttons say nothing of player 1's)
    press(third, A), assert(test_host_pad == third && in_use() == third);
    press(first, A), assert(test_host_pad == third);  // (known from there on)

    fresh("start screen: whoever comes may press a button first", 2, true, true);
    press(2, A), assert(in_use() == 2);
    l_r(2, 1200), expect(1, 2);

    fresh("start screen: too short, or one button only", 2, true, true);
    l_r(2, 800), expect_none();
    hold(2, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true), tick(2000), hold(2, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, false), expect_none();
    tick(100), l_r(2, 1200), expect(1, 2);

    for (int mine = 1; mine < 4; mine++) {
        fresh("in the game: player 1 keeps the one pressed", 3, false, true);
        press(mine, A);
        l_r(mine, 3000), expect_none();
        int guest = mine % 3 + 1, idle = guest % 3 + 1;
        l_r(guest, 1200), expect(mine, guest);
        press(idle, A), assert(test_host_pad == mine && in_use() == mine);
        l_r(idle, 1200), expect(mine, guest);  // (a handheld: player 2 only)
    }

    fresh("a PC: up to four players", 3, false, false);
    press(1, A), l_r(2, 1200), expect(1, 2);
    l_r(3, 1200), assert(joined.n == 2 && joined.pad == 3 && test_host_pad == 1);

    fresh("one controller: player 1's, until the keyboard is used", 1, true, false);
    assert(!notice);
    l_r(1, 3000), expect_none();
    key(), tick(100), assert(notice == 2);
    l_r(1, 1200), expect(-1, 1);

    fresh("the keyboard and one controller pressed before", 1, false, false);
    press(1, A), key(), l_r(1, 1200), expect(-1, 1);
    fresh("... pressed after it", 1, false, false);
    key(), press(1, A), l_r(1, 3000), expect_none();
    fresh("a handheld: a touch is a click, no keyboard", 1, true, true);
    key(), l_r(1, 3000), expect_none();

    fresh("Player 1 controller: 3, set in the menu", 3, true, true);
    g_settings.split_pad1 = 3;
    l_r(3, 3000), expect_none();
    l_r(2, 1200), expect(3, 2);
    press(1, A), assert(test_host_pad == 3);

    fresh("one controller seen twice", 2, true, true);
    test_twins[0] = c[1], test_twins[1] = c[2];
    hold(1, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true), hold(1, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true);
    l_r(2, 3000), expect_none();
    fresh("two players who pressed at the same time", 2, false, true);
    press(1, A), test_twins[0] = c[1], test_twins[1] = c[2];
    l_r(2, 1200), expect(1, 2);

    fresh("not before the game runs, nor in the background, nor with the option off", 2, true, true);
    runs = false, l_r(2, 3000), expect_none(), runs = true;
    focus(false), l_r(2, 3000), expect_none(), focus(true);
    g_settings.split_join = false, l_r(2, 3000), expect_none();

    fresh("player 2 leaves and comes back", 2, false, true);
    press(1, A), l_r(2, 1200), expect(1, 2);
    test_host_pad = -2, nguests = 0, joined.n = 0, tick(1000);
    assert(in_use() == 1 && npads == 2);
    l_r(2, 1200), expect(1, 2);

    fresh("player 2's game doesn't start: they can try again", 2, false, true);
    press(1, A), fails = true, l_r(2, 1200), assert(joined.n == 1 && !nguests);
    fails = false, joined.n = 0, tick(6000), l_r(2, 1200), expect(1, 2);

    fresh("unplugged while L + R are held: nobody joins, until held again", 2, false, true);
    press(1, A);
    hold(2, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true), hold(2, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true);
    tick(600), unplug(2), tick(2000), expect_none();
    plug(2), tick(2000), expect_none();
    l_r(2, 1200), expect(1, 2);

    fresh("player 2's unplugged while playing: player 1's game leaves it alone when it comes back", 2, false, true);
    press(1, A), l_r(2, 1200), expect(1, 2);
    unplug(2), tick(1000), assert(in_use() == 1 && npads == 1 && test_host_pad == 1);
    plug(2), tick(1000), press(2, A), assert(in_use() == 1 && npads == 1 && test_host_pad == 1);

    fresh("player 1's unplugged while playing: theirs again when it comes back", 2, false, true);
    press(1, A), l_r(2, 1200), expect(1, 2);
    unplug(1), tick(1000), assert(!pad && !npads);
    plug(1), tick(1000), assert(in_use() == 1 && npads == 1);

    fresh("player 1's unplugged before anybody joined: the one left is theirs", 2, false, true);
    press(1, A), unplug(1), tick(1000), assert(in_use() == 2);
    l_r(2, 3000), expect_none();
    plug(1), tick(1000), l_r(2, 1200), expect(1, 2);

    fresh("the mouse moved while the game started: player 1's is still the first controller pressed", 2, true, false);
    mouse(), l_r(2, 1200), expect(-1, 2);
    press(1, A), assert(test_host_pad == 1 && in_use() == 1);
    fresh("... but the keyboard, once a key was pressed", 2, true, false);
    key(), mouse(), l_r(2, 1200), expect(-1, 2);
    press(1, A), assert(test_host_pad == -1);

    fresh("a key after player 1's last button (Alt+Tab): the next button gives them their controller back", 2, false, false);
    press(1, A), key(), l_r(2, 1200), expect(-1, 2);
    press(1, A), assert(test_host_pad == 1 && in_use() == 1);
    fresh("... the key after a button on the friend's own: player 1 is on the keyboard", 3, false, false);
    press(2, A), key(), l_r(2, 1200), expect(-1, 2);
    press(1, A), assert(test_host_pad == -1);
    for (int one = 1; one < 3; one++) {
        fresh("player 1 on the keyboard, a friend tried controller 1 before: both friends join, whoever is first", 2, false, false);
        press(1, A), key(), l_r(one, 1200), expect(-1, one);
        l_r(3 - one, 1200), expect_more(2, 3 - one, -1);
    }

    fresh("two players join before player 1 pressed anything: still the first other one pressed", 4, true, false);
    int mine = in_use(), a = mine % 4 + 1, b = a % 4 + 1, left = b % 4 + 1;
    l_r(a, 1200), expect(mine, a), l_r(b, 1200), expect_more(2, b, mine);
    press(left, A), assert(test_host_pad == left && in_use() == left);
    fresh("... the second one with the controller taken for player 1's: another one is", 3, true, false);
    mine = in_use(), a = mine % 3 + 1, left = a % 3 + 1;
    l_r(a, 1200), expect(mine, a), l_r(mine, 1200), expect_more(2, mine, left);
    fresh("... with no other one left: it is player 1's", 2, true, false);
    mine = in_use(), a = 3 - mine;
    l_r(a, 1200), expect(mine, a), l_r(mine, 3000), expect_more(1, a, mine);

    fresh("player 2's controller has two numbers (DS4Windows): one player for one hold, and nothing of it is player 1's", 3, true, false);
    again[2] = 3, test_twins[0] = c[2], test_twins[1] = c[3];
    l_r(2, 3000), expect(1, 2);
    press(2, A), assert(test_host_pad == 1);
    press(1, A), assert(test_host_pad == 1 && in_use() == 1);
    press(2, A), l_r(2, 3000), expect_more(1, 2, 1), assert(in_use() == 1);
    fresh("player 1's controller has two numbers: holding L + R on it adds nobody", 3, false, false);
    again[1] = 3, test_twins[0] = c[1], test_twins[1] = c[3];
    press(1, A), mine = in_use(), l_r(2, 1200), expect(mine, 2);
    l_r(1, 3000), expect_more(1, 2, mine);

    for (mine = 1; mine < 3; mine++) {
        fresh("a third controller sorts before the two in use: L + R on those adds nobody", 0, false, false);
        SDL_JoystickID one = dev_plug(8, -1, true, 1, 1), two = dev_plug(9, -1, true, 2, 2);
        tick(600), c[1] = one, joy[1] = dev_of(one)->joy, c[2] = two, joy[2] = dev_of(two)->joy;
        press(mine, A), l_r(3 - mine, 1200), expect(mine, 3 - mine);
        dev_plug(10, -1, true, 3, 3), tick(600), assert(join_seat[1].id == one && join_seat[2].id == two);
        l_r(2, 3000), l_r(1, 3000), expect_more(1, 3 - mine, mine);
        c[1] = c[2] = 0, joy[1] = joy[2] = NULL;
    }

#ifdef __linux__
    gaming_mode();
#endif
    SDL_Quit();
    puts("test_split_join: ok");
    return 0;
}
