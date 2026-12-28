// Part of runtime/coop.c (included there, same translation unit): enemies and weapons are as strong in every game.
//
// (Salon 2026-12-24, WORLDLEVEL; protocol-129 compatible via reliable event COOP_EV_WORLD_LEVEL = 60)
// The game scales placed enemies (red, blue, black, silver) and weapon bonuses from the "level sensor": points counted
// from Defeated_* counters at each stage load (Ecosystem/LevelSensor.byml). Each player had their own counters, so the
// same enemy could be black in one game and silver in the other. Now the host sends its points via COOP_EV_WORLD_LEVEL
// (4-byte uint32_t; older 129 clients ignore unknown event 60) and guests apply them to *0x7001e3b998 + 0x1d0 (+0x18).
// Nothing is written to the guest's save; leaving co-op restores the guest's own count.
// SAVAGEWIND_COOP_WORLDLEVEL=0: off.
#define A_SENSOR_OWNER 0x7001e3b998ull
static bool worldlevel_on(void) {
    static int c = -1;
    return sw_on_c(WORLDLEVEL, &c);
}
static float wl_f(uint64_t a) {
    uint32_t v = LD32(a);
    float f;
    memcpy(&f, &v, 4);
    return f;
}
static void wl_setf(uint64_t a, float f) {
    uint32_t v;
    memcpy(&v, &f, 4);
    ST32(a, v);
}
static struct { bool forced; float own; int said, host_pts; uint32_t last_peers; } wl = {.said = -1, .host_pts = -1};
static void wl_apply(uint64_t s, float pts) {
    float was = wl_f(s + 8);
    // The two factors: the ones the game used for its last count, else the table's.
    float wk = was > 0 ? wl_f(s + 0xc) / was : 0.012f, ek = was > 0 ? wl_f(s + 0x10) / was : 0.014f;
    wl_setf(s + 8, pts), wl_setf(s + 0xc, pts * wk), wl_setf(s + 0x10, pts * ek);
}
static void worldlevel_ev(const uint8_t *data, int len) {
    if (len != 4 || !worldlevel_on() || coop_net_is_host()) return;
    uint32_t v = 0;
    memcpy(&v, data, 4);
    if (v <= COOP_WORLD_LEVEL_MAX) wl.host_pts = (int)v;
}
static void worldlevel_frame(void) {
    static uint64_t next_ns;
    uint64_t now = plat_now_ns();
    if (now < next_ns) return;
    next_ns = now + 250000000ull;
    bool net = worldlevel_on() && coop_net_on();
    if (!net) wl.host_pts = -1, wl.last_peers = 0;
    uint64_t o = LD64(A_SENSOR_OWNER), s = o ? LD64(o + 0x1d0) : 0;
    if (!s) return;
    float pts = wl_f(s + 8), forced = wl_f(s + 0x18);
    if (net && coop_net_is_host() && !wl.forced) {
        if (!local_in_world()) return;  // (the count is made while a world loads)
        int v = pts >= 0 && pts <= COOP_WORLD_LEVEL_MAX ? (int)(pts + 0.5f) : -1;
        uint32_t peers = coop_net_players(5.0);
        if (v >= 0 && (wl.said != v || (peers & ~wl.last_peers))) {
            uint32_t u = (uint32_t)v;
            if (coop_net_send_event(COOP_EV_WORLD_LEVEL, &u, sizeof u)) {
                if (wl.said != v)
                    LOG("[coop] worldlevel: our world's points %d (enemy power %.2f), sent to the guests\n", v, wl_f(s + 0x10));
                wl.said = v, wl.last_peers = peers;
            }
        } else {
            wl.last_peers = peers;
        }
        return;
    }
    int want = net && !coop_net_is_host() ? wl.host_pts : -1;
    if (want >= 0) {
        if (!wl.forced) wl.own = forced < 0 ? pts : -1;
        if (wl.forced && forced == (float)want && pts == (float)want) return;
        if (!wl.forced || wl.said != want)
            LOG("[coop] worldlevel: the host's world has %d points, ours %.0f: we use the host's\n", want, wl.own);
        wl.forced = true, wl.said = want;
        wl_setf(s + 0x18, (float)want);
        wl_apply(s, (float)want);
        return;
    }
    if (wl.forced && (!net || coop_net_is_host())) {  // left the room: our own count again (the next load counts it anew)
        wl_setf(s + 0x18, -1.0f);
        if (wl.own >= 0) wl_apply(s, wl.own);
        LOG("[coop] worldlevel: our own points again\n");
        wl.forced = false, wl.said = -1;
    }
}
RT_ON_RESET(coop_worldlevel_reset) {
    memset(&wl, 0, sizeof wl);
    wl.said = -1, wl.host_pts = -1;
}
