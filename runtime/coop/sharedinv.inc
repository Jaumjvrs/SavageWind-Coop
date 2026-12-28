// Part of runtime/coop.c (included there, same translation unit):
// GitHub Issue #9 — Optional Shared Progression Stats & Optional Shared Inventory.
//
// Two host options in Options > Co-op (both OFF by default, propagated in CoopNamePacket.share_opts):
//   1. Shared progression (`g_settings.coop_share_prog`, off switch SAVAGEWIND_COOP_SHAREPROG=0):
//      - Heart container upgrades (MaxHartValue + live PlayerInfo+0xa0 / actor+0x848) and Stamina vessel
//        upgrades (StaminaMax / StaminaCurrentMax + live PlayerInfo+0xa8) broadcast to all players via
//        COOP_EV_SHAREDINV (COOP_SINV_PROG). When Shared inventory is off, Spirit Orb consumption (-4)
//        at a Goddess Statue is deducted from partners too to avoid double upgrades from shared orbs.
//      - Shrine clears (Clear_Dungeon*), shrine treasure (CompleteTreasure_Dungeon*), Sheikah Towers
//        (MapTower_* / Location_MapTower*), and Divine Beast clears (Clear_Remains*) share globally
//        regardless of distance or area (gate.inc `global_prog`).
//   2. Shared inventory (`g_settings.coop_share_inv`, off switch SAVAGEWIND_COOP_SHAREINV=0):
//      - Tracks local pouch deltas for stackable materials, roasted/frozen food, arrows, Spirit Orbs,
//        Korok Seeds, weapons/bows/shields (except Master Sword / Light Bow), and armor.
//      - Excludes cooked dishes (`Item_Cook_*`, which carry custom hearts/effects and use Give a dish)
//        and non-countable key items (Sheikah Slate, runes, paraglider, Champion abilities).
//      - Broadcasts signed deltas via COOP_EV_SHAREDINV (COOP_SINV_ITEM); incoming deltas queue while
//        paused / loading / spawn_hold and drain 250 ms after closing the menu.
//      - Anti-loop: updates sinv_prev, pouch_prev (world.inc), and drop_pouch (drops.inc) when applying
//        remote changes, and gate.inc skips EV_ITEM for items handled by sharedinv while shared_inv_on().

#define SINV_SETTLE_NS 250000000ull
#define SINV_Q_MAX 256
#define SINV_PROG_FLAGS_MAX 1600  // (+ shrine and tower map markers, SHARELOC; travel points, FARTRAVEL)
#define SINV_PACE_NS 50000000ull
#define SINV_PACE_BATCH 4
#define SINV_SNAP_COOLDOWN_NS 5000000000ull

static bool shared_prog_env_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(SHAREPROG);
    return on;
}
static bool shared_inv_env_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(SHAREINV);
    return on;
}
static bool sinv_livepause_on(void) {
    static int on = -1;
    return sw_on_c(SHAREINV_LIVEPAUSE, &on);
}
static bool shared_prog_on(void) {
    return shared_prog_env_on() && coop_net_share_prog() == 1;
}
// (#193, SHAREUPGRADES) Host option "Share heart & stamina upgrades" (sub-toggle of Shared progression; on by default).
// Backwards compatible: a guest with an older 0.7.1-0.7.8.2 host gets -1 and keeps upgrades shared.
static bool shared_upgrades_on(void) {
    static int on = -1;
    return shared_prog_on() && sw_on_c(SHAREUPGRADES, &on) && coop_net_share_upgrades() != 0;
}
static void sharedinv_upgrades_opt_ev(const void *data, int len) {
    if (len != 1 || coop_net_is_host()) return;
    uint8_t on = *(const uint8_t *)data;
    coop_net_set_host_share_upgrades(on ? 1 : 0);
}
static bool shared_inv_on(void) {
    return shared_inv_env_on() && coop_net_share_inv() == 1;
}
// (108) Share rupees (only meaningful with Shared inventory on; the host decides) and cooked dish sharing.
static bool shared_rupees_env_on(void) {
    static int on = -1;
    return sw_on_c(SHARERUPEES, &on);
}
static bool shared_dish_env_on(void) {
    static int on = -1;
    return sw_on_c(SHAREDISH, &on);
}
static bool shared_rupees_on(void) { return shared_rupees_env_on() && coop_net_share_rupees() == 1; }
static bool shared_dish_on(void) { return shared_dish_env_on() && shared_inv_on(); }

// (108) The session id of every player we share a world with (0 for the rest). A snapshot is sent again only when a
// player's session changes (a restart / reconnect) or sharing was switched on, never merely because they paused long
// enough for their state packets to go stale (that used to re-run the whole reconciliation every few seconds).
static bool sinv_peer_sessions(uint64_t sess[COOP_MAX_PLAYERS]) {
    bool changed = false;
    int me = coop_net_my_id();
    for (int p = 0; p < COOP_MAX_PLAYERS; p++) {
        if (p == me) continue;
        uint64_t s = coop_net_player_session(p);
        if (!s || sess[p] == s) continue;
        sess[p] = s;
        changed = true;
    }
    return changed;
}

// (108, live pause) The pause inventory screen, when it is safe to rebuild its grids after a pouch change: the game is
// in its PauseMenuScreen, the Inventory tab is showing, nothing is scrolling, no item is carried in the hands and no
// modal window (item action menu, recipe card, confirmation...) is open on top.
#define SINV_PAUSE_SLOT     0x2eu
#define SINV_PAUSE_VT       0x7001cf9ad8ull
#define SINV_A_PAGES        0x7000e3add8ull  // total pages and category ranges from the pouch
#define SINV_A_GRIDS        0x7000e3af74ull  // rebuild the visible item grids
#define SINV_A_TABS         0x7000e3b20cull  // category header tabs (page)
#define SINV_A_DOTS         0x7000e3b550ull  // page dots
#define SINV_A_GRIDBTN      0x7000dc7248ull  // the grid's selected button id
#define SINV_A_ITEM         0x7000d992acull  // (pouch mgr, page, index) -> the pouch record
#define SINV_A_INFO         0x7000e33fe4ull  // PauseMenuInfo_00: show that item
static uint64_t sinv_pause_screens(uint64_t *mgr_out, uint64_t *arr_out) {
    uint64_t g = LD64(A_UI_SCREENS);
    if (!in_guest(g)) return 0;
    uint64_t mgr = LD64(g);
    if (!in_guest(mgr) || LD32(mgr + 0x28) <= SINV_PAUSE_SLOT || !in_guest(mgr + 0x30)) return 0;
    uint64_t arr = LD64(mgr + 0x30);
    if (!in_guest(arr)) return 0;
    uint64_t scr = LD64(arr + 8ull * SINV_PAUSE_SLOT);
    if (!in_guest(scr) || LD64(scr) != SINV_PAUSE_VT) return 0;
    if (mgr_out) *mgr_out = mgr;
    if (arr_out) *arr_out = arr;
    return scr;
}
static bool sinv_livepause_ready(uint64_t *scr_out) {
    uint64_t mgr = 0, arr = 0, scr = sinv_pause_screens(&mgr, &arr);
    if (!scr) return false;
    if (LD8(scr + 0xfe) != 2) return false;                                       // open & active
    if (LD32(scr + 0x3a48) != 0) return false;                                    // Inventory tab
    if (LD16(scr + 0x3678) != 0 || LD32(scr + 0x3660) != LD32(scr + 0x365c)) return false;  // scrolling
    if (LD8(scr + 0x3679) != 0) return false;                                     // an item carried in the hands
    uint32_t count = LD32(mgr + 0x28);
    for (uint32_t s = 0x30; s <= 0x3a && s < count; s++) {                        // a modal on top
        uint64_t m = LD64(arr + 8ull * s);
        if (in_guest(m) && LD8(m + 0xfe) == 2) return false;
    }
    if (scr_out) *scr_out = scr;
    return true;
}
static uint64_t sinv_call(Cpu *c, uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2) {
    Cpu saved = *c;
    c->x[0] = a0, c->x[1] = a1, c->x[2] = a2;
    guest_call(c, fn);
    uint64_t r = c->x[0];
    *c = saved;
    return r;
}
// The verified 5-step PauseMenuScreen refresh after the pouch changed while its inventory page is open.
static void sinv_livepause_refresh(Cpu *c, uint64_t scr) {
    uint64_t mgr = 0, arr = 0;
    (void)sinv_pause_screens(&mgr, &arr);
    if (!scr || !in_guest(arr)) return;
    sinv_call(c, SINV_A_PAGES, scr, 0, 0);
    int total = (int)LD32(scr + 0x363c);
    if (total < 1) total = 1;
    int cur = (int)LD32(scr + 0x365c), tgt = (int)LD32(scr + 0x3660);
    if (cur < 0 || cur >= total) cur = 0;
    if (tgt < 0 || tgt >= total) tgt = 0;
    ST32(scr + 0x365c, (uint32_t)cur), ST32(scr + 0x3660, (uint32_t)tgt);
    sinv_call(c, SINV_A_GRIDS, scr, 0, 0);
    sinv_call(c, SINV_A_TABS, scr, (uint32_t)cur, 0);
    sinv_call(c, SINV_A_DOTS, scr, 0, 0);
    int slot = (int)LD8(scr + 0x3a30);
    if (slot < 0 || slot > 2) slot = 0;
    uint64_t pg = LD64(scr + 0x3a18 + 8ull * (uint64_t)slot);
    uint32_t btn = LD32(scr + 0x3650);
    int idx = in_guest(pg) ? (int32_t)sinv_call(c, SINV_A_GRIDBTN, pg, btn, 0) : -1;
    uint64_t pmgr = LD64(A_POUCH_MGR), it = 0;
    if (idx >= 0 && in_guest(pmgr))
        it = sinv_call(c, SINV_A_ITEM, pmgr, (uint32_t)cur, (uint32_t)idx);
    ST64(scr + 0x3648, it);
    uint64_t info = LD64(arr + 8ull * 0x2f);
    if (in_guest(info) && LD8(info + 0xfe) == 2) sinv_call(c, SINV_A_INFO, info, it, 1);
}

// (108) Cooked dishes in the shared pouch: a multiset diff, like the materials above. dishgive.inc calls
// sharedinv_dish_resync() after a manual "Give a dish", so that transfer is never applied twice.
static int sinv_dish_read(CoopDish *out) {
    uint64_t mgr = LD64(A_POUCH_MGR);
    if (!in_guest(mgr)) return -1;
    int n = dish_scan(mgr, NULL, NULL);
    if (n < 0) return -1;
    if (n > COOP_DISH_MAX) n = COOP_DISH_MAX;
    for (int i = 0; i < n; i++) out[i] = dish_list[i];
    return n;
}
static void sinv_dish_send(uint8_t kind, const CoopDish *d, uint8_t count) {
    CoopSharedDish sd = {0};
    sd.kind = kind, sd.count = count, sd.dish = *d;
    if (!coop_shared_dish_ok(&sd)) return;
    bool ok = coop_net_send_event(COOP_EV_SHAREDINV_DISH, &sd, sizeof sd);
    LOG("[coop] sharedinv: dish %s %s x%d: %s\n", kind == COOP_SDISH_ADD ? "add" : kind == COOP_SDISH_REMOVE ? "remove" : "floor",
        d->name, (int)count, ok ? "sent" : "not sent");
}

// (108) rupees: the game's own CurrentRupee setter (0x7000d36080(value, 0) sets the flag and updates the HUD), with
// the two GameDataMgr buffers written directly as the fallback (the game's own cheat does the same: runtime/rupees.c)
bool game_data_s32_values(uint32_t hash, uint64_t values[2]);  // services/test_warp.c
#define SINV_RUPEE_HASH 0x23149bf8u  // crc32("CurrentRupee")
// (2026-12-02, RUPEEFIX; online session 12-01: rupees ran away to 999,999) game_data_s32_values() returns the
// VALUE addresses (proxy + 0x10, primary + 0x18: runtime/rupees.c pokes them as is), but the fallback below added
// + 0x18 again, writing the target into the next flag objects - and the setter's own pending write only shows in
// the read buffer a frame later, so the fallback ran on every apply. After an applied partner change our wallet
// came out higher than the target a frame later; that excess was taken for a local gain and sent back (host log
// 669-734: each "rupees delta" followed by "local rupees +<before>"), doubling both wallets until the cap.
// Now: the correct addresses, reads from the newest (pending) buffer, and an apply that first sends any local change
// not yet sent and then moves the baseline to the applied value in one step. SAVAGEWIND_COOP_RUPEEFIX=0: old code.
static bool sinv_rupeefix_on(void) {
    static int on = -1;
    return sw_on_c(RUPEEFIX, &on);
}
// Our wallet now: the read (current) buffer, the value the HUD and the game use
// (the value addresses, cached: the flag search walks every s32 flag; checked each use - proxy+8 -> primary whose
// +0x1c is the name hash - and searched again after a load replaced them)
static bool sinv_rupee_addrs(uint64_t v[2]) {
    static uint64_t cv[2];
    if (cv[0] && in_guest(cv[0] - 0x10) && in_guest(cv[1] - 0x18) && LD64(cv[0] - 0x10 + 8) == cv[1] - 0x18 &&
        LD32(cv[1] - 0x18 + 0x1c) == SINV_RUPEE_HASH) {
        v[0] = cv[0], v[1] = cv[1];
        return true;
    }
    cv[0] = cv[1] = 0;
    if (!game_data_s32_values(SINV_RUPEE_HASH, cv) || !in_guest(cv[0]) || !in_guest(cv[1])) {
        cv[0] = cv[1] = 0;
        return false;
    }
    v[0] = cv[0], v[1] = cv[1];
    return true;
}
static bool sinv_rupee_now(int32_t *out) {
    if (sinv_rupeefix_on()) {
        uint64_t v[2];
        if (sinv_rupee_addrs(v)) {
            int32_t p = (int32_t)LD32(v[1]);
            if (p >= 0 && p <= 999999) {
                *out = p;
                return true;
            }
        }
    }
    return gdt_get_s32("CurrentRupee", out);
}
static bool sinv_rupee_set(Cpu *c, int32_t target, int32_t *after) {
    if (target < 0) target = 0;
    if (target > 999999) target = 999999;
    if (sinv_rupeefix_on()) {
        // Both buffers written directly, as the Infinite rupees cheat does (runtime/rupees.c). NOT 0x7000d36080:
        // measured 2026-12-02 with sharing off, a call with T left the wallet at (read value + T) a frame later
        // (500 -> "600" -> 1200, 1200 -> 2420, 2420 -> 4860): it behaves as an add, which is what doubled the
        // session's wallets (234 + 370 = 604, host log 669-675).
        // (RUPEESAVE, GitHub #131 follow-up, 2026-12-18) A wallet written only to memory was lost at the next save +
        // load (as STAMSAVE found for stamina): the game's own s32 setter first, so the save sees the change, then the
        // two buffers as before (the game reads them at once). SAVAGEWIND_COOP_RUPEESAVE=0: memory writes only.
        static int rs_on = -1;
        if (sw_on_c(RUPEESAVE, &rs_on)) gdt_set_s32(c, "CurrentRupee", target);
        uint64_t v[2];
        if (sinv_rupee_addrs(v)) {
            ST32(v[0], (uint32_t)target);  // pending
            ST32(v[1], (uint32_t)target);  // current
        } else {
            gdt_set_s32(c, "CurrentRupee", target);
        }
        int32_t now = -1;
        sinv_rupee_now(&now);
        if (after) *after = now;
        return now == target;
    }
    Cpu saved = *c;
    c->x[0] = (uint64_t)(uint32_t)target, c->x[1] = 0, c->x[2] = 0;
    guest_call(c, 0x7000d36080ull);
    *c = saved;
    int32_t now = 0;
    if (gdt_get_s32("CurrentRupee", &now) && now == target) {
        if (after) *after = now;
        return true;
    }
    uint64_t v[2];
    if (game_data_s32_values(SINV_RUPEE_HASH, v)) {
        ST32(v[0] + 0x18, (uint32_t)target);  // pending
        ST32(v[1] + 0x18, (uint32_t)target);  // current
        if (after) *after = target;
        return true;
    }
    if (after) *after = now;
    return now == target;
}
static void sinv_rupee_to(Cpu *c, int32_t target) {
    if (target < 0) target = 0;
    if (target > 999999) target = 999999;
    int32_t before = 0;
    if (!sinv_rupee_now(&before) || before == target) return;
    sinv_rupee_set(c, target, NULL);
}

// (108, SHAREDISH) cooked dishes: how many copies of `d` a list holds / our pouch holds
static int sinv_dish_count(const CoopDish *list, int n, const CoopDish *d) {
    int c = 0;
    for (int i = 0; i < n; i++)
        if (dish_same(&list[i], d)) c++;
    return c;
}
static int sinv_dish_pouch_count(const CoopDish *d) {
    CoopDish cur[COOP_DISH_MAX];
    int n = sinv_dish_read(cur);
    return n < 0 ? 0 : sinv_dish_count(cur, n, d);
}

