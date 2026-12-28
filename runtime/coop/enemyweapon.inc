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
static bool weaponsync_on(void) { return sw_on_c(WEAPONSYNC, &weaponsync_c); }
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
    uint32_t want_taken[EW_SLOTS];   // ... (GIVENTWICE) the placed weapon (HashId) that one is in the other game
    uint64_t wait_actor;             // (CAMPCRASH) the actor last logged as not ready yet (told once per copy)
    // (EWLOOSE) slot 0's weapon out of the hand. We run it: where it lay still, what we sent.
    float lo_last[3], lo_sent_p[3];
    uint64_t lo_still_ns;
    bool lo_sent;
    // ... we follow it: what the other game said (lying at lo_pos / held), and our own copy's state
    bool lo_have, lo_held, lo_told;
    char lo_name[32];
    float lo_pos[3], lo_rot[4];
    uint64_t lo_ns, lo_loose_ns, lo_fix_ns, lo_rearm_ns;
    int lo_rearms;
    uint64_t lo_new, lo_new_ns;      // ... (dev EWREARM=1) a weapon made for our copy, equipped once it is set up
    uint32_t lo_new_id;
    uint64_t lo_hold;                // ... our copy's loose weapon, kept on its hand bone every frame (0: none)
    uint64_t lo_empty_ns;            // ... since when our copy's slot 0 is empty while the owner's holds one
    uint64_t lo_ground;              // ... our copy's weapon that left its slot, lying where the owner's lies (0: none)
    uint32_t lo_ground_id;
    uint32_t lo_hold_id;
} ew[ENEMY_TABLE];
static struct { uint32_t hash, taken; uint8_t slot; char name[32]; } ew_pending[32];  // (received before it was attached)
static uint64_t ew_mem;  // guest memory for the weapon's name (reset on reboot)
static int weapontake_c = -1;
static bool weapontake_on(void) { return sw_on_c(WEAPONTAKE, &weapontake_c); }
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
static bool ew_alive(uint64_t w, uint32_t id) { return in_guest(w) && LD32(w + PROC_ID) == id && LD8(w + PROC_STATE) != 3; }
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
    return sw_on_c(EWREADY, &c);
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
static uint64_t ew_create(Cpu *c, uint64_t a, int k, const char *name);
static bool ew_equip(Cpu *c, uint64_t a, int k, uint64_t w) {
    Cpu saved = *c;
    c->x[0] = a; c->x[1] = (uint64_t)k; c->x[2] = w; c->x[3] = 0; c->x[4] = 0;
    guest_call(c, A_EQUIP_WEAPON);
    bool ok = c->x[0] & 1;
    *c = saved;
    return ok;
}
// Give enemy a weapon by name in slot k, as its map equipment is given. false: not given.
static void ew_given_add(uint64_t w, uint32_t taken);
static bool ew_give(Cpu *c, uint64_t a, int k, const char *name, uint32_t taken) {
    uint64_t w = ew_create(c, a, k, name);
    if (!w) return false;
    bool ok = ew_equip(c, a, k, w);
    if (!ok) ew_delete(c, w);
    else ew_given_add(w, taken);
    return ok;
}
// Make the weapon (not equipped yet); 0: not made.
static uint64_t ew_create(Cpu *c, uint64_t a, int k, const char *name) {
    uint64_t vt = LD64(a), heap = LD64(LD64(LD64(A_HEAPS_SLOT)) + 0x28);
    const char *nr = ew_not_ready(a);  // (CAMPCRASH)
    if (nr && ewready_on()) return false;
    if (nr) LOG("[coop] weaponsync: EWREADY off: %llx not ready (%s), given anyway\n", (unsigned long long)a, nr);
    if (LD32(A_CREATE_WEAPON) != 0xd10543ffu || LD32(A_EQUIP_WEAPON) != 0xa9bc7bfdu) return false;  // (not 1.9.0)
    if (vt < 0x7001000000ull || vt >= 0x7003000000ull || LD64(vt + EW_VT_EQUIP) != A_EQUIP_WEAPON || !heap) return false;
    boot_mem(&ew_mem, 0x40);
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
    return in_guest(w) ? w : 0;
}

