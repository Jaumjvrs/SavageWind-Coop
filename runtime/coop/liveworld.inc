// Part of runtime/coop.c (included there, same translation unit):
// LIVEWORLD: eliminate client-side world freezes during co-op (menus, map, quick-select, first-time item
// GetDemo popups, and local non-shared events) so combat, physics, enemies/bosses, projectiles, timers,
// and multiplayer sync continue running without desynchronization.
//
// BOTW 1.9.0 PauseMgr architecture (verified from exefs/main):
//   0x7001e16114  sPauseRequestMask   (u32 bitmask of pending pause reasons)
//   0x7001e16118  sUnpauseRequestMask (u32 bitmask of pending unpause reasons)
//   0x7001e1611c  sPauseActiveMask    (g_site.pause_state: 0x02 PauseMenu/Map, 0x04 QuickSelect,
//                                      0x20 System/Save/Load, 0x80 Applet, 0x200 Ground/Map load)
//   0x7001e16128  sPauseMgr           (PauseMgr * singleton)
//   0x7000d465a8  PauseMgr::setPause(mgr, reason, pause)
//   0x7000d461c0  enterWorldPause()   (freezes Havok, WorldMgr, BaseProcMgr jobs 0x7f, VFX, Camera, EventMgr)
//   0x7000d462d0  exitWorldPause()    (exact mirror that unfreezes all subsystems)
//   0x7000d466d0  PauseMgr::update()  (calls PauseMgr::calc, then writes shader time 0.0f/1.0f at +0x5cb8)
//
// Key insight: PauseMgr::calc disables gameplay controllers 1 (Link) and 3 (Camera) via 0x7000d16aac BEFORE
// calling enterWorldPause() and leaves controller 2 (UI) active. By keeping pause_state intact and bypassing
// only enterWorldPause()/exitWorldPause() for UI-only pause masks (0x02 | 0x04), menu inputs stay strictly
// isolated to the UI while Havok, enemies, bosses, projectiles, and Link's damage/physics remain live.
//
// Environment flags (all default 1 in co-op; 0 disables):
//   SAVAGEWIND_COOP_LIVEWORLD=0              master off switch (vanilla freeze behavior)
//   SAVAGEWIND_COOP_LIVEWORLD_MENU=0         keep native world freeze on PauseMenu/Map/QuickSelect
//   SAVAGEWIND_COOP_LIVEWORLD_GETDEMO=0      keep native modal GetDemo popup on first-time item pickups
//   SAVAGEWIND_COOP_LIVEWORLD_EVENTS=0       keep native actor freeze during local non-shared events
//   SAVAGEWIND_COOP_LIVEWORLD_CLOSE_ON_HIT=0 do not auto-close full-screen inventory/map when Link is hit

#define A_LW_PAUSE_REQ       0x7001e16114ull
#define A_LW_PAUSE_UNREQ     0x7001e16118ull
#define A_LW_PAUSE_ACTIVE    0x7001e1611cull
#define A_LW_PAUSE_MGR_SLOT  0x7001e16128ull
#define A_LW_SET_PAUSE       0x7000d465a8ull
#define A_LW_ENTER_PAUSE     0x7000d461c0ull
#define A_LW_EXIT_PAUSE      0x7000d462d0ull
#define A_LW_PAUSE_UPDATE    0x7000d466d0ull
#define A_LW_SHADER_ROOT     0x7001e43df0ull

// Only UI-overlay / menu pause bits may keep the world running.
// Bit 1 (0x02) = PauseMenu / Inventory / Map; Bit 2 (0x04) = Quick-Select (D-Pad weapons/shields/bows/runes).
// Any other bit (bit 5 Save/Load/System, bit 7 Applet, bit 9 Ground-streaming load, etc.) MUST freeze natively.
#define LW_UI_PAUSE_MASK 0x06u

