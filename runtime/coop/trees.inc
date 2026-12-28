// Part of runtime/coop.c (included there, same translation unit): trees cut down in one game fall in the other too.
// (2026-11-15, play report: "se eu corto uma árvore deveria ser cortada no outro jogo e vice versa"; protocol 54)
//
// RE (offline, not yet probed live): a placed tree is an actor with a map
// HashId and the AI class LumberjackTree (also signboards / scaffolds); ai = FUN 0x7000951a50(actor) (vtable
// 0x7001c71338). ai+0x24c byte = 1 once it fell (written only by the fell); ai+0x2b8 -> float[3] fall direction;
// ai+0x2dc byte = felled at once (bomb); ai+0x38 = the cut-state object. Felling = FUN 0x700095157c(ai): it spawns the
// stump and the log itself (it returns at once when actor+0x694 != 0). Trees have no save flag: a cut tree grows back
// when its area reloads, so only the live fall is shared.
// Sender: every 8 frames the trees within TREE_NEAR_M of our Link are looked at; a fell flag going 0 -> 1 is sent
// (unless we felled it for the other player). Receiver: the same tree (HashId) is felled the game's way; a tree not
// loaded here yet waits in a short list. Drops (branches, apples) come from each game's own tree.
// SAVAGEWIND_COOP_TREES=0: off. Dev: `coop tree` (nearest tree's fields) / `coop treecut` (fell the nearest tree).
#define A_TREE_AI 0x7000951a50ull      // (x0 tree actor) -> the LumberjackTree AI, or 0
#define A_TREE_FELL 0x700095157cull    // (x0 ai)
#define A_TREE_HIT 0x7001164cb4ull     // LumberjackTree's cut marks and hit reaction
#define TREE_AI_VT 0x7001c71338ull
// (2026-11-15 play: an axe cut in a dense forest was never seen - with 80 m and 384 slots the list filled up with
// other trees before the one cut 3 m away. A cut is made right next to our Link: 35 m is plenty.)
#define TREE_NEAR_M 80.0f  // (2026-11-15 22:20 probe: 30 tree actors within 70 m, list was never full; 80 m so a partner watching from afar retries a refused fell too)
// (user's split test 2026-12-07: lightning felled a birch 84 m from our Link; trees past TREE_NEAR_M are not watched,
// so its stump matched no tree and the cut was never sent.) New stumps are looked at out to the shared circle; one with
// no watched tree finds its tree among the map objects (tz_mo_at).
#define TREE_STUMP_M 160.0f
#define TREE_MAX 768
#define TREE_PENDING 32

static bool trees_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(TREES);
    return on;
}
static bool tree_hits_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(TREEHITS);
    return on;
}
static bool tree_name(const char *n) {
    if (strncmp(n, "Obj_Tree", 8) && strncmp(n, "FldObj_SignboardWood_", 21) && strncmp(n, "FldObj_ScaffoldWood_", 20) &&
        strncmp(n, "FldObj_EnemyLookoutBanana", 25) && strncmp(n, "FldObj_RockLayerMossTree", 24))
        return false;
    return !strstr(n, "_Stump") && !strstr(n, "_Trunk");
}
struct Tree { uint64_t actor, ai; uint32_t hash, id; uint8_t fell; float x, z; int32_t life; };  // id: the actor's proc id
static struct Tree trees[TREE_MAX], trees_new[TREE_MAX];
static int tree_n, tree_new_n;
static uint32_t tree_applied[64];  // hashes we felled for the other player (no echo)
static int tree_applied_next;
static struct { uint32_t hash; float dir[3]; uint8_t instant; uint64_t until_ns, fail_ns; } tree_wait[TREE_PENDING];
static struct { CoopTreeHit hit; uint64_t until_ns; } tree_hits[TREE_PENDING];
static int tree_hit_n;
static uint64_t tree_hit_mem;
static struct { uint32_t hash; float from[2]; } tree_from[16];  // (where the partner's last hits came from: TREELIVE)
static int tree_from_next;
// (TREELIVE, split 2026-12-06: conifer 2586293339 at -862.5 2293.1, a tree actor the map puts on a stump, loads
// with life 22-32 of 40 untouched; both games listed it as damaged and woke it for each other forever) a tree
// counts as damaged only once a hit was seen here: ours (its life dropped) or the partner's applied.
static uint32_t tree_hurt[64];
static int tree_hurt_next;
static bool tree_hurt_has(uint32_t hash) {
    for (int i = 0; i < 64; i++)
        if (tree_hurt[i] == hash) return true;
    return false;
}
// (sims gh1/gh2: that tree also stands again within a frame or two of every fell - its map part makes it again -
// so each game felled it again for the other one, forever) a tree standing again within TREE_QUICK_NS of being
// down is left out of the live lists: its cut does not last here, not even for one player.
#define TREE_QUICK_NS 3000000000ull
static uint32_t tree_quick[16];
static int tree_quick_next;
static bool tree_quick_has(uint32_t hash) {
    for (int i = 0; i < 16; i++)
        if (tree_quick[i] == hash) return true;
    return false;
}
// (user's split test 2026-12-08, sim fc1h: the stump conifer cut with the partner >150 m away was standing for the
// partner when it came back, no trunk; its cut there then left two trunks in the first game) That tree's felled state
// is a new tree actor of its map object, fell flag 0, while the map object says felled (0x00100000, flags 08980493):
// it looked standing again, so it was left out of the live lists. Other trees' felled actors go with their map object
// keeping no actor (sims fc1h, mt5g), so this only reads that tree as down.
static bool tree_mo_felled(const struct Tree *t) {
    uint64_t mo = LD64(t->actor + 0x7c8);
    return in_guest(mo) && LD64(mo + 0x38) == t->actor && (LD32(mo) & 0x00100000u);
}
static void tree_mo_felled_trunk(Cpu *c, const struct Tree *t);  // (after the tree zones)
static void tree_hurt_add(uint32_t hash) {
    if (!tree_hurt_has(hash)) tree_hurt[tree_hurt_next] = hash, tree_hurt_next = (tree_hurt_next + 1) % 64;
}
// (trees seen here below their max life, hit or loaded so: only those swap for a whole one past ~30 m, sim zk2)
static uint32_t tree_low[64];
static int tree_low_next;
static bool tree_low_has(uint32_t hash) {
    for (int i = 0; i < 64; i++)
        if (tree_low[i] == hash) return true;
    return false;
}

static uint64_t tree_ai(Cpu *c, uint64_t actor) {
    Cpu saved = *c;
    c->x[0] = actor;
    guest_call(c, A_TREE_AI);
    uint64_t ai = c->x[0];
    *c = saved;
    return in_guest(ai) && LD64(ai) == TREE_AI_VT ? ai : 0;
}
static float tree_me[3];
// (2026-11-15 probe: 15 trees watched in that forest, yet the player's axe cut was never sent. Likely: a real cut swaps
// the tree for stump + log within a few frames, so the 8-frame scan never sees the fell flag on the tree actor.) A new
// stump within 2.5 m of a tree watched in the last scan is a cut of that tree too (once per tree: tree_sent).
static struct { uint64_t actor; uint32_t id; float x, z; } stump_new[16];
static uint32_t stumps_seen[64];
static int stump_new_n, stumps_next;
// (TREE_STUMP_M) Where the tree actors past TREE_NEAR_M stood at the last scan (no game calls): a new stump with no
// watched tree is a cut only where such a tree stood just before. (Sim rb2g: a stump the save already had, shown again
// when our Link came back to the area, was taken for a cut and the other game felled that tree.)
#define TREE_FAR_MAX 256
static struct { float x, z; } tree_far[TREE_FAR_MAX], tree_far_new[TREE_FAR_MAX];
static int tree_far_n, tree_far_new_n;
static uint32_t tree_sent[32];
static int tree_sent_next;
static bool tree_was_sent(uint32_t h) {
    for (int i = 0; i < 32; i++)
        if (tree_sent[i] == h) return true;
    return false;
}
// (2026-11-15 play, 21:40: in a forest only 1-2 trees were watched and an axe cut was never seen. Counters for the
// play log: what the scan found and why trees were left out; a stump that appears near us is logged, it proves a cut.)
static struct { int names, far, noai, nohash; char noai_name[48]; } tree_diag;
static void trunk_forget(uint32_t hash);  // (trunks below)
static bool tree_or_stump(const char *n) { return tree_name(n) || (!strncmp(n, "Obj_Tree", 8) && strstr(n, "_Stump")); }
static void tree_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)ctx;
    float dx = LDF32(a + ACTOR_MTX + 12) - tree_me[0], dz = LDF32(a + ACTOR_MTX + 44) - tree_me[2];
    if (strstr(name, "_Stump")) {
        if (dx * dx + dz * dz > TREE_STUMP_M * TREE_STUMP_M || stump_new_n == 16) return;
        uint32_t id = LD32(a + PROC_ID);
        for (int i = 0; i < 64; i++)  // (64: an area with many old stumps must not cycle them back as new)
            if (stumps_seen[i] == id) return;
        stump_new[stump_new_n].actor = a;
        stump_new[stump_new_n].id = id;
        stump_new[stump_new_n].x = LDF32(a + ACTOR_MTX + 12);
        stump_new[stump_new_n++].z = LDF32(a + ACTOR_MTX + 44);
        return;
    }
    tree_diag.names++;
    if (dx * dx + dz * dz > TREE_NEAR_M * TREE_NEAR_M) {
        tree_diag.far++;
        if (dx * dx + dz * dz <= TREE_STUMP_M * TREE_STUMP_M && tree_far_new_n < TREE_FAR_MAX)
            tree_far_new[tree_far_new_n].x = LDF32(a + ACTOR_MTX + 12), tree_far_new[tree_far_new_n++].z = LDF32(a + ACTOR_MTX + 44);
        return;
    }
    if (tree_new_n >= TREE_MAX) {
        static int said;
        if (!said++) LOG("[coop] trees: more than %d trees near us, some not watched\n", TREE_MAX);
        return;
    }
    struct Tree t = {.actor = a};
    for (int i = 0; i < tree_n; i++)  // (known from the last scan: no game calls)
        if (trees[i].actor == a) { t = trees[i]; break; }
    if (!t.ai) {
        t.ai = tree_ai(c, a);
        if (!t.ai) { tree_diag.noai++, snprintf(tree_diag.noai_name, sizeof tree_diag.noai_name, "%s", name); return; }
        t.hash = actor_hash(c, a);
        if (!t.hash) { tree_diag.nohash++; return; }
        t.id = LD32(a + PROC_ID);
        t.fell = LD8(t.ai + 0x24c);  // (already down when we first see it: not ours to send)
        // (user's split test 2026-12-07: a tree cut, grown back once both went away, and cut again was not sent - its
        // HashId was still in the sent list from the first cut. A new tree actor standing: a cut of it is new.)
        if (!t.fell) {
            for (int i = 0; i < 32; i++)
                if (tree_sent[i] == t.hash) tree_sent[i] = 0;
            for (int i = 0; i < 64; i++)
                if (tree_applied[i] == t.hash) tree_applied[i] = 0;
            trunk_forget(t.hash);
        }
    }
    t.x = LDF32(a + ACTOR_MTX + 12), t.z = LDF32(a + ACTOR_MTX + 44);
    trees_new[tree_new_n++] = t;
}
static bool tree_was_applied(uint32_t h) {
    for (int i = 0; i < 64; i++)
        if (tree_applied[i] == h) return true;
    return false;
}
// Fell this tree the game's way. False: not possible here (already down, no cut state, busy).
static void tree_live_down(uint32_t hash, float x, float z);
static void fruit_tick(Cpu *c, uint64_t now);  // (FRUITFALL, at the end)
static void fruit_move_frame(Cpu *c);
static void fruit_moon(void);
static void fruit_tree_fell(Cpu *c, float x, float z, const char *tree);
static void treedrop_note(float x, float z);  // (drops.inc: TREEDROP)
static void treedrop_mute(float x, float z);
static void fruit_reset(void);
static void fruit_drop_actors(void);
#define A_PROC_ENTER_CALC 0x7001515988ull  // (TREEWAKE below)
static bool tree_wake_on(void);
// (user's split test 2026-12-08, sims tf6g/tf7g: a partner's cut 20-30 m from our Link left our tree actor standing
// beside its stump and trunk, map object flags 08080893, until our Link came near; the cutter's map object reads
// 08880893 at once and 08980093 with no actor a second later) The cut's map-object bit 0x00800000, as the cutter's
// game has it: the tree actor then goes as there. Only for a tree in calc (its AI runs the cut; tree_fell puts it
// there first). Part of SAVAGEWIND_COOP_TREEWAKE.
static void tree_cut_bit(uint64_t actor) {
    if (!tree_wake_on()) return;
    uint64_t mo = LD64(actor + 0x7c8);
    if (in_guest(mo) && LD64(mo + 0x38) == actor) ST32(mo, LD32(mo) | 0x00800000u);
}
static uint64_t tree_life(Cpu *c, const struct Tree *t);
static bool tree_fell(Cpu *c, const struct Tree *t, const float dir[3], uint8_t instant, bool for_partner) {
    if (!in_guest(t->actor) || LD64(t->ai) != TREE_AI_VT || LD8(t->ai + 0x24c) || LD32(t->actor + 0x694) ||
        !in_guest(LD64(t->ai + 0x38)))
        return false;
    uint64_t d = LD64(t->ai + 0x2b8);
    if (in_guest(d) && (dir[0] != 0 || dir[2] != 0)) memcpy((void *)(uintptr_t)d, dir, 12);
    if (for_partner) treedrop_mute(t->x, t->z);  // (TREEDROP: what it drops here is not the hitter's)
    ST8(t->ai + 0x2dc, instant);
    if (for_partner) tree_applied[tree_applied_next] = t->hash, tree_applied_next = (tree_applied_next + 1) % 64;
    // (sims mt3g/mt4g, five trees with the partner 25 m off: a tree out of calc, felled and then put into calc by
    // tree_wake_cut, came out of it with its fell flag cleared - the same actor stood again beside its stump and trunk,
    // 3-4 trees of 5) A partner's cut of a tree out of calc puts it into calc first, then fells it (mt5g: 5 of 5).
    if (for_partner && tree_wake_on() && LD8(t->actor + PROC_STATE) == 0) {
        Cpu sv = *c;
        c->x[0] = t->actor;
        guest_call(c, A_PROC_ENTER_CALC);
        *c = sv;
    }
    // (user's split 2026-12-08, sims ap1g/ap3g: a tree the partner cut with sword swings stood on here beside its stump
    // and trunk - apple, conifer and birch alike, 5 of 5 at 35 m) Their hits leave our tree's life at the last one they
    // sent (10 of 40: the cut comes instead of the hit that ends it); felled with life left, its AI keeps the actor
    // (state 1, map flags 08880893 for good). Life 0 first, as in the cutter's game: the actor goes (state 3, 08980093).
    if (for_partner) {
        uint64_t life = tree_life(c, t);
        if (life) ST32(life, 0);
    }
    Cpu saved = *c;
    c->x[0] = t->ai;
    guest_call(c, A_TREE_FELL);
    *c = saved;
    if (for_partner && LD8(t->actor + PROC_STATE) == 1) tree_cut_bit(t->actor);
    if (for_partner) fruit_tree_fell(c, t->x, t->z, (const char *)(uintptr_t)(t->actor + 0x1c));
    tree_live_down(t->hash, t->x, t->z);
    return true;
}
// TREEWAKE (split 2026-12-06 01:30: a tree the other player cut 20-30 m from our Link stayed standing here until we
// walked up to it, sometimes for good; sims th7/th8, also with SAVAGEWIND_COOP_TRUNKS=0). The fell above only asks
// for the stump and trunk (cut state +0x10 flags 0x434); the tree AI's own calc then wakes and shows them and lets the
// tree go. A tree that far is not in calc (BaseProc state +0x64 0, a wake pending in +0x78): its readiness check
// (actor vtable +0xb8, a distance test inside) fails until our Link is a few m from it, so nothing ran, the trunk
// stayed asleep and the far model kept drawing the whole tree (that model ignores the cut's hide flag; it came back
// at 30 m even after we walked up). Running only the AI's cut step (0x700116535c) showed stump and trunk but left
// the standing copy (sims th15-th33). So we put a felled, idle tree into calc with the same call the state update
// makes once that check passes (0x7001515988: state 1, calc list); its own AI finishes the cut as for the cutter,
// and from 30 m the stump shows instead of the tree (sims th34/th35).
// SAVAGEWIND_COOP_TREEWAKE=0: as before.
static bool tree_wake_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(TREEWAKE);
    return on;
}
static void tree_wake_cut(Cpu *c) {
    if (!tree_wake_on()) return;
    for (int i = 0; i < tree_n; i++) {
        struct Tree *t = &trees[i];
        if (!in_guest(t->actor + 0x700) || LD64(t->ai) != TREE_AI_VT || !LD8(t->ai + 0x24c)) continue;
        uint64_t L = LD64(t->ai + 0x38);
        if (LD8(t->actor + PROC_STATE) != 0 || !in_guest(L + 0x50) || LD64(L + 0x38) != t->actor) continue;
        Cpu saved = *c;
        c->x[0] = t->actor;
        guest_call(c, A_PROC_ENTER_CALC);
        *c = saved;
        static uint32_t said;  // (a refusal is retried every scan; said once)
        if (said != t->hash) LOG("[coop] trees: %u felled while its tree is not in calc: put into calc (%s)\n", t->hash,
                                 LD8(t->actor + PROC_STATE) == 1 ? "ok" : "refused");
        said = t->hash;
    }
}
static const char *tree_why_not(const struct Tree *t) {
    if (!in_guest(t->actor) || LD64(t->ai) != TREE_AI_VT) return "tree gone";
    if (LD8(t->ai + 0x24c)) return "already down";
    if (LD32(t->actor + 0x694)) return "tree busy";
    if (!in_guest(LD64(t->ai + 0x38))) return "no cut state yet";
    return "?";
}
static struct Tree *tree_by_hash(uint32_t h) {
    for (int i = 0; i < tree_n; i++)
        if (trees[i].hash == h) return &trees[i];
    return NULL;
}

static uint64_t tree_life(Cpu *c, const struct Tree *t) {
    if (LD8(t->ai + 0x24c)) return 0;
    uint64_t vt = LD64(t->actor);
    uint64_t fn = in_guest(vt + A_ACTOR_LIFE_VF) ? LD64(vt + A_ACTOR_LIFE_VF) : 0;
    if (fn < 0x7000000000ull || fn >= 0x7003000000ull) return 0;
    Cpu saved = *c;
    c->x[0] = t->actor;
    guest_call(c, fn);
    uint64_t life = c->x[0];
    *c = saved;
    return life >= t->actor && life < t->actor + 0x2000 && in_guest(life + 3) ? life : 0;
}

static int32_t tree_max_life(Cpu *c, const struct Tree *t) {
    // LumberjackTree divides the damage by the actor's maximum life (vfunc +0xf0).
    uint64_t fn = LD64(LD64(t->actor) + 0xf0);
    if (fn < 0x7000000000ull || fn >= 0x7003000000ull) return 0;
    Cpu saved = *c;
    c->x[0] = t->actor;
    guest_call(c, fn);
    int32_t max = (int32_t)c->x[0];
    *c = saved;
    return max;
}

static bool tree_hit_reaction(Cpu *c, const struct Tree *t, int32_t damage, const float from[2]) {
    uint64_t cut = LD64(t->ai + 0x38);
    if (LD8(t->ai + 0x240) || LD32(t->actor + 0x694) || !in_guest(cut + 0x38) || LD64(cut + 0x38) != t->actor)
        return false;
    uint64_t stump = LD64(t->ai + 0x1f0), trunk = LD64(t->ai + 0x198);
    if (!in_guest(stump) || !in_guest(trunk)) return false;
    int32_t max = tree_max_life(c, t);
    if (max <= 0 || damage > max) return false;
    if (!tree_hit_mem) tree_hit_mem = (uint64_t)(uintptr_t)hle_alloc(0x40);
    if (!tree_hit_mem) return false;
    float pos[3] = {from[0], LDF32(t->actor + ACTOR_MTX + 28), from[1]};
    memcpy((void *)(uintptr_t)tree_hit_mem, pos, sizeof pos);
    float ratio = (float)damage / (float)max;
    Cpu saved = *c;
    memset(&c->v[0], 0, 16);
    memcpy(&c->v[0], &ratio, sizeof ratio);
    c->x[0] = cut; c->x[1] = tree_hit_mem; c->x[2] = 0;  // normal cut, no automatic fell
    c->x[3] = stump; c->x[4] = trunk; c->x[5] = 0;       // no local attacker for the effect
    c->x[6] = 1; c->x[7] = 0;
    guest_call(c, A_TREE_HIT);
    *c = saved;
    return true;
}

static void tree_hit_ev(const uint8_t *data, int len) {
    if (!trees_on() || !tree_hits_on() || !local_in_world() || len != (int)sizeof(CoopTreeHit)) return;
    CoopTreeHit hit;
    memcpy(&hit, data, sizeof hit);
    char area[96];
    if (!coop_tree_hit_ok(&hit) || hit.area != local_area(area, sizeof area) || tree_hit_n == TREE_PENDING) return;
    tree_hits[tree_hit_n].hit = hit;
    tree_hits[tree_hit_n++].until_ns = plat_now_ns() + 2000000000ull;
    int k = 0;
    while (k < 16 && tree_from[k].hash != hit.hash) k++;
    if (k == 16) k = tree_from_next, tree_from_next = (tree_from_next + 1) % 16;
    tree_from[k].hash = hit.hash, memcpy(tree_from[k].from, hit.from, sizeof hit.from);
}

// Compare consecutive scans, then apply each waiting hit to the freshly found actor.
static void tree_hits_scan(Cpu *c, struct Tree *t, uint32_t here, uint64_t now) {
    // (TREEWAKE, mk1: a tree not in calc has no life yet (reads 1); its calc sets it and draws the marks)
    if (LD8(t->actor + PROC_STATE) == 0 && sw_on(TREEWAKE))
        for (int i = 0; i < tree_hit_n; i++)
            if (tree_hits[i].hit.hash == t->hash && tree_hits[i].hit.area == here && tree_hits[i].until_ns > now) {
                Cpu saved = *c;
                c->x[0] = t->actor;
                guest_call(c, A_PROC_ENTER_CALC);
                *c = saved;
                LOG("[coop] tree hits: %u hit by the other player while its tree is not in calc: put into calc (%s)\n",
                    t->hash, LD8(t->actor + PROC_STATE) == 1 ? "ok" : "refused");
                return;  // (the hit waits: next scan)
            }
    uint64_t ptr = tree_life(c, t);
    int32_t life = ptr ? (int32_t)LD32(ptr) : 0;
    if (life <= 0 || life > COOP_TREE_LIFE_MAX) { t->life = 0; return; }
    if (t->life > life) {
        tree_hurt_add(t->hash);
        CoopTreeHit hit = {t->hash, here, life, {tree_me[0], tree_me[2]}};
        treedrop_note(t->x, t->z);  // (TREEDROP: what our hit drops is shared)
        if (coop_tree_hit_ok(&hit) && coop_net_send_event(COOP_EV_TREE_HIT, &hit, sizeof hit))
            LOG("[coop] tree hits: %u life %d -> %d: sent\n", t->hash, t->life, life);
    }
    for (int i = 0; i < tree_hit_n; i++) {
        CoopTreeHit *hit = &tree_hits[i].hit;
        if (hit->hash != t->hash || hit->area != here || tree_hits[i].until_ns <= now) continue;
        float dx = hit->from[0] - t->x, dz = hit->from[1] - t->z;
        if (hit->life < life && dx * dx + dz * dz <= TREE_NEAR_M * TREE_NEAR_M) {
            ST32(ptr, hit->life);
            treedrop_mute(t->x, t->z);  // (Salon, 2026-12-22: the hit's reaction rolls a drop of our own game too)
            bool reaction = tree_hit_reaction(c, t, life - hit->life, hit->from);
            LOG("[coop] tree hits: %u life %d -> %d from partner (reaction %s)\n", t->hash, life, hit->life,
                reaction ? "called" : "unavailable");
            life = hit->life;
            tree_hurt_add(t->hash);
        }
        hit->hash = 0;
    }
    t->life = life;  // the next scan starts from the applied life, so it cannot echo the hit
}

