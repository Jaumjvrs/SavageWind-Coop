// Part of runtime/coop.c (included there, same translation unit): (107, WEAPONSYNC) an enemy's weapons, the same in
// every game.
// Split test 2026-12-03 (the same code without ONEWORLD): a Bokoblin took a bow off a log in player 1's game and shot;
// when it changed hands, player 2's copy had never taken it ("NoWeaponAttack", then "Catch" for another weapon). Each
// game runs its own pickups; nothing carried them over.
// Facts (1.9.0; a dev probe and Ghidra, 2026-12-03):
//  - an enemy's equipment list: a pointer at actor+0xc40 to links {proc unit, id} of 0x10 bytes, one per slot (count
//    at +0xc38). Slot 0 is the weapon in hand (a sword or a bow), slot 1 the shield. Probe: Bokoblin 2181188996 went
//    "Catch" and slot 0 became the Weapon_Bow_004 it had run to (target link at +0xea8).
//  - its creation of the map's EquipItem1..6 (FUN_710058f9f0, which reads them through vtable slot 0x578): the weapon
//    is made with 0x700121c960(name, actor matrix (actor+0x398), heap, w3 0/1, 0, w5 -1, x6 params or 0, s0 = float
//    at actor+0x418) - it returns the actor - and equipped with vtable slot 0x520 (0x700057d864 in every enemy vtable seen:
//    attach, then the link written to the list above).
// So the game that runs an enemy sends what slots 0-1 hold when it changes (COOP_EV_ENEMY_WEAPON; "" when the
// weapon it had sent was dropped) and again when the other game loads that enemy. The other game gives its following
// copy the same weapon the way the map's equipment is given: its own weapon in that slot deleted first (a frame
// apart), then the named one made and equipped. A dropped weapon is deleted from the copy only when it is the one
// last received for that slot. Limits: the weapon the owner's enemy took (off a stand, a log or the ground) still lies
// there in the other game; slots 2-5 are not synced; run-time enemies and animals are left alone.
// SAVAGEWIND_COOP_WEAPONSYNC=0 turns it off (both sides: no sending, received weapons ignored).
// (automatic split test 2026-12-03) Two gaps: (1) a Bokoblin took a sword and shield in the guest's game while the
// host was 128 m away (camp not loaded there); when the host came, its game ran that enemy at once - the weapons
// received waited for a following copy that never was - and it fought with NoWeaponAttack, while (2) another
// Bokoblin there took the same sword and shield off the stand, still there in the host's world. So: (1) the game
// that runs an enemy also gives it a weapon received for an empty slot after its own last send (ours wins otherwise);
// (2) the event names the placed weapon the enemy picked up (its map HashId, `taken`), and the other game removes
// its own one - also when it loads later - the way gone.inc removes a broken thing (0x7001524598: the map object
// does not make it again), unless one of its enemies holds it. SAVAGEWIND_COOP_WEAPONTAKE=0: neither.
#define EW_SLOTS 2
#define EW_LIST 0xc40
#define EW_LIST_N 0xc38
#define EW_CREATE_ARG 0x418
#define EW_VT_EQUIP 0x520
#define A_CREATE_WEAPON 0x700121c960ull
#define A_EQUIP_WEAPON 0x700057d864ull
#define EW_SCAN_NS 250000000ull
#define EW_RETRY_NS 2000000000ull
#define EW_DELETE_WAIT_NS 300000000ull
#define EW_TRIES 3
static int weaponsync_c = -1;
static bool weaponsync_on(void) { return env_on("SAVAGEWIND_COOP_WEAPONSYNC", &weaponsync_c); }
static struct EwState {
    uint32_t hash;                   // the enemy this entry is for (0: unused; enemies[i] may be reused)
    char sent[EW_SLOTS][32];         // we run it: what we sent last for each slot
    uint64_t sent_ns[EW_SLOTS];      // ... when (WEAPONTAKE: a weapon received after it fills our empty slot)
    uint64_t want_ns[EW_SLOTS];      // ... when the other game's last weapon for that slot came
    bool sent_any[EW_SLOTS];         // ... a weapon was sent for that slot (so an empty slot is sent as a drop)
    bool peer_loaded;                // the other game had it loaded at the last look
    char want[EW_SLOTS][32];         // we follow it: what the other game says the slot holds
    char prev_want[EW_SLOTS][32];    // ... the weapon received before (a drop deletes only that one)
    bool want_set[EW_SLOTS];         // ... something received not applied yet
    uint64_t next_ns[EW_SLOTS];      // ... no new step before this
    int tries[EW_SLOTS];
    uint64_t wait_actor;             // (CAMPCRASH) the actor last logged as not ready yet (told once per copy)
} ew[ENEMY_TABLE];
static struct { uint32_t hash; uint8_t slot; char name[32]; } ew_pending[32];  // (received before it was attached)
static uint64_t ew_mem;  // guest memory for the weapon's name (reset on reboot)
static int weapontake_c = -1;
static bool weapontake_on(void) { return env_on("SAVAGEWIND_COOP_WEAPONTAKE", &weapontake_c); }
// (WEAPONTAKE) placed weapons the other game's enemies picked up, to remove here when they are (the oldest goes).
#define EW_GONE_MAX 32
#define EW_GONE_SCAN_NS 1000000000ull
static uint32_t ew_gone[EW_GONE_MAX];
static int ew_gone_n;

