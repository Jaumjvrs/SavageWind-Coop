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
#define KOR_MAX_ACT 160  // (PR 60: was 96)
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
#define KOR_NODES 256  // (PR 60: was 160)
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
    s.radius = 50.0f;  // (PR 60: was 30 m)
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
static struct { uint32_t hash; bool was_off; float pos[3]; } kor_watch[64];  // (pos: where it was last seen)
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
        memcpy(kor_watch[w].pos, p, sizeof kor_watch[w].pos);
        return;
    }
    memcpy(kor_watch[w].pos, p, sizeof kor_watch[w].pos);
    if (on == 0) { kor_watch[w].was_off = true; return; }
    if (on != 1 || !kor_watch[w].was_off) return;  // (found before we came: nothing to show)
    // (only the finder: it talked to the Korok, so it stands next to it. A partner whose flag the share set is
    // farther away and must not send the find back)
    const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
    float dx = p[0] - me[0], dy = p[1] - me[1], dz = p[2] - me[2];
    if (dx * dx + dy * dy + dz * dz > 3.5f * 3.5f) { kor_watch[w].was_off = false; return; }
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

// (2026-12-10) A hide-and-seek Korok can be gone by the time korok_seen (once a second) looks at its flag: of two real
// catches in tests one was announced and one was not. So the find is also announced here, if it was not yet. Called with the share of the flag itself
// (gate.inc acq_send: a flag WE turned on); me: our Link then. Sent at the spot where the Korok was last seen near us.
static void korok_found(const char *flag, uint32_t hid, const float me[3]) {
    if (!hid || !korok_appear_on() || !coop_net_on() || strncmp(flag, "MainField_Npc_HiddenKorok", 25)) return;
    for (int i = 0; i < 32; i++)
        if (kor_sent[i].hash == hid) return;
    CoopKorok k = {0};
    k.hashid = hid, k.kind = COOP_KOROK_APPEAR;
    memcpy(k.pos, me, sizeof k.pos);
    for (int i = 0; i < 64; i++) {
        if (kor_watch[i].hash != hid) continue;
        const float *p = kor_watch[i].pos;
        float dx = p[0] - me[0], dy = p[1] - me[1], dz = p[2] - me[2];
        if (dx * dx + dy * dy + dz * dz < 5.0f * 5.0f) memcpy(k.pos, p, sizeof k.pos);
    }
    char area[64];
    k.area = local_area(area, sizeof area);
    if (!coop_korok_ok(&k)) return;
    korok_mark_sent(hid);
    bool ok = coop_net_send_event(COOP_EV_KOROK, &k, sizeof k);
    LOG("[coop] korok: %s found here at %.1f %.1f %.1f: %s\n", flag, k.pos[0], k.pos[1], k.pos[2], ok ? "told the others" : "not sent");
}

