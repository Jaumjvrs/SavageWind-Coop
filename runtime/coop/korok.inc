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
static struct { uint32_t hash; bool was_off; } kor_watch[64];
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
        kor_in[slot].k = *k, kor_in[slot].used = true, kor_in[slot].tries = 0;
        kor_in[slot].first_ns = now, kor_in[slot].next_ns = 0;
        kor_later[i].used = false;
        LOG("[coop] korok: Korok %u (found by a partner earlier): we are near it now, showing it (KOROKLATER)\n", k->hashid);
    }
}
static void korok_frame(Cpu *c) {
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
        // (KOROKHIDE) a hide-and-seek Korok: ours shown at the finder's spot (no links to drive)
        int hr = korok_hide_show(c, korok_actor_here(c, k->hashid), k->pos);
        if (hr) {
            LOG("[coop] korok: Korok %u (hide-and-seek) from player's find: %s\n", k->hashid,
                hr == 1 ? "ours shown at the finder's spot (KOROKHIDE)" : hr == 2 ? "ours is found already" : "could not be shown");
            kor_in[i].used = false;
            continue;
        }
        // (the hidden Korok's actor may exist here already, from the load: still under its rock; drive its creator's
        // input once either way: the game's own link logic makes it come out)
        int r = korok_make(c, k->hashid, k->pos, false);
        LOG("[coop] korok: Korok %u from player's find (try %d): %s (its actor %s here)\n", k->hashid,
            kor_in[i].tries + 1, r > 0 ? "creator's input switched on" : r == 0 ? "no creator found" : "no world",
            korok_actor_here(c, k->hashid) ? "is" : "is not");
        // (issue #38, PR 60 by ryanharbaoui24-svg) no creator yet: the map actors near it may still be streaming in;
        // up to 4 tries, 0.5 s apart
        if (r > 0 || ++kor_in[i].tries >= 4)
            kor_in[i].used = false;
        else
            kor_in[i].next_ns = now + 500000000ull;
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
    if (argc == 7 && (!strcmp(argv[2], "links") || !strcmp(argv[2], "make") || !strcmp(argv[2], "found") || !strcmp(argv[2], "catch"))) {
        kor_dev.op = !strcmp(argv[2], "links") ? 1 : !strcmp(argv[2], "make") ? 2 : !strcmp(argv[2], "found") ? 3 : 4;
        kor_dev.hash = (uint32_t)strtoul(argv[3], NULL, 10);
        for (int i = 0; i < 3; i++) kor_dev.pos[i] = strtof(argv[4 + i], NULL);
        kor_dev.pending = 1;
        control_field_int(r, "hash", (int64_t)kor_dev.hash);
        return;
    }
    control_fail(r, "Usage: coop korok links|make|found|catch <hash> <x> <y> <z>");
}
