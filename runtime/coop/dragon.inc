// Part of runtime/coop.c (included there, same translation unit).
// (DRAGONSYNC, 2026-12-26, GitHub #182: cross-arrival dragon sync)
// BOTW's three sky dragons (0 = Dinraal/Fire, 1 = Naydra/Ice, 2 = Farosh/Electric) are global MapObjects stored at
// map_mgr + 0x2a8030..0x2a8040 (map_mgr = *( *(0x7001d66468) + 0x1f0 )), parked at y = -500 until scheduled.
// When one player's game has a dragon active (y >= 0), it sends COOP_EV_DRAGON with its current position; a partner
// arriving in the area whose dragons are all parked (y < 0) wakes their own MapObject + _Far twin at that spot
// (matching FUN_7100b16e8c) so both games fly the real dragon together. SAVAGEWIND_COOP_DRAGONSYNC=0: off.

#define A_DRAGON_WORLD_MGR   0x7001d66468ull
#define DRAGON_MAP_MGR_OFF   0x1f0ull
#define DRAGON_OBJ_BASE      0x2a8030ull
#define DRAGON_MTX_OFF       0x2a8048ull
#define A_DRAGON_MTX_LOCK    0x7000eaff08ull
#define A_DRAGON_MTX_UNLOCK  0x7000eaff18ull
#define A_DRAGON_FAR_TWIN    0x70010a7198ull
#define DRAGON_POS_OFF       0x5cull
#define DRAGON_WAKE_MASK     0xffeffb7bu
#define DRAGON_SYNC_MAX_DIST 2500.0f

static const char *const dragon_names[3] = {"Enemy_Dragon_Fire", "Enemy_Dragon_Ice", "Enemy_Dragon_Electric"};
static const char *const dragon_far_names[3] = {"Enemy_Dragon_Fire_Far", "Enemy_Dragon_Ice_Far", "Enemy_Dragon_Electric_Far"};

static struct {
    uint64_t last_send_ns[3];
    uint64_t last_wake_ns[3];
    struct {
        bool valid;
        float pos[3];
        uint64_t seen_ns;
    } remote[3];
    struct {
        int pending;  // 1 = status, 2 = wake
        int kind;
        float pos[3];
    } dev;
} dragon_st;

RT_ON_RESET(coop_dragon_reset) {
    memset(&dragon_st, 0, sizeof dragon_st);
}

static bool dragonsync_on(void) {
    static int on = -1;
    return sw_on_c(DRAGONSYNC, &on);
}

static uint64_t dragon_map_mgr(void) {
    uint64_t slot = in_guest(A_DRAGON_WORLD_MGR) ? LD64(A_DRAGON_WORLD_MGR) : 0;
    uint64_t wm = in_guest(slot) ? LD64(slot) : 0;
    if (!in_guest(wm)) return 0;
    uint64_t mm = LD64(wm + DRAGON_MAP_MGR_OFF);
    return in_guest(mm) && in_guest(mm + DRAGON_MTX_OFF + 0x40) ? mm : 0;
}

static uint64_t dragon_far_twin(Cpu *c, uint64_t near_obj) {
    if (!in_guest(near_obj)) return 0;
    Cpu saved = *c;
    c->x[0] = near_obj;
    guest_call(c, A_DRAGON_FAR_TWIN);
    uint64_t far_obj = c->x[0];
    *c = saved;
    return in_guest(far_obj) ? far_obj : 0;
}

static void dragon_mtx_lock(Cpu *c, uint64_t mtx, bool lock_it) {
    Cpu saved = *c;
    c->x[0] = mtx;
    guest_call(c, lock_it ? A_DRAGON_MTX_LOCK : A_DRAGON_MTX_UNLOCK);
    *c = saved;
}

static bool dragon_obj_active(uint64_t obj, float out_pos[3]) {
    if (!in_guest(obj)) return false;
    float x = LDF32(obj + DRAGON_POS_OFF);
    float y = LDF32(obj + DRAGON_POS_OFF + 4);
    float z = LDF32(obj + DRAGON_POS_OFF + 8);
    if (!isfinite(x) || !isfinite(y) || !isfinite(z) || y < 0.0f) return false;
    if (out_pos) out_pos[0] = x, out_pos[1] = y, out_pos[2] = z;
    return true;
}