static int lw_master_c = -1, lw_menu_c = -1, lw_getdemo_c = -1, lw_events_c = -1, lw_close_hit_c = -1;
static bool liveworld_on(void) { return env_on("SAVAGEWIND_COOP_LIVEWORLD", &lw_master_c); }
static bool liveworld_menu_on(void) { return liveworld_on() && env_on("SAVAGEWIND_COOP_LIVEWORLD_MENU", &lw_menu_c); }
static bool liveworld_getdemo_on(void) { return liveworld_on() && env_on("SAVAGEWIND_COOP_LIVEWORLD_GETDEMO", &lw_getdemo_c); }
static bool liveworld_events_on(void) { return liveworld_on() && env_on("SAVAGEWIND_COOP_LIVEWORLD_EVENTS", &lw_events_c); }
static bool liveworld_close_on_hit(void) { return liveworld_menu_on() && env_on("SAVAGEWIND_COOP_LIVEWORLD_CLOSE_ON_HIT", &lw_close_hit_c); }

static GuestFn lw_enter_orig, lw_exit_orig, lw_update_orig, lw_evt_call_orig;

static struct {
    bool world_frozen;       // true when native enterWorldPause() actually ran and awaits exitWorldPause()
    bool skipped_freeze;     // true when we bypassed enterWorldPause() for a UI-only pause
    uint32_t last_mask;
    int32_t prev_life;       // Link's HP on previous frame (for hit detection while menu is open)
    uint64_t close_cd_ns;    // anti-bounce cooldown after auto-closing menu on hit
    uint64_t just_closed_ns; // timestamp when a live menu just closed (for immediate resync)
    volatile uint64_t inject_until_ns; // native button pulse to close menu cleanly on hit/death
    volatile uint32_t inject_bit;      // Npad bit (10=Plus, 11=Minus, 0xff=release D-pad)
    uint32_t getdemo_toasted;
} lw;

// Pure decision helper (also unit-testable): true when a pause mask contains ONLY UI-safe bits and at least one bit.
static bool liveworld_mask_is_ui_only(uint32_t mask) {
    return mask != 0 && (mask & ~LW_UI_PAUSE_MASK) == 0;
}

// Exported to runtime/hle/framepace.c (rt_vfr_update) and used by astree.inc / drops.inc:
// true when a menu pause is open (pause_state != 0) but the world simulation is intentionally kept LIVE.
bool coop_liveworld_active(void) {
    if (!coop_net_on() || !code_matches() || !liveworld_menu_on()) return false;
    if (!g_site.pause_state) return false;
    uint32_t active = LD32(g_site.pause_state);
    return active != 0 && !lw.world_frozen && liveworld_mask_is_ui_only(active);
}

