// Part of runtime/coop.c (included there, same translation unit).
// LIVEWORLD (2026-12-05, GitHub #70 / #63 / #41; idea and first code: PR #64 by ryanharbaoui24-svg): in co-op a
// menu froze that player's whole world, so enemies their game runs stood still for the partner too and pausing
// was an escape from any fight. With "Live world in menus" on (Options > Co-op > Rules, g_settings.coop_liveworld,
// the HOST's choice for every player since protocol 117 (user's split test: one player's frozen world still froze
// the enemies their game runs for the other), off by default) the world keeps running while ONLY the pause menu / map (pause bit
// 0x02) or the weapon wheel (0x04) is open; the game still locks Link's and the camera's controls.
//
// RE (2026-12-05, Ghidra + live probes local/probe_lwtest.sh):
//   - PauseMgr's per-frame calc (0x7000d459d4) calls enterWorldPause (0x7000d461c0) once when the pause mask
//     0x7001e1611c goes from 0 to set, and exitWorldPause (0x7000d462d0) when it goes back to 0. While it is set it
//     RE-APPLIES part of the freeze every frame (0x7001597ff0(mode), 0x70015089b0(1)), which is why calling
//     exitWorldPause once (PR #64) left the world frozen.
//   - Calling exitWorldPause EVERY frame from our game-frame hook works: Link dropped from 60 m with the weapon
//     wheel or the pause menu open fell to the ground in under 0.5 s, as with no menu (without it he hung in the
//     air for the whole time the menu was open).
//   - Any other pause bit (save / load / system / applet / area load) while we keep the world live: we call
//     enterWorldPause ourselves (the game only does it on 0 -> set) and stop.
//   - Link losing hearts while a menu is open: the menu is closed for him (B held for the pause menu / map, the
//     D-pad let go for the weapon wheel; input.c coop_liveworld_buttons), so a fight never goes on unseen.
// Off switches: the setting; SAVAGEWIND_COOP_LIVEWORLD=0/1 overrides it; SAVAGEWIND_COOP_LWHITCLOSE=0 keeps the
// menu open when hit.
#define A_LW_PAUSE_REQ 0x7001e16114ull
#define A_LW_ENTER_PAUSE 0x7000d461c0ull
#define A_LW_EXIT_PAUSE 0x7000d462d0ull
#define A_LW_SHADER_ROOT 0x7001e43df0ull
#define LW_UI_BITS 0x06u  // (0x02 pause menu / map, 0x04 weapon wheel)
// (#84, FairoxSama: "let the world keep moving when picking up a new item") ITEMGET. The new-item panel (picture and
// text after picking up an item for the first time) is NOT a pause: it is the event Demo002_0 (entries Demo002_0,
// Demo002_1, GetAnotherInnerItem, GetAnotherInnerItemPouchFull) showing the screen MessageGet_00 (vtable 0x7001cf5e78);
// the pause bits stay 0 (pause bit 0x200 is the game's wait for the map around Link to load after a teleport, see
// tools/patches.py _tp_gate). RE 2026-12-07 (Ghidra + live probes):
//   - The world stands still because Demo002_0's EventInfo entries do not say is_pause_non_demo_member (default
//     true; read in 0x7001117efc), kept as bit 24 of the event's flags (event +0x340, 0x7001113bd0); only the event's
//     members (Link) run. Clearing the bit on the running event each frame let the rest of the world run (a Chuchu
//     next to Link moved, the clouds moved; without it both stood still); Link stays in the event's pose and the
//     panel waits for its button as before (with hits off: up 17 s until A while a Chuchu walked
//     around Link). The game clock (hour) still stops during the event.
//   - The panel closes on A or B (B tested); a hit closes it with B like a menu (lw_close_arm(0)).
// SAVAGEWIND_COOP_LWITEM=0: the panel freezes the world, as before.
// (LWCHEST, 2026-12-11, GitHub #113 FairoxSama: "enemies freeze when you open a chest") Opening a chest is the
// event Demo000_0 (entries Demo000_0, Open), whose EventInfo also lacks is_pause_non_demo_member: the same bit is
// cleared so the world keeps running. A hit follows the host's "Hits in menus" as for the panel: kept and given
// once the scene is over (off: the game drops hits while Link is in the scene). SAVAGEWIND_COOP_LWCHEST=0: off.
// NOT tested in a game yet (written 2026-12-11 while games could not run).
#define LW_ITEM_FLOW "Demo002_0"
#define LW_CHEST_FLOW "Demo000_0"
#define LW_EV_PAUSE_OTHERS (1ull << 24)  // (event +0x340: is_pause_non_demo_member)
// The running event object of the flow `flow` (0: none): the event manager's context +0x1d2b8 (+0x68 flow name, +0x1e8
// stack of indices, depth +0x1f0, +0x10 / +8 event array / count; as in evt member add 0x70011169dc), name at +0x18.
static uint64_t lw_event_obj(const char *flow) {
    uint64_t mgr = g_site.event_mgr ? LD64(g_site.event_mgr) : 0, ctx = in_guest(mgr) ? LD64(mgr + 0x1d2b8) : 0;
    char f[48], ef[48];
    if (!in_guest(ctx) || !text_at(LD64(ctx + 0x68), f, sizeof f) || strcmp(f, flow)) return 0;
    uint32_t depth = LD32(ctx + 0x1f0);
    uint8_t idx = LD8(ctx + 0x1e8 + (depth > 7 ? 0 : depth));
    uint64_t arr = LD64(ctx + 0x10);
    uint64_t ev = idx < LD32(ctx + 8) && in_guest(arr) ? LD64(arr + idx * 8ull) : 0;
    if (!in_guest(ev) || !text_at(LD64(ev + 0x18), ef, sizeof ef) || strcmp(ef, flow)) return 0;
    return ev;
}
static bool liveworld_on(void);
static struct { uint64_t ev; uint64_t opened_ns; int32_t life; bool chest; } lw_ig;
// (dev, SAVAGEWIND_COOP_LWPAUSELOG=1: the nearest enemy's place every second, in or out of a chest opening / item panel,
// with LWCHEST on or off, to see whether it moves)
static void lw_enemy_dbg(Cpu *c) {
    static int pl_c = -1;
    static unsigned n;
    if (pl_c < 0) pl_c = getenv("SAVAGEWIND_COOP_LWPAUSELOG") && atoi(getenv("SAVAGEWIND_COOP_LWPAUSELOG")) != 0;
    if (!pl_c || !local_in_world() || (n++ % 60) != 0) return;
    const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
    float best = 1e9f, bp[3] = {0, 0, 0}, p[3];
    uint64_t ba = 0;
    for (int i = 0; i < enemy_count; i++) {
        uint64_t a = enemies[i].actor;
        if (!a || !in_guest(a)) continue;
        float d = actor_dist(a, me, p);
        if (d < best) best = d, memcpy(bp, p, sizeof bp), ba = a;
    }
    // (its animation clock too: it runs while the enemy just stands, and stops when the world is paused)
    uint64_t rec = ba ? as_layer_rec(ba, 0, 0) : 0, tm = rec ? as_layer_time(c, rec) : 0;
    const char *ev = lw_event_obj(LW_CHEST_FLOW) ? "chest" : lw_event_obj(LW_ITEM_FLOW) ? "panel" : "none";
    LOG("[coop] liveworld: enemy dbg (%s): nearest enemy %.1f m at %.2f %.2f %.2f AS %s f %.1f\n", ev, best, bp[0], bp[1], bp[2],
        rec ? as_layer_name(rec) : "-", tm ? LDF32(tm + 4) : -1.0f);
}
// Once a frame: true while the item panel's event runs with the world kept running.
static bool lw_itemget_frame(uint32_t act) {
    static int item_c = -1, chest_c = -1;
    uint64_t ev = 0;
    bool chest = false, base = !act && liveworld_on() && coop_net_on() && local_in_world();
    if (base && env_on("SAVAGEWIND_COOP_LWITEM", &item_c)) ev = lw_event_obj(LW_ITEM_FLOW);
    if (!ev && base && env_on("SAVAGEWIND_COOP_LWCHEST", &chest_c)) chest = (ev = lw_event_obj(LW_CHEST_FLOW)) != 0;
    if (!ev) {
        if (lw_ig.ev) LOG("[coop] liveworld: %s closed after %.1f s\n", lw_ig.chest ? "chest opening" : "new-item panel",
                          (plat_now_ns() - lw_ig.opened_ns) / 1e9);
        lw_ig.ev = 0;
        return false;
    }
    uint64_t fl = LD64(ev + 0x340);
    if (fl & LW_EV_PAUSE_OTHERS) ST64(ev + 0x340, fl & ~LW_EV_PAUSE_OTHERS);
    if (lw_ig.ev != ev) {
        lw_ig.ev = ev, lw_ig.opened_ns = plat_now_ns(), lw_ig.life = -1, lw_ig.chest = chest;
        LOG("[coop] liveworld: %s (event %s, flags %llx): the world keeps running\n", chest ? "chest opening" : "new-item panel",
            chest ? LW_CHEST_FLOW : LW_ITEM_FLOW, (unsigned long long)fl);
    }
    return true;
}
static const char *lw_what(uint32_t act) {
    return act & 0x02u ? "menu" : act & 0x04u ? "weapon wheel" : !act && lw_ig.ev ? lw_ig.chest ? "chest opening" : "new-item panel" : "menu";
}
#define LW_LINK_LIFE 0x848  // (Link's hearts in quarters, on the player actor)

