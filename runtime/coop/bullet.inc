// Part of runtime/coop.c (included there, same translation unit):
// (2026-12-04, BULLETTIME, issue #43) Slow motion (Flurry Rush, bow aimed in mid-air) shared with the close partners.
// The game's clock ksys::VFR (runtime/hle/framepace.c, g_vfr_obj) keeps a table of time speed multipliers: VFR+0x78
// their count, +0x80 the entries (0x10 bytes: +0 active (target != 1), +4 value, +8 target, +0xc a counter); each
// frame updateInterval (Ghidra 0x710151d3d0) moves every value toward its target (0x710151d518) and the core's time
// step is the smallest value among the entries in the core's mask (+0x88 for core 0; 0x710151d7e8). Slow motion is a
// target below 1 in one of the entries.
extern uint64_t g_vfr_obj;
#define BT_COUNT 0x78
#define BT_ENTRIES 0x80
#define BT_MASK 0x88

static bool bt_trace_on(void) {
    static int on = -1;
    if (on < 0) on = getenv("SAVAGEWIND_COOP_BTTRACE") && atoi(getenv("SAVAGEWIND_COOP_BTTRACE")) > 0;
    return on;
}
// (dev) SAVAGEWIND_COOP_BTTRACE=1: a line whenever the multiplier table changes
static void bt_trace_frame(void) {
    if (!bt_trace_on()) return;
    uint64_t v = g_vfr_obj;
    if (!in_guest(v)) return;
    uint32_t n = LD32(v + BT_COUNT);
    uint64_t e = LD64(v + BT_ENTRIES);
    if (!n || n > 32 || !in_guest(e)) return;
    static char last[1024];
    char s[1024];
    int k = snprintf(s, sizeof s, "count %u mask %08x:", n, LD32(v + BT_MASK));
    for (uint32_t i = 0; i < n && k < (int)sizeof s - 48; i++) {
        float val = LDF(e + i * 0x10 + 4), tgt = LDF(e + i * 0x10 + 8);
        k += snprintf(s + k, sizeof s - k, " [%u]%d %.2f>%.2f", i, LD8(e + i * 0x10), val, tgt);
    }
    if (strcmp(s, last)) {
        strcpy(last, s);
        LOG("[coop] bullet: %s\n", s);
    }
}

