// Part of runtime/coop.c (included there, same translation unit): (ENEMYLOOT) one set of enemy loot for both players.
//
// Before: a kill is shared (life totals, enemies.inc) and each game runs its own death, so each game rolled the enemy's
// drop table and both players got a horn ("everyone gets a share"). Now the side that runs the enemy (Enemy.mine)
// keeps its loot and shares it as dropped items (drops.inc: the other game makes a copy, whoever picks it up first
// gets it, the other world loses it); the other side deletes the loot its own death made.
//
// Research (a dev probe; plateau Bokoblin camps, ~10 kills solo, 2026-12-02): the drop table's items
// are NEW actors (proc id above every id at the death), with no map HashId, named Item_Enemy_00 / _01 / _40 (horn,
// fang, Chuchu jelly) and the like. They appear within 0.4 s after the body vanishes (2.0-2.4 s after life 0 for a
// Bokoblin, its ragdoll lying up to 7 m from where it died; a Chuchu vanishes at once), about 1 m from where the body
// was last. The weapons an enemy held are OLD actors (made with it) that fall when it is hit or dies: not handled
// here (each game still has its own copy of them).
//
// Rules:
//  - Roles are read at the death: we run it (mine) -> its loot is ours to share; the other side runs it -> our loot
//    of it is deleted, but only once the other game's copy of that item has come in (same name, within LOOT_MATCH_M,
//    any time). (Split test 5, 2026-12-02: each game rolls its own drop table - the host's Bokoblin dropped 2 items,
//    the guest's 3 - and the extra one stayed in one world.) With no copy after we stood within DROP_MAKE_M of it for
//    LOOT_NEAR_WAIT_NS (the copy is made there by then: drops.inc FARDROP), the other game had no such item or it was
//    taken there: ours is deleted. Far from it, it waits (LOOT_KEEP_NS at most, then kept). A role that changed within
//    LOOT_ROLE_NS before the death (split-screen test 2026-12-02: the guest, paused by a tutorial box, saw a hand-over
//    just before the death, kept its loot and got the host's copy as well) is decided by the host: it shares, the
//    guest waits for the copy.
//  - Loot = a new actor (id above the death's), HashId 0, a name drops.inc can share (drop_name_ok), not a drop it
//    already tracks (the partner's copies), within LOOT_NEAR_M of the body's last position, until LOOT_AFTER_NS after
//    the body vanished.
//  - Two players only: with more, a deleted share could reach none of them (drops are sent to the partner).
//  - (split-screen test 2026-12-02: the weapon a Bokoblin held lay in both games and both players could pick it up)
//    An enemy's own weapons: a Weapon_* whose proc id follows the enemy's (made with it: id + 1..LOOT_GEAR_IDS in
//    every lootprobe kill: enemy 1790 -> bow 1794, 1793 -> sword 1796 + shield 1797), HashId 0, within LOOT_WEAPON_M
//    of its body (knocked out of its hand before the death too), not on our Link's bones, once it has lain still for
//    LOOT_REST_NS. Same rules.
//  - (sims 2026-12-05, either player killing a camp) A weapon an enemy took off a stand or a log is a placed one (map
//    HashId) and one WEAPONSYNC gave a following copy is not made with the enemy: neither counted, so the killer's
//    world kept the stand's sword and shield where the enemy fell, unshared, and the other world kept its copy's
//    shield too. So the weapons in its slots 0-1 at the death count as its own weapons as well, placed or not.
//  - Ghost deaths (split test 3, 2026-12-02): an enemy already dead here can be attached again at life 1 and killed
//    again by the damage totals ("attached: life 1/13, own damage 13"); that instance brought new weapons (durability
//    0) at its spawn point and its drop table again, in both games. One death per enemy per load: the loot of a second
//    death is deleted here, not shared.
//  - The windows run on game time: a game paused in a menu (split test 3: player 2 in the pouch) let them run out.
//  - Breakables (objects.inc: a pot / barrel / crate broken here and sent, or broken here by the other player's
//    event): the side that broke it shares, the other side's own break loot waits for the copies (loot_break). Loot
//    = new actors (above the proc ids of LOOT_WM_AGO s before) within LOOT_NEAR_M of it.
//  - Arrow bundles are shared too (drops.inc counts them as the pouch's NormalArrow).
// Limits: Stal bodies (each game's own, STALBODY); a weapon knocked farther than LOOT_WEAPON_M; loot the partner is
// farther than DROP_SHARE_M from is sent when they come closer; other names drops.inc cannot share (rupees, elemental
// arrows) stay each game's own and are logged ("not shareable").
// SAVAGEWIND_COOP_ONEWORLD=1 turns it on (off by default: every player in the room must use the same setting). The
// same switch keeps a chest's / placed item's contents with whoever took them (gate.inc, world_item_kept).
#define LOOT_WATCH 16
#define LOOT_NEAR_M 3.0f
#define LOOT_AFTER_NS 4000000000ull     // after the body vanished / the break
#define LOOT_WEAPON_M 15.0f
#define LOOT_GEAR_IDS 12u
#define LOOT_REST_NS 500000000ull
#define LOOT_WM_AGO 3                   // breakables: new = above the ids of this many 1 s samples ago
#define LOOT_CANDS 32
#define LOOT_MAX_NS 20000000000ull      // a body that never vanishes: given up
#define LOOT_ROLE_NS 1500000000ull
#define LOOT_MATCH_M 15.0f              // our item and the other game's copy (each game's body falls its own way)
#define LOOT_NEAR_WAIT_NS 6000000000ull  // our item, with us near it, waits this long for the copy, then goes
#define LOOT_KEEP_NS 300000000000ull     // ... and with us far from it, this long, then stays
#define LOOT_OWN 32
static bool enemyloot_on(void) {
    static int on = -1;
    if (on < 0) on = getenv("SAVAGEWIND_COOP_ONEWORLD") && !strcmp(getenv("SAVAGEWIND_COOP_ONEWORLD"), "1");
    return on;
}
// The table entries' roles as seen last frame (by HashId / co-op id): when "not mine" began.
static struct { uint32_t hash; uint64_t actor; uint32_t id; bool mine, dead, ghost_armed; uint64_t role_ns; int32_t life; } loot_role[ENEMY_TABLE];
static int loot_role_n;
// A death being watched for its loot.
static struct LootWatch {
    uint64_t actor, dead_ns, gone_ns;  // (actor 0: a break, no body to follow)
    uint32_t id, id_max, hash;
    bool used, weapons;  // weapons: an enemy's death, its own weapons count too
    bool ghost;          // a second death of the same enemy: its loot is deleted here
    uint64_t gear[2];    // the weapons in its slots 0-1 at the death (enemyweapon.inc), with their proc ids
    uint32_t gear_id[2];
    bool share;  // true: we run it, its loot is shared; false: deleted here once the other game's copy is in
    float pos[3];
    int found;
    char name[48];
} loot_watch[LOOT_WATCH];
// Our loot of an enemy the other game runs, waiting for that game's copy of it.
static struct LootOwn { uint64_t actor, found_ns, near_ns; uint32_t id; float pos[3]; char name[COOP_DROP_NAME], foe[48]; } loot_own[LOOT_OWN];
static int loot_own_n;
static uint32_t loot_claimed[64];  // copies (drop ids) that already stood in for one of our items
static int loot_claimed_next;
// Weapons near a death, until they lie still.
static struct { uint64_t a, seen_ns, still_ns; uint32_t id; float pos[3]; } loot_cand[LOOT_CANDS];
static struct { uint64_t a; uint32_t id; } loot_unshare[32];  // logged once as "not shareable"
static unsigned loot_unshare_next;