static bool liveworld_on(void) {
    const char *e = getenv("SAVAGEWIND_COOP_LIVEWORLD");
    if (e && *e) return atoi(e) != 0;
    return coop_net_liveworld() == 1;  // (117) the host's choice, for every player (guests: off until heard)
}

static struct {
    bool live;               // we keep the world running for an open menu
    bool hold_pause;         // menu Link is holding items ("Lift"): keep normal pause until menu closes
    int32_t life;            // Link's hearts last frame while live
    uint64_t opened_ns;
    unsigned frames;
} lw;

// While the pause menu is open (act & 0x02), check whether the player is holding items in the menu:
// 1. Direct 0-frame UI flag on PauseMenuScreen (slot 0x2e, vtable 0x7001cf9ad8, byte +0x3679 != 0).
// 2. Fallback: menu preview Link ("PauseMenuPlayer") playing "Lift" / "FaceLift" / "FaceLiftMenu".
// Calling exitWorldPause during Hold breaks the CarryBox attachment sequence on menu close, leaving
// held items frozen at the close location while Link's hands appear empty. Temporarily restoring the
// normal world pause while holding avoids that without disabling live world for normal menu browsing.
static int lw_hold_src;  // (log: 1 the screen's flag, 2 the animation)
static bool lw_menu_holding(Cpu *c, uint32_t act) {
    if (!(act & 0x02u)) return false;
    uint64_t g = LD64(A_UI_SCREENS);
    if (in_guest(g)) {
        uint64_t mgr = LD64(g);
        if (in_guest(mgr) && LD32(mgr + 0x28) > 0x2eu && in_guest(mgr + 0x30)) {
            uint64_t arr = LD64(mgr + 0x30);
            uint64_t scr = in_guest(arr) ? LD64(arr + 8ull * 0x2eu) : 0;
            if (in_guest(scr) && LD64(scr) == 0x7001cf9ad8ull && LD8(scr + 0xfe) == 2 && LD8(scr + 0x3679) != 0)
                return lw_hold_src = 1, true;
        }
    }
    if (!eat_menu_alive()) {
        uint64_t now = plat_now_ns();
        if (now >= eat_tx.scan_ns) {
            eat_tx.scan_ns = now + 200000000ull;
            walk_actors(c, eat_menu_name, eat_menu_seen, NULL);
        }
        if (!eat_menu_alive()) return false;
    }
    uint64_t a = eat_tx.actor;
    for (int s = 0; s < COOP_AS_SLOTS; s++)
        for (int l = 0; l < COOP_AS_LAYERS; l++) {
            const char *nm = as_layer_name(as_layer_rec(a, s, l));
            if (!strcmp(nm, "Lift")) return lw_hold_src = 2, true;  // (not "FaceLiftMenu": the menu's Link keeps that face
                                                                    // after a Hold, and every later menu was paused)
        }
    return false;
}
static volatile uint64_t lw_close_until;  // (input.c) close the menu until then
static volatile uint32_t lw_close_kind;   // 2: pause menu / map (B), 4: weapon wheel (D-pad let go)