// Sending: our own slow motion is the smallest value among the masked entries, leaving out the one we write for a
// partner (bt.slot) so it never echoes back. Applying: the slowest close partner (same area, within BT_RANGE_M, an
// event younger than BT_STALE_NS) is written into one entry (bt.slot, BT_SLOT: one the game does not use for its own
// slow motion) with active = 1; when it ends, target 1 and the game eases it back and clears it.
// SAVAGEWIND_COOP_BULLETTIME=0: off (neither sent nor applied); SAVAGEWIND_COOP_BTSLOT=<n> another entry (dev).
#define BT_RANGE_M 50.0f
#define BT_STALE_NS 1000000000ull
#define BT_REFRESH_NS 500000000ull
// (test_bullet.sh 2026-12-04: 7 entries, core 0 mask 0x59 = entries 0, 3, 4, 6; the player's bow / Flurry Rush slow
// motion sets entries 0 and 1. Entry 6, in the mask and never seen used, is ours.)
#define BT_SLOT_DEFAULT 6
static struct {
    int slot;          // the entry we write (-1: none yet)
    bool applying;     // we hold the entry below 1
    float applied;     // the speed written
    float sent;        // the last speed sent (1: none)
    uint8_t seq;
    uint64_t sent_ns;
    struct { float speed, pos[3]; uint32_t area; uint64_t ns; } from[COOP_MAX_PLAYERS];
} bt = {-1, false, 1, 1};
static bool bullet_on(void) {
    static int on = -1;
    return env_on("SAVAGEWIND_COOP_BULLETTIME", &on);
}
static int bt_slot_index(void) {
    static int s = -2;
    if (s == -2) {
        const char *e = getenv("SAVAGEWIND_COOP_BTSLOT");
        s = e && *e ? atoi(e) : BT_SLOT_DEFAULT;
    }
    return s;
}
// Our own time speed: 1 when not slowed
static float bt_local_speed(uint64_t v) {
    uint32_t n = LD32(v + BT_COUNT), mask = LD32(v + BT_MASK);
    uint64_t e = LD64(v + BT_ENTRIES);
    if (!n || n > 32 || !in_guest(e)) return 1;
    float m = 1;
    for (uint32_t i = 0; i < n; i++) {
        if (!(mask & (1u << i)) || ((int)i == bt.slot && bt.applying)) continue;
        float val = LDF(e + i * 0x10 + 4);
        if (isfinite(val) && val < m) m = val;
    }
    return m < 0.02f ? 0.02f : m;
}
static void bullet_ev(const uint8_t *data, int len, int origin) {
    CoopBullet e;
    if (!bullet_on() || len != (int)sizeof e || origin < 0 || origin >= COOP_MAX_PLAYERS) return;
    memcpy(&e, data, sizeof e);
    if (!coop_bullet_ok(&e)) return;
    bool start = bt.from[origin].speed >= 0.99f || plat_now_ns() - bt.from[origin].ns > BT_STALE_NS;
    bt.from[origin].speed = e.speed, bt.from[origin].area = e.area, bt.from[origin].ns = plat_now_ns();
    memcpy(bt.from[origin].pos, e.pos, sizeof e.pos);
    if (start && e.speed < 0.99f)
        LOG("[coop] bullet: player %d in slow motion (speed %.2f)\n", origin, e.speed);
}
static void bt_write(uint64_t v, float speed, bool hold) {
    int s = bt.slot;
    uint32_t n = LD32(v + BT_COUNT);
    uint64_t e = LD64(v + BT_ENTRIES);
    if (s < 0 || (uint32_t)s >= n || !in_guest(e) || !(LD32(v + BT_MASK) & (1u << s))) return;
    uint64_t p = e + (uint64_t)s * 0x10;
    if (hold) {
        // value and target both: the game's easing (0x710151d518) returns at once when they match, so set active too
        float f = speed;
        memcpy((void *)(uintptr_t)(p + 4), &f, 4);
        memcpy((void *)(uintptr_t)(p + 8), &f, 4);
        ST8(p, 1);
    } else {
        float one = 1;
        memcpy((void *)(uintptr_t)(p + 8), &one, 4);  // (the game eases the value back to 1 and clears active)
    }
}
static void bullet_frame(Cpu *c) {
    (void)c;
    uint64_t v = g_vfr_obj;
    if (!bullet_on() || !in_guest(v)) return;
    uint64_t now = plat_now_ns();
    bool inw = local_in_world();
    float me[3] = {0};
    char abuf[96];
    uint32_t here = inw && player_pos(me) ? local_area(abuf, sizeof abuf) : 0;
    // send ours
    float mine = here ? bt_local_speed(v) : 1;
    if (mine > 0.99f) mine = 1;
    bool changed = fabsf(mine - bt.sent) > 0.04f || (mine == 1) != (bt.sent == 1);
    if (here && (changed || (mine < 1 && now - bt.sent_ns > BT_REFRESH_NS))) {
        CoopBullet e;
        memset(&e, 0, sizeof e);
        e.area = here, e.speed = mine, e.seq = ++bt.seq;
        memcpy(e.pos, me, sizeof me);
        if (coop_bullet_ok(&e) && coop_net_send_event(COOP_EV_BULLET, &e, sizeof e)) {
            if ((mine < 1) != (bt.sent < 1)) LOG("[coop] bullet: our slow motion %s (speed %.2f)\n", mine < 1 ? "started" : "ended", mine);
            bt.sent = mine, bt.sent_ns = now;
        }
    }
    // apply the slowest close partner
    float want = 1;
    int who = -1;
    for (int i = 0; i < COOP_MAX_PLAYERS && here; i++) {
        if (bt.from[i].speed >= 0.99f || now - bt.from[i].ns > BT_STALE_NS || bt.from[i].area != here) continue;
        float dx = bt.from[i].pos[0] - me[0], dy = bt.from[i].pos[1] - me[1], dz = bt.from[i].pos[2] - me[2];
        if (dx * dx + dy * dy + dz * dz > BT_RANGE_M * BT_RANGE_M) continue;
        if (bt.from[i].speed < want) want = bt.from[i].speed, who = i;
    }
    if (want < 1) {
        if (bt.slot < 0) bt.slot = bt_slot_index();
        if (!bt.applying || fabsf(want - bt.applied) > 0.01f) {
            if (!bt.applying) LOG("[coop] bullet: player %d's slow motion here too (speed %.2f, entry %d)\n", who, want, bt.slot);
            bt.applying = true, bt.applied = want;
        }
        bt_write(v, want, true);  // (every frame: the game's own setter may have moved the entry)
    } else if (bt.applying) {
        bt_write(v, 1, false);
        bt.applying = false, bt.applied = 1;
        LOG("[coop] bullet: the partner's slow motion ended here\n");
    }
}
