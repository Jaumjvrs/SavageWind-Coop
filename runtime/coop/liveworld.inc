// Part of runtime/coop.c (included there, same translation unit):
// LIVEWORLD (off by default — Options > Co-op > Live world in menus, or SAVAGEWIND_COOP_LIVEWORLD=1):
// Keep the world simulation (Havok physics, WorldMgr time/weather, BaseProcMgr actors/enemies/bosses,
// VFX, shaders, and co-op sync) running while a player opens the Pause Menu (+), Map (-), or Quick-Select
// (D-Pad), or triggers local non-shared events.
//
// Implementation note (per AGENTS.md): main-module functions such as enterWorldPause (0x7000d461c0) and
// PauseMgr::update (0x7000d466d0) are called directly by recompiled C code (not via indirect dispatch), so
// hle_override() does not catch them. Instead, liveworld_frame() runs every game frame inside
// rt_coop_game_frame() on the game's main thread, watches PauseMgr's active/request masks, and calls
// exitWorldPause() (0x7000d462d0) via guest_call() to undo the world freeze while leaving pause_state
// (0x02/0x04) and PauseMgr::calc's gameplay-controller lockout (0x7000d16aac: Link + Camera disabled,
// UI controller active) completely intact.
//
// BOTW 1.9.0 PauseMgr addresses (verified from exefs/main):
//   0x7001e16114  sPauseRequestMask   (u32 bitmask of pending pause reasons)
//   0x7001e1611c  sPauseActiveMask    (g_site.pause_state: 0x02 PauseMenu/Map, 0x04 QuickSelect,
//                                      0x20 System/Save/Load, 0x80 Applet, 0x200 Ground/Map load)
//   0x7000d461c0  enterWorldPause()   (freezes Havok, WorldMgr, BaseProcMgr jobs 0x7f, VFX, Camera, EventMgr)
//   0x7000d462d0  exitWorldPause()    (exact mirror that unfreezes all world subsystems, leaves UI & controller lock)
//   0x7001e43df0  shader time root    ([[root]+0x158][0]+0x5cb8 = 1.0f playing / 0.0f paused)
//
// Environment overrides (optional; otherwise Options > Co-op "Live world in menus" decides, default Off):
//   SAVAGEWIND_COOP_LIVEWORLD=1|0            master enable/disable (overrides g_settings.coop_liveworld)
//   SAVAGEWIND_COOP_LIVEWORLD_EVENTS=0       keep native actor freeze during local non-shared events
//   SAVAGEWIND_COOP_LIVEWORLD_CLOSE_ON_HIT=0 do not auto-close full-screen inventory/map when Link is hit

#define A_LW_PAUSE_REQ       0x7001e16114ull
#define A_LW_PAUSE_ACTIVE    0x7001e1611cull
#define A_LW_ENTER_PAUSE     0x7000d461c0ull
#define A_LW_EXIT_PAUSE      0x7000d462d0ull
#define A_LW_SHADER_ROOT     0x7001e43df0ull

// Only UI-overlay / menu pause bits may keep the world running.
// Bit 1 (0x02) = PauseMenu / Inventory / Map; Bit 2 (0x04) = Quick-Select (D-Pad weapons/shields/bows/runes).
// Any other bit (bit 5 Save/Load/System, bit 7 Applet, bit 9 Ground-streaming load, etc.) MUST freeze natively.
#define LW_UI_PAUSE_MASK 0x06u

static int lw_events_c = -1, lw_close_hit_c = -1;

// Master enable: env var SAVAGEWIND_COOP_LIVEWORLD wins when set, else g_settings.coop_liveworld (default 0 = Off).
static bool liveworld_on(void) {
    const char *e = getenv("SAVAGEWIND_COOP_LIVEWORLD");
    if (e && *e) return atoi(e) != 0;
    return g_settings.coop_liveworld != 0;
}
static bool liveworld_events_on(void) { return liveworld_on() && env_on("SAVAGEWIND_COOP_LIVEWORLD_EVENTS", &lw_events_c); }
static bool liveworld_close_on_hit(void) { return liveworld_on() && env_on("SAVAGEWIND_COOP_LIVEWORLD_CLOSE_ON_HIT", &lw_close_hit_c); }