static bool sharedinv_handles_name(const char *name) {
    if (!name || !name[0]) return false;
    if (!strncmp(name, "Item_Cook_", 10)) return false;
    if (!strcmp(name, "Weapon_Bow_071") || !strcmp(name, "Weapon_Sword_070")) return false;
    if (!strncmp(name, "Item_", 5) || !strncmp(name, "Animal_Insect_", 14) || !strcmp(name, "BeeHome")) return true;
    if (strstr(name, "Arrow") != NULL) return true;
    if (!strcmp(name, "Obj_DungeonClearSeal") || !strcmp(name, "Obj_KorokNuts")) return true;
    if (!strncmp(name, "Weapon_", 7) || !strncmp(name, "Armor_", 6)) return true;
    return false;
}

// GameDataMgr f32 helpers (mirrors runtime/services/test_warp.c flag_array for type_offset 0x20).
static bool sinv_gdt_get_f32(const char *name, float *out) {
    uint64_t mgr = LD64(A_GDT_MGR), tp = in_guest(mgr) ? LD64(mgr + 0xc00) : 0;
    if (!in_guest(tp)) return false;
    uint32_t count = LD32(tp + 0x28), crc = crc_of(name);
    uint64_t ptrs = LD64(tp + 0x30);
    for (uint32_t i = 0; i < count && i < 20000 && in_guest(ptrs); i++) {
        uint64_t f = LD64(ptrs + 8ull * i);
        if (in_guest(f) && LD32(f + 0x1c) == crc) {
            *out = LDF32(f + 0x18);
            return isfinite(*out);
        }
    }
    return false;
}

static bool sinv_gdt_set_f32(const char *name, float val) {
    uint64_t mgr = LD64(A_GDT_MGR);
    if (!in_guest(mgr)) return false;
    uint64_t p0_slot = LD64(mgr + 0xbd8), p1_slot = LD64(mgr + 0xbe0);
    uint64_t tp_pend = in_guest(p0_slot) ? LD64(p0_slot) : 0;
    uint64_t tp_cur = in_guest(p1_slot) ? LD64(p1_slot) : LD64(mgr + 0xc00);
    if (!in_guest(tp_cur)) return false;
    uint32_t count = LD32(tp_cur + 0x28), crc = crc_of(name);
    uint64_t ptrs = LD64(tp_cur + 0x30);
    uint32_t count_p = in_guest(tp_pend) ? LD32(tp_pend + 0x28) : 0;
    uint64_t ptrs_p = in_guest(tp_pend) ? LD64(tp_pend + 0x30) : 0;
    for (uint32_t i = 0; i < count && i < 20000 && in_guest(ptrs); i++) {
        uint64_t primary = LD64(ptrs + 8ull * i);
        if (!in_guest(primary) || LD32(primary + 0x1c) != crc) continue;
        STF(primary + 0x18, val);
        if (i < count_p && in_guest(ptrs_p)) {
            uint64_t proxy = LD64(ptrs_p + 8ull * i);
            if (in_guest(proxy) && LD64(proxy + 8) == primary) STF(proxy + 0x10, val);
        }
        return true;
    }
    return false;
}

static struct {
    struct PouchCount prev[POUCH_MAX];
    int prev_n;
    bool inv_was_on;

    int32_t prev_life;   // quarter hearts (12..120), 0 = no baseline
    int32_t prev_stam;   // 1000..3000, 0 = no baseline
    int32_t prev_orbs;   // Obj_DungeonClearSeal count, -1 = unknown
    int32_t orb_drop;    // (STATUEORBS) orbs lost while max hearts/stamina stayed the same, not yet sent
    uint64_t orb_drop_ns;
    bool prog_was_on;

    int32_t prev_pouch[3];  // (POUCHSHARE) weapon / bow / shield slots, 0 = no baseline
    int32_t prev_seeds;     // (POUCHSHARE) Obj_KorokNuts count, -1 = unknown
    int32_t seed_drop;      // (POUCHSHARE) seeds lost while the slots stayed the same (Hestu takes them first)
    uint64_t seed_drop_ns;

    int32_t prev_rupees;   // (108) CurrentRupee snapshot, -1 = unknown
    bool rupees_was_on;
    uint64_t inv_peer_sess[COOP_MAX_PLAYERS], prog_peer_sess[COOP_MAX_PLAYERS], rupee_peer_sess[COOP_MAX_PLAYERS];
    CoopDish dish_base[COOP_DISH_MAX];  // (108, SHAREDISH) our cooked dishes as last seen
    int dish_base_n;
    bool dish_base_have;
    uint64_t dish_peer_sess[COOP_MAX_PLAYERS];
    CoopSharedDish dish_q[32];  // (108) incoming dish add/remove/floor, applied on the game thread
    int dish_q_n;

    CoopSharedInv in_q[SINV_Q_MAX];
    int in_n;
    uint64_t calm_ns;

    // Initial reconciliation state (protocol 107)
    struct PouchCount snap[POUCH_MAX];
    int snap_n, snap_pos;
    bool send_korok_count;
    char prog_flags[SINV_PROG_FLAGS_MAX][64];
    int prog_flag_n, prog_flag_pos;
    bool send_prog_stats, want_inv_snap, want_prog_snap, want_prog_snap_req;
    uint8_t send_sync_req;
    uint64_t last_inv_snap_ns, last_prog_snap_ns, pace_ns, load_orb_until_ns;

    // Dev command queue (game thread)
    volatile int dev_op;  // 1=add, 2=sub, 3=hearts, 4=stamina, 5=korok, 6=safetest
    char dev_name[48];
    int32_t dev_val;
} sinv;

static void sharedinv_dish_resync(void) {
    int n = sinv_dish_read(sinv.dish_base);
    if (n < 0) return;
    sinv.dish_base_n = n, sinv.dish_base_have = true;
}
static void sinv_dish_poll(bool send) {
    CoopDish cur[COOP_DISH_MAX];
    int cn = sinv_dish_read(cur);
    if (cn < 0) return;
    if (!sinv.dish_base_have) {
        memcpy(sinv.dish_base, cur, sizeof *cur * (size_t)cn);
        sinv.dish_base_n = cn, sinv.dish_base_have = true;
        LOG("[coop] sharedinv: dish baseline taken (%d cooked dishes)\n", cn);
        return;
    }
    if (!send) {
        memcpy(sinv.dish_base, cur, sizeof *cur * (size_t)cn);
        sinv.dish_base_n = cn;
        return;
    }
    bool used[COOP_DISH_MAX] = {false};
    for (int i = 0; i < cn; i++) {  // a copy we did not have: added (cooked / received)
        int j = 0;
        while (j < sinv.dish_base_n && (used[j] || !dish_same(&cur[i], &sinv.dish_base[j]))) j++;
        if (j < sinv.dish_base_n) used[j] = true;
        else sinv_dish_send(COOP_SDISH_ADD, &cur[i], 1);
    }
    for (int j = 0; j < sinv.dish_base_n; j++)  // a copy that is gone: eaten / dropped / given
        if (!used[j]) sinv_dish_send(COOP_SDISH_REMOVE, &sinv.dish_base[j], 1);
    memcpy(sinv.dish_base, cur, sizeof *cur * (size_t)cn);
    sinv.dish_base_n = cn;
}
static void sharedinv_dish_ev(const uint8_t *data, int len, int origin) {
    (void)origin;
    // (the host only sends these while its Shared inventory is on; the guest may not have heard the setting yet when
    // the initial list arrives, so only the local off switch is checked here)
    if (len != (int)sizeof(CoopSharedDish) || !shared_dish_env_on()) return;
    CoopSharedDish e;
    memcpy(&e, data, sizeof e);
    if (!coop_shared_dish_ok(&e)) {
        LOG("[coop] sharedinv: bad dish event dropped\n");
        return;
    }
    if (sinv.dish_q_n >= (int)(sizeof sinv.dish_q / sizeof sinv.dish_q[0])) return;
    sinv.dish_q[sinv.dish_q_n++] = e;
}
static void sinv_dish_drain(Cpu *c) {
    if (!sinv.dish_q_n) return;
    if (!local_in_world() || spawn_hold()) return;
    uint64_t scr = 0;
    bool paused = local_paused();
    if (paused && (!sinv_livepause_on() || !sinv_livepause_ready(&scr))) return;
    uint64_t mgr = LD64(A_POUCH_MGR);
    if (!in_guest(mgr)) return;
    bool changed = false;
    for (int i = 0; i < sinv.dish_q_n; i++) {
        const CoopSharedDish *e = &sinv.dish_q[i];
        if (e->kind == COOP_SDISH_ADD) {
            int ok = 0, n = e->count ? e->count : 1;
            for (int k = 0; k < n; k++)
                if (dish_add(c, mgr, &e->dish)) ok++;
            changed |= ok > 0;
            LOG("[coop] sharedinv: dish add %s x%d: %d added\n", e->dish.name, n, ok);
        } else if (e->kind == COOP_SDISH_REMOVE) {
            int ok = 0, n = e->count ? e->count : 1;
            for (int k = 0; k < n; k++)
                if (dish_remove(c, mgr, &e->dish)) ok++;
            changed |= ok > 0;
            LOG("[coop] sharedinv: dish remove %s x%d: %d removed\n", e->dish.name, n, ok);
        } else {  // floor: at least `count` copies (the owner's initial list)
            int want = e->count ? e->count : 1, have = sinv_dish_pouch_count(&e->dish), ok = 0;
            for (int k = have; k < want; k++)
                if (dish_add(c, mgr, &e->dish)) ok++;
            changed |= ok > 0;
            LOG("[coop] sharedinv: dish floor %s %d (had %d): %d added\n", e->dish.name, want, have, ok);
        }
    }
    sinv.dish_q_n = 0;
    if (changed) {
        sharedinv_dish_resync();
        if (paused) sinv_livepause_refresh(c, scr);
    }
}

static void sinv_set_baseline_count(struct PouchCount *arr, int *n, int cap, const char *name, int32_t count) {
    if (*n < 0) return;
    int k = 0;
    while (k < *n && strcmp(arr[k].name, name)) k++;
    if (count <= 0) {
        if (k < *n) arr[k] = arr[--(*n)];
        return;
    }
    if (k == *n) {
        if (*n >= cap) return;
        snprintf(arr[k].name, sizeof arr[k].name, "%s", name);
        (*n)++;
    }
    arr[k].count = count;
}

static void sharedinv_note_applied(const char *name, int32_t delta) {
    if (sinv.prev_n < 0 || !sharedinv_handles_name(name)) return;
    int k = 0;
    while (k < sinv.prev_n && strcmp(sinv.prev[k].name, name)) k++;
    int32_t cur = k < sinv.prev_n ? sinv.prev[k].count : 0;
    int32_t next = cur + delta;
    if (next < 0) next = 0;
    sinv_set_baseline_count(sinv.prev, &sinv.prev_n, POUCH_MAX, name, next);
}

static void sinv_sync_other_baselines(const char *name, int32_t now_has) {
    sinv_set_baseline_count(sinv.prev, &sinv.prev_n, POUCH_MAX, name, now_has);
    sinv_set_baseline_count(pouch_prev, &pouch_prev_n, POUCH_MAX, name, now_has);
    for (int j = 0; j < drop_pouch_n; j++)
        if (!strcmp(drop_pouch[j].name, name)) drop_pouch[j].count = now_has;
    wb_sync(name);
}

// Safely remove `count` of `name` from PauseMenuDataMgr using the game's own lock/recycle/rebuild/save APIs.
// Must run on the game thread while !local_paused(). Returns number actually removed.
static int32_t sinv_pouch_remove(Cpu *c, const char *name, int32_t count) {
    if (count <= 0 || !name || !name[0]) return 0;
    uint64_t mgr = LD64(A_POUCH_MGR);
    if (!in_guest(mgr)) return 0;
    int32_t had = pouch_count_of(name);
    if (had <= 0) return 0;

    bool is_equip = !strncmp(name, "Weapon_", 7) || !strncmp(name, "Armor_", 6);
    if (is_equip) {
        int32_t rem = count;
        while (rem > 0) {
            int32_t before = pouch_count_of(name);
            if (before <= 0) break;
            uint64_t s = world_safestring(name);
            if (!s) break;
            Cpu saved = *c;
            c->x[0] = mgr;
            c->x[1] = s;
            guest_call(c, A_POUCH_REMOVE1);
            *c = saved;
            int32_t after = pouch_count_of(name);
            if (after >= before && !strncmp(name, "Weapon_", 7)) {
                s = world_safestring(name);
                if (!s) break;
                saved = *c;
                c->x[0] = s;
                guest_call(c, A_POUCH_REMOVE_EQUIPPED);
                *c = saved;
                after = pouch_count_of(name);
            }
            if (after >= before) break;
            rem -= (before - after);
        }
        int32_t now_has = pouch_count_of(name);
        return had > now_has ? had - now_has : 0;
    }

    // Stackable item (Materials, Arrows, Roasted/Frozen Food, Spirit Orbs, Korok Seeds):
    // decrement under PauseMenuDataMgr mutex and rebuild/reindex/save (exact sequence of FUN_7100d93320).
    int32_t rem = count;
    int guard = 0;
    while (rem > 0 && guard++ < 16) {
        dish_call(c, A_DISH_LOCK, mgr + 0x28, 0);
        uint64_t head = mgr + 0x68;
        int32_t list_off = (int32_t)LD32(head + 0x14);
        uint64_t node = LD64(head + 8);
        uint64_t found_un = 0, found_eq = 0;
        for (int step = 0; step < 1000 && in_guest(node) && node != head; step++, node = LD64(node + 8)) {
            uint64_t item = node - list_off;
            uint64_t np = in_guest(item) ? LD64(item + 0x30) : 0;
            if (!in_guest(np) || strcmp((const char *)(uintptr_t)np, name)) continue;
            if (LD8(item + 0x24) == 0) { found_un = item; break; }
            if (!found_eq) found_eq = item;
        }
        uint64_t target = found_un ? found_un : found_eq;
        if (!target) {
            dish_call(c, A_DISH_UNLOCK, mgr + 0x28, 0);
            break;
        }
        int32_t val = (int32_t)LD32(target + 0x20);
        bool eq = LD8(target + 0x24) != 0;
        if (val > rem) {
            ST32(target + 0x20, (uint32_t)(val - rem));
            dish_call(c, A_DISH_REBUILD, mgr, head);
            dish_call(c, A_DISH_REINDEX, mgr, 0);
            dish_call(c, A_DISH_SAVE, mgr, head);
            dish_call(c, A_DISH_UNLOCK, mgr + 0x28, 0);
            rem = 0;
            break;
        }
        if (eq) {
            // Equipped arrow stack reaching 0: unlock and use game's equipped removal helper so bow/arrow state stays valid.
            dish_call(c, A_DISH_UNLOCK, mgr + 0x28, 0);
            uint64_t s = world_safestring(name);
            if (!s) break;
            int32_t before = pouch_count_of(name);
            Cpu saved = *c;
            c->x[0] = s;
            guest_call(c, A_POUCH_REMOVE_EQUIPPED);
            *c = saved;
            int32_t after = pouch_count_of(name);
            if (after >= before) break;
            rem -= (before - after);
        } else {
            dish_recycle(c, mgr, target);
            dish_call(c, A_DISH_UNLOCK, mgr + 0x28, 0);
            rem -= val > 0 ? val : 1;
        }
    }
    int32_t now_has = pouch_count_of(name);
    return had > now_has ? had - now_has : 0;
}

// The entry the game just made for one new `name`: its durability right. The new one is known by the durability the add
// function gives (base + bonus, summed as they are); another with the same bonus and durability is as good.
static void wb_life_fix(Cpu *c, const char *name, const struct WBonus *b) {
    int base = items_base_durability(name);
    uint64_t mgr = LD64(A_POUCH_MGR), found = 0;
    int32_t extra = b->kind & 2 ? b->value : 0, made = base * 100 + extra;
    int32_t want = b->life > 0 ? b->life : (base + extra) * 100;
    if (!wb_life_on() || base <= 0 || base > 100000 || extra > 100000 || want == made || !strcmp(name, "Weapon_Sword_070") || !in_guest(mgr)) return;
    dish_call(c, A_DISH_LOCK, mgr + 0x28, 0);
    uint64_t head = mgr + 0x68, node = LD64(head + 8);
    for (int step = 0; step < 1000 && in_guest(node) && node != head; step++, node = LD64(node + 8)) {
        uint64_t item = node - 8, np = LD64(item + 0x30);
        if (!in_guest(np) || strcmp((const char *)(uintptr_t)np, name) || (int32_t)LD32(item + 0x20) != made) continue;
        struct WBonus have = wb_item_get(item, name);
        if (!wb_same(&have, b)) continue;
        found = item;
        if (!LD8(item + 0x24)) break;  // (a new one is not in use)
    }
    if (found) {
        ST32(found + 0x20, (uint32_t)want);
        dish_call(c, A_DISH_SAVE, mgr, mgr + 0x68);
    }
    dish_call(c, A_DISH_UNLOCK, mgr + 0x28, 0);
    LOG("[coop] bonus: %s durability %d -> %d%s%s\n", name, made, want, b->life > 0 ? "" : " (full)", found ? "" : ": its entry was not found");
}

static int32_t sinv_pouch_add(Cpu *c, const char *name, int32_t count, const struct WBonus *b, int bn) {
    if (count <= 0 || !name || !name[0]) return 0;
    int32_t had = pouch_count_of(name);
    wb_pouch_add(c, name, count, b, bn);
    int32_t now_has = pouch_count_of(name);
    return now_has > had ? now_has - had : 0;
}

