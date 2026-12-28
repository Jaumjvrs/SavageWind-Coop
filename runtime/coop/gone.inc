// Part of runtime/coop.c (included there, same translation unit): one world - what one player destroys is gone in the
// other game too.
// ---- (106, GONE; ONEWORLD, 2026-12-03) Facts (a dev probe of the game-data flags, solo runs 2026-12-03): the game records a
// placed enemy killed and a placed breakable broken as the bool game flag "MainField_<actor name>_<HashId>" (gate.inc's
// map-flag convention), turned on as it dies / breaks (seen: 4 camp Bokoblins, a Barrel, 2 Kibako); the blood moon
// turns them off again. The read buffer's bool flags (TriggerParam *(mgr+0xc00), {u32 count, u32 cap, Flag **} at
// +0x08) are sorted by name crc32 (+0xc); value bit 0 of +0xb. A thing whose flag is on is not placed when its map
// part loads.
// Before: a far player's world kept everything the partner had destroyed. A barrel came back whole (objects.inc
// farbreak removed it silently - a model without a body - or broke it in plain sight), the camp's enemies were alive
// there and their shared death replayed the camp chest's scene ("Demo040_0 / EnemyKillAll") for the late player.
// How: every GONE_SCAN_NS we name the Enemy_* and breakables (objects.inc farbrk_name) with a HashId within
// GONE_NAME_M of our Link and find their flags; the flags are polled every frame, and one that turns on is sent
// (COOP_EV_GONE, its name). The other game turns the same flag on with the game's setBool (gate.inc gdt_set_bool), so
// that thing is not placed there when its map part loads. A flag turned on by a received event is not sent back.
// (split tests 2026-12-03) The flag alone does not keep away a thing whose map part is loaded already in the other
// game (a camp 590 m away was): its map object (actor +0x7c8) keeps its own state and makes the actor again ~70 m
// away. So a received one also waits (gone_pend) for its actor - there now or made again later - and that actor dies
// the game's own way: f_7001524598(actor, 1), what a natural break calls (A_DELETE_ACTOR(actor, 0), then the death
// f_7001526bd0: map object bit 0x100000, its static body away). Found with a watchpoint on a barrel's map object
// (a dev probe); a dev kill of the map object solo 2026-12-03: a barrel and 6 boxes gone, no invisible body, not back
// (writing the map object's state by hand left an invisible body). A breakable's flag waits for that death: on as
// it was received (split test 2026-12-03), the near actor - the one with a body - was never made, and the boxes and
// barrel stood there without one.
// The camp (split tests 2026-12-03: the chest's scene "Demo040_0 / EnemyKillAll" played again for the late player, as
// its enemies died there). Its enemies' deaths (LifeZero) feed LinkTags up to one with a revival game flag (the E-6
// camp: LinkTagAnd_4108347035 -> LinkTagAnd_3980530580); that one opens the chest's lock and, on the moment it turns
// on, the scene. Made with its flag on (the camp loading fresh) it is on with no scene. That tag is found from an
// enemy's map data (gone_camp_tag: LinksToObj in the BYML the map object iterates) and its flag sent like the rest;
// here, before the camp's last enemy dies, that flag goes on and the tag's actor is deleted, so its map object makes
// it again from the flag (TAGPROBE solo 2026-12-03: the scene played after the enemies' natural deaths; with the tag
// made again first, it did not). Enemies die here GONE_ENEMY_WAIT_NS after they are received, so the tag's flag is
// here first. Chests (TBox*) are not touched: what is in them stays with whoever opens them. A breakable's own vanish
// here is quiet (objects.inc fb_quiet: not sent back).
// Limits: MainField only. A thing never within GONE_NAME_M of the destroying player is not seen. A breakable the
// other player never comes near is not marked in their save. A camp tag in another map unit file than its enemy is
// not found.
// SAVAGEWIND_COOP_GONE=0 turns this off (it needs SAVAGEWIND_COOP_ONEWORLD=1).
#define GONE_MAX 1024
#define GONE_NAME_M 150.0f
#define GONE_SCAN_NS 1000000000ull
static struct GoneW { uint64_t flag, seen_ns; uint32_t crc; bool val; char name[96]; } gone_w[GONE_MAX];
static int gone_n;
static uint64_t gone_tp;  // the read buffer our flag pointers are from (another one: start again)
// Received ones still to die here when their actor is there (GONE_PEND_MAX: the oldest goes).
#define GONE_PEND_MAX 1024
#define GONE_PEND_NS 250000000ull
#define GONE_ENEMY_WAIT_NS 2000000000ull
static struct GonePend {
    uint64_t flag, due_ns;
    uint32_t hash;
    bool said, set;  // set: its flag is on here already (an enemy's: on as received)
    char actor[80], name[96];
} gone_pend[GONE_PEND_MAX];
static int gone_pend_n;
static bool gone_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(GONE);
    return on && enemyloot_on();
}
static bool gone_tag(const char *n) { return !strncmp(n, "LinkTag", 7); }
static bool gone_name(const char *n) { return !strncmp(n, "Enemy_", 6) || farbrk_name(n); }
static uint64_t gone_camp_tag(uint64_t enemy_mo, char *flag, size_t cap, uint64_t tp);
// Received camp tags waiting for their enemy here (gone_tag_ready); GONE_TAG_WAIT_NS without one: just the flag on.
#define GONE_TAGS 16
#define GONE_TAG_WAIT_NS 6000000000ull
static struct GoneTag { uint64_t flag, at_ns, mo; bool made; char name[96]; } gone_tags[GONE_TAGS];
static int gone_tags_n;
static uint64_t gone_tp_now(void) {
    uint64_t mgr = LD64(A_GDT_MGR), tp = in_guest(mgr) ? LD64(mgr + 0xc00) : 0;
    return in_guest(tp) ? tp : 0;
}
// The bool flag with this name crc in the read buffer (binary search: sorted by crc), or 0.
static uint64_t gone_flag(uint64_t tp, uint32_t crc) {
    uint32_t lo = 0, hi = LD32(tp + 0x08);
    uint64_t ptrs = LD64(tp + 0x10);
    if (!in_guest(ptrs) || hi > FLAG_MAX) return 0;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        uint64_t f = LD64(ptrs + 8ull * mid);
        if (!in_guest(f)) return 0;
        uint32_t fc = LD32(f + 0xc);
        if (fc == crc) return f;
        if (fc < crc) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}