static uint64_t ew_weapon(uint64_t a, int k, char *name, size_t cap);  // (enemyweapon.inc)
static uint64_t loot_t;  // game time (ns): stands still while the game is paused
static bool loot_shareable(const char *n) { return drop_name_ok(n) || drop_arrow_name(n); }
static bool loot_want(const char *n) {
    return loot_shareable(n) || !strncmp(n, "Obj_Arrow", 9) || strstr(n, "Rupee") || !strcmp(n, "NormalArrow");
}
// Whether a weapon lies still (moved less than 5 cm since LOOT_REST_NS).
static bool loot_resting(uint64_t a, uint32_t id, const float p[3], uint64_t now) {
    int k = -1, old = 0;
    for (int i = 0; i < LOOT_CANDS; i++) {
        if (loot_cand[i].a == a && loot_cand[i].id == id) { k = i; break; }
        if (loot_cand[i].seen_ns < loot_cand[old].seen_ns) old = i;
    }
    if (k < 0) {
        k = old;
        loot_cand[k].a = a, loot_cand[k].id = id, loot_cand[k].still_ns = now;
        memcpy(loot_cand[k].pos, p, 12);
    }
    loot_cand[k].seen_ns = now;
    if (dist3(loot_cand[k].pos, p) > 0.05f) loot_cand[k].still_ns = now, memcpy(loot_cand[k].pos, p, 12);
    return now - loot_cand[k].still_ns >= LOOT_REST_NS;
}

