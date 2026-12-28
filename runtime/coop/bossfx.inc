// Part of runtime/coop.c (included there, same translation unit): the bosses' attacks shown in the other game.
//
// (BOSSFX, 2026-12-24: show the host's boss attack actors — flying cubes, fireballs, beams — on partners' screens)
// Calamity Ganon and the Blights attack with actors of their own (GanonIceBullet, GanonThunder, GanonIronPile, GanonTornado, ...)
// that the boss's AI makes once, asleep, and wakes for each attack. Only the game that runs the boss has its AI, so the
// other player saw the boss play the pose and nothing else.
static volatile uint64_t bosstrace_until_ns;  // `coop bosstrace <s>` (dev)

static bool boss_prop_name(const char *n) {
    return (!strncmp(n, "Ganon", 5) && n[5]) || !strncmp(n, "SiteBoss", 8) || !strcmp(n, "EnemyGanonShockWave") ||
           !strcmp(n, "CurseGanonBeam");
}

// RE (1.9.0, 2026-12-24): a process (actor) has its state at +0x64 (PROC_STATE: 0 set up, 1 runs, 2 asleep, 3 deleted), the
// reasons it sleeps for at +0x74 (bit 10 + reason, reasons 0..3) and its state requests at +0x78 (1 delete, 2 / 8 wake up,
// 4 sleep). FUN_71015160c0(proc, reason) puts it to sleep, FUN_71015161dc(proc, reason) wakes it.
#define A_PROC_WAKE 0x70015161dcull
#define PROC_SLEEP_WHY 0x74
#define PROC_AWAKE 1
#define PROC_ASLEEP 2
static bool boss_prop_wake(Cpu *c, uint64_t a, const float m[12]) {
    if (LD8(a + PROC_STATE) != PROC_ASLEEP || LD32(A_PROC_WAKE) != 0x39419008) return false;
    memcpy((void *)(uintptr_t)(a + ACTOR_MTX), m, 48);
    memcpy((void *)(uintptr_t)(a + ACTOR_MTX2), m, 48);
    uint32_t why = LD32(a + PROC_SLEEP_WHY) >> 10 & 0xf;
    Cpu saved = *c;
    for (unsigned r = 0; r < 4; r++)
        if (why >> r & 1) {
            c->x[0] = a, c->x[1] = r;
            guest_call(c, A_PROC_WAKE);
        }
    *c = saved;
    return why != 0;
}
// `coop bosswake <name> <n> [x y z]` (dev): wakes up to n sleeping ones there
static struct { volatile int n; char name[48]; float p[3]; } bosswake;
struct BwCtx { Cpu *c; int n; };
static uint64_t bw_list[32];
static int bw_n;
static void bosswake_seen(uint64_t a, uint64_t u, const char *nm, void *ctx) {
    (void)u, (void)ctx;
    if (!strcmp(nm, bosswake.name) && LD8(a + PROC_STATE) == PROC_ASLEEP && bw_n < bosswake.n && bw_n < 32) bw_list[bw_n++] = a;
}
static void bosswake_frame(Cpu *c) {
    if (!bosswake.n) return;
    bw_n = 0;
    beam_ring(bosswake_seen, NULL);
    for (int i = 0; i < bw_n; i++) {
        float m[12] = {1, 0, 0, bosswake.p[0] + 3 * i, 0, 1, 0, bosswake.p[1], 0, 0, 1, bosswake.p[2]};
        uint32_t why = LD32(bw_list[i] + PROC_SLEEP_WHY);
        bool ok = boss_prop_wake(c, bw_list[i], m);
        LOG("[coop] bosswake %s %llx (sleeps for %x): %s\n", bosswake.name, (unsigned long long)bw_list[i], why >> 10 & 0xf,
            ok ? "woken" : "no");
    }
    if (!bw_n) LOG("[coop] bosswake: no sleeping %s\n", bosswake.name);
    bosswake.n = 0;
}