// (#80) One Cancel press only backs out one level: with a page of the pause menu open (Load game, Options) a hit
// left the pause menu itself open, and the held-back hit came only after the player closed it. So the close is
// pressed again, a few times, while a menu is still open. SAVAGEWIND_COOP_LWRECLOSE=0: one press, as before.
static struct { int left; uint64_t next_ns; } lw_reclose;
// (#86, FairoxSama: holding the wheel's D-pad when a hit closed the wheel opened it again at once, so the player could
// not run) After a close for a hit, the buttons that open the weapon wheels (D-pad), the pause menu (+) and the map
// (-) do nothing until they are let go AND LW_REOPEN_NS after the hit. SAVAGEWIND_COOP_LWREOPEN=0: off.
#define LW_REOPEN_NS 1500000000ull  // (1.5 s: GitHub #91 asked for a little longer than 1 s)
#define LW_REOPEN_BITS ((0xFull << 12) | (3ull << 10))  // (D-pad, plus, minus)
static volatile uint64_t lw_reopen_until;  // (0: no lockout)
static volatile int lw_reopen_released;    // the open buttons were let go since the hit
static void lw_close_arm(uint32_t kind) {
    uint64_t now = plat_now_ns();
    static int reopen_c = -1;
    if (env_on("SAVAGEWIND_COOP_LWREOPEN", &reopen_c)) {
        __atomic_store_n(&lw_reopen_released, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&lw_reopen_until, now + LW_REOPEN_NS, __ATOMIC_RELEASE);
    }
    if (!__atomic_load_n(&lw_close_until, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&lw_close_kind, kind, __ATOMIC_RELAXED);
        __atomic_store_n(&lw_close_until, now + 250000000ull, __ATOMIC_RELEASE);
    }
    static int reclose_c = -1;
    if (env_on("SAVAGEWIND_COOP_LWRECLOSE", &reclose_c)) lw_reclose.left = 5, lw_reclose.next_ns = now + 450000000ull;
}
static void lw_reclose_frame(uint32_t act) {
    if (lw_reclose.left <= 0) return;
    uint64_t now = plat_now_ns();
    if (now < lw_reclose.next_ns || __atomic_load_n(&lw_close_until, __ATOMIC_ACQUIRE)) return;
    lw_reclose.left--, lw_reclose.next_ns = now + 450000000ull;
    __atomic_store_n(&lw_close_kind, act & 0x04u, __ATOMIC_RELAXED);
    __atomic_store_n(&lw_close_until, now + 250000000ull, __ATOMIC_RELEASE);
    LOG("[coop] liveworld: the menu is still open after the hit: pressing close again (%d left)\n", lw_reclose.left);
}

// (HSLOADBLOCK, hostsave.inc: a guest's Load screen is open while only the host loads) A / a mouse click confirm
// nothing there until the Cancel presses have closed it (GitHub #85: a click on that screen loaded the guest's own
// save while the Cancel presses ran).
static volatile int hs_block_confirm;
// (input.c, the pad poll, after every other button source)
uint64_t coop_liveworld_buttons(uint64_t b) {
    if (__atomic_load_n(&hs_block_confirm, __ATOMIC_ACQUIRE)) b &= ~1ull;  // (A)
    uint64_t until = __atomic_load_n(&lw_close_until, __ATOMIC_ACQUIRE);
    if (until && plat_now_ns() >= until) {  // (the close is over: first, so the lockout below covers this frame too)
        __atomic_store_n(&lw_close_until, 0, __ATOMIC_RELEASE);
        until = 0;
    }
    uint64_t reopen = __atomic_load_n(&lw_reopen_until, __ATOMIC_ACQUIRE);
    if (reopen && !until) {  // (#86: the close is done; the open buttons stay dead for a moment)
        if (!(b & LW_REOPEN_BITS)) __atomic_store_n(&lw_reopen_released, 1, __ATOMIC_RELAXED);
        if (plat_now_ns() >= reopen && __atomic_load_n(&lw_reopen_released, __ATOMIC_RELAXED)) {
            __atomic_store_n(&lw_reopen_until, 0, __ATOMIC_RELEASE);
            LOG("[coop] liveworld: the wheel / menu buttons work again\n");
        } else {
            static uint64_t said;
            if (said != reopen && (b & LW_REOPEN_BITS))
                said = reopen, LOG("[coop] liveworld: a wheel / menu button is still held after the hit: ignored\n");
            b &= ~LW_REOPEN_BITS;
        }
    }
    if (!until) return b;
    if (__atomic_load_n(&lw_close_kind, __ATOMIC_RELAXED) & 0x04u) return b & ~(0xFull << 12);  // (D-pad bits)
    return b | (game_opt_get(GOPT_JUMP_SWAP) ? 4ull : 2ull);  // (Cancel: B, or X with the game's jump swap)
}