// TREELIVE (2026-12-06 night). Solo, as measured (sims st1-st8, friend's save, conifer 3718868828 on the Plateau):
// a felled tree's actor goes away at once and its map placement keeps it down while our Link stays within ~150 m
// (cut at 150 m after a trip there, also after 150 s at 120 m; grown back after a trip to 160 m, walking in 20 m
// steps or teleporting alike). Back there, the stump leaves ~30 s after the tree stands again; the trunk lies on.
// Damage (axe marks) lives on the tree actor, which stays in calc once hit (50 m away still calc, life 20/40).
// Before, the other game kept a cut it could not apply yet for 120 s only (fc3: partner cut while we were 200 m
// off, we came 130 s later: standing), and a hit only while the tree was in calc here (mk1: 6-8 m from it, state
// 0, its life field not set yet (1/40), so the hit was dropped: no axe marks unless we stood right at the tree).
// Now each game sends every 2 s the trees it still has felled (as long as its game keeps them down) or damaged; the other
// game fells / damages the same tree when it is near its own Link (watched circle), so a tree stays down while
// either player is near it and stands again once both have been away, as for one player. A damaged tree not in
// calc here is put into calc first (TREEWAKE), so its life is set and the marks drawn.
// Limits: applied within TREE_NEAR_M (80 m); between that and the load range (~150 m) a tree the partner felled
// long ago is still drawn standing, and falls once we are within 80 m. SAVAGEWIND_COOP_TREELIVE=0: as before.
#define TREE_LIVE_M 160.0f  // (sims sr2/sr3/sr4 2026-12-07: down at 158 m, grown back from 162 m; level distance, height ignored)
#define TREE_HURT_M 30.0f  // (sims sd1-sd4: axe marks kept at 25 m, a new full tree actor at 31 m)
#define TREE_LIVE_MAX 64
#define TREE_LIVE_SEND_NS 2000000000ull
#define TREE_LIVE_KEEP_NS 6000000000ull  // (a partner entry not repeated for this long is over)
struct TreeLive { uint32_t hash; int32_t life; float x, z, m; uint64_t ns, by[COOP_MAX_PLAYERS]; };  // by: per sender (TREEZONE); m: its circle (ours)
static uint64_t tz_mo_find(uint32_t hash);
static float tree_down_m(Cpu *c, uint64_t mo);
static struct TreeZone *tz_find(uint32_t hash);
static bool tz_left_has(uint32_t hash);
#define TREE_REGROW_NEAR_M 100.0f  // (the game's own reset was never nearer: 119 m, sims sv2/sv3)
static struct TreeLive tree_live_ours[TREE_LIVE_MAX], tree_live_theirs[TREE_LIVE_MAX];
static bool tree_live_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(TREELIVE);
    return on;
}
static struct TreeLive *tree_live_find(struct TreeLive *a, uint32_t hash) {
    for (int i = 0; i < TREE_LIVE_MAX; i++)
        if (a[i].hash == hash) return &a[i];
    return NULL;
}
static struct TreeLive *tree_live_put(struct TreeLive *a, uint32_t hash, int32_t life, uint64_t now) {
    struct TreeLive *e = tree_live_find(a, hash);
    for (int i = 0; !e && i < TREE_LIVE_MAX; i++)
        if (!a[i].hash) e = &a[i];
    for (int i = 0; !e && i < TREE_LIVE_MAX; i++)  // (full: the oldest goes)
        if (!e || a[i].ns < e->ns) e = &a[i];
    if (e->hash != hash) memset(e, 0, sizeof *e);
    e->hash = hash, e->life = life, e->ns = now;
    return e;
}
// World resets (sim se1, solo, 2026-12-07: a felled tree stands again after a fast travel - even to a shrine 64 m
// away -, a shrine in and out, a fast travel far and back, a blood moon; a time skip of 8 h keeps it down). A save
// load and a game over reload the same way. So a break in our world (no Link for a moment: a stage load) is our Link
// leaving every circle: our own list and circles go; the other games still hold theirs (the chain brings it back
// to us). A blood moon reloads every game, each when its own cutscene comes: the lists the others send until their
// cutscene are from before it, so the trees we knew are not taken from them again until cut again (sim zm1:
// without this, both games kept the tree down through the blood moon, each from the other's old list). Not for a
// while only: a guest's blood moon is the cutscene without the stage load after it (BLOODMOON, sim zm11g), so the
// guest's game keeps its own felled trees down and lists them on; taken after a while, they fell on the host's
// screen. Our circles are undone at its start too (no world break on the guest: they would write them down again).
static uint32_t tree_moon_stale[TREE_LIVE_MAX * 2];
static bool tree_moon_has(uint32_t hash, uint64_t now) {
    (void)now;
    for (int i = 0; i < TREE_LIVE_MAX * 2; i++)
        if (tree_moon_stale[i] == hash) return true;
    return false;
}
static void tree_moon_forget(uint32_t hash) {  // (cut again since: a new state)
    for (int i = 0; i < TREE_LIVE_MAX * 2; i++)
        if (tree_moon_stale[i] == hash) tree_moon_stale[i] = 0;
}
// EV 48 from the other game (gate.inc world_event, game thread).
static void tree_live_ev(const uint8_t *data, int len) {
    if (!trees_on() || !tree_live_on() || !local_in_world() || len != (int)sizeof(CoopTreeLive)) return;
    CoopTreeLive e;
    memcpy(&e, data, sizeof e);
    char area[96];
    if (!coop_tree_live_ok(&e)) { LOG("[coop] trees: bad live list dropped\n"); return; }
    if (e.area != local_area(area, sizeof area)) return;
    uint64_t now = plat_now_ns();
    for (int i = 0; i < e.n; i++) {
        if (tree_moon_has(e.e[i].hash, now)) continue;  // (from before the blood moon there)
        bool fresh = !tree_live_find(tree_live_theirs, e.e[i].hash);
        struct TreeLive *p = tree_live_put(tree_live_theirs, e.e[i].hash, e.e[i].life, now);
        int o = world_ev_origin >= 0 ? world_ev_origin : coop_net_partner_id();
        if (o >= 0 && o < COOP_MAX_PLAYERS) p->by[o] = now;
        if (fresh) LOG("[coop] trees: %u %s in the other game (near its Link)\n", e.e[i].hash,
                       e.e[i].life ? "damaged" : "down");
    }
}

// (scan, per watched tree, before the fell check) the partner still has it down / damaged: same here.
static void tree_live_apply(Cpu *c, struct Tree *t, uint32_t here, uint64_t now) {
    struct TreeLive *p = tree_live_find(tree_live_theirs, t->hash);
    if (p && !p->life && now - p->ns <= TREE_LIVE_KEEP_NS && tree_mo_felled(t)) tree_mo_felled_trunk(c, t);
    if (!p || now - p->ns > TREE_LIVE_KEEP_NS || LD8(t->ai + 0x24c) || tree_quick_has(t->hash) || tree_mo_felled(t)) return;
    // (user's split test 2026-12-08, sim gx0g: the stump conifer felled here by the cut event stood again at once and
    // this scan felled it a second time, before tree_live_note marked it quick: a second, ownerless trunk stood on the
    // stump.) Down in our list and standing: tree_live_note decides first (quick, or grown back after a while).
    struct TreeLive *o = tree_live_find(tree_live_ours, t->hash);
    if (o && !o->life) return;
    if (!p->life) {
        float dir[3] = {t->x - tree_me[0], 0, t->z - tree_me[2]};  // (no cut event here: away from our Link)
        float len = hypotf(dir[0], dir[2]);
        if (len > 0) dir[0] /= len, dir[2] /= len;
        uint8_t instant = 0;
        for (int k = 0; k < TREE_PENDING; k++)
            if (tree_wait[k].hash == t->hash) memcpy(dir, tree_wait[k].dir, sizeof dir), instant = tree_wait[k].instant;
        // (sim rb2g: a tree that stands again at once after its fell here (tree_quick) was felled for the other game
        // each scan, 8 times in 2 s, a new trunk each time. One felled for it that stands again that soon: left alone.)
        static struct { uint32_t hash; uint64_t ns; } again[8];
        static int again_next;
        for (int k = 0; k < 8; k++)
            if (again[k].hash == t->hash && now - again[k].ns < TREE_QUICK_NS) {
                tree_quick[tree_quick_next] = t->hash, tree_quick_next = (tree_quick_next + 1) % 16;
                LOG("[coop] trees: %u stands again at once after we felled it for the other game: left out of the live lists\n",
                    t->hash);
                return;
            }
        if (tree_fell(c, t, dir, instant, true)) {
            t->fell = 1;
            LOG("[coop] trees: %u still down in the other game: felled here too\n", t->hash);
            again[again_next].hash = t->hash, again[again_next].ns = now, again_next = (again_next + 1) % 8;
        } else if (LD8(t->actor + PROC_STATE) == 0 && sw_on(TREEWAKE)) {
            Cpu saved = *c;  // (no cut state yet out of calc: its calc makes one, the next scan fells it)
            c->x[0] = t->actor;
            guest_call(c, A_PROC_ENTER_CALC);
            *c = saved;
        }
        return;
    }
    if (t->life && p->life >= t->life) return;  // (known and not lower there)
    for (int i = 0; i < tree_hit_n; i++)
        if (tree_hits[i].hit.hash == t->hash && tree_hits[i].until_ns > now) return;
    if (tree_hit_n == TREE_PENDING) return;
    CoopTreeHit hit = {t->hash, here, p->life, {tree_me[0], tree_me[2]}};
    for (int k = 0; k < 16; k++)
        if (tree_from[k].hash == t->hash) memcpy(hit.from, tree_from[k].from, sizeof hit.from);
    tree_hits[tree_hit_n].hit = hit;  // (tree_hits_scan wakes the tree if needed and applies it)
    tree_hits[tree_hit_n++].until_ns = now + 2000000000ull;
}
// (a fell, ours or applied, or a stump where a tree stood: the felled actor itself goes within a few frames)
static void tree_live_down(uint32_t hash, float x, float z) {
    if (!tree_live_on() || tree_quick_has(hash)) return;
    tree_moon_forget(hash);
    for (int i = 0; i < tree_hit_n; i++)  // (felled: hits still waiting for it would land on a tree grown back)
        if (tree_hits[i].hit.hash == hash) tree_hits[i].hit.hash = 0;
    for (int i = 0; i < 64; i++)
        if (tree_hurt[i] == hash) tree_hurt[i] = 0;
    struct TreeLive *p = tree_live_find(tree_live_theirs, hash);
    if (p && p->life) p->hash = 0;  // (a "damaged" from before the fell: not for a tree that grows back)
    struct TreeLive *o = tree_live_find(tree_live_ours, hash);
    if (!o || o->life) LOG("[coop] trees: %u down here: kept in our live list\n", hash);
    o = tree_live_put(tree_live_ours, hash, 0, plat_now_ns());
    o->x = x, o->z = z;
}
// (scan, per watched tree, after the fell check) keep our own list: down, or damaged (life known only in calc).
static void tree_live_note(Cpu *c, struct Tree *t, uint64_t now) {
    struct TreeLive *o = tree_live_find(tree_live_ours, t->hash);
    if (LD8(t->ai + 0x24c) || tree_mo_felled(t)) {
        tree_live_down(t->hash, t->x, t->z);
        return;
    }
    if (o && !o->life) {  // (standing again: the game grew it back here)
        bool quick = now - o->ns < TREE_QUICK_NS;
        LOG("[coop] trees: %u stands again here: out of our live list%s\n", t->hash,
            quick ? " (at once after its fell: left out of the live lists)" : "");
        if (quick) {
            tree_quick[tree_quick_next] = t->hash, tree_quick_next = (tree_quick_next + 1) % 16;
            struct TreeLive *p = tree_live_find(tree_live_theirs, t->hash);
            if (p) p->hash = 0;
            for (int i = 0; i < tree_hit_n; i++)
                if (tree_hits[i].hit.hash == t->hash) tree_hits[i].hit.hash = 0;
        }
        o->hash = 0;
        return;
    }
    if (LD8(t->actor + PROC_STATE) != 1) return;
    uint64_t ptr = tree_life(c, t);
    int32_t life = ptr ? (int32_t)LD32(ptr) : 0;
    int32_t max = life > 0 && life <= COOP_TREE_LIFE_MAX ? tree_max_life(c, t) : 0;
    if (max > 0 && life < max && !tree_low_has(t->hash)) tree_low[tree_low_next] = t->hash, tree_low_next = (tree_low_next + 1) % 64;
    float dx = t->x - tree_me[0], dz = t->z - tree_me[2];  // (beyond the marks' range: tree_live_tick drops it again, sim zm12g)
    if (max > 0 && life < max && tree_hurt_has(t->hash) && dx * dx + dz * dz <= TREE_HURT_M * TREE_HURT_M) {
        o = tree_live_put(tree_live_ours, t->hash, life, now);
        o->x = t->x, o->z = t->z;
    } else if (o) {
        o->hash = 0;
    }
}
// (scan end) forget what we left behind, send the rest every TREE_LIVE_SEND_NS.
static void tree_live_tick(Cpu *c, uint32_t here, uint64_t now) {
    static uint64_t sent_ns;
    int n = 0;
    for (int i = 0; i < TREE_LIVE_MAX; i++) {
        struct TreeLive *o = &tree_live_ours[i];
        if (!o->hash) continue;
        float dx = o->x - tree_me[0], dz = o->z - tree_me[2], m = o->life ? TREE_HURT_M : o->m ? o->m : TREE_LIVE_M;
        // (sims sv2/sv3 2026-12-08, solo, 37 types: most trees grow back between 155 and 162 m, but 7 of 30 already at
        // 119-148 m (their trunk unloaded there) and one was still down at 193 m: the game's reset is not one distance)
        // A tree down in our own game is listed while our game keeps it down: its map object says so. The circle
        // (tree_down_m) only when that is not known: no map object found (TREEZONE off, area unloaded), or a tree our
        // zone holds (written down by us: its flags are ours).
        uint64_t mo = o->life ? 0 : tz_mo_find(o->hash);
        if (mo && !o->m) o->m = tree_down_m(c, mo);
        if (mo && !tz_find(o->hash) && !tz_left_has(o->hash) && dx * dx + dz * dz > TREE_REGROW_NEAR_M * TREE_REGROW_NEAR_M) {
            if (!(LD32(mo) & 0x00900000u)) {
                LOG("[coop] trees: %u: our Link is %.0f m away, it grew back in our game: out of our live list\n", o->hash,
                    sqrtf(dx * dx + dz * dz));
                o->hash = 0;
            } else {
                n++;
            }
            continue;
        }
        if (dx * dx + dz * dz > m * m) {
            LOG("[coop] trees: %u: our Link is %.0f m away, %s here: out of our live list\n", o->hash,
                sqrtf(dx * dx + dz * dz), o->life ? "its axe marks go" : "it grows back");
            o->hash = 0;
        } else {
            n++;
        }
    }
    if (!n || now - sent_ns < TREE_LIVE_SEND_NS) return;
    sent_ns = now;
    CoopTreeLive e;
    memset(&e, 0, sizeof e);
    for (int i = 0; i < TREE_LIVE_MAX; i++) {
        if (!tree_live_ours[i].hash) continue;
        e.e[e.n].hash = tree_live_ours[i].hash, e.e[e.n].life = tree_live_ours[i].life;
        n--;  // (apart: a full page must count its last entry too)
        if (++e.n == COOP_TREE_LIVE_N || !n) {
            e.area = here;
            if (coop_tree_live_ok(&e)) coop_net_send_event(COOP_EV_TREE_LIVE, &e, sizeof e);
            memset(&e, 0, sizeof e);
        }
    }
}