static struct {
    bool unfrozen;                     // true while we have called exitWorldPause() for an open UI menu
    int32_t prev_life;                 // Link's HP on previous frame (for hit detection while menu is open)
    uint64_t close_cd_ns;              // anti-bounce cooldown after auto-closing menu on hit
    uint64_t just_closed_ns;           // timestamp when a live menu just closed
    volatile uint64_t inject_until_ns; // native button pulse to close menu cleanly on hit/death
    volatile uint32_t inject_bit;      // Npad bit (10=Plus, 11=Minus, 0xff=release D-pad)
} lw;

// Pure decision helper (also unit-testable): true when a pause mask contains ONLY UI-safe bits and at least one bit.
static bool liveworld_mask_is_ui_only(uint32_t mask) {
    return mask != 0 && (mask & ~LW_UI_PAUSE_MASK) == 0;
}

// Exported to runtime/hle/framepace.c (rt_vfr_update) and used by astree.inc / drops.inc:
// true when a menu pause is open (pause_state != 0) and we have actively unfrozen the world.
bool coop_liveworld_active(void) {
    if (!lw.unfrozen || !coop_net_on() || !code_matches() || !liveworld_on()) return false;
    if (!g_site.pause_state) return false;
    return liveworld_mask_is_ui_only(LD32(g_site.pause_state));
}

static void lw_force_shader_time_one(void) {
    uint64_t r = LD64(A_LW_SHADER_ROOT);
    if (!in_guest(r) || !LD32(r + 0x150)) return;
    uint64_t arr = LD64(r + 0x158);
    if (!in_guest(arr)) return;
    uint64_t obj = LD64(arr);
    if (!in_guest(obj)) return;
    float one = 1.0f;
    memcpy((void *)(uintptr_t)(obj + 0x5cb8), &one, 4);
}

static void lw_call_guest_void(Cpu *c, uint64_t addr) {
    Cpu saved = *c;
    guest_call(c, addr);
    *c = saved;
}

// Exported to runtime/hle/input.c: injects a clean native menu-close button pulse (Plus for PauseMenu,
// Minus for Map, or D-pad release for QuickSelect on death) so ScreenMgr runs its full native close path.
uint64_t coop_liveworld_buttons(uint64_t b) {
    uint64_t until = __atomic_load_n(&lw.inject_until_ns, __ATOMIC_ACQUIRE);
    if (!until || plat_now_ns() >= until) return b;
    uint32_t bit = __atomic_load_n(&lw.inject_bit, __ATOMIC_RELAXED);
    if (bit == 0xffu) return b & ~(0xFull << 12);  // release D-pad to close QuickSelect
    if (bit < 32u) return b | (1ull << bit);
    return b;
}

static void lw_pulse_close_menu(uint32_t npad_bit, uint64_t now) {
    __atomic_store_n(&lw.inject_bit, npad_bit, __ATOMIC_RELAXED);
    __atomic_store_n(&lw.inject_until_ns, now + 80000000ull, __ATOMIC_RELEASE);  // 80 ms pulse
}