static struct EwState *ew_of(int i) {
    struct EwState *s = &ew[i];
    if (s->hash != enemies[i].hash) memset(s, 0, sizeof *s), s->hash = enemies[i].hash;
    return s;
}
// The weapon in an enemy's equipment slot k (0: none) and its name.
static uint64_t ew_weapon(uint64_t a, int k, char *name, size_t cap) {
    name[0] = 0;
    uint64_t list = LD64(a + EW_LIST);
    uint32_t n = LD32(a + EW_LIST_N);
    if (!in_guest(list) || (uint32_t)k >= n || n > 16) return 0;
    uint64_t unit = LD64(list + (uint64_t)k * 0x10);
    uint32_t id = LD32(list + (uint64_t)k * 0x10 + 8);
    if (!in_guest(unit) || LD32(unit + UNIT_ID) != id) return 0;
    uint64_t w = LD64(unit + UNIT_ACTOR);
    if (!in_guest(w) || LD32(w + PROC_ID) != id || LD8(w + PROC_STATE) == 3) return 0;
    const char *s = (const char *)(uintptr_t)(w + 0x1c);
    if (strncmp(s, "Weapon_", 7) || strnlen(s, 32) >= 32) return 0;
    snprintf(name, cap, "%s", s);
    return w;
}
static void ew_delete(Cpu *c, uint64_t w) {
    Cpu saved = *c;
    c->x[0] = w; c->x[1] = ACTOR_DELETE_REASON;
    guest_call(c, A_DELETE_ACTOR);
    *c = saved;
}
// (CAMPCRASH, 2026-12-07) Two host crashes at a Bokoblin camp, each right after "attached: life 1/1" of an enemy a
// weapon was waiting for: the equip call (0x700057d864) ran on an enemy still in the game's dormant first step. Read
// 0xa8: equip -> vtable 0x310 component -> 0x700122387c -> 0x7001534100 reads *(*(actor+0x570)+0xa8) with
// actor+0x570 = 0; read 0xc: equip reads its list entry *(actor+0xc40)+slot*0x10 with the list not made yet. So a
// weapon is given only to an enemy that is alive, set up (life > 1 or a body) and has both pointers.
// SAVAGEWIND_COOP_EWREADY=0: no check (the old way; for reproducing the crash).
static bool ewready_on(void) {
    static int c = -1;
    return env_on("SAVAGEWIND_COOP_EWREADY", &c);
}
static const char *ew_not_ready(uint64_t a) {  // (NULL: ready)
    uint64_t prm = LD64(a + 0x570), list = LD64(a + EW_LIST);
    uint32_t n = LD32(a + EW_LIST_N);
    return LD8(a + PROC_STATE) == 3 ? "being deleted" : !enemy_set_up(a) ? "not set up (dormant)"
           : !in_guest(prm) ? "no params (+0x570)" : !in_guest(list) || !n || n > 16 ? "no equipment list" : NULL;
}
// (dev) `coop ewdormant <weapon>`: give that weapon (slot 0) to the next enemy seen not set up yet (dev test;
// with SAVAGEWIND_COOP_EWREADY=0 it shows the old crash, else it is refused).
static char ew_dormant_dev[32];
static volatile int ew_dormant_pending;
static bool ew_ready(uint64_t a, char *why, size_t cap) {
    const char *r = ewready_on() ? ew_not_ready(a) : NULL;
    if (why) snprintf(why, cap, "%s", r ? r : "");
    return !r;
}
// Give enemy a weapon by name in slot k, as its map equipment is given. false: not given.
static bool ew_give(Cpu *c, uint64_t a, int k, const char *name) {
    uint64_t vt = LD64(a), heap = LD64(LD64(LD64(A_HEAPS_SLOT)) + 0x28);
    const char *nr = ew_not_ready(a);  // (CAMPCRASH)
    if (nr && ewready_on()) return false;
    if (nr) LOG("[coop] weaponsync: EWREADY off: %llx not ready (%s), given anyway\n", (unsigned long long)a, nr);
    if (LD32(A_CREATE_WEAPON) != 0xd10543ffu || LD32(A_EQUIP_WEAPON) != 0xa9bc7bfdu) return false;  // (not 1.9.0)
    if (vt < 0x7001000000ull || vt >= 0x7003000000ull || LD64(vt + EW_VT_EQUIP) != A_EQUIP_WEAPON || !heap) return false;
    if (!ew_mem) ew_mem = (uint64_t)(uintptr_t)hle_alloc(0x40);
    if (!ew_mem) return false;
    memset((void *)(uintptr_t)ew_mem, 0, 0x40);
    memcpy((void *)(uintptr_t)ew_mem, name, strlen(name));
    Cpu saved = *c;
    uint32_t f = LD32(a + EW_CREATE_ARG);  // float arg (s0), as the game's own call loads it
    memset(&c->v[0], 0, 16); memcpy(&c->v[0], &f, 4);
    c->x[0] = ew_mem; c->x[1] = a + ACTOR_MTX; c->x[2] = heap; c->x[3] = k == 0;
    c->x[4] = 0; c->x[5] = 0xffffffffull; c->x[6] = 0; c->x[7] = 0;  // x6 = optional params (none)
    guest_call(c, A_CREATE_WEAPON);
    uint64_t w = c->x[0];
    *c = saved;
    if (!in_guest(w)) return false;
    c->x[0] = a; c->x[1] = (uint64_t)k; c->x[2] = w; c->x[3] = 0; c->x[4] = 0;
    guest_call(c, A_EQUIP_WEAPON);
    bool ok = c->x[0] & 1;
    *c = saved;
    if (!ok) ew_delete(c, w);
    return ok;
}