// ---- TREEZONE (2026-12-07): a tree cut in a shared circle. Solo rule (sims st1-st8, mo1-mo3): a felled tree stays
// down while our Link stays within ~160 m of it (level distance), then grows back. Co-op: it stays
// down for everyone while ANY player is inside that circle; a player coming in later sees it down; once nobody is
// inside it grows back for everyone. Never shown changing: no tree falling out of nowhere.
// RE (sims mw1, ff4, 2026-12-07): the map object (actor +0x7c8, also there with no actor) has flags at +0x00:
// 082c0011 standing (no actor), 08080893 standing (actor), 08980093 felled (no actor; the stump is a free actor,
// its +0x7c8 is 0). Writing 08980093 into a standing tree's map object (no actor) keeps the game from making the
// tree actor when our Link comes near AND hides its far model (shots at 120 m: gone, back with 082c0011); the game
// never undoes it (300 m and back: still down), so we write the old flags back ourselves. The map objects of one
// map unit are one array (stride 0x70) sorted by HashId (+0x58): found from any placed actor's map object, then a
// binary search finds a tree with no actor. 0x70010a70dc(mapobj) -> its UnitConfigName (byml +0x28).
// Here: each game sends its felled trees while its Link is within the circle (TREELIVE list); a tree another player
// lists while his Link is inside the circle (his last position) is down here too: the game's own fell if the tree
// actor is here, else its map object is written down (far model hidden, no actor) and a stump of ours stands there
// while our Link is within the circle. Our Link inside the circle keeps it in our own list (the chain goes on with
// players coming and going). Nobody inside: the old flags back, our stump deleted. SAVAGEWIND_COOP_TREEZONE=0: off.
#define A_MO_NAME 0x70010a70dcull
#define TZ_MO_STRIDE 0x70
#define TZ_MO_ARR 128  // (sims z1h: ~40 map unit arrays known at once)
#define TZ_MAX 32
#define TZ_ACTOR_M 40.0f  // (a tree this near always gets its actor; see tree_zone_tick)
// (08000000 too: the game's own felled-with-no-actor value is 08980093 at any distance (mo1). A tree the game grew
// back at ~160 m reads 002c0011; written 00980093 its far model still stood there, trunk and stump beside it: user's
// split test 2026-12-07)
#define TZ_FELLED_SET 0x08900082u
#define TZ_FELLED_CLEAR 0x00240800u
// The standing copy (user's split test 2, 2026-12-07; sims fs8-fs29): near a tree written down, with no actor at all,
// a standing tree was still drawn. A placed tree without an actor is drawn by two systems the map object switches
// through the game's own calls, never through its flags alone (each call acts only when the bit differs, then flips
// it; writing the flags cleared both bits and left both drawn):
// - 0x00200000, the placement's instanced models (entries of stride 0x50, flag bit 0x10 hides one):
//   0x70015417fc(manager, map object) hides them, 0x700154194c(manager, map object) shows them;
// - 0x00040000, the tree LOD record (table of 0x1c: handle, state, rotation, xyz; state bit 0x04 hides it with its
//   near model, objects of 0x160 with vtable 0x7001d0fc60 whose +0xa bit 0 is "drawn"; moving that model's matrix
//   moved the copy, fs19-fs22): 0x7001541844(manager, map object, shown) finds the record by the map object's xyz
//   and sets it. This one is the copy near: the game hides it while the tree's actor exists or after its fell.
// Manager: *(*0x7001d66468).
#define A_MO_INST_HIDE 0x70015417fcull
#define A_MO_INST_SHOW 0x700154194cull
#define A_MO_LOD_SET 0x7001541844ull
#define A_PLACEMENT_MGR 0x7001d66468ull
#define MO_INST_SHOWN 0x00200000u
#define MO_LOD_SHOWN 0x00040000u
static void tz_shown(Cpu *c, uint64_t mo, bool show, uint32_t which) {
    uint64_t p = LD64(A_PLACEMENT_MGR), mgr = in_guest(p) ? LD64(p) : 0;
    if (!in_guest(mgr) || !in_guest(mo)) return;
    Cpu saved = *c;
    if (which & MO_INST_SHOWN) {
        c->x[0] = mgr, c->x[1] = mo;
        guest_call(c, show ? A_MO_INST_SHOW : A_MO_INST_HIDE);
    }
    if (which & MO_LOD_SHOWN) {
        c->x[0] = mgr, c->x[1] = mo, c->x[2] = show;
        guest_call(c, A_MO_LOD_SET);
    }
    *c = saved;
}
// (written down: the game's models hidden first, then our flags)
static void tz_write_down(Cpu *c, uint64_t mo, uint32_t f) {
    tz_shown(c, mo, false, MO_INST_SHOWN | MO_LOD_SHOWN);
    ST32(mo, (f | TZ_FELLED_SET) & ~TZ_FELLED_CLEAR);
}
static struct { uint64_t base, root; int n; uint32_t first, last; } tz_arr[TZ_MO_ARR];
static int tz_arr_next;
#define TRUNK_RESEND_NS 5000000000ull  // owner: its rest pose again this often (trunks below; joiners)
struct TreeZone { uint32_t hash, flags0, stump_id; uint64_t mo, root, stump; float x, y, z, r; uint64_t ns, stump_ns; bool trunk_tried, stump_said, hide_wait; float fade_s, trunk_gone_m, stump_d; char name[64]; };
static void trunk_tree_fell(uint32_t hash, float x, float z);
static struct { uint32_t hash; uint64_t ns; } tree_cut_ring[16];  // (TREE events heard: hash, when)
static int tree_cut_next;
static bool tree_cut_heard(uint32_t hash, uint64_t within) {
    for (int i = 0; i < 16; i++)
        if (tree_cut_ring[i].hash == hash && plat_now_ns() - tree_cut_ring[i].ns < within) return true;
    return false;
}
static int tz_trunk_info(uint32_t hash);  // (after the trunks) 0 nothing known, 1 its pose is here, 2 cut to pieces, 3 ours
static int trunk_proc_state(uint32_t hash);  // (after the trunks) our trunk of that tree: its proc state, or -1
static bool tz_trunk_far(uint32_t hash);  // (after the trunks) its known pose is past the game's trunk range from us
static bool trunks_on(void);
static struct TreeZone tz[TZ_MAX];
static struct { bool ok; } tz_pos[COOP_MAX_PLAYERS];
static bool tree_zone_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(TREEZONE);
    return on;
}
static bool tz_mo_ok(uint64_t e, uint64_t root) {
    if (!in_guest(e) || !in_guest(e + TZ_MO_STRIDE) || LD64(e + 0x28) != root || !LD32(e + 0x58)) return false;
    float x = LDF32(e + 0x5c), y = LDF32(e + 0x60), z = LDF32(e + 0x64), r = LDF32(e + 0x68);
    return isfinite(x) && isfinite(y) && isfinite(z) && isfinite(r) && fabsf(x) < 8000 && fabsf(z) < 8000 &&
           fabsf(y) < 4000 && r >= 0 && r < 100000;
}
static bool tz_arr_ok(int i) {
    uint64_t b = tz_arr[i].base, l = b + (uint64_t)(tz_arr[i].n - 1) * TZ_MO_STRIDE;
    return b && tz_mo_ok(b, tz_arr[i].root) && LD32(b + 0x58) == tz_arr[i].first && tz_mo_ok(l, tz_arr[i].root) &&
           LD32(l + 0x58) == tz_arr[i].last;
}
// A placed actor's map object: learn the array it sits in (once).
static void tz_mo_learn(uint64_t mo) {
    if (!in_guest(mo)) return;
    for (int i = 0; i < TZ_MO_ARR; i++)
        if (tz_arr[i].base && mo >= tz_arr[i].base && mo < tz_arr[i].base + (uint64_t)tz_arr[i].n * TZ_MO_STRIDE) return;
    uint64_t root = LD64(mo + 0x28);
    if (!in_guest(root) || !tz_mo_ok(mo, root)) return;
    uint64_t lo = mo, hi = mo;
    for (int k = 0; k < 60000 && tz_mo_ok(lo - TZ_MO_STRIDE, root) && LD32(lo - TZ_MO_STRIDE + 0x58) < LD32(lo + 0x58); k++)
        lo -= TZ_MO_STRIDE;
    for (int k = 0; k < 60000 && tz_mo_ok(hi + TZ_MO_STRIDE, root) && LD32(hi + TZ_MO_STRIDE + 0x58) > LD32(hi + 0x58); k++)
        hi += TZ_MO_STRIDE;
    int slot = -1;
    for (int i = 0; i < TZ_MO_ARR && slot < 0; i++)
        if (!tz_arr[i].base || !tz_arr_ok(i)) slot = i;
    if (slot < 0) slot = tz_arr_next, tz_arr_next = (tz_arr_next + 1) % TZ_MO_ARR;
    tz_arr[slot].base = lo, tz_arr[slot].root = root, tz_arr[slot].n = (int)((hi - lo) / TZ_MO_STRIDE) + 1;
    tz_arr[slot].first = LD32(lo + 0x58), tz_arr[slot].last = LD32(hi + 0x58);
    LOG("[coop] treezone: map objects at %llx: %d (HashId %u..%u)\n", (unsigned long long)lo, tz_arr[slot].n,
        tz_arr[slot].first, tz_arr[slot].last);
}
static uint64_t tz_mo_find(uint32_t hash) {
    for (int i = 0; i < TZ_MO_ARR; i++) {
        if (!tz_arr[i].base || hash < tz_arr[i].first || hash > tz_arr[i].last) continue;
        if (!tz_arr_ok(i)) { tz_arr[i].base = 0; continue; }
        int lo = 0, hi = tz_arr[i].n - 1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            uint64_t e = tz_arr[i].base + (uint64_t)mid * TZ_MO_STRIDE;
            uint32_t h = LD32(e + 0x58);
            if (h == hash) return e;
            if (h < hash) lo = mid + 1; else hi = mid - 1;
        }
    }
    return 0;
}
// The circle of a felled tree (sims so3/td*/sv1/sv2, solo, 2026-12-08): it grows back once our Link is ~10 m past
// its stump's traverseDist (ActorInfo): 150 for most trees (down at 155-158 m, back from 161 m), 400 for
// Broadleaf_BossArea, 800 for PalmBeach (down at 800 m, back at 815 m). Not the map object's +0x68: it is the tree's
// own times its placement's size (apple trees 162 and 186; 500 for Palm_A, ConiferousDead_A, Coniferous_A_03/04,
// whose stumps are 150 and grow back at ~160 m). So by the map object's name; TREE_LIVE_M when not known.
static float tree_down_m(Cpu *c, uint64_t mo) {
    if (!mo) return TREE_LIVE_M;
    Cpu saved = *c;
    c->x[0] = mo;
    guest_call(c, A_MO_NAME);
    uint64_t n = c->x[0];
    *c = saved;
    if (!in_guest(n)) return TREE_LIVE_M;
    const char *name = (const char *)(uintptr_t)n;
    if (!strncmp(name, "Obj_TreePalmBeach_", 18)) return 810.0f;
    if (!strncmp(name, "Obj_TreeBroadleaf_BossArea_", 27)) return 410.0f;
    return TREE_LIVE_M;
}
// The tree of a stump with no watched tree (TREE_STUMP_M): the map object within 2.5 m of it whose name is the
// stump's without "_Stump". Its HashId, or 0. (Rare: only new stumps that match no watched tree.)
static uint32_t tz_mo_at(Cpu *c, const char *stump, float x, float z, float *ox, float *oz) {
    size_t n = strlen(stump);
    if (n <= 6 || strcmp(stump + n - 6, "_Stump")) return 0;
    n -= 6;
    for (int i = 0; i < TZ_MO_ARR; i++) {
        if (!tz_arr[i].base || !tz_arr_ok(i)) continue;
        for (int k = 0; k < tz_arr[i].n; k++) {
            uint64_t e = tz_arr[i].base + (uint64_t)k * TZ_MO_STRIDE;
            float dx = LDF32(e + 0x5c) - x, dz = LDF32(e + 0x64) - z;
            if (dx * dx + dz * dz > 2.5f * 2.5f) continue;
            Cpu saved = *c;
            c->x[0] = e;
            guest_call(c, A_MO_NAME);
            uint64_t nm = c->x[0];
            *c = saved;
            if (!in_guest(nm) || strncmp((const char *)(uintptr_t)nm, stump, n) || ((const char *)(uintptr_t)nm)[n])
                continue;
            *ox = LDF32(e + 0x5c), *oz = LDF32(e + 0x64);
            return LD32(e + 0x58);
        }
    }
    return 0;
}
static bool tz_any(const char *n) { (void)n; return true; }
static void tz_learn_one(Cpu *c, uint64_t a, const char *name, void *ctx) { (void)c, (void)name, (void)ctx; tz_mo_learn(LD64(a + 0x7c8)); }
static struct TreeZone *tz_find(uint32_t hash) {
    for (int i = 0; i < TZ_MAX; i++)
        if (tz[i].hash == hash) return &tz[i];
    return NULL;
}
// Some other player in our area lists the tree as down: his Link is inside its circle (a list holds only what that
// game keeps down: see tree_live_tick; no distance here, the game's own reset is not one: sims sv2/sv3).
static bool tz_held(struct TreeLive *p, uint64_t now) {
    if (!p || p->life) return false;
    for (int g = 0; g < COOP_MAX_PLAYERS; g++)
        if (p->by[g] && now - p->by[g] <= TREE_LIVE_KEEP_NS && tz_pos[g].ok) return true;
    return false;
}
static void tz_stump(Cpu *c, struct TreeZone *z, bool want) {
    bool alive = z->stump && in_guest(z->stump) && LD32(z->stump + PROC_ID) == z->stump_id;
    if (!want) {
        if (alive) despawn_now(c, z->stump, ACTOR_DELETE_REASON);
        if (z->stump) LOG("[coop] treezone: %u: our stump deleted\n", z->hash);
        // (user's split test 2026-12-07: P2 went far and came back, the stump came again but the trunk did not - the
        // game had dropped ours on the way out, and it was made only once per circle. Out of the circle: try again.)
        if (z->stump) z->trunk_tried = false;
        z->stump = 0;
        return;
    }
    float dx = z->x - tree_me[0], dz = z->z - tree_me[2];
    if (alive) { z->stump_d = sqrtf(dx * dx + dz * dz); return; }
    // (gone by itself: near us it was cut to pieces, not made again; far off the game let it go) Near: where our Link
    // was when it was last seen (sim mxh00, 2026-12-09: dropped 134 m off, seen gone only after a warp to 29 m, taken
    // for cut up: no stump, so no trunk, for good)
    if (z->stump) {
        z->stump = 0;
        bool cut = z->stump_d < 60.0f;
        if (cut) z->stump_id = 0xffffffffu;
        LOG("[coop] treezone: %u: our stump went away %.0f m from our Link (%s)\n", z->hash, z->stump_d,
            cut ? "cut to pieces: not made again" : "dropped by our game: made again");
        return;
    }
    if (z->stump_id == 0xffffffffu) return;
    // (the game refuses spawns while it loads, e.g. right after joining: try again each second, say it once)
    uint64_t now = plat_now_ns();
    if (spawn_hold() || now - z->stump_ns < 1000000000ull) return;
    z->stump_ns = now;
    Cpu saved = *c;
    c->x[0] = z->mo;
    guest_call(c, A_MO_NAME);
    uint64_t n = c->x[0];
    *c = saved;
    if (!in_guest(n)) return;
    char name[80];
    snprintf(z->name, sizeof z->name, "%.56s", (const char *)(uintptr_t)n);
    snprintf(name, sizeof name, "%s_Stump", z->name);
    float m[12] = {1, 0, 0, z->x, 0, 1, 0, z->y, 0, 0, 1, z->z};
    uint64_t a = spawn_mtx_now(c, name, m);
    if (a) z->stump = a, z->stump_id = LD32(a + PROC_ID);
    if (a || !z->stump_said) LOG("[coop] treezone: %u: stump %s %s\n", z->hash, name, a ? "made" : "NOT made (trying again)");
    z->stump_said = true;
}
static void tz_trunk(Cpu *c, struct TreeZone *z) {
    if (!z->stump || z->trunk_tried || !trunks_on()) return;
    if (z->trunk_gone_m) {  // (our game dropped it that far from our Link: again only nearer, see trunks_frame)
        float dx = z->x - tree_me[0], dz = z->z - tree_me[2], m = z->trunk_gone_m - 20.0f;
        if (dx * dx + dz * dz > m * m) return;
    }
    // The trunk: a moving thing of its own, the cutter's game owns it (trunks below). Ours is made standing at the
    // stump like the game's and follows the owner's poses: falling when it just fell, else lying where it rests.
    // Only when its pose is known (or its cut was heard a few seconds ago: the falling poses are coming) and not cut
    // up. A circle found on joining is not a fresh cut: its trunk rests already; its owner says where every few
    // seconds (TRUNK_RESEND_NS), so wait that long for it, then make none.
    int k = tz_trunk_info(z->hash);
    // (split log 2026-12-07: a trunk that rests down a slope ~190 m from us, made at the stump and put there, was
    // dropped by the game at once; wait until we are nearer)
    if (k == 1 && tz_trunk_far(z->hash)) return;
    if (k == 0 && !tree_cut_heard(z->hash, 10000000000ull) && plat_now_ns() - z->ns < 2 * TRUNK_RESEND_NS + 2000000000ull)
        return;
    z->trunk_tried = true;
    if (k == 2 || k == 3 || (k == 0 && !tree_cut_heard(z->hash, 10000000000ull))) {
        LOG("[coop] treezone: %u: no trunk made (%s)\n", z->hash,
            k == 2 ? "cut to pieces there" : k == 3 ? "one is here" : "no pose of it here");
        return;
    }
    char name[80];
    float m[12] = {1, 0, 0, z->x, 0, 1, 0, z->y, 0, 0, 1, z->z};
    snprintf(name, sizeof name, "%s_Trunk", z->name);
    trunk_tree_fell(z->hash, z->x, z->z);
    if (!tree_was_applied(z->hash)) tree_applied[tree_applied_next] = z->hash, tree_applied_next = (tree_applied_next + 1) % 64;
    uint64_t t = spawn_mtx_now(c, name, m);
    LOG("[coop] treezone: %u: trunk %s %s (%s)\n", z->hash, name, t ? "made" : "NOT made",
        k ? "its pose is here" : "falling now");
}
// (sim fc4g: the stump conifer cut by the partner while we were >150 m away) Coming back, our game makes that tree's
// felled actor itself (tree_mo_felled), so TREEZONE lets it go and no cut is applied: no trunk here. Once the
// partner's pose of its trunk is here, one is made at the tree, standing, as tz_trunk does; the trunks below put it
// at that pose.
static void tree_mo_felled_trunk(Cpu *c, const struct Tree *t) {
    static uint32_t last;
    static uint64_t last_ns;
    if (!trunks_on() || tz_trunk_info(t->hash) != 1 || tz_trunk_far(t->hash)) return;
    uint64_t now = plat_now_ns(), mo = LD64(t->actor + 0x7c8);
    if ((last == t->hash && now - last_ns < 5000000000ull) || spawn_hold()) return;
    last = t->hash, last_ns = now;
    Cpu saved = *c;
    c->x[0] = mo;
    guest_call(c, A_MO_NAME);
    uint64_t n = c->x[0];
    *c = saved;
    if (!in_guest(n)) return;
    char name[80];
    snprintf(name, sizeof name, "%.56s_Trunk", (const char *)(uintptr_t)n);
    float m[12] = {1, 0, 0, LDF32(mo + 0x5c), 0, 1, 0, LDF32(mo + 0x60), 0, 0, 1, LDF32(mo + 0x64)};
    trunk_tree_fell(t->hash, t->x, t->z);
    if (!tree_was_applied(t->hash)) tree_applied[tree_applied_next] = t->hash, tree_applied_next = (tree_applied_next + 1) % 64;
    uint64_t a = spawn_mtx_now(c, name, m);
    LOG("[coop] trees: %u felled here by the game itself (its felled actor), no trunk: %s %s\n", t->hash, name,
        a ? "made" : "NOT made");
}
// (the old flags, then the game shows its models again and sets their bits)
static void tz_flags_back(Cpu *c, uint64_t mo, uint32_t flags0) {
    uint32_t want = flags0 & (MO_INST_SHOWN | MO_LOD_SHOWN);
    ST32(mo, flags0 & ~want);
    tz_shown(c, mo, true, want);
    if ((LD32(mo) & want) != want) ST32(mo, LD32(mo) | want);  // (not there to show: as before)
}
// TZLEFT (two-game test test_sharedtrees.sh, 2026-12-10: the host cut an apple tree, the guest came 783 m back to it, both
// left: still down 45 s later and for good) Our Link near a tree we had written down: the game makes its felled actor and
// the circle ends, but the flags stay ours, and the game never grows such a tree back. Its flags read felled at any
// distance, so this game listed it as down forever, which held it down in the others too. So these are remembered: listed
// only inside the circle, and once nobody is inside it the old flags go back, as for a circle.
static struct TzLeft { uint32_t hash, flags0; uint64_t mo, root; float x, z, r; } tz_left[TZ_MAX];
static int tz_left_next;
static bool tz_left_has(uint32_t hash) {
    for (int i = 0; i < TZ_MAX; i++)
        if (hash && tz_left[i].hash == hash) return true;
    return false;
}
static void tz_left_add(const struct TreeZone *z) {
    int k = -1;
    for (int i = 0; i < TZ_MAX; i++)
        if (tz_left[i].hash == z->hash) { k = i; break; }
    for (int i = 0; i < TZ_MAX && k < 0; i++)
        if (!tz_left[i].hash) k = i;
    if (k < 0) k = tz_left_next, tz_left_next = (tz_left_next + 1) % TZ_MAX;
    tz_left[k] = (struct TzLeft){z->hash, z->flags0, z->mo, z->root, z->x, z->z, z->r};
}
static void tz_left_tick(Cpu *c, uint64_t now) {
    for (int i = 0; i < TZ_MAX; i++) {
        struct TzLeft *l = &tz_left[i];
        if (!l->hash) continue;
        if (LD32(l->mo + 0x58) != l->hash || LD64(l->mo + 0x28) != l->root || !(LD32(l->mo) & 0x00900000u)) {
            l->hash = 0;  // (map unit unloaded, or the game grew it back itself)
            continue;
        }
        float dx = l->x - tree_me[0], dz = l->z - tree_me[2];
        if (dx * dx + dz * dz <= l->r * l->r || LD64(l->mo + 0x38) ||
            tz_held(tree_live_find(tree_live_theirs, l->hash), now))
            continue;
        tz_flags_back(c, l->mo, l->flags0);
        LOG("[coop] treezone: %u: nobody inside its circle any more, grows back here (flags %08x)\n", l->hash, l->flags0);
        trunk_forget(l->hash);
        l->hash = 0;
    }
}
static void tz_drop(Cpu *c, struct TreeZone *z, const char *why) {
    tz_stump(c, z, false);
    trunk_forget(z->hash);
    bool same = LD32(z->mo + 0x58) == z->hash && LD64(z->mo + 0x28) == z->root;
    if (same && !LD64(z->mo + 0x38)) tz_flags_back(c, z->mo, z->flags0);
    LOG("[coop] treezone: %u stands again (%s): flags %08x back\n", z->hash, why, same ? z->flags0 : 0);
    z->hash = 0;
}
// (scan end, every 8 frames) apply and keep the shared circles.
static void tree_zone_tick(Cpu *c, uint32_t here, uint64_t now) {
    if (!tree_zone_on()) return;
    static uint64_t learn_ns;
    if (now - learn_ns > 4000000000ull) learn_ns = now, walk_actors(c, tz_any, tz_learn_one, NULL);
    uint32_t mask = coop_net_players(3.0);
    char area[96];
    (void)area;
    for (int g = 0; g < COOP_MAX_PLAYERS; g++) {
        tz_pos[g].ok = false;
        if (!(mask & (1u << g))) continue;
        CoopState rs;
        double age = 99;
        coop_net_view(g);
        bool ok = coop_net_get_remote(&rs, &age);
        coop_net_view(-1);
        if (!ok || age > 3.0 || !(rs.flags & COOP_FLAG_IN_WORLD) || rs.area != here) continue;
        tz_pos[g].ok = true;
    }
    tz_left_tick(c, now);
    // ours first: still the same map object, still held?
    for (int i = 0; i < TZ_MAX; i++) {
        struct TreeZone *z = &tz[i];
        if (!z->hash) continue;
        if (LD32(z->mo + 0x58) != z->hash || LD64(z->mo + 0x28) != z->root) {
            LOG("[coop] treezone: %u: its map object went away (map unit unloaded)\n", z->hash);
            z->hash = z->stump = 0;
            continue;
        }
        float dx = z->x - tree_me[0], dz = z->z - tree_me[2], d = sqrtf(dx * dx + dz * dz);
        bool inside = d <= z->r;
        struct TreeLive *p = tree_live_find(tree_live_theirs, z->hash);
        if (!inside && !tz_held(p, now)) { tz_drop(c, z, "nobody inside its circle"); continue; }
        if (LD64(z->mo + 0x38)) {
            // (user's split test 2026-12-09, sim fb1: the apple tree cut by the partner, our Link back from 200 m:
            // the game made the tree's felled actor (map object still felled, 0x00100000; tree_mo_felled), which
            // shows no stump, and our stump was deleted with the circle: the trunk lay by an empty spot) Its felled
            // actor: our stump stays (a free actor the game lets go with the regrowth, as its own). Any cuttable.
            bool felled = (LD32(z->mo) & 0x00100000u) && sw_on(TZSTUMPKEEP);
            if (felled && z->stump && in_guest(z->stump) && LD32(z->stump + PROC_ID) == z->stump_id) {
                LOG("[coop] treezone: %u: the game made its felled actor: our stump stays\n", z->hash);
                z->stump = 0;
            }
            if (LD32(z->mo) & 0x00100000u) tz_left_add(z);
            tz_drop(c, z, felled ? "the game made its felled actor" : "the game made its actor");
            continue;
        }
        if (!z->hide_wait && !(LD32(z->mo) & 0x00900000u)) {  // (the game reset it: write it down again)
            z->flags0 = LD32(z->mo);
            tz_write_down(c, z->mo, z->flags0);
        }
        tz_stump(c, z, d < z->r - 5.0f || (z->stump && d < z->r));  // (a solo stump goes with the regrowth)
        tz_trunk(c, z);
        if (inside) {  // (we keep it down for the others now)
            struct TreeLive *o = tree_live_put(tree_live_ours, z->hash, 0, now);
            o->x = z->x, o->z = z->z, o->m = z->r;
        }
    }
    // new: listed down by a player inside the circle, standing here with no actor
    for (int i = 0; i < TREE_LIVE_MAX; i++) {
        struct TreeLive *p = &tree_live_theirs[i];
        if (!p->hash || p->life || tz_find(p->hash) || tree_quick_has(p->hash)) continue;
        uint64_t mo = tz_mo_find(p->hash);
        if (!mo || LD64(mo + 0x38)) continue;  // (actor here: tree_live_apply fells it the game's way)
        uint32_t f = LD32(mo);
        if (f & 0x00900000u) continue;  // (down here already: our own cut)
        float x = LDF32(mo + 0x5c), y = LDF32(mo + 0x60), zz = LDF32(mo + 0x64), r = tree_down_m(c, mo);
        if (!tz_held(p, now)) continue;
        // (sim mt11g, 2026-12-08: our world just loaded 25 m from a tree the partner had cut; its actor came 0.5 s after
        // we wrote it down, so it was dropped from here and stood for good beside its trunk) Within TZ_ACTOR_M the game
        // makes the tree actor (~47 m, measured): wait for it, the actor path fells it.
        float ax = x - tree_me[0], az = zz - tree_me[2];
        if (ax * ax + az * az < TZ_ACTOR_M * TZ_ACTOR_M) continue;
        struct TreeZone *z = NULL;
        for (int k = 0; k < TZ_MAX && !z; k++)
            if (!tz[k].hash) z = &tz[k];
        if (!z) break;
        memset(z, 0, sizeof *z);
        z->hash = p->hash, z->mo = mo, z->root = LD64(mo + 0x28), z->flags0 = f, z->x = x, z->y = y, z->z = zz, z->r = r;
        z->ns = now;
        float dx = x - tree_me[0], dz = zz - tree_me[2];
        // (user's split test 2026-12-08, sim fl3g: a partner's cut 48 m from our Link, no tree actor here: the tree
        // was hidden at once and its stump and trunk came a scan later, so the tree blinked out before the trunk fell)
        // A cut just heard, near enough for its stump: stump and trunk now, the tree hidden once the trunk is in calc
        // (tz_hide_tick).
        z->hide_wait = trunks_on() && tree_cut_heard(p->hash, 5000000000ull) && dx * dx + dz * dz < (r - 5.0f) * (r - 5.0f);
        if (z->hide_wait) {
            tz_stump(c, z, true);
            tz_trunk(c, z);
        } else {
            tz_write_down(c, mo, f);
        }
        LOG("[coop] treezone: %u down in another game whose Link is inside its %.0f m circle: %s here "
            "(%.0f m from us, flags %08x -> %08x)\n", z->hash, r, z->hide_wait ? "its trunk first, then written down" :
            "written down", sqrtf(dx * dx + dz * dz), f, LD32(mo));
    }
}
// (every frame) a tree whose trunk is made first (tree_zone_tick): written down once that trunk is in calc and
// TZ_TRUNK_FADE_S of game time old, so the tree and its trunk are never both gone; no trunk after 0.5 s (none made)
// or 2 s at most: written down anyway.
// (user's split test 2026-12-08; sims fl6g/fl9g at game speed 0.2: a new trunk fades in from its creation, as the game
// shows every new actor, for ~0.3 s of game time; the tree hidden as soon as the trunk was in calc left both
// see-through meanwhile. Game time, not frames: sim fl8g at speed 1, 30 frames held, showed the whole fall (~1 s)
// next to the standing tree.)
#define TZ_TRUNK_FADE_S 0.3f
extern uint64_t g_vfr_obj;  // (runtime/hle/framepace.c: the game's ksys::VFR; +0x3c the last step in console frames)
static void tz_hide_tick(Cpu *c) {
    uint64_t now = plat_now_ns();
    for (int i = 0; i < TZ_MAX; i++) {
        struct TreeZone *z = &tz[i];
        if (!z->hash || !z->hide_wait) continue;
        int st = trunk_proc_state(z->hash);
        uint64_t age = now - z->ns;
        if (in_guest(g_vfr_obj)) z->fade_s += LDF(g_vfr_obj + 0x3c) / 30.0f;  // (VFR ratio: console frames)
        if (st == 1 && z->fade_s < TZ_TRUNK_FADE_S && age < 2000000000ull) continue;
        if (st != 1 && age < 2000000000ull && !(st < 0 && z->trunk_tried && age > 500000000ull)) continue;
        z->hide_wait = false;
        z->flags0 = LD32(z->mo);
        tz_write_down(c, z->mo, z->flags0);
        LOG("[coop] treezone: %u written down now (%s, %.2f s of game time, %.2f s after its stump and trunk were made)\n",
            z->hash, st == 1 ? "its trunk is in calc" : st < 0 ? "no trunk here" : "trunk not in calc yet", z->fade_s,
            (now - z->ns) / 1e9);
    }
}