// (BEASTHEART, world.inc) The partner's hearts just rose without a payment while both of us are in the same Divine Beast:
// they took the boss's heart container. Despawn our copy before it can be taken a second time.
static void beast_heart_taken(Cpu *c) {
    CoopState rs;
    double age;
    char area[96];
    if (beast_here() < 0 || !coop_net_get_remote(&rs, &age) || rs.area != local_area(area, sizeof area)) return;
    for (int i = 0; i < 4; i++) {
        struct HashHit hit = {beast_heart_hash(beast_hearts[i]), 0};
        walk_actors(c, beast_heart_name, find_hashid, &hit);
        if (!hit.a || gdt_get_bool(beast_hearts[i]) != 0) continue;
        gdt_set_bool(c, beast_hearts[i], true);
        applied[applied_next].crc = crc_of(beast_hearts[i]), applied[applied_next].at_ns = plat_now_ns();
        applied_next = (applied_next + 1) % 64;
        bool gone = despawn_now(c, hit.a, ACTOR_DELETE_REASON);
        LOG("[coop] beast: the other player took the boss's heart container: our copy %s\n", gone ? "removed" : "could NOT be removed");
        return;
    }
}

// (WEAPONBONUS) One `name` weapon with exactly this bonus (NULL: a plain one) out of our pouch.
static bool sinv_remove_bonus(Cpu *c, const char *name, const struct WBonus *b) {
    struct WBonus want = b ? *b : (struct WBonus){0, 0, 0};
    uint64_t mgr = LD64(A_POUCH_MGR), found = 0;
    if (!in_guest(mgr)) return false;
    bool eq = true;
    int64_t best = INT64_MAX;
    dish_call(c, A_DISH_LOCK, mgr + 0x28, 0);
    uint64_t head = mgr + 0x68, node = LD64(head + 8);
    for (int step = 0; step < 1000 && in_guest(node) && node != head; step++, node = LD64(node + 8)) {
        uint64_t item = node - 8, np = LD64(item + 0x30);
        if (!in_guest(np) || strcmp((const char *)(uintptr_t)np, name)) continue;
        struct WBonus have = wb_item_get(item, name);
        if (!wb_same(&have, &want)) continue;
        bool in_use = LD8(item + 0x24) != 0;
        int64_t off = want.life && have.life ? llabs((long long)have.life - want.life) : 0;
        if (found && (in_use > eq || (in_use == eq && off >= best))) continue;
        found = item, eq = in_use, best = off;  // (not the one in use if there is another; the nearest durability)
    }
    if (found && !eq) dish_recycle(c, mgr, found);
    dish_call(c, A_DISH_UNLOCK, mgr + 0x28, 0);
    if (!found) return false;
    if (eq) {  // (in use here: the game's own removal of the equipped one)
        uint64_t s = world_safestring(name);
        int32_t before = pouch_count_of(name);
        if (!s) return false;
        Cpu saved = *c;
        c->x[0] = s;
        guest_call(c, A_POUCH_REMOVE_EQUIPPED);
        *c = saved;
        if (pouch_count_of(name) >= before) return false;
    }
    LOG("[coop] bonus: took out %s with bonus %08x amount %d%s\n", name, want.kind, (int)want.value, eq ? " (equipped)" : "");
    return true;
}
// `count` of `name` out of our pouch: first the ones with these bonuses, then plain ones, then whatever is there.
static void sinv_pouch_remove_bonus(Cpu *c, const char *name, int32_t count, const struct WBonus *b, int bn) {
    if (wb_on() && wb_weapon(name)) {
        int32_t plain = count - bn;
        for (int i = 0; i < bn && count > 0; i++)
            if (sinv_remove_bonus(c, name, &b[i])) count--;
        for (; plain > 0 && sinv_remove_bonus(c, name, NULL); plain--) count--;
    }
    if (count > 0) sinv_pouch_remove(c, name, count);
}

static bool sinv_apply_hearts(Cpu *c, int32_t new_max_life) {
    if (new_max_life < 12 || new_max_life > 120 || (new_max_life % 4) != 0) return false;
    int32_t old_max = 0;
    gdt_get_s32("MaxHartValue", &old_max);
    bool ok = gdt_set_s32(c, "MaxHartValue", new_max_life);
    uint64_t pinfo = player_info_ptr(), pa = pinfo ? LD64(pinfo + 0x60) : 0;
    if (in_guest(pinfo)) STF(pinfo + HUD_PI_LIFE_MAX, (float)new_max_life);
    if (in_guest(pa)) {
        int32_t cur = (int32_t)LD32(pa + HUD_LIFE);
        int32_t next_cur = new_max_life > old_max ? new_max_life : (cur > new_max_life ? new_max_life : cur);
        if (next_cur != cur) {
            ST32(pa + HUD_LIFE, (uint32_t)next_cur);
            gdt_set_s32(c, "CurrentHart", next_cur);
        }
    }
    return ok;
}

// (STAMSAVE, GitHub #118 bug 1, 2026-12-13) The game's GameDataMgr setF32 helper (0x7000d3b504, the f32 twin of
// A_GDT_SET_S32_EX: s0 = value, x0 = mgr + 0xbb0, x1 = name, x2 = x3 = 1). The partner's stamina vessel was written
// to the flag's memory directly and was lost at the next save + reload (hearts, set through the game, were kept).
#define A_GDT_SET_F32_EX 0x7000d3b504ull
static bool gdt_set_f32_game(Cpu *c, const char *name, float val) {
    uint64_t mgr = LD64(A_GDT_MGR), s = world_safestring(name);
    if (!in_guest(mgr) || !s) return false;
    Cpu saved = *c;
    memset(&c->v[0], 0, 16);
    memcpy(&c->v[0], &val, 4);
    c->x[0] = mgr + 0xbb0;
    c->x[1] = s;
    c->x[2] = 1;
    c->x[3] = 1;
    guest_call(c, A_GDT_SET_F32_EX);
    bool ok = (c->x[0] & 1) != 0;
    *c = saved;
    return ok;
}
static bool sinv_set_stam_flag(Cpu *c, const char *name, float val) {
    static int on = -1;
    bool game = sw_on_c(STAMSAVE, &on) && gdt_set_f32_game(c, name, val);
    bool raw = sinv_gdt_set_f32(name, val);  // (also the copies the game reads at once, as before)
    return game || raw;
}
static bool sinv_apply_stamina(Cpu *c, int32_t new_max_stam) {
    if (new_max_stam < 1000 || new_max_stam > 3000 || (new_max_stam % 200) != 0) return false;
    float old_max = 0.0f;
    sinv_gdt_get_f32("StaminaMax", &old_max);
    bool ok1 = sinv_set_stam_flag(c, "StaminaMax", (float)new_max_stam);
    bool ok2 = sinv_set_stam_flag(c, "StaminaCurrentMax", (float)new_max_stam);
    uint64_t pinfo = player_info_ptr();
    if (in_guest(pinfo)) {
        STF(pinfo + HUD_PI_STAMINA_MAX, (float)new_max_stam);
        float cur = LDF32(pinfo + HUD_PI_STAMINA);
        if ((float)new_max_stam > old_max || cur > (float)new_max_stam)
            STF(pinfo + HUD_PI_STAMINA, (float)new_max_stam);
    }
    return ok1 || ok2;
}

// (POUCHSHARE, GitHub #97: "Hestu's pouch slot upgrades do not sync": the seeds were shared, the slots not) The pouch
// sizes (Hestu's weapon / bow / shield slots) are Shared progression like hearts and stamina: a rise is sent, the
// receiver raises its own to it (never lowers), and a new partner gets ours with the other progression. With Shared
// inventory off, the partner also pays the Korok Seeds (as Goddess Statue orbs, STATUEORBS). SAVAGEWIND_COOP_POUCHSHARE=0: off.
static const char *const sinv_pouch_flag[3] = {"WeaponPorchStockNum", "BowPorchStockNum", "ShieldPorchStockNum"};
static const int32_t sinv_pouch_lo[3] = {8, 5, 4}, sinv_pouch_hi[3] = {20, 14, 20};
static bool sinv_pouch_on(void) {
    static int on = -1;
    return sw_on_c(POUCHSHARE, &on) && shared_prog_on();
}
// (as bought from Hestu: the weapon slot that comes with our own Master Sword is not in it, SWORDOWN)
static bool sinv_pouch_read(int32_t out[3]) {
    for (int i = 0; i < 3; i++)
        if (!gdt_get_s32(sinv_pouch_flag[i], &out[i]) || out[i] < sinv_pouch_lo[i] || out[i] > sinv_pouch_hi[i])
            return false;
    out[0] -= sword_slot(out[0]);
    return true;
}
static bool sinv_pouch_event(const int32_t p[3], int32_t seeds_paid, CoopSharedInv *ev) {
    memset(ev, 0, sizeof *ev);
    ev->kind = COOP_SINV_POUCH;
    ev->delta = p[0];
    ev->val2 = p[1] | (p[2] << 8);
    ev->orb_delta = (int8_t)(seeds_paid > 127 ? -127 : -seeds_paid);
    return coop_sharedinv_ok(ev);
}
static void sinv_apply_pouch(Cpu *c, const CoopSharedInv *ev) {
    int32_t cur[3], want[3] = {ev->delta, ev->val2 & 0xff, (ev->val2 >> 8) & 0xff};
    int32_t raw = 0, own = 0;
    if (!sinv_pouch_read(cur)) return;
    // (a rise of ours still waiting in sinv_pouch_poll is kept, with the seeds it cost, and sent afterwards)
    bool held = sinv.prev_pouch[0] && (cur[0] > sinv.prev_pouch[0] || cur[1] > sinv.prev_pouch[1] || cur[2] > sinv.prev_pouch[2]);
    if (gdt_get_s32(sinv_pouch_flag[0], &raw)) own = raw - cur[0];
    for (int i = 0; i < 3; i++) {
        if (want[i] <= cur[i]) continue;
        int32_t set = want[i] + (i == 0 ? own : 0);
        if (set > sinv_pouch_hi[i]) set = sinv_pouch_hi[i];
        bool ok = gdt_set_s32(c, sinv_pouch_flag[i], set);
        LOG("[coop] sharedinv: %s %d -> %d from the partner (POUCHSHARE)%s\n", sinv_pouch_flag[i], cur[i], want[i],
            ok ? "" : " (failed)");
        if (ok) {
            cur[i] = want[i];
            if (held) sinv.prev_pouch[i] = want[i];
        }
    }
    if (!held) memcpy(sinv.prev_pouch, cur, sizeof cur);
    int32_t seeds_before = held ? pouch_count_of("Obj_KorokNuts") : 0;
    if (ev->orb_delta < 0 && !shared_inv_on()) {
        int32_t had = pouch_count_of("Obj_KorokNuts");
        sinv_pouch_remove(c, "Obj_KorokNuts", -ev->orb_delta);
        int32_t now_has = pouch_count_of("Obj_KorokNuts");
        sinv_sync_other_baselines("Obj_KorokNuts", now_has);
        LOG("[coop] sharedinv: paid %d Korok Seeds for the partner's Hestu slot (pouch %d -> %d)\n", -ev->orb_delta,
            had, now_has);
    }
    int32_t seeds_now = pouch_count_of("Obj_KorokNuts");
    if (held) sinv.prev_seeds += seeds_now - seeds_before;
    else sinv.prev_seeds = seeds_now, sinv.seed_drop = 0;
}
// (HESTUPRICE, GitHub #181: one player's slot cost 12 seeds, the other's still 1) Hestu's price follows his own flags, one per slot sold
// (Npc_OldKorok_Weapon01-11 / _Bow01-08 / _Shield01-16), not the pouch size. Each sale turns one on and adds one slot, so the size
// says how many are due: those missing are turned on here, also in saves already out of step. SAVAGEWIND_COOP_HESTUPRICE=0: off.
static void sinv_hestu_frame(Cpu *c) {
    static const char *const kind[3] = {"Weapon", "Bow", "Shield"};
    static const int sold_max[3] = {11, 8, 16};
    static uint64_t next_ns, since;
    static int on = -1;
    uint64_t now = plat_now_ns();
    int32_t p[3];
    if (now < next_ns) return;
    next_ns = now + 1000000000ull;
    if (!sw_on_c(HESTUPRICE, &on) || !sinv_pouch_on() || !coop_net_on() || !local_in_world() || event_running() || coop_save_busy() ||
        !sinv_pouch_read(p)) { since = 0; return; }
    for (int pass = 0; pass < 2; pass++) {
        int missing = 0;
        for (int i = 0; i < 3; i++) {
            int due = p[i] - sinv_pouch_lo[i], set = 0;
            if (due > sold_max[i]) due = sold_max[i];
            for (int k = 1; k <= due; k++) {
                char f[48];
                snprintf(f, sizeof f, "Npc_OldKorok_%s%02d", kind[i], k);
                if (gdt_get_bool(f) != 0) continue;
                missing++;
                if (pass && gdt_set_bool(c, f, true)) set++;
            }
            if (set) LOG("[coop] sharedinv: Hestu: %d more %s slot(s) count as sold here (%d in all): his price follows\n", set, kind[i], due);
        }
        if (!missing) { since = 0; return; }
        if (!since) since = now;
        if (now - since < 3000000000ull) return;  // (our own purchase: he sets the flag and the size a moment apart)
    }
    since = 0;
}
// (POUCHSHARE) the local poll: a rise of any pouch size goes to the partners
static void sinv_pouch_poll(uint64_t now, bool inv_on) {
    int32_t p[3];
    if (!sinv_pouch_on() || !sinv_pouch_read(p)) {
        sinv.prev_pouch[0] = 0, sinv.prev_seeds = -1, sinv.seed_drop = 0;
        return;
    }
    int32_t seeds = pouch_count_of("Obj_KorokNuts");
    if (!sinv.prev_pouch[0]) {
        memcpy(sinv.prev_pouch, p, sizeof p);
        sinv.prev_seeds = seeds, sinv.seed_drop = 0;
        LOG("[coop] sharedinv: pouch baseline weapons %d bows %d shields %d (POUCHSHARE)\n", p[0], p[1], p[2]);
        return;
    }
    bool rose = p[0] > sinv.prev_pouch[0] || p[1] > sinv.prev_pouch[1] || p[2] > sinv.prev_pouch[2];
    // (SWORDOWN, test_mastersword.sh: pulling the sword adds its slot a moment before the sword counts as ours, and the partner was
    // sent it as one bought) A rise is sent once no scene or talk runs and 2 s have passed. The baselines wait with it.
    static uint64_t rose_ns;
    if (!rose || (swordown_on() && event_running())) rose_ns = now;
    if (rose && swordown_on() && now - rose_ns < 2000000000ull) return;
    if (sinv.seed_drop && now - sinv.seed_drop_ns > 60000000000ull) sinv.seed_drop = 0;
    if (rose) {
        int32_t lost = sinv.seed_drop + ((seeds >= 0 && sinv.prev_seeds >= 0 && seeds < sinv.prev_seeds) ? sinv.prev_seeds - seeds : 0);
        CoopSharedInv ev;
        if (sinv_pouch_event(p, inv_on ? 0 : lost, &ev)) {
            bool sent = coop_net_send_event(COOP_EV_SHAREDINV, &ev, sizeof ev);
            LOG("[coop] sharedinv: local pouch weapons %d->%d bows %d->%d shields %d->%d, seeds paid %d: %s (POUCHSHARE)\n",
                sinv.prev_pouch[0], p[0], sinv.prev_pouch[1], p[1], sinv.prev_pouch[2], p[2], inv_on ? 0 : lost,
                sent ? "sent" : "not sent");
        }
        sinv.seed_drop = 0;
    } else if (seeds >= 0 && sinv.prev_seeds >= 0 && seeds < sinv.prev_seeds) {
        sinv.seed_drop += sinv.prev_seeds - seeds, sinv.seed_drop_ns = now;
    }
    memcpy(sinv.prev_pouch, p, sizeof p);
    sinv.prev_seeds = seeds;
}

// Live-while-paused in-place count edit for existing stackables (Materials, Arrows, Orbs, Korok Seeds).
// Only edits item + 0x20 when the resulting count stays in 1..999 so PauseMenu UI never sees added/recycled nodes.
static bool sinv_try_paused_stack_edit(Cpu *c, const char *name, int32_t delta) {
    if (!delta || !name || !name[0]) return false;
    if (!strncmp(name, "Weapon_", 7) || !strncmp(name, "Armor_", 6)) return false;
    uint64_t mgr = LD64(A_POUCH_MGR);
    if (!in_guest(mgr)) return false;
    dish_call(c, A_DISH_LOCK, mgr + 0x28, 0);
    uint64_t head = mgr + 0x68;
    int32_t list_off = (int32_t)LD32(head + 0x14);
    uint64_t node = LD64(head + 8);
    uint64_t target = 0;
    for (int step = 0; step < 1000 && in_guest(node) && node != head; step++, node = LD64(node + 8)) {
        uint64_t item = node - list_off;
        uint64_t np = in_guest(item) ? LD64(item + 0x30) : 0;
        if (!in_guest(np) || strcmp((const char *)(uintptr_t)np, name)) continue;
        target = item;
        break;
    }
    bool ok = false;
    if (target) {
        int32_t val = (int32_t)LD32(target + 0x20);
        int32_t next = val + delta;
        if (val > 0 && next >= 1 && next <= 999) {
            ST32(target + 0x20, (uint32_t)next);
            dish_call(c, A_DISH_SAVE, mgr, head);
            ok = true;
        }
    }
    dish_call(c, A_DISH_UNLOCK, mgr + 0x28, 0);
    return ok;
}