// ---- dev probe (RE): state, position and live effects of every boss attack actor, logged when they change
static bool bt_str(uint64_t v, char *out, size_t cap) {
    if (!in_guest(v) || !in_guest(v + 48)) return false;
    const char *s = (const char *)(uintptr_t)v;
    size_t n = 0;
    for (; n < cap - 1 && s[n]; n++)
        if (s[n] < 0x20 || s[n] > 0x7e) return false;
    if (n < 3 || s[n]) return false;
    memcpy(out, s, n + 1);
    return true;
}
static struct BtRow { uint64_t a; uint8_t st; float p[3]; uint64_t ui[8]; } bt_rows[512];
static int bt_dumps;
static void bosstrace_seen(uint64_t a, uint64_t u, const char *nm, void *ctx) {
    (void)u, (void)ctx;
    if (!boss_prop_name(nm)) return;
    struct BtRow *r = NULL;
    for (int i = 0; i < 512 && !r; i++)
        if (bt_rows[i].a == a || !bt_rows[i].a) r = &bt_rows[i];
    if (!r) return;
    float p[3];
    beam_mpos(a, p);
    uint8_t st = LD8(a + PROC_STATE);
    uint64_t ui = fx_user(a), w[8] = {0};
    for (int i = 0; ui && i < 8; i++) w[i] = LD64(ui + 8 * i);
    bool first = !r->a, moved = dist3(p, r->p) > 3.0f;
    if (!first && st == r->st && !moved && !memcmp(w, r->ui, sizeof w)) return;
    LOG("[coop] bosstrace %s %llx st %d->%d at %.1f %.1f %.1f ui %llx: %llx %llx %llx %llx %llx %llx %llx %llx\n", nm,
        (unsigned long long)a, first ? -1 : r->st, st, p[0], p[1], p[2], (unsigned long long)ui, (unsigned long long)w[0],
        (unsigned long long)w[1], (unsigned long long)w[2], (unsigned long long)w[3], (unsigned long long)w[4],
        (unsigned long long)w[5], (unsigned long long)w[6], (unsigned long long)w[7]);
    // (a list in the first words changed: what it points at, with every string two pointers away)
    for (int i = 1; !first && ui && i < 6 && bt_dumps < 60; i++) {
        if (w[i] == r->ui[i] || !in_guest(w[i]) || (w[i] & 7)) continue;
        bt_dumps++;
        for (uint64_t o = 0; o < 0x120; o += 8) {
            uint64_t q = w[i] - 0x40 + o;
            if (!in_guest(q)) continue;
            uint64_t v = LD64(q);
            char s[48];
            if (bt_str(v, s, sizeof s)) { LOG("[coop] bosstrace   w%d %+lld -> \"%s\"\n", i, (long long)o - 0x40, s); continue; }
            if (!in_guest(v) || (v & 7) || !in_guest(v + 0x80)) continue;
            for (uint64_t k = 0; k < 0x80; k += 8)
                if (bt_str(LD64(v + k), s, sizeof s))
                    LOG("[coop] bosstrace   w%d %+lld -> %llx +%llx -> \"%s\"\n", i, (long long)o - 0x40, (unsigned long long)v,
                        (unsigned long long)k, s);
        }
    }
    r->a = a, r->st = st, memcpy(r->p, p, 12), memcpy(r->ui, w, sizeof w);
}