// EV 18 from the other game (gate.inc world_event, game thread).
static void tree_ev(Cpu *c, const uint8_t *data, int len) {
    if (!trees_on() || len != (int)sizeof(CoopTree)) return;
    CoopTree e;
    memcpy(&e, data, sizeof e);
    if (!coop_tree_ok(&e)) { LOG("[coop] trees: bad event dropped\n"); return; }
    char area[96];
    if (e.area != local_area(area, sizeof area)) { LOG("[coop] trees: %u cut in another area: ignored\n", e.hash); return; }
    tree_moon_forget(e.hash);
    if (tree_live_on() && tree_zone_on()) {  // (TREEZONE: the cutter's Link is right there: down in its circle now)
        int o = world_ev_origin >= 0 ? world_ev_origin : coop_net_partner_id();
        struct TreeLive *p = tree_live_put(tree_live_theirs, e.hash, 0, plat_now_ns());
        if (o >= 0 && o < COOP_MAX_PLAYERS) p->by[o] = plat_now_ns();
        tree_cut_ring[tree_cut_next].hash = e.hash, tree_cut_ring[tree_cut_next].ns = plat_now_ns();
        tree_cut_next = (tree_cut_next + 1) % 16;
    }
    struct Tree *t = local_in_world() ? tree_by_hash(e.hash) : NULL;
    static struct Tree far;  // (loaded here but outside our watched circle: looked up by HashId)
    if (!t && local_in_world() && player_info_ptr()) {
        struct HashHit hit = {e.hash, 0};
        walk_actors(c, tree_name, find_hashid, &hit);
        if (hit.a && (far.ai = tree_ai(c, hit.a))) far.actor = hit.a, far.hash = e.hash, far.fell = 0, t = &far;
    }
    if (t && tree_mo_felled(t)) { LOG("[coop] trees: %u cut by the other player: already down here\n", e.hash); return; }
    if (t && tree_fell(c, t, e.dir, e.instant, true)) {
        t->fell = 1;
        LOG("[coop] trees: %u cut by the other player: felled here too\n", e.hash);
        return;
    }
    if (t && LD8(t->ai + 0x24c)) { LOG("[coop] trees: %u cut by the other player: already down here\n", e.hash); return; }
    for (int i = 0; i < TREE_PENDING; i++)
        if (!tree_wait[i].hash || plat_now_ns() > tree_wait[i].until_ns) {
            tree_wait[i].hash = e.hash, tree_wait[i].instant = e.instant;
            memcpy(tree_wait[i].dir, e.dir, 12);
            tree_wait[i].until_ns = plat_now_ns() + 120000000000ull, tree_wait[i].fail_ns = 0;
            LOG("[coop] trees: %u cut by the other player: %s, waits\n", e.hash,
                t ? tree_why_not(t) : "not loaded here / not near us yet");
            return;
        }
}

// ---- felled trunks (2026-11-18: sync tree trunks as well; protocol 67). The fell above
// makes each game spawn its own trunk (<tree>_Trunk, made standing where the tree stood) with its own physics, so it
// came to rest in a different place in each game - or (2026-11-18 probe, screenshots) kept standing in the game that
// felled the tree for the other player (its body never put into the physics world) while the other one lay down. Now one game owns each trunk: first the one whose player cut
// the tree, later whichever game's player moves it (claim generations, as the shared objects). The owner sends the
// trunk's body pose (COOP_EV_TRUNK) every TRUNK_SEND_NS while it moves and once more when it rests; the other game
// holds its own trunk of the same tree there with the game's RigidBody setTransform + setLinearVelocity, and puts it
// at the rest pose at the end. When the trunk is cut into pieces in one game (its actor goes away while the tree's
// stump stays), the other game breaks its copy too (GONE). SAVAGEWIND_COOP_TRUNKWOOD=0 skips the wood drop.
// SAVAGEWIND_COOP_TRUNKS=0: off.
#define TRUNK_MAX 16
#define TRUNK_SEND_NS 33000000ull  // owner: a pose ~30 Hz while it moves (so falling rotation does not hitch)
#define TRUNK_REST_NS 1000000000ull  // owner: still (< TRUNK_STILL_MS) this long = resting
#define TRUNK_STILL_MS 0.08f
#define TRUNK_CLAIM_M 0.6f  // follower: our trunk ended this far from where we put it: our player moved it
#define TRUNK_CALM_NS 2000000000ull  // after a change of hands: no claim of ours
#define TRUNK_BROKE_M 20.0f  // follower: our trunk gone this near our Link: our player cut it into pieces
#define TRUNK_FALL_NS 15000000000ull  // follower: our tree's own fall gets this long at most (sim pb1: a palm ~10 s)
static struct Trunk {
    uint32_t hash;
    uint64_t actor, rb, body, unit;
    uint32_t unit_id;
    int owner;  // 1 us, 2 the other player
    uint16_t gen;
    bool have_rx, rx_applied, rest_sent, have_put, gone_sent, enable_asked;
    int tip;  // (dev `coop trunk tip`: frames left to tip it over)
    int hold;  // frames left to keep putting ours at their rest pose (the standing actor puts it back)
    bool hold_said, native_drop, calc_said, fall_said;
    float seen_d;  // our Link's distance to it when last seen here (a warp may come between: sim mxg05)
    float seen_x, seen_z;  // where it was then
    CoopTrunk rx, prev_rx;  // the owner's last two poses (for smooth angular extrapolation)
    uint64_t rx_ns, prev_rx_ns, sent_ns, still_ns, changed_ns, found_ns, kill_ns;
    float put[3], sent_pos[3];
} trunks[TRUNK_MAX];
static CoopTrunk trunk_early[TRUNK_MAX];  // poses for a trunk not here yet (newest per tree)
static uint8_t trunk_early_from1[TRUNK_MAX];  // (who sent it, + 1)
// (user's split test 2026-12-07, third cut of one tree: the other game's rest pose of the trunk of the fell before
// (gen 2: it had taken that trunk over when the tree grew back here) was still kept for the tree; our new trunk (gen 1)
// took it as the other player's newer claim, went quiet and was held upright at the stump, and the other game, hearing
// nothing, took its own standing trunk over: both trunks stood.) The tree stands here again: the poses of its old trunk
// go, unless the other player's cut of it was heard lately (its new trunk's poses can come before our tree does).
static void trunk_forget(uint32_t hash) {
    if (tree_cut_heard(hash, 60000000000ull)) return;
    for (int i = 0; i < TRUNK_MAX; i++)
        if (trunk_early[i].hash == hash) {
            trunk_early[i].hash = 0;
            LOG("[coop] trunks: %u stands again here: the other player's pose of its old trunk dropped\n", hash);
        }
}
static bool trunks_on(void) {
    static int on = -1;
    if (on < 0) on = trees_on() && sw_on(TRUNKS), LOG("[coop] trunks: shared felled trunks %s\n", on ? "on" : "off");
    return on;
}
// (2026-11-18 probe: the body's own pose (+0x1a0) is 0 while the trunk still stands where the tree was, its body
// not in the physics world yet (wrapper flags +0x68 without 0x8); the actor matrix is the body's pose once it is.)
static void trunk_pose(const struct Trunk *t, float pos[3], float rot[4]) {
    const float *m = (const float *)(uintptr_t)(t->actor + ACTOR_MTX);
    pos[0] = m[3], pos[1] = m[7], pos[2] = m[11];
    mtx_quat(m, rot);
}
// The trunk's body is in the physics world (it fell, or was hit): wrapper flags 0x8 (0x190 standing, 0x198 after).
static bool trunk_active(const struct Trunk *t) { return LD32(t->rb + 0x68) & 0x8; }
// The game's RigidBody enable (its trunk placement calls it after setTransform: FUN_700116535c): into the world.
#define A_RB_ENABLE 0x70012d1fa4ull
static void rb_enable(Cpu *c, uint64_t rb) {
    Cpu saved = *c;
    c->x[0] = rb;
    guest_call(c, A_RB_ENABLE);
    *c = saved;
}
// Trees that fell near us lately (where they stood): a new <tree>_Trunk there is that tree's trunk. (The tree's cut
// state only holds the trunk for the one frame it places it: L+0x48 is 0 again after.)
static struct { uint32_t hash; float x, z; uint64_t ns; } trunk_felled[32];
static void trunk_tree_fell(uint32_t hash, float x, float z) {
    int slot = 0;
    for (int i = 0; i < 32; i++) {
        if (trunk_felled[i].hash == hash) { slot = i; break; }
        if (trunk_felled[i].ns < trunk_felled[slot].ns) slot = i;
    }
    trunk_felled[slot].hash = hash, trunk_felled[slot].x = x, trunk_felled[slot].z = z, trunk_felled[slot].ns = plat_now_ns();
}
static bool trunk_alive(const struct Trunk *t) {
    if (!in_guest(t->actor) || !in_guest(t->unit) || LD32(t->unit + UNIT_ID) != t->unit_id ||
        LD64(t->unit + UNIT_ACTOR) != t->actor || LD8(t->actor + PROC_STATE) == 3)
        return false;
    return t->rb && LD64(t->rb + 0x78) == t->body && in_guest(t->body) && LD64(t->body) == RIGID_BODY_VT;
}

// BOTW 1.9.0: LumberjackFallenTree only checks life in its log child. A co-op-felled trunk can also have an
// inactive AI, so keep the native drop sequence as a fallback when there is no calc to finish the break.
#define TRUNK_FALLEN_AI_VT 0x7001c711a8ull
#define TRUNK_LOG_CHILD_VT 0x7001c8b7c8ull
#define A_TRUNK_CHANGE_TO_LOG 0x700094e4dcull
#define A_TRUNK_WEAPON_LIFE 0x70007b5b1cull
#define A_TRUNK_DROP_COMPONENT 0x70007ac74cull
#define A_TRUNK_BREAK_STATE 0x70007b5b44ull
#define A_TRUNK_REQUEST_DROP 0x7000bdc1f0ull
#define A_TRUNK_BREAK_ACTOR 0x7000aa5330ull

static bool trunkwood_on(void) { return brk_loot_on() && sw_on(TRUNKWOOD); }

static uint64_t trunk_fallen_ai(uint64_t actor) {
    uint64_t manager = LD64(actor + 0x558);
    if (!in_guest(manager + 0x80)) return 0;
    uint32_t count = LD32(manager + 0x78);
    uint64_t list = LD64(manager + 0x80);
    for (uint32_t i = 0; i < count && in_guest(list + (uint64_t)i * 8); i++) {
        uint64_t ai = LD64(list + (uint64_t)i * 8);
        if (in_guest(ai) && LD64(ai) == TRUNK_FALLEN_AI_VT && LD64(ai + 8) == actor) return ai;
    }
    return 0;
}

static uint64_t trunk_ai_child(uint64_t ai) {
    uint16_t index = LD16(ai + 0x1c);
    if (index >= LD32(ai + 0x28)) return 0;
    uint64_t slot = LD64(ai + 0x30) + (uint64_t)index * 8;
    return in_guest(slot) ? LD64(slot) : 0;
}

static bool trunk_break_ai(Cpu *c, uint64_t actor, uint64_t ai) {
    uint64_t child = trunk_ai_child(ai);
    if (!in_guest(child)) return false;
    if (LD64(child) != TRUNK_LOG_CHILD_VT) {
        Cpu saved = *c;
        c->x[0] = ai;
        guest_call(c, A_TRUNK_CHANGE_TO_LOG);
        *c = saved;
        child = trunk_ai_child(ai);
        if (!in_guest(child) || LD64(child) != TRUNK_LOG_CHILD_VT) return false;
    }
    return brk_kill(c, actor) ||
        (LD64(LD64(actor) + A_ACTOR_LIFE_VF) == A_TRUNK_WEAPON_LIFE && (int32_t)LD32(actor + 0xd4c) <= 0);
}

static bool trunk_break_drop(Cpu *c, uint64_t actor, uint64_t ai) {
    uint64_t vt = LD64(actor), drop_pos = LD64(ai + 0xe8);
    if (!in_guest(drop_pos) || !in_guest(drop_pos + 11) || !in_guest(vt + 0x438) ||
        LD64(vt + 0x430) != A_TRUNK_DROP_COMPONENT || LD64(vt + 0x438) != A_TRUNK_BREAK_STATE ||
        (LD32(actor + 0x78) & 1))
        return false;

    Cpu saved = *c;
    c->x[0] = actor;
    guest_call(c, A_TRUNK_DROP_COMPONENT);
    uint64_t drop = c->x[0];
    *c = saved;
    if (!in_guest(drop + 0xc) || (LD16(drop + 0xc) & 0x80)) return false;

    // The drop helper copies a world position into the AI's drop-position parameter. Use the current pose
    // in case the AI never entered and initialized its local drop offset.
    const float *m = (const float *)(uintptr_t)(actor + ACTOR_MTX);
    float pos[3] = {m[3], m[7], m[11]};
    memcpy((void *)(uintptr_t)(ai + 0x274), pos, sizeof pos);
    c->x[0] = actor, c->x[1] = drop_pos, c->x[2] = ai + 0x274;
    guest_call(c, A_TRUNK_REQUEST_DROP);
    bool requested = c->x[0] != 0;
    *c = saved;
    if (!requested) return false;

    c->x[0] = actor;
    guest_call(c, A_TRUNK_BREAK_STATE);
    uint64_t state = c->x[0];
    *c = saved;
    ST32(state + 4, 1);
    c->x[0] = actor, c->x[1] = 0;
    guest_call(c, A_TRUNK_BREAK_ACTOR);
    *c = saved;
    return true;
}

// Called only from trunks_frame, which runs on the game thread with the world loaded.
static void trunk_break(Cpu *c, struct Trunk *t, uint64_t now) {
    bool wood = trunkwood_on();
    uint64_t ai = wood ? trunk_fallen_ai(t->actor) : 0;
    if (ai && !t->kill_ns && trunk_break_ai(c, t->actor, ai)) {
        t->kill_ns = now + BRK_KILL_NS;
        LOG("[coop] trunks: %u requested break via fallen-tree AI\n", t->hash);
        return;
    }
    if (ai && !t->native_drop && trunk_break_drop(c, t->actor, ai)) {
        t->native_drop = true;
        t->kill_ns = now + BRK_KILL_NS;
        LOG("[coop] trunks: %u requested break via native drop\n", t->hash);
        return;
    }
    bool gone = despawn_now(c, t->actor, ACTOR_DELETE_REASON);
    LOG("[coop] trunks: %u cut into pieces by the other player (%s): our trunk removed %s\n",
        t->hash, wood ? "wood path unavailable" : "wood disabled", gone ? "ok" : "FAILED");
    memset(t, 0, sizeof *t);
}

