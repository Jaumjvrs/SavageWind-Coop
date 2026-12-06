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
#define LW_LINK_LIFE 0x848  // (Link's hearts in quarters, on the player actor)

static bool liveworld_on(void) {
    const char *e = getenv("SAVAGEWIND_COOP_LIVEWORLD");
    if (e && *e) return atoi(e) != 0;
    return coop_net_liveworld() == 1;  // (117) the host's choice, for every player (guests: off until heard)
}

static struct {
    bool live;               // we keep the world running for an open menu
    int32_t life;            // Link's hearts last frame while live
    uint64_t opened_ns;
    unsigned frames;
} lw;
static volatile uint64_t lw_close_until;  // (input.c) close the menu until then
static volatile uint32_t lw_close_kind;   // 2: pause menu / map (B), 4: weapon wheel (D-pad let go)

// (input.c, the pad poll, after every other button source)
uint64_t coop_liveworld_buttons(uint64_t b) {
    uint64_t until = __atomic_load_n(&lw_close_until, __ATOMIC_ACQUIRE);
    if (!until) return b;
    if (plat_now_ns() >= until) {
        __atomic_store_n(&lw_close_until, 0, __ATOMIC_RELEASE);
        return b;
    }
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

static void liveworld_frame(Cpu *c) {
    if (!c || !code_matches() || !g_site.pause_state) return;
    uint32_t act = LD32(g_site.pause_state), req = LD32(A_LW_PAUSE_REQ);
    bool ui_only = act && !((act | req) & ~LW_UI_BITS);
    bool want = ui_only && liveworld_on() && coop_net_on() && local_in_world();
    lw_hit_frame(c, act);
    if (!want) {
        if (lw.live) {
            lw.live = false;
            if (act) {  // (another pause came on top, or co-op ended: the game's own freeze back)
                lw_call(c, A_LW_ENTER_PAUSE);
                LOG("[coop] liveworld: pause bits %x (request %x) came: the world is frozen again\n", act, req);
            } else {
                LOG("[coop] liveworld: menu closed after %.1f s (%u frames live)\n",
                    (plat_now_ns() - lw.opened_ns) / 1e9, lw.frames);
            }
        }
        return;
    }
    if (!lw.live) {
        lw.live = true, lw.frames = 0, lw.opened_ns = plat_now_ns(), lw.life = lw_link_life();
        LOG("[coop] liveworld: %s open: the world keeps running\n", act & 0x04u ? "weapon wheel" : "pause menu / map");
    }
    lw_call(c, A_LW_EXIT_PAUSE);
    lw_shader_time_one();
    lw.frames++;
    static int hitclose_c = -1;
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
    static int lwhit_c = -1;
    if (!lw_hit.pending && env_on("SAVAGEWIND_COOP_LWHIT", &lwhit_c) && coop_net_lwhits() != 0) {  // (the host's "Hits in menus")  // (an enemy's hit the menu holds back)
        uint64_t pi = player_info_ptr(), pa = pi ? LD64(pi + 0x60) : 0, r = in_guest(pa) ? LD64(pa + 0x840) : 0;
        uint32_t lvl = in_guest(r) ? LD32(r + 0x40) : 0, dmg = in_guest(r) ? LD32(r + 0x44) : 0;
        if (dmg > 0 && dmg < 1000 && lvl < 8 && life > 0) {
            lw_hit.pending = true, lw_hit.closed_ns = 0, lw_hit.life = life;
            lw_hit.dmg = (int)dmg, lw_hit.level = (int)lvl;
            lw_hit.kind = (int)LD32(r + 0x54), lw_hit.flags = (int)LD32(r + 0x8c);
            LOG("[coop] liveworld: an enemy hit Link (%u quarter hearts, reaction %u) with the %s open: closing it\n",
                dmg, lvl, act & 0x04u ? "weapon wheel" : "menu");
            if (!__atomic_load_n(&lw_close_until, __ATOMIC_ACQUIRE)) {
                __atomic_store_n(&lw_close_kind, act & 0x04u, __ATOMIC_RELAXED);
                __atomic_store_n(&lw_close_until, plat_now_ns() + 250000000ull, __ATOMIC_RELEASE);
            }
        }
    }
    if (life >= 0 && lw.life > 0 && life < lw.life && env_on("SAVAGEWIND_COOP_LWHITCLOSE", &hitclose_c) &&
        !__atomic_load_n(&lw_close_until, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&lw_close_kind, act & 0x04u, __ATOMIC_RELAXED);
        __atomic_store_n(&lw_close_until, plat_now_ns() + 250000000ull, __ATOMIC_RELEASE);
        LOG("[coop] liveworld: Link was hit (%d -> %d quarter hearts) with the %s open: closing it\n", lw.life, life,
            act & 0x04u ? "weapon wheel" : "menu");
    }
    if (life >= 0) lw.life = life;
}
