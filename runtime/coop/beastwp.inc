// coop/beastwp.inc - part of coop.c (included there; not a separate translation unit).
// (129, BEASTWP, GitHub #159) Dark Beast Ganon's glowing weak points, the same on both screens.
//
// The beast opens and closes its weak points in its own AI (GanonBeastSufferChanger / ForkGanonBeastWeakPointOn). The
// copy a game follows has its AI off, so no weak point ever opened there: that player saw nothing to shoot and could
// not hurt it (the report's log: every one of the 8 hits came from the player whose game ran it). Found with Ghidra:
//  - the open and living ones are bit masks in AI variables, "WeakPointActiveFlag" / "WeakPointAliveFlag" (blackboard =
//    actor+0x558; variable -> object, mask at object+8; bits 0..16 = WeakPoint00..16);
//  - 0x7000bb1da0(beast, index, AS slot base 0, ...) opens one: its target part (lock-on, arrow hits), its glow, its AS;
//    0x7000bb18c0(same) closes it. Both leave the mask alone (the AI writes it);
//  - index 0x11 is the last one, the eye: not in the mask, its state is the AS in slot 2 ("WeakPointLastOn"), its
//    target part is switched by 0x7000bb28f0 / 0x7000bb2980(beast).
// The game that runs the beast sends both masks and the eye when they change (and every BEASTWP_AGAIN_NS); the other
// game writes the masks on its copy and opens / closes its own weak points with the game's functions. An arrow at an
// open one on the copy is then a real hit there, shared by the damage totals like any other enemy hit.
// SAVAGEWIND_COOP_BEASTWP=0: off.
#define A_BB_FIND 0x70010c9e64ull
#define A_WP_OPEN 0x7000bb1da0ull
#define A_WP_CLOSE 0x7000bb18c0ull
#define A_WP_EYE_ON 0x7000bb28f0ull
#define A_WP_EYE_OFF 0x7000bb2980ull
#define ACTOR_BLACKBOARD 0x558
#define BEASTWP_AGAIN_NS 5000000000ull
#define BEASTWP_SHUT_NS 1500000000ull
static struct {
    uint32_t hash;              // the beast the other game told us about (0: none yet)
    uint32_t rx_active, rx_alive;
    bool rx_eye;
    uint64_t rx_ns;
    uint32_t tx_active, tx_alive;
    bool tx_eye;
    uint64_t tx_ns, actor;
    bool eye;                   // the eye we opened on our following copy
    uint32_t set_active, shut;  // (follower) what we last set; the ones a hit here has shut since
    uint64_t shut_ns;
    int dev_bit;                // (dev, coop beastwp <bit>) open this one on the beast we run; -1: none
} beastwp = {.dev_bit = -1};
static bool beastwp_on(void) {
    static int c = -1;
    return env_on("SAVAGEWIND_COOP_BEASTWP", &c);
}
// The object of an AI variable of this actor (its mask is at +8); 0 when it has none.
static uint64_t beastwp_var(Cpu *c, uint64_t actor, const char *name) {
    static uint64_t mem;
    uint64_t bb = LD64(actor + ACTOR_BLACKBOARD);
    if (!in_guest(bb)) return 0;
    if (!mem) mem = (uint64_t)(uintptr_t)hle_alloc(0x80);
    if (!mem) return 0;
    snprintf((char *)(uintptr_t)(mem + 0x40), 0x40, "%s", name);
    ST64(mem, LD64(A_SAFESTRING_VT_SLOT) + 0x10);
    ST64(mem + 8, mem + 0x40);
    ST64(mem + 0x10, 0);
    Cpu saved = *c;
    c->x[0] = bb, c->x[1] = mem + 0x10, c->x[2] = mem;
    guest_call(c, A_BB_FIND);
    bool ok = c->x[0] & 1;
    *c = saved;
    uint64_t slot = ok ? LD64(mem + 0x10) : 0;
    uint64_t obj = in_guest(slot) ? LD64(slot) : 0;
    return in_guest(obj) ? obj : 0;
}
static void beastwp_call(Cpu *c, uint64_t fn, uint64_t actor, int index) {
    Cpu saved = *c;
    c->x[0] = actor, c->x[1] = (uint64_t)index;
    for (int i = 2; i < 8; i++) c->x[i] = 0;
    guest_call(c, fn);
    *c = saved;
}
static void beastwp_event(const uint8_t *data, int len) {
    CoopBeastWp e;
    if (len != (int)sizeof e) return;
    memcpy(&e, data, sizeof e);
    if (!coop_beast_wp_ok(&e)) { LOG("[coop] beastwp: a bad event dropped\n"); return; }
    beastwp.hash = e.hash, beastwp.rx_active = e.active, beastwp.rx_alive = e.alive, beastwp.rx_eye = e.eye;
    beastwp.rx_ns = plat_now_ns();
}
// Every frame, after castle_frame (game thread).
static void beastwp_frame(Cpu *c) {
    if (!beastwp_on() || !local_in_world()) return;
    struct Enemy *e = NULL;
    for (int i = 0; i < enemy_count && !e; i++)
        if (enemies[i].actor && !strcmp(enemies[i].name, "Enemy_GanonBeast")) e = &enemies[i];
    if (!e || (int32_t)LD32(e->actor + ENEMY_LIFE) <= 0 || !in_guest(LD64(e->actor + ACTOR_AS))) return;
    if (beastwp.actor != e->actor) beastwp.actor = e->actor, beastwp.tx_ns = 0, beastwp.eye = false, beastwp.set_active = beastwp.shut = 0;
    uint64_t act = beastwp_var(c, e->actor, "WeakPointActiveFlag");
    uint64_t alv = beastwp_var(c, e->actor, "WeakPointAliveFlag");
    if (!act || !alv) return;  // (its AI is not set up yet)
    uint64_t now = plat_now_ns();
    uint32_t active = LD32(act + 8) & COOP_BEAST_WP_MASK, alive = LD32(alv + 8) & COOP_BEAST_WP_MASK;
    if (e->mine && !e->following) {
        int b = beastwp.dev_bit;
        beastwp.dev_bit = -1;
        if (b >= 0 && b < 17) {
            active |= 1u << b, alive |= 1u << b;
            ST32(act + 8, active), ST32(alv + 8, alive);
            beastwp_call(c, A_WP_OPEN, e->actor, b);
            LOG("[coop] beastwp: (dev) weak point %d opened\n", b);
        }
        char as[64];
        as_name_slot(c, e->actor, 2, as, sizeof as);
        bool eye = !strcmp(as, "WeakPointLastOn");
        bool same = active == beastwp.tx_active && alive == beastwp.tx_alive && eye == beastwp.tx_eye;
        if (beastwp.tx_ns && same && now - beastwp.tx_ns < BEASTWP_AGAIN_NS) return;
        CoopBeastWp ev = {.hash = e->hash, .active = active, .alive = alive, .eye = eye};
        if (!coop_net_send_event(COOP_EV_BEAST_WP, &ev, sizeof ev)) return;
        if (!same) LOG("[coop] beastwp: open %05x alive %05x eye %d: sent\n", active, alive, eye);
        beastwp.tx_active = active, beastwp.tx_alive = alive, beastwp.tx_eye = eye, beastwp.tx_ns = now;
        return;
    }
    beastwp.tx_ns = 0;
    if (!e->following) beastwp.set_active = 0;
    if (!e->following || beastwp.hash != e->hash || !beastwp.rx_ns || now - beastwp.rx_ns > 3 * BEASTWP_AGAIN_NS) return;
    int hit = beastwp.dev_bit;  // (dev, on the follower: as if our arrow had shut this one)
    beastwp.dev_bit = -1;
    if (hit >= 0 && hit < 17 && active >> hit & 1) {
        active &= ~(1u << hit), ST32(act + 8, LD32(act + 8) & ~(1u << hit));
        beastwp_call(c, A_WP_CLOSE, e->actor, hit);
        LOG("[coop] beastwp: (dev) weak point %d shut here\n", hit);
    }
    // One our own arrow just shut stays shut until the runner has counted the hit: its last message still says open, and
    // opening it again made the point flash back on (play test 2026-12-21: 00120 -> 00124 -> 00024 at each guest hit).
    uint32_t lost = beastwp.set_active & ~active;
    if (lost) beastwp.shut |= lost, beastwp.shut_ns = now;
    if (now - beastwp.shut_ns > BEASTWP_SHUT_NS) beastwp.shut = 0;
    uint32_t want = beastwp.rx_active & ~beastwp.shut, want_alive = beastwp.rx_alive & ~beastwp.shut;
    beastwp.set_active = want;
    uint32_t diff = active ^ want;
    if (alive != want_alive) ST32(alv + 8, (LD32(alv + 8) & ~COOP_BEAST_WP_MASK) | want_alive);
    if (diff) {
        ST32(act + 8, (LD32(act + 8) & ~COOP_BEAST_WP_MASK) | want);
        for (int i = 0; i < 17; i++)
            if (diff >> i & 1) beastwp_call(c, want >> i & 1 ? A_WP_OPEN : A_WP_CLOSE, e->actor, i);
        LOG("[coop] beastwp: open %05x -> %05x as in the other game\n", active, want);
    }
    if (beastwp.eye != beastwp.rx_eye) {
        beastwp.eye = beastwp.rx_eye;
        beastwp_call(c, beastwp.eye ? A_WP_OPEN : A_WP_CLOSE, e->actor, 17);
        beastwp_call(c, beastwp.eye ? A_WP_EYE_ON : A_WP_EYE_OFF, e->actor, 0);
        LOG("[coop] beastwp: the eye %s as in the other game\n", beastwp.eye ? "opens" : "closes");
    }
}