// Once per frame on the game's main thread (rt_coop_game_frame).
static void liveworld_frame(Cpu *c) {
    uint32_t act = g_site.pause_state ? LD32(g_site.pause_state) : 0;
    uint32_t req = code_matches() ? LD32(A_LW_PAUSE_REQ) : 0;
    uint32_t combined = act | req;
    bool enabled = coop_net_on() && code_matches() && liveworld_on() &&
                   local_in_world() && !framepace_title_ui() && !framepace_loading_ui();

    // 1. Menu closed (act == 0): clear our unfrozen tracking cleanly.
    if (act == 0) {
        if (lw.unfrozen) {
            lw.unfrozen = false;
            lw.just_closed_ns = plat_now_ns();
            LOG("[coop] liveworld: menu closed — world remained live\n");
        }
        uint64_t pinfo = player_info_ptr(), pa = pinfo ? LD64(pinfo + 0x60) : 0;
        lw.prev_life = (in_guest(pa) && local_in_world()) ? (int32_t)LD32(pa + 0x848) : 0;
        return;
    }

    // 2. Escalation or setting toggled off while unfrozen: re-engage native world freeze cleanly.
    if (lw.unfrozen && (!enabled || !liveworld_mask_is_ui_only(combined))) {
        LOG("[coop] liveworld: %s (mask act=%x req=%x) — re-engaging native world pause\n",
            !enabled ? "disabled/left world" : "critical pause bit arrived", act, req);
        if (code_matches()) lw_call_guest_void(c, A_LW_ENTER_PAUSE);
        lw.unfrozen = false;
        return;
    }

    if (!enabled) {
        lw.prev_life = 0;
        return;
    }

    // 3. UI-only menu just opened (act in {0x02, 0x04, 0x06}, no critical bits):
    // Undo enterWorldPause() via native exitWorldPause() while leaving pause_state and controller lock intact.
    if (!lw.unfrozen && liveworld_mask_is_ui_only(combined)) {
        lw_call_guest_void(c, A_LW_EXIT_PAUSE);
        lw_force_shader_time_one();
        lw.unfrozen = true;
        LOG("[coop] liveworld: menu opened (mask act=%x req=%x, %s) — world unfrozen\n",
            act, req, framepace_map_ui() ? "map" : (act & 0x04u) ? "quick-select" : "pause menu");
    }

    // 4. Keep shader time at 1.0f every frame while unfrozen (PauseMgr::update rewrites 0.0f each frame).
    if (lw.unfrozen) lw_force_shader_time_one();

    // 5. Combat / death safety while a menu is open:
    // If Link takes damage or dies while full-screen PauseMenu/Map (bit 1 = 0x02) is open, auto-close it
    // cleanly via native button pulse so the player immediately regains control and never soft-locks.
    uint64_t pinfo = player_info_ptr(), pa = pinfo ? LD64(pinfo + 0x60) : 0;
    int32_t life = (in_guest(pa) && local_in_world()) ? (int32_t)LD32(pa + 0x848) : 0;
    uint64_t now = plat_now_ns();
    if (lw.unfrozen && in_guest(pa) && local_in_world() && liveworld_close_on_hit() && now > lw.close_cd_ns) {
        bool took_hit = lw.prev_life > 0 && life < lw.prev_life;
        bool dead = life <= 0 && lw.prev_life > 0;
        bool hurt_as = starts(shold_local_as, "Damage") || starts(shold_local_as, "Blow") ||
                       starts(shold_local_as, "Dead") || starts(shold_local_as, "Die");
        if ((act & 0x02u) && (took_hit || dead || hurt_as)) {
            bool is_map = framepace_map_ui();
            LOG("[coop] liveworld: Link %s while %s open (HP %d->%d, AS %s) — auto-closing menu\n",
                dead ? "died" : "took damage", is_map ? "map" : "pause menu", lw.prev_life, life, shold_local_as);
            lw_pulse_close_menu(is_map ? 11u : 10u, now);  // 11 = BTN_MINUS (Map), 10 = BTN_PLUS (PauseMenu)
            lw.close_cd_ns = now + 500000000ull;
        } else if ((act & 0x04u) && dead) {
            LOG("[coop] liveworld: Link died while quick-select open — releasing D-pad\n");
            lw_pulse_close_menu(0xffu, now);
            lw.close_cd_ns = now + 500000000ull;
        }
    }
    if (in_guest(pa) && local_in_world()) lw.prev_life = life;
    else lw.prev_life = 0;
}