// (gate.inc world_event_from) COOP_EV_ENEMY_WEAPON: what the other game's enemy holds now.
static void ew_gone_add(uint32_t h) {
    if (!h || !weapontake_on()) return;
    for (int i = 0; i < ew_gone_n; i++) if (ew_gone[i] == h) return;
    if (ew_gone_n == EW_GONE_MAX) memmove(ew_gone, ew_gone + 1, sizeof ew_gone - sizeof ew_gone[0]), ew_gone_n--;
    ew_gone[ew_gone_n++] = h;
}
static void ew_take(int i, int slot, const char *name) {
    struct EwState *s = ew_of(i);
    if (!strcmp(s->want[slot], name) && !s->want_set[slot]) return;
    s->want_ns[slot] = plat_now_ns();
    if (s->want[slot][0]) snprintf(s->prev_want[slot], sizeof s->prev_want[slot], "%s", s->want[slot]);
    snprintf(s->want[slot], sizeof s->want[slot], "%s", name);
    s->want_set[slot] = true, s->next_ns[slot] = 0, s->tries[slot] = 0;
}
static void enemyweapon_event(const uint8_t *data, int len) {
    CoopEnemyWeapon e;
    if (len != (int)sizeof e) return;
    memcpy(&e, data, sizeof e);
    if (!coop_enemy_weapon_ok(&e)) { LOG("[coop] weaponsync: a bad event dropped\n"); return; }
    if (!weaponsync_on()) return;
    ew_gone_add(e.taken);
    for (int i = 0; i < enemy_count; i++)
        if (enemies[i].hash == e.hash) {
            ew_take(i, e.slot, e.name);
            LOG("[coop] weaponsync: %s %u slot %d holds %s in the other game\n", enemies[i].name, e.hash, e.slot,
                e.name[0] ? e.name : "nothing (dropped)");
            return;
        }
    int k = 0;  // (not attached here yet: kept for when it is; the oldest goes when full)
    while (k < 32 && ew_pending[k].hash && !(ew_pending[k].hash == e.hash && ew_pending[k].slot == e.slot)) k++;
    if (k == 32) memmove(ew_pending, ew_pending + 1, sizeof ew_pending - sizeof ew_pending[0]), k = 31;
    ew_pending[k].hash = e.hash, ew_pending[k].slot = e.slot;
    snprintf(ew_pending[k].name, sizeof ew_pending[k].name, "%s", e.name);
}