static void trunk_send(struct Trunk *t, uint8_t flags, uint64_t now) {
    CoopTrunk e;
    memset(&e, 0, sizeof e);
    char area[96];
    e.hash = t->hash, e.area = local_area(area, sizeof area), e.gen = t->gen, e.flags = flags;
    if (!(flags & COOP_TRUNK_GONE)) {
        trunk_pose(t, e.pos, e.rot);
        float n = 0;
        for (int k = 0; k < 4; k++) n += e.rot[k] * e.rot[k];
        if (n > 0.5f) for (int k = 0; k < 4; k++) e.rot[k] /= sqrtf(n);
        float dt = t->sent_ns && now > t->sent_ns ? (float)((now - t->sent_ns) / 1e9) : 0;
        for (int k = 0; k < 3 && dt > 0.01f && !(flags & COOP_TRUNK_REST); k++) e.vel[k] = (e.pos[k] - t->sent_pos[k]) / dt;
        for (int k = 0; k < 3; k++) if (!(fabsf(e.vel[k]) <= 50)) e.vel[k] = 0;
        memcpy(t->sent_pos, e.pos, 12);
    }
    t->sent_ns = now;
    bool ok = coop_trunk_ok(&e) && coop_net_send_event(COOP_EV_TRUNK, &e, sizeof e);
    static unsigned said;
    if ((flags & COOP_TRUNK_GONE) || (flags && !t->rest_sent) || said++ < 6 || coop_look_log())  // (rest_sent: a resend, not said again)
        LOG("[coop] trunks: %u %s (gen %u) at %.2f %.2f %.2f: %s\n", t->hash,
            flags & COOP_TRUNK_GONE ? "cut into pieces here" : flags & COOP_TRUNK_REST ? "rests here" : "moving here",
            t->gen, e.pos[0], e.pos[1], e.pos[2], ok ? "sent" : "NOT sent");
}
// Extrapolate the follower's trunk orientation forward from its last two received poses so falling over is smooth
// between network updates instead of snapping in 10 Hz / packet steps.
static void trunk_extrap_rot(const struct Trunk *t, uint64_t now, float out[4]) {
    memcpy(out, t->rx.rot, 16);
    if (!t->prev_rx_ns || t->rx_ns <= t->prev_rx_ns || (t->rx.flags & COOP_TRUNK_REST)) return;
    double dt_rx = (double)(t->rx_ns - t->prev_rx_ns) / 1e9;
    double age = now > t->rx_ns ? (double)(now - t->rx_ns) / 1e9 : 0.0;
    if (dt_rx < 0.005 || dt_rx > 0.5 || age <= 0.0) return;
    float alpha = (float)(age / dt_rx);
    if (alpha > 1.5f) alpha = 1.5f;
    float q0[4], q1[4];
    memcpy(q0, t->prev_rx.rot, 16);
    memcpy(q1, t->rx.rot, 16);
    float dot = q0[0] * q1[0] + q0[1] * q1[1] + q0[2] * q1[2] + q0[3] * q1[3];
    if (dot < 0) for (int k = 0; k < 4; k++) q0[k] = -q0[k];
    // dq = q1 * conj(q0) in (x, y, z, w) layout
    float dw = q1[3] * q0[3] + q1[0] * q0[0] + q1[1] * q0[1] + q1[2] * q0[2];
    float dx = -q1[3] * q0[0] + q1[0] * q0[3] - q1[1] * q0[2] + q1[2] * q0[1];
    float dy = -q1[3] * q0[1] + q1[0] * q0[2] + q1[1] * q0[3] - q1[2] * q0[0];
    float dz = -q1[3] * q0[2] - q1[0] * q0[1] + q1[1] * q0[0] + q1[2] * q0[3];
    float vlen = sqrtf(dx * dx + dy * dy + dz * dz);
    if (vlen < 1e-5f) return;
    float half = atan2f(vlen, dw) * alpha;
    float s = sinf(half) / vlen, c = cosf(half);
    float sx = dx * s, sy = dy * s, sz = dz * s, sw = c;
    // out = step * q1
    out[0] = sw * q1[0] + sx * q1[3] + sy * q1[2] - sz * q1[1];
    out[1] = sw * q1[1] - sx * q1[2] + sy * q1[3] + sz * q1[0];
    out[2] = sw * q1[2] + sx * q1[1] - sy * q1[0] + sz * q1[3];
    out[3] = sw * q1[3] - sx * q1[0] - sy * q1[1] - sz * q1[2];
    float n = sqrtf(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3]);
    if (n > 0.5f) for (int k = 0; k < 4; k++) out[k] /= n;
}
// Two claims of one generation (sim t3a, 2026-12-09: two players cut the same tree at the same moment, each game owned its
// trunk, fallen 5.5 m apart, and a third game's copy jumped between the two poses every few seconds): the lower player
// id wins (the host is 0); the other owner follows it and stops sending, so the others end on the winner's pose (its
// rest pose comes again every TRUNK_RESEND_NS). from1: the sender's id + 1, 0 when not known (then ours wins, as before).
static void trunk_take_rx(struct Trunk *t, const CoopTrunk *e, int from1) {
    if (e->gen < t->gen) return;  // (older)
    int me1 = coop_net_my_id() >= 0 ? coop_net_my_id() + 1 : 0;
    if (e->gen == t->gen && t->owner == 1 && !(from1 && me1 && from1 < me1)) return;  // (the same claim as ours: ours wins)
    if (e->gen == t->gen && t->owner == 1)
        LOG("[coop] trunks: %u both cut at once: player %d's trunk wins (lower id)\n", t->hash, from1 - 1);
    if (t->have_rx && t->owner == 2 && e->gen == t->gen && (e->flags & t->rx.flags & COOP_TRUNK_REST) &&
        !memcmp(e->pos, t->rx.pos, sizeof e->pos) && !memcmp(e->rot, t->rx.rot, sizeof e->rot))
        return (void)(t->rx_ns = plat_now_ns());  // (the owner saying again where it rests: nothing new, ours stays put)
    uint64_t now = plat_now_ns();
    if (t->owner != 2) LOG("[coop] trunks: %u is the other player's (gen %u)\n", t->hash, e->gen), t->changed_ns = now;
    if (t->have_rx && t->owner == 2 && e->gen == t->gen && !(e->flags & COOP_TRUNK_REST) && now > t->rx_ns) {
        t->prev_rx = t->rx;
        t->prev_rx_ns = t->rx_ns;
    } else {
        t->prev_rx_ns = 0;
    }
    t->owner = 2, t->gen = e->gen, t->rx = *e, t->have_rx = true, t->rx_ns = now, t->rx_applied = false;
}
// EV 20 from the other game (gate.inc world_event, game thread).
static void trunk_ev(Cpu *c, const uint8_t *data, int len) {
    (void)c;
    if (!trunks_on() || len != (int)sizeof(CoopTrunk)) return;
    CoopTrunk e;
    memcpy(&e, data, sizeof e);
    if (!coop_trunk_ok(&e)) { LOG("[coop] trunks: bad event dropped\n"); return; }
    char area[96];
    if (e.area != local_area(area, sizeof area)) return;
    int from1 = world_ev_origin >= 0 ? world_ev_origin + 1 : 0;
    for (int i = 0; i < TRUNK_MAX; i++)
        if (trunks[i].hash == e.hash) { trunk_take_rx(&trunks[i], &e, from1); return; }
    int slot = 0;  // (not here yet: kept for when it is; the same tree's slot, else a free / the oldest one)
    for (int i = 0; i < TRUNK_MAX; i++) {
        if (trunk_early[i].hash == e.hash) { slot = i; break; }
        if (!trunk_early[i].hash) slot = i;
    }
    if (trunk_early[slot].hash != e.hash)
        LOG("[coop] trunks: %u pose from the other player before our trunk is here: kept\n", e.hash);
    trunk_early[slot] = e, trunk_early_from1[slot] = (uint8_t)from1;
}
static bool trunk_name(const char *n) {
    size_t l = strlen(n);
    return l > 6 && !strcmp(n + l - 6, "_Trunk");
}
static void trunk_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)c, (void)ctx;
    int free_i = -1;
    for (int k = 0; k < TRUNK_MAX; k++) {
        if (trunks[k].hash && trunks[k].actor == a) return;
        if (!trunks[k].hash && free_i < 0) free_i = k;
    }
    const float *m = (const float *)(uintptr_t)(a + ACTOR_MTX);
    int best = -1;
    float bd = 1.5f * 1.5f;  // (a new trunk is made standing where its tree stood)
    for (int i = 0; i < 32; i++) {
        if (!trunk_felled[i].hash) continue;
        float dx = m[3] - trunk_felled[i].x, dz = m[11] - trunk_felled[i].z;
        if (dx * dx + dz * dz < bd) bd = dx * dx + dz * dz, best = i;
    }
    if (best < 0 || free_i < 0) return;
    uint32_t hash = trunk_felled[best].hash;
    for (int k = 0; k < TRUNK_MAX; k++)
        if (trunks[k].hash == hash) return;  // (that tree's trunk is known: a second one there is not its)
    uint64_t rb = actor_rb(a);
    if (!rb) return;
    uint64_t now = *(const uint64_t *)ctx;
    struct Trunk *t = &trunks[free_i];
    memset(t, 0, sizeof *t);
    t->hash = hash, t->actor = a, t->unit = LD64(a + PROC_UNIT), t->unit_id = LD32(a + PROC_ID), t->rb = rb,
    t->body = LD64(rb + 0x78), t->found_ns = t->changed_ns = now;
    // (the tree we felled for the other player: theirs; the one our player cut: ours)
    t->owner = tree_was_applied(hash) ? 2 : 1, t->gen = 1;
    t->seen_d = sqrtf((m[3] - tree_me[0]) * (m[3] - tree_me[0]) + (m[11] - tree_me[2]) * (m[11] - tree_me[2]));
    t->seen_x = m[3], t->seen_z = m[11];
    LOG("[coop] trunks: %u trunk %s here at %.2f %.2f %.2f, body %s, proc state %d (%s)\n", hash, name, m[3], m[7], m[11],
        trunk_active(t) ? "in the world" : "not in the world yet (standing)", LD8(a + PROC_STATE),
        t->owner == 1 ? "we cut it: ours" : "the other player cut it: theirs");
    for (int e = 0; e < TRUNK_MAX; e++)
        if (trunk_early[e].hash == hash) trunk_take_rx(t, &trunk_early[e], trunk_early_from1[e]), trunk_early[e].hash = 0;
}
static int trunk_proc_state(uint32_t hash) {
    for (int i = 0; i < TRUNK_MAX; i++)
        if (trunks[i].hash == hash && trunk_alive(&trunks[i])) return LD8(trunks[i].actor + PROC_STATE);
    return -1;
}
static int tz_trunk_info(uint32_t hash) {
    for (int i = 0; i < TRUNK_MAX; i++)
        if (trunks[i].hash == hash) return 3;
    for (int i = 0; i < TRUNK_MAX; i++)
        if (trunk_early[i].hash == hash) return trunk_early[i].flags & COOP_TRUNK_GONE ? 2 : 1;
    return 0;
}
#define TZ_TRUNK_M 150.0f  // (the game drops a trunk ~165 m from our Link: split log 2026-12-07)
static bool tz_trunk_far(uint32_t hash) {
    for (int i = 0; i < TRUNK_MAX; i++)
        if (trunk_early[i].hash == hash) {
            float dx = trunk_early[i].pos[0] - tree_me[0], dz = trunk_early[i].pos[2] - tree_me[2];
            return dx * dx + dz * dz > TZ_TRUNK_M * TZ_TRUNK_M;
        }
    return false;
}
// `coop trunk tip` (dev, a two-game test): our standing trunks are put into the physics world tipped over (lying along
// +z, 0.8 m up) and fall from there - a stand-in for the push a real axe cut gives (sword hits knock it over only
// sometimes).
static volatile int trunk_tip_dev;
// (TRUNKCLAIM, see trunk_frame) May the follower's copy count as moved by our player? The owner's trunk rests there,
// and our Link is within TRUNK_CLAIM_NEAR_M of the trunk's axis (its origin is the cut, its local Y runs up the trunk).
#define TRUNK_CLAIM_NEAR_M 4.0f
#define TRUNK_AXIS_M 14.0f
static bool trunk_me_near(const struct Trunk *t) {  // our Link still near where the trunk was last seen (not warped off)
    uint64_t pi = player_info_ptr();  // (now: tree_me is a few frames old)
    if (!pi) return false;
    const float *me = (const float *)(uintptr_t)(pi + 0x88);
    float dx = t->seen_x - me[0], dz = t->seen_z - me[2];
    return dx * dx + dz * dz < TRUNK_BROKE_M * TRUNK_BROKE_M;
}
static bool trunk_follow_break_on(void) {  // SAVAGEWIND_COOP_TRUNKFOLLOWBREAK=0: a follower's broken trunk stays local
    static int on_c = -1;
    return sw_on_c(TRUNKFOLLOWBREAK, &on_c);
}
static bool trunk_claim_near(const float pos[3], const float rot[4]) {
    static int on_c = -1;
    if (!sw_on_c(TRUNKCLAIM, &on_c)) return true;
    float m[12];
    quat_mtx(rot, pos, m);
    float ax[3] = {m[1], m[5], m[9]}, d[3] = {tree_me[0] - pos[0], tree_me[1] - pos[1], tree_me[2] - pos[2]};
    float s = d[0] * ax[0] + d[1] * ax[1] + d[2] * ax[2];
    if (s < 0) s = 0;
    if (s > TRUNK_AXIS_M) s = TRUNK_AXIS_M;
    for (int k = 0; k < 3; k++) d[k] -= ax[k] * s;
    return d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < TRUNK_CLAIM_NEAR_M * TRUNK_CLAIM_NEAR_M;
}
static bool trunk_claim_ok(const struct Trunk *t, const float pos[3], const float rot[4]) {
    static int on_c = -1;
    if (sw_on_c(TRUNKCLAIM, &on_c) && !(t->rx.flags & COOP_TRUNK_REST)) return false;
    return trunk_claim_near(pos, rot);
}
static void trunk_tip(Cpu *c) {
    for (int i = 0; i < TRUNK_MAX; i++) {
        struct Trunk *t = &trunks[i];
        if (!t->hash || !t->tip || t->owner != 1 || !trunk_alive(t)) continue;
        t->tip--;
        if (!trunk_active(t)) {  // (into the world first; a setTransform before that is lost)
            rb_enable(c, t->rb);
            continue;
        }
        float pos[3], rot[4], m[12];
        trunk_pose(t, pos, rot);
        static const float q[4] = {0.7071068f, 0, 0, 0.7071068f};  // (90 degrees about x: up becomes +z)
        pos[1] += 0.8f;
        quat_mtx(q, pos, m);
        uint32_t fl = LD32(t->rb + 0x68);
        if (fl & 0x80000) rb_fix(c, t->rb, false);  // (a resting/fixed body ignores moves)
        rb_set_transform(c, t->rb, m);
        t->tip = 0;
        LOG("[coop] trunks: %u tipped over (dev) at %.2f %.2f %.2f (body flags %08x)\n", t->hash, pos[0], pos[1],
            pos[2], fl);
    }
}
// Each frame (trees_frame): find the trunks of the trees felled near us, send ours, follow theirs.
static void trunks_frame(Cpu *c) {
    if (!trunks_on()) return;
    if (trunk_tip_dev) {
        trunk_tip_dev = 0;
        for (int i = 0; i < TRUNK_MAX; i++) trunks[i].tip = 30;
    }
    trunk_tip(c);
    uint64_t now = plat_now_ns();
    static unsigned frame;
    if (++frame % 4 == 0) {  // new trunks (of the trees that fell near us)
        bool any = false;
        for (int i = 0; i < tree_n; i++)
            if (trees[i].fell) trunk_tree_fell(trees[i].hash, trees[i].x, trees[i].z);
        for (int i = 0; i < 32; i++) {
            if (trunk_felled[i].hash && trunk_felled[i].ns + 30000000000ull < now) trunk_felled[i].hash = 0;
            if (trunk_felled[i].hash) any = true;
        }
        if (any) walk_actors(c, trunk_name, trunk_seen, &now);
    }
    for (int i = 0; i < TRUNK_MAX; i++) {
        struct Trunk *t = &trunks[i];
        if (!t->hash) continue;
        if (!trunk_alive(t)) {
            // Gone: cut into pieces (or picked up / unloaded). Ours: tell the other game. Theirs gone there: done.
            if (t->kill_ns) {
                LOG("[coop] trunks: %u cut into pieces by the other player: broken here too (%s)\n",
                    t->hash, t->native_drop ? "native drop" : "fallen-tree AI");
            } else if (t->owner == 1 && !t->gone_sent && local_in_world()) {
                // (TREELIVE, sim ka1: the game also drops a trunk our Link left far behind (646 m), while the other
                // player may still be at it: only a trunk gone near us was cut into pieces / picked up)
                if (tree_live_on() && t->seen_d > 60.0f) {
                    LOG("[coop] trunks: %u trunk unloaded here (our Link %.0f m from it): not sent\n", t->hash,
                        t->seen_d);
                    memset(t, 0, sizeof *t);
                    continue;
                }
                t->actor = 0;
                trunk_send(t, COOP_TRUNK_GONE, now);
            }
            // (sim mxg00, 2026-12-08: a partner's cut 143 m from our Link; TREEZONE made the stump and trunk, our game
            // dropped the trunk at once (some places drop trunks ~140 m off, sims sv2/sv3) and we walked in to a stump
            // with no trunk) A follower trunk dropped far from us while a zone holds its tree: made again nearer.
            // Far: where our Link was when it was last seen (sim mxg05, 2026-12-09: made ~150 m off as we warped in,
            // dropped at once, seen gone only with us at 10 m: taken as cut up, no trunk for good)
            struct TreeZone *zt = t->owner == 2 ? tz_find(t->hash) : NULL;
            if (zt && t->seen_d > 60.0f) {
                zt->trunk_tried = false, zt->trunk_gone_m = t->seen_d;
                LOG("[coop] trunks: %u trunk dropped by our game %.0f m from our Link: made again nearer\n", t->hash,
                    zt->trunk_gone_m);
            } else if (t->owner == 2 && !t->kill_ns && !(t->have_rx && (t->rx.flags & COOP_TRUNK_GONE)) &&
                       t->seen_d < TRUNK_BROKE_M && trunk_me_near(t) && local_in_world() && trunk_follow_break_on()) {
                // (3-player sims t3b, 2026-12-09: our player cut the other player's trunk (dead trees, maple) into pieces with
                // no move first, so never claimed it; it went only here and stayed in the other games) A newer claim,
                // gone at once: every game breaks its copy.
                t->owner = 1, t->gen++, t->actor = 0;
                LOG("[coop] trunks: %u the other player's trunk cut into pieces by our player (%.0f m)\n", t->hash,
                    t->seen_d);
                trunk_send(t, COOP_TRUNK_GONE, now);
            } else {
                LOG("[coop] trunks: %u trunk gone here\n", t->hash);
            }
            memset(t, 0, sizeof *t);
            continue;
        }
        if (t->kill_ns) {
            if (now > t->kill_ns) trunk_break(c, t, now);
            continue;
        }
        if (t->have_rx && (t->rx.flags & COOP_TRUNK_GONE)) {
            trunk_break(c, t, now);
            continue;
        }
        float pos[3], rot[4];
        trunk_pose(t, pos, rot);
        t->seen_d = sqrtf((pos[0] - tree_me[0]) * (pos[0] - tree_me[0]) + (pos[2] - tree_me[2]) * (pos[2] - tree_me[2]));
        t->seen_x = pos[0], t->seen_z = pos[2];
        if (t->owner == 1) {
            if (!trunk_active(t)) continue;  // (still standing where the tree was, as in the other game)
            float d = dist3(pos, t->sent_pos);
            float sp = t->sent_ns && now > t->sent_ns ? d / (float)((now - t->sent_ns) / 1e9) : 99;
            bool still = sp < TRUNK_STILL_MS * 2 && d < 0.05f;
            if (!still) t->still_ns = 0, t->rest_sent = t->rest_sent && d < 0.15f;
            else if (!t->still_ns) t->still_ns = now;
            if (!t->rest_sent && t->still_ns && now - t->still_ns > TRUNK_REST_NS) {
                trunk_send(t, COOP_TRUNK_REST, now);
                t->rest_sent = true;
            } else if (!t->rest_sent && now - t->sent_ns >= TRUNK_SEND_NS) {
                trunk_send(t, 0, now);
            } else if (t->rest_sent && now - t->sent_ns >= TRUNK_RESEND_NS) {
                trunk_send(t, COOP_TRUNK_REST, now);  // (again now and then: for a player who comes in later)
            }
            continue;
        }
        // (TREELIVE, sim ka2: the owner's Link went far away, its game grew the tree back and dropped its trunk, while
        // ours lies on here; when the owner came back, its new trunk stood at the stump and pulled ours up again. The
        // game that still has the tree down keeps the trunk: ours now, and the owner's new trunk follows ours.)
        if (tree_live_on() && t->found_ns && now - t->found_ns > TREE_LIVE_KEEP_NS) {
            struct TreeLive *p = tree_live_find(tree_live_theirs, t->hash), *o = tree_live_find(tree_live_ours, t->hash);
            if (o && !o->life && (!p || p->life || now - p->ns > TREE_LIVE_KEEP_NS)) {
                LOG("[coop] trunks: %u its tree stands again in the other game: ours now\n", t->hash);
                t->owner = 1, t->gen++, t->rest_sent = false, t->still_ns = 0, t->changed_ns = now;
                memcpy(t->sent_pos, pos, 12);
                trunk_send(t, 0, now);
                continue;
            }
        }
        if (!t->have_rx) {
            // (theirs, still standing there; our player knocked ours over first: ours now) Our player: at it (sim
            // mxg02, 2026-12-08: a beach palm's trunk fell by itself here first, 33 m from our Link, and was taken; the
            // cutter's game then held its palm felled and standing for good, as a follower of ours)
            if (trunk_active(t) && now - t->changed_ns > TRUNK_CALM_NS && trunk_claim_near(pos, rot)) {
                LOG("[coop] trunks: %u knocked over by our player first: ours now\n", t->hash);
                t->owner = 1, t->gen++, t->rest_sent = false, t->still_ns = 0, t->changed_ns = now;
                memcpy(t->sent_pos, pos, 12);
                trunk_send(t, 0, now);
            }
            continue;
        }
        // (sims cm1/cm3/pb1 2026-12-08: a beach palm or banana tree the partner cut stayed here for good, felled (fell
        // flag 1, map flags 00800883) and drawn standing beside its trunk; with SAVAGEWIND_COOP_TRUNKS=0 it went as in the
        // cutter's game, sim pb2) Those trees end their cut only once their own trunk came down, and our poses held it.
        // While our tree still falls (its actor in calc, fell flag set) its trunk is left to it; the owner's pose after.
        struct Tree *tr = tree_by_hash(t->hash);
        if (tr && in_guest(tr->actor) && LD64(tr->ai) == TREE_AI_VT && LD8(tr->ai + 0x24c) &&
            LD8(tr->actor + PROC_STATE) == 1 && now - t->found_ns < TRUNK_FALL_NS) {
            if (!t->fall_said) LOG("[coop] trunks: %u our tree still falls: its trunk is left to it\n", t->hash);
            t->fall_said = true;
            continue;
        }
        // Follower. Our player moved our copy (it ended a frame far from where we put it, after a calm time): ours now.
        // (TRUNKCLAIM, split 2026-12-05 20:16: the guest's copy, put into the physics world mid-fall, lagged the
        // owner's falling trunk by ~1 m and was claimed with no player near; its standing pose then went back as the
        // rest pose and the owner's felled trunk stood up again. Reproduced in sim tr1.) Only while the owner's trunk
        // rests, and only with our Link within TRUNK_CLAIM_NEAR_M of the trunk's axis. SAVAGEWIND_COOP_TRUNKCLAIM=0: off.
        if (t->have_put && !t->hold && now - t->changed_ns > TRUNK_CALM_NS && dist3(pos, t->put) > TRUNK_CLAIM_M &&
            trunk_claim_ok(t, pos, rot)) {
            LOG("[coop] trunks: %u moved by our player (%.2f m from the other player's pose): ours now\n", t->hash,
                dist3(pos, t->put));
            t->owner = 1, t->gen++, t->rest_sent = false, t->still_ns = 0, t->changed_ns = now, t->have_put = false;
            memcpy(t->sent_pos, pos, 12);
            trunk_send(t, 0, now);
            continue;
        }
        bool rest = t->rx.flags & COOP_TRUNK_REST;
        if (rest && t->rx_applied) {  // (at their rest pose and let go: only watched for our player's moves)
            // (the owner's game went quiet - its trunk gone in a stage load (sim zt1), or it left -: we say where it
            // lies, for a game that comes in later or lost its own; the owner's same claim, so it changes no owner)
            if (!t->hold && now - t->rx_ns > 2 * TRUNK_RESEND_NS + 2000000000ull && now - t->sent_ns >= TRUNK_RESEND_NS)
                trunk_send(t, COOP_TRUNK_REST, now), t->rest_sent = true;
            if (!t->hold) continue;
            // (2026-11-18 test 6: a trunk standing where the tree was is held upright by its actor - our setTransform
            // was undone the next frame; a sword hit lets it go) so keep putting it there, the actor matrix too,
            // until it stays
            float d = rot[0] * t->rx.rot[0] + rot[1] * t->rx.rot[1] + rot[2] * t->rx.rot[2] + rot[3] * t->rx.rot[3];
            if (dist3(pos, t->put) < 0.15f && fabsf(d) > 0.99f) {
                if (t->hold_said) LOG("[coop] trunks: %u stays at the other player's rest pose now\n", t->hash);
                t->hold = 0;
                continue;
            }
            if (!t->hold_said) LOG("[coop] trunks: %u our trunk went back (%.2f m off): held there\n", t->hash, dist3(pos, t->put));
            t->hold_said = true;
            if (--t->hold == 0) {
                LOG("[coop] trunks: %u could not hold it at the other player's rest pose\n", t->hash);
                continue;
            }
            float m[12];
            quat_mtx(t->rx.rot, t->put, m);
            if (LD32(t->rb + 0x68) & 0x80000) rb_fix(c, t->rb, false);
            memcpy((float *)(uintptr_t)(t->actor + ACTOR_MTX), m, sizeof m);
            rb_set_transform(c, t->rb, m);
            continue;
        }
        float m[12], to[3], vel[3] = {0, 0, 0}, erot[4];
        double age = (now - t->rx_ns) / 1e9;
        if (age > 0.15) age = 0.15;
        for (int k = 0; k < 3; k++) to[k] = t->rx.pos[k] + (rest ? 0 : t->rx.vel[k] * (float)age), vel[k] = rest ? 0 : t->rx.vel[k];
        // (TREEWAKE, user's split 2026-12-08, sim tf0g: a partner's cut 20-30 m from our Link: our copy of the trunk was
        // made out of calc (proc state 2), so its drawn model stood upright on the stump while its body lay at the
        // owner's rest pose, until our Link came near) the trunk is put into calc, as a felled tree is (tree_wake_cut).
        if (LD8(t->actor + PROC_STATE) != 1 && LD8(t->actor + PROC_STATE) != 3 && tree_wake_on()) {
            Cpu saved = *c;
            c->x[0] = t->actor;
            guest_call(c, A_PROC_ENTER_CALC);
            *c = saved;
            if (!t->calc_said)
                LOG("[coop] trunks: %u our trunk was not in calc: put into calc (%s)\n", t->hash,
                    LD8(t->actor + PROC_STATE) == 1 ? "ok" : "refused");
            t->calc_said = true;
        }
        if (!trunk_active(t)) {  // (ours still stands, never placed by its tree: into the physics world first)
            rb_enable(c, t->rb);
            if (!t->enable_asked)
                LOG("[coop] trunks: %u our trunk was not in the physics world: enabled (%s)\n", t->hash,
                    trunk_active(t) ? "ok" : "from the next frame");
            t->enable_asked = true;
            if (!trunk_active(t)) continue;  // (2026-11-18 test: a setTransform before it is in the world is lost)
        }
        if (LD32(t->rb + 0x68) & 0x80000) rb_fix(c, t->rb, false);
        if (rest) memcpy(erot, t->rx.rot, 16);
        else trunk_extrap_rot(t, now, erot);
        quat_mtx(erot, to, m);
        rb_set_transform(c, t->rb, m);
        rb_set_linvel(c, t->rb, vel);
        memcpy(t->put, to, 12), t->have_put = true;
        if (rest) {
            t->rx_applied = true, t->hold = 120;
            LOG("[coop] trunks: %u put where the other player's rests: %.2f %.2f %.2f (ours was %.2f m away)\n", t->hash,
                to[0], to[1], to[2], dist3(pos, to));
        }
    }
}

