// Part of runtime/coop.c (included there, same translation unit).
// (FOODBUFF, 2026-12-26, GitHub #192: optional shared food/elixir status effects)
// With Shared inventory + "Share food effects" (host option, off by default), when any player gains or refreshes a
// timed food/elixir status effect (Cold/Hot/Electric/Fireproof resistance, Attack/Defence/Speed/Stealth up), their
// game sends COOP_EV_FOODBUFF (58) and partners apply the same buff via BOTW's own Player::applyPendingCookEffects
// (0x7000cf05f0) after staging it into Player+0x1180..0x11ec under mutex Player+0x1140.
// Extra yellow hearts (LifeMaxAdd) and stamina (EnergyMaxAdd) stay per-player. SAVAGEWIND_COOP_FOODBUFF=0: off.

#define A_BUFF_CLEAR_PENDING  0x7000cbfa9cull
#define A_BUFF_APPLY_PENDING  0x7000cf05f0ull
#define A_BUFF_MTX_LOCK       0x7000eaff08ull
#define A_BUFF_MTX_UNLOCK     0x7000eaff18ull
#define BUFF_MTX_OFF          0x1140ull
#define FOODBUFF_SLOTS        12

static const struct {
    const char *name;
    uint32_t live_lvl_off;
    uint32_t live_time_off;
    uint32_t stage_lvl_off;
    uint32_t stage_time_off;
    bool stage_float;
} foodbuff_slots[FOODBUFF_SLOTS] = {
    {"Speed",           0x1ff0, 0x1edc, 0x1180, 0x1184, true},
    {"SwimSpeed",       0x1ff4, 0x1ee8, 0x1188, 0x118c, true},
    {"ClimbSpeed",      0x1ff8, 0x1ef4, 0x1190, 0x1194, true},
    {"Attack",          0x2004, 0x1f18, 0x11a8, 0x11ac, false},
    {"Defence",         0x2008, 0x1f24, 0x11b0, 0x11b4, false},
    {"HotResist",       0x200c, 0x1f30, 0x11b8, 0x11bc, false},
    {"ColdResist",      0x2010, 0x1f3c, 0x11c0, 0x11c4, false},
    {"Fireproof",       0x2014, 0x1f48, 0x11c8, 0x11cc, false},
    {"FreezeResist",    0x2018, 0x1f54, 0x11d0, 0x11d4, false},
    {"ElectricResist",  0x201c, 0x1f60, 0x11d8, 0x11dc, false},
    {"LightningResist", 0x2020, 0x1f6c, 0x11e0, 0x11e4, false},
    {"Stealth",         0x2024, 0x1f78, 0x11e8, 0x11ec, false},
};

static struct {
    bool synced_init;
    bool seeded;
    int32_t prev_lvl[FOODBUFF_SLOTS];
    float prev_time[FOODBUFF_SLOTS];
    uint64_t opt_last_ns;
    int opt_last_sent;
    uint64_t rx_guard_ns;
    int rx_guard_slot;
    int32_t rx_guard_lvl;
    struct {
        bool pending;
        uint8_t slot;
        int32_t lvl;
        float dur;
    } rx;
    struct {
        int pending;  // 1 = status, 2 = set
        int slot;
        int32_t lvl;
        float dur;
    } dev;
} foodbuff_st = {.opt_last_sent = -1, .rx_guard_slot = -1};

RT_ON_RESET(coop_foodbuff_reset) {
    memset(&foodbuff_st, 0, sizeof foodbuff_st);
    foodbuff_st.opt_last_sent = -1;
    foodbuff_st.rx_guard_slot = -1;
}

static bool foodbuff_env_on(void) {
    static int on = -1;
    return sw_on_c(FOODBUFF, &on);
}

static bool foodbuff_on(void) {
    return foodbuff_env_on() && coop_net_share_inv() == 1 && coop_net_share_buffs() == 1;
}

