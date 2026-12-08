// Part of runtime/coop.c (included there, same translation unit): (SWORDBOLT, GitHub #31) a metal item lying in a
// thunderstorm: the lightning's warning sparks and strike on it, seen in both games.
//
// Game facts (Ghidra 1.9.0, 2026-12-07): a lightning target manager (FUN_71010fb79c, run per frame) keeps a list
// (+0xd8 count, +0xe0 array) of per-actor objects; for each, +0x60 = the actor, +0x18 an interface (+0x28 position).
// It picks one (+0x1b0); FUN_71010f4ca0 (warning) writes target+0x1c4 and sets target+0xbc bit 0; the strike
// FUN_71010f4cfc sets target+0xbc bit 2.

#define LT_ACTOR_ELEM 0x6a8   // actor -> its element object; the lightning target is embedded in it
#define LT_ELEM_TARGET 0xd0   // (seen 2026-12-07: actor+0x6a8 = target - 0xd0 for a Weapon_Sword_001)
#define LT_FLAGS 0xbc         // u16: bit 0 warn request, 1 warning (this update), 2 strike request, 3 struck
#define LT_WARN 0x1c4         // the group's warning value (+0x194), written with the warn request
#define A_LTGT_MGR 0x7001e39fe0ull  // the target groups' manager (see ltgt_frame below)
static uint32_t lt_chosen0(void) {  // (dev log) group 0's chosen target, low 32 bits
    uint64_t mgr = LD64(A_LTGT_MGR), ga = in_guest(mgr + 0x78) && LD32(mgr + 0x68) ? LD64(mgr + 0x70) : 0;
    uint64_t g = in_guest(ga) ? LD64(ga) : 0;
    return in_guest(g + 0x1b8) ? (uint32_t)LD64(g + 0x1b0) : 0;
}

// The lightning target object of an actor, or 0. Checked: its interface (+0x18) is the object 0x40 before it.
static uint64_t lt_target_of(uint64_t actor) {
    if (!in_guest(actor + LT_ACTOR_ELEM + 8)) return 0;
    uint64_t e = LD64(actor + LT_ACTOR_ELEM), t = e + LT_ELEM_TARGET;
    if (!in_guest(e) || !in_guest(t + 0x200) || LD64(t + 0x18) != t - 0x40) return 0;
    return t;
}

// (dev) SAVAGEWIND_COOP_CHMWATCH=1: every shared drop's target object, its flags logged when they change.
static void chmwatch_frame(void) {
    static int on = -1;
    if (on < 0) on = getenv("SAVAGEWIND_COOP_CHMWATCH") && atoi(getenv("SAVAGEWIND_COOP_CHMWATCH")) > 0;
    if (!on) return;
    static struct { uint64_t actor, chm; uint32_t w[8]; } seen[DROP_MAX];
    for (int i = 0; i < drop_n; i++) {
        struct Drop *d = &drops[i];
        if (!d->actor) continue;
        int k = -1;
        for (int j = 0; j < DROP_MAX; j++) if (seen[j].actor == d->actor) { k = j; break; }
        if (k < 0) {
            for (int j = 0; j < DROP_MAX; j++) if (!seen[j].actor) { k = j; break; }
            if (k < 0) continue;
            seen[k].actor = d->actor;
            seen[k].chm = lt_target_of(d->actor);
            memset(seen[k].w, 0xff, sizeof seen[k].w);
            LOG("[coop] chmwatch: %s id %u (%s) actor %llx target object %llx\n", d->name, d->id,
                d->ours ? "ours" : "copy", (unsigned long long)d->actor, (unsigned long long)seen[k].chm);
        }
        uint64_t m = seen[k].chm;
        if (!m) continue;
        uint32_t w[8] = {LD16(m + LT_FLAGS), LD32(m + LT_WARN), (uint32_t)LD64(m + 0x208), (uint32_t)LD64(m + 0x210),
                         LD8(m + 0xe), LD8(m + 0xf), LD8(m + 0xbe), lt_chosen0()};
        if (memcmp(w, seen[k].w, sizeof w)) {
            static uint64_t t0;
            if (!t0) t0 = plat_now_ns();
            LOG("[coop] chmwatch: %s id %u (%s) t %.2f bc %04x warn %08x fx %08x %08x e %02x f %02x be %02x chosen %08x self %08x c %08x\n",
                d->name, d->id, d->ours ? "ours" : "copy", (plat_now_ns() - t0) / 1e9, w[0], w[1], w[2], w[3], w[4],
                w[5], w[6], w[7], (uint32_t)m, LD32(m + 0xc));
            memcpy(seen[k].w, w, sizeof w);
        }
    }
}