static void sharedinv_ev(const uint8_t *data, int len, int origin) {
    (void)origin;
    if (len != (int)sizeof(CoopSharedInv)) return;
    CoopSharedInv ev;
    memcpy(&ev, data, sizeof ev);
    if (!coop_sharedinv_ok(&ev)) {
        LOG("[coop] sharedinv: bad event dropped\n");
        return;
    }
    if (ev.kind == COOP_SINV_SYNC_REQ) {
        if ((ev.delta & 1) && shared_inv_on()) sinv.want_inv_snap = true;
        if ((ev.delta & 2) && shared_prog_on()) sinv.want_prog_snap = true;
        return;
    }
    if ((ev.kind == COOP_SINV_ITEM || ev.kind == COOP_SINV_ITEM_FLOOR || ev.kind == COOP_SINV_KOROK_COUNT) &&
        !shared_inv_on()) return;
    if ((ev.kind == COOP_SINV_RUPEE_DELTA || ev.kind == COOP_SINV_RUPEE_FLOOR) && !shared_rupees_on()) return;
    if (ev.kind == COOP_SINV_PROG && !shared_upgrades_on()) return;
    if (ev.kind == COOP_SINV_POUCH && !sinv_pouch_on()) return;

    // Coalesce queued item deltas / floors / korok counts
    if (ev.kind == COOP_SINV_ITEM && !(wb_on() && wb_weapon(ev.name))) {  // (weapons one by one: each has its own bonus)
        for (int i = 0; i < sinv.in_n; i++) {
            if (sinv.in_q[i].kind == COOP_SINV_ITEM && !strcmp(sinv.in_q[i].name, ev.name)) {
                int32_t sum = sinv.in_q[i].delta + ev.delta;
                if (sum > 999) sum = 999;
                if (sum < -999) sum = -999;
                sinv.in_q[i].delta = sum;
                if (sum == 0) {
                    memmove(&sinv.in_q[i], &sinv.in_q[i + 1], sizeof sinv.in_q[0] * (size_t)(sinv.in_n - 1 - i));
                    sinv.in_n--;
                }
                return;
            }
        }
    } else if (ev.kind == COOP_SINV_ITEM_FLOOR) {
        for (int i = 0; i < sinv.in_n; i++) {
            if (sinv.in_q[i].kind == COOP_SINV_ITEM_FLOOR && !strcmp(sinv.in_q[i].name, ev.name)) {
                if (ev.delta > sinv.in_q[i].delta) sinv.in_q[i].delta = ev.delta;
                return;
            }
        }
    } else if (ev.kind == COOP_SINV_KOROK_COUNT) {
        for (int i = 0; i < sinv.in_n; i++) {
            if (sinv.in_q[i].kind == COOP_SINV_KOROK_COUNT) {
                if (ev.delta > sinv.in_q[i].delta) sinv.in_q[i].delta = ev.delta;
                return;
            }
        }
    }
    if (sinv.in_n >= SINV_Q_MAX) {
        LOG("[coop] sharedinv: incoming queue full, dropping kind %u\n", (unsigned)ev.kind);
        return;
    }
    sinv.in_q[sinv.in_n++] = ev;
}

// (RUPEEFIX) send our wallet change since the baseline (in steps of at most 999, the event's range; a bigger change
// was cut to 999 before) and move the baseline to `rupee`
static void sinv_rupee_send_local(int32_t rupee) {
    if (sinv.prev_rupees < 0 || rupee == sinv.prev_rupees) {
        if (sinv.prev_rupees >= 0) sinv.prev_rupees = rupee;
        return;
    }
    int32_t d = rupee - sinv.prev_rupees, left = d;
    bool sent = true;
    for (int i = 0; left && i < 64; i++) {
        CoopSharedInv ev = {0};
        ev.kind = COOP_SINV_RUPEE_DELTA;
        ev.delta = left > 999 ? 999 : left < -999 ? -999 : left;
        left -= ev.delta;
        if (coop_sharedinv_ok(&ev)) sent = coop_net_send_event(COOP_EV_SHAREDINV, &ev, sizeof ev) && sent;
    }
    LOG("[coop] sharedinv: local rupees %+d (%d -> %d): %s\n", d, sinv.prev_rupees, rupee, sent ? "sent" : "not sent");
    sinv.prev_rupees = rupee;
}

static void sinv_apply_rupee(Cpu *c, const CoopSharedInv *ev) {
    int32_t before = 0;
    if (sinv_rupeefix_on()) {
        if (!sinv_rupee_now(&before)) return;
        // a change of ours not sent yet (both sides changed in the same moment): out first, so the baseline we
        // set below never swallows it. Deltas add up the same in either order, so crossing packets end equal.
        if (sinv.rupees_was_on && sinv.prev_rupees >= 0 && before != sinv.prev_rupees) sinv_rupee_send_local(before);
        int32_t want = before;
        if (ev->kind == COOP_SINV_RUPEE_DELTA) want = before + ev->delta;
        else if (before < ev->delta) want = ev->delta;  // (floor: never take rupees away)
        if (want < 0) want = 0;
        if (want > 999999) want = 999999;
        if (want == before) {
            if (sinv.prev_rupees >= 0) sinv.prev_rupees = before;
            return;
        }
        int32_t after = before;
        sinv_rupee_set(c, want, &after);
        if (sinv.prev_rupees >= 0) sinv.prev_rupees = after;  // (the baseline is what the wallet really holds now)
        LOG("[coop] sharedinv: rupees %s %d->%d (applied %d)\n", ev->kind == COOP_SINV_RUPEE_DELTA ? "delta" : "floor",
            before, want, after);
        return;
    }
    if (!gdt_get_s32("CurrentRupee", &before)) return;
    int32_t want = before;
    if (ev->kind == COOP_SINV_RUPEE_DELTA) want = before + ev->delta;
    else if (before < ev->delta) want = ev->delta;  // (floor: never take rupees away)
    if (want < 0) want = 0;
    if (want > 999999) want = 999999;
    if (want == before) {
        sinv.prev_rupees = before;
        return;
    }
    int32_t after = before;
    sinv_rupee_set(c, want, &after);
    // (never echo a partner's change back: the current buffer may still read the old value this frame)
    sinv.prev_rupees = want;
    LOG("[coop] sharedinv: rupees %s %d->%d (applied %d)\n", ev->kind == COOP_SINV_RUPEE_DELTA ? "delta" : "floor",
        before, want, after);
}

// (2026-12-04, GitHub #39 / #31) Spirit orbs from a shared shrine clear counted twice. Both players in the same shrine
// watch the monk scene (story.inc: the barrier signal starts it for the partner) and each game gives its own orb; with
// Shared inventory each +1 was then also sent to the other: 2 orbs each (seen with test_monk.sh SINV=1: each game
// queued the partner's +1 on top of its own). A twin rule pairs them: an orb gained while the partner is in the same
// shrine cancels against the partner's orb within SINV_TWIN_NS, whichever comes first, so each player ends with one.
// Two Korok seeds close together can be two different Koroks: not paired. Off switch SAVAGEWIND_COOP_SINVTWIN=0.
// (ARMORTWIN, 2026-12-10, GitHub #102 "wear equipment duplicated") Armor too, anywhere: a shared scene, a quest's
// reward or a chest both players open gives each game its own piece, and each +1 then also went to the other: two
// each. The same piece gained in both games within SINV_TWIN_NS is one piece. SAVAGEWIND_COOP_ARMORTWIN=0: orbs only.
#define SINV_TWIN_NS 180000000000ull
static struct {
    struct SinvTwin { char name[64]; int32_t local_n, recv_n; uint64_t local_ns, recv_ns; } t[16];
    uint64_t together_ns;
} sinv_twin;
#define SINV_TWIN_TOGETHER_NS 60000000000ull  // (the orb can show in the pouch after the ride out of the shrine)
static bool sinv_twin_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(SINVTWIN);
    return on;
}
static bool sinv_twin_armor(const char *name) {
    static int on = -1;
    if (on < 0) on = sw_on(ARMORTWIN);
    return on && !strncmp(name, "Armor_", 6);
}
static bool sinv_twin_item(const char *name) {
    return sinv_twin_on() && (!strcmp(name, "Obj_DungeonClearSeal") || sinv_twin_armor(name));
}
// The pairing counts of one item (the slot least recently used when all are taken).
static struct SinvTwin *sinv_twin_of(const char *name) {
    struct SinvTwin *old = &sinv_twin.t[0];
    uint64_t old_ns = UINT64_MAX;
    for (int i = 0; i < (int)(sizeof sinv_twin.t / sizeof *sinv_twin.t); i++) {
        struct SinvTwin *t = &sinv_twin.t[i];
        if (!strcmp(t->name, name)) return t;
        uint64_t ns = t->local_ns > t->recv_ns ? t->local_ns : t->recv_ns;
        if (ns < old_ns) old = t, old_ns = ns;
    }
    memset(old, 0, sizeof *old);
    snprintf(old->name, sizeof old->name, "%s", name);
    return old;
}
// One was sold, dropped or used here or there: what came before no longer pairs with the next gain (armor only).
static void sinv_twin_spent(const char *name) {
    if (!sinv_twin_armor(name)) return;
    struct SinvTwin *t = sinv_twin_of(name);
    t->local_n = t->recv_n = 0;
}
// The partner is in the same shrine as we are (fresh state, same area, a CDungeon area).
static bool sinv_twin_partner_here(void) {
    CoopState rs;
    double age = 1e9;
    char text[96];
    if (!coop_net_get_remote(&rs, &age) || age > 5.0) return false;
    uint32_t here = local_area(text, sizeof text);
    return rs.area == here && !strncmp(text, "CDungeon", 8);
}
static void sinv_twin_watch(uint64_t now) {
    if (sinv_twin_on() && sinv_twin_partner_here()) sinv_twin.together_ns = now;
}
static bool sinv_twin_together(const char *name, uint64_t now) {
    if (sinv_twin_armor(name)) return true;
    return sinv_twin.together_ns && now - sinv_twin.together_ns < SINV_TWIN_TOGETHER_NS;
}
// A partner's gain arriving: the part that pairs with our own recent one is not applied. Returns what is left.
static int32_t sinv_twin_incoming(const char *name, int32_t delta, uint64_t now) {
    if (delta < 0) sinv_twin_spent(name);
    if (delta <= 0 || !sinv_twin_item(name)) return delta;
    struct SinvTwin *t = sinv_twin_of(name);
    if (now - t->local_ns >= SINV_TWIN_NS) t->local_n = 0;
    if (now - t->recv_ns >= SINV_TWIN_NS) t->recv_n = 0;
    if (t->local_n > 0) {
        int32_t k = delta < t->local_n ? delta : t->local_n;
        t->local_n -= k, delta -= k;
        LOG("[coop] sharedinv: the other player's %s +%d is the one we just got too: not counted twice\n", name, k);
    }
    if (delta > 0 && sinv_twin_together(name, now)) t->recv_n += delta, t->recv_ns = now;
    return delta;
}
// Our own gain: the part that pairs with a partner's one already applied here is taken back and not sent.
static int32_t sinv_twin_local(Cpu *c, const char *name, int32_t delta, uint64_t now) {
    if (delta <= 0 || !sinv_twin_item(name)) return delta;
    struct SinvTwin *t = sinv_twin_of(name);
    if (now - t->local_ns >= SINV_TWIN_NS) t->local_n = 0;
    if (now - t->recv_ns >= SINV_TWIN_NS) t->recv_n = 0;
    if (t->recv_n > 0 && !local_paused() && sinv_twin_together(name, now)) {
        int32_t k = delta < t->recv_n ? delta : t->recv_n;
        int32_t took = sinv_pouch_remove(c, name, k);
        if (took > 0) {
            t->recv_n -= took, delta -= took;
            LOG("[coop] sharedinv: our %s +%d is the one the other player's already gave: taken back\n", name, took);
        }
    }
    if (delta > 0 && sinv_twin_together(name, now)) t->local_n += delta, t->local_ns = now;
    return delta;
}

#include "armorswap.inc"  // (ARMORSWAP, #178) an armor piece we wear, upgraded or sold by the partner