static void ew_send(struct Enemy *e, struct EwState *s, int k, const char *name, uint32_t taken) {
    if (reload_guard()) return;  // (RELOADGUARD: slots emptied by the save's teardown; sent again after it if changed)
    CoopEnemyWeapon ev = {0};
    ev.hash = e->hash, ev.slot = (uint8_t)k;
    memcpy(ev.name, name, strlen(name));
    ev.taken = name[0] && weapontake_on() && taken != e->hash ? taken : 0;
    if (!coop_net_send_event(COOP_EV_ENEMY_WEAPON, &ev, sizeof ev)) return;  // (queue full: next scan)
    snprintf(s->sent[k], sizeof s->sent[k], "%s", name);
    s->sent_ns[k] = plat_now_ns();
    if (name[0]) s->sent_any[k] = true;
    char tk[40] = "";
    if (ev.taken) snprintf(tk, sizeof tk, ", picked up placed %u", ev.taken);
    LOG("[coop] weaponsync: %s %u slot %d: %s (sent%s)\n", e->name, e->hash, k, name[0] ? name : "dropped", tk);
}
// (WEAPONTAKE) Whether one of our enemies holds weapon w.
static bool ew_held(uint64_t w) {
    char n[32];
    for (int i = 0; i < enemy_count; i++)
        for (int k = 0; enemies[i].actor && k < EW_SLOTS; k++)
            if (ew_weapon(enemies[i].actor, k, n, sizeof n) == w) return true;
    return false;
}
struct EwGoneScan { uint64_t a[EW_GONE_MAX]; int k[EW_GONE_MAX], n; };
static bool ew_weapon_name(const char *n) { return !strncmp(n, "Weapon_", 7); }
static void ew_gone_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    struct EwGoneScan *x = ctx;
    (void)name;
    if (x->n == EW_GONE_MAX) return;
    uint32_t h = actor_hash(c, a);
    for (int i = 0; h && i < ew_gone_n; i++)
        if (ew_gone[i] == h) { x->a[x->n] = a, x->k[x->n++] = i; return; }
}
static void ew_gone_frame(Cpu *c, uint64_t now) {
    static uint64_t scan_ns;
    if (!ew_gone_n || now < scan_ns) return;
    scan_ns = now + EW_GONE_SCAN_NS;
    struct EwGoneScan x = {0};
    walk_actors(c, ew_weapon_name, ew_gone_seen, &x);
    bool drop[EW_GONE_MAX] = {0};
    for (int j = 0; j < x.n; j++) {
        uint32_t h = ew_gone[x.k[j]];
        if (ew_held(x.a[j])) {  // (one of ours took it here too: it stays theirs; told once)
            LOG("[coop] weaponsync: placed %s %u, picked up in the other game, is held here too: kept\n",
                (const char *)(uintptr_t)(x.a[j] + 0x1c), h);
            drop[x.k[j]] = true;
            continue;
        }
        // (split 2026-12-04: its "taken" flag, turned on here by this removal, went back to the other game as our
        // pick-up, and that game removed the placed weapon - the one now in its enemy's hand: both copies unarmed.)
        // Taken as the partner's flag (applied[]): not sent.
        char fl[96];
        snprintf(fl, sizeof fl, "MainField_%s_%u", (const char *)(uintptr_t)(x.a[j] + 0x1c), h);
        applied[applied_next].crc = crc_of(fl), applied[applied_next].at_ns = now;
        applied_next = (applied_next + 1) % 64;
        Cpu saved = *c;
        c->x[0] = x.a[j], c->x[1] = 1;
        guest_call(c, 0x7001524598ull);  // (gone.inc: the natural death; its map object does not make it again)
        bool ok = c->x[0] & 1;
        *c = saved;
        LOG("[coop] weaponsync: placed %s %u, picked up in the other game, removed here: %s\n",
            (const char *)(uintptr_t)(x.a[j] + 0x1c), h, ok ? "ok" : "FAILED");
        drop[x.k[j]] = true;
    }
    int n = 0;
    for (int i = 0; i < ew_gone_n; i++) if (!drop[i]) ew_gone[n++] = ew_gone[i];
    ew_gone_n = n;
}