static void lw_shader_time_one(void) {
    uint64_t r = LD64(A_LW_SHADER_ROOT);
    if (!in_guest(r) || !LD32(r + 0x150)) return;
    uint64_t arr = LD64(r + 0x158);
    if (!in_guest(arr)) return;
    uint64_t obj = LD64(arr);
    if (!in_guest(obj)) return;
    *(float *)(uintptr_t)(obj + 0x5cb8) = 1.0f;  // (PauseMgr writes 0 here every frame while paused: shader time)
}
static void lw_call(Cpu *c, uint64_t addr) {
    Cpu saved = *c;
    guest_call(c, addr);
    *c = saved;
}
// (2026-12-05, GitHub #74 FairoxSama: Link was missing from the inventory screen with the world live) exitWorldPause
// also clears the byte +0x163 (0x7001519720) and the flags 0x7f at +0x168 (0x70015195e0) of the object at
// *0x7001d66dd0; enterWorldPause sets them. Probes (local/probe_lwkeep.sh, local/probe_lwml.sh, plateau): putting
// back the byte +0x163 alone each live frame shows the menu's Link again and Link still falls with the menu open
// (the world stays live); +0x168 bit 0x02 froze Link in the air, the other bits did nothing visible. The game's own
// exitWorldPause clears the byte again when the menu closes. Only with the pause menu (bit 0x02; the weapon wheel
// shows no Link). SAVAGEWIND_COOP_LWMENULINK=0: off; dev `coop lwml <mask>` (bits 0-6: +0x168, 0x100: +0x163).
#define A_LW_MENULINK_OBJ 0x7001d66dd0ull
static volatile uint32_t lw_ml_mask = 0x100u;  // (bits 0-6: +0x168 flags; 0x100: the byte +0x163; dev `coop lwml`)
static void lw_menu_link(uint32_t act) {
    static int on_c = -1;
    if (!(act & 0x02u) || !env_on("SAVAGEWIND_COOP_LWMENULINK", &on_c)) return;
    uint64_t o = LD64(LD64(A_LW_MENULINK_OBJ));
    if (!in_guest(o)) return;
    uint32_t m = lw_ml_mask;
    *(uint16_t *)(uintptr_t)(o + 0x168) |= (uint16_t)(m & 0x7fu);
    if (m & 0x100u) ST8(o + 0x163, 1);
}
// (2026-12-06, #74 idea, LWBG; default mode 1, SAVAGEWIND_COOP_LWBG=0 off, =2 sharp, =3 layer only) the world live
// BEHIND the pause menu. Research (read in the code): the pause-menu UI calc 0x7000e68168 turns
// the main 3D layer off once per open with 0x7000e89490(layer 1, 0) (bit 0 of layer+0x90; the close path calls it
// with 1), so the world is not drawn at all (draws/s 285k -> 67k, local/probe_menudraws.sh); and the background is a
// one-time copy: PauseMenuBG_00's CapturePane N_Capture_00 (+0xdb = capture once more) shown by P_Capture_00.
// Each live frame with the pause menu: 0x7000e89490(1, 1) (nothing if already on), then mode 1: +0xdb = 1 (the
// blurred copy re-taken every frame), mode 2: P_Capture_00 hidden (the sharp world), mode 3: the layer only.
// Earlier tries without the layer (2026-12-06 night): black. On leaving live with a pause still on: layer off again.
// Probe (local/probe_lwbg.sh, LWBGMODE=1 and 2): draws/s stay ~250k with the menu open; the background went from noon
// to night with the clock and showed Link's fall (local/lwbg1, lwbg2); menu Link looked right; 0 FATAL. Not checked:
// the map screen, the album, a real fight behind the menu.
#define A_LW_LAYER_SET 0x7000e89490ull
#define A_LW_BG_CAPTURE_PANE 0x7000e313f4ull
#define A_LW_FIND_PANE 0x7000f6f800ull
static bool lw_layer_forced;
static int lw_bg_mode(void) {
    static int m = -1;
    if (m < 0) m = getenv("SAVAGEWIND_COOP_LWBG") && *getenv("SAVAGEWIND_COOP_LWBG") ? atoi(getenv("SAVAGEWIND_COOP_LWBG")) : 1;
    return m;
}
#define A_LW_LAYER_LIST 0x7001d6b0b8ull  // (-> object: +0x40 layer count, +0x48 layer array; layer +0x90 bit 0: drawn)
static volatile uint32_t lw_wheel_layers;  // (dev `coop lwwl <mask>`: layers turned on behind the wheel)
static volatile int lw_wheel_scan, lw_wheel_cap = -1;
static char lw_wheel_hide_name[40];
static volatile uint32_t lw_wheel_hide_slot;  // (dev `coop lwcap scan|<slot>|-1`: find / re-arm a capture pane)
static void lw_layer_n(Cpu *c, int n, int on) {
    Cpu saved = *c;
    c->x[0] = (uint64_t)n, c->x[1] = (uint64_t)on;
    guest_call(c, A_LW_LAYER_SET);
    *c = saved;
}
static void lw_layer(Cpu *c, int on) { lw_layer_n(c, 1, on); }
// (LWBGWHEEL, 2026-12-06, an online play test: the world ran (log) but the screen stood still behind the weapon
// wheel, unlike the pause menu.)
// SOLVED (2026-12-06 evening, live probes): the wheel turns render layer 1 off (as the pause
// menu) and its own screen (screen manager slot 45, LW_WHEEL_SCREEN: the one with N_CaptureBG_00/01) shows a one-time
// copy of the world in its picture P_Capture_00 (+0x58 0x81). Hiding that picture with the layer on shows the live world,
// still softened by the game's own wheel blur: the clock stepped 12 -> 15 -> 18 -> 21 with the wheel held open turned the
// picture from noon to sunset to night (changes 18 / 31 / 63; with the picture shown: 0.0-0.1). Wrong leads on the way:
// the PauseMenuBG screen (slot 0x1d) capture and P_Capture_01, other screens' capture panes, the per-frame pause calls
// 0x7001597ff0 / 0x70015089b0 (sound / effect parameters). The picture is shown again when the menu closes.
// SAVAGEWIND_COOP_LWBGWHEEL=0: off.
#define LW_WHEEL_SCREEN 45u
static bool lw_bg_wheel(void) {
    const char *e = getenv("SAVAGEWIND_COOP_LWBGWHEEL");
    return !(e && *e && atoi(e) == 0);
}
static uint64_t lw_hidden_pane, lw_hidden_pane2, lw_grad_pane;  // (the P_Capture_00 / _01 we hid: shown again on close)
static bool env_on(const char *name, int *cache);
static volatile unsigned lw_wheel_settle = 6;  // (WHEELFLICK frames; dev `coop lwsettle <n>`)
static volatile unsigned lw_wheel_layer_wait = 3;  // (WHEELFLICK frames before the world layer is turned on; `coop lwlayer <n>`)
static volatile int lw_restore_delay = 45;     // (WHEELFADE frames; dev `coop lwrestore <n>`)
static int lw_restore_left;
static unsigned lw_wheel_run;  // (frames in a row with the wheel open)
static void lw_bg_frame(Cpu *c, uint32_t act) {
    int mode = lw_bg_mode();
    bool wheel = (act & 0x04u) && !(act & 0x02u);
    lw_wheel_run = !wheel ? 0 : lw.frames ? lw_wheel_run + 1 : 1;  // (lw.frames 0: the first frame of this open)
    if (wheel && lw_wheel_layers)
        for (int i = 0; i < 32; i++)
            if (lw_wheel_layers & (1u << i)) lw_layer_n(c, i, 1);
    if (wheel && (lw_wheel_scan || lw_wheel_cap >= 0) && g_site.screen_mgr) {  // (dev RE: the wheel's capture pane)
        uint64_t mgr = LD64(g_site.screen_mgr);
        uint32_t n = in_guest(mgr) ? LD32(mgr + 0x28) : 0;
        uint64_t screens = in_guest(mgr) ? LD64(mgr + 0x30) : 0;
        for (uint32_t i = 0; i < n && i < 256 && in_guest(screens); i++) {
            if (!lw_wheel_scan && (int)i != lw_wheel_cap) continue;
            uint64_t scr = LD64(screens + 8ull * i);
            if (!in_guest(scr)) continue;
            Cpu saved = *c;
            c->x[0] = scr;
            guest_call(c, A_LW_BG_CAPTURE_PANE);
            uint64_t pane = c->x[0];
            *c = saved;
            if (!in_guest(pane)) continue;
            if (lw_wheel_scan)
                LOG("[coop] liveworld: screen %u (%llx) has a capture pane %llx: +58 %x +db %u +dc %u\n", i,
                    (unsigned long long)scr, (unsigned long long)pane, LD8(pane + 0x58), LD8(pane + 0xdb), LD8(pane + 0xdc));
            else ST8(pane + 0xdb, 1);
        }
        if (lw_wheel_scan) {  // (every screen: the panes that can show a captured picture)
            static const char *names[] = {"N_CaptureBlur_00", "N_Capture_00", "N_CaptureBG_00", "N_CaptureBG_01",
                                          "P_Capture_00", "P_Capture_01", "P_GameCapture_00", "P_BG_00"};
            for (uint32_t i = 0; i < n && i < 256 && in_guest(screens); i++) {
                uint64_t scr = LD64(screens + 8ull * i);
                if (!in_guest(scr)) continue;
                for (unsigned k = 0; k < sizeof names / sizeof *names; k++) {
                    Cpu saved = *c;
                    c->x[0] = scr, c->x[1] = (uintptr_t)names[k], c->x[2] = 0;
                    guest_call(c, A_LW_FIND_PANE);
                    uint64_t p = c->x[0];
                    *c = saved;
                    if (in_guest(p))
                        LOG("[coop] liveworld: screen %u pane %s %llx +58 %x alpha %u\n", i, names[k],
                            (unsigned long long)p, LD8(p + 0x58), LD8(p + 0x59));
                }
            }
        }
        lw_wheel_scan = 0;
    }
    if (wheel && lw_wheel_hide_name[0] && g_site.screen_mgr) {  // (dev `coop lwhide <slot> <pane>`: hide it)
        uint64_t mgr = LD64(g_site.screen_mgr);
        uint64_t screens = in_guest(mgr) ? LD64(mgr + 0x30) : 0;
        uint64_t scr = in_guest(mgr) && lw_wheel_hide_slot < LD32(mgr + 0x28) && in_guest(screens)
                           ? LD64(screens + 8ull * lw_wheel_hide_slot) : 0;
        if (in_guest(scr)) {
            Cpu saved = *c;
            c->x[0] = scr, c->x[1] = (uintptr_t)lw_wheel_hide_name, c->x[2] = 0;
            guest_call(c, A_LW_FIND_PANE);
            uint64_t p = c->x[0];
            *c = saved;
            static uint64_t said;
            static bool said_vis;
            if (p != said && said && in_guest(said) && said_vis) ST8(said + 0x58, LD8(said + 0x58) | 1u);  // (the last one back)
            if (p != said) said_vis = in_guest(p) && (LD8(p + 0x58) & 1u);
            if (p != said) said = p, LOG("[coop] liveworld: dev hide screen %u %s: %llx\n", lw_wheel_hide_slot,
                                         lw_wheel_hide_name, (unsigned long long)p);
            if (in_guest(p)) ST8(p + 0x58, LD8(p + 0x58) & ~1u);
        }
    }
    if (mode <= 0 || !((act & 0x02u) || (wheel && lw_bg_wheel()))) return;
    if (wheel && mode != 3) mode = 2;  // (the wheel: its capture is not re-made; the picture hidden shows the live world)
    bool own = wheel && lw_wheel_run <= lw_wheel_layer_wait;  // (WHEELFLICK: the game's own first frames: no layer)
    if (!own) {
        lw_layer(c, 1);
        if (!lw_layer_forced) LOG("[coop] liveworld: LWBG mode %d: world layer on behind the %s\n", mode, wheel ? "weapon wheel" : "menu");
        lw_layer_forced = true;
    }
    if (mode == 3 || !g_site.screen_mgr) return;
    uint64_t mgr = LD64(g_site.screen_mgr);
    uint32_t slot = wheel ? LW_WHEEL_SCREEN : 0x1du;
    if (!in_guest(mgr) || LD32(mgr + 0x28) <= slot) return;
    uint64_t screens = LD64(mgr + 0x30), scr = in_guest(screens) ? LD64(screens + 8ull * slot) : 0;
    if (!in_guest(scr)) return;
    if (wheel) {  // (check once per screen that it is the wheel's: it has N_CaptureBG_01)
        static uint64_t checked, good;
        if (scr != checked) {
            Cpu sv = *c;
            c->x[0] = scr, c->x[1] = (uintptr_t)"N_CaptureBG_01", c->x[2] = 0;
            guest_call(c, A_LW_FIND_PANE);
            good = in_guest(c->x[0]) ? scr : 0;
            *c = sv;
            checked = scr;
            if (!good) LOG("[coop] liveworld: LWBG wheel: screen %u is not the wheel's (no N_CaptureBG_01)\n", slot);
        }
        if (scr != good) return;
    }
    Cpu saved = *c;
    if (mode == 1) {
        c->x[0] = scr;
        guest_call(c, A_LW_BG_CAPTURE_PANE);
    } else {
        c->x[0] = scr, c->x[1] = (uintptr_t)"P_Capture_00", c->x[2] = 0;
        guest_call(c, A_LW_FIND_PANE);
    }
    uint64_t pane = c->x[0];
    *c = saved;
    static bool wheel_said;
    if (wheel && !wheel_said) wheel_said = true, LOG("[coop] liveworld: LWBG wheel: capture pane %llx\n", (unsigned long long)pane);
    if (!in_guest(pane)) return;
    // (WHEELFLICK, 2026-12-06, #74: "a very slight flicker of black right when you try to switch weapons with the
    // wheel") turning the world layer back on in the wheel's first frames (while the game makes its still picture)
    // gave 1-3 black frames per open; the game alone gives none. Now the first lw_wheel_layer_wait frames are the
    // game's own (its picture), then the layer goes on, and the picture is hidden at frame lw_wheel_settle. Measured
    // (the window recorded at 60 fps, 3 opens each): layer wait 0/1: 1-3 black frames per
    // open; 2/3/4: none. 3 and 6 keep a frame of margin for a loaded PC.
    // (WHEELTALL, 2026-12-06, a split screen play test: "the image looks stretched" behind the wheel) the wheel's
    // P_Capture_01 draws the game's soft copy of the world laid out for a 16:9 screen; with the still picture hidden it
    // shows, and in a view of another shape (a split screen half, 960x1080, with wide view) it lands as a shifted,
    // enlarged second copy (two rows of hearts). Probe (local 960x1080 wide view, each pane hidden in turn): hiding
    // P_Capture_01 removes the copy and keeps the game's dimming. A 16:9 view keeps it (there it lines up: the soft look).
    // Hidden from the wheel's first frame (third split video: the copy showed during the game's own first frames).
    extern float output_view_shape(void);
    static int wheeltall_c = -1;
    if (wheel && fabsf(output_view_shape() - 1.0f) > 0.01f && env_on("SAVAGEWIND_COOP_WHEELTALL", &wheeltall_c)) {
        Cpu sv = *c;
        c->x[0] = scr, c->x[1] = (uintptr_t)"P_Capture_01", c->x[2] = 0;
        guest_call(c, A_LW_FIND_PANE);
        uint64_t soft = c->x[0];
        *c = sv;
        if (in_guest(soft) && (LD8(soft + 0x58) & 1u)) {
            lw_hidden_pane2 = soft;
            ST8(soft + 0x58, LD8(soft + 0x58) & ~1u);
        }
        // The dimming behind the wheel is P_Grad_00, a 1280x1280 square: in a 960-wide half it covers 960x960 px and
        // leaves light strips at the top and bottom. Stretch it vertically to fill the taller view.
        if (!lw_grad_pane) {
            sv = *c;
            c->x[0] = scr, c->x[1] = (uintptr_t)"P_Grad_00", c->x[2] = 0;
            guest_call(c, A_LW_FIND_PANE);
            uint64_t grad = c->x[0];
            *c = sv;
            float k = 0.5625f / output_view_shape() * 1.02f;
            if (in_guest(grad) && k > 1.0f && fabsf(*(float *)(uintptr_t)(grad + 0x4c) - 1.0f) < 0.001f) {
                lw_grad_pane = grad;
                *(float *)(uintptr_t)(grad + 0x4c) = k;
                ST8(grad + 0x58, LD8(grad + 0x58) | 0x10u);
                LOG("[coop] liveworld: wheel dimming stretched x%.2f for the tall view\n", (double)k);
            }
        }
    }
    static int wheelflick_c = -1;
    if (own || (wheel && lw_wheel_run < lw_wheel_settle && env_on("SAVAGEWIND_COOP_WHEELFLICK", &wheelflick_c))) return;
    if (mode == 1) ST8(pane + 0xdb, 1);
    else {
        if (LD8(pane + 0x58) & 1u) lw_hidden_pane = pane;  // (shown again when the menu closes)
        ST8(pane + 0x58, LD8(pane + 0x58) & ~1u);
    }
}
static void lw_bg_restore(void) {
    if (lw_hidden_pane && in_guest(lw_hidden_pane)) ST8(lw_hidden_pane + 0x58, LD8(lw_hidden_pane + 0x58) | 1u);
    if (lw_hidden_pane2 && in_guest(lw_hidden_pane2)) ST8(lw_hidden_pane2 + 0x58, LD8(lw_hidden_pane2 + 0x58) | 1u);
    if (lw_grad_pane && in_guest(lw_grad_pane)) {
        *(float *)(uintptr_t)(lw_grad_pane + 0x4c) = 1.0f;
        ST8(lw_grad_pane + 0x58, LD8(lw_grad_pane + 0x58) | 0x10u);
    }
    lw_hidden_pane = lw_hidden_pane2 = lw_grad_pane = 0;
}
static int32_t lw_link_life(void) {
    uint64_t pi = player_info_ptr(), a = pi ? LD64(pi + 0x60) : 0;
    return in_guest(a) ? (int32_t)LD32(a + LW_LINK_LIFE) : -1;
}