static void sinv_drain_in(Cpu *c, uint64_t now) {
    if (!sinv.in_n) { sinv.calm_ns = 0; return; }
    if (!local_in_world() || spawn_hold()) { sinv.calm_ns = 0; return; }
    if (local_paused()) {
        sinv.calm_ns = 0;
        if (!sinv_livepause_on() || !shared_inv_on()) return;
        uint64_t scr = 0;
        bool live = sinv_livepause_ready(&scr);
        bool changed = false;
        int out = 0;
        for (int i = 0; i < sinv.in_n; i++) {
            const CoopSharedInv *ev = &sinv.in_q[i];
            if (ev->kind == COOP_SINV_RUPEE_DELTA || ev->kind == COOP_SINV_RUPEE_FLOOR) {
                if (shared_rupees_on()) sinv_apply_rupee(c, ev);
                continue;
            }
            if (ev->kind == COOP_SINV_ITEM && sharedinv_handles_name(ev->name) &&
                !(ev->delta > 0 && sinv_twin_item(ev->name))) {  // (#39: orb gains wait for the unpaused pairing)
                int32_t had = pouch_count_of(ev->name);
                if (sinv_try_paused_stack_edit(c, ev->name, ev->delta)) {
                    int32_t now_has = pouch_count_of(ev->name);
                    sinv_sync_other_baselines(ev->name, now_has);
                    LOG("[coop] sharedinv: live-paused %s %+d (pouch %d -> %d)\n", ev->name, ev->delta, had, now_has);
                    changed = true;
                    continue;
                }
            }
            sinv.in_q[out++] = sinv.in_q[i];
        }
        sinv.in_n = out;
        if (changed && live) {
            sinv_livepause_refresh(c, scr);
            LOG("[coop] sharedinv: pause inventory refreshed (%d queued changes left)\n", sinv.in_n);
        }
        return;
    }
    if (!sinv.calm_ns) { sinv.calm_ns = now; return; }
    if (now - sinv.calm_ns < SINV_SETTLE_NS) return;

    int n = sinv.in_n;
    CoopSharedInv batch[SINV_Q_MAX];
    memcpy(batch, sinv.in_q, sizeof batch[0] * (size_t)n);
    sinv.in_n = 0;
    sinv.calm_ns = 0;

    for (int i = 0; i < n; i++) {
        const CoopSharedInv *ev = &batch[i];
        if (ev->kind == COOP_SINV_ITEM && shared_inv_on() && sharedinv_handles_name(ev->name)) {
            int32_t had = pouch_count_of(ev->name);
            int32_t delta = sinv_twin_incoming(ev->name, ev->delta, now);  // (#39: a shared shrine clear's twin orb)
            if (!delta) continue;
            struct WBonus b[WB_MAX];
            int bn = wb_unpack(ev->name, sizeof ev->name, b);
            if (delta > 0) sinv_pouch_add(c, ev->name, delta, b, bn);
            else if (delta < 0) sinv_pouch_remove_bonus(c, ev->name, -delta, b, bn);
            int32_t now_has = pouch_count_of(ev->name);
            if (delta < 0 && now_has > 0 && now_has > had + delta && armor_lose_worn(c, ev->name, now)) now_has = pouch_count_of(ev->name);
            if (delta > 0 && now_has > had) armor_gained(c, ev->name, now);
            sinv_sync_other_baselines(ev->name, now_has);
            if (!strcmp(ev->name, "Obj_DungeonClearSeal") && now_has >= 0) {
                static int sn_c = -1;
                int32_t sn = 0;
                if (sw_on_c(SEALNUM, &sn_c) && gdt_get_s32("DungeonClearSealNum", &sn) && sn != now_has) {
                    gdt_set_s32(c, "DungeonClearSealNum", now_has);
                    LOG("[coop] sealnum: DungeonClearSealNum %d -> %d (SEALNUM)\n", sn, now_has);
                }
            }
            if (delta > 0 && now_has > had && pickup_toast_on() && getdemo_mode() >= 0)
                getdemo_push(ev->name);
            LOG("[coop] sharedinv: applied %s %+d (pouch %d -> %d)\n", ev->name, delta, had, now_has);
        } else if (ev->kind == COOP_SINV_ITEM_FLOOR && shared_inv_on() && sharedinv_handles_name(ev->name)) {
            int32_t had = pouch_count_of(ev->name);
            if (had >= 0 && ev->delta > had) {
                struct WBonus b[WB_MAX], miss[WB_MAX];
                int bn = wb_unpack(ev->name, sizeof ev->name, b), mn = 0;
                if (bn) {  // (theirs that we do not have yet)
                    static struct WbSnap mine, theirs;
                    wb_snap_read(&mine);
                    theirs.n = bn;
                    for (int k = 0; k < bn; k++) wb_name_set(theirs.e[k].name, sizeof theirs.e[k].name, ev->name), theirs.e[k].b = b[k];
                    mn = wb_diff(&theirs, &mine, ev->name, miss);
                }
                sinv_pouch_add(c, ev->name, ev->delta - had, miss, mn);
                int32_t now_has = pouch_count_of(ev->name);
                sinv_sync_other_baselines(ev->name, now_has);
                LOG("[coop] sharedinv: floor %s target %d (pouch %d -> %d)\n", ev->name, ev->delta, had, now_has);
            }
        } else if (ev->kind == COOP_SINV_KOROK_COUNT && shared_inv_on()) {
            int32_t cur_k = 0;
            if (gdt_get_s32("HiddenKorok_Number", &cur_k) && ev->delta > cur_k && ev->delta <= 900) {
                bool ok = gdt_set_s32(c, "HiddenKorok_Number", ev->delta);
                if (ok && ev->delta > session_korok_max) session_korok_max = ev->delta;
                LOG("[coop] sharedinv: floor HiddenKorok_Number %d -> %d%s\n", cur_k, ev->delta, ok ? "" : " (failed)");
            }
        } else if (ev->kind == COOP_SINV_RUPEE_DELTA || ev->kind == COOP_SINV_RUPEE_FLOOR) {
            if (shared_rupees_on()) sinv_apply_rupee(c, ev);
        } else if (ev->kind == COOP_SINV_POUCH && sinv_pouch_on()) {
            sinv_apply_pouch(c, ev);
        } else if (ev->kind == COOP_SINV_PROG && shared_upgrades_on()) {
            int32_t cur_life = 0;
            float cur_stam_f = 0.0f;
            gdt_get_s32("MaxHartValue", &cur_life);
            sinv_gdt_get_f32("StaminaMax", &cur_stam_f);
            int32_t cur_stam = (int32_t)lroundf(cur_stam_f);
            int32_t want_life = ev->delta > cur_life ? ev->delta : cur_life;
            int32_t want_stam = ev->val2 > cur_stam ? ev->val2 : cur_stam;
            if (want_life != cur_life) {
                bool ok = sinv_apply_hearts(c, want_life);
                LOG("[coop] sharedinv: applied max hearts %d -> %d%s\n", cur_life, want_life, ok ? "" : " (failed)");
                if (ok && !ev->orb_delta) beast_heart_taken(c);
            }
            if (want_stam != cur_stam) {
                bool ok = sinv_apply_stamina(c, want_stam);
                LOG("[coop] sharedinv: applied max stamina %d -> %d%s\n", cur_stam, want_stam, ok ? "" : " (failed)");
            }
            if (!ev->orb_delta) orbcatch_upgrade(want_life - cur_life, want_stam - cur_stam, plat_now_ns());
            // (#198, LOADORBS) If a player reloads an older save from before spending Spirit Orbs, LOADSNAP restores
            // the partner's higher hearts/stamina (orb_delta == 0); deduct 4 orbs per restored upgrade locally (without
            // sending a -4 delta to partners) so those same orbs cannot be spent again for infinite upgrades.
            // SAVAGEWIND_COOP_LOADORBS=0: off.
            static int loadorbs_c = -1;
            int32_t up_h = want_life > cur_life ? (want_life - cur_life) / 4 : 0;
            int32_t up_s = want_stam > cur_stam ? (want_stam - cur_stam) / 200 : 0;
            int32_t up_tot = up_h + up_s;
            if (!ev->orb_delta && up_tot > 0 && sinv.load_orb_until_ns && now < sinv.load_orb_until_ns &&
                sw_on_c(LOADORBS, &loadorbs_c)) {
                int32_t had_orbs = pouch_count_of("Obj_DungeonClearSeal");
                if (had_orbs > 0) {
                    int32_t want_sub = up_tot * 4;
                    if (want_sub > had_orbs) want_sub = had_orbs;
                    sinv_pouch_remove(c, "Obj_DungeonClearSeal", want_sub);
                    int32_t now_orbs = pouch_count_of("Obj_DungeonClearSeal");
                    sinv_sync_other_baselines("Obj_DungeonClearSeal", now_orbs);
                    int32_t sn = 0;
                    if (now_orbs >= 0 && gdt_get_s32("DungeonClearSealNum", &sn) && sn != now_orbs)
                        gdt_set_s32(c, "DungeonClearSealNum", now_orbs);
                    LOG("[coop] sharedinv: post-load upgrade catch-up (+%d hearts, +%d stam): deducted %d spirit orbs "
                        "locally (pouch %d -> %d) (LOADORBS)\n", up_h, up_s, want_sub, had_orbs, now_orbs);
                }
            }
            if (ev->orb_delta < 0 && !shared_inv_on()) {
                int32_t had_orbs = pouch_count_of("Obj_DungeonClearSeal");
                sinv_pouch_remove(c, "Obj_DungeonClearSeal", -ev->orb_delta);
                int32_t now_orbs = pouch_count_of("Obj_DungeonClearSeal");
                sinv_sync_other_baselines("Obj_DungeonClearSeal", now_orbs);
                LOG("[coop] sharedinv: deducted %d spirit orbs for shared upgrade (pouch %d -> %d)\n",
                    -ev->orb_delta, had_orbs, now_orbs);
            }
            sinv.prev_life = want_life;
            sinv.prev_stam = want_stam;
            sinv.prev_orbs = pouch_count_of("Obj_DungeonClearSeal");
        }
    }
}

static int sinv_read_filtered(struct PouchCount *out) {
    static struct PouchCount raw[POUCH_MAX];
    int rn = pouch_read(raw);
    if (rn < 0) return -1;
    int n = 0;
    for (int i = 0; i < rn; i++)
        if (sharedinv_handles_name(raw[i].name)) out[n++] = raw[i];
    return n;
}

static void sinv_start_inv_snapshot(uint64_t now, bool req_peer) {
    int n = sinv_read_filtered(sinv.snap);
    if (n < 0) return;
    sinv.snap_n = n;
    sinv.snap_pos = 0;
    sinv.send_korok_count = true;
    sinv.last_inv_snap_ns = now;
    if (req_peer) sinv.send_sync_req |= 1;
    LOG("[coop] sharedinv: queued inventory reconciliation snapshot (%d kinds)\n", n);
}

// (SHARELOC, 2026-12-07, GitHub #82: "do the shrines appear on the other player's map?") A shrine's or tower's map
// marker shows once its s32 flag Location_DungeonNNN / Location_MapTowerNN (the map's LocationMarker SaveFlag; the
// game counts how often the place name was shown, 0 = never found) is above 0. The world flag share only diffs bool
// flags, so these were never shared (the old Location_MapTower entries read them as bools: never set). With Shared
// progression, a place found here goes to the partner (EV_WORLD with its name, no protocol change; older versions
// ignore it), who raises a 0 to 1; the progression reconciliation sends every found one. SAVAGEWIND_COOP_SHARELOC=0: off.
// (BEASTTRAVEL, 2026-12-11, GitHub #114: "the Divine Beast doesn't appear on my friend's map") The four Divine
// Beasts' markers (Location_Remains<Beast>, the map's LocationMarker SaveFlag) are shared the same way (151..154).
#define SINV_LOC_BEAST 151
#define SINV_LOC_N (136 + 15 + 4)
static const char *const sinv_beast_names[4] = {"Water", "Fire", "Wind", "Electric"};
static bool sinv_loc_on(void) {
    static int on = -1;
    return sw_on_c(SHARELOC, &on);
}
static bool sinv_loc_name(int i, char *out, size_t n) {
    if (i < 0 || i >= SINV_LOC_N) return false;
    if (i < 136) snprintf(out, n, "Location_Dungeon%03d", i);
    else if (i < SINV_LOC_BEAST) snprintf(out, n, "Location_MapTower%02d", i - 136 + 1);
    else snprintf(out, n, "Location_Remains%s", sinv_beast_names[i - SINV_LOC_BEAST]);
    return true;
}
// The index of a received name, or -1 (exact "Location_DungeonNNN" 000..135 / "Location_MapTowerNN" 01..15).
static int sinv_loc_index(const char *f) {
    const char *p;
    int digits, base, lo, hi;
    if (!strncmp(f, "Location_Remains", 16)) {
        for (int b = 0; b < 4; b++)
            if (!strcmp(f + 16, sinv_beast_names[b])) return SINV_LOC_BEAST + b;
        return -1;
    }
    if (!strncmp(f, "Location_Dungeon", 16)) p = f + 16, digits = 3, base = 0, lo = 0, hi = 135;
    else if (!strncmp(f, "Location_MapTower", 17)) p = f + 17, digits = 2, base = 136 - 1, lo = 1, hi = 15;
    else return -1;
    int v = 0;
    for (int k = 0; k < digits; k++) {
        if (p[k] < '0' || p[k] > '9') return -1;
        v = v * 10 + (p[k] - '0');
    }
    if (p[digits] || v < lo || v > hi) return -1;
    return base + v;
}
static struct {
    uint8_t known[SINV_LOC_N];  // found here (seen above 0, or raised for the partner)
    uint8_t want[SINV_LOC_N];   // the partner found it: raise ours when our world is loaded
    int scan, rounds;
} sloc;

static bool sinv_beasttravel_on(void);
// A partner's found place (world_event, gate.inc). Applied by sinv_loc_frame.
// (#114) Divine Beast map markers (Location_Remains*) are accepted even when Shared progression is off.
static void sinv_loc_peer(const char *flag) {
    int i = sinv_loc_index(flag);
    if (i < 0 || !sinv_loc_on()) return;
    bool beast = i >= SINV_LOC_BEAST && beast_on() && sinv_beasttravel_on();
    if (!beast && !shared_prog_on()) return;
    sloc.want[i] = 1;
}

// Every frame in the world: apply the partner's places (always for Divine Beasts #114; all places with Shared
// progression), then check 8 of ours for new ones.
static void sinv_loc_frame(Cpu *c) {
    if (!sinv_loc_on()) return;
    static uint64_t world_was;
    if (last_local.world_since_ns && last_local.world_since_ns != world_was) {
        world_was = last_local.world_since_ns;
        memset(sloc.known, 0, sizeof sloc.known);
        sloc.scan = 0, sloc.rounds = 0;
    }
    bool prog = shared_prog_on();
    bool beast_ok = beast_on() && sinv_beasttravel_on();
    if ((!prog && !beast_ok) || coop_save_busy()) return;
    char flag[40];
    int32_t v = 0;
    for (int i = prog ? 0 : SINV_LOC_BEAST; i < SINV_LOC_N; i++) {
        if (!sloc.want[i]) continue;
        sloc.want[i] = 0;
        if (!sinv_loc_name(i, flag, sizeof flag) || !gdt_get_s32(flag, &v)) continue;
        sloc.known[i] = 1;
        if (i >= SINV_LOC_BEAST) session_beast_loc |= (uint8_t)(1u << (i - SINV_LOC_BEAST));
        if (v > 0) continue;
        bool ok = gdt_set_s32(c, flag, 1);
        LOG("[coop] sharedinv: %s found by the partner: on our map too%s\n", flag, ok ? "" : " (set refused)");
    }
    if (!prog) return;
    for (int k = 0; k < 8; k++) {
        int i = sloc.scan;
        sloc.scan = (sloc.scan + 1) % SINV_LOC_N;
        if (!sloc.scan) sloc.rounds++;
        if (sloc.known[i] || !sinv_loc_name(i, flag, sizeof flag) || !gdt_get_s32(flag, &v) || v <= 0) continue;
        sloc.known[i] = 1;
        if (sloc.rounds < 1) continue;  // (the first pass only learns what the save already had: the snapshot sends it)
        EvWorld w = {0};
        char area[96];
        w.area = local_area(area, sizeof area);
        player_pos(w.pos);
        snprintf(w.flag, sizeof w.flag, "%s", flag);
        bool sent = coop_net_send_event(EV_WORLD, &w, sizeof w);
        if (!sent) sloc.known[i] = 0;  // (queue full: again next pass)
        LOG("[coop] sharedinv: %s found here (%d)%s\n", flag, (int)v, sent ? ": sent to the partner" : "");
    }
}

// (FARTRAVEL, 2026-12-10, GitHub #103: a shrine's travel point only came with its completion) The map
// lets a player travel to a shrine once Open_DungeonNNN is on (the door opened at its pedestal). That flag went only to
// a partner within the share radius (shrine_door_send, with the door scene). With Shared progression it now goes to
// everyone, as do the labs' and the Shrine of Resurrection's travel points: sent when it turns on here and with the
// progression reconciliation (EV_WORLD, no protocol change; older versions ignore it). A partner close by gets the
// door scene first: its flag waits 20 s. SAVAGEWIND_COOP_FARTRAVEL=0: off.
// (RUNEUP, 2026-12-10, GitHub #109: one player bought Stasis+ from Purah, the other kept plain Stasis) The slate's
// three upgrades go the same way. Buying one only turns its flag on (Demo032_0), and Purah's shop asks the same flags
// (Npc_AncientDoctor), so the partner is not offered it again. An upgrade waits until its plain rune is here.
// SAVAGEWIND_COOP_RUNEUP=0: off.
// (BEASTTRAVEL, 2026-12-11, GitHub #114: "my friend can't join me ... so they can't teleport to it") A Divine
// Beast's travel point (DgnObj_WarpPoint_Remains) is on with Enter_Remains<Beast> (its LinkTagAnd's SaveFlag, set
// when a player first boards it). That flag went only to a partner inside the same beast or near (gate.inc); a
// partner outside never got it. Now it is a travel point like a shrine's. SAVAGEWIND_COOP_BEASTTRAVEL=0: off.
#define SINV_BEAST_FIRST (136 + 3)
#define SINV_RUNEUP_FIRST (136 + 3 + 4)
#define SINV_TRAVEL_N (SINV_RUNEUP_FIRST + 3)
#define SINV_TRAVEL_HOLD_NS 20000000000ull
static const char *const sinv_travel_more[] = {"Open_HatenoLabo", "Open_AncientLabo", "Open_StartPoint",
    "Enter_RemainsWater", "Enter_RemainsFire", "Enter_RemainsWind", "Enter_RemainsElectric",
    "IsGet_Obj_RemoteBombLv2", "IsGet_Obj_StopTimerLv2", "IsGet_Obj_SheikSensorLv2"};
static const char *const sinv_runeup_base[] = {"IsGet_Obj_RemoteBomb", "IsGet_Obj_StopTimer", "IsGet_Obj_SheikSensor"};
static bool sinv_runeup_on(void) {
    static int on = -1;
    return sw_on_c(RUNEUP, &on);
}
static int sinv_travel_n(void) { return sinv_runeup_on() ? SINV_TRAVEL_N : SINV_RUNEUP_FIRST; }
static bool sinv_travel_on(void) {
    static int on = -1;
    return shared_prog_on() && sw_on_c(FARTRAVEL, &on);
}
static void sinv_travel_name(int i, char *out, size_t n) {
    if (i < 136) snprintf(out, n, "Open_Dungeon%03d", i);
    else snprintf(out, n, "%s", sinv_travel_more[i - 136]);
}
static bool sinv_beasttravel_on(void) {
    static int on = -1;
    return sw_on_c(BEASTTRAVEL, &on);
}
static bool sinv_travel_skip(int i) { return i >= SINV_BEAST_FIRST && i < SINV_RUNEUP_FIRST && !sinv_beasttravel_on(); }
static int sinv_travel_index(const char *f) {
    if (strncmp(f, "Open_", 5) && strncmp(f, "IsGet_Obj_", 10) && strncmp(f, "Enter_Remains", 13)) return -1;
    char name[40];
    for (int i = 0; i < sinv_travel_n(); i++) {
        if (sinv_travel_skip(i)) continue;
        sinv_travel_name(i, name, sizeof name);
        if (!strcmp(f, name)) return i;
    }
    return -1;
}
static struct {
    uint8_t known[SINV_TRAVEL_N];        // on here, or set for the partner
    uint64_t want_ns[SINV_TRAVEL_N];     // the partner has it: set ours from this time on (0: nothing)
    int scan, rounds;
} strav;

// A travel point the partner has (world_event, gate.inc). False: not one, or not shared this way.
// (#114) Divine Beast warp points (Enter_Remains*) are accepted even when Shared progression is off so a partner
// can always fast-travel to join a player inside a Divine Beast.
static bool sinv_travel_peer(const char *flag, const float pos[3], const float me[3]) {
    int i = sinv_travel_index(flag);
    if (i < 0) return false;
    bool beast = i >= SINV_BEAST_FIRST && i < SINV_RUNEUP_FIRST && beast_on() && sinv_beasttravel_on();
    if (!beast && !sinv_travel_on()) return false;
    float dx = pos[0] - me[0], dz = pos[2] - me[2];
    if (!strav.want_ns[i])
        strav.want_ns[i] = plat_now_ns() + (i < 136 && dx * dx + dz * dz < 100.0f * 100.0f ? SINV_TRAVEL_HOLD_NS : 0);
    return true;
}