static volatile int tree_dev;  // `coop tree` (1), `coop treecut` (2), `coop treehit` (3), `coop treecut bomb` (4)
static volatile uint32_t tree_state_dev;  // `coop treestate <hash>` (dev): that tree's state, to the log
// `coop trunk` (dev, 2026-11-18): every felled trunk / log piece near us: actor matrix, its main body's fields.
static volatile int trunk_dump_dev;
static bool trunk_dump_name(const char *n) { return strstr(n, "_Trunk") || strstr(n, "Wood") || strstr(n, "_Log"); }
static void trunk_dump_one(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)ctx;
    const float *m = (const float *)(uintptr_t)(a + ACTOR_MTX);
    float dx = m[3] - tree_me[0], dz = m[11] - tree_me[2];
    if (dx * dx + dz * dz > 60 * 60) return;
    uint64_t rb = actor_rb(a), body = rb ? LD64(rb + 0x78) : 0;
    LOG("[coop] trunk (dev): %s (%llx) mtx t %.2f %.2f %.2f x-axis %.2f %.2f %.2f rb %llx flags %08x y-axis %.2f %.2f %.2f\n", name,
        (unsigned long long)a, m[3], m[7], m[11], m[0], m[4], m[8], (unsigned long long)rb, rb ? LD32(rb + 0x68) : 0,
        m[1], m[5], m[9]);
    if (strstr(name, "_Trunk") && in_guest(a + 0xa00)) {
        uint64_t vt = LD64(a), life_fn = in_guest(vt) ? LD64(vt + A_ACTOR_LIFE_VF) : 0;
        uint64_t drop_fn = in_guest(vt) ? LD64(vt + 0x430) : 0, life = 0, drop = 0;
        if (life_fn >= 0x7000000000ull && life_fn < 0x7003000000ull) {
            Cpu sv = *c; c->x[0] = a; guest_call(c, life_fn); life = c->x[0]; *c = sv;
        }
        if (drop_fn >= 0x7000000000ull && drop_fn < 0x7003000000ull) {
            Cpu sv = *c; c->x[0] = a; guest_call(c, drop_fn); drop = c->x[0]; *c = sv;
        }
        LOG("[coop] trunk (dev):   vt +%llx life_fn +%llx life %llx (+%llx=%d) drop %llx (f=%02x) f920=%u f7c8=%u\n",
            (unsigned long long)(vt >= 0x7000000000ull ? vt - 0x7000000000ull : vt),
            (unsigned long long)(life_fn >= 0x7000000000ull ? life_fn - 0x7000000000ull : life_fn),
            (unsigned long long)life, (unsigned long long)(life >= a && life < a + 0x4000 ? life - a : 0),
            in_guest(life) ? (int32_t)LD32(life) : -999,
            (unsigned long long)drop, in_guest(drop + 0xc) ? LD8(drop + 0xc) : 0,
            LD8(a + 0x920), LD8(a + 0x7c8));
        uint64_t aim = LD64(a + 0x558);
        if (in_guest(aim)) {
            uint32_t n = LD32(aim + 0x78);
            uint64_t arr = LD64(aim + 0x80);
            for (uint32_t i = 0; i < n && i < 16 && in_guest(arr + (uint64_t)i * 8); i++) {
                uint64_t ai = LD64(arr + (uint64_t)i * 8);
                if (!in_guest(ai)) continue;
                uint64_t avt = LD64(ai), child = 0;
                const char *aname = "-", *cname = "-";
                if (in_guest(avt + 0xd8) && LD64(avt + 0xd0) == 0x70015377d0ull) {
                    Cpu sv = *c; c->x[0] = ai; guest_call(c, 0x700107600cull);
                    aname = in_guest(c->x[0]) ? (const char *)(uintptr_t)c->x[0] : "-"; *c = sv;
                    uint16_t cur = LD16(ai + 0x1c); uint32_t cnt = LD32(ai + 0x28); uint64_t ch = LD64(ai + 0x30);
                    if (cur < cnt && in_guest(ch + (uint64_t)cur * 8)) child = LD64(ch + (uint64_t)cur * 8);
                    if (in_guest(child)) {
                        sv = *c; c->x[0] = child; guest_call(c, 0x700107600cull);
                        cname = in_guest(c->x[0]) ? (const char *)(uintptr_t)c->x[0] : "-"; *c = sv;
                    }
                }
                LOG("[coop] trunk (dev):   ai[%u] %llx vt +%llx (%s) child %llx (%s)\n", i,
                    (unsigned long long)ai, (unsigned long long)(avt >= 0x7000000000ull ? avt - 0x7000000000ull : avt),
                    aname, (unsigned long long)child, cname);
            }
        }
    }
    if (in_guest(body)) {
        const float *b = (const float *)(uintptr_t)(body + 0x180);
        LOG("[coop] trunk (dev):   body +180 %.2f %.2f %.2f %.2f | +190 %.2f %.2f %.2f %.2f | +1a0 %.2f %.2f %.2f %.2f | "
            "+1b0 %.2f %.2f %.2f %.2f | +1c0 %.3f %.3f %.3f %.3f | +1d0 %.3f %.3f %.3f %.3f | +1e0 %.2f %.2f %.2f\n",
            b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15], b[16],
            b[17], b[18], b[19], b[20], b[21], b[22], b[23], b[24], b[25], b[26]);
    }
}
static void trunks_drop_actors(void) {
    memset(trunks, 0, sizeof trunks);
    memset(trunk_felled, 0, sizeof trunk_felled);
}
static bool tree_world_gone;
static void tree_world_back(Cpu *c) {
    tree_world_gone = false;
    int n = 0;
    for (int i = 0; i < TZ_MAX; i++)
        if (tz[i].hash) tz_drop(c, &tz[i], "our world loaded again"), n++;
    for (int i = 0; i < TREE_LIVE_MAX; i++)
        if (tree_live_ours[i].hash) n++;
    memset(tree_live_ours, 0, sizeof tree_live_ours);
    if (n) LOG("[coop] trees: our world loaded again (a stage load): %d of our felled / damaged trees forgotten\n", n);
}
static void tree_moon_start(Cpu *c) {
    fruit_moon();  // (FRUITZONE: the fruits heard of before the blood moon are back on their trees)
    int n = 0;
    memset(tree_moon_stale, 0, sizeof tree_moon_stale);
    for (int i = 0; i < TREE_LIVE_MAX; i++) {
        if (tree_live_ours[i].hash) tree_moon_stale[n++] = tree_live_ours[i].hash;
        if (tree_live_theirs[i].hash) tree_moon_stale[n++] = tree_live_theirs[i].hash;
    }
    // (sim zmo4h, 2026-12-08: the guest's game only plays the cutscene, no world reload, so the trunk we made for a
    // circle lay on beside its tree grown back. Those trunks go with their circles; nothing is sent. Not the others:
    // a tree still down in this game keeps its trunk (zmo6g: the game made a deleted one again, upright).)
    uint32_t gone[TZ_MAX];
    int ng = 0, k = 0;
    for (int i = 0; i < TZ_MAX; i++)  // (no world break: our circles would write them down again after its reset)
        if (tz[i].hash) gone[ng++] = tz[i].hash, tz_drop(c, &tz[i], "blood moon");
    memset(tree_live_ours, 0, sizeof tree_live_ours), memset(tree_live_theirs, 0, sizeof tree_live_theirs);
    for (int i = 0; i < TRUNK_MAX; i++) trunk_early[i].hash = 0;  // (no trunk lies on after it)
    for (int g = 0; g < ng; g++) {
        for (int i = 0; i < 32; i++)  // (not taken up again as a new trunk while it goes)
            if (trunk_felled[i].hash == gone[g]) trunk_felled[i].hash = 0;
        for (int i = 0; i < TRUNK_MAX; i++) {
            if (trunks[i].hash != gone[g]) continue;
            if (trunk_alive(&trunks[i])) despawn_now(c, trunks[i].actor, ACTOR_DELETE_REASON), k++;
            memset(&trunks[i], 0, sizeof trunks[i]);
        }
    }
    if (k) LOG("[coop] trunks: blood moon here: %d trunk(s) of trees grown back deleted\n", k);
    LOG("[coop] trees: blood moon here: %d trees grow back; the other games' lists of them not taken until cut again\n", n);
}
// Our player felled this watched tree (its fell flag seen): the cut goes to the other games.
static void tree_send_cut(const struct Tree *t, uint32_t here, const char *how) {
    tree_sent[tree_sent_next] = t->hash, tree_sent_next = (tree_sent_next + 1) % 32;
    treedrop_note(t->x, t->z);
    CoopTree e;
    memset(&e, 0, sizeof e);
    e.hash = t->hash, e.area = here, e.instant = LD8(t->ai + 0x2dc) ? 1 : 0;
    uint64_t d = LD64(t->ai + 0x2b8);
    if (in_guest(d)) memcpy(e.dir, (const void *)(uintptr_t)d, 12);
    if (!coop_tree_ok(&e)) memset(e.dir, 0, sizeof e.dir), e.instant = 0;
    bool ok = coop_tree_ok(&e) && coop_net_send_event(COOP_EV_TREE, &e, sizeof e);
    LOG("[coop] trees: we cut %u (%s)%s: %s\n", t->hash, (const char *)(uintptr_t)(t->actor + 0x1c), how,
        ok ? "sent" : "NOT sent");
}
// (user's split test 2026-12-08, sims cr0/cr1: the stump conifer 2586293339 loads with its stump and trunk already
// there, so a real sword cut made no new stump; its felled actor was gone by the next scan and a new one stood at once:
// the cut was never sent, and the other game kept a standing, damaged tree.) The trees within TREE_CLOSE_M of our Link
// at the last scan have their fell flag read every frame (the same actor: its proc id unchanged).
#define TREE_CLOSE_M 10.0f
static void tree_close_watch(uint32_t here) {
    for (int i = 0; i < tree_n; i++) {
        struct Tree *t = &trees[i];
        float dx = t->x - tree_me[0], dz = t->z - tree_me[2];
        if (t->fell || dx * dx + dz * dz > TREE_CLOSE_M * TREE_CLOSE_M) continue;
        if (!in_guest(t->actor) || LD32(t->actor + PROC_ID) != t->id || !in_guest(t->ai) || LD64(t->ai) != TREE_AI_VT ||
            !LD8(t->ai + 0x24c))
            continue;
        t->fell = 1;  // (the next scan does not send it again)
        if (tree_was_applied(t->hash) || tree_was_sent(t->hash)) continue;
        tree_send_cut(t, here, " between scans");
        trunk_tree_fell(t->hash, t->x, t->z);  // (its trunk: ours)
        tree_live_down(t->hash, t->x, t->z);
    }
}
static void trees_frame(Cpu *c) {
    static unsigned frame;
    if (!trees_on() || !local_in_world() || !player_info_ptr()) {
        tree_n = tree_hit_n = 0;
        trunks_drop_actors();
        if (reload_guard()) fruit_drop_actors();  // (a load; not the end of a scene, where our world stays)
        if (trees_on()) tree_world_gone = true;
        return;
    }
    if (tree_world_gone) tree_world_back(c);
    {  // (our blood moon: its cutscene starts)
        static bool moon_was;
        bool moon = !strcmp(framepace_event_name(), "Demo011_0");
        if (moon && !moon_was) tree_moon_start(c);
        moon_was = moon;
    }
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    static uint32_t last_area;
    if (here != last_area) {
        last_area = here;
        tree_n = 0;
        fruit_reset();  // (FRUITONE: that map's actors are gone)
        memset(tree_live_ours, 0, sizeof tree_live_ours), memset(tree_live_theirs, 0, sizeof tree_live_theirs),
            memset(tree_hurt, 0, sizeof tree_hurt), memset(tree_low, 0, sizeof tree_low), memset(tree_quick, 0, sizeof tree_quick),
            memset(tree_moon_stale, 0, sizeof tree_moon_stale);
        memset(tz, 0, sizeof tz), memset(tz_left, 0, sizeof tz_left), memset(tz_arr, 0, sizeof tz_arr);  // (TREEZONE: that map is gone, nothing written back)
        trunks_drop_actors();
        for (int i = 0; i < TRUNK_MAX; i++)
            if (trunk_early[i].hash && trunk_early[i].area != here) trunk_early[i].hash = 0;
    }
    trunks_frame(c);
    tree_close_watch(here);
    if (tree_zone_on()) tz_hide_tick(c);
    fruit_move_frame(c);
    if (++frame % 8 && !tree_dev && !trunk_dump_dev && !tree_state_dev) return;
    memcpy(tree_me, (const void *)(uintptr_t)(player_info_ptr() + 0x88), 12);
    if (trunk_dump_dev) {
        trunk_dump_dev = 0;
        walk_actors(c, trunk_dump_name, trunk_dump_one, NULL);
        for (int i = 0; i < tree_n; i++) {
            if (!trees[i].fell || !in_guest(trees[i].ai)) continue;
            uint64_t L = LD64(trees[i].ai + 0x38);
            if (!in_guest(L)) continue;
            LOG("[coop] trunk (dev): tree %u felled: L flags %04x stump %llx trunk %llx\n", trees[i].hash, LD16(L + 0x10),
                (unsigned long long)LD64(L + 0x40), (unsigned long long)LD64(L + 0x48));
        }
    }
    tree_new_n = 0;
    tree_far_new_n = 0;
    stump_new_n = 0;
    memset(&tree_diag, 0, sizeof tree_diag);
    walk_actors(c, tree_or_stump, tree_seen, NULL);
    bool hits = tree_hits_on();
    uint64_t scan_ns = plat_now_ns();
    bool live = tree_live_on();
    for (int i = 0; i < tree_new_n; i++) {
        struct Tree *t = &trees_new[i];
        if (live) tree_live_apply(c, t, here, scan_ns);
        uint8_t now = LD8(t->ai + 0x24c);
        if (now && !t->fell && !tree_was_applied(t->hash) && !tree_was_sent(t->hash)) tree_send_cut(t, here, "");
        t->fell = now;
        for (int k = 0; k < TREE_PENDING; k++)  // (a tree the other player cut, here now)
            if (tree_wait[k].hash == t->hash && plat_now_ns() < tree_wait[k].until_ns) {
                // (2026-11-15 play: "often one cuts the tree, it falls for him, for the other Link it stays standing")
                // A refused fell is retried every scan (it was dropped after one try); after 5 s of refusals the tree
                // is removed instead (no stump/log there, but it does not stand). SAVAGEWIND_COOP_TREEREMOVE=0: off.
                if (now || tree_mo_felled(t)) { tree_wait[k].hash = 0; continue; }
                // (TREELIVE: once its live list had time to come, the cut waits only while the partner still has the
                // tree down, i.e. its Link stayed within TREE_LIVE_M of it; else it grew back there, as here)
                struct TreeLive *p = tree_live_find(tree_live_theirs, t->hash);
                if (live && tree_wait[k].until_ns - 120000000000ull + TREE_LIVE_KEEP_NS < scan_ns &&
                    (!p || p->life || scan_ns - p->ns > TREE_LIVE_KEEP_NS)) {
                    LOG("[coop] trees: %u cut by the other player, but it stands again there: left standing\n", t->hash);
                    tree_wait[k].hash = 0;
                    continue;
                }
                if (tree_fell(c, t, tree_wait[k].dir, tree_wait[k].instant, true)) {
                    t->fell = 1;
                    LOG("[coop] trees: %u cut by the other player earlier: felled here now\n", t->hash);
                    tree_wait[k].hash = 0;
                    continue;
                }
                if (!tree_wait[k].fail_ns) {
                    tree_wait[k].fail_ns = plat_now_ns();
                    LOG("[coop] trees: %u cut by the other player: here but refused (%s), retrying\n", t->hash,
                        tree_why_not(t));
                } else if (plat_now_ns() - tree_wait[k].fail_ns > 5000000000ull && sw_on(TREEREMOVE)) {
                    bool gone = despawn_now(c, t->actor, ACTOR_DELETE_REASON);
                    LOG("[coop] trees: %u still refused after 5 s (%s): tree removed %s\n", t->hash, tree_why_not(t),
                        gone ? "ok" : "FAILED");
                    tree_wait[k].hash = 0;
                }
            }
        if (live) tree_live_note(c, t, scan_ns);
        if (hits && !t->fell) tree_hits_scan(c, t, here, scan_ns);
    }
    if (live) tree_live_tick(c, here, scan_ns);
    if (live) tree_zone_tick(c, here, scan_ns);
    fruit_tick(c, scan_ns);
    int pending = 0;
    for (int i = 0; i < tree_hit_n; i++)
        if (tree_hits[i].hit.hash && tree_hits[i].hit.area == here && tree_hits[i].until_ns > scan_ns)
            tree_hits[pending++] = tree_hits[i];
    tree_hit_n = pending;
    static bool first_scan = true;  // (stumps seen at the first scan were there before: map stumps, old cuts)
    for (int s = 0; s < stump_new_n; s++) {
        int best = -1;
        float bd = 2.5f * 2.5f;
        for (int i = 0; i < tree_n; i++) {  // (the last scan's trees: the cut one may be gone now)
            float dx = trees[i].x - stump_new[s].x, dz = trees[i].z - stump_new[s].z;
            if (dx * dx + dz * dz < bd) bd = dx * dx + dz * dz, best = i;
        }
        struct Tree *t = best < 0 ? NULL : &trees[best];
        bool standing = false;
        // The first hit preloads a stump at the tree's position. Wait for the tree to fall or disappear before
        // counting that stump. Leave it eligible for the next scan, in case the tree disappears before its fell flag is seen.
        for (int i = 0; t && i < tree_new_n; i++)
            if (trees_new[i].hash == t->hash) { standing = !trees_new[i].fell; break; }
        if (standing) continue;
        // (TREE_STUMP_M) No watched tree there: a far tree that stands there now is only damaged (its stump preloaded
        // at the first hit, as above): wait for it to go. One that stood there at the last scan and is gone was felled.
        bool stood = false, stands = false;
        for (int i = 0; !t && i < tree_far_new_n && !stands; i++) {
            float dx = tree_far_new[i].x - stump_new[s].x, dz = tree_far_new[i].z - stump_new[s].z;
            stands = dx * dx + dz * dz < 2.5f * 2.5f;
        }
        if (stands) continue;
        for (int i = 0; !t && i < tree_far_n && !stood; i++) {
            float dx = tree_far[i].x - stump_new[s].x, dz = tree_far[i].z - stump_new[s].z;
            stood = dx * dx + dz * dz < 2.5f * 2.5f;
        }
        stumps_seen[stumps_next] = stump_new[s].id, stumps_next = (stumps_next + 1) % 64;
        LOG("[coop] trees: stump %s at %.1f %.1f (a tree near us was cut; %d trees watched)\n",
            (const char *)(uintptr_t)(stump_new[s].actor + 0x1c), stump_new[s].x, stump_new[s].z, tree_n);
        // (TREEDROP, sim tq11: a tree the other player cut fell here on its own path, and our game rolled a branch)
        if (!t || !tree_was_sent(t->hash)) treedrop_mute(stump_new[s].x, stump_new[s].z);
        struct Tree far_t = {0};  // (no watched tree: its map object; TREE_STUMP_M)
        // (sim zmo7h: our Link flew from 100 m to 25 m and a damaged tree loaded in as its stump: only a stump that
        // shows while we stay far off is a far cut, e.g. lightning)
        float fx = stump_new[s].x - tree_me[0], fz = stump_new[s].z - tree_me[2];
        if (!t && stood && !first_scan && tree_zone_on() && fx * fx + fz * fz > TREE_NEAR_M * TREE_NEAR_M) {
            far_t.hash = tz_mo_at(c, (const char *)(uintptr_t)(stump_new[s].actor + 0x1c), stump_new[s].x,
                                  stump_new[s].z, &far_t.x, &far_t.z);
            if (far_t.hash && !tz_find(far_t.hash) && !tree_quick_has(far_t.hash)) {
                t = &far_t;
                LOG("[coop] trees: %u: its stump, no tree of ours watched there: found among the map objects\n", t->hash);
            }
        }
        if (!t || first_scan || !sw_on(TREESTUMP) ||
            t->fell || tree_was_applied(t->hash) || tree_was_sent(t->hash)) continue;
        // (sim zk2: a damaged tree's actor is swapped for a whole one once our Link is past ~30 m, and its preloaded
        // stump shows up then, the tree gone: that is no cut. A whole tree's far stump is one: lightning, a bomb
        // arrow (user's split test 2026-12-07: lightning felled one 56 m from our Link).)
        float sx = t->x - tree_me[0], sz = t->z - tree_me[2];
        // (sims zmo6g/zmo7g, 2026-12-08: a tree loaded damaged and never hit while we watched showed its stump with our
        // Link 15 m off, after a blood moon, and stood again at once: no cut either, wherever we are.)
        struct TreeLive *own = tree_live_find(tree_live_ours, t->hash);  // (already down here: its fell was seen)
        bool loaded_low = tree_low_has(t->hash) && !tree_hurt_has(t->hash) && !(own && !own->life);
        if (loaded_low || (sx * sx + sz * sz > TREE_HURT_M * TREE_HURT_M && tree_hurt_has(t->hash))) {
            LOG("[coop] trees: %u: its stump showed with our Link %.0f m off (a damaged tree swapped, not cut)\n", t->hash,
                sqrtf(sx * sx + sz * sz));
            continue;
        }
        tree_sent[tree_sent_next] = t->hash, tree_sent_next = (tree_sent_next + 1) % 32;
        trunk_tree_fell(t->hash, t->x, t->z);
        CoopTree e;
        memset(&e, 0, sizeof e);
        e.hash = t->hash, e.area = here;
        bool ok = coop_tree_ok(&e) && coop_net_send_event(COOP_EV_TREE, &e, sizeof e);
        LOG("[coop] trees: we cut %u (stump appeared where it stood): %s\n", t->hash, ok ? "sent" : "NOT sent");
        treedrop_note(t->x, t->z);
        tree_live_down(t->hash, t->x, t->z);
    }
    first_scan = false;
    memcpy(trees, trees_new, sizeof(struct Tree) * (size_t)tree_new_n);
    memcpy(tree_far, tree_far_new, sizeof tree_far[0] * (size_t)tree_far_new_n);
    tree_far_n = tree_far_new_n;
    tree_n = tree_new_n;
    tree_wake_cut(c);
    static uint64_t said_ns;  // (play logs: how many trees are watched, at most once a minute)
    if (plat_now_ns() - said_ns > 60000000000ull)
        said_ns = plat_now_ns(), LOG("[coop] trees: watching %d near us (tree actors loaded %d: %d farther than %.0f m, %d "
                                     "without the tree AI (e.g. %s), %d without a map id)\n",
                                     tree_n, tree_diag.names, tree_diag.far, TREE_NEAR_M, tree_diag.noai,
                                     tree_diag.noai_name[0] ? tree_diag.noai_name : "-", tree_diag.nohash);
    if (tree_state_dev) {  // (dev, sims) map object flags, actor, fell flag, life, our trunk; distance from our Link
        uint32_t h = tree_state_dev;
        tree_state_dev = 0;
        uint64_t mo = tz_mo_find(h);
        struct Tree *t = tree_by_hash(h);
        uint64_t a = mo ? LD64(mo + 0x38) : 0;
        uint64_t life = t && in_guest(t->actor) && LD64(t->ai) == TREE_AI_VT ? tree_life(c, t) : 0;
        float dx = mo ? LDF32(mo + 0x5c) - tree_me[0] : 0, dz = mo ? LDF32(mo + 0x64) - tree_me[2] : 0;
        LOG("[coop] treestate %u: mo %s %08x actor %s st %d fell %d life %d trunk %d at %.0f m r %.0f%s\n", h, mo ? "found" : "none",
            mo ? LD32(mo) : 0, in_guest(a) ? "yes" : "no", in_guest(a) ? LD8(a + PROC_STATE) : -1,
            t && in_guest(t->actor) && LD64(t->ai) == TREE_AI_VT ? LD8(t->ai + 0x24c) : -1, life ? (int32_t)LD32(life) : -1,
            trunk_proc_state(h), sqrtf(dx * dx + dz * dz), mo ? LDF32(mo + 0x68) : 0.0f, tz_find(h) ? " (treezone)" : "");
    }
    if (tree_dev) {
        int command = tree_dev;
        tree_dev = 0;
        int best = -1;
        float bd = 1e18f;
        for (int i = 0; i < tree_n; i++) {
            float dx = LDF32(trees[i].actor + ACTOR_MTX + 12) - tree_me[0], dz = LDF32(trees[i].actor + ACTOR_MTX + 44) - tree_me[2];
            if (dx * dx + dz * dz < bd) bd = dx * dx + dz * dz, best = i;
        }
        if (best < 0) { LOG("[coop] tree (dev): no tree near (%d seen)\n", tree_n); return; }
        struct Tree *t = &trees[best];
        LOG("[coop] tree (dev): %s hash %u at %.1f m, ai %llx, fell %u, state %d, L %llx, busy %u\n",
            (const char *)(uintptr_t)(t->actor + 0x1c), t->hash, sqrtf(bd), (unsigned long long)t->ai,
            LD8(t->ai + 0x24c), (int)(int8_t)LD8(t->ai + 0x240), (unsigned long long)LD64(t->ai + 0x38),
            LD32(t->actor + 0x694));
        uint64_t ptr = tree_life(c, t);
        int32_t life = ptr ? (int32_t)LD32(ptr) : 0;
        int32_t max = ptr ? tree_max_life(c, t) : 0;
        LOG("[coop] tree (dev): hash %u life %d at %.2f %.2f %.2f, max %d\n",
            t->hash, life, t->x, LDF32(t->actor + ACTOR_MTX + 28), t->z, max);
        if (command == 2 || command == 4) {  // (4: at once, as a bomb's blast fells it)
            static const float dir[3] = {1, 0, 0};
            bool ok = tree_fell(c, t, dir, command == 4, false);  // (as if we cut it: sent to the other game)
            LOG("[coop] tree (dev): fell %s\n", ok ? "called" : "not possible");
        } else if (command == 3 && life > 0 && max > 0 && max <= COOP_TREE_LIFE_MAX) {
            int32_t damage = (max + 3) / 4;
            int32_t next = life > damage ? life - damage : 0;
            float from[2] = {tree_me[0], tree_me[2]};
            if (!tree_hit_reaction(c, t, life - next, from)) return;
            ST32(ptr, next);
            if (!next) {
                float dir[3] = {t->x - from[0], 0, t->z - from[1]};
                float len = hypotf(dir[0], dir[2]);
                if (len > 0) dir[0] /= len, dir[2] /= len;
                tree_fell(c, t, dir, 0, false);
            }
            LOG("[coop] tree (dev): hit %u life %d -> %d\n", t->hash, life, next);
        }
    }
}