static bool loot_body_alive(const struct LootWatch *w) {
    uint64_t u = in_guest(w->actor) ? LD64(w->actor + PROC_UNIT) : 0;
    return in_guest(u) && LD32(u + UNIT_ID) == w->id && LD64(u + UNIT_ACTOR) == w->actor && LD8(w->actor + PROC_STATE) != 3;
}

struct LootFind { Cpu *c; uint64_t now; };
static void loot_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    struct LootFind *f = ctx;
    uint32_t id = LD32(a + PROC_ID);
    if (drop_by_actor(a) || a == local_held()) return;  // (the partner's copies; anything our Link holds)
    for (int i = 0; i < loot_own_n; i++)
        if (loot_own[i].actor == a && loot_own[i].id == id) return;
    // (split test 4: a ghost watch deleted an Animal_Insect_Q by the body) Insects / animals are never a drop here:
    // the wild ones near a body are fauna.inc's.
    if (!strncmp(name, "Animal_", 7)) return;
    bool weapon = !strncmp(name, "Weapon_", 7);
    for (int k = 0; k < LOOT_WATCH; k++) {
        struct LootWatch *w = &loot_watch[k];
        if (!w->used) continue;
        bool held = weapon && w->weapons &&
                    ((a == w->gear[0] && id == w->gear_id[0]) || (a == w->gear[1] && id == w->gear_id[1]));
        bool as_weapon = held || (weapon && w->weapons && id > w->id && id - w->id <= LOOT_GEAR_IDS);
        if (!as_weapon && id <= w->id_max) continue;
        float p[3];
        if (actor_dist(a, w->pos, p) > (as_weapon ? LOOT_WEAPON_M : LOOT_NEAR_M) || (!held && actor_hash(c, a))) continue;
        if (!loot_shareable(name) && !w->ghost) {
            bool said = false;
            for (int i = 0; i < 32; i++) said |= loot_unshare[i].a == a && loot_unshare[i].id == id;
            if (!said) {
                loot_unshare[loot_unshare_next % 32].a = a, loot_unshare[loot_unshare_next++ % 32].id = id;
                LOG("[coop] enemyloot: %s %u dropped %s: not shareable, each game keeps its own\n", w->name, w->hash, name);
            }
            return;
        }
        if (as_weapon) {
            if (drop_bone_dist(p) < GEAR_NEAR_M) return;  // (on our Link)
            if (!loot_resting(a, id, p, loot_t)) return;  // (still falling: next frame)
        }
        w->found++;
        if (w->ghost) {
            bool del = despawn_now(c, a, ACTOR_DELETE_REASON);
            LOG("[coop] enemyloot: %s %u (already gone in the other game) dropped %s here: %s\n", w->name, w->hash, name,
                del ? "deleted" : "could NOT be deleted");
        } else if (w->share) {
            struct Drop *d = drop_new(a, name, true, f->now);
            d->confirmed = true;  // (not from the pouch: nothing to confirm)
            LOG("[coop] enemyloot: %s %u dropped %s (id %08x): ours, shared with the other player\n", w->name, w->hash,
                name, d->id);
        } else if (loot_own_n < LOOT_OWN) {
            struct LootOwn *o = &loot_own[loot_own_n++];
            *o = (struct LootOwn){.actor = a, .id = id, .found_ns = loot_t};
            drop_read_pos(a, o->pos);
            snprintf(o->name, sizeof o->name, "%s", name);
            snprintf(o->foe, sizeof o->foe, "%s", w->name);
            LOG("[coop] enemyloot: %s %u dropped %s here: the other player's game runs it, waiting for its copy\n",
                w->name, w->hash, name);
        } else {
            LOG("[coop] enemyloot: %s %u dropped %s here: %d items already wait for copies, kept\n", w->name, w->hash,
                name, LOOT_OWN);
        }
        return;
    }
}