// Every frame in the world: set the partner's travel points, then look at one of ours for a new one (a full look: ~2.5 s).
static void sinv_travel_frame(Cpu *c, uint64_t now) {
    static uint64_t world_was;
    if (last_local.world_since_ns && last_local.world_since_ns != world_was) {
        world_was = last_local.world_since_ns;
        memset(strav.known, 0, sizeof strav.known);
        strav.scan = 0, strav.rounds = 0;
    }
    bool prog = sinv_travel_on();
    bool beast_ok = beast_on() && sinv_beasttravel_on();
    if ((!prog && !beast_ok) || coop_save_busy()) return;
    char flag[40], area[96];
    int n_trav = sinv_travel_n();
    for (int i = 0; i < n_trav; i++) {
        if (!prog && !(i >= SINV_BEAST_FIRST && i < SINV_RUNEUP_FIRST)) continue;
        if (!strav.want_ns[i] || now < strav.want_ns[i]) continue;
        if (i >= SINV_RUNEUP_FIRST && gdt_get_bool(sinv_runeup_base[i - SINV_RUNEUP_FIRST]) != 1) continue;  // (waits)
        strav.want_ns[i] = 0;
        strav.known[i] = 1;
        sinv_travel_name(i, flag, sizeof flag);
        if (gdt_get_bool(flag) != 0) continue;
        bool ok = gdt_set_bool(c, flag, true);
        applied[applied_next].crc = crc_of(flag), applied[applied_next].at_ns = now;  // (not ours to send back)
        applied_next = (applied_next + 1) % 64;
        session_flag_record(flag, 0, crc_of("MainField"));  // (kept after a death's older save)
        LOG("[coop] sharedinv: %s from the partner: %s%s\n", flag,
            i >= SINV_RUNEUP_FIRST ? "our rune is upgraded too" : "we can travel there too", ok ? "" : " (set refused)");
    }
    if (!prog) return;
    for (int k = 0; k < 1; k++) {
        int i = strav.scan;
        strav.scan = (strav.scan + 1) % n_trav;
        if (!strav.scan) strav.rounds++;
        if (strav.known[i] || sinv_travel_skip(i)) continue;
        sinv_travel_name(i, flag, sizeof flag);
        if (gdt_get_bool(flag) != 1) continue;
        strav.known[i] = 1;
        if (strav.rounds < 1) continue;  // (the first pass: what the save already had, sent by the reconciliation)
        EvWorld w = {0};
        w.area = local_area(area, sizeof area);
        player_pos(w.pos);
        snprintf(w.flag, sizeof w.flag, "%s", flag);
        bool sent = coop_net_send_event(EV_WORLD, &w, sizeof w);
        if (!sent) strav.known[i] = 0;  // (queue full: again next pass)
        LOG("[coop] sharedinv: %s on here%s\n", flag, sent ? i >= SINV_RUNEUP_FIRST ? ": sent to the partner (rune upgrade)" : ": sent to the partner (travel point)" : "");
    }
}

static void sinv_start_prog_snapshot(uint64_t now, bool req_peer) {
    sinv.send_prog_stats = true;
    sinv.prog_flag_n = 0;
    sinv.prog_flag_pos = 0;
    char flag[40];
    for (int d = 0; d <= 135 && sinv.prog_flag_n < SINV_PROG_FLAGS_MAX; d++) {
        snprintf(flag, sizeof flag, "Clear_Dungeon%03d", d);
        if (gdt_get_bool(flag) == 1) snprintf(sinv.prog_flags[sinv.prog_flag_n++], sizeof sinv.prog_flags[0], "%s", flag);
    }
    for (int d = 0; d <= 135 && sinv.prog_flag_n < SINV_PROG_FLAGS_MAX; d++) {
        snprintf(flag, sizeof flag, "CompleteTreasure_Dungeon%03d", d);
        if (gdt_get_bool(flag) == 1) snprintf(sinv.prog_flags[sinv.prog_flag_n++], sizeof sinv.prog_flags[0], "%s", flag);
    }
    for (int t = 1; t <= 15 && sinv.prog_flag_n < SINV_PROG_FLAGS_MAX; t++) {
        snprintf(flag, sizeof flag, "MapTower_%02d", t);
        if (gdt_get_bool(flag) == 1) snprintf(sinv.prog_flags[sinv.prog_flag_n++], sizeof sinv.prog_flags[0], "%s", flag);
    }
    // (SHARELOC) shrines and towers found here: their map markers (s32 "times seen" counters, sinv_loc_frame)
    int32_t seen = 0;
    for (int i = 0; i < SINV_LOC_N && sinv_loc_on() && sinv.prog_flag_n < SINV_PROG_FLAGS_MAX; i++)
        if (sinv_loc_name(i, flag, sizeof flag) && gdt_get_s32(flag, &seen) && seen > 0)
            snprintf(sinv.prog_flags[sinv.prog_flag_n++], sizeof sinv.prog_flags[0], "%s", flag);
    for (int i = 0; i < sinv_travel_n() && sinv_travel_on() && sinv.prog_flag_n < SINV_PROG_FLAGS_MAX; i++) {  // (FARTRAVEL)
        if (sinv_travel_skip(i)) continue;
        sinv_travel_name(i, flag, sizeof flag);
        if (gdt_get_bool(flag) == 1) snprintf(sinv.prog_flags[sinv.prog_flag_n++], sizeof sinv.prog_flags[0], "%s", flag);
    }
    static const char *const remains[] = {
        "Clear_RemainsWater", "Clear_RemainsFire", "Clear_RemainsWind", "Clear_RemainsElectric",
        "IsGet_PlayerStole2",
    };
    static int para_snap_c = -1;
    bool para_snap = sw_on_c(PARASHARE, &para_snap_c);
    for (unsigned i = 0; i < sizeof remains / sizeof *remains && sinv.prog_flag_n < SINV_PROG_FLAGS_MAX; i++) {
        if (!strcmp(remains[i], "IsGet_PlayerStole2") && !para_snap) continue;
        if (gdt_get_bool(remains[i]) == 1)
            snprintf(sinv.prog_flags[sinv.prog_flag_n++], sizeof sinv.prog_flags[0], "%s", remains[i]);
    }
    // (#198, QUESTSNAP) Reconcile core main-story quest flags on join and after save reloads so a partner
    // loading an older save catches up on Destroy Ganon / Seek Out Impa / Isolated Plateau / Divine Beasts.
    // SAVAGEWIND_COOP_QUESTSNAP=0: off.
    static const char *const main_quests[] = {
        "FirstTower_Activated", "FirstTower_Finish",
        "FindDungeon_Ready", "FindDungeon_Activated", "FindDungeon_1stClear", "FindDungeon_AllClear", "FindDungeon_Finish",
        "Find_Impa_Ready", "Find_Impa_Activated", "Find_Impa_Finish",
        "GanonQuest_Ready", "GanonQuest_Activated", "GanonQuest_Finished",
        "Find_4Relic_Ready", "Find_4Relic_Activated", "Find_4Relic_1stClear", "Find_4Relic_2ndClear",
        "Find_4Relic_3rdClear", "Find_4Relic_4thClear", "Find_4Relic_Finish",
        "Water_Relic_Activated", "Water_Relic_Finished",
        "Fire_Relic_Activated", "Fire_Relic_Finished",
        "Wind_Relic_Activated", "Wind_Relic_Finished",
        "Electric_Relic_Activated", "Electric_Relic_Finished",
    };
    static int qsnap_c = -1;
    if (sw_on_c(QUESTSNAP, &qsnap_c)) {
        for (unsigned i = 0; i < sizeof main_quests / sizeof *main_quests && sinv.prog_flag_n < SINV_PROG_FLAGS_MAX; i++)
            if (gdt_get_bool(main_quests[i]) == 1)
                snprintf(sinv.prog_flags[sinv.prog_flag_n++], sizeof sinv.prog_flags[0], "%s", main_quests[i]);
    }
    for (int i = 0; i < 4 && shared_upgrades_on() && sinv.prog_flag_n < SINV_PROG_FLAGS_MAX; i++)  // (BEASTHEART)
        if (gdt_get_bool(beast_hearts[i]) == 1)
            snprintf(sinv.prog_flags[sinv.prog_flag_n++], sizeof sinv.prog_flags[0], "%s", beast_hearts[i]);
    for (int k = 0; k < named_n && quests_on() && sinv.prog_flag_n < SINV_PROG_FLAGS_MAX; k++)
        if (!named[k].hashid && named[k].seen_ns == UINT64_MAX && far_quest_crc(named[k].crc) &&
            strlen(named[k].name) < sizeof sinv.prog_flags[0] && gdt_get_bool(named[k].name) == 1)
            snprintf(sinv.prog_flags[sinv.prog_flag_n++], sizeof sinv.prog_flags[0], "%s", named[k].name);
    sinv.last_prog_snap_ns = now;
    if (req_peer) sinv.send_sync_req |= 2;
    LOG("[coop] sharedinv: queued progression reconciliation (%d completed flags)\n", sinv.prog_flag_n);
}

static void sinv_pace_out(uint64_t now) {
    if (now < sinv.pace_ns) return;
    sinv.pace_ns = now + SINV_PACE_NS;
    int budget = SINV_PACE_BATCH;

    if (sinv.send_sync_req && budget > 0) {
        CoopSharedInv ev = {0};
        ev.kind = COOP_SINV_SYNC_REQ;
        ev.delta = sinv.send_sync_req;
        if (coop_sharedinv_ok(&ev) && coop_net_send_event(COOP_EV_SHAREDINV, &ev, sizeof ev)) {
            sinv.send_sync_req = 0;
            budget--;
        } else return;
    }
    if (sinv.send_prog_stats && shared_prog_on() && budget > 0) {
        if (shared_upgrades_on()) {
            int32_t life = 0;
            float stam_f = 0.0f;
            bool have_l = gdt_get_s32("MaxHartValue", &life) && life >= 12 && life <= 120 && (life % 4) == 0;
            bool have_s = sinv_gdt_get_f32("StaminaMax", &stam_f);
            int32_t stam = have_s ? ((int32_t)lroundf(stam_f / 200.0f) * 200) : 0;
            if (have_l && stam >= 1000 && stam <= 3000) {
                CoopSharedInv ev = {0};
                ev.kind = COOP_SINV_PROG;
                ev.orb_delta = 0;
                ev.delta = life;
                ev.val2 = stam;
                if (coop_sharedinv_ok(&ev)) {
                    if (!coop_net_send_event(COOP_EV_SHAREDINV, &ev, sizeof ev)) return;
                    LOG("[coop] sharedinv: sent progression floor max_hearts=%d max_stamina=%d\n", life, stam);
                    budget--;
                }
            }
        }
        int32_t pz[3];
        CoopSharedInv pev;
        if (sinv_pouch_on() && sinv_pouch_read(pz) && sinv_pouch_event(pz, 0, &pev)) {  // (POUCHSHARE)
            if (!coop_net_send_event(COOP_EV_SHAREDINV, &pev, sizeof pev)) return;
            LOG("[coop] sharedinv: sent pouch floor weapons %d bows %d shields %d\n", pz[0], pz[1], pz[2]);
        }
        sinv.send_prog_stats = false;
    }
    if (sinv.send_korok_count && shared_inv_on() && budget > 0) {
        int32_t kn = 0;
        if (gdt_get_s32("HiddenKorok_Number", &kn) && kn >= 0 && kn <= 900) {
            CoopSharedInv ev = {0};
            ev.kind = COOP_SINV_KOROK_COUNT;
            ev.delta = kn;
            if (coop_sharedinv_ok(&ev)) {
                if (!coop_net_send_event(COOP_EV_SHAREDINV, &ev, sizeof ev)) return;
                LOG("[coop] sharedinv: sent korok floor %d\n", kn);
                budget--;
            }
        }
        sinv.send_korok_count = false;
    }
    while (sinv.snap_pos < sinv.snap_n && shared_inv_on() && budget > 0) {
        const struct PouchCount *it = &sinv.snap[sinv.snap_pos];
        if (it->count <= 0 || !sharedinv_handles_name(it->name)) { sinv.snap_pos++; continue; }
        CoopSharedInv ev = {0};
        ev.kind = COOP_SINV_ITEM_FLOOR;
        ev.delta = it->count > 999 ? 999 : it->count;
        snprintf(ev.name, sizeof ev.name, "%s", it->name);
        if (wb_on() && wb_weapon(ev.name)) {  // (WEAPONBONUS) with the bonuses of the ones we have
            static struct WbSnap mine;
            static const struct WbSnap none;
            wb_snap_read(&mine);
            wb_note_gain(ev.name, sizeof ev.name, &mine, &none, false);
        }
        if (!coop_sharedinv_ok(&ev)) { sinv.snap_pos++; continue; }
        if (!coop_net_send_event(COOP_EV_SHAREDINV, &ev, sizeof ev)) return;
        sinv.snap_pos++;
        budget--;
    }
    while (sinv.prog_flag_pos < sinv.prog_flag_n && shared_prog_on() && budget > 0) {
        EvWorld w = {0};
        char area[96];
        w.area = local_area(area, sizeof area);
        player_pos(w.pos);
        snprintf(w.flag, sizeof w.flag, "%s", sinv.prog_flags[sinv.prog_flag_pos]);
        if (!coop_net_send_event(EV_WORLD, &w, sizeof w)) return;
        sinv.prog_flag_pos++;
        budget--;
    }
}

static bool revive_pick_safe_spot(Cpu *c, const float ref[3], float yaw_deg, float out[3]);

static void sinv_dev_frame(Cpu *c) {
    int op = __atomic_exchange_n(&sinv.dev_op, 0, __ATOMIC_ACQ_REL);
    if (!op) return;
    if (op == 1) {
        int32_t had = pouch_count_of(sinv.dev_name);
        sinv_pouch_add(c, sinv.dev_name, sinv.dev_val, NULL, 0);
        int32_t now_has = pouch_count_of(sinv.dev_name);
        LOG("[coop] sharedinv dev: add %s x%d (pouch %d -> %d)\n", sinv.dev_name, sinv.dev_val, had, now_has);
    } else if (op == 2) {
        int32_t had = pouch_count_of(sinv.dev_name);
        sinv_pouch_remove(c, sinv.dev_name, sinv.dev_val);
        int32_t now_has = pouch_count_of(sinv.dev_name);
        LOG("[coop] sharedinv dev: sub %s x%d (pouch %d -> %d)\n", sinv.dev_name, sinv.dev_val, had, now_has);
    } else if (op == 3) {
        int32_t before = 0;
        gdt_get_s32("MaxHartValue", &before);
        bool ok = sinv_apply_hearts(c, sinv.dev_val);
        LOG("[coop] sharedinv dev: hearts %d -> %d%s\n", before, sinv.dev_val, ok ? "" : " (failed)");
    } else if (op == 4) {
        float before = 0.0f;
        sinv_gdt_get_f32("StaminaMax", &before);
        bool ok = sinv_apply_stamina(c, sinv.dev_val);
        LOG("[coop] sharedinv dev: stamina %.0f -> %d%s\n", before, sinv.dev_val, ok ? "" : " (failed)");
    } else if (op == 5) {
        int32_t before = 0;
        gdt_get_s32("HiddenKorok_Number", &before);
        bool ok = gdt_set_s32(c, "HiddenKorok_Number", sinv.dev_val);
        LOG("[coop] sharedinv dev: korok %d -> %d%s\n", before, sinv.dev_val, ok ? "" : " (failed)");
    } else if (op == 6) {
        CoopState rs;
        double age = 99;
        if (coop_net_get_remote(&rs, &age) && age < 2.0) {
            float to[3] = {0, 0, 0};
            bool safe = revive_pick_safe_spot(c, rs.pos, rs.yaw, to);
            LOG("[coop] revive safetest: ref %.2f %.2f %.2f yaw %.1f -> %.2f %.2f %.2f (%s)\n",
                rs.pos[0], rs.pos[1], rs.pos[2], rs.yaw, to[0], to[1], to[2], safe ? "clear" : "fallback-partner");
        } else {
            LOG("[coop] revive safetest: no partner state\n");
        }
    } else if (op == 9) {  // (POUCHSHARE) dev: pouch <weapon|bow|shield> <n>, as Hestu does it
        int i = sinv.dev_name[0] == 'b' ? 1 : sinv.dev_name[0] == 's' ? 2 : 0;
        int32_t before = 0;
        gdt_get_s32(sinv_pouch_flag[i], &before);
        bool ok = gdt_set_s32(c, sinv_pouch_flag[i], sinv.dev_val);
        LOG("[coop] sharedinv dev: %s %d -> %d%s\n", sinv_pouch_flag[i], before, sinv.dev_val, ok ? "" : " (failed)");
    } else if (op == 7 || op == 8) {  // (108) dev: rupees <set|add> <n>
        int32_t before = 0;
        sinv_rupee_now(&before);
        if (op == 7) sinv_rupee_set(c, before + sinv.dev_val, NULL);
        else sinv_rupee_to(c, sinv.dev_val);
        int32_t after = before;
        sinv_rupee_now(&after);
        LOG("[coop] sharedinv dev: rupees %d -> %d (%s)\n", before, after, op == 7 ? "add" : "set");
    }
}