// ---- FRUITFALL (user's split tests 2026-12-09) Apples on trees are one world: one that drops off its tree in one game
// (a hit shook it off, or the tree was felled) drops in the others too, at once.
// Facts (2-player sims fa1/fx/fp1-fp3/fq*/fy, real sword swings, Ghidra): an apple on a tree is a placed actor
// (Item_Fruit_A, map HashId) with a saved flag "MainField_Item_Fruit_A_<HashId>" that the game turns on when it drops
// off (shaken or felled; "items: none": not taken) or is picked. A hanging apple sleeps (BaseProc state +0x64 0) until
// its tree wakes it; one put into calc (0x7001515988) with its flag on drops at once, and so does an awake one put to
// sleep (0x700151591c: state 2) and woken again (sim fy); an awake one does not drop on its flag alone. One created
// with its flag already on (an apple taken / dropped before, until the blood moon) stays hidden on its branch (the
// user's save: 2 of 3 apples of tree 262594598). A hit's drops are rolled only in the hitter's game (sims fo1-fo5, the
// Woodcutter's Axe, one swing at 11 apple trees: the partner's game never dropped one on its own; about 0.65 apples
// a swing, the same with SAVAGEWIND_COOP_TREES=0; a tree with one apple drops it on about one swing in three; the
// axe fells an apple tree in 2-3 swings, life 40, 21 a swing).
// Problems seen and fixed:
//  - the partner's flag used to remove our copy as a taken item (ONEWORLD), and the game put a new one back on the
//    branch at once, asleep: it floated over the felled tree, also once walked up to (user, moderate distance);
//  - the flag came only after its game waited for an item to reach the pouch (ACQ_WAIT_NS, world.inc): the apple
//    hung 5-6 s after the tree fell (user; sim fq4), and after a hit it fell only with the tree (user);
//  - a sweep that woke asleep fruits with their flag on (fq3, a fruit that loads after the cut) brought back the
//    hidden ones: 2 apples taken in the save lay on the ground (user's split, tree 262594598). Removed: one that
//    loads after the cut stays hidden, as in a solo game.
// Now: our fruit's flag turning on goes out at once (fruit_flag_send, no items: they stay with who took them anyway);
// the partner's flag sets ours and drops our apple at once (asleep: woken; awake: put to sleep and woken); when the
// partner's cut fells a tree here, its asleep fruits within FRUIT_OWN_M get their flag on and drop with it.
// Limits: an apple both games drop before either hears of the other (each game's own tree falling) is the host's.
// The fallen apple itself: FRUITONE below. SAVAGEWIND_COOP_FRUITFALL=0: the partner's flag removes our copy, as before.
// (3.6: 38 apples on the map, on big apple trees, hang 3.5015 m out; with 3.5 they were left out, 2026-12-10)
#define FRUIT_OWN_M 3.6f  // (a tree's own apples: 1.7-2.1 m from its trunk in the orchard at 540 -305; trees there 6+ m apart)
// (2026-12-09, the user: every tree that drops fruits when cut or hit, the same way) The trees with fruits on them, by the
// map data (the fruits' map spots from their tree's): apple trees (Item_Fruit_A, M 0.9-2.1 m, L 2.2-3.5 m), durian
// (Obj_TreeDorian_A_01, Item_Fruit_D, 1.5-1.8 m, 4-5 m up), palm (Obj_TreePalm_A_02, Item_Fruit_G, 0.7 m, 10.5 m up)
// and beach palm (Obj_TreePalmBeach_A_02, Item_Fruit_G, 6.2-6.7 m: it leans; 11.6-11.9 m up). Bushes (snowberry,
// mini cactus, mini banana) are not cut: their fruits are picked, as any placed item.
#define FRUIT_OWN_MAX_M 7.5f
static float fruit_own_m(const char *tree) {
    return !strncmp(tree, "Obj_TreePalmBeach_", 18) ? FRUIT_OWN_MAX_M : FRUIT_OWN_M;
}
#define A_PROC_SLEEP 0x700151591cull  // (BaseProc: state 2, out of the calc list; FUN_710151591c)
static bool fruitfall_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(FRUITFALL);
    return on && trees_on();
}
static bool fruit_name(const char *n) { return !strncmp(n, "Item_Fruit_", 11); }
static void fruit_call(Cpu *c, uint64_t fn, uint64_t a) {
    Cpu sv = *c;
    c->x[0] = a;
    guest_call(c, fn);
    *c = sv;
}
// Apples to wake at the next scan (their flag set this frame reads on from the next one).
static struct { uint64_t actor; uint32_t hash; bool ready; } fruit_pend[8];
static bool fruit_queue(Cpu *c, uint64_t a, uint32_t h) {
    for (int k = 0; k < 8; k++)
        if (!fruit_pend[k].actor) {
            if (LD8(a + PROC_STATE) == 1) fruit_call(c, A_PROC_SLEEP, a);  // (awake: asleep first, woken next scan)
            fruit_pend[k].actor = a, fruit_pend[k].hash = h, fruit_pend[k].ready = false;
            return true;
        }
    return false;
}
// ---- FRUITONE (user's split test 2026-12-09: "a maçã caída ter o mesmo comportamento dos outros itens do oneworld.
// Apenas uma maçã, quem pegar primeiro fica"; the apples off a felled tree lay at other spots in each game) A fallen
// fruit is one in the world. Its owner is the game that dropped it first (both at once: the host): once at rest
// there (still FRUIT_REST_NS), its pose goes out (COOP_EV_FRUIT REST) and the others put theirs there (RigidBody
// setTransform, as moved.inc). Picked up in any game (its actor gone, the pouch has one more of its name, our Link
// within FRUIT_TAKE_M): TAKEN, the others delete theirs, so whoever picks it up first has it. A fruit's flag stays on
// either way: one that loads later stays hidden, as in a solo game. Only fruits that hung on a tree (map spot over a
// tree's map object, FRUIT_OWN_M around it: fruit_on_tree) go this way; a placed one on the ground keeps the "taken" flag path.
// (124, FRUITMOVE; user's split test: P2's apple jumped a few seconds after it lay on the ground - each game's own
// fall, put right at rest) While it falls and rolls, the owner sends its pose and velocities every FRUIT_MOVE_FRAMES
// frames (COOP_EV_FRUIT MOVE, up to FRUIT_MOVE_NS); the others steer theirs along, once it dropped there: its velocity
// is the owner's plus the gap over FRUIT_PULL_S (at most FRUIT_PULL_MAX m/s), so it falls with the owner's instead of
// jumping; only a gap over FRUIT_SNAP_M is set at once. The rest pose still puts right what is left.
// (FRUITFAR; user's split test: P1 felled the tree with P2's apples not loaded, 57 m away; P2 came, its tree fell
// there, its apple dropped by its own physics, was taken for ours, and seconds later jumped 4.7 m to P1's rest pose)
// A rest pose or pick-up for a fruit not loaded here is remembered (FRUIT_FAR): when ours drops (its tree falls here)
// it is put there at once (picked up there: removed), and one that loads already dropped here (its flag on: hidden on
// its branch) is woken and put there.
// (124, FRUITZONE, 2026-12-09; works like the shared trees) A fallen fruit lies on for everyone while
// any player's game still has it: each game resends the ones it has lying (COOP_EV_FRUIT LIVE, every FRUIT_LIVE_NS),
// a rest pose heard is kept FRUIT_KEEP_NS from the last one, so a player coming in finds it where it lies; once no
// game has it (the solo game drops it when its Link goes FRUITZONE_M away: sims fsd), it is gone for all, as solo.
// A pick-up is kept FRUIT_TAKEN_NS (a LIVE in flight then does not bring it back).
// (user's split test 2026-12-09: the apple showed for the player coming in only near; sims fb1-fb5) The game makes a
// hanging fruit's actor only within ~42-46 m of our Link (a fallen one lies on to 78 m), so ours is put there from
// then on; a stand-in made farther was deleted by the game within a second (from ~50 m): none. SAVAGEWIND_COOP_FRUITZONE=0:
// no memory of far fruits nor LIVE (FRUITFAR off too).
// Limits: two players picking the same one up within the network delay both have it.
// SAVAGEWIND_COOP_FRUITONE=0: each game keeps its own fallen copy (FRUITMOVE and FRUITFAR go with it).
#define FRUIT_HANG 64
#define FRUIT_LIVE 32
#define FRUIT_REST_NS 1000000000ull
#define FRUIT_STILL_M 0.03f
#define FRUIT_FIX_M 0.3f
#define FRUIT_TAKE_M 4.0f
#define FRUIT_HANG_NS 1000000000ull
#define FRUIT_MOVE_FRAMES 3
#define FRUIT_MOVE_NS 8000000000ull
#define FRUIT_PULL_S 0.15f
#define FRUIT_PULL_MAX 12.0f
#define FRUIT_SNAP_M 8.0f
#define FRUIT_FAR 64
#define FRUIT_TAKEN_NS 600000000000ull
#define FRUIT_KEEP_NS 6000000000ull
#define FRUIT_LIVE_NS 2000000000ull
#define FRUIT_SELF_KEEPS 8
#define FRUIT_SELF_M 75.0f  // (a fallen fruit lies on to 78 m from Link, gone at 80: sims fsd1/fsd2)
static bool fruitone_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(FRUITONE);
    return on && fruitfall_on();
}
// The fruits near us that hang (or hung) on a tree: their map spot is over a watched tree's base. Rebuilt every
// FRUIT_HANG_NS; world_flags (no Cpu there) looks a hash up in it.
static struct { uint32_t hash; uint64_t actor; char name[32]; } fruit_hang[FRUIT_HANG];
static int fruit_hang_n;
// A fruit that hangs (or hung) on a tree: a tree's map object (Obj_Tree*) within fruit_own_m of the fruit's map spot,
// more than 1.5 m under it. By the map objects, so it still holds once the tree is felled (its actor gone: fk1, the
// partner's flag then took the old "taken" path and the game put the apple back on its branch). Kept per HashId.
static struct { uint32_t hash; uint8_t tree; } fruit_kind[256];
static int fruit_kind_next;
static bool fruit_on_tree(Cpu *c, uint64_t a) {
    uint32_t h = actor_hash(c, a);
    uint64_t mo = LD64(a + ACTOR_MAPOBJ);
    if (!h || !in_guest(mo)) return false;
    for (int k = 0; k < 256; k++)
        if (fruit_kind[k].hash == h) return fruit_kind[k].tree;
    float fx = LDF32(mo + 0x5c), fy = LDF32(mo + 0x60), fz = LDF32(mo + 0x64);  // (its map spot: TZ_MO)
    tz_mo_learn(mo);
    for (int i = 0; i < tree_n; i++)  // (the nearby trees' own arrays, if not the same)
        if (fabsf(trees[i].x - fx) < 10 && fabsf(trees[i].z - fz) < 10 && in_guest(trees[i].actor) &&
            LD32(trees[i].actor + PROC_ID) == trees[i].id)
            tz_mo_learn(LD64(trees[i].actor + ACTOR_MAPOBJ));
    bool tree = false;
    char tname[64] = "";
    for (int i = 0; i < TZ_MO_ARR && !tree; i++) {
        if (!tz_arr[i].base || !tz_arr_ok(i)) continue;
        for (int k = 0; k < tz_arr[i].n && !tree; k++) {
            uint64_t e = tz_arr[i].base + (uint64_t)k * TZ_MO_STRIDE;
            float dx = LDF32(e + 0x5c) - fx, dz = LDF32(e + 0x64) - fz;
            if (dx * dx + dz * dz > FRUIT_OWN_MAX_M * FRUIT_OWN_MAX_M || fy < LDF32(e + 0x60) + 1.5f) continue;
            Cpu saved = *c;
            c->x[0] = e;
            guest_call(c, A_MO_NAME);
            uint64_t nm = c->x[0];
            *c = saved;
            if (in_guest(nm) && !strncmp((const char *)(uintptr_t)nm, "Obj_Tree", 8) &&
                dx * dx + dz * dz <= fruit_own_m((const char *)(uintptr_t)nm) * fruit_own_m((const char *)(uintptr_t)nm)) {
                tree = true;
                snprintf(tname, sizeof tname, "%s", (const char *)(uintptr_t)nm);
            }
        }
    }
    fruit_kind[fruit_kind_next].hash = h, fruit_kind[fruit_kind_next].tree = tree;
    fruit_kind_next = (fruit_kind_next + 1) % 256;
    if (tree) LOG("[coop] fruit: %u hangs on a tree (%s)\n", h, tname);
    return tree;
}
static void fruit_hang_one(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)ctx;
    if (fruit_hang_n == FRUIT_HANG) return;
    float p[3] = {LDF32(a + ACTOR_MTX + 12), LDF32(a + ACTOR_MTX + 28), LDF32(a + ACTOR_MTX + 44)};
    if (dist3(p, tree_me) > TREE_NEAR_M || !fruit_on_tree(c, a)) return;
    uint32_t h = actor_hash(c, a);
    if (!h) return;
    fruit_hang[fruit_hang_n].hash = h, fruit_hang[fruit_hang_n].actor = a;
    snprintf(fruit_hang[fruit_hang_n++].name, sizeof fruit_hang[0].name, "%s", name);
}
// A fallen fruit we watch: ours = we dropped it first (we send its rest pose).
static struct FruitLive {
    uint64_t actor;
    uint32_t hash;
    char name[32];
    bool ours, rest_sent, has_want;
    float last[3], sent[3], want[3], want_rot[4], live_rot[4];
    uint64_t still_ns, add_ns;
    int32_t pouch;
    uint64_t rb, body, rb_try_ns;  // (FRUITMOVE: its body, found once)
    bool mv_has;                   // (theirs: a MOVE sample not applied yet)
    float mv_pos[3], mv_rot[4], mv_vel[3], mv_ang[3];
    int mv_n;                      // (samples applied: logged on the first)
    bool far;                      // (FRUITFAR: its want put at once, not when ours lies still)
    uint64_t live_ns;              // (FRUITZONE: last LIVE sent)
    uint8_t kept;                  // (times the game deleted it near us and it was put back: FRUIT_SELF_KEEPS)
    uint64_t unit;                 // (the game's handle, as enemy_alive)
    uint32_t unit_id;
} fruit_live[FRUIT_LIVE];
static struct FruitLive *fruit_live_add(uint64_t a, uint32_t h, const char *name, bool ours);
// Its actor is still there: by the game's handle, as enemy_alive. A load frees it, and reading its name then (actor_hash)
// could crash: about one death in four with fallen fruits around.
static bool fruit_alive(const struct FruitLive *e) {
    return in_guest(e->actor) && in_guest(e->unit) && LD32(e->unit + UNIT_ID) == e->unit_id &&
           LD64(e->unit + UNIT_ACTOR) == e->actor && LD8(e->actor + PROC_STATE) != 3;
}
// (FRUITFAR) The partner's rest poses / pick-ups of fruits not loaded here.
static struct FruitFar { uint32_t hash; uint8_t kind; bool self; uint8_t kept; float pos[3], rot[4]; uint64_t ns, gone_a, live_ns; } fruit_far[FRUIT_FAR];
static struct FruitFar *fruit_far_find(uint32_t h) {
    uint64_t now = plat_now_ns();
    for (int k = 0; k < FRUIT_FAR; k++) {
        uint64_t keep = fruit_far[k].kind == COOP_FRUIT_TAKEN ? FRUIT_TAKEN_NS : FRUIT_KEEP_NS;
        if (fruit_far[k].hash && now - fruit_far[k].ns > keep) fruit_far[k].hash = 0;
        if (fruit_far[k].hash == h && h) return &fruit_far[k];
    }
    return NULL;
}
static bool fruitzone_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(FRUITZONE);
    return on;
}
static void fruit_far_put(const CoopFruit *e) {
    if (!fruitzone_on()) return;
    struct FruitFar *f = fruit_far_find(e->hash);
    if (f && f->kind == COOP_FRUIT_TAKEN) return;  // (picked up: a rest pose in flight does not bring it back)
    if (!f) {
        int old = 0;
        for (int k = 0; k < FRUIT_FAR && !f; k++) {
            if (!fruit_far[k].hash) f = &fruit_far[k];
            else if (fruit_far[k].ns < fruit_far[old].ns) old = k;
        }
        if (!f) f = &fruit_far[old];
    }
    f->hash = e->hash, f->kind = e->kind == COOP_FRUIT_TAKEN ? COOP_FRUIT_TAKEN : COOP_FRUIT_REST, f->ns = plat_now_ns();
    f->self = false, f->kept = 0;
    memcpy(f->pos, e->pos, 12), memcpy(f->rot, e->rot, 16);
}
// (FRUITFAR) A remembered fruit of ours is here: put it as the partner has it. Its entry is used up. (c NULL, from
// world_flags: a pick-up's removal waits for fruit_tick.)
static void fruit_far_apply(Cpu *c, struct FruitFar *f, uint64_t a, const char *name, const char *why) {
    if (f->kind == COOP_FRUIT_TAKEN && !c) {
        f->gone_a = a;
        return;
    }
    if (f->kind == COOP_FRUIT_TAKEN) {
        bool ok = despawn_now(c, a, ACTOR_DELETE_REASON);
        LOG("[coop] fruit: %u %s, but it was picked up in the other game while not loaded here: %s\n", f->hash, why,
            ok ? "removed" : "NOT removed");
        return;  // (the pick-up stays remembered)
    } else {
        struct FruitLive *l = fruit_live_add(a, f->hash, name, false);
        if (l) {
            l->ours = false;
            memcpy(l->want, f->pos, 12), memcpy(l->want_rot, f->rot, 16), l->has_want = l->far = true;
            l->kept = f->self ? f->kept : 0;
        }
        LOG("[coop] fruit: %u %s: it rests in the other game at %.2f %.2f %.2f, put there\n", f->hash, why, f->pos[0],
            f->pos[1], f->pos[2]);
    }
    f->hash = 0;
}
static struct FruitLive *fruit_live_find(uint32_t h) {
    for (int k = 0; k < FRUIT_LIVE; k++)
        if (fruit_live[k].actor && fruit_live[k].hash == h) return &fruit_live[k];
    return NULL;
}
static struct FruitLive *fruit_live_add(uint64_t a, uint32_t h, const char *name, bool ours) {
    if (!fruitone_on()) return NULL;
    struct FruitLive *e = fruit_live_find(h);
    uint64_t now = plat_now_ns();
    if (e) {
        if (e->ours != ours && ours == false) {  // (it dropped in both games before either heard: the host keeps it)
            e->ours = coop_net_is_host();
            LOG("[coop] fruit: %u dropped in both games at once: %s\n", h, e->ours ? "ours (host)" : "theirs (host)");
        }
        return e;
    }
    int k = 0, old = 0;
    while (k < FRUIT_LIVE && fruit_live[k].actor) {
        if (fruit_live[k].add_ns < fruit_live[old].add_ns) old = k;
        k++;
    }
    if (k == FRUIT_LIVE) k = old;  // (full: the oldest goes)
    e = &fruit_live[k];
    memset(e, 0, sizeof *e);
    e->actor = a, e->hash = h, e->ours = ours, e->add_ns = e->still_ns = now;
    e->unit = LD64(a + PROC_UNIT), e->unit_id = LD32(a + PROC_ID);
    snprintf(e->name, sizeof e->name, "%s", name);
    e->last[0] = LDF32(a + ACTOR_MTX + 12), e->last[1] = LDF32(a + ACTOR_MTX + 28), e->last[2] = LDF32(a + ACTOR_MTX + 44);
    e->pouch = pouch_count_of(name);
    return e;
}
static void fruit_send(uint32_t h, uint8_t kind, const float pos[3], const float rot[4]) {
    CoopFruit e;
    memset(&e, 0, sizeof e);
    char area[96];
    e.hash = h, e.area = local_area(area, sizeof area), e.kind = kind;
    if (pos) memcpy(e.pos, pos, 12), memcpy(e.rot, rot, 16);
    if (coop_fruit_ok(&e)) coop_net_send_event(COOP_EV_FRUIT, &e, sizeof e);
}
static void fruit_send_move(uint32_t h, const float pos[3], const float rot[4], const float vel[3], const float ang[3]) {
    CoopFruit e;
    memset(&e, 0, sizeof e);
    char area[96];
    e.hash = h, e.area = local_area(area, sizeof area), e.kind = COOP_FRUIT_MOVE;
    memcpy(e.pos, pos, 12), memcpy(e.rot, rot, 16);
    for (int k = 0; k < 3; k++) {  // (clamped to what the receiver takes)
        e.vel[k] = vel[k] > 60.0f ? 60.0f : vel[k] < -60.0f ? -60.0f : vel[k];
        e.ang[k] = ang[k] > 200.0f ? 200.0f : ang[k] < -200.0f ? -200.0f : ang[k];
    }
    if (coop_fruit_ok(&e)) coop_net_send_event(COOP_EV_FRUIT, &e, sizeof e);
}
static struct { CoopFruit e; bool on; } fruit_rx[8];
static struct { CoopFruit e; bool on; uint64_t ns; } fruit_mv[16];
static void fruit_ev(const uint8_t *data, int len) {
    if (!fruitone_on() || !local_in_world() || len != (int)sizeof(CoopFruit)) return;
    CoopFruit e;
    memcpy(&e, data, sizeof e);
    char area[96];
    if (!coop_fruit_ok(&e) || e.area != local_area(area, sizeof area)) return;
    if (e.kind == COOP_FRUIT_MOVE) {  // (the newest per fruit; fruit_move_frame takes it)
        int free_k = -1;
        for (int k = 0; k < 16; k++) {
            if (fruit_mv[k].on && fruit_mv[k].e.hash == e.hash) { fruit_mv[k].e = e, fruit_mv[k].ns = plat_now_ns(); return; }
            if (!fruit_mv[k].on && free_k < 0) free_k = k;
        }
        if (free_k >= 0) fruit_mv[free_k].e = e, fruit_mv[free_k].on = true, fruit_mv[free_k].ns = plat_now_ns();
        return;
    }
    for (int k = 0; k < 8; k++)
        if (!fruit_rx[k].on) {
            fruit_rx[k].e = e, fruit_rx[k].on = true;
            return;
        }
}
struct FruitFind { uint32_t hash; uint64_t a; char name[32]; };
static void fruit_find_one(Cpu *c, uint64_t a, const char *name, void *ctx) {
    struct FruitFind *f = ctx;
    if (f->a || LD8(a + PROC_STATE) == 3 || actor_hash(c, a) != f->hash) return;
    f->a = a;
    snprintf(f->name, sizeof f->name, "%s", name);
}
static void fruit_rx_one(Cpu *c, const CoopFruit *e) {
    struct FruitLive *l = fruit_live_find(e->hash);
    uint64_t a = l ? l->actor : 0;
    if (l && !fruit_alive(l)) a = 0;
    char name[32] = "";
    if (!a) {
        struct FruitFind f = {e->hash, 0, ""};
        walk_actors(c, fruit_name, fruit_find_one, &f);
        a = f.a;
        snprintf(name, sizeof name, "%s", f.name);
    }
    if (e->kind == COOP_FRUIT_LIVE) {  // (FRUITZONE: theirs still lies there)
        if (!l) fruit_far_put(e);  // (we hold it too: REST / MOVE keep them together; else fruit_tick puts ours there)
        return;
    }
    if (e->kind == COOP_FRUIT_TAKEN && !enemyloot_on()) {  // (each player has a share: not one world)
        LOG("[coop] fruit: %u picked up in the other game: ours stays (SAVAGEWIND_COOP_ONEWORLD=1: one)\n", e->hash);
        return;
    }
    if (e->kind == COOP_FRUIT_TAKEN) {
        fruit_far_put(e);  // (gone for good: a LIVE in flight does not bring it back)
        if (l) l->actor = 0;
        if (!a) {
            LOG("[coop] fruit: %u picked up in the other game: not loaded here (remembered)\n", e->hash);
            return;
        }
        bool ok = despawn_now(c, a, ACTOR_DELETE_REASON);
        LOG("[coop] fruit: %u picked up in the other game: ours at %.1f %.1f %.1f %s\n", e->hash, LDF32(a + ACTOR_MTX + 12),
            LDF32(a + ACTOR_MTX + 28), LDF32(a + ACTOR_MTX + 44), ok ? "deleted" : "NOT deleted");
        return;
    }
    if (!a || LD8(a + PROC_STATE) != 1) {  // (not loaded, or still asleep on its branch: hidden or dropping next scan)
        if (!a) {
            fruit_far_put(e);
            LOG("[coop] fruit: %u rests in the other game: not loaded here (remembered)\n", e->hash);
            return;
        }
    }
    if (!l) l = fruit_live_add(a, e->hash, name[0] ? name : "Item_Fruit_A", false);
    if (!l) return;
    if (l->ours) {
        if (coop_net_is_host()) return;  // (both dropped it: the host's pose wins)
        l->ours = false;
    }
    memcpy(l->want, e->pos, 12), memcpy(l->want_rot, e->rot, 16), l->has_want = true;
}
// (gate.inc, the partner's "taken" flag of a placed item with our actor loaded; the flag is already set) true: a
// tree's fruit, dropped here too.
static bool fruit_flag_rx(Cpu *c, uint64_t a, const char *flag) {
    if (!fruitfall_on() || strncmp(flag, "MainField_Item_Fruit_", 21) || !fruit_on_tree(c, a)) return false;
    int st = LD8(a + PROC_STATE);
    uint32_t h = actor_hash(c, a);
    bool q = fruit_queue(c, a, h);
    char name[32];  // (the actor's name: the flag's middle, fk3: with its "_<HashId>" the pouch never matched)
    snprintf(name, sizeof name, "%s", flag + 10);
    char *cut = strrchr(name, '_');
    if (cut) *cut = 0;
    fruit_live_add(a, h, name, false);
    LOG("[coop] fruit: %s dropped in the other game: ours at %.1f %.1f %.1f (proc state %d)%s\n", flag,
        LDF32(a + ACTOR_MTX + 12), LDF32(a + ACTOR_MTX + 28), LDF32(a + ACTOR_MTX + 44), st,
        q ? ": drops here too" : ": queue full, left");
    return true;
}
// (enemies_frame.inc world_flags) A tree's fruit's flag turned on in our game (it dropped): sent at once. true:
// handled here; a placed one on the ground (taken) goes the usual way.
static bool fruit_flag_send(const char *flag, uint32_t hashid, const float *me) {
    if (!fruitfall_on() || strncmp(flag, "MainField_Item_Fruit_", 21)) return false;
    int k = 0;
    while (k < fruit_hang_n && fruit_hang[k].hash != hashid) k++;
    if (k == fruit_hang_n) return false;
    struct FruitFar *f = fruit_far_find(hashid);
    uint64_t fa = fruit_hang[k].actor;
    if (f && in_guest(fa) && LD8(fa + PROC_STATE) != 3) {  // (it fell in the other game first, while away from us)
        fruit_far_apply(NULL, f, fa, fruit_hang[k].name, "dropped here");
        return true;
    }
    EvWorld w;
    memset(&w, 0, sizeof w);
    memcpy(w.pos, me, 12);
    w.hashid = hashid;
    char area[96];
    w.area = local_area(area, sizeof area);
    snprintf(w.flag, sizeof w.flag, "%s", flag);
    session_flag_record(w.flag, w.hashid, w.area);
    bool ok = coop_net_send_event(EV_WORLD, &w, sizeof w);
    uint64_t a = fruit_hang[k].actor;
    if (in_guest(a) && LD8(a + PROC_STATE) != 3) fruit_live_add(a, hashid, fruit_hang[k].name, true);
    LOG("[coop] fruit: %s dropped here: sent at once%s\n", flag, ok ? "" : " (NOT sent: no peer or queue full)");
    return true;
}
struct FruitNear { float x, z, r; int n; };
static void fruit_near_fell(Cpu *c, uint64_t a, const char *name, void *ctx) {
    struct FruitNear *f = ctx;
    float dx = LDF32(a + ACTOR_MTX + 12) - f->x, dz = LDF32(a + ACTOR_MTX + 44) - f->z;
    if (dx * dx + dz * dz > f->r * f->r || LD8(a + PROC_STATE) != 0) return;  // (awake: its tree drops it)
    uint32_t h = actor_hash(c, a);
    char flag[96];
    snprintf(flag, sizeof flag, "MainField_%s_%u", name, h);
    if (!h || gdt_get_bool(flag) != 0) return;  // (no such flag, or already on: dropped or taken, hidden)
    applied[applied_next].crc = crc_of(flag), applied[applied_next].at_ns = plat_now_ns();  // (not sent back)
    applied_next = (applied_next + 1) % 64;
    gdt_set_bool(c, flag, true);
    if (fruit_queue(c, a, h)) f->n++;
    fruit_live_add(a, h, name, false);
    LOG("[coop] fruit: %s on the tree the other player just cut here: flag on, drops next scan\n", flag);
}
// (tree_fell, the partner's cut) the tree's own asleep apples drop with it.
static void fruit_tree_fell(Cpu *c, float x, float z, const char *tree) {
    if (!fruitfall_on()) return;
    struct FruitNear f = {x, z, fruit_own_m(tree), 0};
    walk_actors(c, fruit_name, fruit_near_fell, &f);
}
static void fruit_live_tick(Cpu *c, uint64_t now) {
    for (int k = 0; k < FRUIT_FAR; k++) {  // (our own far entries: kept while we stay near, LIVE sent for them)
        struct FruitFar *f = &fruit_far[k];
        if (!f->hash || !f->self) continue;
        if (dist3(f->pos, tree_me) >= FRUIT_SELF_M) {
            LOG("[coop] fruit: %u (kept where it lay): our Link left it: forgotten\n", f->hash);
            f->hash = 0;
            continue;
        }
        f->ns = now;
        if (now - f->live_ns >= FRUIT_LIVE_NS) fruit_send(f->hash, COOP_FRUIT_LIVE, f->pos, f->rot), f->live_ns = now;
    }
    for (int k = 0; k < FRUIT_LIVE; k++) {
        struct FruitLive *e = &fruit_live[k];
        if (!e->actor) continue;
        uint64_t a = e->actor;
        if (!fruit_alive(e)) {
            int32_t n = pouch_count_of(e->name);
            bool took = !reload_guard() && n > e->pouch && dist3(e->last, tree_me) < FRUIT_TAKE_M;  // (a load's pouch: the save's)
            if (took) {
                // (one world only, SAVAGEWIND_COOP_ONEWORLD=1: whoever picks it up first has it; without it each
                // player has a share - only this game's is gone)
                if (enemyloot_on()) fruit_send(e->hash, COOP_FRUIT_TAKEN, NULL, NULL);
                else LOG("[coop] fruit: %u picked up here: our share (the others keep theirs)\n", e->hash);
                CoopFruit t = {0};
                t.hash = e->hash, t.kind = COOP_FRUIT_TAKEN;
                fruit_far_put(&t);  // (a partner's LIVE in flight does not bring it back here)
            }
            // (sims fb9/fd2/fp1 2026-12-09: a fallen fruit lying 10 m from our Link went by itself - the game deleted
            // its actor, its flag on - and was made again hidden on its branch, at once or not at all; with none of
            // the others' games holding it then, it stayed hidden here and was lost for them too.) One that lay still
            // here while our Link is within FRUIT_SELF_M (it lies on to 78 m): kept as our own far entry at its last
            // pose, LIVE sent for it while we stay near; put back there when the game makes it again.
            // (sim fd4: a durian put back was deleted again twice, then lay: the chain goes on FRUIT_SELF_KEEPS times)
            bool self = !took && (e->live_ns || e->kept) && e->kept < FRUIT_SELF_KEEPS && fruitzone_on() &&
                        dist3(e->last, tree_me) < FRUIT_SELF_M;
            if (self) {
                CoopFruit t = {0};
                t.hash = e->hash, t.kind = COOP_FRUIT_REST;
                memcpy(t.pos, e->last, 12), memcpy(t.rot, e->live_rot, 16);
                fruit_far_put(&t);
                struct FruitFar *f = fruit_far_find(e->hash);
                if (f) f->self = true, f->live_ns = 0, f->kept = e->kept + 1;
            }
            LOG("[coop] fruit: %s %u %s\n", e->name, e->hash,
                took   ? "picked up here: gone in the other game too"
                : self ? "gone here by itself with our Link near: kept where it lay, until the game makes it again"
                       : "gone here by itself: forgotten");
            e->actor = 0;
            continue;
        }
        int32_t n = pouch_count_of(e->name);  // (fk3: the pouch can count it a few frames before its actor goes,
        if (n < e->pouch) e->pouch = n;       //  and others of its name come in too: only a drop lowers the mark)
        if (LD8(a + PROC_STATE) != 1) continue;  // (asleep: not dropped yet)
        float p[3] = {LDF32(a + ACTOR_MTX + 12), LDF32(a + ACTOR_MTX + 28), LDF32(a + ACTOR_MTX + 44)};
        if (dist3(p, e->last) > FRUIT_STILL_M) memcpy(e->last, p, 12), e->still_ns = now;
        if (now - e->still_ns >= FRUIT_REST_NS && (e->ours ? e->rest_sent : !e->has_want) &&
            now - e->live_ns >= FRUIT_LIVE_NS && fruitzone_on()) {  // (FRUITZONE: it lies here, still ours to keep for all)
            float q[4];
            mtx_quat((const float *)(uintptr_t)(a + ACTOR_MTX), q);
            fruit_send(e->hash, COOP_FRUIT_LIVE, p, q);
            e->live_ns = now, memcpy(e->live_rot, q, 16);
        }
        bool far_now = !e->ours && e->has_want && e->far;  // (FRUITFAR: at once)
        if (!far_now && now - e->still_ns < FRUIT_REST_NS) continue;
        if (e->ours && (!e->rest_sent || dist3(p, e->sent) > FRUIT_FIX_M)) {
            float q[4];
            mtx_quat((const float *)(uintptr_t)(a + ACTOR_MTX), q);
            fruit_send(e->hash, COOP_FRUIT_REST, p, q);
            memcpy(e->sent, p, 12), e->rest_sent = true;
            LOG("[coop] fruit: %s %u rests here at %.2f %.2f %.2f: sent\n", e->name, e->hash, p[0], p[1], p[2]);
        } else if (!e->ours && e->has_want) {
            // (fk6, 30 m: put there while ours had just woken on its branch, still; then it fell and rolled 2-3 m
            // away) only once ours fell (under its branch spot) and lay still, or 5 s on.
            uint64_t mo = LD64(a + ACTOR_MAPOBJ);
            if (!far_now && in_guest(mo) && p[1] > LDF32(mo + 0x60) - 1.0f && now - e->add_ns < 5000000000ull) continue;
            e->has_want = e->far = false;
            float d = dist3(p, e->want);
            if (d <= FRUIT_FIX_M) continue;
            float m[12];
            static const float zero[3] = {0, 0, 0};
            quat_mtx(e->want_rot, e->want, m);
            uint64_t rb = actor_rb(a);
            if (rb) {
                rb_set_transform(c, rb, m);
                rb_set_linvel(c, rb, zero);
            } else {
                memcpy((void *)(uintptr_t)(a + ACTOR_MTX), m, sizeof m);
            }
            memcpy(e->last, e->want, 12), e->still_ns = now;
            LOG("[coop] fruit: %s %u put where it rests in the other game: %.2f %.2f %.2f (ours was %.2f m away%s)\n",
                e->name, e->hash, e->want[0], e->want[1], e->want[2], d, rb ? "" : ", no body");
        }
    }
}
// (FRUITMOVE) Every frame: the owner sends its falling fruits; the others steer theirs along.
static uint64_t fruit_body(struct FruitLive *e, uint64_t now) {
    if (e->rb && in_guest(e->rb) && LD64(e->rb + 0x78) == e->body) return e->rb;
    e->rb = 0;
    objects_fast_only = true;  // (the slow body search at most twice a second)
    uint64_t rb = actor_rb(e->actor);
    objects_fast_only = false;
    if (!rb && now - e->rb_try_ns >= 500000000ull) e->rb_try_ns = now, rb = actor_rb(e->actor);
    if (rb) e->rb = rb, e->body = LD64(rb + 0x78);
    return rb;
}
static void fruit_move_frame(Cpu *c) {
    if (!fruitone_on() || !fruitfall_on()) return;
    static unsigned fr;
    bool send = ++fr % FRUIT_MOVE_FRAMES == 0;
    uint64_t now = plat_now_ns();
    for (int k = 0; k < 16; k++) {  // (samples to their entries; one not listed yet waits for its flag)
        if (!fruit_mv[k].on) continue;
        struct FruitLive *l = fruit_live_find(fruit_mv[k].e.hash);
        if (!l) {
            if (now - fruit_mv[k].ns > 2000000000ull) fruit_mv[k].on = false;  // (not loaded here)
            continue;
        }
        fruit_mv[k].on = false;
        if (l->ours) {
            if (coop_net_is_host()) continue;  // (both dropped it: the host's fall wins)
            l->ours = false;
        }
        const CoopFruit *m = &fruit_mv[k].e;
        memcpy(l->mv_pos, m->pos, 12), memcpy(l->mv_rot, m->rot, 16), memcpy(l->mv_vel, m->vel, 12);
        memcpy(l->mv_ang, m->ang, 12), l->mv_has = true;
    }
    for (int k = 0; k < FRUIT_LIVE; k++) {
        struct FruitLive *e = &fruit_live[k];
        uint64_t a = e->actor;
        if (!a || !fruit_alive(e) || LD8(a + PROC_STATE) != 1) continue;  // (gone: fruit_live_tick; asleep: not dropped)
        if (e->ours) {
            if (!send || e->rest_sent || now - e->add_ns > FRUIT_MOVE_NS) continue;
            uint64_t rb = fruit_body(e, now);
            float v[3], w[3], q[4];
            if (!rb || !rb_get_linvel(c, rb, v) || !rb_get_angvel(c, rb, w)) continue;
            float p[3] = {LDF32(a + ACTOR_MTX + 12), LDF32(a + ACTOR_MTX + 28), LDF32(a + ACTOR_MTX + 44)};
            mtx_quat((const float *)(uintptr_t)(a + ACTOR_MTX), q);
            fruit_send_move(e->hash, p, q, v, w);
            continue;
        }
        if (!e->mv_has) continue;
        uint64_t mo = LD64(a + ACTOR_MAPOBJ);  // (woken but still on its branch spot: let it drop first)
        float p[3] = {LDF32(a + ACTOR_MTX + 12), LDF32(a + ACTOR_MTX + 28), LDF32(a + ACTOR_MTX + 44)};
        if (in_guest(mo) && fabsf(p[1] - LDF32(mo + 0x60)) < 0.02f && now - e->add_ns < 1000000000ull) continue;
        uint64_t rb = fruit_body(e, now);
        if (!rb) continue;
        e->mv_has = false;
        float gap[3] = {e->mv_pos[0] - p[0], e->mv_pos[1] - p[1], e->mv_pos[2] - p[2]};
        float d = sqrtf(gap[0] * gap[0] + gap[1] * gap[1] + gap[2] * gap[2]);
        if (d > FRUIT_SNAP_M) {
            float m[12];
            quat_mtx(e->mv_rot, e->mv_pos, m);
            rb_set_transform(c, rb, m);
            rb_set_linvel(c, rb, e->mv_vel);
        } else {
            float s = d / FRUIT_PULL_S > FRUIT_PULL_MAX ? FRUIT_PULL_MAX / d : 1.0f / FRUIT_PULL_S;
            float v[3] = {e->mv_vel[0] + gap[0] * s, e->mv_vel[1] + gap[1] * s, e->mv_vel[2] + gap[2] * s};
            rb_set_linvel(c, rb, v);
        }
        rb_set_angvel(c, rb, e->mv_ang);
        memcpy(e->last, p, 12), e->still_ns = now;  // (moving: no rest yet)
        if (!e->mv_n++)
            LOG("[coop] fruit: %s %u follows its fall in the other game (gap %.2f m%s)\n", e->name, e->hash, d,
                d > FRUIT_SNAP_M ? ": put there" : "");
    }
}
static uint64_t fruit_hang_ns;
static void fruit_tick(Cpu *c, uint64_t now) {
    for (int k = 0; k < 8; k++) {
        if (!fruit_pend[k].actor) continue;
        // (fh1 T4, 30 m: woken in the scan of the frame its flag was set, the apple woke on its branch and hung: the
        // flag reads on from the next frame) one scan later.
        if (!fruit_pend[k].ready) { fruit_pend[k].ready = true; continue; }
        uint64_t a = fruit_pend[k].actor;
        fruit_pend[k].actor = 0;
        if (!in_guest(a) || actor_hash(c, a) != fruit_pend[k].hash || LD8(a + PROC_STATE) == 3) continue;
        fruit_call(c, A_PROC_ENTER_CALC, a);
    }
    if (!fruitfall_on()) return;
    if (now - fruit_hang_ns >= FRUIT_HANG_NS) {
        fruit_hang_ns = now, fruit_hang_n = 0;
        walk_actors(c, fruit_name, fruit_hang_one, NULL);
        for (int k = 0; k < FRUIT_FAR; k++) {  // (FRUITFAR: picked up there, dropped here: world_flags left it to us)
            struct FruitFar *f = &fruit_far[k];
            uint64_t a = f->gone_a;
            f->gone_a = 0;
            if (f->hash && a && in_guest(a) && LD8(a + PROC_STATE) != 3 && actor_hash(c, a) == f->hash)
                fruit_far_apply(c, f, a, "", "dropped here");
        }
        for (int k = 0; k < fruit_hang_n; k++) {  // (FRUITFAR: one that loaded already dropped here)
            uint64_t a = fruit_hang[k].actor;
            struct FruitFar *f = fruit_far_find(fruit_hang[k].hash);
            if (!f || fruit_live_find(f->hash) || LD8(a + PROC_STATE) == 3) continue;
            char flag[80];
            snprintf(flag, sizeof flag, "MainField_%s_%u", fruit_hang[k].name, f->hash);
            int st = LD8(a + PROC_STATE), fl = gdt_get_bool(flag);
            if (fl < 0) continue;
            // (user's split test 2026-12-09: the apple tree felled by P2 with P1 176 m off - its "taken" flag was not
            // set there (gate: "not here"); P1 came in, the game made the apples on their branches, flag off, over the
            // felled tree: they floated until P1 was ~10 m off) It fell (or was picked up) in another game while we
            // were away: its flag here too, then woken and put there (the flag reads on from the next frame, the wake
            // waits a scan: fruit_queue). A fallback: the share sets it before ours is made (gate.inc); set after, the
            // game deleted some a minute later (sims fb8/fb9).
            if (fl == 0) {
                gdt_set_bool(c, flag, true);
                LOG("[coop] fruit: %s made here on its branch, flag off: it %s in another game, flag set\n", flag,
                    f->kind == COOP_FRUIT_TAKEN ? "was picked up" : "lies");
            }
            if (f->kind == COOP_FRUIT_TAKEN && st != 1 && fl == 1) continue;  // (hidden on its branch: stays so)
            if (f->kind != COOP_FRUIT_TAKEN && st == 0) fruit_queue(c, a, f->hash);
            fruit_far_apply(c, f, a, fruit_hang[k].name, "loaded here already dropped");
        }
    }
    for (int k = 0; k < 8; k++)
        if (fruit_rx[k].on) {
            fruit_rx[k].on = false;
            fruit_rx_one(c, &fruit_rx[k].e);
        }
    fruit_live_tick(c, now);
}
// A load freed our world's actors: those noted for the next scan are dropped without a read (the watched ones: fruit_alive).
static void fruit_drop_actors(void) {
    for (int k = 0; k < FRUIT_FAR; k++) fruit_far[k].gone_a = 0;
    memset(fruit_pend, 0, sizeof fruit_pend);
    fruit_hang_n = 0, fruit_hang_ns = 0;
}
static void fruit_moon(void) { memset(fruit_far, 0, sizeof fruit_far); }
static void fruit_reset(void) {
    memset(fruit_pend, 0, sizeof fruit_pend), memset(fruit_live, 0, sizeof fruit_live), memset(fruit_rx, 0, sizeof fruit_rx);
    memset(fruit_mv, 0, sizeof fruit_mv), memset(fruit_far, 0, sizeof fruit_far);
    fruit_hang_n = 0, fruit_hang_ns = 0;
    memset(fruit_kind, 0, sizeof fruit_kind);
}