struct GoneCtx { uint64_t tp, now; float me[3]; };
static void gone_watch(uint64_t flag, uint32_t crc, const char *f, uint64_t now);
#define GS_ASK_MAX 512
static char gs_ask[GS_ASK_MAX][96];
static int gs_ask_n;
static bool gs_on(void);
static bool gs_has(uint32_t crc);
static void gone_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    struct GoneCtx *x = ctx;
    float p[3];
    if (actor_dist(a, x->me, p) > GONE_NAME_M) return;
    uint32_t hid = actor_hash(c, a);
    if (!hid) return;
    char f[96];
    if (snprintf(f, sizeof f, "MainField_%s_%u", name, hid) >= (int)sizeof f) return;
    uint32_t crc = crc_of(f);
    for (int i = 0; i < gone_n; i++)
        if (gone_w[i].crc == crc) {
            gone_w[i].seen_ns = x->now;
            return;
        }
    uint64_t flag = gone_flag(x->tp, crc);
    if (!flag) return;
    gone_watch(flag, crc, f, x->now);
    // An enemy's camp tag (see above), watched with it.
    char tf[96];
    uint64_t mo = LD64(a + ACTOR_MAPOBJ);
    if (strncmp(name, "Enemy_", 6) || !in_guest(mo) || !gone_camp_tag(mo, tf, sizeof tf, x->tp)) return;
    uint32_t tc = crc_of(tf);
    for (int i = 0; i < gone_n; i++) if (gone_w[i].crc == tc) return;
    uint64_t tfl = gone_flag(x->tp, tc);
    if (tfl) gone_watch(tfl, tc, tf, x->now), LOG("[coop] gone: %s: its camp's tag %s watched\n", f, tf);
}
static void gone_watch(uint64_t flag, uint32_t crc, const char *f, uint64_t now) {
    int k = gone_n;
    if (k == GONE_MAX) {  // full: replace the longest unseen
        k = 0;
        for (int i = 1; i < gone_n; i++) if (gone_w[i].seen_ns < gone_w[k].seen_ns) k = i;
    } else {
        gone_n++;
    }
    gone_w[k] = (struct GoneW){.flag = flag, .seen_ns = now, .crc = crc, .val = LD8(flag + 0xb) & 1};
    snprintf(gone_w[k].name, sizeof gone_w[k].name, "%s", f);
    // (GONESESSION) A guest's save of this world can be older than the host's: what is whole here is asked about once
    // (the same event, its last byte '?'); the host answers with a plain one when it is gone in his world. The host asks too (breakables): a guest whose
    // older save has it gone, and who did not break it in this session, gets it back (his flag off).
    if (!gone_w[k].val && gs_on() && coop_net_on() && (!coop_net_is_host() || (strncmp(f + 10, "Enemy_", 6) && !gone_tag(f + 10))) && !gs_has(crc) && strlen(f) < sizeof ((CoopGone *)0)->flag - 2 &&
        gs_ask_n < GS_ASK_MAX)
        snprintf(gs_ask[gs_ask_n++], sizeof gs_ask[0], "%s", f);
}
// ---- The map data as loaded (2026-12-03): a map object's BYML iterator at +0x28 {file, its object's dict node}; the
// file little-endian ("YB"): key table offset at +4, string table at +8; a dict node 0xc1 | count << 8, then entries
// {key index | type << 24, value}; strings 0xa0 (string table index), uints 0xd3, arrays 0xc0 (count, types padded
// to 4, values). Map objects lie in arrays 0x70 apart (one per map unit file).
#define MO_STRIDE 0x70
#define MO_SCAN 12000
static const char *byml_str(uint64_t tab, uint32_t i) {
    if (!in_guest(tab) || LD8(tab) != 0xc2 || i >= (LD32(tab) >> 8)) return NULL;
    return (const char *)(uintptr_t)(tab + LD32(tab + 4 + 4ull * i));
}
static bool byml_get(uint64_t file, uint64_t node, const char *key, uint8_t *type, uint32_t *val) {
    if (!in_guest(file) || !in_guest(node) || LD16(file) != 0x4259 || LD8(node) != 0xc1) return false;
    uint32_t n = LD32(node) >> 8;
    uint64_t keys = file + LD32(file + 4);
    for (uint32_t i = 0; i < n && i < 256; i++) {
        uint32_t w = LD32(node + 4 + 8ull * i);
        const char *k = byml_str(keys, w & 0xffffff);
        if (k && !strcmp(k, key)) { *type = (uint8_t)(w >> 24), *val = LD32(node + 8 + 8ull * i); return true; }
    }
    return false;
}
static bool mo_info(uint64_t mo, char *name, size_t cap, uint32_t *hash) {
    uint64_t file = LD64(mo + 0x28), node = LD64(mo + 0x30);
    uint8_t t;
    uint32_t v;
    if (!byml_get(file, node, "HashId", &t, &v) || (t != 0xd3 && t != 0xd1)) return false;
    *hash = v;
    if (!name) return true;
    const char *s = byml_get(file, node, "UnitConfigName", &t, &v) && t == 0xa0 ? byml_str(file + LD32(file + 8), v) : NULL;
    return s && snprintf(name, cap, "%s", s) < (int)cap;
}
// The map object with this HashId in the same array (map unit file) as `from`, or 0.
static uint64_t mo_find(uint64_t from, uint32_t hash) {
    uint64_t file = LD64(from + 0x28);
    for (int dir = -1; dir <= 1; dir += 2)
        for (int i = dir < 0 ? 0 : 1; i < MO_SCAN; i++) {
            uint64_t m = from + (int64_t)dir * i * MO_STRIDE;
            uint32_t h;
            if (!in_guest(m) || LD64(m + 0x28) != file || !mo_info(m, NULL, 0, &h)) break;
            if (h == hash) return m;
        }
    return 0;
}
// The camp's saved tag above an enemy: its LifeZero link, then BasicSig links (up to 3), to the first LinkTag with a
// game flag (the E-6 camp: Enemy -LifeZero-> LinkTagAnd_4108347035 -BasicSig-> LinkTagAnd_3980530580, a revival flag;
// that one -> NAnd -> And -> EventTag Demo040_0, the scene; and -> NOr -ForbidAttention-> the chest's lock). Its
// map object, or 0; its flag's name in `flag`.
static uint64_t gone_camp_tag(uint64_t enemy_mo, char *flag, size_t cap, uint64_t tp) {
    uint64_t mo = enemy_mo;
    const char *want = "LifeZero";
    for (int depth = 0; depth < 4; depth++) {
        uint64_t file = LD64(mo + 0x28), node = LD64(mo + 0x30), next = 0;
        uint8_t t;
        uint32_t v;
        if (!byml_get(file, node, "LinksToObj", &t, &v) || t != 0xc0) return 0;
        uint64_t arr = file + v;
        uint32_t n = LD32(arr) >> 8;
        uint64_t vals = arr + 4 + ((n + 3) & ~3u);
        for (uint32_t i = 0; i < n && i < 64; i++) {  // (a LinkTag's links: other things too, e.g. a SwitchTimeLag)
            uint64_t link = file + LD32(vals + 4ull * i);
            uint32_t dh, h;
            const char *def = byml_get(file, link, "DefinitionName", &t, &v) && t == 0xa0 ?
                              byml_str(file + LD32(file + 8), v) : NULL;
            if (!def || strcmp(def, want) || !byml_get(file, link, "DestUnitHashId", &t, &dh)) continue;
            uint64_t m = mo_find(mo, dh);
            char name[64];
            if (!m || !mo_info(m, name, sizeof name, &h) || strncmp(name, "LinkTag", 7)) continue;
            if (snprintf(flag, cap, "MainField_%s_%u", name, h) < (int)cap && gone_flag(tp, crc_of(flag))) return m;
            if (!next) next = m;
        }
        if (!next) return 0;
        mo = next, want = "BasicSig";
    }
    return 0;
}