// ======== the attacks in both games
// The game whose boss wakes an attack actor tells the others, 20 times a second, every one that is awake: kind, place,
// direction (unreliable, on its own datagram COOP_FX_MAGIC "SWCX"). The other game wakes its own sleeping one of that kind
// there (its boss made the same set; missing ones are created): the game's own effects, sounds and hits, on its own Link.
// What the boss steers (ice, fire, tornadoes, the spear) is put where the newest sample says; the rest runs by itself
// (the beam flies on its line, the lightning strikes, the pile stands). Gone from the list for BFX_GONE_NS: back to sleep.
// SAVAGEWIND_COOP_BOSSFX=0: off.
#define A_BOSS_PROC_SLEEP 0x70015160c0ull
#define BFX_EVERY_NS 50000000ull
#define BFX_GONE_NS 400000000ull
#define BFX_POOL_NS 2000000000ull
#define BFX_PROPS 256  // (BfxWire.id is a byte)
#define BFX_MADE_MAX 110  // made by us at once, all kinds
#define BFX_PER_PACKET 11
enum { BFX_STEER = 1 };
static const struct { const char *name; uint8_t flags; } bfx_kinds[] = {
    {"GanonIceBullet", BFX_STEER}, {"GanonFlameBall", BFX_STEER}, {"GanonPillarOfFlame", 0}, {"GanonSeaOfFlame", BFX_STEER},
    {"GanonIronPile", 0}, {"GanonThunder", 0}, {"GanonTornado", BFX_STEER}, {"GanonSpearForThrowing", BFX_STEER},
    {"GanonNormalArrow", BFX_STEER}, {"EnemyGanonShockWave", 0}, {"GanonBeam", BFX_STEER}, {"CurseGanonBeam", BFX_STEER},
    {"SiteBossSpearIceBullet", BFX_STEER}, {"SiteBossSpearShockWave", 0}, {"SiteBossSpearForThrowing", BFX_STEER},
    {"SiteBossFlameBall", BFX_STEER}, {"SiteBossBigFlameBall", BFX_STEER}, {"SiteBossSeaOfFlame", BFX_STEER},
    {"SiteBossSeaOfFlameRotate", BFX_STEER}, {"SiteBossPillarOfFlame", 0}, {"SiteBossDrawingFlameTornado", BFX_STEER},
    {"SiteBossWearFlame", BFX_STEER}, {"SiteBossSwordIronPile", 0}, {"SiteBossTornado", BFX_STEER},
    {"SiteBossNormalArrow", BFX_STEER}, {"SiteBossGaleArrow", BFX_STEER}, {"SiteBossReflectArrow", BFX_STEER},
};
#define BFX_KINDS ((int)(sizeof bfx_kinds / sizeof bfx_kinds[0]))
typedef struct { uint8_t kind, id; int16_t p[3], yaw, pitch; } BfxWire;  // p: cm from the packet's base
typedef struct { uint32_t area; uint8_t n, pool, pad[2]; float base[3]; BfxWire e[BFX_PER_PACKET]; } BfxPacket;
_Static_assert(sizeof(BfxWire) == 12 && sizeof(BfxPacket) == 20 + 12 * BFX_PER_PACKET && sizeof(BfxPacket) <= COOP_FX_MAX_BYTES,
               "boss attack wire layout");
static struct BfxProp { uint64_t a, u; uint32_t id; int8_t kind; bool seen, made, awake; uint8_t serial; uint64_t idle_ns; int show; } bprop[BFX_PROPS];  // show: bshow index + 1
static struct BfxShow { bool on, woke, ended; uint8_t pid, kind, id; int prop; uint64_t at_ns, prev_ns, woke_ns, fresh_ns; float p[3], q[3], yaw, pitch; } bshow[BFX_PROPS];
static uint8_t bfx_want[BFX_KINDS];  // how many of each kind their boss has
static uint64_t bfx_want_ns;
static uint8_t bfx_lost[BFX_KINDS];  // made ahead and gone at once (2: that kind is only made at the moment of the attack)
static int bossfx_c = -1;

