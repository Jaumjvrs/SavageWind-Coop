// Part of runtime/coop.c (included there, same translation unit):
// (2026-12-02, KOROKAPPEAR, protocol 110) A hidden Korok that appears for one player appears for the partners close
// by too. Play report 12-01: a guest lifted a Korok rock; the host 4 m away got the seed and the flag (gate.inc share)
// but never saw the Korok until he lifted the same rock himself (host log 2430-2454).
// Why: a hidden Korok (Npc_HiddenKorokGround/Fly) comes out on a Create link from a LinkTag (map data, e.g. C-5 rock
// 3128741486: rock BasicSig -> LinkTagPulse -> LinkTagAnd (+ Area 2167606625: the player in it) -> LinkTagOr -Create->
// Korok 3534313189). Its actor exists hidden from the load (12-02 test); only that link brings it out. The partner's
// lift never fires our rock's signal (our copy of the rock is only parked by the object sync), so ours stayed hidden.
// Now: when a Korok's flag turns on next to us (we talked to it: found), we send COOP_EV_KOROK (HashId, area, spot).
// A partner within the share radius in the same area follows the map links from the placed actors within 30 m
// (map object +0x40 link data: +0x20 count, +0x28 entries of 0x20 bytes: +0 destination map object, +8 the
// sender's signal bit; read from the game's setEmittingOutputSignal 0x70015335d8) to the tag that links to that
// Korok, and turns on, with setEmittingOutputSignal, the output signals of the placed actors whose links lead to it
// through tags (the rock and the Area), so the game's own LinkTag logic brings the Korok out ("You found me!").
// SAVAGEWIND_COOP_KOROKAPPEAR=0 turns it off (both sides).
#define KOR_MO_LINKS 0x40
#define KOR_MO_ACTOR 0x38
#define KOR_MAX_ACT 160
#define KOR_TRY_NS 4000000000ull
static bool korok_appear_on(void) {
    static int on = -1;
    return korok_on() && env_on("SAVAGEWIND_COOP_KOROKAPPEAR", &on);
}

// A map object's HashId (its byml iterator at +0x28), 0: none
static uint32_t korok_mo_hash(Cpu *c, uint64_t mo) {
    if (!in_guest(mo)) return 0;
    if (!actlist_mem) actlist_mem = (uint64_t)(uintptr_t)hle_alloc(0x40);
    uint64_t out = actlist_mem, key = actlist_mem + 0x10;
    ST64(key, A_SAFESTRING_VT); ST64(key + 8, A_STR_HASHID);
    ST32(out, 0);
    Cpu saved = *c;
    c->x[0] = mo + 0x28; c->x[1] = out; c->x[2] = key;
    guest_call(c, A_BYML_GET_U32);
    uint32_t hash = (c->x[0] & 1) ? LD32(out) : 0;
    *c = saved;
    return hash;
}
static int korok_links(uint64_t mo, uint64_t *arr) {  // link count (0..64) and the entry array
    if (!in_guest(mo)) return 0;
    uint64_t ld = LD64(mo + KOR_MO_LINKS);
    if (!in_guest(ld)) return 0;
    uint32_t n = LD32(ld + 0x20);
    uint64_t a = LD64(ld + 0x28);
    if (!n || n > 64 || !in_guest(a)) return 0;
    *arr = a;
    return (int)n;
}

struct KorokScan {
    float pos[3], radius;
    int n;
    struct { uint64_t actor, mo; char name[40]; } act[KOR_MAX_ACT];
};
static void korok_scan_fn(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)c;
    struct KorokScan *s = ctx;
    float p[3];
    if (s->n >= KOR_MAX_ACT || actor_dist(a, s->pos, p) > s->radius) return;
    uint64_t mo = LD64(a + ACTOR_MAPOBJ);
    if (!in_guest(mo)) return;
    s->act[s->n].actor = a, s->act[s->n].mo = mo;
    snprintf(s->act[s->n].name, sizeof s->act[s->n].name, "%s", name);
    s->n++;
}

// Is that Korok here already (an actor with its HashId)?
struct KorokFind { uint32_t hash; uint64_t actor; };
static void korok_find_fn(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)name;
    struct KorokFind *f = ctx;
    if (!f->actor && actor_hash(c, a) == f->hash) f->actor = a;
}
static bool korok_name_any(const char *n) { return !strncmp(n, "Npc_HiddenKorok", 15); }
static uint64_t korok_actor_here(Cpu *c, uint32_t hash) {
    struct KorokFind f = {hash, 0};
    walk_actors(c, korok_name_any, korok_find_fn, &f);
    return f.actor;
}