// ---- (2026-12-09 KOROKHIDE, GitHub #31: the partner does not see a found Korok) A hide-and-seek Korok
// (IsInvisibleKorok placements: 46 in MainField) has no link chain: each game runs its own
// invisible copy along its rail (probe_korokhide.sh: the guest's copy kept running after the host's find). RE
// (12-09): AI root HiddenKorokRoot, vtable 0x7001c67af0: +0x08 actor, +0x70 the IsInvisibleKorok
// param pointer, +0x80 found, +0x82 found-cutscene pending (Demo017_0, which gives the seed: never set here). Hidden =
// bit 0x20 of actor+0x518. The cutscene's appear action moves it (actor vtable +0x2a8), clears that bit and turns its
// physics back on. So on a partner's find, ours: marked found (no cutscene), its Check prompt off (no second seed by
// pressing A here), XLink property 0x1a off (as at every find), moved to the finder's spot facing our Link, shown,
// physics as the appear action, then AI child 振り向く (the found idle: stands, turns to the player) instead of the
// rail run. SAVAGEWIND_COOP_KOROKHIDE=0: off (ours keeps running invisibly).
#define KOR_ROOT_VT 0x7001c67af0ull
#define KOR_CHECK_SET 0x70008f67d4ull     // f(root, bool on)
#define KOR_XLINK_PROP 0x700159f2fcull    // f(actor, prop, value, 0)
#define KOR_PHYS_A 0x70012a8f64ull        // f(ctrl)
#define KOR_PHYS_B 0x70012ab8a8ull        // f(ctrl, 1, -1)
#define KOR_PHYS_C 0x7000c39650ull        // f(actor)
#define KOR_CHILD_FOUND 0x7001672985ull   // "振り向く"
#define KOR_SHOW 0x7001534220ull          // f(actor, bool hide): 0x518 bit 0x20 + (actor+0x568)+0xcc bit 0x80000
// (OFF by default, 12-09: moved, marked found, bit 0x20 clear and the show fn called, yet NOT visible in close
// screenshots - its model may not be drawn/loaded while invisible. SAVAGEWIND_COOP_KOROKHIDE=1 to try it.)
static bool korok_hide_on(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("SAVAGEWIND_COOP_KOROKHIDE");
        on = e && e[0] == '1';
    }
    return on;
}
static void kor_call(Cpu *c, uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    Cpu saved = *c;
    c->x[0] = a0, c->x[1] = a1, c->x[2] = a2, c->x[3] = a3;
    guest_call(c, fn);
    *c = saved;
}
// 1: shown here, 2: ours is found already, 0: not a hide-and-seek Korok here (the link path then), -1: could not
static int korok_hide_show(Cpu *c, uint64_t a, const float at[3]) {
    if (!korok_hide_on() || !in_guest(a)) return 0;
    uint64_t r = wp_find_ai(a, KOR_ROOT_VT);
    if (!r) return 0;
    uint64_t prm = LD64(r + 0x70);
    if (!in_guest(prm) || !LD8(prm)) return 0;  // (not IsInvisibleKorok: a rock / puzzle Korok, links make it)
    if (LD8(r + 0x80) || LD8(r + 0x82)) return 2;  // (found here already, or its cutscene pending: nothing to do)
    if (!(LD8(a + 0x518) & 0x20)) return 0;        // (not hidden)
    static const uint8_t child[] = {0xe6, 0x8c, 0xaf, 0xe3, 0x82, 0x8a, 0xe5, 0x90, 0x91, 0xe3, 0x81, 0x8f, 0};  // 振り向く
    if (memcmp((const void *)(uintptr_t)KOR_CHILD_FOUND, child, sizeof child) || !wp_ensure_mem()) {
        LOG("[coop] korok: hide-and-seek show: 1.9.0 check failed\n");
        return -1;
    }
    ST8(r + 0x80, 1);
    ST8(r + 0x82, 0);
    kor_call(c, KOR_CHECK_SET, r, 0, 0, 0);
    kor_call(c, KOR_XLINK_PROP, a, 0x1a, 0, 0);
    // matrix: at the finder's spot, facing our Link (rows: X axis, Y up, Z toward our Link; translation in +3/+7/+11)
    const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
    float dx = me[0] - at[0], dz = me[2] - at[2], n = sqrtf(dx * dx + dz * dz);
    if (n < 0.01f) dx = 0, dz = 1, n = 1;
    dx /= n, dz /= n;
    float m[12] = {dz, 0, dx, at[0], 0, 1, 0, at[1], -dx, 0, dz, at[2]};
    memcpy((void *)(uintptr_t)wp_mem, m, sizeof m);
    uint64_t setmtx = LD64(LD64(a) + 0x2a8);
    if (in_guest(setmtx)) kor_call(c, setmtx, a, wp_mem, 0, 1);
    // (12-09 probe: clearing only bit 0x20 left it unseen in close screenshots) the game's actor show/hide f(actor,
    // hide): 0 clears that bit AND sets bit 0x80000 of (actor+0x568)+0xcc, which a hidden Korok has cleared
    if (in_guest(LD64(a + 0x568))) kor_call(c, KOR_SHOW, a, 0, 0, 0);
    else ST8(a + 0x518, (uint8_t)(LD8(a + 0x518) & ~0x20));
    // (12-09 probe_korokdiff: the host's real found sequence, before -> after: +0x518/+0x51c bit 0x20 off, +0x520 bit
    // 0x2000 on, +0x524 bits 0x100 and 0x10000000 on, (actor+0x568)+0x1c8 1 -> 0. Copied here (experiment).)
    ST32(a + 0x51c, LD32(a + 0x51c) & ~0x20u);
    ST32(a + 0x520, LD32(a + 0x520) | 0x2000u);
    ST32(a + 0x524, LD32(a + 0x524) | 0x10000100u);
    if (in_guest(LD64(a + 0x568))) ST32(LD64(a + 0x568) + 0x1c8, 0);
    uint64_t pb = LD64(a + 0x578), ctrl = in_guest(pb) ? LD64(pb + 0x80) : 0;
    if (in_guest(ctrl)) {
        kor_call(c, KOR_PHYS_A, ctrl, 0, 0, 0);
        kor_call(c, KOR_PHYS_B, ctrl, 1, (uint64_t)-1, 0);
    }
    kor_call(c, KOR_PHYS_C, a, 0, 0, 0);
    wp_ai_change_child(c, r, KOR_CHILD_FOUND);
    return 1;
}