static uint64_t foodbuff_player(void) {
    uint64_t pinfo = player_info_ptr();
    uint64_t pa = pinfo ? LD64(pinfo + 0x60) : 0;
    return in_guest(pa) && in_guest(pa + 0x2030) && LD8(pa + PROC_STATE) != 3 ? pa : 0;
}

static void foodbuff_call2(Cpu *c, uint64_t fn, uint64_t a0, uint64_t a1) {
    Cpu saved = *c;
    c->x[0] = a0;
    c->x[1] = a1;
    guest_call(c, fn);
    *c = saved;
}

static void foodbuff_apply_local(Cpu *c, uint64_t pa, int slot, int32_t lvl, float dur, const char *why) {
    if (slot < 0 || slot >= FOODBUFF_SLOTS || lvl <= 0 || !isfinite(dur) || dur <= 0.0f) return;
    // Clear any leftover staged buffs (handles its own lock), then stage ours under pa+0x1140, then apply via BOTW.
    foodbuff_call2(c, A_BUFF_CLEAR_PENDING, pa, 0);
    foodbuff_call2(c, A_BUFF_MTX_LOCK, pa + BUFF_MTX_OFF, 0);
    if (foodbuff_slots[slot].stage_float) {
        *(float *)(uintptr_t)(pa + foodbuff_slots[slot].stage_lvl_off) = (float)lvl;
    } else {
        ST32(pa + foodbuff_slots[slot].stage_lvl_off, (uint32_t)lvl);
    }
    *(float *)(uintptr_t)(pa + foodbuff_slots[slot].stage_time_off) = dur;
    foodbuff_call2(c, A_BUFF_MTX_UNLOCK, pa + BUFF_MTX_OFF, 0);
    foodbuff_call2(c, A_BUFF_APPLY_PENDING, pa, 0);
    LOG("[coop] foodbuff: applied %s lvl=%d time=%.1fs (%s) (FOODBUFF)\n",
        foodbuff_slots[slot].name, (int)lvl, dur, why);
}

static void foodbuff_snapshot(uint64_t pa) {
    for (int i = 0; i < FOODBUFF_SLOTS; i++) {
        foodbuff_st.prev_lvl[i] = (int32_t)LD32(pa + foodbuff_slots[i].live_lvl_off);
        foodbuff_st.prev_time[i] = LDF32(pa + foodbuff_slots[i].live_time_off);
    }
    foodbuff_st.seeded = true;
}

static void foodbuff_ev(const void *data, int len) {
    if (!foodbuff_env_on() || len != (int)sizeof(CoopFoodBuffEv)) return;
    CoopFoodBuffEv e;
    memcpy(&e, data, sizeof e);
    if (e.kind == COOP_FOODBUFF_OPT) {
        if (!coop_net_is_host()) coop_net_set_host_share_buffs(e.level ? 1 : 0);
        return;
    }
    if (e.kind != COOP_FOODBUFF_APPLY) return;
    if (!foodbuff_on()) return;
    if (e.slot >= FOODBUFF_SLOTS || e.level <= 0 || e.level > 10) return;
    if (!isfinite(e.duration) || e.duration <= 15.0f || e.duration > 100000.0f) return;  // (30Hz frames; 30 min = 54000)
    foodbuff_st.rx.slot = e.slot;
    foodbuff_st.rx.lvl = e.level;
    foodbuff_st.rx.dur = e.duration;
    foodbuff_st.rx.pending = true;
}

static void foodbuff_dev_frame(Cpu *c, uint64_t pa) {
    int p = __atomic_exchange_n(&foodbuff_st.dev.pending, 0, __ATOMIC_ACQ_REL);
    if (!p) return;
    if (p == 1) {
        int active = 0;
        for (int i = 0; i < FOODBUFF_SLOTS; i++) {
            int32_t l = (int32_t)LD32(pa + foodbuff_slots[i].live_lvl_off);
            float t = LDF32(pa + foodbuff_slots[i].live_time_off);
            if (l > 0 || t > 0.01f) {
                LOG("[coop] foodbuff status: [%d] %s lvl=%d time=%.1fs\n", i, foodbuff_slots[i].name, (int)l, t);
                active++;
            }
        }
        LOG("[coop] foodbuff status: active=%d on=%d (inv=%d opt=%d)\n",
            active, foodbuff_on(), coop_net_share_inv(), coop_net_share_buffs());
    } else if (p == 2) {
        foodbuff_apply_local(c, pa, foodbuff_st.dev.slot, foodbuff_st.dev.lvl, foodbuff_st.dev.dur, "dev");
    }
}