static int bfx_kind(const char *nm) {
    for (int k = 0; k < BFX_KINDS; k++)
        if (!strcmp(nm, bfx_kinds[k].name)) return k;
    return -1;
}
static void bfx_scan(uint64_t a, uint64_t u, const char *nm, void *ctx) {
    (void)ctx;
    int k = nm[0] == 'G' || nm[0] == 'S' || nm[0] == 'E' || nm[0] == 'C' ? bfx_kind(nm) : -1;
    if (k < 0) return;
    int f = -1;
    for (int i = 0; i < BFX_PROPS; i++) {
        if (bprop[i].a == a && bprop[i].u == u && bprop[i].id == LD32(a + PROC_ID)) { bprop[i].seen = true; return; }
        if (f < 0 && !bprop[i].a) f = i;
    }
    if (f >= 0) bprop[f] = (struct BfxProp){.a = a, .u = u, .id = LD32(a + PROC_ID), .kind = (int8_t)k, .seen = true, .idle_ns = plat_now_ns()};
}
static void bfx_dir(uint64_t a, float *yaw, float *pitch) {
    const float *m = (const float *)(uintptr_t)(a + ACTOR_MTX);
    *yaw = atan2f(m[2], m[10]), *pitch = asinf(m[6] > 1 ? 1 : m[6] < -1 ? -1 : m[6]);
}
static void bfx_mtx(const float p[3], float yaw, float pitch, float m[12]) {
    float d[3] = {sinf(yaw) * cosf(pitch), sinf(pitch), cosf(yaw) * cosf(pitch)};
    beam_basis(d, p, m);
}
static void bfx_sleep(Cpu *c, uint64_t a) {
    if (LD8(a + PROC_STATE) != PROC_AWAKE || LD32(A_BOSS_PROC_SLEEP) != 0xa9bb7bfd) return;
    Cpu saved = *c;
    c->x[0] = a, c->x[1] = 0;
    guest_call(c, A_BOSS_PROC_SLEEP);
    *c = saved;
}
// The boss here only follows the other game's (its AI is off): what its mirrored moves still throw by themselves is not
// real. 1: such a copy, 2: a boss this game runs, 0: none.
static int bfx_boss(void) {
    int r = 0;
    for (int k = 0; k < enemy_count; k++) {
        const struct Enemy *e = &enemies[k];
        if (!e->actor || (strncmp(e->name, "Enemy_SiteBoss_", 15) && strncmp(e->name, "Enemy_Ganon", 11))) continue;
        if (strstr(e->name, "_AfterImage") || strstr(e->name, "_ChildDevice")) continue;  // (their own, each game's)
        if (!e->following) return 2;
        r = 1;
    }
    return r;
}
static void bfx_send(uint32_t area, uint64_t now) {
    static uint64_t sent_ns, pool_ns;
    static uint8_t serial;
    if (now - sent_ns < BFX_EVERY_NS) return;
    sent_ns = now;
    BfxPacket k = {0};
    k.area = area;
    for (int i = 0; i < BFX_PROPS; i++) {
        struct BfxProp *b = &bprop[i];
        bool up = b->a && LD8(b->a + PROC_STATE) == PROC_AWAKE;
        if (up && !b->awake) b->serial = ++serial;  // (each throw has its own number)
        b->awake = up;
        if (b->a && !b->show && !b->made && now - b->idle_ns > 100000000ull && LD8(b->a + PROC_STATE) == PROC_AWAKE) {
            float p[3], yaw, pitch;
            beam_mpos(b->a, p);
            bfx_dir(b->a, &yaw, &pitch);
            bool fin = isfinite(p[0]) && isfinite(p[1]) && isfinite(p[2]) && isfinite(yaw) && isfinite(pitch);
            if (fin && !k.n) memcpy(k.base, p, 12);
            if (fin && dist3(p, k.base) < 300.0f) {
                BfxWire *w = &k.e[k.n++];
                w->kind = (uint8_t)b->kind, w->id = b->serial;
                for (int j = 0; j < 3; j++) w->p[j] = (int16_t)lrintf((p[j] - k.base[j]) * 100);
                w->yaw = (int16_t)lrintf(yaw * 10000), w->pitch = (int16_t)lrintf(pitch * 10000);
            }
        }
        if (k.n && (k.n == BFX_PER_PACKET || i == BFX_PROPS - 1)) {
            coop_net_send_fx((const uint8_t *)&k, sizeof k);
            for (int j = 0; bosstrace_until_ns > now && j < k.n; j++)
                LOG("[coop] bossfx: sent %s #%u\n", bfx_kinds[k.e[j].kind].name, k.e[j].id);
            memset(k.e, 0, sizeof k.e), k.n = 0;
        }
    }
    if (now - pool_ns < BFX_POOL_NS) return;
    pool_ns = now;
    uint8_t cnt[BFX_KINDS] = {0};
    bool any = false;
    for (int i = 0; i < BFX_PROPS; i++)
        if (bprop[i].a && !bprop[i].made && cnt[bprop[i].kind] < 32) cnt[bprop[i].kind]++, any = true;
    if (!any) return;
    memset(&k, 0, sizeof k);
    k.area = area, k.pool = 1;
    drop_me(k.base);
    memcpy(k.e, cnt, sizeof cnt);
    coop_net_send_fx((const uint8_t *)&k, sizeof k);
}
static void bfx_take(uint32_t area, uint64_t now) {
    uint8_t buf[COOP_FX_MAX_BYTES];
    int pid, len;
    while (coop_net_pop_fx(&pid, buf, &len)) {
        BfxPacket k;
        if (len != (int)sizeof k) continue;
        memcpy(&k, buf, sizeof k);
        if (k.area != area || k.n > BFX_PER_PACKET || !isfinite(k.base[0]) || !isfinite(k.base[1]) || !isfinite(k.base[2])) continue;
        float me[3];
        drop_me(me);
        if (dist3(me, k.base) > 500.0f) continue;  // (their boss is far: nothing to see here)
        if (k.pool) {
            memcpy(bfx_want, k.e, sizeof bfx_want), bfx_want_ns = now;
            // (Ganon makes these at the first throw only: ready here before it)
            static const struct { const char *name; uint8_t n; } later[] = {{"GanonIronPile", 18}, {"GanonThunder", 18}, {"GanonNormalArrow", 6}, {"GanonSpearForThrowing", 1}};
            for (int i = 0; i < 4 && bfx_want[0]; i++) {
                uint8_t *w = &bfx_want[bfx_kind(later[i].name)];
                if (*w < later[i].n) *w = later[i].n;
            }
            continue;
        }
        for (int i = 0; i < k.n; i++) {
            const BfxWire *w = &k.e[i];
            if (w->kind >= BFX_KINDS) continue;
            struct BfxShow *s = NULL, *f = NULL;
            for (int j = 0; j < BFX_PROPS && !s; j++) {
                if (bshow[j].on && bshow[j].pid == pid && bshow[j].id == w->id && bshow[j].kind == w->kind) s = &bshow[j];
                else if (!bshow[j].on && !f) f = &bshow[j];
            }
            float p[3];
            for (int j = 0; j < 3; j++) p[j] = k.base[j] + w->p[j] * 0.01f;
            if (!s) {
                if (!(s = f)) continue;
                *s = (struct BfxShow){.on = true, .pid = (uint8_t)pid, .kind = w->kind, .id = w->id, .prop = -1};
                memcpy(s->p, p, 12), s->at_ns = now;
            }
            memcpy(s->q, s->p, 12), s->prev_ns = s->at_ns;
            memcpy(s->p, p, 12), s->at_ns = now;
            s->yaw = w->yaw * 1e-4f, s->pitch = w->pitch * 1e-4f;
        }
    }
}
static void bossfx_run(Cpu *c, uint64_t now) {
    char area_s[96];
    uint32_t area = local_area(area_s, sizeof area_s);
    static uint32_t was_area;
    static bool said;
    if (area != was_area) memset(bshow, 0, sizeof bshow), memset(bfx_want, 0, sizeof bfx_want), was_area = area;
    for (int i = 0; i < BFX_PROPS; i++) bprop[i].seen = false;
    beam_ring(bfx_scan, NULL);
    for (int i = 0; i < BFX_PROPS; i++)
        if (bprop[i].a && !bprop[i].seen) {
            if (bprop[i].show) bshow[bprop[i].show - 1].prop = -1, bshow[bprop[i].show - 1].ended = true;
            else if (bprop[i].made && now - bprop[i].idle_ns < 10000000000ull && bfx_lost[bprop[i].kind] < 2)
                if (++bfx_lost[bprop[i].kind] == 2) LOG("[coop] bossfx: %s does not wait here: made when it is needed\n", bfx_kinds[bprop[i].kind].name);
            memset(&bprop[i], 0, sizeof bprop[i]);
        }
    if (bfx_boss() == 1) {
        for (int i = 0; i < BFX_PROPS; i++)
            if (bprop[i].a && !bprop[i].show && !bprop[i].made && now - bprop[i].idle_ns > 1000000000ull) bfx_sleep(c, bprop[i].a);
    } else bfx_send(area, now);
    bfx_take(area, now);
    // ---- theirs, shown here
    int busy = 0;
    for (int i = 0; i < BFX_PROPS; i++) {
        struct BfxShow *s = &bshow[i];
        if (!s->on) continue;
        busy++;
        struct BfxProp *b = s->prop >= 0 ? &bprop[s->prop] : NULL;
        if (now - s->at_ns > BFX_GONE_NS) {
            if (b) {
                if (bfx_kinds[s->kind].flags & BFX_STEER) bfx_sleep(c, b->a);
                b->show = 0, b->idle_ns = now;
            }
            s->on = false;
            continue;
        }
        if (s->ended) continue;
        if (!b) {
            for (int j = 0; j < BFX_PROPS && s->prop < 0; j++)
                if (bprop[j].a && bprop[j].kind == s->kind && !bprop[j].show && LD8(bprop[j].a + PROC_STATE) == PROC_ASLEEP) s->prop = j;
            int room = 0, f = -1;
            for (int j = 0; j < BFX_PROPS; j++)
                if (!bprop[j].a) room++, f = j;
            // none waits here (their boss makes that kind at each throw, or more of them than we had ready): made now
            if (s->prop < 0 && room > 4 && !spawn_hold()) {
                uint64_t a = spawn_now(c, bfx_kinds[s->kind].name, s->p);
                if (!a) { s->ended = true; continue; }
                bprop[f] = (struct BfxProp){.a = a, .u = LD64(a + PROC_UNIT), .id = LD32(a + PROC_ID), .kind = (int8_t)s->kind, .made = true, .idle_ns = now};
                s->prop = f, s->fresh_ns = now;
            }
            if (s->prop < 0) continue;
            b = &bprop[s->prop], b->show = i + 1;
        }
        float m[12];
        if (!s->woke && s->fresh_ns && LD8(b->a + PROC_STATE) != PROC_ASLEEP) {  // (made now: it sets itself up, and may start by itself)
            if (LD8(b->a + PROC_STATE) == PROC_AWAKE) s->woke = true, s->woke_ns = now;
            else if (now - s->fresh_ns > 2000000000ull) s->ended = true, b->show = 0, s->prop = -1;
            if (!s->woke) continue;
        }
        if (!s->woke) {
            bfx_mtx(s->p, s->yaw, s->pitch, m);
            s->woke = boss_prop_wake(c, b->a, m), s->woke_ns = now;
            if (!said) said = true, LOG("[coop] bossfx: their boss's %s wakes here too (%s)\n", bfx_kinds[s->kind].name, s->woke ? "ok" : "refused");
            if (!s->woke) s->ended = true, b->show = 0, s->prop = -1;
            continue;
        }
        if (LD8(b->a + PROC_STATE) == PROC_ASLEEP && now - s->woke_ns > 300000000ull) {  // (it ended by itself)
            b->show = 0, b->idle_ns = now, s->prop = -1, s->ended = true;
            continue;
        }
        if (!(bfx_kinds[s->kind].flags & BFX_STEER)) continue;
        float dt = (float)(s->at_ns - s->prev_ns) / 1e9f, t = dt > 0.01f ? (float)(now - s->at_ns) / 1e9f / dt : 0, p[3];
        if (t > 1.5f) t = 1.5f;
        for (int j = 0; j < 3; j++) p[j] = s->p[j] + (s->p[j] - s->q[j]) * t;
        bfx_mtx(p, s->yaw, s->pitch, m);
        memcpy((void *)(uintptr_t)(b->a + ACTOR_MTX), m, 48);
        memcpy((void *)(uintptr_t)(b->a + ACTOR_MTX2), m, 48);
    }
    // (one nobody steers any more and that did not go back to sleep by itself)
    int boss = bfx_boss();
    for (int i = 0; i < BFX_PROPS && boss != 2; i++)
        if (bprop[i].a && !bprop[i].show && (bprop[i].made || boss == 1) && now - bprop[i].idle_ns > 5000000000ull) bfx_sleep(c, bprop[i].a);
    // ---- the set their boss has: what is missing here is made ahead (one every 0.1 s), and dropped when our own boss
    // brought its own set or when long unused
    static uint64_t made_ns, first_ns;
    uint8_t cnt[BFX_KINDS] = {0}, own[BFX_KINDS] = {0};
    int mine = 0, spare = 0;
    for (int i = 0; i < BFX_PROPS; i++) {
        if (!bprop[i].a) { spare++; continue; }
        cnt[bprop[i].kind]++, own[bprop[i].kind] += !bprop[i].made, mine += bprop[i].made;
    }
    bool want = now - bfx_want_ns < 10000000000ull;
    if (!want) first_ns = 0;
    else if (!first_ns) first_ns = now;
    if ((int64_t)(now - made_ns) < 100000000ll) return;
    for (int i = 0; i < BFX_PROPS; i++) {
        struct BfxProp *b = &bprop[i];
        if (!b->a || !b->made || b->show) continue;
        if ((!want || own[b->kind] < bfx_want[b->kind] || !bfx_want[b->kind] || LD8(b->a + PROC_STATE) != PROC_ASLEEP) && now - b->idle_ns < 60000000000ull) continue;
        despawn_now(c, b->a, ACTOR_DELETE_REASON);
        memset(b, 0, sizeof *b);
        made_ns = now;
        return;
    }
    (void)busy;
    if (!want || now - first_ns < 5000000000ull || spawn_hold() || spare < 8 || mine >= BFX_MADE_MAX) return;
    for (int k = 0; k < BFX_KINDS; k++) {
        if (cnt[k] >= bfx_want[k] || bfx_want[k] > 32 || bfx_lost[k] >= 2 || spawn_gap_busy(bfx_kinds[k].name)) continue;
        float at[3];
        drop_me(at);
        at[1] -= 60.0f;
        uint64_t a = spawn_now(c, bfx_kinds[k].name, at);
        made_ns = now;
        if (!a) {
            LOG("[coop] bossfx: %s could not be made here\n", bfx_kinds[k].name);
            made_ns = now + 2000000000ull;
            return;
        }
        if (cnt[k] + 1 == bfx_want[k]) LOG("[coop] bossfx: %d %s ready here\n", bfx_want[k], bfx_kinds[k].name);
        for (int i = 0; i < BFX_PROPS; i++)
            if (!bprop[i].a) {
                bprop[i] = (struct BfxProp){.a = a, .u = LD64(a + PROC_UNIT), .id = LD32(a + PROC_ID), .kind = (int8_t)k, .made = true, .idle_ns = now};
                break;
            }
        return;
    }
}
static void bossfx_frame(Cpu *c) {
    uint64_t now = plat_now_ns();
    bosswake_frame(c);
    if (bosstrace_until_ns && now < bosstrace_until_ns && local_in_world()) beam_ring(bosstrace_seen, NULL);
    if (sw_on_c(BOSSFX, &bossfx_c) && local_in_world() && player_info_ptr() && (coop_net_players(5.0) & ~(1u << (coop_net_my_id() & 31))))
        bossfx_run(c, now);
}