// ---- (2026-12-10 KOROKSTAND, GitHub #31) The stand-in for a hide-and-seek Korok a partner caught. Our own copy of that
// Korok cannot be made visible (KOROKHIDE above), so one of the game's "audience" Koroks (BackseatKorok_0..8: model
// Npc_Korogu_M_00N, no talk, no seed) is created at the finder's spot. Its AI (class BackseatKorokLight, vtable
// 0x7001bd7008) does the rest: +0x20 / +0x28 point to its params AppearDist / DisappearDist (our Link farther than the
// first: it pops up; nearer than the second: it plays its leaving clip and hides), +0x90 the PlacementType string
// ("Ground": stands; else it flies), +0xa0 the ground flag its init makes from that, and it keeps turning to our Link.
// Both distances are pointed at our own pair of floats: 0 = stay, huge = leave. It leaves KOR_STAND_NEAR_NS after our
// Link was first within KOR_STAND_NEAR_M (or KOR_STAND_MAX_NS after it came) and is deleted once its clip is over.
// Ours is marked found meanwhile: it stops its run and its prompt, so it cannot be caught a second time here.
// SAVAGEWIND_COOP_KOROKSTAND=0: off.
#define KOR_BACK_VT 0x7001bd7008ull
#define KOR_BACK_INIT 0x70005f8c48ull   // f(ai): the ground flag and the body / leaf parts shown
#define KOR_BACK_ENTER 0x70005f8f48ull  // f(ai): starts its waiting clip
#define KOR_STAND_NEAR_M 12.0f
#define KOR_STAND_NEAR_NS 10000000000ull
#define KOR_STAND_MAX_NS 90000000000ull
#define KOR_STAND_LEAVE_NS 3000000000ull
#define KOR_STANDS 4
static struct { struct Pup p; uint64_t dist, born_ns, near_ns, leave_ns; uint32_t hash; float pos[3]; } kor_stand[KOR_STANDS];
static bool korok_stand_on(void) {
    static int on = -1;
    return env_on("SAVAGEWIND_COOP_KOROKSTAND", &on);
}
// 1: shown, 0: not a hide-and-seek Korok (the link path then), -1: not now (try again), -2: ours is found already
static int korok_stand_show(Cpu *c, uint64_t a, const CoopKorok *k) {
    if (!korok_stand_on() || !in_guest(a)) return 0;
    uint64_t r = wp_find_ai(a, KOR_ROOT_VT);
    if (!r) return 0;
    uint64_t prm = LD64(r + 0x70);
    if (!in_guest(prm) || !LD8(prm)) return 0;  // (not IsInvisibleKorok)
    if (LD8(r + 0x80) || LD8(r + 0x82)) return -2;
    int slot = -1;
    for (int i = 0; i < KOR_STANDS && slot < 0; i++)
        if (!kor_stand[i].p.actor) slot = i;
    if (slot < 0 || spawn_hold()) return -1;
    if (!kor_stand[slot].dist) {
        kor_stand[slot].dist = (uint64_t)(uintptr_t)hle_alloc(0x40);
        if (!kor_stand[slot].dist) return -1;
        memcpy((void *)(uintptr_t)(kor_stand[slot].dist + 0x10), "Ground", 7);
    }
    char name[24];
    snprintf(name, sizeof name, "BackseatKorok_%u", k->hashid % 9);
    uint64_t s = spawn_now(c, name, k->pos);
    if (!s) return -1;
    struct Pup *p = &kor_stand[slot].p;
    char area[96];
    p->actor = s, p->unit = LD64(s + PROC_UNIT), p->id = LD32(s + PROC_ID), p->area = local_area(area, sizeof area);
    uint64_t ai = wp_find_ai(s, KOR_BACK_VT), d = kor_stand[slot].dist;
    if (!ai) {
        LOG("[coop] korok: stand-in %s: its behaviour was not found: removed\n", name);
        pup_drop(c, p);
        return -2;
    }
    *(float *)(uintptr_t)d = 0.0f;
    ST64(ai + 0x20, d), ST64(ai + 0x28, d);
    ST64(ai + 0x98, d + 0x10);
    kor_call(c, KOR_BACK_INIT, ai, 0, 0, 0);
    kor_call(c, KOR_BACK_ENTER, ai, 0, 0, 0);
    ST32(s + 0x518, LD32(s + 0x518) & ~0x20u);
    play_anim(c, s, "Appear_Ground", 0);
    kor_stand[slot].born_ns = plat_now_ns(), kor_stand[slot].near_ns = 0, kor_stand[slot].leave_ns = 0;
    kor_stand[slot].hash = k->hashid;
    memcpy(kor_stand[slot].pos, k->pos, sizeof k->pos);
    // ours: found (no cutscene, no prompt), off its rail, still hidden
    ST8(r + 0x80, 1);
    kor_call(c, KOR_CHECK_SET, r, 0, 0, 0);
    kor_call(c, KOR_XLINK_PROP, a, 0x1a, 0, 0);
    wp_ai_change_child(c, r, KOR_CHILD_FOUND);
    LOG("[coop] korok: stand-in %s for Korok %u at %.1f %.1f %.1f (%llx, ground %d)\n", name, k->hashid, k->pos[0],
        k->pos[1], k->pos[2], (unsigned long long)s, LD8(ai + 0xa0));
    return 1;
}
static void korok_stand_frame(Cpu *c) {
    uint64_t now = plat_now_ns();
    for (int i = 0; i < KOR_STANDS; i++) {
        struct Pup *p = &kor_stand[i].p;
        if (!p->actor) continue;
        char area[96];
        if (!pup_alive(p) || p->area != local_area(area, sizeof area)) { pup_drop(c, p); continue; }  // (a load deleted it)
        if (!local_in_world()) continue;
        const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
        float dx = kor_stand[i].pos[0] - me[0], dy = kor_stand[i].pos[1] - me[1], dz = kor_stand[i].pos[2] - me[2];
        if (!kor_stand[i].near_ns && dx * dx + dy * dy + dz * dz < KOR_STAND_NEAR_M * KOR_STAND_NEAR_M) kor_stand[i].near_ns = now;
        if (!kor_stand[i].leave_ns) {
            if ((kor_stand[i].near_ns && now - kor_stand[i].near_ns > KOR_STAND_NEAR_NS) ||
                now - kor_stand[i].born_ns > KOR_STAND_MAX_NS) {
                kor_stand[i].leave_ns = now;
                *(float *)(uintptr_t)kor_stand[i].dist = 100000.0f;
            }
        } else if (now - kor_stand[i].leave_ns > KOR_STAND_LEAVE_NS) {
            LOG("[coop] korok: stand-in for Korok %u left\n", kor_stand[i].hash);
            pup_drop(c, p);
        }
    }
}