// Make Korok `hash` here through its creator's link logic. 1: signals sent, 0: no creator found, -1: no world.
// dump: log every link reached (dev).
// The LinkTags between a rock and its Korok are no actors walk_actors lists (their processes fail the actor type
// test; 12-02 plateau dump: only the rock's and the Area's links showed), so the search follows the links: from the
// placed actors within 30 m, through each link's destination map object and its own links (up to 6 steps), until a
// map object links to the Korok: the creator. Its inputs are the reached objects that link to it.
#define KOR_NODES 256
static const char *korok_mo_name(uint64_t mo, char *buf, size_t cap) {
    uint64_t a = in_guest(mo) ? LD64(mo + KOR_MO_ACTOR) : 0;
    if (in_guest(a)) snprintf(buf, cap, "%.39s", (const char *)(uintptr_t)(a + 0x1c));
    else snprintf(buf, cap, "?");
    return buf;
}
// (only on real actors: walk_actors checked their type. A LinkTag's process is no Actor: setEmittingOutputSignal on
// one crashed the game, 12-02 probe.)
static void korok_signal(Cpu *c, uint64_t actor, uint32_t bit) {
    if (!in_guest(actor) || bit > 31) return;
    Cpu saved = *c;
    c->x[0] = actor; c->x[1] = bit; c->x[2] = 1;
    guest_call(c, A_SET_OUT_SIGNAL);
    *c = saved;
}
static struct { uint64_t mo, actor; int depth; } kor_node[KOR_NODES];  // (korok_make: the objects reached)
static int korok_node_of(uint64_t mo, int nn);
static int korok_make(Cpu *c, uint32_t hash, const float pos[3], bool dump) {
    static struct KorokScan s;
    memset(&s, 0, sizeof s);
    memcpy(s.pos, pos, sizeof s.pos);
    s.radius = 50.0f;
    if (walk_actors(c, NULL, korok_scan_fn, &s) < 0) return -1;
    int nn = 0;
    for (int i = 0; i < s.n && nn < KOR_NODES; i++) {
        bool dup = false;
        for (int j = 0; j < nn && !dup; j++) dup = kor_node[j].mo == s.act[i].mo;
        if (!dup) kor_node[nn].mo = s.act[i].mo, kor_node[nn].actor = s.act[i].actor, kor_node[nn].depth = 0, nn++;
    }
    int creator = -1;
    char n1[40], n2[40];
    for (int i = 0; i < nn; i++) {
        uint64_t arr = 0;
        int n = korok_links(kor_node[i].mo, &arr);
        for (int k = 0; k < n; k++) {
            uint64_t e = arr + 0x20ull * (uint64_t)k, dest = LD64(e);
            if (!in_guest(dest)) continue;
            uint32_t dh = korok_mo_hash(c, dest);
            if (dump)
                LOG("[coop] korok links: %s %u -> %s %u (bit %u, step %d)\n", korok_mo_name(kor_node[i].mo, n1, sizeof n1),
                    korok_mo_hash(c, kor_node[i].mo), korok_mo_name(dest, n2, sizeof n2), dh, LD32(e + 8), kor_node[i].depth);
            if (dh == hash) { if (creator < 0) creator = i; continue; }
            bool dup = false;
            for (int j = 0; j < nn && !dup; j++) dup = kor_node[j].mo == dest;
            if (!dup && nn < KOR_NODES && kor_node[i].depth < 6) kor_node[nn].mo = dest, kor_node[nn].actor = 0, kor_node[nn].depth = kor_node[i].depth + 1, nn++;
        }
    }
    if (creator < 0) {
        LOG("[coop] korok: no creator of Korok %u (%d actors within 30 m, %d linked objects)\n", hash, s.n, nn);
        return 0;
    }
    // The tags cannot be driven directly (no actors): drive the placed actors at the start of the chain instead, as
    // if their puzzle part happened here (the rock: lifted; the Area: our player in it): every link of a scanned
    // actor whose destination leads to the creator (C-5: rock -> Pulse -> And, Area -> And; And -> Or -Create-> Korok).
    // An Or's other input (the "already solved" And fed by the Korok, which also deletes the rock) starts at no
    // scanned actor, so it is left alone.
    static uint8_t reach[KOR_NODES];  // 0 unknown, 1 leads to the creator, 2 does not
    memset(reach, 0, sizeof reach);
    reach[creator] = 1;
    for (int pass = 0; pass < 8; pass++) {  // (fixpoint over the small graph)
        for (int i = 0; i < nn; i++) {
            if (reach[i] == 1) continue;
            uint64_t arr = 0;
            int n = korok_links(kor_node[i].mo, &arr);
            for (int k = 0; k < n; k++) {
                int j = korok_node_of(LD64(arr + 0x20ull * (uint64_t)k), nn);
                // (only through tags: a link INTO a placed actor (e.g. a tag that deletes the rock) is no way to the Korok;
                // 12-02 probe: the ActorObserverTag was driven through the rock)
                if (j >= 0 && reach[j] == 1 && (j == creator || !kor_node[j].actor)) { reach[i] = 1; break; }
            }
        }
    }
    korok_mo_name(kor_node[creator].mo, n1, sizeof n1);
    int inputs = 0;
    for (int i = 0; i < nn; i++) {
        if (!kor_node[i].actor || i == creator || reach[i] != 1) continue;
        uint64_t arr = 0;
        int n = korok_links(kor_node[i].mo, &arr);
        for (int k = 0; k < n; k++) {
            uint64_t e = arr + 0x20ull * (uint64_t)k;
            int j = korok_node_of(LD64(e), nn);
            if (j < 0 || reach[j] != 1 || (j != creator && kor_node[j].actor)) continue;
            uint32_t bit = LD32(e + 8);
            korok_signal(c, kor_node[i].actor, bit);
            inputs++;
            LOG("[coop] korok: %s %u signal %u on (leads to %s, the creator of Korok %u)\n",
                korok_mo_name(kor_node[i].mo, n2, sizeof n2), korok_mo_hash(c, kor_node[i].mo), bit, n1, hash);
        }
    }
    LOG("[coop] korok: creator of Korok %u is %s %u: %d actor signal(s) on (%d linked objects)\n", hash, n1,
        korok_mo_hash(c, kor_node[creator].mo), inputs, nn);
    return inputs > 0 ? 1 : 0;
}
static int korok_node_of(uint64_t mo, int nn) {
    for (int j = 0; j < nn; j++)
        if (kor_node[j].mo == mo) return j;
    return -1;
}