// Find the live flying dragon actor's current position (prefers near actor over _Far).
static bool dragon_live_actor_pos(int kind, float out_pos[3]) {
    uint64_t pinfo = player_info_ptr(), pa = pinfo ? LD64(pinfo + 0x60) : 0;
    uint64_t start = in_guest(pa) ? LD64(pa + PROC_UNIT) : 0;
    if (!in_guest(start)) return false;
    bool found_far = false;
    float far_pos[3] = {0, 0, 0};
    uint64_t u = start, unit_vt = LD64(start);
    for (unsigned step = 0; step < 16384; step++) {
        uint64_t next = LD64(u + UNIT_NODE + 8);
        uint64_t a = LD64(u) == unit_vt ? LD64(u + UNIT_ACTOR) : 0;
        if (in_guest(a) && in_guest(a + ACTOR_MTX + 0x30) && LD32(u + UNIT_ID) == LD32(a + PROC_ID) &&
            LD8(a + PROC_STATE) != 3) {
            const char *nm = (const char *)(uintptr_t)(a + 0x1c);
            bool is_near = !strcmp(nm, dragon_names[kind]);
            bool is_far = !is_near && !strcmp(nm, dragon_far_names[kind]);
            if (is_near || is_far) {
                const float *m = (const float *)(uintptr_t)(a + ACTOR_MTX);
                if (isfinite(m[3]) && isfinite(m[7]) && isfinite(m[11]) && m[7] >= 0.0f) {
                    if (is_near) {
                        out_pos[0] = m[3], out_pos[1] = m[7], out_pos[2] = m[11];
                        return true;
                    }
                    far_pos[0] = m[3], far_pos[1] = m[7], far_pos[2] = m[11];
                    found_far = true;
                }
            }
        }
        if (!in_guest(next)) break;
        u = next - UNIT_NODE;
        if (u == start) break;
    }
    if (found_far) {
        memcpy(out_pos, far_pos, 12);
        return true;
    }
    return false;
}

static void dragon_write_pos(uint64_t obj, const float pos[3]) {
    *(float *)(uintptr_t)(obj + DRAGON_POS_OFF) = pos[0];
    *(float *)(uintptr_t)(obj + DRAGON_POS_OFF + 4) = pos[1];
    *(float *)(uintptr_t)(obj + DRAGON_POS_OFF + 8) = pos[2];
    ST32(obj, LD32(obj) & DRAGON_WAKE_MASK);
}

// Wake dragon `kind` (0..2) at `pos` using BOTW's own MapObject wake sequence (FUN_7100b16e8c).
// Only wakes when ALL 3 local dragons (and their _Far twins) are currently parked (y < 0).
static bool dragon_wake_local(Cpu *c, int kind, const float pos[3], const char *why) {
    if (kind < 0 || kind > 2) return false;
    uint64_t mm = dragon_map_mgr();
    if (!mm) return false;
    uint64_t mtx = mm + DRAGON_MTX_OFF;
    dragon_mtx_lock(c, mtx, true);
    bool any_active = false;
    for (int k = 0; k < 3; k++) {
        uint64_t o = LD64(mm + DRAGON_OBJ_BASE + (uint64_t)k * 8);
        uint64_t f = dragon_far_twin(c, o);
        if (dragon_obj_active(o, NULL) || dragon_obj_active(f, NULL)) { any_active = true; break; }
    }
    uint64_t target = LD64(mm + DRAGON_OBJ_BASE + (uint64_t)kind * 8);
    bool woke = false;
    if (!any_active && in_guest(target)) {
        dragon_write_pos(target, pos);
        uint64_t far_obj = dragon_far_twin(c, target);
        if (in_guest(far_obj)) dragon_write_pos(far_obj, pos);
        woke = true;
    }
    dragon_mtx_lock(c, mtx, false);
    if (woke) {
        LOG("[coop] dragon: woke %s at %.1f %.1f %.1f (%s) (DRAGONSYNC)\n",
            dragon_names[kind], pos[0], pos[1], pos[2], why);
    }
    return woke;
}

static void dragon_ev(const void *data, int len) {
    if (!dragonsync_on() || len != (int)sizeof(CoopDragonEv)) return;
    CoopDragonEv e;
    memcpy(&e, data, sizeof e);
    if (e.kind > 2) return;
    if (!isfinite(e.pos[0]) || !isfinite(e.pos[1]) || !isfinite(e.pos[2])) return;
    if (e.pos[1] < 0.0f || e.pos[1] > 5000.0f || fabsf(e.pos[0]) > 10000.0f || fabsf(e.pos[2]) > 10000.0f) return;
    dragon_st.remote[e.kind].valid = true;
    memcpy(dragon_st.remote[e.kind].pos, e.pos, 12);
    dragon_st.remote[e.kind].seen_ns = plat_now_ns();
}