// The element-object manager (DAT_7101e39fe0; not grassfire.inc's ChemicalMgr): +0x68 count / +0x70 array of lightning target groups (FUN_71010fb460 runs
// each; FUN_71010fb79c is its lightning part). A group: +0xc8 flags (0x10 warning phase, 0x08 strike now, 0x100 metal
// targets only), +0xd8 count / +0xe0 array of target objects, +0x194 the warning value, +0x1b0 the chosen target.
// (dev) `coop ltgt [actor hex]`: the groups and their targets to the log; with an actor: that actor's target object
// becomes every group's chosen target (a test makes the storm aim at the sword).
static struct { volatile int pending; uint64_t actor; } ltgt_dev;
// A target object's position: its interface (+0x18) vtable +0x28 returns a pointer to x y z (FUN_71010f293c).
static bool ltgt_pos(Cpu *c, uint64_t o, float out[3]) {
    if (!in_guest(o + 0x200)) return false;
    uint64_t itf = LD64(o + 0x18), vt = in_guest(itf) ? LD64(itf) : 0, fn = vt >= 0x7000000000ull && vt < 0x7100000000ull ? LD64(vt + 0x28) : 0;
    if (fn < 0x7000000000ull || fn >= 0x7003000000ull) return false;
    Cpu saved = *c;
    c->x[0] = itf;
    guest_call(c, fn);
    uint64_t p = c->x[0];
    *c = saved;
    if (!in_guest(p + 12)) return false;
    memcpy(out, (void *)(uintptr_t)p, 12);
    return isfinite(out[0]) && isfinite(out[1]) && isfinite(out[2]);
}
static void ltgt_frame(Cpu *c) {
    if (!ltgt_dev.pending) return;
    ltgt_dev.pending = 0;
    uint64_t mgr = LD64(A_LTGT_MGR);
    if (!in_guest(mgr + 0x78)) { LOG("[coop] ltgt: no manager\n"); return; }
    int ng = (int)LD32(mgr + 0x68);
    uint64_t ga = LD64(mgr + 0x70);
    LOG("[coop] ltgt: manager %llx groups %d\n", (unsigned long long)mgr, ng);
    for (int g = 0; g < ng && g < 16 && in_guest(ga); g++) {
        uint64_t grp = LD64(ga + 8 * g);
        if (!in_guest(grp + 0x1b8)) continue;
        int nt = (int)LD32(grp + 0xd8);
        uint64_t ta = LD64(grp + 0xe0);
        LOG("[coop] ltgt: group %d %llx flags %08x targets %d chosen %llx warn %08x\n", g, (unsigned long long)grp,
            LD32(grp + 0xc8), nt, (unsigned long long)LD64(grp + 0x1b0), LD32(grp + 0x194));
        float me[3];
        memcpy(me, last_local.pos, sizeof me);
        float ap[3] = {0, 0, 0};
        if (ltgt_dev.actor && in_guest(ltgt_dev.actor + ACTOR_MTX + 0x30)) (void)actor_dist(ltgt_dev.actor, me, ap);
        uint64_t best = 0;
        float best_d = 3.0f;
        for (int t = 0; t < nt && t < 256 && in_guest(ta); t++) {
            uint64_t o = LD64(ta + 8 * t);
            float p[3];
            if (!ltgt_pos(c, o, p)) continue;
            float dx = p[0] - me[0], dy = p[1] - me[1], dz = p[2] - me[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
            if (d < 40.0f || (LD16(o + 0xbc) & 0x0f))
                LOG("[coop] ltgt:   target %llx at %.1f %.1f %.1f (%.0f m) bc %04x e %02x f %02x if %llx vt %llx\n",
                    (unsigned long long)o, p[0], p[1], p[2], d, LD16(o + 0xbc), LD8(o + 0xe), LD8(o + 0xf),
                    (unsigned long long)LD64(o + 0x18), (unsigned long long)LD64(LD64(o + 0x18)));
            if (ltgt_dev.actor) {
                dx = p[0] - ap[0], dy = p[1] - ap[1], dz = p[2] - ap[2];
                d = sqrtf(dx * dx + dy * dy + dz * dz);
                if (d < best_d) best_d = d, best = o;
            }
        }
        if (best) {
            ST64(grp + 0x1b0, best);
            LOG("[coop] ltgt:   actor %llx at %.1f %.1f %.1f -> target %llx (%.2f m): chosen in group %d\n",
                (unsigned long long)ltgt_dev.actor, ap[0], ap[1], ap[2], (unsigned long long)best, best_d, g);
            // (its way from the actor, for the real code)
            for (uint32_t off = 0; off < 0x1000; off += 8) {
                uint64_t q = LD64(ltgt_dev.actor + off);
                if (q == best || q == LD64(best + 0x18) || (q >= best - 0x400 && q <= best + 0x400 && q))
                    LOG("[coop] ltgt:   actor+0x%x = %llx (target %+lld)\n", off, (unsigned long long)q,
                        (long long)(q - best));
            }
        }
    }
}

// (dev) `coop ltbit <actor hex> <bits hex> <frames> [warn hex]`: OR bits into the actor's lightning target flags for
// that many frames (bit 0 + warn: the warning sparks; bit 2: a strike on it), to see what this game shows.
static struct { volatile int pending; uint64_t actor; uint32_t bits, warn; int frames; } ltbit_dev;
static void ltbit_frame(void) {
    if (ltbit_dev.frames <= 0 || ltbit_dev.pending) {
        if (ltbit_dev.pending) ltbit_dev.pending = 0, LOG("[coop] ltbit: %llx bits %x for %d frames\n",
                                                          (unsigned long long)ltbit_dev.actor, ltbit_dev.bits,
                                                          ltbit_dev.frames);
        if (ltbit_dev.frames <= 0) return;
    }
    ltbit_dev.frames--;
    uint64_t t = lt_target_of(ltbit_dev.actor);
    if (!t) { LOG("[coop] ltbit: no target object\n"); ltbit_dev.frames = 0; return; }
    if (ltbit_dev.bits & 1) ST32(t + LT_WARN, ltbit_dev.warn);
    ST16(t + LT_FLAGS, LD16(t + LT_FLAGS) | ltbit_dev.bits);
}

// ---- (SWORDBOLT, protocol 119, GitHub #31: "a sword on the ground pulls the lightning and keeps sparking, but only
// player 1 sees it") The lightning that aims at a metal object never goes through the strike request weather.inc
// shares: the target group chooses a metal object, sets its warn request every frame of the ~10 s warning (the
// object's own update shows the sparks) and then its strike request (the update creates the bolt, shockwave and fire
// on the object itself). Each game did this on its own, with its own choice of target: the partner's copy of a
// dropped sword sparked and was struck at other moments, or not at all (seen with two games: both games
// warned and struck the sword at their own times).
// Now the host's game leads for every shared drop (drops.inc, by drop id; its original or its copy): while its target
// object shows the warning (flags bit 0/1) the host sends WARN every SB_WARN_EVERY_NS with the warning value, and
// STRIKE when it is struck (bit 2/3). A guest following the host's sky puts the same requests on its own object of
// that drop (bit 0 + the warning value while a WARN is fresh; bit 2 once), so its game shows the same sparks and the
// same strike, at the same moments. The guest's own target choice leaves shared drops alone (swordbolt_elem_frame
// below hides their objects from its groups while they choose), unless the guest leads its own sky (the host far,
// LIGHTNING_NATIVE). SAVAGEWIND_COOP_SWORDBOLT=0: off (each game on its own, as before).
#define SB_WARN_EVERY_NS 250000000ull
#define SB_WARN_HOLD_NS 450000000ull    // a received WARN is applied this long (two sends lost: the sparks stop)
#define SB_STRIKE_GAP_NS 1500000000ull  // one STRIKE per strike (bit 3 lasts one update)
static int swordbolt_on_c = -1;
static struct SbDrop {
    uint32_t id;
    uint64_t warn_sent_ns, strike_sent_ns, warn_until_ns;
    float warn;
    bool strike, warning;    // (warning: logged once per warning)
} sb[DROP_MAX];

static volatile int sb_hide_on;          // (swordbolt_frame -> swordbolt_elem_frame: following the host's sky)
static uint64_t sb_hide_obj[DROP_MAX];   // (... the target objects of the shared drops)
static int sb_hide_n;
static unsigned sb_hidden_total;         // (group lists that had one taken out, for the log)

static struct SbDrop *sb_slot(uint32_t id, bool make) {
    for (int i = 0; i < DROP_MAX; i++) if (sb[i].id == id) return &sb[i];
    if (!make) return NULL;
    for (int i = 0; i < DROP_MAX; i++) if (!sb[i].id) { memset(&sb[i], 0, sizeof sb[i]); sb[i].id = id; return &sb[i]; }
    return NULL;
}
static struct Drop *sb_drop(uint32_t id) {
    for (int i = 0; i < drop_n; i++) if (drops[i].id == id && drops[i].actor) return &drops[i];
    return NULL;
}

static void swordbolt_ev(const uint8_t *data, int len) {
    if (len != (int)sizeof(CoopDropBolt) || !env_on("SAVAGEWIND_COOP_SWORDBOLT", &swordbolt_on_c) ||
        coop_net_is_host()) return;
    CoopDropBolt e;
    memcpy(&e, data, sizeof e);
    char area[96];
    if (!coop_dropbolt_ok(&e) || e.area != local_area(area, sizeof area) || !sb_drop(e.id)) return;
    struct SbDrop *s = sb_slot(e.id, true);
    if (!s) return;
    if (e.what == COOP_DROPBOLT_WARN) {
        s->warn = e.warn, s->warn_until_ns = plat_now_ns() + SB_WARN_HOLD_NS;
        if (!s->warning) s->warning = true, LOG("[coop] swordbolt: the host's storm warns the shared drop %08x: sparks here too\n", e.id);
    } else {
        s->strike = true, s->warn_until_ns = 0, s->warning = false;
    }
}

static void swordbolt_frame(Cpu *c) {
    (void)c;
    bool on = env_on("SAVAGEWIND_COOP_SWORDBOLT", &swordbolt_on_c) && lightning_shock_orig;
    int mode = __atomic_load_n(&lightning_mode, __ATOMIC_ACQUIRE);
    bool host = on && mode == LIGHTNING_HOST, follow = on && mode == LIGHTNING_FOLLOW && !lightning_guest_alone;
    uint64_t now = plat_now_ns();
    char area[96];
    uint32_t here = host ? local_area(area, sizeof area) : 0;
    for (int i = 0; i < DROP_MAX; i++)  // (drops gone: forgotten)
        if (sb[i].id && !sb_drop(sb[i].id)) memset(&sb[i], 0, sizeof sb[i]);
    sb_hide_on = 0, sb_hide_n = 0;
    if (!host && !follow) return;
    sb_hide_on = follow;
    for (int i = 0; i < drop_n; i++) {
        struct Drop *d = &drops[i];
        uint64_t t = d->actor ? lt_target_of(d->actor) : 0;
        if (!t) continue;
        uint16_t fl = LD16(t + LT_FLAGS);
        if (host) {
            bool warn = fl & 3, strike = fl & 0xc;
            struct SbDrop *s = (warn || strike) ? sb_slot(d->id, true) : sb_slot(d->id, false);
            if (!s) continue;
            if (warn && now - s->warn_sent_ns >= SB_WARN_EVERY_NS) {
                CoopDropBolt e = {d->id, here, COOP_DROPBOLT_WARN, {0}, LDF32(t + LT_WARN)};
                if (!isfinite(e.warn) || e.warn < 0) e.warn = 0;
                if (e.warn > 64) e.warn = 64;
                if (coop_dropbolt_ok(&e) && coop_net_send_event(COOP_EV_DROPBOLT, &e, sizeof e)) {
                    s->warn_sent_ns = now;
                    if (!s->warning) s->warning = true, LOG("[coop] swordbolt: our storm warns the shared %s (%08x): told them\n", d->name, d->id);
                }
            }
            if (!warn) s->warning = false;
            if (strike && now - s->strike_sent_ns >= SB_STRIKE_GAP_NS) {
                CoopDropBolt e = {d->id, here, COOP_DROPBOLT_STRIKE, {0}, 0.0f};
                if (coop_net_send_event(COOP_EV_DROPBOLT, &e, sizeof e)) {
                    s->strike_sent_ns = now;
                    LOG("[coop] swordbolt: our storm struck the shared %s (%08x) at %.1f %.1f %.1f: told them\n", d->name,
                        d->id, d->pos[0], d->pos[1], d->pos[2]);
                }
            }
            continue;
        }
        struct SbDrop *s = sb_slot(d->id, true);
        if (!s) continue;
        if (sb_hide_n < DROP_MAX) sb_hide_obj[sb_hide_n++] = t;  // (not chosen by our own groups)
        static bool said_hidden;
        if (sb_hidden_total && !said_hidden)
            said_hidden = true, LOG("[coop] swordbolt: shared drops kept out of our own storm's choice (the host's storm leads)\n");
        if (now < s->warn_until_ns) {
            ST32(t + LT_WARN, *(uint32_t *)&s->warn);
            ST16(t + LT_FLAGS, fl | 1);
        } else if (s->warning && !s->strike) {
            s->warning = false;
        }
        if (s->strike) {
            s->strike = false;
            ST16(t + LT_FLAGS, LD16(t + LT_FLAGS) | 4);
            LOG("[coop] swordbolt: the host's storm struck the shared %s (%08x): struck here too\n", d->name, d->id);
        }
    }
}

// (SWORDBOLT) The guest's own groups must not choose a shared drop: its object's flags are rebuilt by the game every
// frame (+0xc, +0xbe: a "not a target" mark written by us does not last until the choice), so the objects of the
// shared drops are taken out of every group's target list while the groups run (FUN_71010f9600) and put back right
// after. That call is inside FUN_71012832a4, the element system's frame step (reached through a function table, so it
// can be replaced): the replacement makes the same four calls, and the list change sits between the third and fourth.
// FUN_71010fb79c drops a chosen target that is not in the list, so a choice made earlier ends too.
#define A_ELEM_FRAME 0x70012832a4ull     // x0 unused: loads the two managers itself
#define A_ELEM_PRE 0x70010f9584ull       // (DAT_7101e39fe0)
#define A_WEATHER_ELEM 0x7001436150ull   // (DAT_7101e57580)
#define A_ELEM_GROUPS 0x70010f9600ull    // (DAT_7101e39fe0): every group, the lightning choice among them
#define A_WEATHER_ELEM_POST 0x700143615cull  // (DAT_7101e57580)
#define A_WEATHER_MGR_PTR 0x7001e57580ull
#define SB_HIDE_MAX 512
static bool avatarbolt_on(void);  // (avatarbolt.inc, AVATARBOLT: strikes on our own Link's gear shared)
static void avatarbolt_after_groups(Cpu *c);
static void swordbolt_elem_frame(Cpu *c) {
    static struct { uint64_t list; int n; uint64_t saved[SB_HIDE_MAX]; } g[16];
    int ng_saved = 0;
    static bool said;
    if (!said) said = true, LOG("[coop] swordbolt: element frame step replaced (first call)\n");
    c->x[0] = LD64(A_LTGT_MGR);
    guest_call(c, A_ELEM_PRE);
    c->x[0] = LD64(A_WEATHER_MGR_PTR);
    guest_call(c, A_WEATHER_ELEM);
    if (sb_hide_on && sb_hide_n) {
        uint64_t mgr = LD64(A_LTGT_MGR);
        int ng = in_guest(mgr + 0x78) ? (int)LD32(mgr + 0x68) : 0;
        uint64_t ga = ng > 0 ? LD64(mgr + 0x70) : 0;
        for (int k = 0; k < ng && k < 16 && in_guest(ga); k++) {
            uint64_t grp = LD64(ga + 8 * k), list = in_guest(grp + 0x1b8) ? LD64(grp + 0xe0) : 0;
            int n = list ? (int)LD32(grp + 0xd8) : 0;
            if (n <= 0 || n > SB_HIDE_MAX || !in_guest(list + 8 * n)) continue;
            int keep = 0;
            for (int i = 0; i < n; i++) g[ng_saved].saved[i] = LD64(list + 8 * i);
            for (int i = 0; i < n; i++) {
                uint64_t o = g[ng_saved].saved[i];
                bool hide = false;
                for (int j = 0; j < sb_hide_n; j++) if (o == sb_hide_obj[j]) hide = true;
                if (!hide) ST64(list + 8 * keep++, o);
            }
            if (keep == n) continue;
            ST32(grp + 0xd8, (uint32_t)keep);
            g[ng_saved].list = grp, g[ng_saved].n = n;
            ng_saved++;
            sb_hidden_total++;
        }
    }
    c->x[0] = LD64(A_LTGT_MGR);
    guest_call(c, A_ELEM_GROUPS);
    for (int k = 0; k < ng_saved; k++) {  // (the lists as they were; the groups do not change them in this call)
        uint64_t grp = g[k].list, list = LD64(grp + 0xe0);
        for (int i = 0; i < g[k].n; i++) ST64(list + 8 * i, g[k].saved[i]);
        ST32(grp + 0xd8, (uint32_t)g[k].n);
    }
    avatarbolt_after_groups(c);  // (AVATARBOLT: this frame's choice made; a strike on our own Link's gear goes out)
    c->x[0] = LD64(A_WEATHER_MGR_PTR);
    guest_call(c, A_WEATHER_ELEM_POST);
}
static void swordbolt_hooks_init(void) {  // (also for AVATARBOLT: it watches the groups' strikes in the same step)
    if (!env_on("SAVAGEWIND_COOP_SWORDBOLT", &swordbolt_on_c) && !avatarbolt_on()) return;
    if (!dispatch_lookup(A_ELEM_FRAME) || !dispatch_lookup(A_ELEM_PRE) || !dispatch_lookup(A_WEATHER_ELEM) ||
        !dispatch_lookup(A_ELEM_GROUPS) || !dispatch_lookup(A_WEATHER_ELEM_POST)) {
        LOG("[coop] swordbolt: element frame functions unavailable (the guest's own storm may aim at shared drops)\n");
        return;
    }
    hle_override(A_ELEM_FRAME, swordbolt_elem_frame, "coop swordbolt element frame");
}