// (SINVRELOAD, 2026-12-10) A player who dies loads an older save alone (the others play on). Their pouch went back to
// that save, and the difference was then sent as if they had used those things up: what either player had got since the
// save vanished for BOTH (its chests stay opened: RELOADSYNC). The shared pouch is the others', so after a death the
// loader's pouch is brought back to what it was: each kind, the rupees and the cooked dishes; nothing is sent. A load
// the player chose (the pause menu) still goes as before. SAVAGEWIND_COOP_SINVRELOAD=0: off.
// A Game Over's load runs no Demo025_2, so reload_guard() never sees it: a death (revive.pending) whose world went away.
static int sinv_reload;  // 1: a death's load is running, 2: over, restore at the next frame in the world
static void sinv_reload_watch(void) {
    static int on_c = -1;
    if (!last_local.world_since_ns) {
        if (revive.pending && sinv_reload != 1 && sw_on_c(SINVRELOAD, &on_c)) {
            sinv_reload = 1;
            LOG("[coop] sharedinv: a death's load begins: our pouch comes back to the shared one after it\n");
        }
    } else if (sinv_reload == 1 && local_in_world()) sinv_reload = 2;
}
// The death's load is over and our Link is placed. Returns true while the restore still waits (nothing may be polled).
static bool sinv_reload_restore(Cpu *c) {
    if (!sinv_reload) return false;
    if (sinv_reload == 1 || local_paused() || spawn_hold() || framepace_in_event()) return true;
    sinv_reload = 0;
    if (!coop_net_players(5.0)) return false;  // (nobody else here: the save is what counts)
    if (shared_inv_on() && sinv.inv_was_on && sinv.prev_n >= 0) {
        static struct PouchCount want[POUCH_MAX], cur[POUCH_MAX];
        int wn = sinv.prev_n, cn = sinv_read_filtered(cur), kinds = 0;
        memcpy(want, sinv.prev, sizeof *want * (size_t)wn);
        static struct WbSnap wb_want, wb_have;  // (WEAPONBONUS)
        wb_want = wb_sinv;
        wb_snap_read(&wb_have);
        struct WBonus b[WB_MAX];
        for (int i = 0; i < cn; i++) {  // more than before here (used or sold since the save)
            int32_t w = 0;
            for (int j = 0; j < wn; j++)
                if (!strcmp(want[j].name, cur[i].name)) { w = want[j].count; break; }
            if (cur[i].count > w)
                sinv_pouch_remove_bonus(c, cur[i].name, cur[i].count - w, b, wb_diff(&wb_have, &wb_want, cur[i].name, b)), kinds++;
        }
        for (int j = 0; j < wn && cn >= 0; j++) {  // less than before (got since the save)
            int32_t have = 0;
            for (int i = 0; i < cn; i++)
                if (!strcmp(cur[i].name, want[j].name)) { have = cur[i].count; break; }
            if (want[j].count > have)
                sinv_pouch_add(c, want[j].name, want[j].count - have, b, wb_diff(&wb_want, &wb_have, want[j].name, b)), kinds++;
        }
        for (int j = 0; j < wn; j++) sinv_sync_other_baselines(want[j].name, pouch_count_of(want[j].name));
        for (int i = 0; i < cn; i++) sinv_sync_other_baselines(cur[i].name, pouch_count_of(cur[i].name));
        if ((cn = sinv_read_filtered(cur)) >= 0) memcpy(sinv.prev, cur, sizeof *cur * (size_t)cn), sinv.prev_n = cn;
        wb_snap_read(&wb_sinv);
        LOG("[coop] sharedinv: back from a death's older save: %d kinds put back to the shared pouch\n", kinds);
    }
    if (shared_rupees_on() && sinv.rupees_was_on && sinv.prev_rupees >= 0) {
        LOG("[coop] sharedinv: back from a death's older save: rupees back to %d\n", sinv.prev_rupees);
        sinv_rupee_to(c, sinv.prev_rupees);
    }
    // (PROGRELOAD, GitHub #110: "stamina upgrades disappear after deaths") With Shared progression the same goes for hearts
    // and stamina: the older save has fewer, the partners keep theirs and only send them to a new session. They come
    // back here. The spirit orbs too (Shared inventory off): the ones paid for an upgrade do not return, and the ones
    // got since the save are not lost (their shrines stay cleared: RELOADSYNC). SAVAGEWIND_COOP_PROGRELOAD=0: off.
    static int progreload_c = -1;
    if (shared_upgrades_on() && sinv.prog_was_on && sinv.prev_life && sinv.prev_stam &&
        sw_on_c(PROGRELOAD, &progreload_c)) {
        int32_t life = 0;
        float stam = 0.0f;
        if (gdt_get_s32("MaxHartValue", &life) && life < sinv.prev_life)
            LOG("[coop] sharedinv: back from a death's older save: max hearts %d -> %d%s\n", life, sinv.prev_life,
                sinv_apply_hearts(c, sinv.prev_life) ? "" : " (failed)");
        if (sinv_gdt_get_f32("StaminaMax", &stam) && (int32_t)lroundf(stam) < sinv.prev_stam)
            LOG("[coop] sharedinv: back from a death's older save: max stamina %d -> %d%s\n", (int)lroundf(stam),
                sinv.prev_stam, sinv_apply_stamina(c, sinv.prev_stam) ? "" : " (failed)");
        int32_t orbs = pouch_count_of("Obj_DungeonClearSeal");
        if (!shared_inv_on() && reloadsync_on() && orbs >= 0 && sinv.prev_orbs >= 0 && orbs != sinv.prev_orbs) {
            if (orbs > sinv.prev_orbs) sinv_pouch_remove(c, "Obj_DungeonClearSeal", orbs - sinv.prev_orbs);
            else sinv_pouch_add(c, "Obj_DungeonClearSeal", sinv.prev_orbs - orbs, NULL, 0);
            int32_t has = pouch_count_of("Obj_DungeonClearSeal");
            sinv_sync_other_baselines("Obj_DungeonClearSeal", has);
            LOG("[coop] sharedinv: back from a death's older save: spirit orbs %d -> %d\n", orbs, has);
            sinv.prev_orbs = has;
        }
        sinv.orb_drop = 0;
    }
    uint64_t mgr = LD64(A_POUCH_MGR);
    if (shared_dish_on() && sinv.dish_base_have && in_guest(mgr)) {
        CoopDish cur[COOP_DISH_MAX];
        int cn = sinv_dish_read(cur), added = 0, gone = 0;
        bool used[COOP_DISH_MAX] = {false};
        for (int i = 0; i < cn; i++) {
            int j = 0;
            while (j < sinv.dish_base_n && (used[j] || !dish_same(&cur[i], &sinv.dish_base[j]))) j++;
            if (j < sinv.dish_base_n) used[j] = true;
            else if (dish_remove(c, mgr, &cur[i])) gone++;
        }
        for (int j = 0; j < sinv.dish_base_n && cn >= 0; j++)
            if (!used[j] && dish_add(c, mgr, &sinv.dish_base[j])) added++;
        sharedinv_dish_resync();
        LOG("[coop] sharedinv: back from a death's older save: %d dishes put back, %d taken away\n", added, gone);
    }
    return false;
}

static void quest_take_frame(Cpu *c) {  // (QUESTTAKE, gate.inc)
    if (!quest_take_n || !local_in_world() || local_paused()) return;
    for (int i = 0; i < quest_take_n; i++) {
        const char *it = quest_take_q[i].item;
        int32_t had = pouch_count_of(it), took = had > 0 ? sinv_pouch_remove(c, it, quest_take_q[i].count) : 0;
        sinv_sync_other_baselines(it, pouch_count_of(it));
        LOG("[coop] questtake: %s x%d given back with the partner's quest step (pouch %d -> %d)\n", it, took, had,
            pouch_count_of(it));
    }
    quest_take_n = 0;
}
// (ORBCATCH, orbcatch.inc) the orbs of the shrines a partner's catch-up marked as done here
static void sinv_orbcatch_frame(Cpu *c, uint64_t now) {
    static int on_c = -1;
    if (!sw_on_c(ORBCATCH, &on_c) || !shared_prog_on() || shared_inv_on()) {
        orbcatch_drop();
        return;
    }
    if (!orbcatch.last_ns || sinv.in_n || local_paused() || spawn_hold() || framepace_in_event() || coop_save_busy()) return;
    int32_t shrines, paid, n = orbcatch_take(now, &shrines, &paid);
    if (!shrines) return;
    LOG("[coop] sharedinv: caught up %d shrines without their spirit orbs, %d orbs already spent on the hearts / stamina "
        "that came with them: %d given\n", (int)shrines, (int)paid, (int)n);
    if (n <= 0) return;
    int32_t had = pouch_count_of("Obj_DungeonClearSeal");
    give_shared_item(c, "Obj_DungeonClearSeal", n);
    int32_t has = pouch_count_of("Obj_DungeonClearSeal");
    sinv.prev_orbs = has;
    if (pickup_toast_on() && has > had && getdemo_mode() >= 0) getdemo_push("Obj_DungeonClearSeal");
}
static void sharedinv_frame(Cpu *c) {
    coop_net_set_share_prog(g_settings.coop_share_prog);
    coop_net_set_share_upgrades(g_settings.coop_share_upgrades);
    coop_net_set_share_inv(g_settings.coop_share_inv);
    {  // (#193, SHAREUPGRADES) host replicates "Share heart & stamina upgrades" to guests
        static uint64_t upg_opt_ns;
        static int upg_opt_last = -1;
        uint64_t t_now = plat_now_ns();
        if (coop_net_on() && coop_net_is_host()) {
            int cur = g_settings.coop_share_upgrades ? 1 : 0;
            if (cur != upg_opt_last || t_now - upg_opt_ns >= 3000000000ull) {
                uint8_t b = (uint8_t)cur;
                if (coop_net_send_event(COOP_EV_UPGRADES_OPT, &b, 1)) upg_opt_last = cur, upg_opt_ns = t_now;
            }
        } else {
            upg_opt_last = -1;
        }
    }
    coop_net_set_share_rupees(g_settings.coop_share_rupees);
    coop_net_set_shared_story(g_settings.coop_shared_story);  // (111) host options sent with the names
    coop_net_set_player_damage(g_settings.coop_player_damage);
    {  // (117) the host's "Live world in menus" (SAVAGEWIND_COOP_LIVEWORLD=0/1 overrides the setting)
        const char *e = sw_text(LIVEWORLD);
        coop_net_set_liveworld(e && *e ? atoi(e) != 0 : g_settings.coop_liveworld != 0);
        coop_net_set_lwhits(g_settings.coop_lwhits != 0);
    }
    {  // (118, HOSTSAVE) the host's "Host saves for everyone" (SAVAGEWIND_COOP_HOSTSAVE=0/1 overrides the setting)
        const char *e = sw_text(HOSTSAVE);
        coop_net_set_hostsave(e && *e ? atoi(e) != 0 : g_settings.coop_hostsave != 0);
    }
    sinv_dev_frame(c);
    worn_dev_frame(c);
    quest_take_frame(c);

    sinv_reload_watch();
    uint64_t now = plat_now_ns();
    bool placed = last_local.placed_since_ns && now - last_local.placed_since_ns > 3000000000ull;
    // (#195, LOADSNAP / #198, LOADBASE) Pause local delta polling while a save is loading (reload_guard), so
    // loading an older save never sends fake item/stat deltas (e.g. +4 Spirit Orbs) to partners. Once the load
    // finishes (and any Game Over death restore has run), re-take local baselines and reconcile progression floors.
    // SAVAGEWIND_COOP_LOADSNAP=0 / SAVAGEWIND_COOP_LOADBASE=0: off.
    static bool sinv_was_reloading;
    static int loadsnap_c = -1, loadbase_c = -1;
    bool loadbase_on = sw_on_c(LOADBASE, &loadbase_c);
    if (reload_guard()) {
        sinv_was_reloading = true;
        if (loadbase_on) {
            sinv.calm_ns = 0;
            return;
        }
    }
    // (#195, PARASHARE) If IsGet_PlayerStole2 is set (shared King Rhoam cutscene or progression sync) without
    // PlayerStole2 in the pouch (key items are excluded from sharedinv pouch deltas), grant PlayerStole2 so the
    // player can use the Paraglider. SAVAGEWIND_COOP_PARASHARE=0: off.
    static uint64_t para_chk_ns;
    static int parashare_c = -1;
    if (local_in_world() && placed && !local_paused() && !spawn_hold() && !reload_guard() &&
        now - para_chk_ns >= 1000000000ull && sw_on_c(PARASHARE, &parashare_c)) {
        para_chk_ns = now;
        if (gdt_get_bool("IsGet_PlayerStole2") == 1 && pouch_count_of("PlayerStole2") <= 0) {
            give_shared_item(c, "PlayerStole2", 1);
            int32_t after = pouch_count_of("PlayerStole2");
            LOG("[coop] parashare: IsGet_PlayerStole2 set without PlayerStole2 in pouch -> granted (0 -> %d) (PARASHARE)\n",
                after);
        }
        // (#198, SEALNUM) Keep the Goddess Statue HUD Spirit Orb counter (DungeonClearSealNum) in sync with the
        // actual pouch count (Obj_DungeonClearSeal) after partner-driven orb deductions/grants. SAVAGEWIND_COOP_SEALNUM=0: off.
        static int sealnum_c = -1;
        if (sw_on_c(SEALNUM, &sealnum_c)) {
            int32_t pouch_orbs = pouch_count_of("Obj_DungeonClearSeal"), sn = 0;
            if (pouch_orbs >= 0 && gdt_get_s32("DungeonClearSealNum", &sn) && sn != pouch_orbs) {
                gdt_set_s32(c, "DungeonClearSealNum", pouch_orbs);
                LOG("[coop] sealnum: DungeonClearSealNum %d -> %d (SEALNUM)\n", sn, pouch_orbs);
            }
        }
    }
    if (!local_in_world() || !placed) {  // (108) keep the baselines and peer sessions: a short pause or reload is no resync
        sinv.calm_ns = 0;
        return;
    }
    if (sinv_reload_restore(c)) return;
    if (sinv_was_reloading) {
        sinv_was_reloading = false;
        if (loadbase_on) {
            sinv.prev_n = -1;
            sinv.inv_was_on = false;
            sinv.prev_life = 0;
            sinv.prev_stam = 0;
            sinv.prev_orbs = -1;
            sinv.orb_drop = 0;
            sinv.prog_was_on = false;
            sinv.prev_rupees = -1;
            sinv.rupees_was_on = false;
            LOG("[coop] sharedinv: save load finished: re-taking local baselines (LOADBASE)\n");
        }
        if (shared_prog_on() && coop_net_on() && sw_on_c(LOADSNAP, &loadsnap_c)) {
            sinv.want_prog_snap = true;
            sinv.want_prog_snap_req = true;  // (#198) also ask partner to send their progression snapshot back
            sinv.load_orb_until_ns = now + 15000000000ull;  // (#198, LOADORBS)
            LOG("[coop] sharedinv: save load finished: queuing progression reconciliation + peer request (LOADSNAP)\n");
        }
    }

    sinv_drain_in(c, now);
    sinv_orbcatch_frame(c, now);
    sinv_dish_drain(c);

    if (sinv.want_inv_snap && shared_inv_on() && (!sinv.last_inv_snap_ns || now - sinv.last_inv_snap_ns > SINV_SNAP_COOLDOWN_NS)) {
        sinv.want_inv_snap = false;
        sinv_start_inv_snapshot(now, false);
    }
    if (sinv.want_prog_snap && shared_prog_on() && (!sinv.last_prog_snap_ns || now - sinv.last_prog_snap_ns > SINV_SNAP_COOLDOWN_NS)) {
        bool req = sinv.want_prog_snap_req;
        sinv.want_prog_snap = false;
        sinv.want_prog_snap_req = false;
        sinv_start_prog_snapshot(now, req);
    }
    sinv_pace_out(now);
    sinv_loc_frame(c);  // (SHARELOC)
    sinv_travel_frame(c, now);  // (FARTRAVEL)

    static uint64_t next_ns;
    if (now < next_ns) return;
    next_ns = now + 250000000ull;
    sinv_twin_watch(now);  // (#39)

    // 1. Shared inventory delta poll
    bool inv_on = shared_inv_on();
    if (!inv_on) {
        sinv.prev_n = -1;
        sinv.inv_was_on = false;
        memset(sinv.inv_peer_sess, 0, sizeof sinv.inv_peer_sess);
        sinv.snap_n = sinv.snap_pos = 0;
        sinv.send_korok_count = false;
    } else {
        bool new_peer = sinv_peer_sessions(sinv.inv_peer_sess);
        static struct PouchCount cur[POUCH_MAX];
        int cn = sinv_read_filtered(cur);
        static struct WbSnap wb_cur;
        if (cn >= 0) wb_snap_read(&wb_cur);
        if (cn >= 0) {
            if (!sinv.inv_was_on || sinv.prev_n < 0) {
                memcpy(sinv.prev, cur, sizeof *cur * (size_t)cn);
                sinv.prev_n = cn;
                wb_sinv = wb_cur;
                sinv.inv_was_on = true;
                LOG("[coop] sharedinv: inventory baseline taken (%d tracked kinds)\n", cn);
            } else {
                // Check gains and decreases for items present in cur
                for (int i = 0; i < cn; i++) {
                    int32_t before = 0;
                    for (int j = 0; j < sinv.prev_n; j++)
                        if (!strcmp(sinv.prev[j].name, cur[i].name)) { before = sinv.prev[j].count; break; }
                    int32_t d = cur[i].count - before;
                    if (!d) continue;
                    if (d > 0) {  // (#39) an orb paired with the partner's from the same shrine clear: not sent
                        int32_t left = sinv_twin_local(c, cur[i].name, d, now);
                        cur[i].count -= d - left;  // (taken back: the next poll's baseline)
                        d = left;
                        if (!d) continue;
                    }
                    if (d < 0) sinv_twin_spent(cur[i].name);
                    if (d > 999) d = 999;
                    if (d < -999) d = -999;
                    CoopSharedInv ev = {0};
                    ev.kind = COOP_SINV_ITEM;
                    ev.delta = d;
                    snprintf(ev.name, sizeof ev.name, "%s", cur[i].name);
                    wb_note_gain(ev.name, sizeof ev.name, d > 0 ? &wb_cur : &wb_sinv, d > 0 ? &wb_sinv : &wb_cur, false);
                    if (coop_sharedinv_ok(&ev)) {
                        bool sent = coop_net_send_event(COOP_EV_SHAREDINV, &ev, sizeof ev);
                        LOG("[coop] sharedinv: local %s %+d (%d -> %d): %s\n", ev.name, d, before, cur[i].count,
                            sent ? "sent" : "not sent");
                    }
                }
                // Check items completely consumed (in prev, absent from cur)
                for (int j = 0; j < sinv.prev_n; j++) {
                    bool found = false;
                    for (int i = 0; i < cn && !found; i++) found = !strcmp(cur[i].name, sinv.prev[j].name);
                    if (found || sinv.prev[j].count <= 0) continue;
                    int32_t d = -sinv.prev[j].count;
                    sinv_twin_spent(sinv.prev[j].name);
                    if (d < -999) d = -999;
                    CoopSharedInv ev = {0};
                    ev.kind = COOP_SINV_ITEM;
                    ev.delta = d;
                    snprintf(ev.name, sizeof ev.name, "%s", sinv.prev[j].name);
                    wb_note_gain(ev.name, sizeof ev.name, &wb_sinv, &wb_cur, false);
                    if (coop_sharedinv_ok(&ev)) {
                        bool sent = coop_net_send_event(COOP_EV_SHAREDINV, &ev, sizeof ev);
                        LOG("[coop] sharedinv: local %s %+d (%d -> 0): %s\n", ev.name, d, sinv.prev[j].count,
                            sent ? "sent" : "not sent");
                    }
                }
                memcpy(sinv.prev, cur, sizeof *cur * (size_t)cn);
                sinv.prev_n = cn;
                wb_sinv = wb_cur;
            }
            if (new_peer) sinv_start_inv_snapshot(now, true);  // (108) once per peer session, not on every stale packet gap
        }
    }

    // 2. Shared progression stats poll (MaxHartValue + StaminaMax)
    bool prog_on = shared_prog_on();
    if (!prog_on) {
        sinv.prev_life = 0;
        sinv.prev_stam = 0;
        sinv.prev_orbs = -1, sinv.orb_drop = 0;
        sinv.prog_was_on = false;
        memset(sinv.prog_peer_sess, 0, sizeof sinv.prog_peer_sess);
        sinv.prog_flag_n = sinv.prog_flag_pos = 0;
        sinv.send_prog_stats = false;
    } else {
        bool new_peer = sinv_peer_sessions(sinv.prog_peer_sess);
        int32_t life = 0;
        float stam_f = 0.0f;
        bool have_l = gdt_get_s32("MaxHartValue", &life) && life >= 12 && life <= 120 && (life % 4) == 0;
        bool have_s = sinv_gdt_get_f32("StaminaMax", &stam_f);
        int32_t stam = have_s ? ((int32_t)lroundf(stam_f / 200.0f) * 200) : 0;
        if (stam < 1000 || stam > 3000) have_s = false;
        int32_t orbs = pouch_count_of("Obj_DungeonClearSeal");
        if (have_l && have_s) {
            if (!sinv.prog_was_on || !sinv.prev_life || !sinv.prev_stam) {
                sinv.prev_life = life;
                sinv.prev_stam = stam;
                sinv.prev_orbs = orbs;
                sinv.prog_was_on = true;
                LOG("[coop] sharedinv: progression baseline max_hearts=%d max_stamina=%d orbs=%d\n", life, stam, orbs);
            } else {
                // (STATUEORBS, GitHub #54: "buying a heart gives the heart to both players but only spends the orbs
                // of one") A Goddess Statue takes the orbs during its talk and adds the heart or stamina later, so the
                // drop and the rise are seen on different frames. Orbs lost in the last 60 s count toward the trade.
                // SAVAGEWIND_COOP_STATUEORBS=0: only a drop on the same frame counts, as before.
                static int statue_orbs = -1;
                bool orbs_early = sw_on_c(STATUEORBS, &statue_orbs);
                if (sinv.orb_drop && now - sinv.orb_drop_ns > 60000000000ull) sinv.orb_drop = 0;
                if (life != sinv.prev_life || stam != sinv.prev_stam) {
                    if (shared_upgrades_on()) {
                        int8_t orb_d = 0;
                        int32_t lost = (orbs >= 0 && sinv.prev_orbs >= 0 && orbs < sinv.prev_orbs) ? sinv.prev_orbs - orbs : 0;
                        if (orbs_early) lost += sinv.orb_drop;
                        sinv.orb_drop = 0;
                        if (!inv_on && (life > sinv.prev_life || stam > sinv.prev_stam) && lost > 0)
                            orb_d = (int8_t)(lost > 4 ? -4 : -lost);
                        CoopSharedInv ev = {0};
                        ev.kind = COOP_SINV_PROG;
                        ev.orb_delta = orb_d;
                        ev.delta = life;
                        ev.val2 = stam;
                        if (coop_sharedinv_ok(&ev)) {
                            bool sent = coop_net_send_event(COOP_EV_SHAREDINV, &ev, sizeof ev);
                            LOG("[coop] sharedinv: local progression max_hearts %d->%d max_stamina %d->%d orb_delta %d: %s\n",
                                sinv.prev_life, life, sinv.prev_stam, stam, (int)orb_d, sent ? "sent" : "not sent");
                        }
                    } else {
                        sinv.orb_drop = 0;
                    }
                    sinv.prev_life = life;
                    sinv.prev_stam = stam;
                    sinv.prev_orbs = orbs;
                } else if (orbs >= 0) {
                    if (sinv.prev_orbs >= 0 && orbs < sinv.prev_orbs)
                        sinv.orb_drop += sinv.prev_orbs - orbs, sinv.orb_drop_ns = now;
                    sinv.prev_orbs = orbs;
                }
            }
            if (new_peer) sinv_start_prog_snapshot(now, true);  // (108) once per peer session
        }
    }
    sinv_pouch_poll(now, inv_on);  // (POUCHSHARE)

    // 3. (108) Share rupees: the host option; our changes go out as deltas, a new peer gets a floor
    int32_t rupee = 0;
    bool rupee_ok = sinv_rupee_now(&rupee);
    bool rupee_on = shared_rupees_on() && rupee_ok;
    if (!rupee_on) {
        sinv.prev_rupees = -1;
        sinv.rupees_was_on = false;
        memset(sinv.rupee_peer_sess, 0, sizeof sinv.rupee_peer_sess);
    } else {
        if (!sinv.rupees_was_on || sinv.prev_rupees < 0) {
            sinv.prev_rupees = rupee, sinv.rupees_was_on = true;
            LOG("[coop] sharedinv: rupee baseline %d\n", rupee);
        } else if (rupee != sinv.prev_rupees && sinv_rupeefix_on()) {
            sinv_rupee_send_local(rupee);
        } else if (rupee != sinv.prev_rupees) {
            int32_t d = rupee - sinv.prev_rupees;
            if (d > 999) d = 999;
            if (d < -999) d = -999;
            if (d) {
                CoopSharedInv ev = {0};
                ev.kind = COOP_SINV_RUPEE_DELTA;
                ev.delta = d;
                if (coop_sharedinv_ok(&ev)) {
                    bool sent = coop_net_send_event(COOP_EV_SHAREDINV, &ev, sizeof ev);
                    LOG("[coop] sharedinv: local rupees %+d (%d -> %d): %s\n", d, sinv.prev_rupees, rupee,
                        sent ? "sent" : "not sent");
                }
            }
            sinv.prev_rupees = rupee;
        }
        if (sinv_peer_sessions(sinv.rupee_peer_sess)) {
            CoopSharedInv ev = {0};
            ev.kind = COOP_SINV_RUPEE_FLOOR;
            ev.delta = rupee;
            if (coop_sharedinv_ok(&ev)) {
                bool sent = coop_net_send_event(COOP_EV_SHAREDINV, &ev, sizeof ev);
                LOG("[coop] sharedinv: rupee floor %d: %s\n", rupee, sent ? "sent" : "not sent");
            }
        }
    }

    // 4. (108) Cooked dishes (the host's Shared inventory option covers them too)
    if (!shared_dish_on()) {
        sinv.dish_base_have = false;
        sinv.dish_q_n = 0;
        memset(sinv.dish_peer_sess, 0, sizeof sinv.dish_peer_sess);
    } else {
        if (sinv_peer_sessions(sinv.dish_peer_sess)) {  // the owner's whole list, once per peer session
            CoopDish cur[COOP_DISH_MAX];
            int cn = sinv_dish_read(cur);
            bool sent[COOP_DISH_MAX] = {false};
            for (int i = 0; i < cn; i++) {
                if (sent[i]) continue;
                int copies = 1;  // (108) identical meals go as one FLOOR with their count, not one event each
                sent[i] = true;
                for (int j = i + 1; j < cn; j++)
                    if (!sent[j] && dish_same(&cur[i], &cur[j])) sent[j] = true, copies++;
                while (copies > 0) {
                    int c = copies > 9 ? 9 : copies;
                    sinv_dish_send(COOP_SDISH_FLOOR, &cur[i], (uint8_t)c);
                    copies -= c;
                }
            }
        }
        sinv_dish_poll(true);
    }
}