// ---- finder side: announce Koroks that appear near us with their flag off
static struct { uint32_t hash; uint64_t at; } kor_sent[32];  // (told or heard of: never sent again)
static void korok_mark_sent(uint32_t hid) {
    static int next;
    kor_sent[next].hash = hid, kor_sent[next].at = plat_now_ns();
    next = (next + 1) % 32;
}
static struct { uint32_t hash; bool was_off; } kor_watch[64];
static void korok_announce(uint32_t hid, const char *name, const float p[3]) {
    if (!korok_appear_on() || !coop_net_on() || !local_in_world() || !hid) return;
    for (int i = 0; i < 32; i++)
        if (kor_sent[i].hash == hid) return;
    korok_mark_sent(hid);
    CoopKorok k = {0};
    k.hashid = hid, k.kind = COOP_KOROK_APPEAR;
    memcpy(k.pos, p, sizeof k.pos);
    char area[64];
    k.area = local_area(area, sizeof area);
    if (!coop_korok_ok(&k)) return;
    bool ok = coop_net_send_event(COOP_EV_KOROK, &k, sizeof k);
    LOG("[coop] korok: %s %u found here at %.1f %.1f %.1f: %s\n", name, hid, p[0], p[1], p[2], ok ? "told the others" : "not sent");
}
static void korok_seen(Cpu *c, uint64_t a, const char *name, uint32_t hid, const char *flag, const float p[3]) {
    (void)c, (void)a;
    if (!korok_appear_on() || !coop_net_on() || !local_in_world()) return;
    for (int i = 0; i < 32; i++)
        if (kor_sent[i].hash == hid) return;
    int on = gdt_get_bool(flag), w = -1;
    for (int i = 0; i < 64 && w < 0; i++)
        if (kor_watch[i].hash == hid) w = i;
    if (w < 0) {  // first look: remember whether it was still to be found
        static int next;
        w = next, next = (next + 1) % 64;
        kor_watch[w].hash = hid, kor_watch[w].was_off = on == 0;
        return;
    }
    if (on == 0) { kor_watch[w].was_off = true; return; }
    if (on != 1 || !kor_watch[w].was_off) return;  // (found before we came: nothing to show)
    // (issue #38) Guard against echo via applied[] (remote world share) instead of a 3.5 m stationary gate that
    // dropped ranged/timed Korok puzzles (archery, pinwheels, races, rock toss) or moving away after the cutscene.
    uint32_t crc = crc_of(flag);
    uint64_t now = plat_now_ns();
    for (int i = 0; i < 64; i++)
        if (applied[i].crc == crc && now - applied[i].at_ns < 30000000000ull) { kor_watch[w].was_off = false; return; }
    const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
    float dx = p[0] - me[0], dy = p[1] - me[1], dz = p[2] - me[2];
    if (dx * dx + dy * dy + dz * dz > 60.0f * 60.0f) { kor_watch[w].was_off = false; return; }
    korok_announce(hid, name, p);
}