static void foodbuff_frame(Cpu *c) {
    if (!c) return;
    if (!foodbuff_st.synced_init || (coop_net_is_host() && (coop_net_share_buffs() == 1) != g_settings.coop_share_buffs)) {
        foodbuff_st.synced_init = true;
        coop_net_set_share_buffs(g_settings.coop_share_buffs);
    }
    if (!local_in_world()) { foodbuff_st.seeded = false; return; }
    uint64_t pa = foodbuff_player();
    if (!pa) return;
    foodbuff_dev_frame(c, pa);
    if (!foodbuff_env_on() || !coop_net_on() || reload_guard()) {
        foodbuff_snapshot(pa);
        return;
    }

    uint64_t now = plat_now_ns();
    // 1. Host replicates its "Share food effects" option to guests every 3 s or on change.
    if (coop_net_is_host()) {
        int cur = coop_net_share_buffs() == 1 ? 1 : 0;
        if (cur != foodbuff_st.opt_last_sent || now - foodbuff_st.opt_last_ns >= 3000000000ull) {
            CoopFoodBuffEv ev = {.kind = COOP_FOODBUFF_OPT, .level = cur};
            coop_net_send_event(COOP_EV_FOODBUFF, &ev, (int)sizeof ev);
            foodbuff_st.opt_last_sent = cur;
            foodbuff_st.opt_last_ns = now;
        }
    }

    if (!foodbuff_on()) {
        foodbuff_st.rx.pending = false;
        foodbuff_snapshot(pa);
        return;
    }

    // 2. Apply any queued partner buff.
    if (foodbuff_st.rx.pending) {
        foodbuff_st.rx.pending = false;
        foodbuff_apply_local(c, pa, foodbuff_st.rx.slot, foodbuff_st.rx.lvl, foodbuff_st.rx.dur, "partner");
        foodbuff_st.rx_guard_slot = foodbuff_st.rx.slot;
        foodbuff_st.rx_guard_lvl = foodbuff_st.rx.lvl;
        foodbuff_st.rx_guard_ns = now + 2000000000ull;
        foodbuff_snapshot(pa);
        return;
    }

    // 3. Detect newly gained or refreshed local buffs and broadcast them.
    if (!foodbuff_st.seeded) {
        foodbuff_snapshot(pa);
        return;
    }
    for (int i = 0; i < FOODBUFF_SLOTS; i++) {
        int32_t lvl = (int32_t)LD32(pa + foodbuff_slots[i].live_lvl_off);
        float t = LDF32(pa + foodbuff_slots[i].live_time_off);
        bool fresh = lvl > 0 && isfinite(t) && t > 15.0f &&
                     (lvl != foodbuff_st.prev_lvl[i] || t > foodbuff_st.prev_time[i] + 30.0f);
        foodbuff_st.prev_lvl[i] = lvl;
        foodbuff_st.prev_time[i] = t;
        if (!fresh) continue;
        if (now < foodbuff_st.rx_guard_ns && foodbuff_st.rx_guard_slot == i && foodbuff_st.rx_guard_lvl == lvl)
            continue;
        CoopFoodBuffEv ev = {.kind = COOP_FOODBUFF_APPLY, .slot = (uint8_t)i, .level = lvl, .duration = t};
        coop_net_send_event(COOP_EV_FOODBUFF, &ev, (int)sizeof ev);
        LOG("[coop] foodbuff: sent %s lvl=%d time=%.1fs (FOODBUFF)\n", foodbuff_slots[i].name, (int)lvl, t);
    }
}