// (dev `coop lwhurt`, test of the hit close) one heart off Link, by a plain write
static void liveworld_dev_hurt(void) {
    uint64_t pi = player_info_ptr(), a = pi ? LD64(pi + 0x60) : 0;
    if (!in_guest(a)) return;
    int32_t v = (int32_t)LD32(a + LW_LINK_LIFE);
    if (v > 8) ST32(a + LW_LINK_LIFE, (uint32_t)(v - 4));
    LOG("[coop] liveworld: dev hurt (%d -> %d)\n", v, v > 8 ? v - 4 : v);
}

// (2026-12-05, split play-test: the player with the menu open took no damage) With a menu
// open, an enemy's hit still reaches Link's received-hit object (+0x840: +0x40 reaction 2, +0x44 damage 2, +0x54 0x15,
// +0x8c 0x10, three times in 20 s) but the game never applies it (life stayed 78) and clears it the next frame. So
// the hit is kept, the menu closed (as for any hit) and the hit given to Link 0.1 s after the menu is gone
// (player_hit_ex: the game takes the hearts and plays the reaction). SAVAGEWIND_COOP_LWHIT=0: off.
static struct { bool pending; int dmg, level, kind, flags, life; uint64_t closed_ns; } lw_hit;
static void lw_hit_frame(Cpu *c, uint32_t act) {
    if (!lw_hit.pending) return;
    if (act) { lw_hit.closed_ns = 0; return; }  // (still in a menu or another pause)
    uint64_t now = plat_now_ns();
    if (!lw_hit.closed_ns) lw_hit.closed_ns = now;
    if (now - lw_hit.closed_ns < 100000000ull) return;
    lw_hit.pending = false;
    uint64_t pi = player_info_ptr(), pa = pi ? LD64(pi + 0x60) : 0;
    int32_t life = lw_link_life();
    if (!in_guest(pa) || life <= 0) return;
    if (life < lw_hit.life) {  // (the game took it itself after all)
        LOG("[coop] liveworld: the menu hit was already taken (%d -> %d)\n", lw_hit.life, life);
        return;
    }
    int got = player_hit_ex(pa, lw_hit.dmg, lw_hit.level, lw_hit.kind, lw_hit.flags, NULL, true);
    LOG("[coop] liveworld: gave Link the hit from the menu: %d quarter hearts, reaction %d (%d -> %d)\n", lw_hit.dmg,
        lw_hit.level, life, got >= 0 ? life - got : life);
}