// The pending ones whose actor is here die the game's own way (after the walk: not while it runs).
struct GonePendCtx { int n; uint64_t a[16]; int k[16]; };
static void gone_pend_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    struct GonePendCtx *x = ctx;
    if (x->n == 16) return;
    uint32_t hid = 0;
    for (int i = 0; i < gone_pend_n; i++) {
        if (strcmp(gone_pend[i].actor, name)) continue;
        if (!hid && !(hid = actor_hash(c, a))) return;
        if (gone_pend[i].hash == hid) { x->a[x->n] = a, x->k[x->n++] = i; return; }
    }
}
// ---- GONESESSION (Salon, 2026-12-23, two-game test: an ore deposit broken while the other player was away - or before
// they came back into the room - stood there whole for them, with a second set of loot). As SESSIONKILLS does for the
// enemies: every breakable broken in this session, ours and the partners', is kept until the blood moon. A player who
// appears hears of all of them again; a world loaded again (a Game Over, the host's save) gets back the ones its save
// does not know. SAVAGEWIND_COOP_GONESESSION=0: off.
#define GS_MAX 2048
#define GS_SEND_PER_FRAME 6
#define GS_FAR_M 2500.0f  // the breaker is this far: nothing of that place is loaded here, the flag goes on at once
static struct { uint32_t crc; char name[96]; } gs_list[GS_MAX];
static int gs_n, gs_send_i = -1;
static bool gs_on(void) { static int on = -1; return sw_on_c(GONESESSION, &on); }
static void gs_record(const char *f) {
    if (!gs_on() || strncmp(f, "MainField_", 10) || !strncmp(f + 10, "Enemy_", 6) || gone_tag(f + 10) || gs_n >= GS_MAX) return;
    uint32_t crc = crc_of(f);
    for (int i = 0; i < gs_n; i++) if (gs_list[i].crc == crc) return;
    gs_list[gs_n].crc = crc;
    snprintf(gs_list[gs_n++].name, sizeof gs_list[0].name, "%s", f);
}
static bool gs_has(uint32_t crc) {
    for (int i = 0; i < gs_n; i++) if (gs_list[i].crc == crc) return true;
    return false;
}
static void gs_clear(void) { gs_n = 0, gs_send_i = -1; }
static void gone_wait(uint64_t flag, const char *name, bool enemy);
static bool coop_save_busy(void);
static void gs_frame(uint64_t tp) {
    static bool was_in;
    static uint32_t players_was;
    bool in = local_in_world() && !reload_guard();
    if (in && !was_in && gs_n && gs_on()) {
        int k = 0;
        for (int i = 0; i < gs_n; i++) {
            uint64_t flag = gone_flag(tp, gs_list[i].crc);
            if (flag && !(LD8(flag + 0xb) & 1)) gone_wait(flag, gs_list[i].name, false), k++;
        }
        LOG("[coop] gone session: world loaded: %d of %d broken things are whole in this save, they go again\n", k, gs_n);
    }
    was_in = in;
    if (!gs_on() || !coop_net_on()) { players_was = 0; return; }
    if (!in) return;
    uint32_t players = coop_net_players(3.0);
    if (players & ~players_was && gs_n) {
        gs_send_i = 0;
        LOG("[coop] gone session: another player appeared (players %x -> %x): sending our %d broken things\n",
            players_was, players, gs_n);
    }
    players_was = players;
    if (!players) gs_ask_n = 0;
    for (int k = 0; k < GS_SEND_PER_FRAME && gs_ask_n; k++) {
        CoopGone e = {{0}};
        snprintf(e.flag, sizeof e.flag, "%s", gs_ask[gs_ask_n - 1]);
        e.flag[sizeof e.flag - 1] = '?';
        if (!coop_net_send_event(COOP_EV_GONE, &e, sizeof e)) break;
        gs_ask_n--;
    }
    for (int k = 0; k < GS_SEND_PER_FRAME && gs_send_i >= 0 && gs_send_i < gs_n; k++) {
        CoopGone e = {{0}};
        snprintf(e.flag, sizeof e.flag, "%s", gs_list[gs_send_i].name);
        if (!coop_net_send_event(COOP_EV_GONE, &e, sizeof e)) break;  // (queue full: again next frame)
        gs_send_i++;
    }
    if (gs_send_i >= gs_n) gs_send_i = -1;
}
// (objects.inc) Is this thing's game flag on: it broke here?
static bool gone_flag_on(const char *name, uint32_t hash) {
    char f[96];
    uint64_t tp = gone_tp_now(), flag;
    if (!gone_on() || !tp || snprintf(f, sizeof f, "MainField_%s_%u", name, hash) >= (int)sizeof f) return false;
    flag = gone_flag(tp, crc_of(f));
    return flag && (LD8(flag + 0xb) & 1);
}
// A received camp tag's flag on (our poll not sending it back).
static void gone_tag_on(Cpu *c, struct GoneTag *t) {
    for (int i = 0; i < gone_n; i++) if (gone_w[i].flag == t->flag) gone_w[i].val = true;
    if (!(LD8(t->flag + 0xb) & 1) && !gdt_set_bool(c, t->name, true)) LOG("[coop] gone: %s: its flag - FAILED\n", t->name);
}
// Before an enemy dies here: is its camp's tag (received) to be made again first? true: wait (not yet).
static bool gone_tag_wait(Cpu *c, uint64_t enemy, uint64_t tp, uint64_t now) {
    if (!gone_tags_n) return false;
    char tf[96];
    uint64_t emo = LD64(enemy + ACTOR_MAPOBJ), tm = in_guest(emo) ? gone_camp_tag(emo, tf, sizeof tf, tp) : 0;
    if (!tm) return false;
    for (int i = 0; i < gone_tags_n; i++) {
        struct GoneTag *t = &gone_tags[i];
        if (strcmp(t->name, tf)) continue;
        if (!t->made) {  // its flag on, its actor deleted: its map object makes it again, on
            gone_tag_on(c, t);
            uint64_t ta = LD64(tm + 0x38);
            if (in_guest(ta)) despawn_now(c, ta, ACTOR_DELETE_REASON);
            t->made = true, t->mo = tm, t->at_ns = now;
            LOG("[coop] gone: %s (the other game's): on here, its actor made again before the camp's enemies die\n",
                t->name);
            return true;
        }
        if (in_guest(LD64(tm + 0x38)) || now - t->at_ns > GONE_TAG_WAIT_NS) {
            LOG("[coop] gone: %s %s: the camp's enemies die now\n", t->name,
                in_guest(LD64(tm + 0x38)) ? "made again" : "not made again yet (waited too long)");
            gone_tags[i--] = gone_tags[--gone_tags_n];
            return false;
        }
        return true;
    }
    return false;
}
static void gone_pend_frame(Cpu *c) {
    struct GonePendCtx x = {0};
    uint64_t now = plat_now_ns(), tp = gone_tp_now();
    walk_actors(c, gone_name, gone_pend_seen, &x);
    bool drop[GONE_PEND_MAX] = {0};
    for (int j = 0; j < x.n; j++) {
        struct GonePend *g = &gone_pend[x.k[j]];
        if (now < g->due_ns) continue;
        if (g->set && !(LD8(g->flag + 0xb) & 1)) {  // off again (the blood moon): it is back for both
            drop[x.k[j]] = true;
            continue;
        }
        // A breakable only whole and loaded (map object +0: 0x800 on, 0x200 / 0x200000 off - 0x08000883): killed in
        // the 50-70 m swap (0x0820028b, split test 2026-12-03) it came back, a box without a body.
        uint64_t mo = LD64(x.a[j] + ACTOR_MAPOBJ);
        uint32_t mf = in_guest(mo) ? LD32(mo) : 0;
        if (!g->set && ((mf & 0x200200u) || !(mf & 0x800u))) continue;
        if (g->set && tp && gone_tag_wait(c, x.a[j], tp, now)) continue;
        float me[3] = {0}, p[3];
        float d = player_pos(me) ? actor_dist(x.a[j], me, p) : -1.0f;
        loot_little_theirs(g->hash);
        fb_quiet(g->hash);  // (objects.inc: this vanish is not a break of ours to send)
        Cpu saved = *c;
        c->x[0] = x.a[j], c->x[1] = 1;
        guest_call(c, 0x7001524598ull);  // (the natural death, see above)
        bool ok = c->x[0] & 1;
        *c = saved;
        if (ok) {
            drop[x.k[j]] = true;
            for (int i = 0; i < gone_n; i++) if (gone_w[i].flag == g->flag) gone_w[i].val = true;  // (not sent back)
            if (!g->set && !(LD8(g->flag + 0xb) & 1) && !gdt_set_bool(c, g->name, true))
                LOG("[coop] gone: %s: its flag - FAILED\n", g->name);
        }
        if (ok || !g->said)
            LOG("[coop] gone: %s %u (the other game's) here, %.0f m from us, map object %08x -> %08x: %s\n", g->actor,
                g->hash, d, mf, in_guest(mo) ? LD32(mo) : 0,
                ok ? "gone the game's way" : "the game said not now (carried?), trying again");
        g->said = true;
    }
    int n = 0;
    for (int i = 0; i < gone_pend_n; i++) if (!drop[i]) gone_pend[n++] = gone_pend[i];
    gone_pend_n = n;
}
static void gone_frame(Cpu *c) {
    if (!gone_on()) return;
    uint64_t tp = gone_tp_now();
    if (tp != gone_tp) gone_tp = tp, gone_n = 0, gone_pend_n = 0, gone_tags_n = 0;
    if (tp && !coop_save_busy()) gs_frame(tp);
    if (!tp || !local_in_world()) return;
    for (int i = 0; i < gone_n; i++) {
        struct GoneW *w = &gone_w[i];
        bool v = LD8(w->flag + 0xb) & 1;
        if (v == w->val) continue;
        w->val = v;
        if (!v) continue;  // (the blood moon)
        if (reload_guard()) {  // (RELOADGUARD: the save's own flag, not a destruction)
            LOG("[coop] gone: %s turned on while a save loads: not sent\n", w->name);
            continue;
        }
        gs_record(w->name);
        CoopGone e = {{0}};
        snprintf(e.flag, sizeof e.flag, "%s", w->name);
        bool ok = coop_net_send_event(COOP_EV_GONE, &e, sizeof e);
        LOG("[coop] gone: %s turned on here: sent%s\n", w->name, ok ? "" : " (failed: queue full or no peer)");
    }
    static uint64_t scan_ns, pend_ns;
    uint64_t now = plat_now_ns();
    for (int i = 0; i < gone_tags_n; i++) {  // (no enemy of that camp here to die: the camp loads with it on)
        struct GoneTag *t = &gone_tags[i];
        if (t->made || now - t->at_ns < GONE_TAG_WAIT_NS) continue;
        gone_tag_on(c, t);
        LOG("[coop] gone: %s (the other game's): on here (no enemy of its camp here)\n", t->name);
        gone_tags[i--] = gone_tags[--gone_tags_n];
    }
    char area[64];
    if (gone_pend_n && now >= pend_ns) {
        pend_ns = now + GONE_PEND_NS;
        local_area(area, sizeof area);
        if (!strcmp(area, "MainField")) gone_pend_frame(c);
    }
    if (now < scan_ns) return;
    scan_ns = now + GONE_SCAN_NS;
    local_area(area, sizeof area);
    struct GoneCtx x = {tp, now, {0}};
    if (strcmp(area, "MainField") || !player_pos(x.me)) return;
    walk_actors(c, gone_name, gone_seen, &x);
}
// (gate.inc world_event_from) COOP_EV_GONE: the same flag on here.
// (sim k2 2026-12-04: the host killed a camp 400 m from the guest; the guest set the kills' flags from FARDEATH
// (gate.inc) and this poll sent them back as its own. The host, whose game had not yet set them on its dying enemies,
// then deleted those bodies "the game's way" and saw a ghost second death of each.) A flag the other module sets here
// for the partner (FARDEATH, SESSIONKILLS) is taken as already seen.
static void gone_quiet(const char *name) {
    if (!gone_on()) return;
    uint64_t tp = gone_tp_now(), flag = tp ? gone_flag(tp, crc_of(name)) : 0;
    for (int i = 0; flag && i < gone_n; i++) if (gone_w[i].flag == flag) gone_w[i].val = true;
}
static void gone_wait(uint64_t flag, const char *name, bool enemy) {
    const char *nm = name + 10, *us = strrchr(nm, '_');
    if (!us || us == nm || us - nm >= (int)sizeof gone_pend[0].actor) return;
    for (int i = 0; i < gone_pend_n; i++) if (gone_pend[i].flag == flag) return;  // (waiting already)
    if (gone_pend_n == GONE_PEND_MAX) memmove(gone_pend, gone_pend + 1, sizeof gone_pend[0] * --gone_pend_n);
    struct GonePend *g = &gone_pend[gone_pend_n++];
    *g = (struct GonePend){.flag = flag, .hash = (uint32_t)strtoul(us + 1, NULL, 10), .set = enemy,
                           .due_ns = enemy ? plat_now_ns() + GONE_ENEMY_WAIT_NS : 0};
    memcpy(g->actor, nm, us - nm);
    snprintf(g->name, sizeof g->name, "%s", name);
}
// Every other player is GS_FAR_M or more from us in the overworld (so whoever sent it is).
static bool gone_breaker_far(void) {
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    float me[3];
    if (strcmp(area, "MainField") || !player_pos(me)) return false;
    int n = 0;
    for (int pid = 0; pid < COOP_MAX_PLAYERS; pid++) {
        if (pid == coop_net_my_id()) continue;
        CoopState rs;
        double age = 99;
        coop_net_view(pid);
        bool have = coop_net_get_remote(&rs, &age) && age < 10.0;
        coop_net_view(-1);
        if (!have) continue;
        if (!(rs.flags & COOP_FLAG_IN_WORLD) || rs.area != here) return false;
        float dx = rs.pos[0] - me[0], dz = rs.pos[2] - me[2];
        if (dx * dx + dz * dz < GS_FAR_M * GS_FAR_M) return false;
        n++;
    }
    return n > 0;
}
static void gone_event(Cpu *c, const uint8_t *data, int len) {
    CoopGone e;
    if (len != (int)sizeof e) return;
    memcpy(&e, data, sizeof e);
    if (!coop_gone_ok(&e)) { LOG("[coop] gone: a bad event dropped\n"); return; }
    if (!gone_on()) return;
    bool ask = e.flag[sizeof e.flag - 1] == '?';
    e.flag[sizeof e.flag - 1] = 0;
    uint64_t tp = gone_tp_now(), flag = tp ? gone_flag(tp, crc_of(e.flag)) : 0;
    if (ask) {  // (GONESESSION: the other game has this one whole)
        if (!flag || !(LD8(flag + 0xb) & 1) || !local_in_world() || reload_guard()) return;
        if (!coop_net_is_host() && !gs_has(crc_of(e.flag))) {  // (the host's world counts)
            for (int i = 0; i < gone_n; i++) if (gone_w[i].flag == flag) gone_w[i].val = false;
            LOG("[coop] gone: %s: gone in our save only, whole in the host's world: its flag off again%s\n", e.flag,
                gdt_set_bool(c, e.flag, false) ? "" : " - FAILED");
            return;
        }
        bool ok = coop_net_send_event(COOP_EV_GONE, &e, sizeof e);
        LOG("[coop] gone: %s: whole in the other player's save, gone in ours: told%s\n", e.flag, ok ? "" : " (failed)");
        return;
    }
    if (!flag) { LOG("[coop] gone: %s: no such flag here\n", e.flag); return; }
    gs_record(e.flag);
    if (LD8(flag + 0xb) & 1) return;  // (on already: the shared kill / break did it here too)
    // Ours first, so it is not sent back when the poll sees it turn on.
    for (int i = 0; i < gone_n; i++) if (gone_w[i].flag == flag && !gone_tag(e.flag + 10)) gone_w[i].val = true;
    // A camp's tag: on before its last enemy dies here (gone_tag_wait), or after GONE_TAG_WAIT_NS.
    if (gone_tag(e.flag + 10)) {
        for (int i = 0; i < gone_tags_n; i++) if (gone_tags[i].flag == flag) return;
        if (gone_tags_n == GONE_TAGS) { LOG("[coop] gone: %s: too many camps at once, dropped\n", e.flag); return; }
        struct GoneTag *t = &gone_tags[gone_tags_n++];
        *t = (struct GoneTag){.flag = flag, .at_ns = plat_now_ns()};
        snprintf(t->name, sizeof t->name, "%s", e.flag);
        LOG("[coop] gone: %s (the other game's camp): waits for its enemies here\n", e.flag);
        return;
    }
    // An enemy's flag on now; a breakable's once its actor dies here (see above).
    bool enemy = !strncmp(e.flag + 10, "Enemy_", 6), ok = !enemy || gdt_set_bool(c, e.flag, true);
    // (GONESESSION) the player who broke it is far: nothing of that place is loaded here, so its flag goes on right
    // away - it is in our save even if we never go there. (Nearer, it waits for its actor, see above.)
    if (!enemy && gs_on() && gone_breaker_far()) {
        bool set = gdt_set_bool(c, e.flag, true);
        LOG("[coop] gone: %s (the other game's, far away): %s\n", e.flag, set ? "on here too" : "its flag - FAILED");
        if (set) return;
    }
    LOG("[coop] gone: %s (the other game's): %s\n", e.flag,
        !ok ? "its flag - FAILED" : enemy ? "on here too" : "waits for its actor here");
    // And its actor, there now or made again by its map object, dies here too (gone_pend_frame).
    if (ok) gone_wait(flag, e.flag, enemy);
}