// ---- receiver side
// (2026-12-11 KOROKDIRECT, test_koroktypes.sh) korok_make turns on the puzzle's signals, but some puzzle parts turn
// theirs off again at once (the Area our Link is not in, race goals, flower trails, targets): the creator tag never
// turned on and the Korok stayed hidden for the partner. A hidden Korok is a process that is not started yet (state
// byte +0x64 = 0): its "may I start" check (0x7001532b00) asks the creator tag's record (map object +0x40 link data,
// +0: the record; 0x7001095c84) for its "on" bit (0x100; inverted by flag 4 at +6). So KOR_CHECK_NS after korok_make:
// still not started -> that bit is set here, and the game starts the Korok itself, with its found scene. A Korok with
// the parameter IsAppearCheck (the sparkle ones: started by their Area, then wait to be examined) also gets its AI
// root's "found scene pending" byte (+0x82), which only a started Korok looks at.
// SAVAGEWIND_COOP_KOROKDIRECT=0: off.
#define KOR_CHECK_NS 1500000000ull
static bool korok_direct_on(void) {
    static int on = -1;
    return env_on("SAVAGEWIND_COOP_KOROKDIRECT", &on);
}
// (#31) Track Korok hashes whose flag transitioned 0 -> 1 from a partner's EV_WORLD share during this session.
// EV_WORLD often arrives before COOP_EV_KOROK: those Koroks MUST still appear for the partner. By contrast, a
// Korok whose flag was ALREADY 1 before any partner share (e.g. host crashed before saving and re-collected a Korok
// the guest already saved) must not re-run the found sequence and award a duplicate seed.
static uint32_t kor_shared[64];
static int kor_shared_w;
static void korok_note_shared(uint32_t hash) {
    if (!hash) return;
    for (int i = 0; i < 64; i++) if (kor_shared[i] == hash) return;
    kor_shared[kor_shared_w++ % 64] = hash;
}
static bool korok_was_shared(uint32_t hash) {
    for (int i = 0; i < 64; i++) if (kor_shared[i] == hash) return true;
    return false;
}
static bool korok_flag_set(uint32_t hash) {
    char flag[64];
    snprintf(flag, sizeof flag, "MainField_Npc_HiddenKorokGround_%u", hash);
    if (gdt_get_bool(flag) == 1) return true;
    snprintf(flag, sizeof flag, "MainField_Npc_HiddenKorokFly_%u", hash);
    return gdt_get_bool(flag) == 1;
}
static bool korok_owned_before(uint32_t hash) {
    return hash && korok_flag_set(hash) && !korok_was_shared(hash);
}
// 2: it is out (found, or its scene is pending), 1: something was turned on (look again), 0: not here (yet), -1: left alone
static int korok_direct(Cpu *c, uint32_t hash) {
    uint64_t a = korok_actor_here(c, hash), r = a ? wp_find_ai(a, KOR_ROOT_VT) : 0;
    if (!r) return 0;
    if (LD8(r + 0x80) || LD8(r + 0x82)) return 2;
    if (in_guest(LD64(r + 0x70)) && LD8(LD64(r + 0x70))) return -1;  // (IsInvisibleKorok, hide-and-seek: KOROKSTAND's)
    if (korok_owned_before(hash)) {
        ST8(r + 0x80, 1);
        ST8(r + 0x82, 0);
        return 2;
    }
    if (LD8(a + 0x64) == 1) {  // started, not found: it waits to be examined
        if (korok_was_shared(hash)) {
            // Seed was already awarded by the partner's EV_WORLD share: show as found without re-triggering Demo017_0.
            ST8(r + 0x80, 1);
            kor_call(c, KOR_CHECK_SET, r, 0, 0, 0);
            wp_ai_change_child(c, r, KOR_CHILD_FOUND);
            return 2;
        }
        ST8(r + 0x82, 1);
        return 1;
    }
    if (LD8(a + 0x64) != 0) return 0;
    uint64_t mo = LD64(a + ACTOR_MAPOBJ), ld = in_guest(mo) ? LD64(mo + KOR_MO_LINKS) : 0, t = in_guest(ld) ? LD64(ld) : 0;
    if (!in_guest(t) || !in_guest(LD64(t + 0x38))) return -1;  // (no creator record, or one without the bit)
    uint32_t v = LD32(t);
    ST32(t, (LD8(t + 6) & 4) ? v & ~0x100u : v | 0x100u);
    return 1;
}
static struct { CoopKorok k; uint64_t first_ns, next_ns; int tries; bool used, made; } kor_in[8];
static void korok_ev(const uint8_t *data, int len, int origin) {
    if (!korok_appear_on() || len != (int)sizeof(CoopKorok)) return;
    CoopKorok k;
    memcpy(&k, data, sizeof k);
    if (!coop_korok_ok(&k)) { LOG("[coop] korok: bad event dropped\n"); return; }
    korok_mark_sent(k.hashid);  // (ours appearing from it is no news for them)
    if (korok_owned_before(k.hashid)) {
        LOG("[coop] korok: Korok %u already collected before this session: skipped (no duplicate seed)\n", k.hashid);
        return;
    }
    int slot = 0;
    for (int i = 0; i < 8; i++) {
        if (kor_in[i].used && kor_in[i].k.hashid == k.hashid) return;  // (already on it)
        if (!kor_in[i].used) slot = i;
    }
    kor_in[slot].k = k, kor_in[slot].used = true, kor_in[slot].tries = 0, kor_in[slot].made = false;
    kor_in[slot].first_ns = plat_now_ns(), kor_in[slot].next_ns = 0;
    LOG("[coop] korok: player %d found Korok %u at %.1f %.1f %.1f\n", origin, k.hashid, k.pos[0], k.pos[1], k.pos[2]);
}
// (2026-12-09 KOROKLATER, GitHub #31: the partner found a Korok, our seed counted, but the Korok was not
// there when we went to see it) A find heard while we were farther than the share radius
// (or in another area) was dropped: our seed counted, our Korok stayed hidden for good. Now it is kept for the session
// (up to 32) and shown when our player comes within the share radius in that area. SAVAGEWIND_COOP_KOROKLATER=0: off.
static struct { CoopKorok k; bool used; } kor_later[32];
static bool korok_later_on(void) {
    static int on = -1;
    return env_on("SAVAGEWIND_COOP_KOROKLATER", &on);
}
static bool korok_later_keep(const CoopKorok *k) {
    if (!korok_later_on()) return false;
    int slot = -1;
    for (int i = 0; i < 32; i++) {
        if (kor_later[i].used && kor_later[i].k.hashid == k->hashid) return true;
        if (!kor_later[i].used && slot < 0) slot = i;
    }
    if (slot < 0) return false;
    kor_later[slot].k = *k, kor_later[slot].used = true;
    return true;
}
static void korok_later_frame(uint64_t now) {
    static uint64_t next_ns;
    if (!korok_later_on() || now < next_ns) return;
    next_ns = now + 1000000000ull;
    char area[64];
    uint32_t here = local_area(area, sizeof area);
    const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
    for (int i = 0; i < 32; i++) {
        if (!kor_later[i].used) continue;
        CoopKorok *k = &kor_later[i].k;
        float dx = k->pos[0] - me[0], dy = k->pos[1] - me[1], dz = k->pos[2] - me[2];
        if (k->area != here || dx * dx + dy * dy + dz * dz > share_radius() * share_radius()) continue;
        int slot = -1;
        for (int j = 0; j < 8 && slot < 0; j++)
            if (!kor_in[j].used) slot = j;
        if (slot < 0) return;
        kor_in[slot].k = *k, kor_in[slot].used = true, kor_in[slot].tries = 0, kor_in[slot].made = false;
        kor_in[slot].first_ns = now, kor_in[slot].next_ns = 0;
        kor_later[i].used = false;
        LOG("[coop] korok: Korok %u (found by a partner earlier): we are near it now, showing it (KOROKLATER)\n", k->hashid);
    }
}
// (KOROKOWN, GitHub #118 bug 5: "Korok puzzles can award an extra seed when both players are very close") The finder
// sends the find (KOROKAPPEAR) at once and the flag + seed share 1-2 s later, after its scene. A partner standing by
// the Korok gets its own copy out (korok_make / KOROKDIRECT) and its own found scene, which gives its seed; the
// finder's share, arriving during that scene while our flag was still off, gave a second one. Now that share is held
// while our Link is within 8 m of our own copy that is out (found / scene pending): our flag turning on (our scene)
// drops it; else it is taken as it came after 2 s calm (30 s at most). SAVAGEWIND_COOP_KOROKOWN=0: off.
#define KOR_HOLD_MAX 4
#define KOR_HOLD_NS 30000000000ull
static struct { EvWorld w; EvItem it[ACQ_ITEMS]; int n; uint64_t at_ns, calm_ns; } kor_hold[KOR_HOLD_MAX];
static bool kor_hold_replay;
static bool korok_own_scene(Cpu *c, uint32_t hash) {
    uint64_t a = korok_actor_here(c, hash), r = a ? wp_find_ai(a, KOR_ROOT_VT) : 0;
    if (!r || !player_info_ptr()) return false;
    uint64_t prm = LD64(r + 0x70);
    if (in_guest(prm) && LD8(prm)) return false;  // (hide-and-seek: KOROKSTAND marks ours found, no scene)
    // (KOROKFAR, GitHub #31, 2026-12-24: one seed too many at a Magnesis block puzzle) The block one player moves moves in
    // both games, so both solve the puzzle and both play the found scene, also with our Link farther off (their guest:
    // 11 m from the Korok, so the 8 m below let the partner's share through). This Korok's scene is pending, or it is
    // found and the running event is the found scene: ours, at any distance. SAVAGEWIND_COOP_KOROKFAR=0: 8 m only.
    static int far_c = -1;
    if (env_on("SAVAGEWIND_COOP_KOROKFAR", &far_c) &&
        (LD8(r + 0x82) || (LD8(r + 0x80) && framepace_in_event() && !strncmp(framepace_event_name(), "Demo017_", 8))))
        return true;
    const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88), *m = (const float *)(uintptr_t)(a + ACTOR_MTX);
    float dx = m[3] - me[0], dz = m[11] - me[2];
    return (LD8(r + 0x80) || LD8(r + 0x82) || event_running()) && dx * dx + dz * dz < 64.0f;
}
static bool korok_share_hold(Cpu *c, const EvWorld *w) {
    static int on = -1;
    if (kor_hold_replay || !env_on("SAVAGEWIND_COOP_KOROKOWN", &on) || !strstr(w->flag, "_Npc_HiddenKorok") ||
        gdt_get_bool(w->flag) != 0 || !korok_own_scene(c, w->hashid))
        return false;
    int s = -1;
    for (int i = 0; i < KOR_HOLD_MAX && s < 0; i++)
        if (!kor_hold[i].at_ns) s = i;
    if (s < 0) return false;
    kor_hold[s].w = *w, kor_hold[s].n = 0, kor_hold[s].at_ns = plat_now_ns(), kor_hold[s].calm_ns = 0;
    kor_hold_last = s;
    LOG("[coop] korok: %s from the partner held: our own Korok's scene gives our seed (KOROKOWN)\n", w->flag);
    return true;
}
static bool korok_hold_item(const EvItem *it) {
    if (kor_hold_last < 0 || !kor_hold[kor_hold_last].at_ns) return false;
    if (kor_hold[kor_hold_last].n < ACQ_ITEMS) kor_hold[kor_hold_last].it[kor_hold[kor_hold_last].n++] = *it;
    return true;
}
static void korok_hold_frame(Cpu *c, uint64_t now) {
    for (int s = 0; s < KOR_HOLD_MAX; s++) {
        if (!kor_hold[s].at_ns) continue;
        if (gdt_get_bool(kor_hold[s].w.flag) == 1) {
            LOG("[coop] korok: %s: our own found scene gave our seed: the partner's not added (KOROKOWN)\n",
                kor_hold[s].w.flag);
            kor_hold[s].at_ns = 0;
            continue;
        }
        bool late = now - kor_hold[s].at_ns > KOR_HOLD_NS;
        bool busy = event_running() || local_paused() || !local_in_world() || korok_own_scene(c, kor_hold[s].w.hashid);
        if (busy && !late) { kor_hold[s].calm_ns = 0; continue; }
        if (!kor_hold[s].calm_ns) { kor_hold[s].calm_ns = now; continue; }
        if (now - kor_hold[s].calm_ns < 2000000000ull && !late) continue;
        LOG("[coop] korok: %s: no scene of ours set it: the partner's share taken as it came (KOROKOWN)\n",
            kor_hold[s].w.flag);
        kor_hold_replay = true;
        kor_hold_last = -1;
        world_event(c, EV_WORLD, (const uint8_t *)&kor_hold[s].w, (int)sizeof kor_hold[s].w);
        for (int i = 0; i < kor_hold[s].n; i++)
            world_event(c, EV_ITEM, (const uint8_t *)&kor_hold[s].it[i], (int)sizeof kor_hold[s].it[i]);
        kor_hold_replay = false;
        kor_hold[s].at_ns = 0;
    }
}
static void korok_frame(Cpu *c) {
    korok_stand_frame(c);
    korok_hold_frame(c, plat_now_ns());
    if (!korok_appear_on() || !local_in_world() || framepace_in_event()) return;
    uint64_t now = plat_now_ns();
    korok_later_frame(now);
    for (int i = 0; i < 8; i++) {
        if (!kor_in[i].used || now < kor_in[i].next_ns) continue;
        CoopKorok *k = &kor_in[i].k;
        if (now - kor_in[i].first_ns > 30000000000ull) { kor_in[i].used = false; continue; }
        char area[64];
        const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
        float dx = k->pos[0] - me[0], dy = k->pos[1] - me[1], dz = k->pos[2] - me[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (k->area != local_area(area, sizeof area) || d > share_radius()) {
            bool kept = korok_later_keep(k);
            LOG("[coop] korok: Korok %u not shown here yet (%.0f m away%s)%s\n", k->hashid, d,
                k->area != local_area(area, sizeof area) ? ", another area" : "",
                kept ? ": shown when we come near it" : "");
            kor_in[i].used = false;
            continue;
        }
        if (kor_in[i].made) {  // (KOROKDIRECT) did it come out?
            int dr = korok_direct(c, k->hashid);
            if (dr) LOG("[coop] korok: Korok %u %s\n", k->hashid, dr == 2 ? "came out"
                        : dr == 1 ? "had not come out: turned on directly (KOROKDIRECT)" : "not turned on directly");
            if (dr == 2 || dr < 0) kor_in[i].used = false;
            else kor_in[i].next_ns = now + (dr ? KOR_CHECK_NS : 500000000ull);  // (0: still loading; given up after 30 s)
            continue;
        }
        // (KOROKHIDE) a hide-and-seek Korok: ours shown at the finder's spot (no links to drive)
        int hr = korok_hide_show(c, korok_actor_here(c, k->hashid), k->pos);
        if (hr) {
            LOG("[coop] korok: Korok %u (hide-and-seek) from player's find: %s\n", k->hashid,
                hr == 1 ? "ours shown at the finder's spot (KOROKHIDE)" : hr == 2 ? "ours is found already" : "could not be shown");
            kor_in[i].used = false;
            continue;
        }
        // (KOROKSTAND) a hide-and-seek Korok: a stand-in at the finder's spot
        int sr = korok_stand_show(c, korok_actor_here(c, k->hashid), k);
        if (sr == -1) { kor_in[i].next_ns = now + 500000000ull; continue; }  // (nothing is created now: again soon)
        if (sr) { kor_in[i].used = false; continue; }
        // (the hidden Korok's actor may exist here already, from the load: still under its rock; drive its creator's
        // input once either way: the game's own link logic makes it come out)
        int r = korok_make(c, k->hashid, k->pos, false);
        LOG("[coop] korok: Korok %u from player's find (try %d): %s (its actor %s here)\n", k->hashid,
            kor_in[i].tries + 1, r > 0 ? "creator's input switched on" : r == 0 ? "no creator found" : "no world",
            korok_actor_here(c, k->hashid) ? "is" : "is not");
        // (issue #38, PR 60 by ryanharbaoui24-svg) no creator yet: the map actors near it may still be streaming in;
        // up to 4 tries, 0.5 s apart
        if (r > 0 || ++kor_in[i].tries >= 4) {
            if (korok_direct_on()) kor_in[i].made = true, kor_in[i].next_ns = now + KOR_CHECK_NS;
            else kor_in[i].used = false;
        } else {
            kor_in[i].next_ns = now + 500000000ull;
        }
    }
}

// dev: coop korok links <hash> x y z | make <hash> x y z
static struct { volatile int pending; int op; uint32_t hash; float pos[3]; } kor_dev;
static void korok_dev_frame(Cpu *c) {
    if (!kor_dev.pending) return;
    kor_dev.pending = 0;
    if (kor_dev.op == 4) {  // (dev, KOROKHIDE RE) "catch" a hide-and-seek Korok here: its root's cutscene-pending byte,
                            // the game's own found sequence then runs (Demo017_0, the seed) as for a real catch
        uint64_t a = korok_actor_here(c, kor_dev.hash), r = a ? wp_find_ai(a, KOR_ROOT_VT) : 0;
        if (r) ST8(r + 0x82, 1);
        LOG("[coop] korok dev: catch %u: actor %llx root %llx (found %d)\n", kor_dev.hash, (unsigned long long)a,
            (unsigned long long)r, r ? LD8(r + 0x80) : -1);
        return;
    }
    if (kor_dev.op == 6) {  // (dev, test_koroktypes.sh) bring that Korok out here the KOROKDIRECT way
        korok_direct(c, kor_dev.hash);
        return;
    }
    if (kor_dev.op == 5) {  // (dev, test_koroktypes.sh) is that Korok out here? its actor, spot and clips
        uint64_t a = korok_actor_here(c, kor_dev.hash), r = a ? wp_find_ai(a, KOR_ROOT_VT) : 0;
        char all[300] = "";
        if (a) as_list(c, a, all, sizeof all);
        const float *m = a ? (const float *)(uintptr_t)(a + ACTOR_MTX) : NULL;
        int32_t total = -1;
        gdt_get_s32("HiddenKorok_Number", &total);
        LOG("[coop] korok state %u: here %d found %d seeds %d total %d event %d flags %08x at %.1f %.1f %.1f AS %s\n",
            kor_dev.hash, a != 0, r ? LD8(r + 0x80) : -1, pouch_count_of("Obj_KorokNuts"), total, framepace_in_event(),
            a ? LD32(a + 0x518) : 0, a ? m[3] : 0, a ? m[7] : 0, a ? m[11] : 0, all);
        return;
    }
    if (kor_dev.op == 3) {  // (dev, KOROKHIDE test: catching an invisible Korok by script is luck) as the finder's event
        CoopKorok k = {0};
        k.hashid = kor_dev.hash, k.kind = COOP_KOROK_APPEAR;
        memcpy(k.pos, kor_dev.pos, sizeof k.pos);
        char area[64];
        k.area = local_area(area, sizeof area);
        bool ok = coop_korok_ok(&k) && coop_net_send_event(COOP_EV_KOROK, &k, sizeof k);
        LOG("[coop] korok dev: find of %u at %.1f %.1f %.1f sent: %s\n", k.hashid, k.pos[0], k.pos[1], k.pos[2], ok ? "yes" : "no");
        return;
    }
    int r = korok_make(c, kor_dev.hash, kor_dev.pos, kor_dev.op == 1);
    LOG("[coop] korok dev: %s %u -> %d (here now: %s)\n", kor_dev.op == 1 ? "links+make" : "make", kor_dev.hash, r,
        korok_actor_here(c, kor_dev.hash) ? "yes" : "no");
}
static void korok_cmd(int argc, char **argv, ControlReply *r) {
    if (argc == 7 && (!strcmp(argv[2], "links") || !strcmp(argv[2], "make") || !strcmp(argv[2], "found") || !strcmp(argv[2], "catch") || !strcmp(argv[2], "direct") ||
                      !strcmp(argv[2], "state"))) {
        kor_dev.op = !strcmp(argv[2], "links") ? 1 : !strcmp(argv[2], "make") ? 2 : !strcmp(argv[2], "found") ? 3
                     : !strcmp(argv[2], "catch") ? 4 : !strcmp(argv[2], "direct") ? 6 : 5;
        kor_dev.hash = (uint32_t)strtoul(argv[3], NULL, 10);
        for (int i = 0; i < 3; i++) kor_dev.pos[i] = strtof(argv[4 + i], NULL);
        kor_dev.pending = 1;
        control_field_int(r, "hash", (int64_t)kor_dev.hash);
        return;
    }
    control_fail(r, "Usage: coop korok links|make|found|catch|direct|state <hash> <x> <y> <z>");
}