static void sharedinv_reset(void) {
    memset(&sinv, 0, sizeof sinv);
    memset(&sloc, 0, sizeof sloc);
    memset(&strav, 0, sizeof strav);
    sinv_reload = 0;
    sinv.prev_n = -1;
    sinv.prev_orbs = -1;
    sinv.prev_rupees = -1;
    sinv.prev_seeds = -1;
}

static void sharedinv_cmd(int argc, char **argv, ControlReply *r) {
    if (argc >= 4 && !strcmp(argv[2], "prog")) {
        bool on = atoi(argv[3]) != 0;
        g_settings.coop_share_prog = on;
        coop_net_set_share_prog(on);
        control_field_bool(r, "prog", on);
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "upgrades")) {  // (dev: the host's "Share heart & stamina upgrades")
        g_settings.coop_share_upgrades = atoi(argv[3]) != 0;
        control_field_bool(r, "upgrades", g_settings.coop_share_upgrades);
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "inv")) {
        bool on = atoi(argv[3]) != 0;
        g_settings.coop_share_inv = on;
        coop_net_set_share_inv(on);
        control_field_bool(r, "inv", on);
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "rupees")) {  // (108) dev: rupees <set|add> <0..999999>
        bool add = !strcmp(argv[3], "add");
        if (!add && strcmp(argv[3], "set")) {
            control_fail(r, "Usage: coop sharedinv rupees set|add <0..999999>");
            return;
        }
        if (argc < 5) {
            control_fail(r, "Usage: coop sharedinv rupees set|add <0..999999>");
            return;
        }
        int32_t n = atoi(argv[4]);
        if (n < 0 || n > 999999) {
            control_fail(r, "Usage: coop sharedinv rupees set|add <0..999999>");
            return;
        }
        sinv.dev_val = n;
        __atomic_store_n(&sinv.dev_op, add ? 7 : 8, __ATOMIC_RELEASE);
        control_field_int(r, "rupees", n);
        return;
    }
    if (argc >= 3 && !strcmp(argv[2], "status")) {
        int32_t life = 0, koroks = 0;
        float stam = 0.0f;
        gdt_get_s32("MaxHartValue", &life);
        sinv_gdt_get_f32("StaminaMax", &stam);
        gdt_get_s32("HiddenKorok_Number", &koroks);
        uint64_t pinfo = player_info_ptr();
        float pi_life = in_guest(pinfo) ? LDF32(pinfo + HUD_PI_LIFE_MAX) : 0.0f;
        float pi_stam = in_guest(pinfo) ? LDF32(pinfo + HUD_PI_STAMINA_MAX) : 0.0f;
        control_field_int(r, "prog", coop_net_share_prog());
        control_field_int(r, "inv", coop_net_share_inv());
        control_field_int(r, "max_life", life);
        control_field_num(r, "pi_max_life", pi_life);
        control_field_num(r, "max_stamina", stam);
        control_field_num(r, "pi_max_stamina", pi_stam);
        control_field_int(r, "orbs", pouch_count_of("Obj_DungeonClearSeal"));
        control_field_int(r, "queued", sinv.in_n);  // (2026-12-04, #39 probe) partner changes not applied yet
        if (sinv.in_n) control_field_str(r, "queued_first", sinv.in_q[0].name);
        control_field_int(r, "korok_seeds", pouch_count_of("Obj_KorokNuts"));
        control_field_int(r, "korok_num", koroks);
        int32_t pz[3] = {0, 0, 0};
        for (int i = 0; i < 3; i++) gdt_get_s32(sinv_pouch_flag[i], &pz[i]);
        control_field_int(r, "pouch_weapons", pz[0]);  // (POUCHSHARE)
        control_field_int(r, "pouch_bows", pz[1]);
        control_field_int(r, "pouch_shields", pz[2]);
        int32_t rupees = 0;
        gdt_get_s32("CurrentRupee", &rupees);
        control_field_int(r, "rupees", rupees);
        control_field_int(r, "share_rupees", coop_net_share_rupees());
        control_field_int(r, "shared_story", coop_net_shared_story());  // (111) the host's options as this game uses them
        control_field_int(r, "player_damage", coop_net_player_damage());
        control_field_int(r, "liveworld", coop_net_liveworld());
        control_field_int(r, "lwhits", coop_net_lwhits());
        control_field_int(r, "hostsave", coop_net_hostsave());  // (118)
        control_field_int(r, "arena", coop_net_arena());
        return;
    }
    if (argc >= 5 && !strcmp(argv[2], "pouch")) {  // (POUCHSHARE) dev: pouch weapon|bow|shield <n>
        int32_t n = atoi(argv[4]);
        if (n < 4 || n > 20 || (strcmp(argv[3], "weapon") && strcmp(argv[3], "bow") && strcmp(argv[3], "shield"))) {
            control_fail(r, "Usage: coop sharedinv pouch weapon|bow|shield <4..20>");
            return;
        }
        snprintf(sinv.dev_name, sizeof sinv.dev_name, "%s", argv[3]);
        sinv.dev_val = n;
        __atomic_store_n(&sinv.dev_op, 9, __ATOMIC_RELEASE);
        control_field_str(r, "queued", "pouch");
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "count")) {
        control_field_int(r, "count", pouch_count_of(argv[3]));
        return;
    }
    if (argc >= 5 && (!strcmp(argv[2], "add") || !strcmp(argv[2], "sub"))) {
        int32_t n = atoi(argv[4]);
        if (n <= 0 || n > 999 || strlen(argv[3]) >= sizeof sinv.dev_name) {
            control_fail(r, "Usage: coop sharedinv add|sub <item> <1..999>");
            return;
        }
        snprintf(sinv.dev_name, sizeof sinv.dev_name, "%s", argv[3]);
        sinv.dev_val = n;
        __atomic_store_n(&sinv.dev_op, argv[2][0] == 'a' ? 1 : 2, __ATOMIC_RELEASE);
        control_field_str(r, "state", "queued");
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "hearts")) {
        int32_t q = atoi(argv[3]);
        if (q < 12 || q > 120 || (q % 4) != 0) {
            control_fail(r, "Usage: coop sharedinv hearts <12..120 step 4>");
            return;
        }
        sinv.dev_val = q;
        __atomic_store_n(&sinv.dev_op, 3, __ATOMIC_RELEASE);
        control_field_int(r, "hearts_q", q);
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "stamina")) {
        int32_t s = atoi(argv[3]);
        if (s < 1000 || s > 3000 || (s % 200) != 0) {
            control_fail(r, "Usage: coop sharedinv stamina <1000..3000 step 200>");
            return;
        }
        sinv.dev_val = s;
        __atomic_store_n(&sinv.dev_op, 4, __ATOMIC_RELEASE);
        control_field_int(r, "stamina", s);
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "korok")) {
        int32_t k = atoi(argv[3]);
        if (k < 0 || k > 900) {
            control_fail(r, "Usage: coop sharedinv korok <0..900>");
            return;
        }
        sinv.dev_val = k;
        __atomic_store_n(&sinv.dev_op, 5, __ATOMIC_RELEASE);
        control_field_int(r, "korok", k);
        return;
    }
    if (argc >= 3 && !strcmp(argv[2], "safetest")) {
        __atomic_store_n(&sinv.dev_op, 6, __ATOMIC_RELEASE);
        control_field_str(r, "state", "queued");
        return;
    }
    control_fail(r, "Usage: coop sharedinv prog|inv <0|1> | status | count <item> | add|sub <item> <n> | hearts <q> | stamina <s> | korok <n> | safetest");
}