// (gate.inc world_event_from) COOP_EV_ENEMY_WEAPON: what the other game's enemy holds now.
static void ew_gone_add(uint32_t h) {
    if (!h || !weapontake_on()) return;
    for (int i = 0; i < ew_gone_n; i++) if (ew_gone[i] == h) return;
    if (ew_gone_n == EW_GONE_MAX) memmove(ew_gone, ew_gone + 1, sizeof ew_gone - sizeof ew_gone[0]), ew_gone_n--;
    ew_gone[ew_gone_n++] = h;
}
static void ew_take(int i, int slot, const char *name, uint32_t taken) {
    struct EwState *s = ew_of(i);
    if (!strcmp(s->want[slot], name) && !s->want_set[slot]) return;
    s->want_ns[slot] = plat_now_ns(), s->want_taken[slot] = taken;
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
            ew_take(i, e.slot, e.name, e.taken);
            LOG("[coop] weaponsync: %s %u slot %d holds %s in the other game\n", enemies[i].name, e.hash, e.slot,
                e.name[0] ? e.name : "nothing (dropped)");
            return;
        }
    int k = 0;  // (not attached here yet: kept for when it is; the oldest goes when full)
    while (k < 32 && ew_pending[k].hash && !(ew_pending[k].hash == e.hash && ew_pending[k].slot == e.slot)) k++;
    if (k == 32) memmove(ew_pending, ew_pending + 1, sizeof ew_pending - sizeof ew_pending[0]), k = 31;
    ew_pending[k].hash = e.hash, ew_pending[k].slot = e.slot, ew_pending[k].taken = e.taken;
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
// (GIVENTWICE, 2026-12-26) A camp's placed weapon, picked up by an enemy in the other game: ours is removed and our copy
// of the enemy gets a new one made for it. Both players leave and come back: the placed one is made again at its spot (in
// both games), but the made one, dropped when its enemy unloaded, still lay in the one game: two spears there, one in
// the other. So the made one is remembered with the placed one's HashId and deleted once that one is here again (not
// while an enemy holds it or it is at our Link). SAVAGEWIND_COOP_GIVENTWICE=0: off.
static struct { uint64_t w; uint32_t id, taken; } ew_given[EW_GONE_MAX];
static bool giventwice_on(void) {
    static int c = -1;
    return sw_on_c(GIVENTWICE, &c);
}
static void ew_given_add(uint64_t w, uint32_t taken) {
    static unsigned next;
    if (!taken || !giventwice_on()) return;
    int k = -1;
    for (int i = 0; i < EW_GONE_MAX; i++)
        if (!ew_given[i].taken || !ew_alive(ew_given[i].w, ew_given[i].id)) { k = i; break; }
    if (k < 0) k = (int)(next++ % EW_GONE_MAX);
    ew_given[k].w = w, ew_given[k].id = LD32(w + PROC_ID), ew_given[k].taken = taken;
}
struct EwBackScan { bool back[EW_GONE_MAX]; };
static void ew_back_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    struct EwBackScan *x = ctx;
    (void)name;
    uint32_t h = actor_hash(c, a);
    for (int i = 0; h && i < EW_GONE_MAX; i++) if (ew_given[i].taken == h && ew_given[i].w != a) x->back[i] = true;
}
static void ew_given_frame(Cpu *c, uint64_t now) {
    static uint64_t scan_ns;
    if (now < scan_ns) return;
    scan_ns = now + EW_GONE_SCAN_NS;
    int n = 0;
    for (int i = 0; i < EW_GONE_MAX; i++) {
        if (ew_given[i].taken && !ew_alive(ew_given[i].w, ew_given[i].id)) ew_given[i].taken = 0;
        n += ew_given[i].taken != 0;
    }
    if (!n) return;
    struct EwBackScan x = {0};
    walk_actors(c, ew_weapon_name, ew_back_seen, &x);
    const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
    for (int i = 0; i < EW_GONE_MAX; i++) {
        if (!x.back[i] || !ew_given[i].taken) continue;
        uint32_t h = ew_given[i].taken;
        bool leaving = false;  // (the placed one is itself about to be removed: picked up there again)
        for (int j = 0; j < ew_gone_n; j++) leaving |= ew_gone[j] == h;
        const float *m = (const float *)(uintptr_t)(ew_given[i].w + ACTOR_MTX);
        float p[3] = {m[3], m[7], m[11]};
        if (leaving || ew_held(ew_given[i].w) || dist3(p, me) < 1.5f) continue;
        LOG("[coop] weaponsync: placed weapon %u is here again: the %s made for an enemy in its stead goes\n", h,
            (const char *)(uintptr_t)(ew_given[i].w + 0x1c));
        ew_delete(c, ew_given[i].w);
        ew_given[i].taken = 0;
    }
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

// ---- (126, EWLOOSE; GitHub #111 bug 4, FairoxSama's video 3:04: "The stick doesn't fall in the same place ... the enemy
// picks up its weapon twice in two different locations") An enemy's weapon can fall out of its hand while its slot
// still names it: the game keeps the link while it lies there (probe_ewkind 2026-12-12: a hit on the FOLLOWING copy -
// the player whose game does not run it hits it - threw its club 3.7 m mid JumpAttack; it lay there while the copy
// fought on empty-handed, the owner's still in its hand; no "dropped" was ever sent, as in FairoxSama's logs). Each game's
// own physics puts it somewhere else. A held weapon sits on the hand bone (Weapon_R / Weapon_L: 0.00 m, foe melee);
// over EWLOOSE_M from both it is loose. So:
//  - the game that runs the enemy sends where its loose slot-0 weapon lies once it is still (EWLOOSE_STILL_NS; again
//    when it moved EWLOOSE_FIX_M) and when it is back in the hand (COOP_EV_ENEMY_WEAPON_REST);
//  - the other game puts its own loose copy there (RigidBody setTransform, as FRUITONE); one the game unlinked from the
//    copy's slot meanwhile is put there too and deleted once the owner's is back in its hand;
//  - when the copy's weapon lies loose but the owner's is held (or nothing was said: it never fell there), it is
//    carried on the copy's hand bone every frame (ew_hold_frame) after EWLOOSE_REARM_NS. Equipping it again was tried
//    (2026-12-12): a new weapon made and equipped on a following copy stays where it was made (its AI is off), and the
//    same weapon equipped again binds at once but is linked twice (dev SAVAGEWIND_COOP_EWREARM=1 / 2);
//  - the game may unlink a carried weapon (seen within ~10 s): the orphan is deleted and, with the copy's slot empty
//    EWLOOSE_EMPTY_NS while the owner's holds one, WEAPONSYNC gives it anew (then carried the same way).
// Tests (probe_ewloose / probe_ewboth, dev hits on the copies): the copy's club lay loose 100% of 30-40 s after a hit
// with EWLOOSE=0, 5-7% (at most ~1 s) with it; both games' clubs knocked out: 1.4 m apart to the end with EWLOOSE=0,
// the same spot with it. Limits: an owner's enemy that drops while the copy keeps it in its hand: the copy keeps it
// (told once). Repeated dev "kind 4" hits on a following copy crash the game in the AI (0x70008490a4) with or without
// EWLOOSE (probe only; not seen in play). SAVAGEWIND_COOP_EWLOOSE=0: off (both sides).
#define EWLOOSE_M 0.5f
#define EWLOOSE_STILL_M 0.03f
#define EWLOOSE_FIX_M 0.3f
#define EWLOOSE_STILL_NS 500000000ull
#define EWLOOSE_REARM_NS 600000000ull
#define EWLOOSE_HELD_NS 300000000ull
#define EWLOOSE_KEEP_NS 60000000000ull
#define EWLOOSE_EQUIP_NS 250000000ull
#define EWLOOSE_EMPTY_NS 1000000000ull
static bool ewloose_on(void) {
    static int c = -1;
    return sw_on_c(EWLOOSE, &c);
}
static int ewrearm_mode(void) {  // (dev) SAVAGEWIND_COOP_EWREARM=1: delete + give anew; else equip the same one again
    static int m = -1;
    if (m < 0) m = sw_num(EWREARM, 0);
    return m;
}
// How far weapon w is from enemy a's hand bones (the nearer one); -1: no bone found.
static float ew_hand_dist(Cpu *c, uint64_t a, uint64_t w) {
    const float *wm = (const float *)(uintptr_t)(w + ACTOR_MTX);
    float best = -1, hb[12];
    static const char *const bones[] = {"Weapon_R", "Weapon_L"};
    for (int i = 0; i < 2; i++) {
        if (!bone_matrix(c, a, bones[i], hb)) continue;
        float dx = wm[3] - hb[3], dy = wm[7] - hb[7], dz = wm[11] - hb[11], d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (best < 0 || d < best) best = d;
    }
    return best;
}
static void ew_place(Cpu *c, uint64_t w, const float pos[3], const float rot[4]) {
    float m[12];
    static const float zero[3] = {0, 0, 0};
    quat_mtx(rot, pos, m);
    uint64_t rb = actor_rb(w);
    if (rb) {
        rb_set_transform(c, rb, m);
        rb_set_linvel(c, rb, zero);
        rb_set_angvel(c, rb, zero);
    } else {
        memcpy((void *)(uintptr_t)(w + ACTOR_MTX), m, sizeof m);
    }
}
static void ewloose_event(const uint8_t *data, int len) {
    CoopEnemyWeaponRest e;
    if (len != (int)sizeof e) return;
    memcpy(&e, data, sizeof e);
    if (!coop_enemy_weapon_rest_ok(&e)) { LOG("[coop] ewloose: a bad event dropped\n"); return; }
    if (!weaponsync_on() || !ewloose_on()) return;
    for (int i = 0; i < enemy_count; i++)
        if (enemies[i].hash == e.hash) {
            struct EwState *s = ew_of(i);
            s->lo_have = true, s->lo_held = e.held, s->lo_ns = plat_now_ns(), s->lo_told = false, s->lo_fix_ns = 0;
            snprintf(s->lo_name, sizeof s->lo_name, "%s", e.name);
            memcpy(s->lo_pos, e.pos, sizeof s->lo_pos), memcpy(s->lo_rot, e.rot, sizeof s->lo_rot);
            if (e.held) LOG("[coop] ewloose: %s %u's %s is back in its hand in the other game\n", enemies[i].name, e.hash, e.name);
            else LOG("[coop] ewloose: %s %u's %s lies at %.2f %.2f %.2f in the other game\n", enemies[i].name, e.hash, e.name,
                     e.pos[0], e.pos[1], e.pos[2]);
            return;
        }
}
static void ewloose_send(struct Enemy *e, struct EwState *s, const char *name, bool held, const float p[3], const float q[4]) {
    CoopEnemyWeaponRest ev = {0};
    ev.hash = e->hash, ev.held = held;
    memcpy(ev.name, name, strlen(name));
    if (!held) memcpy(ev.pos, p, sizeof ev.pos), memcpy(ev.rot, q, sizeof ev.rot);
    if (!coop_enemy_weapon_rest_ok(&ev) || !coop_net_send_event(COOP_EV_ENEMY_WEAPON_REST, &ev, sizeof ev)) return;
    s->lo_sent = !held;
    if (!held) memcpy(s->lo_sent_p, p, sizeof s->lo_sent_p);
    if (held) LOG("[coop] ewloose: %s %u's %s is back in its hand: sent\n", e->name, e->hash, name);
    else LOG("[coop] ewloose: %s %u's %s fell out of its hand, lies at %.2f %.2f %.2f: sent\n", e->name, e->hash, name,
             p[0], p[1], p[2]);
}
// We run enemy e: watch its slot-0 weapon w (name nm).
static void ewloose_owner(Cpu *c, struct Enemy *e, struct EwState *s, uint64_t w, const char *nm, uint64_t now) {
    if (!w) { s->lo_sent = false, s->lo_still_ns = 0; return; }
    const float *wm = (const float *)(uintptr_t)(w + ACTOR_MTX);
    float p[3] = {wm[3], wm[7], wm[11]}, hd = ew_hand_dist(c, e->actor, w);
    bool still = dist3(p, s->lo_last) < EWLOOSE_STILL_M;
    memcpy(s->lo_last, p, sizeof p);
    if (!still) s->lo_still_ns = 0;
    else if (!s->lo_still_ns) s->lo_still_ns = now;
    if (hd < 0) return;  // (no hand bone: nothing to tell)
    if (hd <= EWLOOSE_M) {
        if (s->lo_sent) ewloose_send(e, s, nm, true, NULL, NULL);
        return;
    }
    if (!s->lo_still_ns || now - s->lo_still_ns < EWLOOSE_STILL_NS) return;
    if (s->lo_sent && dist3(p, s->lo_sent_p) <= EWLOOSE_FIX_M) return;
    float q[4];
    mtx_quat(wm, q);
    ewloose_send(e, s, nm, false, p, q);
}
// We follow enemy e: our copy's slot-0 weapon w (name nm). true: we deleted it (the WEAPONSYNC step gives it anew).
static bool ewloose_follower(Cpu *c, struct Enemy *e, struct EwState *s, uint64_t w, const char *nm, uint64_t now) {
    if (s->lo_new) {
        if (now < s->lo_new_ns) return true;
        uint64_t nw = s->lo_new;
        s->lo_new = 0;
        bool alive = in_guest(nw) && LD32(nw + PROC_ID) == s->lo_new_id && LD8(nw + PROC_STATE) != 3;
        bool ok = alive && !w && ew_equip(c, e->actor, 0, nw);
        if (alive && !ok) ew_delete(c, nw);
        LOG("[coop] ewloose: %s %u: the new weapon %s\n", e->name, e->hash,
            ok ? "equipped" : !alive ? "was gone" : w ? "not needed (the slot holds one)" : "NOT equipped (deleted)");
        return true;
    }
    if (s->lo_ground) {  // (our copy's weapon that left its slot, lying where the owner's lies)
        bool there = s->lo_have && !s->lo_held && now - s->lo_ns < EWLOOSE_KEEP_NS;
        if (!ew_alive(s->lo_ground, s->lo_ground_id)) {
            s->lo_ground = 0;
        } else if (!there || w) {
            ew_delete(c, s->lo_ground);
            LOG("[coop] ewloose: %s %u: our lying copy of its weapon deleted (%s)\n", e->name, e->hash,
                w ? "our copy holds one again" : "the other game's is back in its hand");
            s->lo_ground = 0;
        } else {
            const float *gm = (const float *)(uintptr_t)(s->lo_ground + ACTOR_MTX);
            float gp[3] = {gm[3], gm[7], gm[11]};
            if (dist3(gp, s->lo_pos) > EWLOOSE_FIX_M && now >= s->lo_fix_ns) {
                ew_place(c, s->lo_ground, s->lo_pos, s->lo_rot);
                s->lo_fix_ns = now + 1000000000ull;
            }
        }
    }
    if (!w) {
        s->lo_loose_ns = 0;
        // (ewl4) our copy's slot emptied while the owner's holds one (nothing dropped there): WEAPONSYNC gives it anew
        bool lying_there = s->lo_have && !s->lo_held && now - s->lo_ns < EWLOOSE_KEEP_NS;
        if (s->want[0][0] && !s->want_set[0] && !lying_there && now >= s->lo_rearm_ns) {
            if (!s->lo_empty_ns) s->lo_empty_ns = now;
            if (now - s->lo_empty_ns >= EWLOOSE_EMPTY_NS) {
                s->lo_empty_ns = 0, s->lo_rearm_ns = now + 4000000000ull;
                s->want_set[0] = true, s->tries[0] = 0, s->next_ns[0] = 0;
                LOG("[coop] ewloose: %s %u: our copy holds nothing, the other game's holds %s: given again\n", e->name,
                    e->hash, s->want[0]);
            }
        }
        return false;
    }
    s->lo_empty_ns = 0;
    float hd = ew_hand_dist(c, e->actor, w);
    if (hd < 0) return false;
    bool loose = hd > EWLOOSE_M;
    bool lying_there = s->lo_have && !s->lo_held && !strcmp(s->lo_name, nm) && now - s->lo_ns < EWLOOSE_KEEP_NS;
    if (!loose) {
        s->lo_loose_ns = 0;
        if (lying_there && !s->lo_told) {
            s->lo_told = true;
            LOG("[coop] ewloose: %s %u's %s lies on the ground in the other game; ours is still in its hand (kept)\n",
                e->name, e->hash, nm);
        }
        return false;
    }
    if (!s->lo_loose_ns) s->lo_loose_ns = now;
    const float *wm = (const float *)(uintptr_t)(w + ACTOR_MTX);
    float p[3] = {wm[3], wm[7], wm[11]};
    if (lying_there) {
        if (s->lo_hold) {
            s->lo_hold = 0;
            LOG("[coop] ewloose: %s %u: it lies on the ground in the other game: no longer carried\n", e->name, e->hash);
        }
        float d = dist3(p, s->lo_pos);
        if (d <= EWLOOSE_FIX_M || now < s->lo_fix_ns) return false;
        ew_place(c, w, s->lo_pos, s->lo_rot);
        s->lo_fix_ns = now + 1000000000ull;
        LOG("[coop] ewloose: %s %u's %s put where it lies in the other game: %.2f %.2f %.2f (ours was %.2f m away)\n",
            e->name, e->hash, nm, s->lo_pos[0], s->lo_pos[1], s->lo_pos[2], d);
        return false;
    }
    // (the owner's is held, or it never fell there) arm our copy again
    bool held_said = s->lo_have && s->lo_held && now - s->lo_ns < 3000000000ull;
    if (s->lo_hold == w) return false;  // (carried already)
    if (now - s->lo_loose_ns < (held_said ? EWLOOSE_HELD_NS : EWLOOSE_REARM_NS) || now < s->lo_rearm_ns) return false;
    if (ewrearm_mode() && s->lo_rearms >= 6) return false;
    s->lo_rearms++, s->lo_rearm_ns = now + 4000000000ull, s->lo_loose_ns = 0;
    if (ewrearm_mode() == 1) {  // (dev: delete it and make a new one, as WEAPONSYNC gives)
        ew_delete(c, w);
        if (strcmp(s->want[0], nm)) snprintf(s->want[0], sizeof s->want[0], "%s", nm);
        s->want_set[0] = true, s->tries[0] = 0, s->next_ns[0] = now + EW_DELETE_WAIT_NS;
        LOG("[coop] ewloose: %s %u: our copy's %s lay %.2f m from its hand (%s): deleted, given to it again\n", e->name,
            e->hash, nm, hd, held_said ? "held in the other game" : "never dropped there");
        return true;
    }
    if (ewrearm_mode() == 2) {  // (dev; 2026-12-12 ewl2: the host crashed at the next knock-out: linked twice)
        bool ok = ew_equip(c, e->actor, 0, w);
        LOG("[coop] ewloose: %s %u: our copy's %s lay %.2f m from its hand: equipped again (%s)\n", e->name, e->hash, nm,
            hd, ok ? "ok" : "refused");
        return false;
    }
    if (ewrearm_mode() == 0) {
        // (2026-12-12 ewl1-ewl3: a weapon made and equipped on a following copy stays where it was made - its AI is
        // off; the same one equipped again binds at once but the next knock-out crashed the game, linked twice) So
        // ours is carried on the hand bone every frame (ew_hold_frame) while the owner's is held: no new link.
        s->lo_hold = w, s->lo_hold_id = LD32(w + PROC_ID);
        LOG("[coop] ewloose: %s %u: our copy's %s lay %.2f m from its hand (%s): kept on its hand\n", e->name, e->hash,
            nm, hd, held_said ? "held in the other game" : "never dropped there");
        return false;
    }
    uint64_t nw = ew_create(c, e->actor, 0, nm);
    ew_delete(c, w);
    s->lo_new = nw, s->lo_new_ns = now + EWLOOSE_EQUIP_NS, s->lo_new_id = nw ? LD32(nw + PROC_ID) : 0;
    LOG("[coop] ewloose: %s %u: our copy's %s lay %.2f m from its hand (%s): a new one made (%s), equipped soon\n",
        e->name, e->hash, nm, hd, held_said ? "held in the other game" : "never dropped there", nw ? "ok" : "NOT made");
    return true;
}

// (dev, #111 bug 4) `coop ewnear`: every weapon actor within 30 m of our Link: name, place, held by one of our enemies
static volatile int ew_near_pending;
struct EwNear { const float *me; int n; };
static void ew_near_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    struct EwNear *x = ctx;
    const float *m = (const float *)(uintptr_t)(a + ACTOR_MTX);
    float dx = m[3] - x->me[0], dy = m[7] - x->me[1], dz = m[11] - x->me[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
    if (!(d < 30.0f) || x->n++ > 40) return;
    // (the enemy whose slot links it, and how far it is from that enemy: a knocked-down enemy may keep the link while
    // its weapon lies on the ground)
    char n[32], who[96] = " lying";
    for (int i = 0; i < enemy_count; i++)
        for (int k = 0; enemies[i].actor && k < EW_SLOTS; k++)
            if (ew_weapon(enemies[i].actor, k, n, sizeof n) == a) {
                const float *em = (const float *)(uintptr_t)(enemies[i].actor + ACTOR_MTX);
                float ex = m[3] - em[3], ey = m[7] - em[7], ez = m[11] - em[11];
                snprintf(who, sizeof who, " in slot %d of %u %llx (%.2f m from it)%s", k, enemies[i].hash,
                         (unsigned long long)enemies[i].actor, sqrtf(ex * ex + ey * ey + ez * ez),
                         enemies[i].following ? " following" : enemies[i].mine ? " ours" : "");
            }
    LOG("[coop] ewnear %s %u at %.2f %.2f %.2f (%.1f m)%s\n", name, actor_hash(c, a), m[3], m[7], m[11], d, who);
}
// (dev, #111 bug 4) `coop ewtrace <s>`: every 6th frame, each loaded enemy's slot-0 weapon: its distance from the
// enemy, its place and the enemy's AS (is a knocked-down enemy's weapon still in its hand?)
static volatile int ew_trace_frames;
static void ew_trace_frame(Cpu *c) {
    static unsigned n;
    if (ew_trace_frames <= 0 || !local_in_world()) return;
    ew_trace_frames--;
    if (n++ % 6) return;
    for (int i = 0; i < enemy_count; i++) {
        uint64_t a = enemies[i].actor;
        char nm[32];
        uint64_t w = a && in_guest(a) ? ew_weapon(a, 0, nm, sizeof nm) : 0;
        if (!w) continue;
        const float *em = (const float *)(uintptr_t)(a + ACTOR_MTX), *wm = (const float *)(uintptr_t)(w + ACTOR_MTX);
        float dx = wm[3] - em[3], dy = wm[7] - em[7], dz = wm[11] - em[11];
        uint64_t rec = as_layer_rec(a, 0, 0);
        LOG("[coop] ewtrace %u %s %.2f m from it, hand %.2f, at %.2f %.2f %.2f, enemy at %.2f %.2f %.2f AS %s%s\n",
            enemies[i].hash, nm, sqrtf(dx * dx + dy * dy + dz * dz), ew_hand_dist(c, a, w), wm[3], wm[7], wm[11], em[3],
            em[7], em[11], rec ? as_layer_name(rec) : "-", enemies[i].mine ? " ours" : " following");
    }
}
// (EWLOOSE) every frame: our following copies' carried weapons onto their hand bone (Weapon_R; Weapon_L if none)
static void ew_hold_frame(Cpu *c) {
    if (!ewloose_on() || !local_in_world()) return;
    for (int i = 0; i < enemy_count && i < ENEMY_TABLE; i++) {
        struct EwState *s = &ew[i];
        if (!s->lo_hold || s->hash != enemies[i].hash) continue;
        struct Enemy *e = &enemies[i];
        uint64_t w = s->lo_hold;
        char nm[32];
        bool ok = e->actor && e->following && !e->mine && enemy_alive(e) && in_guest(w) && LD32(w + PROC_ID) == s->lo_hold_id &&
                  LD8(w + PROC_STATE) != 3 && ew_weapon(e->actor, 0, nm, sizeof nm) == w;
        float hb[12];
        if (ok && !bone_matrix(c, e->actor, "Weapon_R", hb) && !bone_matrix(c, e->actor, "Weapon_L", hb)) ok = false;
        if (!ok) {
            // (ewl4: the game unlinked the carried one from the copy's slot; it lay there to be picked up) a weapon of
            // ours no enemy holds any more goes, while we still follow that enemy (WEAPONSYNC gives the copy anew)
            bool orphan = e->following && !e->mine && enemy_alive(e) && ew_alive(w, s->lo_hold_id) && !ew_held(w);
            bool there = s->lo_have && !s->lo_held && plat_now_ns() - s->lo_ns < EWLOOSE_KEEP_NS;
            if (orphan && there && !s->lo_ground) {  // (the owner's lies: ours lies at the same spot)
                ew_place(c, w, s->lo_pos, s->lo_rot);
                s->lo_ground = w, s->lo_ground_id = s->lo_hold_id;
            } else if (orphan) {
                ew_delete(c, w);
            }
            LOG("[coop] ewloose: %s %u: its weapon no longer carried (%s)%s\n", e->name, e->hash,
                !e->following || e->mine ? "we run it now" : !enemy_alive(e) ? "it died" : "the weapon changed",
                !orphan ? "" : there && s->lo_ground == w ? ": put where the other game's lies" : ": the loose one deleted");
            s->lo_hold = 0;
            continue;
        }
        static const float zero[3] = {0, 0, 0};
        uint64_t rb = actor_rb(w);
        if (rb) {
            rb_set_transform(c, rb, hb);
            rb_set_linvel(c, rb, zero);
            rb_set_angvel(c, rb, zero);
        } else {
            memcpy((void *)(uintptr_t)(w + ACTOR_MTX), hb, sizeof hb);
        }
    }
}
static void ew_near_frame(Cpu *c) {
    ew_trace_frame(c);
    ew_hold_frame(c);
    if (!ew_near_pending || !local_in_world()) return;
    ew_near_pending = 0;
    struct EwNear x = {(const float *)(uintptr_t)(player_info_ptr() + 0x88), 0};
    walk_actors(c, ew_weapon_name, ew_near_seen, &x);
    LOG("[coop] ewnear: %d weapons within 30 m\n", x.n);
}

static void enemyweapon_frame(Cpu *c) {
    static uint64_t scan_ns;
    uint64_t now = plat_now_ns();
    ew_near_frame(c);
    // (review 2026-12-05: it makes and deletes actors - only with our world loaded and no event / load running)
    if (!weaponsync_on() || !coop_net_on() || now < scan_ns || !local_in_world() || spawn_hold()) return;
    scan_ns = now + EW_SCAN_NS;
    if (weapontake_on()) ew_gone_frame(c, now), ew_given_frame(c, now);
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
            bool ok = ew_give(c, e->actor, 0, ew_dormant_dev, 0);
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
                ew_take(i, ew_pending[k].slot, ew_pending[k].name, ew_pending[k].taken);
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
                if (k == 0 && ewloose_on()) ewloose_owner(c, e, s, w, cur, now);
                // (WEAPONTAKE) the other game's enemy got a weapon after our last send and ours has none: give it
                if (s->want_set[k] && weapontake_on() && !w && s->want[k][0] && s->want_ns[k] > s->sent_ns[k] &&
                    now >= s->next_ns[k] && s->tries[k] < EW_TRIES) {
                    s->tries[k]++;
                    s->next_ns[k] = now + EW_RETRY_NS;
                    bool ok = ew_give(c, e->actor, k, s->want[k], s->want_taken[k]);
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
        if (ewloose_on()) {
            uint64_t w0 = ew_weapon(e->actor, 0, cur, sizeof cur);
            if (ewloose_follower(c, e, s, w0, cur, now)) continue;
        }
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
            bool ok = ew_give(c, e->actor, k, s->want[k], s->want_taken[k]);
            LOG("[coop] weaponsync: %s %u slot %d: %s %s (try %d)\n", e->name, e->hash, k, s->want[k],
                ok ? "given to our copy" : "NOT given", s->tries[k]);
            if (ok) s->want_set[k] = false;
        }
    }
}