static bool loot_pair(void) {
    uint32_t others = coop_net_players(5.0);
    return others && !(others & (others - 1));
}
static struct LootWatch *loot_watch_open(const char *what, uint32_t hash, const float pos[3], bool share, uint32_t id_max,
                                         uint64_t now) {
    int k = 0;
    while (k < LOOT_WATCH && loot_watch[k].used) k++;
    if (k == LOOT_WATCH) {
        LOG("[coop] enemyloot: %s %u: %d already watched, its loot here is kept\n", what, hash, LOOT_WATCH);
        return NULL;
    }
    struct LootWatch *w = &loot_watch[k];
    *w = (struct LootWatch){.used = true, .hash = hash, .dead_ns = now, .id_max = id_max, .share = share};
    memcpy(w->pos, pos, 12);
    snprintf(w->name, sizeof w->name, "%s", what);
    LOG("[coop] enemyloot: %s %u %s (%s): watching for its loot\n", what, hash, strncmp(what, "Enemy_", 6) ? "broke" : "died",
        share ? "ours: shared" : "the other game's: ours deleted when its copy comes");
    return w;
}
// (objects.inc) A breakable broke: here and sent (share), or here by the other player's event.
static void loot_break(const char *name, uint32_t hash, const float pos[3], bool share) {
    if (!enemyloot_on() || !drops_on() || !loot_pair()) return;
    unsigned back = drop_wm_i < LOOT_WM_AGO ? drop_wm_i : LOOT_WM_AGO;
    uint32_t id_max = drop_wm_i ? drop_wm[(drop_wm_i - back) % 128] : proc_id_max();
    struct LootWatch *w = loot_watch_open(name, hash, pos, share, id_max, loot_t);
    if (w) w->gone_ns = w->dead_ns;  // (nothing to follow: the window runs from now)
}