static void dragon_dev_frame(Cpu *c) {
    int p = __atomic_exchange_n(&dragon_st.dev.pending, 0, __ATOMIC_ACQ_REL);
    if (!p) return;
    if (p == 1) {
        uint64_t mm = dragon_map_mgr();
        LOG("[coop] dragon status: map_mgr=%llx\n", (unsigned long long)mm);
        if (mm) {
            for (int k = 0; k < 3; k++) {
                uint64_t o = LD64(mm + DRAGON_OBJ_BASE + (uint64_t)k * 8);
                uint64_t f = dragon_far_twin(c, o);
                float op[3] = {0, -999, 0}, fp[3] = {0, -999, 0}, ap[3] = {0, -999, 0};
                if (in_guest(o)) op[0] = LDF32(o + DRAGON_POS_OFF), op[1] = LDF32(o + DRAGON_POS_OFF + 4), op[2] = LDF32(o + DRAGON_POS_OFF + 8);
                if (in_guest(f)) fp[0] = LDF32(f + DRAGON_POS_OFF), fp[1] = LDF32(f + DRAGON_POS_OFF + 4), fp[2] = LDF32(f + DRAGON_POS_OFF + 8);
                bool live = dragon_live_actor_pos(k, ap);
                LOG("[coop] dragon %d (%s): obj=%llx (%.1f %.1f %.1f fl=%x) far=%llx (%.1f %.1f %.1f fl=%x) live=%d (%.1f %.1f %.1f)\n",
                    k, dragon_names[k], (unsigned long long)o, op[0], op[1], op[2], in_guest(o) ? LD32(o) : 0u,
                    (unsigned long long)f, fp[0], fp[1], fp[2], in_guest(f) ? LD32(f) : 0u,
                    live, ap[0], ap[1], ap[2]);
            }
        }
    } else if (p == 2) {
        bool ok = dragon_wake_local(c, dragon_st.dev.kind, dragon_st.dev.pos, "dev");
        if (!ok) LOG("[coop] dragon: dev wake failed (another dragon already active or map_mgr missing)\n");
    }
}

static void dragon_frame(Cpu *c) {
    if (!c || !local_in_world()) return;
    dragon_dev_frame(c);
    if (!dragonsync_on() || !coop_net_on() || reload_guard()) return;
    uint64_t now = plat_now_ns();
    uint64_t mm = dragon_map_mgr();
    if (!mm) return;
    char area[64];
    local_area(area, sizeof area);
    if (strncmp(area, "MainField", 9)) return;  // (dragons live in MainField only)

    // 1. Broadcast any locally active dragon every 2 s
    bool local_any = false;
    for (int k = 0; k < 3; k++) {
        uint64_t o = LD64(mm + DRAGON_OBJ_BASE + (uint64_t)k * 8);
        uint64_t f = dragon_far_twin(c, o);
        float pos[3];
        bool act = dragon_obj_active(o, pos) || dragon_obj_active(f, pos) || dragon_live_actor_pos(k, pos);
        if (!act) continue;
        local_any = true;
        if (now - dragon_st.last_send_ns[k] >= 2000000000ull) {
            CoopDragonEv ev = {.kind = (uint32_t)k, .pos = {pos[0], pos[1], pos[2]}};
            coop_net_send_event(COOP_EV_DRAGON, &ev, (int)sizeof ev);
            dragon_st.last_send_ns[k] = now;
        }
    }
    if (local_any) return;

    // 2. If no dragon is active here, wake one that a partner has active nearby
    uint64_t pinfo = player_info_ptr();
    if (!in_guest(pinfo + 0x94)) return;
    float me[3] = {LDF32(pinfo + 0x88), LDF32(pinfo + 0x8c), LDF32(pinfo + 0x90)};
    for (int k = 0; k < 3; k++) {
        if (!dragon_st.remote[k].valid || now - dragon_st.remote[k].seen_ns > 5000000000ull) continue;
        if (now - dragon_st.last_wake_ns[k] < 30000000000ull) continue;
        if (dist3(me, dragon_st.remote[k].pos) > DRAGON_SYNC_MAX_DIST) continue;
        if (dragon_wake_local(c, k, dragon_st.remote[k].pos, "partner")) {
            dragon_st.last_wake_ns[k] = now;
            break;
        }
    }
}