static void enemyweapon_frame(Cpu *c) {
    static uint64_t scan_ns;
    uint64_t now = plat_now_ns();
    // (review 2026-12-05: it makes and deletes actors - only with our world loaded and no event / load running)
    if (!weaponsync_on() || !coop_net_on() || now < scan_ns || !local_in_world() || spawn_hold()) return;
    scan_ns = now + EW_SCAN_NS;
    if (weapontake_on()) ew_gone_frame(c, now);
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        // (EXTRAWEAPON) run-time enemies of the Extra enemies kinds too: the host gives its extras weapons
        if (!e->actor || e->animal || e->last <= 0) continue;
        if (e->spawned && !(extraweapon_on() && extraenemy_kind(e->name))) continue;
        struct EwState *s = ew_of(i);
        if (ew_dormant_pending && enemy_alive(e) && !enemy_set_up(e->actor)) {  // (dev: coop ewdormant)
            ew_dormant_pending = 0;
            LOG("[coop] weaponsync: dev: giving %s to %s %u (%llx) not set up: life %d, +0x570 %llx, list %llx n %u\n",
                ew_dormant_dev, e->name, e->hash, (unsigned long long)e->actor, (int)LD32(e->actor + ENEMY_LIFE),
                (unsigned long long)LD64(e->actor + 0x570), (unsigned long long)LD64(e->actor + EW_LIST),
                LD32(e->actor + EW_LIST_N));
            bool ok = ew_give(c, e->actor, 0, ew_dormant_dev);
            LOG("[coop] weaponsync: dev: %s\n", ok ? "given (no crash)" : "refused");
        }
        char why[40];
        if (!enemy_alive(e) || !ew_ready(e->actor, why, sizeof why)) {  // (CAMPCRASH: waits; received weapons kept)
            if (s->wait_actor != e->actor)
                LOG("[coop] weaponsync: %s %u not ready here yet (%s): waits\n", e->name, e->hash,
                    enemy_alive(e) ? why : "gone");
            s->wait_actor = e->actor;
            continue;
        }
        if (s->wait_actor == e->actor) {
            LOG("[coop] weaponsync: %s %u ready now\n", e->name, e->hash);
            s->wait_actor = 0;
        }
        for (int k = 0; k < 32; k++)
            if (ew_pending[k].hash == e->hash) {
                ew_take(i, ew_pending[k].slot, ew_pending[k].name);
                ew_pending[k].hash = 0;
            }
        char cur[32];
        if (e->mine && !e->following) {
            uint32_t fl = 0;
            double age = 99;
            bool loaded = coop_net_remote_enemy_flags(e->hash, &fl, &age) && age < 3.0 && (fl & COOP_ENEMY_LOADED);
            if (loaded && !s->peer_loaded) memset(s->sent, 0, sizeof s->sent);  // (newly loaded there: send again)
            s->peer_loaded = loaded;
            for (int k = 0; k < EW_SLOTS; k++) {
                uint64_t w = ew_weapon(e->actor, k, cur, sizeof cur);
                // (WEAPONTAKE) the other game's enemy got a weapon after our last send and ours has none: give it
                if (s->want_set[k] && weapontake_on() && !w && s->want[k][0] && s->want_ns[k] > s->sent_ns[k] &&
                    now >= s->next_ns[k] && s->tries[k] < EW_TRIES) {
                    s->tries[k]++;
                    s->next_ns[k] = now + EW_RETRY_NS;
                    bool ok = ew_give(c, e->actor, k, s->want[k]);
                    LOG("[coop] weaponsync: %s %u slot %d: %s %s (we run it; try %d)\n", e->name, e->hash, k,
                        s->want[k], ok ? "given, as in the other game" : "NOT given", s->tries[k]);
                    if (ok) s->want_set[k] = false;
                    continue;  // (sent at the next scan, as ours)
                }
                if (w || s->tries[k] >= EW_TRIES) s->want_set[k] = false;  // (ours wins)
                if (!strcmp(cur, s->sent[k]) || (!cur[0] && !s->sent_any[k])) continue;
                ew_send(e, s, k, cur, w ? actor_hash(c, w) : 0);
            }
            continue;
        }
        if (!e->following) continue;
        for (int k = 0; k < EW_SLOTS; k++) {
            if (!s->want_set[k] || now < s->next_ns[k]) continue;
            uint64_t w = ew_weapon(e->actor, k, cur, sizeof cur);
            if (!s->want[k][0]) {  // (dropped there: ours too, if ours is the one it had)
                if (w && !strcmp(cur, s->prev_want[k])) {
                    ew_delete(c, w);
                    LOG("[coop] weaponsync: %s %u slot %d: %s dropped in the other game, deleted here\n", e->name,
                        e->hash, k, cur);
                }
                s->want_set[k] = false;
                continue;
            }
            if (!strcmp(cur, s->want[k])) { s->want_set[k] = false; continue; }
            if (s->tries[k] >= EW_TRIES) continue;
            if (w) {  // (a frame apart: the old weapon goes first)
                ew_delete(c, w);
                s->next_ns[k] = now + EW_DELETE_WAIT_NS;
                LOG("[coop] weaponsync: %s %u slot %d: our %s deleted for the other game's %s\n", e->name, e->hash, k,
                    cur, s->want[k]);
                continue;
            }
            s->tries[k]++;
            s->next_ns[k] = now + EW_RETRY_NS;
            bool ok = ew_give(c, e->actor, k, s->want[k]);
            LOG("[coop] weaponsync: %s %u slot %d: %s %s (try %d)\n", e->name, e->hash, k, s->want[k],
                ok ? "given to our copy" : "NOT given", s->tries[k]);
            if (ok) s->want_set[k] = false;
        }
    }
}