static void enemyloot_frame(Cpu *c) {
    static uint32_t last_area;
    char area[96];
    uint32_t here = local_in_world() ? local_area(area, sizeof area) : 0;
    if (!enemyloot_on() || !drops_on() || !here || here != last_area) {  // (a load: no deaths, no loot)
        last_area = here, loot_role_n = 0, loot_own_n = 0;
        memset(loot_watch, 0, sizeof loot_watch);
        return;
    }
    bool pair = loot_pair();
    uint64_t now = plat_now_ns();
    static uint64_t last_ns;
    if (last_ns && !local_paused()) loot_t += now - last_ns < 250000000ull ? now - last_ns : 250000000ull;
    last_ns = now;
    // Roles and deaths of the shared enemies.
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        if (!e->actor || !e->unit_id || strstr(e->name, "_Bone")) continue;  // (Stal bodies: STALBODY, each game's own)
        int r = 0;
        while (r < loot_role_n && loot_role[r].hash != e->hash) r++;
        if (r == loot_role_n) {
            if (loot_role_n == ENEMY_TABLE) continue;
            loot_role_n++;
            loot_role[r].hash = e->hash, loot_role[r].actor = 0;
        }
        if (loot_role[r].actor != e->actor || loot_role[r].id != e->unit_id) {  // (a new actor: loaded again)
            loot_role[r].actor = e->actor, loot_role[r].id = e->unit_id;
            loot_role[r].mine = e->mine, loot_role[r].role_ns = now, loot_role[r].life = 1;
            loot_role[r].ghost_armed = loot_role[r].dead;  // (dead here already: a death of this actor is a ghost's)
        }
        if (loot_role[r].mine != e->mine) loot_role[r].mine = e->mine, loot_role[r].role_ns = now;
        int32_t life = (int32_t)LD32(e->actor + ENEMY_LIFE);
        bool died = life <= 0 && loot_role[r].life > 0;
        loot_role[r].life = life;
        if (!died || !pair) continue;
        if (loot_role[r].dead && !loot_role[r].ghost_armed) continue;  // (one death per actor: its life is written again)
        bool ghost = loot_role[r].ghost_armed;
        loot_role[r].dead = true, loot_role[r].ghost_armed = false;
        bool stable = now - loot_role[r].role_ns >= LOOT_ROLE_NS;
        bool share = stable ? e->mine : coop_net_is_host();
        if (!stable) LOG("[coop] enemyloot: %s %u died just after changing hands: the host shares its loot\n", e->name, e->hash);
        float at[3];
        drop_read_pos(e->actor, at);
        struct LootWatch *w = loot_watch_open(e->name, e->hash, at, ghost ? false : share, proc_id_max(), loot_t);
        if (w) w->actor = e->actor, w->id = e->unit_id, w->weapons = true, w->ghost = ghost;
        for (int k = 0; w && k < 2; k++) {
            char gn[32];
            w->gear[k] = ew_weapon(e->actor, k, gn, sizeof gn);
            w->gear_id[k] = w->gear[k] ? LD32(w->gear[k] + PROC_ID) : 0;
        }
        if (w && ghost) LOG("[coop] enemyloot: %s %u was dead here already: this death's loot is deleted\n", e->name, e->hash);
    }
    // Follow each body to where it vanishes; look for its loot there.
    bool any = false;
    for (int k = 0; k < LOOT_WATCH; k++) {
        struct LootWatch *w = &loot_watch[k];
        if (!w->used) continue;
        if (!w->gone_ns) {
            if (loot_body_alive(w)) drop_read_pos(w->actor, w->pos);
            else w->gone_ns = loot_t;
        }
        if ((w->gone_ns && loot_t - w->gone_ns > LOOT_AFTER_NS) || loot_t - w->dead_ns > LOOT_MAX_NS) {
            LOG("[coop] enemyloot: %s %u: %d loot item%s %s\n", w->name, w->hash, w->found, w->found == 1 ? "" : "s",
                w->share ? "shared" : "waiting for copies");
            w->used = false;
            continue;
        }
        any = true;
    }
    if (any) {
        struct LootFind f = {c, now};
        walk_actors(c, loot_want, loot_seen, &f);
    }
    // Our items of enemies the other game ran: deleted when that game's copy is here.
    for (int i = 0; i < loot_own_n; i++) {
        struct LootOwn *o = &loot_own[i];
        uint64_t u = in_guest(o->actor) ? LD64(o->actor + PROC_UNIT) : 0;
        bool alive = in_guest(u) && LD32(u + UNIT_ID) == o->id && LD64(u + UNIT_ACTOR) == o->actor &&
                     LD8(o->actor + PROC_STATE) != 3;
        if (alive) drop_read_pos(o->actor, o->pos);
        float me[3];
        drop_me(me);
        bool near = alive && dist3(me, o->pos) < DROP_MAKE_M;
        if (!near) o->near_ns = 0;
        else if (!o->near_ns) o->near_ns = loot_t;
        bool unmatched = near && loot_t - o->near_ns > LOOT_NEAR_WAIT_NS && loot_t - o->found_ns > LOOT_NEAR_WAIT_NS;
        const char *end = !alive ? "gone (picked up here?) before the copy came: kept"
                        : loot_t - o->found_ns > LOOT_KEEP_NS ? "no copy came in 5 min: kept" : NULL;
        for (int j = 0; !end && j < drop_n; j++) {
            struct Drop *d = &drops[j];
            if (d->ours || strcmp(d->name, o->name) || d->made_ns + 3000000000ull < o->found_ns || !drop_alive(d) ||
                dist3(d->pos, o->pos) > LOOT_MATCH_M)
                continue;
            bool used = false;
            for (int k = 0; k < 64; k++) used |= loot_claimed[k] == d->id;
            if (used) continue;
            loot_claimed[loot_claimed_next++ & 63] = d->id;
            end = despawn_now(c, o->actor, ACTOR_DELETE_REASON) ? "the copy is here: ours deleted"
                                                                : "the copy is here, ours could NOT be deleted";
        }
        if (!end && unmatched)
            end = despawn_now(c, o->actor, ACTOR_DELETE_REASON)
                      ? "no copy (the other game dropped no such item, or it was taken there): ours deleted"
                      : "no copy, and ours could NOT be deleted";
        if (!end) continue;
        LOG("[coop] enemyloot: our %s of %s: %s\n", o->name, o->foe, end);
        loot_own[i--] = loot_own[--loot_own_n];
    }
}