// ---- receiver side
static struct { CoopKorok k; uint64_t first_ns, next_ns; int tries; bool used; } kor_in[8];
static void korok_ev(const uint8_t *data, int len, int origin) {
    if (!korok_appear_on() || len != (int)sizeof(CoopKorok)) return;
    CoopKorok k;
    memcpy(&k, data, sizeof k);
    if (!coop_korok_ok(&k)) { LOG("[coop] korok: bad event dropped\n"); return; }
    korok_mark_sent(k.hashid);  // (ours appearing from it is no news for them)
    int slot = 0;
    for (int i = 0; i < 8; i++) {
        if (kor_in[i].used && kor_in[i].k.hashid == k.hashid) return;  // (already on it)
        if (!kor_in[i].used) slot = i;
    }
    kor_in[slot].k = k, kor_in[slot].used = true, kor_in[slot].tries = 0;
    kor_in[slot].first_ns = plat_now_ns(), kor_in[slot].next_ns = 0;
    LOG("[coop] korok: player %d found Korok %u at %.1f %.1f %.1f\n", origin, k.hashid, k.pos[0], k.pos[1], k.pos[2]);
}
static void korok_frame(Cpu *c) {
    if (!korok_appear_on() || !local_in_world() || framepace_in_event()) return;
    uint64_t now = plat_now_ns();
    for (int i = 0; i < 8; i++) {
        if (!kor_in[i].used || now < kor_in[i].next_ns) continue;
        CoopKorok *k = &kor_in[i].k;
        if (now - kor_in[i].first_ns > 30000000000ull) { kor_in[i].used = false; continue; }
        char area[64];
        const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
        float dx = k->pos[0] - me[0], dy = k->pos[1] - me[1], dz = k->pos[2] - me[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (k->area != local_area(area, sizeof area) || d > share_radius()) {
            LOG("[coop] korok: Korok %u not shown here (%.0f m away%s)\n", k->hashid, d,
                k->area != local_area(area, sizeof area) ? ", another area" : "");
            kor_in[i].used = false;
            continue;
        }
        // (the hidden Korok's actor may exist here already, from the load: still under its rock; drive its creator's
        // input once either way: the game's own link logic makes it come out)
        int r = korok_make(c, k->hashid, k->pos, false);
        LOG("[coop] korok: Korok %u from player's find (try %d): %s (its actor %s here)\n", k->hashid,
            kor_in[i].tries + 1, r > 0 ? "creator's input switched on" : r == 0 ? "no creator found" : "no world",
            korok_actor_here(c, k->hashid) ? "is" : "is not");
        if (r > 0 || ++kor_in[i].tries >= 4) {
            kor_in[i].used = false;
        } else {
            kor_in[i].next_ns = now + 500000000ull;  // (issue #38: retry while nearby map actors finish streaming)
        }
    }
}

// dev: coop korok links <hash> x y z | make <hash> x y z
static struct { volatile int pending; int op; uint32_t hash; float pos[3]; } kor_dev;
static void korok_dev_frame(Cpu *c) {
    if (!kor_dev.pending) return;
    kor_dev.pending = 0;
    int r = korok_make(c, kor_dev.hash, kor_dev.pos, kor_dev.op == 1);
    LOG("[coop] korok dev: %s %u -> %d (here now: %s)\n", kor_dev.op == 1 ? "links+make" : "make", kor_dev.hash, r,
        korok_actor_here(c, kor_dev.hash) ? "yes" : "no");
}
static void korok_cmd(int argc, char **argv, ControlReply *r) {
    if (argc == 7 && (!strcmp(argv[2], "links") || !strcmp(argv[2], "make"))) {
        kor_dev.op = !strcmp(argv[2], "links") ? 1 : 2;
        kor_dev.hash = (uint32_t)strtoul(argv[3], NULL, 10);
        for (int i = 0; i < 3; i++) kor_dev.pos[i] = strtof(argv[4 + i], NULL);
        kor_dev.pending = 1;
        control_field_int(r, "hash", (int64_t)kor_dev.hash);
        return;
    }
    control_fail(r, "Usage: coop korok links|make <hash> <x> <y> <z>");
}