// (HITLOCK, GitHub #91: hit with no menu open, then the wheel opened at once: the lockout above only came when a hit
// closed an open menu) A heart loss with no menu open starts the same lockout of the wheel / menu buttons.
// SAVAGEWIND_COOP_HITLOCK=0: off.
static void lw_hit_lockout(void) {
    static int32_t last = -1;
    static int hitlock_c = -1, reopen_c = -1;
    int32_t life = lw_link_life();
    if (life >= 0 && last > 0 && life < last && env_on("SAVAGEWIND_COOP_HITLOCK", &hitlock_c) &&
        env_on("SAVAGEWIND_COOP_LWREOPEN", &reopen_c)) {
        __atomic_store_n(&lw_reopen_released, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&lw_reopen_until, plat_now_ns() + LW_REOPEN_NS, __ATOMIC_RELEASE);
        LOG("[coop] liveworld: Link was hit (%d -> %d quarter hearts): the wheel / menu buttons wait a moment\n", last,
            life);
    }
    last = life;
}

// A hit on Link while a menu / the wheel / the new-item panel is up (act: the pause bits, 0 for the panel): the
// enemy's held-back hit is kept for after the close (lw_hit_frame) and the menu closed; a plain heart loss closes it too.
static void lw_watch_hits(uint32_t act, int32_t *last_life) {
    static int hitclose_c = -1, lwhit_c = -1;
    int32_t life = lw_link_life();
    if (!lw_hit.pending && env_on("SAVAGEWIND_COOP_LWHIT", &lwhit_c) && coop_net_lwhits() != 0) {  // (the host's "Hits in menus")
        uint64_t pi = player_info_ptr(), pa = pi ? LD64(pi + 0x60) : 0, r = in_guest(pa) ? LD64(pa + 0x840) : 0;
        uint32_t lvl = in_guest(r) ? LD32(r + 0x40) : 0, dmg = in_guest(r) ? LD32(r + 0x44) : 0;
        if (dmg > 0 && dmg < 1000 && lvl < 8 && life > 0) {
            lw_hit.pending = true, lw_hit.closed_ns = 0, lw_hit.life = life;
            lw_hit.dmg = (int)dmg, lw_hit.level = (int)lvl;
            lw_hit.kind = (int)LD32(r + 0x54), lw_hit.flags = (int)LD32(r + 0x8c);
            bool chest = !act && lw_ig.ev && lw_ig.chest;
            LOG("[coop] liveworld: an enemy hit Link (%u quarter hearts, reaction %u) with the %s open%s\n",
                dmg, lvl, lw_what(act), chest ? "" : ": closing it");
            if (!chest) lw_close_arm(act & 0x04u);
        }
    }
    if (life >= 0 && *last_life > 0 && life < *last_life && env_on("SAVAGEWIND_COOP_LWHITCLOSE", &hitclose_c) &&
        !(!act && lw_ig.ev && lw_ig.chest) && !__atomic_load_n(&lw_close_until, __ATOMIC_ACQUIRE)) {
        lw_close_arm(act & 0x04u);
        LOG("[coop] liveworld: Link was hit (%d -> %d quarter hearts) with the %s open: closing it\n", *last_life, life,
            lw_what(act));
    }
    if (life >= 0) *last_life = life;
}