// TREELINK (#117, CometAzur 2026-12-13: two guest crashes on 0.6.3.1 near Hateno, "read at 0x694", same backtrace)
// When a tree is cut its AI (calc 0x7000950a60, tree AI vtable +0x100) asks for a stump and a trunk: two creation
// requests whose pointers sit in the cut object (ai +0x38) at +0x18 (stump) and +0x28 (trunk). Once a request is done
// (state 2) the cut step 0x700116535c takes the actor from it (0x7001516b74 -> 0x7001516abc: the request's owner +8
// must be that slot, the actor at +0x10 must not be dying) and checks its class, and on any failure it goes on with a
// null actor (stump: 0x700152674c reads +0x694 -> the crash; trunk: +0x190). With co-op making and deleting stumps
// and trunks, such a request can end up with no usable actor. The tree AI's calc is called through its vtable, so it is
// wrapped: a finished request whose actor the cut step would not get is dropped from its slot first, and the game then
// goes on as if that piece had not been asked for (no stump or no trunk) instead of crashing.
// SAVAGEWIND_COOP_TREELINK=0: as before.
#define A_TREE_AI_CALC 0x7000950a60ull
#define TREE_CUT_VT 0x7001d23f68ull
#define A_STUMP_CLASS 0x700056b6d0ull  // (the class the cut step wants; returns its type info)
static GuestFn tree_ai_calc_orig;
static int treelink_c = -1;
static bool treelink_bad(Cpu *c, uint64_t slot, const char **why) {
    uint64_t req = LD64(slot);
    if (!req) return false;
    if (!in_guest(req + 0x18)) return *why = "request not in memory", true;
    if (LD32(req) != 2) return false;  // (not finished: the cut step skips it)
    uint64_t p = LD64(req + 0x10);
    if (LD64(req + 8) != slot) return *why = "request belongs to another slot", true;
    if (!p) return *why = "no actor", true;
    if (!in_guest(p + 0x180)) return *why = "actor not in memory", true;
    if (LD8(p + PROC_STATE) == 3 || (int32_t)LD32(p + 0x178) < 0) return *why = "actor being deleted", true;
    uint64_t fn = LD64(LD64(p) + 0x10);
    if (fn < 0x7000000000ull || fn >= 0x7003000000ull) return *why = "actor has no class table", true;
    Cpu saved = *c;
    guest_call(c, A_STUMP_CLASS);
    uint64_t type = c->x[0];
    c->x[0] = p, c->x[1] = type;
    guest_call(c, fn);
    bool ok = c->x[0] & 1;
    *c = saved;
    if (!ok) return *why = "actor of another kind", true;
    return false;
}
// (dev, the forced test: probe_treelink.sh) SAVAGEWIND_COOP_TREELINK_BREAK=1: the first finished stump request of a cut
// tree gets its owner slot cleared, as a request gone bad would look; with TREELINK=0 the guard is skipped, else it runs.
static int treelink_break = -1, treelink_guard = 1;
static void tree_ai_calc_hook(Cpu *c) {
    uint64_t ai = c->x[0];
    uint64_t cut = in_guest(ai + 0x40) ? LD64(ai + 0x38) : 0;
    // (only a cut object at the step that takes them: both asked for (+0x10 bits 0x30), not yet taken (0xc0))
    bool step = in_guest(cut + 0x50) && LD64(cut) == TREE_CUT_VT && (LD16(cut + 0x10) & 0x30) == 0x30 &&
                !(LD16(cut + 0x10) & 0xc0);
    if (treelink_break == 1 && step) {
        uint64_t req = LD64(cut + 0x18);
        if (in_guest(req + 0x18) && LD32(req) == 2 && LD64(req + 8) == cut + 0x18) {
            ST64(req + 8, 0);
            treelink_break = 0;
            LOG("[coop] treelink: (dev) stump request %llx of cut object %llx broken (owner slot cleared)\n",
                (unsigned long long)req, (unsigned long long)cut);
        }
    }
    if (treelink_guard && step) {
        for (int k = 0; k < 2; k++) {
            uint64_t slot = cut + (k ? 0x28 : 0x18);
            const char *why = NULL;
            if (!treelink_bad(c, slot, &why)) continue;
            ST64(slot, 0);
            uint64_t a = LD64(cut + 0x38);
            LOG("[coop] treelink: tree %u: its %s request dropped (%s): no %s, no crash\n",
                in_guest(a + 0x400) ? actor_hash(c, a) : 0u, k ? "trunk" : "stump", why, k ? "trunk" : "stump");
        }
    }
    tree_ai_calc_orig(c);
}
static void treelink_hooks_init(void) {
    const char *br = sw_text(TREELINK_BREAK);
    treelink_break = br && *br == '1';
    treelink_guard = sw_on_c(TREELINK, &treelink_c);
    if (!treelink_guard && !treelink_break) return;
    if (treelink_break) LOG("[coop] treelink: (dev) break armed, guard %s\n", treelink_guard ? "on" : "off");
    if ((tree_ai_calc_orig = dispatch_lookup(A_TREE_AI_CALC)))
        hle_override(A_TREE_AI_CALC, tree_ai_calc_hook, "coop tree AI calc (stump / trunk link guard)");
    LOG("[coop] treelink: tree AI hook %s\n", tree_ai_calc_orig ? "on" : "not found");
}