static bool liveworld_can_skip_now(void) {
    if (!coop_net_on() || !code_matches() || !liveworld_menu_on()) return false;
    if (!local_in_world() || framepace_title_ui() || framepace_loading_ui()) return false;
    uint32_t req = LD32(A_LW_PAUSE_REQ);
    uint32_t act = LD32(A_LW_PAUSE_ACTIVE);
    uint32_t combined = req | act;
    return liveworld_mask_is_ui_only(combined);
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

static void lw_enter_pause_wrap(Cpu *c) {
    if (liveworld_can_skip_now()) {
        lw.skipped_freeze = true;
        lw.world_frozen = false;
        lw_force_shader_time_one();
        LOG("[coop] liveworld: menu opened (mask req=%x act=%x) — world stays LIVE\n",
            LD32(A_LW_PAUSE_REQ), LD32(A_LW_PAUSE_ACTIVE));
        return;
    }
    lw.world_frozen = true;
    lw.skipped_freeze = false;
    lw_enter_orig(c);
}

static void lw_exit_pause_wrap(Cpu *c) {
    if (!lw.world_frozen && lw.skipped_freeze) {
        lw.skipped_freeze = false;
        lw.just_closed_ns = plat_now_ns();
        LOG("[coop] liveworld: menu closed — world remained live\n");
        return;
    }
    lw.world_frozen = false;
    lw.skipped_freeze = false;
    lw_exit_orig(c);
}

static void lw_pause_update_wrap(Cpu *c) {
    lw_update_orig(c);
    if (coop_liveworld_active()) lw_force_shader_time_one();
}

// Pure filter (also unit-testable): true when a GetDemo item name is safe to replace with the non-blocking
// HUD pickup toast (Pa_PickUpWin) instead of freezing the world in a modal GetDemo event.
// Key items, quest items, Spirit Orbs, Korok Seeds, Sheikah Slate, Master Sword, and Paraglider stay native.
static bool liveworld_getdemo_item_safe(const char *item) {
    if (!item || !item[0]) return false;
    // Key / progression / quest items that may trigger quest flags or special cutscenes must stay native
    if (starts(item, "KeyItem") || starts(item, "Obj_DungeonClearSeal") || starts(item, "Obj_KorokNuts") ||
        starts(item, "Obj_DRStone") || starts(item, "Obj_WarpDLC") || starts(item, "Obj_HeroSoul") ||
        starts(item, "Obj_Proof") || starts(item, "Obj_DLC_") || starts(item, "PlayerStole") ||
        !strcmp(item, "Weapon_Sword_070") || !strcmp(item, "Weapon_Sword_071") ||
        !strcmp(item, "Weapon_Sword_072") || !strcmp(item, "Weapon_Bow_071") ||
        !strcmp(item, "GameRomPlayer"))
        return false;
    // Standard pickups: weapons, bows, shields, arrows, materials, food, critters, rupees
    return starts(item, "Weapon_") || starts(item, "Item_") || starts(item, "Animal_") ||
           starts(item, "PutRupee") || starts(item, "Obj_Rupee") || starts(item, "BeeHome") ||
           starts(item, "Armor_");
}

// Extract the item actor name from an EventMgr::callEvent(mgr, req) request for GetDemo.
static bool lw_extract_getdemo_item(uint64_t req, uint64_t meta, char *out, size_t cap) {
    out[0] = 0;
    // 1. Check req+0x48 (initiator actor): for ground pickups this is often the item actor itself.
    uint64_t act = in_guest(req) ? LD64(req + 0x48) : 0;
    if (in_guest(act)) {
        char an[64];
        snprintf(an, sizeof an, "%.63s", (const char *)(uintptr_t)(act + 0x1c));
        if (an[0] && strcmp(an, "GameRomPlayer") != 0 && liveworld_getdemo_item_safe(an)) {
            snprintf(out, cap, "%s", an);
            return true;
        }
    }
    // 2. Fallback: scan meta+0x148 (event parameter list) for a safe item actor name string.
    uint64_t op = in_guest(meta) ? LD64(meta + 0x148) : 0;
    if (in_guest(op)) {
        for (uint32_t off = 0; off < 0x180; off += 8) {
            uint64_t p = LD64(op + off);
            char buf[64];
            if (text_at(p, buf, sizeof buf) && liveworld_getdemo_item_safe(buf)) {
                snprintf(out, cap, "%s", buf);
                return true;
            }
        }
    }
    return false;
}

// Intercept EventMgr::callEvent (0x700110d590): convert first-time ground item GetDemo popups into
// non-blocking HUD pickup toasts (Pa_PickUpWin) so picking up a new item never freezes the world.
static void lw_evt_call_wrap(Cpu *c) {
    if (coop_net_on() && code_matches() && liveworld_getdemo_on() && local_in_world()) {
        uint64_t req = c->x[1];
        uint64_t meta = in_guest(req) ? LD64(req + 0x38) : 0;
        if (in_guest(meta)) {
            char flow[48] = "", entry[48] = "";
            uint64_t fp = LD64(meta + 0x30), ep = LD64(meta + 0x88);
            if (text_at(fp, flow, sizeof flow) && text_at(ep, entry, sizeof entry)) {
                bool is_getdemo = !strcmp(flow, "GetDemo") &&
                                  (starts(entry, "ShowGetDemoDialog") || starts(entry, "GetItem"));
                if (is_getdemo && !(local_chest_open_ns && plat_now_ns() - local_chest_open_ns < 4000000000ull)) {
                    char item[64];
                    if (lw_extract_getdemo_item(req, meta, item, sizeof item)) {
                        char flag[80];
                        snprintf(flag, sizeof flag, "IsGet_%s", item);
                        gdt_set_bool(c, flag, true);
                        pickup_win_show(c, item);
                        lw.getdemo_toasted++;
                        LOG("[coop] liveworld: non-blocking GetDemo toast for %s (%s/%s, #%u)\n",
                            item, flow, entry, lw.getdemo_toasted);
                        c->x[0] = 0;  // event declined — no world freeze, item already in pouch + toast shown
                        return;
                    }
                }
            }
        }
    }
    lw_evt_call_orig(c);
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
    if (!coop_net_on() || !code_matches() || !liveworld_menu_on()) {
        // Safety: if liveworld is disabled while a menu is open, ensure state stays coherent.
        lw.prev_life = 0;
        return;
    }
    uint32_t act = g_site.pause_state ? LD32(g_site.pause_state) : 0;
    uint32_t req = LD32(A_LW_PAUSE_REQ);
    uint32_t combined = act | req;

    // 1. Dynamic escalation guard: if a critical pause bit (~LW_UI_PAUSE_MASK: Save/Load, Applet, Ground load)
    // arrives while the world was kept live for a UI menu, enter native world pause immediately.
    if (lw.skipped_freeze && !lw.world_frozen && (combined & ~LW_UI_PAUSE_MASK)) {
        LOG("[coop] liveworld: critical pause bit (mask %x) arrived — engaging native world pause\n", combined);
        lw.world_frozen = true;
        lw.skipped_freeze = false;
        if (lw_enter_orig) {
            Cpu saved = *c;
            lw_enter_orig(c);
            *c = saved;
        }
    }

    // 2. Ensure shader time stays 1.0f while live-world is active.
    if (coop_liveworld_active()) lw_force_shader_time_one();

    // 3. Combat / death safety while a menu is open:
    // If Link takes damage or dies while full-screen PauseMenu/Map (bit 1 = 0x02) is open, auto-close it
    // so the player immediately regains control and never soft-locks on Game Over behind an open menu.
    uint64_t pinfo = player_info_ptr();
    int32_t life = (pinfo && local_in_world()) ? (int32_t)LD32(pinfo + 0x9c) : 0;
    uint64_t now = plat_now_ns();
    if (coop_liveworld_active() && pinfo && local_in_world() && liveworld_close_on_hit() && now > lw.close_cd_ns) {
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
    if (pinfo && local_in_world()) lw.prev_life = life;
    else lw.prev_life = 0;

    lw.last_mask = act;
}

static void liveworld_hooks_init(void) {
    if (!liveworld_on()) return;
    if ((lw_enter_orig = dispatch_lookup(A_LW_ENTER_PAUSE)) &&
        (lw_exit_orig = dispatch_lookup(A_LW_EXIT_PAUSE)) &&
        (lw_update_orig = dispatch_lookup(A_LW_PAUSE_UPDATE))) {
        hle_override(A_LW_ENTER_PAUSE, lw_enter_pause_wrap, "coop liveworld enterWorldPause");
        hle_override(A_LW_EXIT_PAUSE, lw_exit_pause_wrap, "coop liveworld exitWorldPause");
        hle_override(A_LW_PAUSE_UPDATE, lw_pause_update_wrap, "coop liveworld PauseMgr::update");
        LOG("[coop] liveworld: PauseMgr hooks installed (menu=%d close_on_hit=%d)\n",
            liveworld_menu_on(), liveworld_close_on_hit());
    } else {
        LOG("[coop] liveworld: PauseMgr symbols not found, menu live-world off\n");
    }
    if (liveworld_getdemo_on() && (lw_evt_call_orig = dispatch_lookup(A_EVT_CALL))) {
        hle_override(A_EVT_CALL, lw_evt_call_wrap, "coop liveworld GetDemo filter");
        LOG("[coop] liveworld: EventMgr::callEvent GetDemo toast hook installed\n");
    }
}