static void liveworld_frame(Cpu *c) {
    if (!c || !code_matches() || !g_site.pause_state) return;
    uint32_t act = LD32(g_site.pause_state), req = LD32(A_LW_PAUSE_REQ);
    if (!(act & 0x02u)) lw.hold_pause = false;
    else if (!lw.hold_pause && lw_menu_holding(c, act)) {
        lw.hold_pause = true;
        LOG("[coop] liveworld: items held in the menu (%s): the world pauses until it closes\n",
            lw_hold_src == 1 ? "flag" : "animation");
    }
    bool ui_only = act && !((act | req) & ~LW_UI_BITS);
    bool want = ui_only && !lw.hold_pause && liveworld_on() && coop_net_on() && local_in_world();
    {  // (dev RE, SAVAGEWIND_COOP_LWPAUSELOG=1: every change of the pause bits / request, with the running event)
        static int pl_c = -1;
        static uint32_t last_act = ~0u, last_req = ~0u;
        if (pl_c < 0) pl_c = getenv("SAVAGEWIND_COOP_LWPAUSELOG") && atoi(getenv("SAVAGEWIND_COOP_LWPAUSELOG")) != 0;
        if (pl_c && (act != last_act || req != last_req)) {
            bool ev = framepace_in_event();
            LOG("[coop] liveworld: pause bits %x -> %x, request %x -> %x (event %s)\n", last_act, act, last_req, req,
                ev ? framepace_event_name() : "-");
            last_act = act, last_req = req;
        }
    }
    lw_enemy_dbg(c);
    bool ig = lw_itemget_frame(act);  // (ITEMGET: the new-item panel's event, no pause bits)
    lw_hit_frame(c, act | (ig ? 0x80000000u : 0u));
    if (lw_restore_left > 0 && --lw_restore_left == 0 && !lw.live) lw_bg_restore();
    if (!want) {
        if (!ig) lw_reclose.left = 0;
        if (lw.live) {
            lw.live = false;
            if (act) {  // (another pause came on top, or co-op ended: the game's own freeze back)
                // (LWBG: the menu's own "world not drawn"; not while items are held: the last picture asked for behind
                // the menu is taken after this frame, and with the layer off it came out black. The world stands still
                // but stays drawn until the menu closes.)
                if (lw_layer_forced && !(lw.hold_pause && (act & 0x02u))) lw_layer(c, 0);
                lw_layer_forced = false;
                lw_restore_left = 0;
                lw_bg_restore();
                lw_call(c, A_LW_ENTER_PAUSE);
                LOG("[coop] liveworld: pause bits %x (request %x) came: the world is frozen again\n", act, req);
            } else {
                lw_layer_forced = false;  // (the game's own exitWorldPause puts the world layer back)
                // (WHEELFADE, 2026-12-06, a split screen video: on leaving the wheel "a picture appears for a few
                // frames") the wheel screen still fades out after the close; its still pictures shown again at once
                // faded out over the live world as a stale ghost (~10 frames). They come back once the fade is over,
                // or at once when the wheel opens again before that (the game makes a fresh picture then; left hidden,
                // quick weapon switching opened on a black world, seen in a split-screen recording).
                lw_restore_left = lw_restore_delay;
                if (lw_restore_left <= 0) lw_bg_restore();
                LOG("[coop] liveworld: menu closed after %.1f s (%u frames live)\n",
                    (plat_now_ns() - lw.opened_ns) / 1e9, lw.frames);
            }
        }
        if (ig) {  // (ITEMGET: a hit closes the panel with B like a menu; chest animation cannot be cancelled with B)
            if (!lw_ig.chest) lw_reclose_frame(0);
            lw_watch_hits(0, &lw_ig.life);
        } else if (!act && liveworld_on() && coop_net_on() && local_in_world()) {
            lw_hit_lockout();
        }
        return;
    }
    if (!lw.live) {
        lw.live = true, lw.frames = 0, lw.opened_ns = plat_now_ns(), lw.life = lw_link_life();
        if (lw_restore_left > 0) lw_restore_left = 0, lw_bg_restore();
        LOG("[coop] liveworld: %s open: the world keeps running\n", act & 0x02u ? "pause menu / map" : lw_what(act));
    }
    lw_call(c, A_LW_EXIT_PAUSE);
    lw_menu_link(act);
    lw_bg_frame(c, act);
    lw_shader_time_one();
    lw.frames++;
    lw_reclose_frame(act);
    int32_t life = lw_link_life();
    static int lwdbg_c = -1;
    if (lwdbg_c < 0) lwdbg_c = getenv("SAVAGEWIND_COOP_LWDBG") && atoi(getenv("SAVAGEWIND_COOP_LWDBG")) != 0;
    if (lwdbg_c) {  // (dev RE: does an enemy's hit reach Link in a menu?)
        uint64_t pi = player_info_ptr(), pa = pi ? LD64(pi + 0x60) : 0, r = in_guest(pa) ? LD64(pa + 0x840) : 0;
        static uint32_t last40, last44;
        uint32_t v40 = in_guest(r) ? LD32(r + 0x40) : 0, v44 = in_guest(r) ? LD32(r + 0x44) : 0;
        if (v40 != last40 || v44 != last44 || (lw.frames % 120) == 0) {
            char as[48] = "";
            if (in_guest(pa)) player_as_name(c, pa, as, sizeof as);
            LOG("[coop] liveworld dbg: frame %u life %d receiver +40 %u +44 %u +48 %u +54 %x +8c %x AS %s\n", lw.frames,
                life, v40, v44, in_guest(r) ? LD32(r + 0x48) : 0, in_guest(r) ? LD32(r + 0x54) : 0,
                in_guest(r) ? LD32(r + 0x8c) : 0, as);
            last40 = v40, last44 = v44;
        }
    }
    lw_watch_hits(act, &lw.life);
}
