// Part of runtime/coop.c (included there, same translation unit): dropped and thrown items shared between the players,
// and thrown weapons hitting the other player.
//
// ---- dropped items (2026-11-11, protocol 32; a dropped item was not seen by the partner).
// SAVAGEWIND_COOP_DROPS=0 turns it off.
// Game facts (live, Zora's Domain 2026-11-11): an item dropped from the pouch menu ("Soltar") is a NEW actor of the
// item's own name (Weapon_Sword_002, Item_Fruit_A), no map HashId, created while the menu is still open about 2 m
// from Link; the pouch loses the item only when the menu closes. A thrown weapon (R) is the SAME actor Link held
// (the equipped sword's actor flies ~6 m in 0.5 s and lies there); the pouch loses it at the throw. Picking up a
// lying weapon with empty hands keeps that actor (it goes back on Link's hand bone); otherwise it is deleted. Actor
// proc ids (+0x60) count up with every creation (107 at boot ... 816, 818, 820, 822 for later spawns). A weapon
// actor's durability is the s32 at +0xd4c (2000 for a sword given "Weapon_Sword_001:2000"; the copy made by
// spawn_now has the item's default, 2700 for Weapon_Sword_003, set by its first update: see life_want). A
// weapon picked up with something already in the hand shows the "new item" box first (the game waits for A) and
// its actor is deleted only after that box.
// How it works:
//  - Our pouch is read 4 times a second; an item whose count went down opens a "pending drop" for 3 s. A pending drop
//    looks for the actor: same name, no HashId, within DROP_NEAR_M of our Link, not on one of Link's bones, newer than
//    the actor ids seen 90 s ago (or the weapon / shield / bow actor Link held: a thrown or dropped equipped item),
//    the newest one wins. Nothing found (eaten, sold, broken, cooked): no drop.
//  - Our held melee weapon flying away from Link (> 1.2 m from his chest, > 4 m/s) is followed from that frame on
//    (thrown); it becomes a drop once the pouch confirms it left (a boomerang caught again is forgotten).
//  - A drop that came to rest (and is not on Link's body) is sent (COOP_EV_DROP) while the other player is in the
//    same area within DROP_SHARE_M; the other game makes a copy with the game's own actor creation (spawn_now).
//  - Each game watches its item (the original or the copy). Picked up = the actor is gone or on our Link's bones AND
//    the pouch has more of that name than before: COOP_EV_DROP_GONE, the other game deletes its one. So whoever
//    picks it up first gets it, and the other world loses it. The original vanishing by itself (burnt, fell, the
//    area unloaded) deletes the copy too; a copy vanishing by itself is only forgotten.
//  - The world share's pouch diff (gate.inc world_frame) must not take a pick-up of a shared drop as an acquisition
//    of ours and send it again (the echo duplication of 7fc80d0): drops_owns_gain() tells it to skip that gain.
// Limits: Two players picking up within the network delay both got it until
// the DROPRACE fix below (2026-11-12): the guest now gives its one back.
static bool drops_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(DROPS);
    return on;
}
// ---- (protocol 34; play-test 3: a drop only appeared for the other player when the dropper closed the
// inventory). Seen in the play-test logs (play-test logs 2026-11-11 21:33): a weapon dropped
// from the menu leaves the pouch only when the menu closes (Weapon_Bow_002: "left our pouch" right after "game running
// again"); its new actor already exists during the menu, ~1.5-2 m in front of Link (protocol 32 notes); a material
// ("Hold") leaves the pouch at once but its actor waits at the world origin until the menu closes, then sits in Link's
// hands (GrabPouchUpper) and is put down / thrown later (GrabPut) - that is the moment it is dropped. And every drop
// was sent only once it had lain still for 0.4 s.
// Now: (a) MENUDROP - while the game is paused (menu open), a new actor of a pouch item's name lying near our Link (or
// the weapon he held, moved off his body) is a drop at once and is sent right away (still in the air in our paused
// game: the copy falls with its own physics in the other game); the pouch confirms it when the menu closes. (b)
// DROPEARLY - every drop is sent as soon as it is off our Link, moving or not (COOP_DROP_F_MOVING), and once it comes
// to rest the same id is sent again (COOP_DROP_F_UPDATE): the other game moves its copy there if it lies elsewhere
// (more than DROP_FIX_M away). An item held in Link's hands is watched every frame, so putting it down is noticed in
// the same frame. SAVAGEWIND_COOP_MENUDROP=0 / SAVAGEWIND_COOP_DROPEARLY=0 turn (a) / (b) off (protocol 33 behaviour).
static bool menudrop_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(MENUDROP);
    return on;
}
// (102, DROPVEL; Reddit play report 2026-11-28: "thrown items should show while flying") SAVAGEWIND_COOP_DROPVEL=0: a
// moving drop is sent without its speed (the copy falls straight down where it was, as before).
static bool dropvel_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(DROPVEL);
    return on;
}
// (2026-11-28, THROWFIX) Prefer rigid body linear velocity, never send 0-vel on creation frame, poll pouch immediately
// for unconfirmed flying throws, clamp velocity, and place the copy at kick_pos when kicking it.
// SAVAGEWIND_COOP_THROWFIX=0: off (old 102 behaviour).
#define DROP_VEL_MAX 26.0f
#define DROP_VEL_ARC_MAX 24.0f  // (THROWARC: real WeaponThrow has AI air-drag/ground-braking that a spawned Drop copy lacks; 24 m/s matches its landing arc)
static bool throwfix_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(THROWFIX);
    return on;
}
// (2026-11-29, THROWARC) Tighten thrown weapon landing offset: wait until the weapon is clear of Link's arm swing
// (>= 2.2 m away, 4 samples, horizontally stable rb_get_linvel) before sending, and clamp RB speed to
// DROP_VEL_ARC_MAX (24 m/s) to match WeaponThrow's AI braking. SAVAGEWIND_COOP_THROWARC=0: off (THROWFIX behaviour).
static bool throwarc_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(THROWARC);
    return on;
}
// (2026-11-30, SMOOTH_THROW) Stop melee swings from triggering false-positive throws (require WeaponThrow AS or
// >= 2.2 m & bone_d >= 1.5 m), detect throw release on the first frame it detaches from Weapon_R, send immediately,
// send 1-2 mid-flight COOP_DROP_F_UPDATE|COOP_DROP_F_MOVING steering updates, and compensate for spawn delay in
// drop_kick. SAVAGEWIND_COOP_SMOOTH_THROW=0: off (old THROWARC behaviour).
static bool smooth_throw_on(void) {
    static int on = -1;
    return sw_on_c(SMOOTH_THROW, &on);
}
// (108, THROWPOSE) A moving drop carries its orientation and angular velocity (6-DOF tumbling on both screens).
static bool throwpose_on(void) {
    static int on = -1;
    return sw_on_c(THROWPOSE, &on);
}
// (2026-12-05, THROWREPLAY; user: the partner's thrown weapon "isn't 1:1 with how it looks when you throw it yourself")
// The thrower's game sends the flying weapon's pose every 50 ms; the copy used to fly on its own physics between them
// and was snapped to each sample on arrival - a sample already a network delay old, so it jumped back ~20 times a
// second and its arc was the plain physics one, not the game's thrown-weapon flight. Now the copy replays the
// samples THROW_REPLAY_NS behind: position by Hermite curve (positions + speeds), rotation turned by each sample's own
// spin (a weapon can turn more than half a turn in 50 ms) and blended, so it follows the real path smoothly. After the
// last sample it flies on by its physics. SAVAGEWIND_COOP_THROWREPLAY=0: the old snapping.
#define THROW_REPLAY_NS 100000000ull
#define DROP_RS 12
static bool throwreplay_on(void) {
    static int on = -1;
    return sw_on_c(THROWREPLAY, &on);
}
static bool throwpath_log(void) {  // SAVAGEWIND_COOP_THROWPATH=1 (dev): per frame, the flying weapon on both sides
    static int on = -1;
    if (on < 0) on = sw_num(THROWPATH, 0) > 0;
    return on;
}
static bool dropearly_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(DROPEARLY);
    return on;
}
// (2026-11-30, GitHub Issue #13) Cooking food at a lit cooking pot (Item_CookSet*) tosses the 1-5 held ingredients into
// the pot during Demo001_0 (PreCooking / Cooking / FailCooking). They detach from Link's hands and bounce in the pot
// for ~3 s before despawning — without this guard drops.inc sends COOP_EV_DROP and lets the partner pick up duplicates.
// SAVAGEWIND_COOP_COOKNODROP=0: off.
static bool cooknodrop_on(void) {
    static int on = -1;
    return sw_on_c(COOKNODROP, &on);
}
static uint64_t drops_cook_until_ns;
static uint64_t fire_chem(Cpu *c, uint64_t a);
static bool fire_burning(uint64_t chm);
struct CookPotScan { float me[3]; float pos[4][3]; int n; bool active; };
static struct CookPotScan drop_pots_now;
static bool cookpot_want(const char *name) {
    return !strncmp(name, "Item_CookSet", 12) || !strncmp(name, "Motorcycle", 10);
}
static void cookpot_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    struct CookPotScan *s = ctx;
    float p[3];
    p[0] = LD32F(a + ACTOR_MTX + 0x0c), p[1] = LD32F(a + ACTOR_MTX + 0x1c), p[2] = LD32F(a + ACTOR_MTX + 0x2c);
    float dx = p[0] - s->me[0], dy = p[1] - s->me[1], dz = p[2] - s->me[2];
    if (dx * dx + dy * dy + dz * dz > 4.5f * 4.5f) return;
    if (!strncmp(name, "Item_CookSet", 12) && s->n < 4 && fire_burning(fire_chem(c, a))) {
        memcpy(s->pos[s->n], p, 12);
        s->n++;
    }
    if (!s->active) {
        char all[256] = "";
        as_list(c, a, all, sizeof all);
        if (strstr(all, "PreCooking") || strstr(all, "Cooking") || strstr(all, "FailCooking"))
            s->active = true;
    }
}
static bool drops_in_cookpot(const struct CookPotScan *s, const float p[3]) {
    for (int i = 0; i < s->n; i++) {
        float dx = p[0] - s->pos[i][0], dz = p[2] - s->pos[i][2], dy = p[1] - s->pos[i][1];
        if (dx * dx + dz * dz <= 1.05f * 1.05f && dy >= -0.2f && dy <= 1.6f) return true;
    }
    return false;
}
static bool drops_cooking_active(Cpu *c, const float me[3], uint64_t now, struct CookPotScan *pots, int pending_n, int tracked_n) {
    (void)now;
    if (!cooknodrop_on()) return false;
    if (pots) {
        memset(pots, 0, sizeof *pots);
        memcpy(pots->me, me, 12);
        if (pending_n > 0 || tracked_n > 0) walk_actors(c, cookpot_want, cookpot_seen, pots);
        if (pots->active) return true;
    }
    const char *evnm = framepace_in_event() ? framepace_event_name() : "";
    if (evnm && !strncmp(evnm, "Demo001_", 8)) return true;
    uint64_t mgr = g_site.event_mgr ? LD64(g_site.event_mgr) : 0;
    uint64_t ev = in_guest(mgr) ? LD64(mgr + 0x1d2b8) : 0;
    if (in_guest(ev)) {
        char flow[64] = "";
        if (text_at(LD64(ev + 0x68), flow, sizeof flow) && !strncmp(flow, "Demo001_", 8)) return true;
    }
    uint64_t pa = player_info_ptr() ? LD64(player_info_ptr() + 0x60) : 0;
    if (in_guest(pa)) {
        char all[256] = "";
        as_list(c, pa, all, sizeof all);
        if (strstr(all, "Pot") || strstr(all, "GetCooking")) return true;
    }
    return false;
}
#define DROP_FIX_M 0.6f        // a copy farther than this from the original's resting spot is moved there
#define DROP_UPDATES_MAX 6     // position updates per item (it was kicked / rolled away and came to rest again)
#define DROP_MAX 32
#define DROP_NEAR_M 4.0f       // a dropped item lies this close to our Link (menu drop: 1.7-1.9 m seen)
#define DROP_SHARE_M 60.0f     // shared with a partner this close (same area)
#define DROP_PENDING_NS 3000000000ull
#define DROP_WM_AGO 90         // s: a dropped item's actor is newer than the ids seen this long ago
#define DROP_REST_NS 400000000ull
#define DROP_LIFE_OFS 0xd4c    // weapon actor: durability (s32)
#define THROW_BODY_R 1.2f      // the other player's body (its 0.4 m collision capsule + the blade ahead of the grip; 34: was 0.8)
struct Drop {
    uint32_t id, pid;
    int32_t life;              // weapons: durability seen last (actor +0xd4c)
    int32_t life_want;         // a copy: the original's durability, written for its first frames (-1: none)
    unsigned life_frames;
    struct WBonus wb_want;     // (WEAPONBONUS) a copy: the original's bonus, written with its durability (kind 0: none)
    uint64_t actor, unit;
    bool ours, confirmed, sent, flying, hit_done, resting, held_last;
    bool tree;                 // (TREEDROP) a tree's drop: shared at any distance, LIVE while it lies
    float tree_at[3], tree_rot[4];  // (TREEDROP) a copy: where it lies in the sender's game (put back there if it sinks)
    bool tree_rest;            // (TREEDROP) ... known: made at rest, or the sender's "came to rest" since
    uint8_t tree_fixes;
    uint64_t tree_fix_ns;
    uint64_t live_ns;          // (TREEDROP) last LIVE sent
    float fly_dir[3];          // (34) a thrown weapon's last horizontal move direction (bounce check)
    bool menu;                 // (34) ours, found while the pouch menu is open (the pouch confirms it on menu close)
    bool kill_later;           // (34) picked up in the other game while our menu was open: deleted once it closes
    uint64_t kill_ns;          // (34) ... at this time (0.5 s after the menu closed)
    bool sent_moving;          // (34) sent before it came to rest: one update follows when it rests
    int updates;               // (34) position updates sent for it
    float sent_pos[3];         // (34) where it was when sent / last updated
    int32_t base;              // our pouch count of the name before a pick-up could happen
    uint32_t area;
    float pos[3];
    float vel[3];              // (102) ours: its speed (m/s)
    int vel_samples;           // (THROWFIX) frames of valid velocity sampled since drop_new
    bool vel_rb;               // (THROWFIX) vel came from the rigid body directly
    bool vel_stable;           // (THROWARC) two consecutive rb_get_linvel samples agree horizontally (in free flight)
    bool throw_fast;           // (SMOOTH_THROW) detached during WeaponThrow AS with real rb speed: send immediately
    int mid_updates;           // (SMOOTH_THROW) mid-flight steering updates sent (at most 2)
    uint64_t sent_ns;          // (SMOOTH_THROW) when initial send or last mid-flight update went out
    float kick[3];             // (102) a copy sent while still flying: the speed to give it once its body exists
    float kick_pos[3];         // (THROWFIX) where the original was when sent (placed there at kick)
    float kick_rot[4];         // (108, THROWPOSE) the original's orientation when sent
    float kick_angvel[3];      // (108) its angular velocity when sent (rad/s)
    uint64_t kick_until_ns;    // (102) ... tried until then (0: none)
    uint64_t kick_made_ns;     // (THROWARC) when the copy was spawned (diagnostics)
    float rs_p[DROP_RS][3], rs_q[DROP_RS][4], rs_v[DROP_RS][3], rs_w[DROP_RS][3];  // (THROWREPLAY) received samples
    uint64_t rs_ns[DROP_RS];   // ... when each arrived
    int rs_n;                  // ... how many (0: not replaying)
    uint64_t made_ns, moved_ns, gone_ns, frame_ns;
    uint64_t taken_ns;         // (PANELPICK) picked up here and told; its actor stays until the new-item panel closes
    char name[COOP_DROP_NAME];
};
static uint64_t lw_event_obj(const char *flow);  // (liveworld.inc)
static struct Drop drops[DROP_MAX];
static int drop_n;
static uint32_t drop_counter;
// (2026-11-11 evening, split-screen test: food was never dropped, and nothing dropped while the menu stayed
// open) A pending drop is kept open past DROP_PENDING_NS while its item is still on its way: an actor of that name,
// newer than ref, (a) parked at the world origin (a material dropped from the menu waits at 0 1.2 0 until the menu
// closes: pid 1015 sat there 3 s in play-test/savagewind.log, the pouch had already lost it), or (b) on our Link's body /
// in his hands ("Hold" from the menu: GrabPouchUpper, the item is put down later with GrabPut; equipped gear dropped
// while the menu stays open). At most DROP_HOLD_NS in all.
#define DROP_HOLD_NS 180000000000ull
// (34) relook: opened for an item of ours that vanished from Link's hands (not a pouch decrease). watch: the item seen in
// Link's hands for this pending drop; drops_frame checks it every frame (no actor walk) and searches at once when it
// leaves the hands, so a put-down / thrown held item is shared without waiting for the next 0.25 s poll.
static struct {
    char name[COOP_DROP_NAME]; int n; uint32_t ref; uint64_t until_ns, first_ns; int logged, said_wait; bool relook;
    uint64_t watch, watch_unit; uint32_t watch_id;
} drop_pending[8];
static int drop_pending_n;
// our recent pick-ups of shared drops (id: the drop's id when we told the other game, 0 = not told / race settled)
static struct { char name[COOP_DROP_NAME]; uint64_t at_ns; uint32_t id; } drop_picked[4];
// ---- (2026-11-12, play-test 4: picking up a dropped item at the same moment duplicated it)
// Both games picked up their actor of the same drop before the other game's DROP_GONE arrived, and each had already
// forgotten the drop: both kept the item. Now the HOST keeps it and the guest gives its one back with the game's own
// "remove one item" (FUN_7100d93320(pouch mgr, name), called by an event action: the first NOT equipped entry of the
// name; a stack of 2+ loses 1, else the entry goes; the menu lists are updated). A weapon picked up with empty hands is
// equipped: then the equipped entry goes (FUN_7100be22a0: remove the equipped item by name + the equipment refresh).
// Noticed as: (a) a DROP_GONE (picked up there) for an id we picked up ourselves within DROP_RACE_NS, or (b) a
// DROP_GONE for our actor of it that is on our Link / already gone while our pouch had not risen yet: when the pouch
// rises within DROP_RACE_NS, the guest gives it back, the host sends its own DROP_GONE (the guest then sees (a)).
// No protocol change (same events). SAVAGEWIND_COOP_DROPRACE=0 turns it off.
#define A_POUCH_REMOVE1 0x7000d93320ull       // (pouch mgr, SafeString*): one of the first non-equipped entry
#define A_POUCH_REMOVE_EQUIPPED 0x7000be22a0ull  // (SafeString*): the equipped entry of the name + equipment refresh
#define DROP_RACE_NS 3000000000ull
static bool droprace_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(DROPRACE);
    return on;
}
static struct { uint32_t id; char name[COOP_DROP_NAME]; int32_t base; uint64_t until_ns; bool give; } drop_race[4];
static int drop_race_n;
// dev (a two-game test): SAVAGEWIND_COOP_DROPGONE_DELAY_MS=<ms> holds every received DROP_GONE that long, so two
// pick-ups "at the same moment" can be staged with real input.
static struct { uint8_t data[sizeof(CoopDropGone)]; uint64_t at_ns; } drop_gone_held[4];
static int drop_gone_held_n;
static bool drop_gone_replay;
static uint64_t drop_refused_ns;  // the last partner drop the game refused to create here
static char drop_giveback_dev[COOP_DROP_NAME];  // `coop giveback <name>` (dev)
// (2026-11-17) the other player's drops that arrived while the spawn hold was on (coop.c spawn_hold: an event or a
// load runs here): made once it is over (drops_frame), instead of being lost.
static CoopDrop drop_hold_q[8];
static int drop_hold_n;
// (FARDROP, split test 2026-12-02: a Bokoblin's Item_Enemy_00/01 made here 60 m from our Link were "gone here by
// itself" within a second - the game removes a far material - while its bow stayed; made 28 m away they stayed) A
// non-weapon the other player dropped farther than DROP_MAKE_M from us waits here and is made once we come that close.
// Its rest-spot update moves it; their pick-up (DROP_GONE) forgets it. SAVAGEWIND_COOP_FARDROP=0: made at once.
#define DROP_MAKE_M 25.0f
#define DROP_FAR_MAX 16
static CoopDrop drop_far_q[DROP_FAR_MAX];
static int drop_far_n;
static bool fardrop_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(FARDROP);
    return on;
}
static int drop_far_find(uint32_t id) {
    for (int i = 0; i < drop_far_n; i++)
        if (drop_far_q[i].id == id) return i;
    return -1;
}
// ---- TREEDROP (user's split test 2026-12-09: a white tree dropped an acorn in P1's game when felled with P2 far away;
// P2 came: nothing on the ground) What trees drop when hit or felled, by their actor packs' drop tables
// (Actor/DropTable/*.bdrop, the ActorLink's DropTableUser): Tree_Drop_Leaf (Broadleaf_A_L, the conifers, WhiteBirch_A_03
// ...) and Tree_Drop_Nuts (maples): acorns Item_Fruit_K, a branch Weapon_Sword_044, a Korok leaf Weapon_Lsword_056;
// Tree_Drop_Fruits(_Leaf) (apple trees, durian, beach palms, banana): the branch / the leaf (their fruits are placed
// actors: trees.inc FRUIT*). 85 tree types drop nothing. A drop is a new actor of its own name, no map HashId, rolled
// only in the hitter's game (as the apples, fo1-fo5): sim td1, sword swings at Broadleaf_A_L 71525727 - nothing on the
// hits, a branch at the fell, 1.5 m from the trunk; it lay on to 90 m from Link and was gone at 100 m.
// How: our hit / cut of a watched tree (trees.inc) opens a note for TREEDROP_NOTE_NS; a new actor (proc id past the
// newest one 2-3 s before: the game makes it at the hit, before our scan sees the hit - sim tq10) of a drop name with no HashId within TREEDROP_NOTE_M of that tree is our drop (drops below), sent
// with COOP_DROP_F_TREE at any distance in the same area. One world, as FRUITZONE: every game that has one lying
// (original or copy) sends it (LIVE) every TREEDROP_LIVE_NS; a game without it remembers it TREEDROP_KEEP_NS after the
// last and makes it once its player comes within DROP_MAKE_M (a far material made here was removed by the game:
// FARDROP). Ours gone by itself while our Link is TREEDROP_NEAR_M or more away (the game's own distance) is not "gone"
// for the others; picked up / gone near: never made again (TREEDROP_GONE_NS).
// Whoever picks it up first has it only in one world (SAVAGEWIND_COOP_ONEWORLD=1, as enemy loot and chests); without
// it each player has a share: one picked up is gone only in that game (not sent; the others' LIVE does not bring it
// back there), the others keep theirs.
// Limits: shown for a player coming in only within DROP_MAKE_M (25 m). SAVAGEWIND_COOP_TREEDROP=0: off (a tree's drop
// stays in the hitter's game).
#define TREEDROP_NOTE_NS 5000000000ull
#define TREEDROP_NOTE_M 20.0f
#define TREEDROP_LIVE_NS 2000000000ull
#define TREEDROP_KEEP_NS 6000000000ull
#define TREEDROP_NEAR_M 60.0f
#define TREEDROP_GONE_NS 600000000000ull
#define TREEDROP_SAME_M 2.0f
#define TREEDROP_MUTE_NS 10000000000ull
static bool treedrop_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(TREEDROP);
    return on && drops_on();
}
static bool treedrop_one(void) { return enemyloot_on(); }  // (SAVAGEWIND_COOP_ONEWORLD=1: one per world, gate.inc)
// (DRAGONPART, Salon 2026-12-27) A scale, claw, fang or horn shot off a sky dragon fell in the shooter's game only. Shared
// like a tree's drop: one for all. SAVAGEWIND_COOP_DRAGONPART=0: off.
static int dragonpart_c = -1;
static bool dragon_part_name(const char *n) {
    if (strncmp(n, "Item_Enemy_", 11) || !sw_on_c(DRAGONPART, &dragonpart_c)) return false;
    int k = atoi(n + 11);
    return k == 38 || k == 39 || (k >= 47 && k <= 56);
}
static bool treedrop_name(const char *n) {
    return dragon_part_name(n) || !strcmp(n, "Item_Fruit_K") || !strcmp(n, "Weapon_Sword_044") || !strcmp(n, "Weapon_Lsword_056");
}
static struct { float x, z; uint32_t ref; uint64_t until_ns; bool mute; } treedrop_notes[8];
static uint64_t drop_far_ns[DROP_FAR_MAX];  // (TREE entries: last heard of)
static struct { uint32_t id; uint64_t ns; } treedrop_gone[32];
static unsigned treedrop_gone_next;
static uint32_t drop_wm[128];  // (tentative: defined below)
static unsigned drop_wm_i;
// (trees.inc) our hit or cut of a tree at x z: its drops are looked for a moment; mute: the other player's cut
// felled it here (sim tq6: our game rolled its own branch then, beside the hitter's shared ones): deleted.
static void treedrop_note_as(float x, float z, bool mute) {
    if (!treedrop_on()) return;
    int k = 0;
    for (int i = 1; i < 8; i++)
        if (treedrop_notes[i].until_ns < treedrop_notes[k].until_ns) k = i;
    treedrop_notes[k].x = x, treedrop_notes[k].z = z, treedrop_notes[k].ref = drop_wm_i >= 3 ? drop_wm[(drop_wm_i - 3) % 128] : 0;
    treedrop_notes[k].until_ns = plat_now_ns() + (mute ? TREEDROP_MUTE_NS : TREEDROP_NOTE_NS), treedrop_notes[k].mute = mute;
}
static void treedrop_note(float x, float z) { treedrop_note_as(x, z, false); }
static void treedrop_mute(float x, float z) { treedrop_note_as(x, z, true); }
// (sim tq14) a tree's drop we deleted (our game's own roll, or our original picked up in another game): the game makes
// it again near there once our Link comes closer (its own record stays): deleted again.
#define TREEDROP_MUTED_M 6.0f
static struct { char name[24]; float x, z; uint64_t ns; } treedrop_muted[16];
static unsigned treedrop_muted_next;
static void treedrop_muted_add(const char *name, const float p[3]) {
    unsigned k = treedrop_muted_next++ % 16;
    snprintf(treedrop_muted[k].name, sizeof treedrop_muted[k].name, "%s", name);
    treedrop_muted[k].x = p[0], treedrop_muted[k].z = p[2], treedrop_muted[k].ns = plat_now_ns();
}
static void treedrop_gone_add(uint32_t id) {
    treedrop_gone[treedrop_gone_next % 32].id = id, treedrop_gone[treedrop_gone_next++ % 32].ns = plat_now_ns();
}
static bool treedrop_gone_has(uint32_t id) {
    for (int k = 0; k < 32; k++)
        if (treedrop_gone[k].id == id && plat_now_ns() - treedrop_gone[k].ns < TREEDROP_GONE_NS) return true;
    return false;
}
static struct PouchCount drop_pouch[POUCH_MAX];
static int drop_pouch_n = -1;
static uint32_t drop_wm[128];  // max proc id, one sample a second (ring)
static unsigned drop_wm_i;
static volatile int drops_dev;  // `coop drops`: the table, to the log

static bool drop_alive(const struct Drop *d) {
    return in_guest(d->actor) && in_guest(d->unit) && LD32(d->unit + UNIT_ID) == d->pid &&
           LD64(d->unit + UNIT_ACTOR) == d->actor && LD8(d->actor + PROC_STATE) != 3;
}
static void drop_read_pos(uint64_t a, float p[3]) {
    p[0] = LD32F(a + ACTOR_MTX + 0x0c), p[1] = LD32F(a + ACTOR_MTX + 0x1c), p[2] = LD32F(a + ACTOR_MTX + 0x2c);
}
static int32_t drop_pouch_count(const char *name) {
    for (int i = 0; i < drop_pouch_n; i++)
        if (!strcmp(drop_pouch[i].name, name)) return drop_pouch[i].count;
    return 0;
}
static bool drop_name_ok(const char *n) {
    if (!strncmp(n, "Weapon_", 7)) return true;
    if (!strncmp(n, "Item_", 5)) return strncmp(n, "Item_Cook_", 10) != 0;  // (meals can't be dropped)
    if (!strncmp(n, "Obj_", 4)) return strncmp(n, "Obj_Arrow", 9) && strncmp(n, "Obj_DRStone", 11);  // (shot arrows)
    // (2026-11-11 evening) materials whose actor name is not Item_*: insects / frogs / lizards, Courser Bee Honey
    if (!strncmp(n, "Animal_Insect_", 14) || !strcmp(n, "BeeHome")) return true;
    return false;
}
// (ENEMYLOOT) Lying arrows: the actor's name is not the pouch's (an arrow bundle gives NormalArrow x5).
static bool drop_arrow_name(const char *n) {
    return !strncmp(n, "Obj_ArrowBundle_A_", 18) || !strncmp(n, "Obj_ArrowNormal_A_", 18);
}
static const char *drop_pouch_name(const char *n) { return drop_arrow_name(n) ? "NormalArrow" : n; }
// The newest proc id now (every live process's unit; no guest calls).
static uint32_t proc_id_max(void) {
    uint64_t pinfo = player_info_ptr(), pa = pinfo ? LD64(pinfo + 0x60) : 0;
    uint64_t start = in_guest(pa) ? LD64(pa + PROC_UNIT) : 0;
    if (!in_guest(start)) return 0;
    uint64_t u = start, vt = LD64(start);
    uint32_t mx = 0;
    for (unsigned step = 0; step < 16384; step++) {
        uint64_t next = LD64(u + UNIT_NODE + 8);
        uint64_t a = LD64(u) == vt ? LD64(u + UNIT_ACTOR) : 0;
        if (in_guest(a) && LD32(u + UNIT_ID) == LD32(a + PROC_ID) && LD32(u + UNIT_ID) > mx) mx = LD32(u + UNIT_ID);
        if (!in_guest(next)) break;
        u = next - UNIT_NODE;
        if (u == start) break;
    }
    return mx;
}
// Our Link's chest and his nearest bone to p (bone_now: local_look's bones of this frame).
static void drop_me(float me[3]) {
    memcpy(me, (const void *)(uintptr_t)(player_info_ptr() + 0x88), 12);
}
static float drop_bone_dist(const float p[3]) {
    float m[12] = {1, 0, 0, p[0], 0, 1, 0, p[1], 0, 0, 1, p[2]}, d;
    nearest_bone(m, &d);
    return d;
}
static struct Drop *drop_by_actor(uint64_t a) {
    for (int i = 0; i < drop_n; i++)
        if (drops[i].actor == a) return &drops[i];
    return NULL;
}
static struct Drop *drop_by_id(uint32_t id) {
    for (int i = 0; i < drop_n; i++)
        if (drops[i].id == id) return &drops[i];
    return NULL;
}
static struct Drop *drop_new(uint64_t a, const char *name, bool ours, uint64_t now) {
    if (drop_n == DROP_MAX) {  // full: forget the oldest
        int o = 0;
        for (int i = 1; i < drop_n; i++) if (drops[i].made_ns < drops[o].made_ns) o = i;
        drops[o] = drops[--drop_n];
    }
    struct Drop *d = &drops[drop_n++];
    memset(d, 0, sizeof *d);
    d->actor = a, d->unit = LD64(a + PROC_UNIT), d->pid = LD32(a + PROC_ID);
    d->ours = ours, d->made_ns = d->moved_ns = d->frame_ns = now;
    snprintf(d->name, sizeof d->name, "%s", name);
    char area[96];
    d->area = local_area(area, sizeof area);
    drop_read_pos(a, d->pos);
    d->base = drop_pouch_count(drop_pouch_name(name));
    d->life_want = -1;
    if (ours) d->id = COOP_DROP_ID | coop_net_id_tag() | (++drop_counter & 0x03ffffffu);
    return d;
}
static void drop_forget(struct Drop *d) { *d = drops[--drop_n]; }

// (COOKEDDROP, 2026-12-26 test) Raw meat dropped on hot ground (or by a fire) roasts where it lies: the game swaps it for
// another actor (Item_Meat_01 -> Item_Roast_01), in each game at its own moment. The shared one was then told as
// vanished and each game kept its own roast: one steak picked up twice. The cooked (or frozen) one that lies there
// takes the raw one's place, with its id: the pick-up is told as for any drop. SAVAGEWIND_COOP_COOKEDDROP=0: off.
struct CookedFind { const struct Drop *d; uint64_t a; float best; };
static bool cooked_name(const char *n) {
    return !strncmp(n, "Item_Roast", 10) || !strncmp(n, "Item_Chilled", 12) || !strncmp(n, "Item_Boiled", 11);
}
static void cooked_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)c, (void)name;
    struct CookedFind *f = ctx;
    float p[3];
    drop_read_pos(a, p);
    float d = dist3(p, f->d->pos);
    if (d < f->best && LD32(a + PROC_ID) > f->d->pid && LD8(a + PROC_STATE) != 3 && !drop_by_actor(a)) f->best = d, f->a = a;
}
static bool drop_cooked(Cpu *c, struct Drop *d) {
    static int on = -1;
    if (!sw_on_c(COOKEDDROP, &on) || d->flying || d->held_last || strncmp(d->name, "Item_", 5)) return false;
    struct CookedFind f = {d, 0, 1.2f};
    walk_actors(c, cooked_name, cooked_seen, &f);
    if (!f.a) return false;
    const char *n = (const char *)(uintptr_t)(f.a + 0x1c);
    LOG("[coop] drops: %s %s (id %08x) is %s now (%.1f m): the same drop goes on\n", d->ours ? "our" : "the shared", d->name,
        d->id, n, f.best);
    d->actor = f.a, d->unit = LD64(f.a + PROC_UNIT), d->pid = LD32(f.a + PROC_ID);
    snprintf(d->name, sizeof d->name, "%s", n);
    d->base = drop_pouch_count(drop_pouch_name(d->name));
    d->gone_ns = 0, d->life_want = -1;
    drop_read_pos(f.a, d->pos);
    return true;
}

// The other game's player, if in our area: where (false: not connected / elsewhere).
static bool drop_partner(float pos[3]) {
    CoopState rs;
    double age = 99;
    char area[96];
    if (!coop_net_get_remote(&rs, &age) || age > 3.0 || !(rs.flags & COOP_FLAG_IN_WORLD) ||
        rs.area != local_area(area, sizeof area))
        return false;
    memcpy(pos, rs.pos, 12);
    return true;
}

static void drop_gone_send(const struct Drop *d, int reason) {
    if (reason == COOP_DROP_VANISHED && reload_guard()) {  // (RELOADGUARD: the save's teardown)
        LOG("[coop] drops: %s (id %08x) vanished while a save loads: not sent\n", d->name, d->id);
        return;
    }
    if (d->tree) treedrop_gone_add(d->id);  // (TREEDROP: a partner's LIVE in flight does not bring it back)
    CoopDropGone g = {d->id, (uint8_t)reason, {0, 0, 0}};
    bool ok = coop_net_send_event(COOP_EV_DROP_GONE, &g, sizeof g);
    LOG("[coop] drops: %s %s (id %08x) %s here: told the other game%s\n", d->ours ? "our" : "the shared", d->name, d->id,
        reason == COOP_DROP_PICKED ? "picked up" : "vanished", ok ? "" : " (NOT sent: no peer or queue full)");
}

// -- pending drops: find the actor of an item that left our pouch
struct DropFind { int k; float me[3]; uint64_t best; uint32_t best_id; bool waiting; };
static bool drop_find_want(const char *name) {
    for (int k = 0; k < drop_pending_n; k++)
        if (!strcmp(drop_pending[k].name, name)) return true;
    return false;
}
// (2026-11-12, a two-game test) avatar.inc rebuilds held[] every 0.5 s from what is near Link's bones: an equipped
// sword dropped from the menu (lying 1.5 m away) dropped out of it before the pouch confirmed the drop at menu close,
// and was then refused as an "older" actor (nothing shared). So the gear Link held stays known for DROP_HELD_NS.
#define DROP_HELD_NS 30000000000ull
static struct { uint64_t actor; uint64_t at_ns; } drop_held_was[8];
static void drop_held_note(uint64_t now) {
    for (int k = 0; k < COOP_GEAR_COUNT; k++) {
        uint64_t a = held[k].actor;
        if (!a || !held[k].name[0]) continue;
        int j = 0, old = 0;
        while (j < 8 && drop_held_was[j].actor != a) {
            if (drop_held_was[j].at_ns < drop_held_was[old].at_ns) old = j;
            j++;
        }
        if (j == 8) j = old;
        drop_held_was[j].actor = a, drop_held_was[j].at_ns = now;
    }
}
static bool drop_was_held(uint64_t a) {
    for (int k = 0; k < COOP_GEAR_COUNT; k++)
        if (held[k].actor == a) return true;
    uint64_t now = plat_now_ns();
    for (int j = 0; j < 8; j++)
        if (a && drop_held_was[j].actor == a && now - drop_held_was[j].at_ns < DROP_HELD_NS) return true;
    return false;
}
static void drop_find_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    struct DropFind *f = ctx;
    if (strcmp(name, drop_pending[f->k].name) || drop_by_actor(a)) return;
    float p[3];
    float dx, dz;
    drop_read_pos(a, p);
    dx = p[0] - f->me[0], dz = p[2] - f->me[2];
    uint32_t id = LD32(a + PROC_ID);
    float bd = drop_bone_dist(p);
    uint64_t pa = LD64(player_info_ptr() + 0x60);
    const char *why = NULL;
    // (the weapon Link held may have been thrown: up to ~15 m away)
    float near_m = drop_was_held(a) ? 20.0f : DROP_NEAR_M;
    bool fresh = id > drop_pending[f->k].ref || drop_was_held(a);
    bool parked = fabsf(p[0]) < 3.0f && fabsf(p[1]) < 5.0f && fabsf(p[2]) < 3.0f &&
                  f->me[0] * f->me[0] + f->me[2] * f->me[2] > 100.0f * 100.0f;
    if (parked && fresh) why = "waiting at the world origin (menu still open?)", f->waiting = true;
    else if (dx * dx + dz * dz > near_m * near_m || fabsf(p[1] - f->me[1]) > (drop_was_held(a) ? 10.0f : 3.0f))
        why = "too far from us";
    else if (!fresh) why = "older";  // (not what we just dropped)
    // (still on Link: equipped / held in the hands. Gear sits within ~0.3 m of its bone; a sword thrown into a wall
    // right in front of Link lay 1.1 m from him, maybe < 0.6 m from his hand bone: 0.45 m)
    else if (bd < 0.45f) {
        why = "on our Link";
        // (equipped gear: a same-named copy sold / broken while this one stays equipped must not hold the search
        // open for minutes; 20 s covers a drop with the menu kept open)
        if (!drop_was_held(a) || plat_now_ns() - drop_pending[f->k].first_ns < 20000000000ull) f->waiting = true;
    } else if (in_guest(pa) && LD64(pa + 0x88) == a) why = "carried", f->waiting = true;
    else if (actor_hash(c, a)) why = "placed on the map";
    else if (cooknodrop_on() && strncmp(name, "Weapon_", 7) && drops_in_cookpot(&drop_pots_now, p))
        why = "in cooking pot";
    if (drop_pending[f->k].logged < 12 && (!why || strcmp(why, "too far from us") || id > drop_pending[f->k].ref)) {
        drop_pending[f->k].logged++;
        LOG("[coop] drops: candidate %s %llx pid %u at %.1f %.1f %.1f (%.1f m from us, %.2f m from a bone): %s\n", name,
            (unsigned long long)a, id, p[0], p[1], p[2], sqrtf(dx * dx + dz * dz), bd, why ? why : "ok");
    }
    // (34) a new item in Link's hands: watched every frame from now on (drops_watch_frame)
    if (why && fresh && (!strcmp(why, "carried") || (!strcmp(why, "on our Link") && !drop_was_held(a))) &&
        drop_pending[f->k].watch != a) {
        drop_pending[f->k].watch = a, drop_pending[f->k].watch_unit = LD64(a + PROC_UNIT), drop_pending[f->k].watch_id = id;
        LOG("[coop] drops: %s (pid %u) is in our Link's hands: watching it to share it the moment it leaves them\n", name, id);
    }
    if (why) return;
    if (!f->best || id > f->best_id) f->best = a, f->best_id = id;
}
static void drops_pending_frame(Cpu *c, uint64_t now) {
    for (int k = 0; k < drop_pending_n; k++) {
        // A thrown weapon followed already: the pouch confirms it.
        for (int i = 0; i < drop_n && drop_pending[k].n > 0; i++) {
            struct Drop *d = &drops[i];
            if (d->ours && !d->confirmed && !strcmp(d->name, drop_pending[k].name)) {
                d->confirmed = true, drop_pending[k].n--;
                LOG("[coop] drops: our thrown %s (id %08x) left the pouch\n", d->name, d->id);
            }
        }
    }
    for (int k = 0; k < drop_pending_n; k++) {
        struct DropFind f = {k, {0, 0, 0}, 0, 0, false};
        drop_me(f.me);
        while (drop_pending[k].n > 0) {
            f.best = 0, f.best_id = 0, f.waiting = false;
            walk_actors(c, drop_find_want, drop_find_seen, &f);
            if (!f.best) {
                // (still in the menu or in Link's hands: wait for it, up to DROP_HOLD_NS)
                if (f.waiting && now - drop_pending[k].first_ns < DROP_HOLD_NS &&
                    drop_pending[k].until_ns < now + DROP_PENDING_NS) {
                    if (!drop_pending[k].said_wait++)
                        LOG("[coop] drops: %s is not on the ground yet (menu open / in Link's hands): still waiting\n",
                            drop_pending[k].name);
                    drop_pending[k].until_ns = now + DROP_PENDING_NS;
                }
                break;
            }
            struct Drop *d = drop_new(f.best, drop_pending[k].name, true, now);
            d->confirmed = true;
            drop_pending[k].n--;
            LOG("[coop] drops: we dropped %s (actor %llx, proc id %u > %u, id %08x) at %.1f %.1f %.1f\n", d->name,
                (unsigned long long)d->actor, d->pid, drop_pending[k].ref, d->id, d->pos[0], d->pos[1], d->pos[2]);
        }
        if (drop_pending[k].n <= 0 || now > drop_pending[k].until_ns) {
            if (drop_pending[k].n > 0 && drop_pending[k].relook)  // (34: not a pouch decrease - nothing lost)
                LOG("[coop] drops: our %s that left Link's hands is not on the ground near us (put away / broke?): "
                    "nothing to share\n", drop_pending[k].name);
            else if (drop_pending[k].n > 0)
                LOG("[coop] drops: %s x%d left the pouch with no item on the ground near us (eaten / sold / broken?)\n",
                    drop_pending[k].name, drop_pending[k].n);
            drop_pending[k--] = drop_pending[--drop_pending_n];
        }
    }
}

// (34) The items seen in our Link's hands for a pending drop (drop_find_seen): true when one of them left the hands
// (or vanished: the game may swap it for a new actor) this frame. No actor walk: only the watched actors are read.
static bool drops_watch_frame(void) {
    static uint64_t last_ns;
    uint64_t now = plat_now_ns(), pa = player_info_ptr() ? LD64(player_info_ptr() + 0x60) : 0;
    bool left = false;
    for (int k = 0; k < drop_pending_n; k++) {
        uint64_t a = drop_pending[k].watch;
        if (!a || drop_pending[k].n <= 0) continue;
        bool alive = in_guest(a) && in_guest(drop_pending[k].watch_unit) &&
                     LD32(drop_pending[k].watch_unit + UNIT_ID) == drop_pending[k].watch_id &&
                     LD64(drop_pending[k].watch_unit + UNIT_ACTOR) == a && LD8(a + PROC_STATE) != 3;
        float p[3];
        if (alive) drop_read_pos(a, p);
        if (!alive || (drop_bone_dist(p) >= 0.45f && !(in_guest(pa) && LD64(pa + 0x88) == a)))
            drop_pending[k].watch = 0, left = true;
    }
    if (!left || now - last_ns < 100000000ull) return false;  // (at most 10 searches a second)
    last_ns = now;
    return true;
}

// (34) Items dropped from the pouch menu while it is open (MENUDROP): a new actor of a pouch item's name near our Link,
// created after the menu opened (proc id above the newest one at that moment), or the weapon / shield / bow he held,
// moved off his body.
static struct { bool was; uint32_t ref; int found, opened; } menu_w;
struct MenuFind { float me[3]; uint32_t ref; uint64_t now; int added; };
static bool menu_want(const char *name) {
    if (!drop_name_ok(name)) return false;
    for (int i = 0; i < drop_pouch_n; i++)
        if (drop_pouch[i].count > 0 && !strcmp(drop_pouch[i].name, name)) return true;
    return drop_find_want(name);
}
static void menu_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    struct MenuFind *f = ctx;
    if (f->added >= 4 || drop_by_actor(a)) return;
    float p[3];
    drop_read_pos(a, p);
    float dx = p[0] - f->me[0], dz = p[2] - f->me[2];
    // (a "Hold" item waits at the world origin meanwhile: far from us, left out here)
    if (dx * dx + dz * dz > DROP_NEAR_M * DROP_NEAR_M || fabsf(p[1] - f->me[1]) > 3.0f) return;
    // (a menu drop lies 1-2 m in front of Link; a weapon equipped from the menu may be made at his feet first - its
    // nearest tracked bone can be ~1 m up - so nothing closer than 0.7 m sideways counts)
    if (dx * dx + dz * dz < 0.7f * 0.7f) return;
    uint32_t id = LD32(a + PROC_ID);
    bool was_held = drop_was_held(a);
    if (id <= f->ref && !was_held) return;  // (it lay here before the menu opened)
    float bd = drop_bone_dist(p);
    if (bd < (was_held ? GEAR_NEAR_M : 0.45f)) return;  // (still on Link: equipped / in his hands)
    uint64_t pa = LD64(player_info_ptr() + 0x60);
    if (in_guest(pa) && LD64(pa + 0x88) == a) return;
    if (actor_hash(c, a)) return;  // (placed on the map)
    struct Drop *d = drop_new(a, name, true, f->now);
    d->menu = true;
    f->added++;
    LOG("[coop] drops: %s dropped from the menu while it is open (actor %llx, %s, %.1f m from us, %.2f m from a bone) at "
        "%.1f %.1f %.1f: shown to the other player now (id %08x)\n", name, (unsigned long long)a,
        was_held ? "the one Link held" : "new", sqrtf(dx * dx + dz * dz), bd, p[0], p[1], p[2], d->id);
}
static void drops_menu_watch(Cpu *c, uint64_t now, bool paused, bool polled) {
    if (!menudrop_on()) return;
    if (paused && !menu_w.was) {
        menu_w.ref = proc_id_max(), menu_w.found = 0;
        if (menu_w.opened++ < 40)
            LOG("[coop] drops: game paused (menu): watching for items dropped from it (newest proc id %u)\n", menu_w.ref);
    }
    if (!paused && menu_w.was && menu_w.found)
        LOG("[coop] drops: menu closed: %d item(s) dropped from it were shown to the other player while it was open\n",
            menu_w.found);
    menu_w.was = paused;
    if (!paused || !polled || drop_pouch_n < 0 || !menu_w.ref) return;
    struct MenuFind f = {{0, 0, 0}, menu_w.ref, now, 0};
    drop_me(f.me);
    walk_actors(c, menu_want, menu_seen, &f);
    menu_w.found += f.added;
}

// Our pouch, 4 times a second: what went down opens a pending drop.
static void drops_pouch_poll(uint64_t now) {
    static struct PouchCount cur[POUCH_MAX];
    static uint64_t wm_ns;
    if (now >= wm_ns) {
        wm_ns = now + 1000000000ull;
        drop_wm[drop_wm_i++ % 128] = proc_id_max();
    }
    int n = pouch_read(cur);
    if (n < 0) return;
    if (drop_pouch_n >= 0) {
        unsigned back = drop_wm_i < DROP_WM_AGO ? drop_wm_i : DROP_WM_AGO;
        uint32_t ref = drop_wm_i ? drop_wm[(drop_wm_i - back) % 128] : 0;
        for (int j = 0; j < drop_pouch_n; j++) {
            if (!drop_name_ok(drop_pouch[j].name)) continue;
            int32_t now_has = 0;
            for (int i = 0; i < n; i++)
                if (!strcmp(cur[i].name, drop_pouch[j].name)) now_has = cur[i].count;
            int lost = drop_pouch[j].count - now_has;
            if (lost < 0) {  // (back in the pouch: held items put away again, a "Hold" cancelled)
                for (int k = 0; k < drop_pending_n; k++)
                    if (!strcmp(drop_pending[k].name, drop_pouch[j].name) && drop_pending[k].n > 0) {
                        drop_pending[k].n += lost;
                        if (drop_pending[k].n < 0) drop_pending[k].n = 0;
                        LOG("[coop] drops: %s back in our pouch (%d -> %d): %d still looked for\n", drop_pouch[j].name,
                            drop_pouch[j].count, now_has, drop_pending[k].n);
                    }
                continue;
            }
            if (lost == 0) continue;
            if (lost > 8) lost = 8;  // (a whole stack sold / cooked: at most a few drops looked for)
            int k = 0;
            while (k < drop_pending_n && strcmp(drop_pending[k].name, drop_pouch[j].name)) k++;
            if (k == drop_pending_n) {
                if (drop_pending_n == 8) continue;
                drop_pending_n++;
                snprintf(drop_pending[k].name, sizeof drop_pending[k].name, "%s", drop_pouch[j].name);
                drop_pending[k].n = 0, drop_pending[k].ref = ref;
                drop_pending[k].first_ns = now, drop_pending[k].logged = 0, drop_pending[k].said_wait = 0;
                drop_pending[k].watch = 0;
            }
            drop_pending[k].relook = false;
            drop_pending[k].n += lost;
            drop_pending[k].until_ns = now + DROP_PENDING_NS;
            LOG("[coop] drops: %s x%d left our pouch (%d -> %d): looking for it on the ground\n", drop_pouch[j].name,
                lost, drop_pouch[j].count, now_has);
        }
    }
    memcpy(drop_pouch, cur, sizeof *cur * (size_t)n), drop_pouch_n = n;
}

// Our held melee weapon flying away from us: thrown (followed from this frame on).
static void drops_throw_watch(Cpu *c, uint64_t now) {
    static uint64_t last_actor;
    static float last_p[3];
    static uint64_t last_ns;
    static int fast;
    const struct Held *h = &held[COOP_GEAR_WEAPON];
    if (!h->name[0] || !held_alive(h)) { last_actor = 0, fast = 0; return; }
    float p[3], me[3];
    drop_read_pos(h->actor, p);
    drop_me(me);
    me[1] += 1.0f;
    bool have = last_actor == h->actor && now > last_ns;
    float dt = have ? (float)((now - last_ns) / 1e9) : 0, v = have && dt > 0 ? dist3(p, last_p) / dt : 0;
    last_actor = h->actor, last_ns = now, memcpy(last_p, p, 12);
    // (two frames in a row at a throw's speed: dropping the equipped sword from the menu moves it from the back to
    // the ground in ONE frame, 42.8 m/s seen; a throw flies ~14 m/s)
    fast = have && v > 4.0f ? fast + 1 : 0;
    if (smooth_throw_on()) {
        uint64_t pa = player_info_ptr() ? LD64(player_info_ptr() + 0x60) : 0;
        char as0[48] = "", as1[48] = "";
        if (in_guest(pa)) {
            as_name_slot(c, pa, 0, as0, sizeof as0);
            as_name_slot(c, pa, 1, as1, sizeof as1);
        }
        bool is_throw = !strcmp(as0, "WeaponThrow") || !strcmp(as1, "WeaponThrow");
        bool is_melee = starts(as0, "Cut") || strstr(as0, "Attack") || starts(as1, "Cut") || strstr(as1, "Attack");
        float bd = drop_bone_dist(p), md = dist3(p, me);
        // Immediate throw release: WeaponThrow is playing and the weapon just detached from Weapon_R.
        if (is_throw && bd >= 0.65f) {
            bool f_prev = objects_fast_only;
            objects_fast_only = false;
            uint64_t rb = actor_rb(h->actor);
            objects_fast_only = f_prev;
            float rv[3] = {0, 0, 0}, rsp = 0;
            bool got_rb = rb && rb_get_linvel(c, rb, rv);
            if (got_rb) rsp = sqrtf(rv[0] * rv[0] + rv[1] * rv[1] + rv[2] * rv[2]);
            if (rsp > 5.0f || (fast >= 2 && v > 5.0f)) {
                struct Drop *d = drop_by_actor(h->actor);
                if (!d) {
                    d = drop_new(h->actor, h->name, true, now);
                    if (got_rb && rsp > 5.0f) {
                        memcpy(d->vel, rv, 12);
                        d->vel_rb = true, d->vel_samples = 1, d->vel_stable = true, d->throw_fast = true;
                    }
                    LOG("[coop] drops: our %s flies away (%.1f m/s, %.1f m from us, bone %.2f m, AS %s/%s): thrown (id %08x)\n",
                        d->name, got_rb && rsp > 5.0f ? rsp : v, md, bd, as0[0] ? as0 : "-", as1[0] ? as1 : "-", d->id);
                }
                d->flying = true;
            }
            return;
        }
        // Fallback when not in WeaponThrow (e.g. throw AS just finished): never fire during melee swings or while
        // the weapon is still near Link's hands/bones (2H swords/spears sweep 1.2-1.6 m from torso).
        if (is_melee || fast < 2 || md < 2.2f || bd < 1.5f) return;
        struct Drop *d = drop_by_actor(h->actor);
        if (!d) {
            d = drop_new(h->actor, h->name, true, now);
            LOG("[coop] drops: our %s flies away (%.1f m/s, %.1f m from us, bone %.2f m): thrown (id %08x)\n", d->name, v, md, bd,
                d->id);
        }
        d->flying = true;
        return;
    }
    if (fast < 2 || dist3(p, me) < 1.2f) return;
    struct Drop *d = drop_by_actor(h->actor);
    if (!d) {
        d = drop_new(h->actor, h->name, true, now);
        LOG("[coop] drops: our %s flies away (%.1f m/s, %.1f m from us): thrown (id %08x)\n", d->name, v, dist3(p, me),
            d->id);
    }
    d->flying = true;
}

// The flying weapon against the other player's avatar (in our game): a hit is told to the other game.
static void drops_throw_hit(struct Drop *d, const float prev[3], const float p[3], float v) {
    if (d->hit_done || !d->flying || v < 1.5f || !pvp_on() || !rp->avatar.actor || !avatar_alive() || rp->avatar.frames < 6)
        return;
    float pp[3];
    if (!drop_partner(pp)) return;
    const float *am = (const float *)(uintptr_t)(rp->avatar.actor + ACTOR_MTX);
    float lo[3] = {am[3], am[7] + PVP_BODY_LO, am[11]}, hi[3] = {am[3], am[7] + PVP_BODY_HI, am[11]};
    float dist = seg_seg(prev, p, lo, hi);
    float dir[3] = {p[0] - prev[0], 0, p[2] - prev[2]}, l = sqrtf(dir[0] * dir[0] + dir[2] * dir[2]);
    if (l > 1e-4f) dir[0] /= l, dir[2] /= l;
    else dir[0] = 0, dir[2] = 1;
    // (2026-11-12, test_drops on protocol 34; throwtrace) the weapon bounces off the avatar's collision capsule
    // (Dm_CoopBody, r 0.4) before its origin (the grip; the blade reaches ~0.8 m ahead) gets near the axis: a thrown
    // sword stopped 1.07 m from the axis and fell back (no hit with 0.8 m). So THROW_BODY_R is 1.2 m, and the push
    // goes the way the weapon last flew AT the avatar (the frame of the hit may already be the bounce).
    float to[3] = {am[3] - prev[0], 0, am[11] - prev[2]}, tl = sqrtf(to[0] * to[0] + to[2] * to[2]);
    if (tl > 1e-3f && (dir[0] * to[0] + dir[2] * to[2]) / tl > 0.3f) memcpy(d->fly_dir, dir, 12);
    if (sw_text(THROWTRACE))
        LOG("[coop] throwtrace %s: at %.2f %.2f %.2f, %.2f m from the body axis, %.1f m/s, dir %.2f %.2f\n",
            d->name, p[0], p[1], p[2], dist, v, dir[0], dir[2]);
    if (dist > THROW_BODY_R) return;
    if (d->fly_dir[0] || d->fly_dir[2]) dir[0] = d->fly_dir[0], dir[2] = d->fly_dir[2];
    d->hit_done = true;
    int power = weapon_power(d->name);
    CoopAreaFx e = {COOP_AREAFX_THROW, 0, (int16_t)(power > 400 ? 400 : power), {p[0], p[1], p[2]}, {dir[0], 0, dir[2]}, 0};
    bool ok = coop_net_send_event(COOP_EV_AREAFX, &e, sizeof e);
    LOG("[coop] drops: our thrown %s hit the other player (%.2f m from the body axis, %.1f m/s, power %d): %s\n", d->name,
        dist, v, power, ok ? "told them" : "NOT sent");
}

// The other game's thrown weapon hit our Link there (game thread, from pvp_areafx_ev).
static void drops_throw_ev(Cpu *c, const CoopAreaFx *e) {
    uint64_t pa = player_info_ptr() ? LD64(player_info_ptr() + 0x60) : 0;
    char as[64] = "", area[96];
    float me[3];
    drop_me(me);
    float body[3] = {me[0], me[1] + 0.9f, me[2]}, dist = dist3(body, e->pos);
    CoopState rs;
    double age = 99;
    bool same_area = coop_net_get_remote(&rs, &age) && rs.area == local_area(area, sizeof area);
    // (where the weapon met the avatar there vs. where we are here: a few tenths of a second of lag apart)
    bool ok = pvp_on() && same_area && dist < 3.0f && pvp_victim_ok(c, pa, as, sizeof as);
    LOG("[coop] pvp: the other player's thrown weapon hit us there (%.1f m from us here): %s\n", dist,
        ok ? "hit" : !pvp_on() ? "friendly damage off" : "out of reach / can't be hit now");
    if (!ok) return;
    float from[3] = {e->pos[0] - e->dir[0] * 2, e->pos[1], e->pos[2] - e->dir[2] * 2};
    if (pvp_guarded(c, pa, from)) {
        LOG("[coop] pvp: blocked the thrown weapon with the shield (%s)\n", as);
        guard_fx(c, pa, from);
        return;
    }
    int dmg = e->damage > PVP_DMG_MAX ? PVP_DMG_MAX : e->damage, life = (int)LD32(pa + PVP_LIFE);
    float dir[3] = {e->dir[0], 0, e->dir[2]};
    int got = player_hit(pa, dmg, 1, 0x11, 0x14, dir);
    LOG("[coop] pvp: thrown weapon: -%d life (%d -> %d), medium reaction\n", got, life, life - got);
}

static void drop_read_quat(uint64_t actor, float q[4]);  // (108, THROWPOSE)
static void drop_rs_push(struct Drop *d, const CoopDrop *e, uint64_t now);  // (THROWREPLAY)
static void drop_mtx_from_pose(const float pos[3], const float q[4], float m[12]);
static bool drop_quat_set(const float q[4]);
// (34) Our copy of the other game's item to where theirs came to rest: its physics body moved by the game's own
// RigidBody setPosition (raw matrix writes do nothing on a physics item), by the difference between the copy's actor
// and the target (the body's centre may sit off the actor's origin); no body found: the copy is made again there.
static bool drop_copy_move(Cpu *c, struct Drop *d, const float to[3], const float rot[4], const char *how) {
    float p[3];
    drop_read_pos(d->actor, p);
    float delta[3] = {to[0] - p[0], to[1] + 0.1f - p[1], to[2] - p[2]};
    bool fast = objects_fast_only;
    objects_fast_only = false;
    uint64_t rb = actor_rb(d->actor);
    objects_fast_only = fast;
    uint64_t body = in_guest(rb) ? LD64(rb + 0x78) : 0;
    if (!rb_mem) rb_mem = (uint64_t)(uintptr_t)hle_alloc(0x80);
    if (in_guest(body) && rb_mem) {
        static const float zero[3] = {0, 0, 0};
        if (LD32(rb + 0x68) & 0x80000) rb_fix(c, rb, false);  // (a resting item is "fixed": it ignores moves)
        if (throwpose_on() && rot && drop_quat_set(rot)) {
            // (108) pos + orientation in one transform (the body's centre is the actor's own: to is its position)
            float mtx[12];
            drop_mtx_from_pose(to, rot, mtx);
            rb_set_transform(c, rb, mtx);
        } else {
            float bp[3];
            memcpy(bp, (const void *)(uintptr_t)(body + 0x1a0), 12);
            for (int k = 0; k < 3; k++) bp[k] += delta[k];
            memcpy((void *)(uintptr_t)(rb_mem + 0x50), bp, 12);
            Cpu saved = *c;
            c->x[0] = rb; c->x[1] = rb_mem + 0x50; c->x[2] = 1;
            guest_call(c, A_RB_SET_POSITION);
            *c = saved;
        }
        rb_set_linvel(c, rb, zero);
        rb_set_angvel(c, rb, zero);
        LOG("[coop] drops: the shared %s (id %08x) moved %.1f m (%.1f %.1f %.1f -> %.1f %.1f %.1f) to where it lies in the other game (%s, physics body)\n",
            d->name, d->id, sqrtf(delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2]),
            p[0], p[1], p[2], to[0], to[1], to[2], how);
    } else {
        float at[3] = {to[0], to[1] + 0.3f, to[2]};
        uint64_t a = spawn_now(c, d->name, at);
        if (!a) { LOG("[coop] drops: the shared %s (id %08x) could not be moved (no body, no new copy)\n", d->name, d->id); return false; }
        if (throwpose_on() && rot && drop_quat_set(rot)) {
            float mtx[12];
            drop_mtx_from_pose(at, rot, mtx);
            memcpy((void *)(uintptr_t)(a + ACTOR_MTX), mtx, sizeof mtx);
        }
        despawn_now(c, d->actor, ACTOR_DELETE_REASON);
        d->actor = a, d->unit = LD64(a + PROC_UNIT), d->pid = LD32(a + PROC_ID), d->life_frames = 0;
        LOG("[coop] drops: the shared %s (id %08x) made again where it lies in the other game (%s, no physics body found)\n",
            d->name, d->id, how);
    }
    memcpy(d->pos, to, 12);
    d->moved_ns = plat_now_ns(), d->resting = false;
    return true;
}

// (108, THROWPOSE) an actor's orientation as a unit quaternion / a Matrix34f from a pose
static void drop_read_quat(uint64_t actor, float q[4]) {
    q[0] = q[1] = q[2] = 0, q[3] = 1;
    if (!in_guest(actor)) return;
    const float *m = (const float *)(uintptr_t)(actor + ACTOR_MTX);
    float r[9] = {m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10]};
    for (int i = 0; i < 9; i++)
        if (!isfinite(r[i])) return;
    horse_orthonormal(r);
    q_from_r9(r, q);
    q_norm(q);
    for (int k = 0; k < 4; k++)
        if (!isfinite(q[k])) { q[0] = q[1] = q[2] = 0, q[3] = 1; return; }
}
static void drop_mtx_from_pose(const float pos[3], const float q[4], float m[12]) {
    float r[9];
    r9_from_q(q, r);
    m[0] = r[0], m[1] = r[1], m[2] = r[2], m[3] = pos[0];
    m[4] = r[3], m[5] = r[4], m[6] = r[5], m[7] = pos[1];
    m[8] = r[6], m[9] = r[7], m[10] = r[8], m[11] = pos[2];
}
static bool drop_quat_set(const float q[4]) { return q[0] || q[1] || q[2] || q[3]; }

// (race) The guest's side: give back one `name` (game thread, not paused). True if the pouch lost one.
static bool drop_give_back(Cpu *c, const char *name) {
    uint64_t mgr = LD64(A_POUCH_MGR), s = world_safestring(name);
    if (!in_guest(mgr) || !s) return false;
    int32_t had = pouch_count_of(name), now_has;
    Cpu saved = *c;
    c->x[0] = mgr, c->x[1] = s;
    guest_call(c, A_POUCH_REMOVE1);
    *c = saved;
    now_has = pouch_count_of(name);
    const char *how = "an unequipped one";
    if (now_has >= had && !strncmp(name, "Weapon_", 7)) {  // (only the equipped one: picked up with empty hands)
        s = world_safestring(name);
        c->x[0] = s;
        guest_call(c, A_POUCH_REMOVE_EQUIPPED);
        *c = saved;
        now_has = pouch_count_of(name);
        how = "the equipped one";
    }
    for (int j = 0; j < drop_pouch_n; j++)  // (not a drop of ours: the pouch poll must not look for its actor)
        if (!strcmp(drop_pouch[j].name, name)) drop_pouch[j].count = now_has;
    LOG("[coop] drops: picked up in both games at once: gave our %s back (%s): pouch %d -> %d%s\n", name, how, had,
        now_has, now_has < had ? "" : " - NOTHING REMOVED");
    return now_has < had;
}
static void drop_race_add(const struct Drop *d, int32_t base, bool give, uint64_t now) {
    if (drop_race_n == 4) drop_race[0] = drop_race[--drop_race_n];
    drop_race[drop_race_n].id = d->id, drop_race[drop_race_n].base = base, drop_race[drop_race_n].give = give;
    drop_race[drop_race_n].until_ns = now + DROP_RACE_NS;
    snprintf(drop_race[drop_race_n].name, sizeof drop_race[0].name, "%s", d->name);
    drop_race_n++;
}
// (race) every frame: open races settle once our pouch rose (or expire); held DROP_GONE events (dev) are replayed.
static void drops_ev(Cpu *c, uint16_t type, const uint8_t *data, int len);
static void drops_race_frame(Cpu *c, uint64_t now, bool paused) {
    if (drop_giveback_dev[0] && !paused) {
        drop_give_back(c, drop_giveback_dev);
        drop_giveback_dev[0] = 0;
    }
    for (int i = 0; i < drop_gone_held_n; i++)
        if (now >= drop_gone_held[i].at_ns) {
            uint8_t data[sizeof(CoopDropGone)];
            memcpy(data, drop_gone_held[i].data, sizeof data);
            drop_gone_held[i--] = drop_gone_held[--drop_gone_held_n];
            drop_gone_replay = true;
            drops_ev(c, COOP_EV_DROP_GONE, data, (int)sizeof data);
            drop_gone_replay = false;
        }
    for (int i = 0; i < drop_race_n; i++) {
        if (now >= drop_race[i].until_ns) {
            LOG("[coop] drops: %s (id %08x): our pouch did not rise - we did not pick it up, no race\n",
                drop_race[i].name, drop_race[i].id);
            drop_race[i--] = drop_race[--drop_race_n];
            continue;
        }
        if (paused || pouch_count_of(drop_race[i].name) <= drop_race[i].base) continue;
        if (drop_race[i].give) {
            drop_give_back(c, drop_race[i].name);
        } else {  // (host: keep it, and tell the guest we have it too - it gives its one back)
            struct Drop tmp;
            memset(&tmp, 0, sizeof tmp);
            tmp.id = drop_race[i].id, tmp.ours = false;
            snprintf(tmp.name, sizeof tmp.name, "%s", drop_race[i].name);
            LOG("[coop] drops: %s (id %08x) picked up in both games at once: the host keeps it\n", tmp.name, tmp.id);
            drop_gone_send(&tmp, COOP_DROP_PICKED);
        }
        drop_race[i--] = drop_race[--drop_race_n];
    }
}

// The other game's drop / pick-up (game thread, from world_event; we are in the world).
static void drops_ev(Cpu *c, uint16_t type, const uint8_t *data, int len) {
    uint64_t now = plat_now_ns();
    if (type == COOP_EV_DROP_GONE) {
        if (len != (int)sizeof(CoopDropGone)) return;
        static int delay_ms = -1;
        if (delay_ms < 0) delay_ms = sw_num(DROPGONE_DELAY_MS, 0);
        if (delay_ms > 0 && !drop_gone_replay && drop_gone_held_n < 4) {
            memcpy(drop_gone_held[drop_gone_held_n].data, data, sizeof(CoopDropGone));
            drop_gone_held[drop_gone_held_n++].at_ns = now + (uint64_t)delay_ms * 1000000ull;
            LOG("[coop] drops: (dev) a pick-up event held for %d ms\n", delay_ms);
            return;
        }
        CoopDropGone g;
        memcpy(&g, data, sizeof g);
        if (!coop_drop_gone_ok(&g)) { LOG("[coop] drops: an invalid pick-up event dropped\n"); return; }
        if (g.reason == COOP_DROP_PICKED && !treedrop_one()) {  // (TREEDROP without one world: each player has a share)
            struct Drop *td = drop_by_id(g.id);
            int tk = td ? -1 : drop_far_find(g.id);
            if (td ? td->tree : tk >= 0 && (drop_far_q[tk].flags & COOP_DROP_F_TREE)) {
                LOG("[coop] drops: the tree's %s (id %08x) picked up in the other game: ours stays (each player has a "
                    "share; SAVAGEWIND_COOP_ONEWORLD=1: one)\n", td ? td->name : drop_far_q[tk].name, g.id);
                return;
            }
        }
        // (race a) we picked this one up ourselves a moment ago, and told them: both have it
        if (g.reason == COOP_DROP_PICKED && droprace_on()) {
            for (int k = 0; k < 4; k++) {
                if (!drop_picked[k].id || drop_picked[k].id != g.id || now - drop_picked[k].at_ns > DROP_RACE_NS) continue;
                drop_picked[k].id = 0;
                if (coop_net_is_host())
                    LOG("[coop] drops: %s (id %08x) picked up in both games at once: the host keeps it (the other game "
                        "gives its one back)\n", drop_picked[k].name, g.id);
                else if (!local_paused()) drop_give_back(c, drop_picked[k].name);
                else {  // (menu open: given back once it closes)
                    struct Drop tmp;
                    memset(&tmp, 0, sizeof tmp);
                    tmp.id = g.id;
                    snprintf(tmp.name, sizeof tmp.name, "%s", drop_picked[k].name);
                    drop_race_add(&tmp, pouch_count_of(tmp.name) - 1, true, now);
                }
                return;
            }
        }
        treedrop_gone_add(g.id);  // (TREEDROP: picked up / gone there: never made again here)
        struct Drop *d = drop_by_id(g.id);
        int fk = d ? -1 : drop_far_find(g.id);
        if (fk >= 0) {  // (FARDROP: never made here)
            LOG("[coop] drops: the other player's far %s (id %08x) is gone there: not made here\n", drop_far_q[fk].name, g.id);
            drop_far_ns[fk] = drop_far_ns[drop_far_n - 1], drop_far_q[fk] = drop_far_q[--drop_far_n];
            return;
        }
        if (!d) { LOG("[coop] drops: the other game's item %08x is gone there (not here)\n", g.id); return; }
        bool alive = drop_alive(d), del = false;
        // (34) our item dropped from the menu that is still open: the game still places it when the menu closes, so
        // it is deleted only after that (drops_frame, kill_later)
        if (alive && d->ours && d->menu && local_paused()) {
            d->kill_later = true;
            LOG("[coop] drops: our %s (id %08x) picked up in the other game while our menu is open: deleted when it closes\n",
                d->name, d->id);
            return;
        }
        float pd = alive ? drop_bone_dist(d->pos) : 99;
        // (already on our own Link's body: we picked it up at the same moment - keep ours, the network was too slow)
        if (alive && pd >= GEAR_NEAR_M) del = despawn_now(c, d->actor, ACTOR_DELETE_REASON);
        if (del && d->tree && d->ours) treedrop_muted_add(d->name, d->pos);  // (TREEDROP: its remake, deleted too)
        // (race b) on our Link, or gone here right by us: if our pouch rises now, we picked it up too
        float me[3];
        drop_me(me);
        if (g.reason == COOP_DROP_PICKED && droprace_on() && (!alive || pd < GEAR_NEAR_M) && dist3(d->pos, me) < 4.0f) {
            drop_race_add(d, d->base, !coop_net_is_host(), now);
            LOG("[coop] drops: %s (id %08x) picked up there while ours is %s: watching our pouch (%d) for a double pick-up\n",
                d->name, d->id, alive ? "on our Link" : "gone here", d->base);
        }
        LOG("[coop] drops: %s %s (id %08x) %s in the other game: %s\n", d->ours ? "our" : "the shared", d->name, d->id,
            g.reason == COOP_DROP_PICKED ? "picked up" : "vanished",
            del ? "deleted here" : !alive ? "already gone here" : pd < GEAR_NEAR_M ? "we hold it too (both picked it up)" : "delete refused");
        drop_forget(d);
        return;
    }
    if (type != COOP_EV_DROP || len != (int)sizeof(CoopDrop)) return;
    CoopDrop e;
    memcpy(&e, data, sizeof e);
    if (!coop_drop_ok(&e)) { LOG("[coop] drops: an invalid drop event dropped\n"); return; }
    if (!drops_on()) return;
    bool tree = (e.flags & COOP_DROP_F_TREE) && treedrop_on();
    if (tree && treedrop_gone_has(e.id)) return;  // (picked up / gone: a LIVE in flight)
    struct Drop *have = drop_by_id(e.id);
    if (have) {  // (34) the item came to rest there (COOP_DROP_F_UPDATE) or mid-flight steering (UPDATE|MOVING)
        if (!(e.flags & COOP_DROP_F_UPDATE) || have->ours) return;
        if (!drop_alive(have)) { LOG("[coop] drops: update for the shared %s (id %08x): our copy is gone\n", have->name, have->id); return; }
        float p[3];
        drop_read_pos(have->actor, p);
        float off = dist3(p, e.pos);
        if (!(e.flags & COOP_DROP_F_MOVING)) have->rs_n = 0;  // (THROWREPLAY: at rest there, the replay ends)
        if (have->tree && !(e.flags & COOP_DROP_F_MOVING))  // (TREEDROP: its rest spot there, for the sink check)
            memcpy(have->tree_at, e.pos, 12), memcpy(have->tree_rot, e.rot, sizeof have->tree_rot), have->tree_rest = true;
        if (throwreplay_on() && have->rs_n && (e.flags & COOP_DROP_F_MOVING)) {
            drop_rs_push(have, &e, now);  // (THROWREPLAY: followed by drop_replay each frame, not snapped)
            have->moved_ns = now, have->resting = false;
        } else if (drop_bone_dist(p) < GEAR_NEAR_M)
            LOG("[coop] drops: update for the shared %s (id %08x): our Link holds it, left alone\n", have->name, have->id);
        else if (smooth_throw_on() && (e.flags & COOP_DROP_F_MOVING)) {
            if (have->kick_until_ns) {
                memcpy(have->kick_pos, e.pos, 12);
                memcpy(have->kick, e.vel, 12);
                if (throwpose_on()) {
                    memcpy(have->kick_rot, e.rot, sizeof have->kick_rot);
                    for (int k = 0; k < 3; k++) have->kick_angvel[k] = e.angvel[k] / 256.0f;
                }
                have->kick_made_ns = now;
            } else {
                bool fast = objects_fast_only;
                objects_fast_only = false;
                uint64_t rb = actor_rb(have->actor);
                objects_fast_only = fast;
                uint64_t body = in_guest(rb) ? LD64(rb + 0x78) : 0;
                if (!rb_mem) rb_mem = (uint64_t)(uintptr_t)hle_alloc(0x80);
                if (in_guest(body) && rb_mem) {
                    if (LD32(rb + 0x68) & 0x80000) rb_fix(c, rb, false);
                    float av[3] = {e.angvel[0] / 256.0f, e.angvel[1] / 256.0f, e.angvel[2] / 256.0f};
                    bool posed = throwpose_on() && drop_quat_set(e.rot);
                    if (posed) {
                        // (108, THROWPOSE) the sender's 6-DOF pose: position and orientation in one transform
                        float mtx[12];
                        drop_mtx_from_pose(e.pos, e.rot, mtx);
                        rb_set_transform(c, rb, mtx);
                        static unsigned posed_logs;
                        if (posed_logs++ < 12)
                            LOG("[coop] drops: %s (id %08x) 6-DOF pose %.2f %.2f %.2f, q %.2f %.2f %.2f %.2f, angvel %.1f %.1f %.1f\n",
                                have->name, have->id, e.pos[0], e.pos[1], e.pos[2], e.rot[0], e.rot[1], e.rot[2],
                                e.rot[3], av[0], av[1], av[2]);
                    } else if (off > 0.25f) {
                        float blend = off > 2.5f ? 1.0f : 0.75f;
                        float bp[3];
                        memcpy(bp, (const void *)(uintptr_t)(body + 0x1a0), 12);
                        for (int k = 0; k < 3; k++) bp[k] += (e.pos[k] - p[k]) * blend;
                        memcpy((void *)(uintptr_t)(rb_mem + 0x50), bp, 12);
                        Cpu saved = *c;
                        c->x[0] = rb; c->x[1] = rb_mem + 0x50; c->x[2] = 1;
                        guest_call(c, A_RB_SET_POSITION);
                        *c = saved;
                    }
                    rb_set_linvel(c, rb, e.vel);
                    if (posed) rb_set_angvel(c, rb, av);
                    have->moved_ns = now, have->resting = false;
                }
            }
        } else if (off <= DROP_FIX_M)
            LOG("[coop] drops: the shared %s (id %08x) came to rest there %.2f m from our copy: already in place\n",
                have->name, have->id, off);
        else
            drop_copy_move(c, have, e.pos, e.rot, "came to rest there");
        return;
    }
    if (e.flags & COOP_DROP_F_UPDATE) {  // (no copy: never made here, or already picked up - never made again: no duplicate)
        int fk = drop_far_find(e.id);
        if (fk >= 0) {  // (FARDROP: it came to rest there; made there once we come close)
            memcpy(drop_far_q[fk].pos, e.pos, sizeof e.pos);
            drop_far_ns[fk] = now;
            return;
        }
        if (!tree) {
            LOG("[coop] drops: update for the other player's %s (id %08x): no copy of it here, ignored\n", e.name, e.id);
            return;
        }
    }
    if (tree) {  // (TREEDROP: a LIVE of one waiting here)
        int fk = drop_far_find(e.id);
        if (fk >= 0) {
            memcpy(drop_far_q[fk].pos, e.pos, sizeof e.pos);
            drop_far_ns[fk] = now;
            return;
        }
    }
    char area[96];
    float me[3];
    drop_me(me);
    float d = dist3(me, e.pos);
    if (e.area != local_area(area, sizeof area) || (!tree && d > DROP_SHARE_M + 10.0f)) {
        LOG("[coop] drops: the other player dropped %s (id %08x) - not here (%.0f m away%s)\n", e.name, e.id, d,
            e.area == local_area(area, sizeof area) ? "" : ", another area");
        return;
    }
    if ((tree || (fardrop_on() && strncmp(e.name, "Weapon_", 7))) && d > DROP_MAKE_M && drop_far_n < DROP_FAR_MAX &&
        drop_far_find(e.id) < 0) {
        e.flags &= ~COOP_DROP_F_MOVING;  // (it lies there by the time we come)
        memset(e.vel, 0, sizeof e.vel);
        drop_far_ns[drop_far_n] = now, drop_far_q[drop_far_n++] = e;
        LOG("[coop] drops: the other player dropped %s (id %08x) %.0f m away: made when we come within %.0f m\n", e.name,
            e.id, d, DROP_MAKE_M);
        return;
    }
    if (spawn_hold()) {  // (no creation while an event / load runs: kept for later, made by drops_frame)
        if (drop_hold_n < (int)(sizeof drop_hold_q / sizeof *drop_hold_q)) drop_hold_q[drop_hold_n++] = e;
        return;
    }
    float sp = sqrtf(e.vel[0] * e.vel[0] + e.vel[1] * e.vel[1] + e.vel[2] * e.vel[2]);
    bool fly = (e.flags & COOP_DROP_F_MOVING) && sp > 1.0f;  // (102) thrown: made where it is, then given its speed
    float at[3] = {e.pos[0], e.pos[1] + (fly ? 0.0f : 0.3f), e.pos[2]};
    uint64_t a = spawn_now(c, e.name, at);
    if (!a) { drop_refused_ns = now; LOG("[coop] drops: the other player dropped %s: the game refused to make it here\n", e.name); return; }
    if (throwpose_on() && drop_quat_set(e.rot)) {  // (108) orientation before its physics body exists
        float mtx[12];
        drop_mtx_from_pose(at, e.rot, mtx);
        memcpy((void *)(uintptr_t)(a + ACTOR_MTX), mtx, sizeof mtx);
    }
    struct Drop *x = drop_new(a, e.name, false, now);
    x->id = e.id, x->confirmed = x->sent = true, x->tree = tree;
    if (tree) {  // (made still falling there: no rest spot yet - its fall here is no sinking, user's split 2026-12-10)
        memcpy(x->tree_at, at, 12), memcpy(x->tree_rot, e.rot, sizeof x->tree_rot);
        x->tree_rest = !(e.flags & COOP_DROP_F_MOVING);
    }
    if (fly) {
        memcpy(x->kick, e.vel, 12);
        memcpy(x->kick_pos, e.pos, 12);
        if (throwpose_on()) {
            memcpy(x->kick_rot, e.rot, sizeof x->kick_rot);
            for (int k = 0; k < 3; k++) x->kick_angvel[k] = e.angvel[k] / 256.0f;
        }
        x->kick_until_ns = now + 1000000000ull;
        x->kick_made_ns = now;
        if (throwreplay_on() && smooth_throw_on()) drop_rs_push(x, &e, now);  // (THROWREPLAY: its first sample)
    }
    if (!strncmp(e.name, "Weapon_", 7) && e.life >= 0) x->life_want = e.life;
    struct WBonus wb[WB_MAX];
    if (wb_unpack(e.name, sizeof e.name, wb)) x->wb_want = wb[0];
    LOG("[coop] drops: the other player dropped %s (id %08x, durability %d%s): made here at %.1f %.1f %.1f (actor %llx, "
        "%.0f m from us)\n", e.name, e.id, e.life,
        e.flags & COOP_DROP_F_UPDATE ? ", resting there" : e.flags & COOP_DROP_F_MOVING ? ", still falling there" : "", at[0],
        at[1], at[2], (unsigned long long)a, d);
}

// (THROWREPLAY) one received pose of the flying original
static void drop_rs_push(struct Drop *d, const CoopDrop *e, uint64_t now) {
    if (d->rs_n == DROP_RS) {
        memmove(d->rs_p, d->rs_p + 1, sizeof d->rs_p[0] * (DROP_RS - 1));
        memmove(d->rs_q, d->rs_q + 1, sizeof d->rs_q[0] * (DROP_RS - 1));
        memmove(d->rs_v, d->rs_v + 1, sizeof d->rs_v[0] * (DROP_RS - 1));
        memmove(d->rs_w, d->rs_w + 1, sizeof d->rs_w[0] * (DROP_RS - 1));
        memmove(d->rs_ns, d->rs_ns + 1, sizeof d->rs_ns[0] * (DROP_RS - 1));
        d->rs_n--;
    }
    int k = d->rs_n++;
    memcpy(d->rs_p[k], e->pos, 12);
    memcpy(d->rs_q[k], e->rot, 16);
    memcpy(d->rs_v[k], e->vel, 12);
    for (int j = 0; j < 3; j++) d->rs_w[k][j] = e->angvel[j] / 256.0f;
    d->rs_ns[k] = now;
}
// (THROWREPLAY) q turned by the world-frame spin w (rad/s) for dt seconds (quaternions x y z w)
static void drop_q_spin(const float q[4], const float w[3], float dt, float o[4]) {
    float ax = w[0] * dt, ay = w[1] * dt, az = w[2] * dt, a = sqrtf(ax * ax + ay * ay + az * az);
    if (a < 1e-6f) { memcpy(o, q, 16); return; }
    float s = sinf(a * 0.5f) / a, d[4] = {ax * s, ay * s, az * s, cosf(a * 0.5f)};
    o[0] = d[3] * q[0] + d[0] * q[3] + d[1] * q[2] - d[2] * q[1];
    o[1] = d[3] * q[1] - d[0] * q[2] + d[1] * q[3] + d[2] * q[0];
    o[2] = d[3] * q[2] + d[0] * q[1] - d[1] * q[0] + d[2] * q[3];
    o[3] = d[3] * q[3] - d[0] * q[0] - d[1] * q[1] - d[2] * q[2];
    q_norm(o);
}
// (THROWREPLAY) each frame: the copy where the original was THROW_REPLAY_NS ago
static void drop_replay(Cpu *c, struct Drop *d, uint64_t now) {
    int n = d->rs_n;
    if (n <= 0) return;
    uint64_t T = now > THROW_REPLAY_NS ? now - THROW_REPLAY_NS : 0;
    if (T > d->rs_ns[n - 1] + 150000000ull) {  // (no newer sample: it landed there; physics and the rest update go on)
        if (throwpath_log()) LOG("[coop] throwpath copy %08x: replay over (%d samples)\n", d->id, n);
        d->rs_n = 0;
        return;
    }
    float p[3], q[4], v[3], w[3];
    bool qok = drop_quat_set(d->rs_q[0]);
    if (T <= d->rs_ns[0]) {
        memcpy(p, d->rs_p[0], 12), memcpy(q, d->rs_q[0], 16), memcpy(v, d->rs_v[0], 12), memcpy(w, d->rs_w[0], 12);
    } else {
        int i = 0;
        while (i + 1 < n && d->rs_ns[i + 1] <= T) i++;
        if (i + 1 >= n) {  // (past the newest: on along its speed and spin for at most 150 ms)
            float dt = (float)((T - d->rs_ns[i]) / 1e9);
            for (int k = 0; k < 3; k++) p[k] = d->rs_p[i][k] + d->rs_v[i][k] * dt;
            drop_q_spin(d->rs_q[i], d->rs_w[i], dt, q);
            memcpy(v, d->rs_v[i], 12), memcpy(w, d->rs_w[i], 12);
        } else {
            float h = (float)((d->rs_ns[i + 1] - d->rs_ns[i]) / 1e9), s = h > 0 ? (float)((T - d->rs_ns[i]) / 1e9) / h : 1;
            if (s > 1) s = 1;
            float s2 = s * s, s3 = s2 * s;
            float h00 = 2 * s3 - 3 * s2 + 1, h10 = s3 - 2 * s2 + s, h01 = -2 * s3 + 3 * s2, h11 = s3 - s2;
            for (int k = 0; k < 3; k++) {
                p[k] = h00 * d->rs_p[i][k] + h10 * h * d->rs_v[i][k] + h01 * d->rs_p[i + 1][k] + h11 * h * d->rs_v[i + 1][k];
                v[k] = d->rs_v[i][k] + (d->rs_v[i + 1][k] - d->rs_v[i][k]) * s;
                w[k] = d->rs_w[i][k] + (d->rs_w[i + 1][k] - d->rs_w[i][k]) * s;
            }
            float qa[4], qb[4];
            drop_q_spin(d->rs_q[i], d->rs_w[i], s * h, qa);
            drop_q_spin(d->rs_q[i + 1], d->rs_w[i + 1], -(1 - s) * h, qb);
            q_slerp(qa, qb, s, q);
        }
    }
    bool fast = objects_fast_only;
    objects_fast_only = false;
    uint64_t rb = actor_rb(d->actor);
    objects_fast_only = fast;
    if (!in_guest(rb) || !in_guest(LD64(rb + 0x78))) return;
    if (LD32(rb + 0x68) & 0x80000) rb_fix(c, rb, false);
    if (qok) {
        float mtx[12];
        drop_mtx_from_pose(p, q, mtx);
        rb_set_transform(c, rb, mtx);
    } else {
        uint64_t body = LD64(rb + 0x78);
        if (!rb_mem) rb_mem = (uint64_t)(uintptr_t)hle_alloc(0x80);
        if (!rb_mem) return;
        float cur[3], bp[3];
        drop_read_pos(d->actor, cur);
        memcpy(bp, (const void *)(uintptr_t)(body + 0x1a0), 12);
        for (int k = 0; k < 3; k++) bp[k] += p[k] - cur[k];
        memcpy((void *)(uintptr_t)(rb_mem + 0x50), bp, 12);
        Cpu saved = *c;
        c->x[0] = rb; c->x[1] = rb_mem + 0x50; c->x[2] = 1;
        guest_call(c, A_RB_SET_POSITION);
        *c = saved;
    }
    rb_set_linvel(c, rb, v);
    if (qok) rb_set_angvel(c, rb, w);
    d->moved_ns = now, d->resting = false;
    if (throwpath_log())
        LOG("[coop] throwpath copy %08x %s t %.3f at %.2f %.2f %.2f q %.2f %.2f %.2f %.2f\n", d->id, d->name,
            (now % 100000000000ull) / 1e9, p[0], p[1], p[2], q[0], q[1], q[2], q[3]);
}

// (102) A copy made while the original was still flying: once the game has made its physics body (a few frames after
// spawn_now), it gets the original's speed and flies the same arc (the update at rest corrects where it lands).
static void drop_kick(Cpu *c, struct Drop *d, uint64_t now) {
    if (now > d->kick_until_ns) {
        LOG("[coop] drops: the shared %s (id %08x) got no physics body in time: not thrown on\n", d->name, d->id);
        d->kick_until_ns = 0;
        return;
    }
    bool fast = objects_fast_only;
    objects_fast_only = false;
    uint64_t rb = actor_rb(d->actor);
    objects_fast_only = fast;
    if (!in_guest(rb) || !in_guest(LD64(rb + 0x78))) return;
    if (LD32(rb + 0x68) & 0x80000) rb_fix(c, rb, false);
    if (throwfix_on()) {
        uint64_t body = LD64(rb + 0x78);
        if (!rb_mem) rb_mem = (uint64_t)(uintptr_t)hle_alloc(0x80);
        if (in_guest(body) && rb_mem) {
            float kpos[3];
            memcpy(kpos, d->kick_pos, 12);
            if (smooth_throw_on() && d->kick_made_ns && now > d->kick_made_ns) {
                float kdt = (float)((now - d->kick_made_ns) / 1e9);
                if (kdt > 0.15f) kdt = 0.15f;
                for (int k = 0; k < 3; k++) kpos[k] += d->kick[k] * kdt;
                kpos[1] -= 4.9f * kdt * kdt;
                d->kick[1] -= 9.8f * kdt;
            }
            if (throwpose_on() && drop_quat_set(d->kick_rot)) {
                float mtx[12];
                drop_mtx_from_pose(kpos, d->kick_rot, mtx);
                rb_set_transform(c, rb, mtx);
                static unsigned kick_logs;
                if (kick_logs++ < 12)
                    LOG("[coop] drops: the shared %s (id %08x) kicked with its 6-DOF pose q %.2f %.2f %.2f %.2f, angvel %.1f %.1f %.1f\n",
                        d->name, d->id, d->kick_rot[0], d->kick_rot[1], d->kick_rot[2], d->kick_rot[3],
                        d->kick_angvel[0], d->kick_angvel[1], d->kick_angvel[2]);
            } else {
                float cur[3], bp[3];
                drop_read_pos(d->actor, cur);
                memcpy(bp, (const void *)(uintptr_t)(body + 0x1a0), 12);
                for (int k = 0; k < 3; k++) bp[k] += kpos[k] - cur[k];
                memcpy((void *)(uintptr_t)(rb_mem + 0x50), bp, 12);
                Cpu saved = *c;
                c->x[0] = rb; c->x[1] = rb_mem + 0x50; c->x[2] = 1;
                guest_call(c, A_RB_SET_POSITION);
                *c = saved;
            }
        }
    }
    rb_set_linvel(c, rb, d->kick);
    if (throwpose_on() && (d->kick_angvel[0] || d->kick_angvel[1] || d->kick_angvel[2]))
        rb_set_angvel(c, rb, d->kick_angvel);
    d->moved_ns = now, d->resting = false;
    LOG("[coop] drops: the shared %s (id %08x) thrown on at %.1f %.1f %.1f m/s (kick after %.0f ms)\n", d->name, d->id,
        d->kick[0], d->kick[1], d->kick[2], d->kick_made_ns && now > d->kick_made_ns ? (now - d->kick_made_ns) / 1e6 : 0.0);
    d->kick_until_ns = 0;
}

// Did a pick-up of a shared drop just bring this into our pouch? (gate.inc's pouch diff then leaves it alone.)
static bool drops_owns_gain(const char *name, uint64_t now) {
    for (int i = 0; i < 4; i++)
        if (drop_picked[i].at_ns && now - drop_picked[i].at_ns < 3000000000ull && !strcmp(drop_picked[i].name, name))
            return true;
    float me[3];
    drop_me(me);
    for (int i = 0; i < drop_n; i++)
        if (!strcmp(drops[i].name, name) && dist3(drops[i].pos, me) < DROP_NEAR_M) return true;
    return false;
}

static void drops_cook_cancel(const float me[3], uint64_t now) {
    if (!cooknodrop_on() || now >= drops_cook_until_ns) return;
    for (int k = 0; k < drop_pending_n; k++) {
        if (!strncmp(drop_pending[k].name, "Weapon_", 7)) continue;
        LOG("[coop] drops: %s x%d cooked in pot: not a drop\n", drop_pending[k].name, drop_pending[k].n);
        drop_pending[k--] = drop_pending[--drop_pending_n];
    }
    for (int i = 0; i < drop_n; i++) {
        struct Drop *d = &drops[i];
        if (!d->ours || !strncmp(d->name, "Weapon_", 7) || dist3(d->pos, me) > 4.5f) continue;
        if (!d->sent) {
            LOG("[coop] drops: our %s (id %08x) cooked in pot: not a drop\n", d->name, d->id);
            drop_forget(d), i--;
        } else if (now - d->made_ns < 2000000000ull) {
            LOG("[coop] drops: our %s (id %08x) cooked in pot: recalling drop\n", d->name, d->id);
            drop_gone_send(d, COOP_DROP_VANISHED);
            drop_forget(d), i--;
        }
    }
}

// (TREEDROP) our tree's drop: a new actor of a drop name, no HashId, near a tree we just hit or cut.
struct TreeDropSeen { uint64_t now; float me[3]; };
static void treedrop_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    struct TreeDropSeen *t = ctx;
    if (drop_by_actor(a) || actor_hash(c, a) || LD8(a + PROC_STATE) == 3) return;
    float p[3];
    drop_read_pos(a, p);
    uint32_t id = LD32(a + PROC_ID);
    int mute = -1;
    for (int k = 0; k < 8; k++) {
        if (treedrop_notes[k].until_ns < t->now || id <= treedrop_notes[k].ref) continue;
        float dx = p[0] - treedrop_notes[k].x, dz = p[2] - treedrop_notes[k].z;
        if (dx * dx + dz * dz > TREEDROP_NOTE_M * TREEDROP_NOTE_M) continue;
        if (treedrop_notes[k].mute) { mute = k; continue; }
        struct Drop *d = drop_new(a, name, true, t->now);
        d->tree = d->confirmed = true;
        LOG("[coop] drops: a tree we hit dropped %s (id %08x) at %.1f %.1f %.1f: shared at any distance\n", name, d->id, p[0],
            p[1], p[2]);
        return;
    }
    // (sim tq4) the game makes a tree's drop again where it lay when its Link comes back (~87 m; the original had gone
    // at ~200 m): by a shared one we have, it is deleted; by one we wait for, it becomes that one (none made).
    for (int i = 0; i < drop_n; i++) {
        struct Drop *d = &drops[i];
        if (!d->tree || strcmp(d->name, name) || d->actor == a || !drop_alive(d) || dist3(d->pos, p) > TREEDROP_SAME_M) continue;
        bool del = despawn_now(c, a, ACTOR_DELETE_REASON);
        LOG("[coop] drops: the game made a %s again at %.1f %.1f %.1f, by the shared one (id %08x): %s\n", name, p[0], p[1],
            p[2], d->id, del ? "deleted" : "delete refused");
        return;
    }
    for (int i = 0; i < drop_far_n; i++) {
        CoopDrop *e = &drop_far_q[i];
        if (!(e->flags & COOP_DROP_F_TREE) || strcmp(e->name, name) || dist3(e->pos, p) > TREEDROP_SAME_M) continue;
        struct Drop *x = drop_new(a, name, false, t->now);
        x->id = e->id, x->confirmed = x->sent = x->tree = true;
        LOG("[coop] drops: the game made a %s again at %.1f %.1f %.1f: it is the shared one (id %08x), none made\n", name, p[0],
            p[1], p[2], e->id);
        drop_far_ns[i] = drop_far_ns[drop_far_n - 1], drop_far_q[i] = drop_far_q[--drop_far_n];
        return;
    }
    for (int k = 0; k < 16 && mute < 0; k++) {
        float dx = p[0] - treedrop_muted[k].x, dz = p[2] - treedrop_muted[k].z;
        if (!treedrop_muted[k].ns || t->now - treedrop_muted[k].ns > TREEDROP_GONE_NS || strcmp(treedrop_muted[k].name, name) ||
            dx * dx + dz * dz > TREEDROP_MUTED_M * TREEDROP_MUTED_M)
            continue;
        bool del = despawn_now(c, a, ACTOR_DELETE_REASON);
        LOG("[coop] drops: the game made a %s again at %.1f %.1f %.1f, where we deleted one: %s\n", name, p[0], p[1], p[2],
            del ? "deleted" : "delete refused");
        return;
    }
    // (DRAGONPART) by our Link it may be one from his own bag (drops_frame tracks that one in a moment)
    if (dragon_part_name(name)) {
        if (dist3(p, t->me) < 4.0f || p[1] < -100.0f) return;
        struct Drop *d = drop_new(a, name, true, t->now);
        d->tree = d->confirmed = true;
        LOG("[coop] drops: a dragon lost %s (id %08x) at %.1f %.1f %.1f: shared at any distance\n", name, d->id, p[0], p[1], p[2]);
        return;
    }
    if (mute >= 0) {
        treedrop_muted_add(name, p);
        bool del = despawn_now(c, a, ACTOR_DELETE_REASON);
        LOG("[coop] drops: a tree another player cut fell here and our game dropped %s at %.1f %.1f %.1f: %s (the "
            "hitter's game shares its own)\n", name, p[0], p[1], p[2], del ? "deleted" : "delete refused");
    }
}
static void treedrop_scan(Cpu *c, uint64_t now) {
    bool any = false;
    for (int k = 0; k < 8; k++) any |= treedrop_notes[k].until_ns >= now;
    bool kept = false;  // (a tree's drop tracked or waited for: the game's own remakes looked for once a second)
    for (int i = 0; i < drop_n && !kept; i++) kept = drops[i].tree;
    for (int i = 0; i < drop_far_n && !kept; i++) kept = (drop_far_q[i].flags & COOP_DROP_F_TREE) != 0;
    for (int k = 0; k < 16 && !kept; k++) kept = treedrop_muted[k].ns && now - treedrop_muted[k].ns < TREEDROP_GONE_NS;
    static uint64_t last_ns;
    kept |= sw_on_c(DRAGONPART, &dragonpart_c);
    if ((!any && !kept) || !treedrop_on() || now - last_ns < (any ? 100000000ull : 1000000000ull)) return;
    last_ns = now;
    struct TreeDropSeen t = {now, {0}};
    drop_me(t.me);
    walk_actors(c, treedrop_name, treedrop_seen, &t);
}
static void drops_frame(Cpu *c) {
    static uint32_t area_was;
    static uint64_t poll_ns;
    uint64_t now = plat_now_ns();
    if (drops_dev) {
        drops_dev = 0;
        for (int i = 0; i < drop_n; i++) {
            struct Drop *d = &drops[i];
            LOG("[coop] drops: %08x %s %s actor %llx pid %u %s at %.1f %.1f %.1f%s%s%s base %d\n", d->id,
                d->ours ? "ours" : "copy", d->name, (unsigned long long)d->actor, d->pid, drop_alive(d) ? "alive" : "GONE",
                d->pos[0], d->pos[1], d->pos[2], d->confirmed ? " confirmed" : "", d->sent ? " sent" : "",
                d->resting ? " resting" : "", d->base);
        }
        LOG("[coop] drops: %d tracked, %d pending\n", drop_n, drop_pending_n);
    }
    char area[96];
    uint32_t here = local_in_world() ? local_area(area, sizeof area) : 0;
    if (!drops_on() || !here || here != area_was) {  // (a load / area change: the actors are gone)
        if (drop_n || drop_pending_n) LOG("[coop] drops: %d tracked items forgotten (area change / load)\n", drop_n);
        drop_n = 0, drop_pending_n = 0, drop_pouch_n = -1, area_was = here, drop_hold_n = 0, drop_far_n = 0;
        drops_cook_until_ns = 0;
        memset(&drop_pots_now, 0, sizeof drop_pots_now);
        memset(drop_held_was, 0, sizeof drop_held_was);  // (actor addresses are reused after a load)
        return;
    }
    if (drop_hold_n && !spawn_hold()) {  // (drops that came in during the spawn hold: made now)
        CoopDrop q[8];
        int n = drop_hold_n;
        memcpy(q, drop_hold_q, sizeof q);
        drop_hold_n = 0;
        for (int i = 0; i < n; i++) drops_ev(c, COOP_EV_DROP, (const uint8_t *)&q[i], (int)sizeof q[i]);
    }
    if (drop_far_n && !spawn_hold()) {  // (FARDROP) the ones we came close to: made now
        float me[3];
        drop_me(me);
        static uint64_t far_live_ns;
        bool far_live = now - far_live_ns >= TREEDROP_LIVE_NS;
        if (far_live) far_live_ns = now;
        for (int i = 0; i < drop_far_n; i++) {
            // (TREEDROP) one our Link is near, not made yet (made within DROP_MAKE_M): we are in its range, it stays
            // for the others (sim tq3: two leaves 25-35 m from B were lost when the hitter left)
            if ((drop_far_q[i].flags & COOP_DROP_F_TREE) && treedrop_on() && dist3(me, drop_far_q[i].pos) < TREEDROP_NEAR_M) {
                drop_far_ns[i] = now;
                if (far_live) {
                    CoopDrop e = drop_far_q[i];
                    e.flags = COOP_DROP_F_TREE | COOP_DROP_F_LIVE;
                    memset(e.vel, 0, sizeof e.vel), memset(e.angvel, 0, sizeof e.angvel);
                    if (coop_drop_ok(&e)) coop_net_send_event(COOP_EV_DROP, &e, sizeof e);
                }
            }
            if ((drop_far_q[i].flags & COOP_DROP_F_TREE) && now - drop_far_ns[i] > TREEDROP_KEEP_NS) {
                LOG("[coop] drops: the other player's %s (id %08x) not lying in any other game now: forgotten\n",
                    drop_far_q[i].name, drop_far_q[i].id);
                drop_far_ns[i] = drop_far_ns[drop_far_n - 1], drop_far_q[i--] = drop_far_q[--drop_far_n];
                continue;
            }
            if (dist3(me, drop_far_q[i].pos) > DROP_MAKE_M) continue;
            CoopDrop e = drop_far_q[i];
            drop_far_ns[i] = drop_far_ns[drop_far_n - 1], drop_far_q[i--] = drop_far_q[--drop_far_n];
            drops_ev(c, COOP_EV_DROP, (const uint8_t *)&e, (int)sizeof e);
        }
    }
    drops_throw_watch(c, now);
    treedrop_scan(c, now);
    drop_held_note(now);
    bool paused = local_paused(), polled = false;
    drops_race_frame(c, now, paused);
    float me[3], partner[3];
    int holding = -1;  // (our Link holds something in his hands: asked once per frame, only when needed)
    drop_me(me);
    bool need_throw_poll = false;
    if (throwfix_on())
        for (int i = 0; i < drop_n; i++)
            if (drops[i].ours && drops[i].flying && !drops[i].confirmed && now - drops[i].made_ns < 1000000000ull) {
                need_throw_poll = true;
                break;
            }
    if (now >= poll_ns || need_throw_poll) {
        if (now >= poll_ns) poll_ns = now + 250000000ull;
        drops_pouch_poll(now);
        polled = true;
    }
    if (cooknodrop_on()) {
        if (drops_cooking_active(c, me, now, &drop_pots_now, drop_pending_n, drop_n))
            drops_cook_until_ns = now + 1500000000ull;
        drops_cook_cancel(me, now);
    } else {
        memset(&drop_pots_now, 0, sizeof drop_pots_now);
    }
    if (polled && drop_pending_n) drops_pending_frame(c, now);
    drops_menu_watch(c, now, paused, polled);
    if (!polled && drops_watch_frame()) {  // (34) an item left Link's hands this frame: look for it now
        LOG("[coop] drops: an item we held left Link's hands: looking for it now\n");
        drops_pending_frame(c, now);
    }
    bool have_partner = drop_partner(partner);
    static int panelpick_c = -1;
    bool panel = drop_n && sw_on_c(PANELPICK, &panelpick_c) && lw_event_obj("Demo002_0");  // (PANELPICK)
    for (int i = 0; i < drop_n; i++) {
        struct Drop *d = &drops[i];
        bool alive = drop_alive(d);
        float p[3], prev[3];
        memcpy(prev, d->pos, 12);
        if (alive) drop_read_pos(d->actor, p);
        else memcpy(p, d->pos, 12);
        float dt = (float)((now - d->frame_ns) / 1e9), v = alive && dt > 0 ? dist3(p, prev) / dt : 0;
        d->frame_ns = now;
        if (d->kill_later && !paused && !d->kill_ns) d->kill_ns = now + 500000000ull;  // (placed by the game first)
        if (d->kill_later && d->kill_ns && now >= d->kill_ns) {  // (34) taken by the other player while our menu was open
            bool del = alive && despawn_now(c, d->actor, ACTOR_DELETE_REASON);
            LOG("[coop] drops: our %s (id %08x), picked up in the other game, %s after our menu closed\n", d->name,
                d->id, del ? "deleted here" : alive ? "could not be deleted" : "already gone");
            drop_forget(d), i--;
            continue;
        }
        if (d->kill_later) continue;
        if (d->taken_ns) {  // (PANELPICK) told already: the game takes the actor away with the panel
            if (panel) d->taken_ns = now;
            if (alive && now - d->taken_ns < 3000000000ull) continue;
            drop_forget(d), i--;
            continue;
        }
        if (alive) {
            if (d->ours) drops_throw_hit(d, prev, p, v);
            bool got_rb_vel = false;
            if (d->ours && throwfix_on()) {
                bool fast = objects_fast_only;
                objects_fast_only = false;
                uint64_t rb = actor_rb(d->actor);
                objects_fast_only = fast;
                float rv[3];
                if (rb && rb_get_linvel(c, rb, rv)) {
                    float rsp = sqrtf(rv[0] * rv[0] + rv[1] * rv[1] + rv[2] * rv[2]);
                    if (rsp > 0.1f || d->vel_samples > 0) {
                        if (d->vel_rb && d->vel_samples > 0 && rsp > 4.0f) {
                            float dvx = rv[0] - d->vel[0], dvz = rv[2] - d->vel[2];
                            d->vel_stable = (dvx * dvx + dvz * dvz) < 9.0f;  // (< 3 m/s horiz change: free ballistic flight)
                        } else {
                            d->vel_stable = false;
                        }
                        memcpy(d->vel, rv, 12);
                        d->vel_rb = true;
                        d->vel_samples++;
                        got_rb_vel = true;
                    }
                }
            }
            if (!got_rb_vel) {
                if (throwfix_on()) {
                    if (dt >= 0.012f && dt < 0.2f) {
                        for (int k = 0; k < 3; k++) d->vel[k] = (p[k] - prev[k]) / dt;
                        d->vel_samples++;
                    } else if (dt >= 0.2f) {
                        memset(d->vel, 0, sizeof d->vel);
                    }
                } else {
                    if (dt > 0.005f && dt < 0.2f)
                        for (int k = 0; k < 3; k++) d->vel[k] = (p[k] - prev[k]) / dt;
                    else memset(d->vel, 0, sizeof d->vel);
                }
            }
            if (throwfix_on()) {
                float vmax = (d->vel_rb && throwarc_on()) ? DROP_VEL_ARC_MAX : DROP_VEL_MAX;
                float sp = sqrtf(d->vel[0] * d->vel[0] + d->vel[1] * d->vel[1] + d->vel[2] * d->vel[2]);
                if (sp > vmax) {
                    float s = vmax / sp;
                    for (int k = 0; k < 3; k++) d->vel[k] *= s;
                }
            }
            memcpy(d->pos, p, 12);
            if (d->kick_until_ns) drop_kick(c, d, now);
            else if (!d->ours && d->rs_n) drop_replay(c, d, now);  // (THROWREPLAY)
            if (d->ours && d->flying && throwpath_log())
                LOG("[coop] throwpath ours %08x %s t %.3f at %.2f %.2f %.2f v %.1f\n", d->id, d->name,
                    (now % 100000000000ull) / 1e9, p[0], p[1], p[2], v);
            if (v > 0.3f) d->moved_ns = now, d->resting = false;
            else if (now - d->moved_ns > DROP_REST_NS) d->resting = true, d->flying = false;
        }
        float bone_d = alive ? drop_bone_dist(p) : 99, my_d = dist3(p, me);
        int32_t has = drop_pouch_count(drop_pouch_name(d->name));
        if (my_d > 3.0f) d->base = has;
        else if (has < d->base) d->base = has;
        // Picked up: gone, or on our Link's bones (a weapon picked up with empty hands stays the same actor), and the
        // pouch has more of it. (On our bones without a pouch gain: Link only stands over it, or caught a boomerang.)
        bool on_us = alive && bone_d < GEAR_NEAR_M;
        // (items held in the hands after "Hold" in the menu sit over Link's head, maybe farther than GEAR_NEAR_M from
        // the bones we track: while Link holds something, an item of ours within 1.6 m of his chest counts as held)
        float chest[3] = {me[0], me[1] + 1.0f, me[2]};
        // ((34) only above the hips: one just put down on the ground in front of Link while he still holds others -
        // AS GrabPut / GrabStand - is not in his hands)
        if (alive && d->ours && !d->sent && !on_us && dist3(p, chest) < 1.6f && (!dropearly_on() || p[1] > me[1] + 0.5f)) {
            if (holding < 0) {
                char all[256] = "";
                uint64_t pa = LD64(player_info_ptr() + 0x60);
                if (in_guest(pa)) as_list(c, pa, all, sizeof all);
                holding = strstr(all, "Grab") != NULL;
            }
            if (holding) on_us = true;
        }
        if (alive) d->held_last = on_us || (in_guest(LD64(player_info_ptr() + 0x60)) &&
                                            LD64(LD64(player_info_ptr() + 0x60) + 0x88) == d->actor);
        // (a copy's durability: written right after the creation it did not stick - the actor's first update sets the
        // item's default, 2300 seen for Weapon_Sword_002 - so it is written for its first 60 frames; a write
        // seconds later stuck until the pick-up, 2026-11-11. Whether the pouch then holds that value: NOT checked)
        if (alive && d->life_want >= 0 && d->life_frames < 60) {
            ST32(d->actor + DROP_LIFE_OFS, (uint32_t)d->life_want);
            if (d->wb_want.kind) wb_actor_set(d->actor, &d->wb_want);
            if (++d->life_frames == 60)
                LOG("[coop] drops: copy of %s: durability %d after 60 frames (wanted %d), bonus %08x\n", d->name,
                    (int)LD32(d->actor + DROP_LIFE_OFS), d->life_want, d->wb_want.kind);
        }
        if (alive && !strncmp(d->name, "Weapon_", 7)) d->life = (int32_t)LD32(d->actor + DROP_LIFE_OFS);
        // (PANELPICK, Salon 2026-12-22) The first of its kind opens the new-item panel (event Demo002_0): the pouch
        // has it at once, but its actor lies on where it was until the panel is closed, and only then was the pick-up
        // told. Told as the panel opens: the nearest one of that name; ours is then left alone until the game takes it away.
        // SAVAGEWIND_COOP_PANELPICK=0: off.
        bool panel_took = false;
        if (panel && alive && !on_us && my_d < 4.0f && !d->taken_ns && has >= 0) {
            int32_t in_pouch = pouch_count_of(drop_pouch_name(d->name));
            panel_took = in_pouch > d->base;
            for (int j = 0; j < drop_n && panel_took; j++)
                if (j != i && !strcmp(drops[j].name, d->name) && !drops[j].taken_ns && dist3(drops[j].pos, me) < my_d) panel_took = false;
        }
        if (!alive || on_us || panel_took) {
            int32_t now_has = pouch_count_of(drop_pouch_name(d->name));
            if (now_has > d->base && my_d < 4.0f) {
                bool one = !d->tree || treedrop_one();  // (TREEDROP without one world: our share, not sent)
                if (d->sent && one) drop_gone_send(d, COOP_DROP_PICKED);
                else if (d->sent) {
                    treedrop_gone_add(d->id);  // (the others' LIVE does not bring it back here)
                    LOG("[coop] drops: we picked up our share of the tree's %s (id %08x): the others keep theirs\n",
                        d->name, d->id);
                }
                else LOG("[coop] drops: we picked up our %s again (id %08x, never shared)\n", d->name, d->id);
                LOG("[coop] drops: picked up %s: pouch %d -> %d (its durability was %d)\n", d->name, d->base, now_has,
                    d->life);
                int k = 0;
                for (int j = 1; j < 4; j++) if (drop_picked[j].at_ns < drop_picked[k].at_ns) k = j;
                snprintf(drop_picked[k].name, sizeof drop_picked[k].name, "%s", d->name), drop_picked[k].at_ns = now;
                drop_picked[k].id = d->sent && one ? d->id : 0;
                if (panel_took) {
                    LOG("[coop] drops: %s (id %08x): its new-item panel is open here: told now, not when it closes "
                        "(PANELPICK)\n", d->name, d->id);
                    d->taken_ns = now;
                    for (int j = 0; j < drop_n; j++)
                        if (!strcmp(drops[j].name, d->name)) drops[j].base = now_has;  // (one gain, one pick-up)
                    continue;
                }
                drop_forget(d), i--;
                continue;
            }
        }
        if (!alive) {
            if (!d->gone_ns) d->gone_ns = now;
            if (drop_cooked(c, d)) continue;  // (COOKEDDROP)
            // (108) a thrown item that shattered in flight is deleted on the other screen quickly; a dropped one
            // waits a moment in case its actor is swapped for another.
            uint64_t gone_wait = d->ours && d->sent && d->flying ? 120000000ull : 1000000000ull;
            if (now - d->gone_ns < gone_wait) continue;  // (the pouch may change a moment later)
            // (34) a thrown weapon of ours that vanished in flight (play-test 3: a thrown Korok Leaf) broke / was put
            // away: no other actor to look for (it used to open a search that ended in a misleading "left the pouch")
            if (d->ours && !d->sent && d->flying) {
                LOG("[coop] drops: our thrown %s (id %08x) vanished in flight (broke / put away?): nothing to share\n",
                    d->name, d->id);
                drop_forget(d), i--;
                continue;
            }
            // An item of ours that vanished from Link's hands, not into the pouch: the game may have swapped it for a
            // new actor when it was put down / thrown ("Hold" from the menu): look for that one.
            if (d->ours && !d->sent && d->held_last && drop_pending_n < 8 && !drop_find_want(d->name)) {
                int k = drop_pending_n++;
                memset(&drop_pending[k], 0, sizeof drop_pending[k]);
                snprintf(drop_pending[k].name, sizeof drop_pending[k].name, "%s", d->name);
                drop_pending[k].n = 1, drop_pending[k].ref = d->pid, drop_pending[k].relook = true;
                drop_pending[k].first_ns = now, drop_pending[k].until_ns = now + DROP_PENDING_NS;
                LOG("[coop] drops: our %s (id %08x) left Link's hands as another actor? looking for it\n", d->name, d->id);
                drop_forget(d), i--;
                continue;
            }
            bool far_tree = d->tree && dist3(me, d->pos) >= TREEDROP_NEAR_M;  // (the game's own distance)
            if (d->ours && d->sent && !far_tree) drop_gone_send(d, COOP_DROP_VANISHED);
            else LOG("[coop] drops: %s %s (id %08x) gone here by itself%s\n", d->ours ? "our" : "the shared", d->name, d->id,
                     far_tree ? " (our Link far from it: still there for the others)" : "");
            drop_forget(d), i--;
            continue;
        }
        d->gone_ns = 0;
        // (34) dropped from the menu: the pouch confirms it when the menu closes; the 8 s below count from then
        if (d->ours && !d->confirmed && d->menu && paused) d->made_ns = now;
        // A throw the pouch never confirmed (a boomerang caught again?): forgotten after 8 s.
        if (d->ours && !d->confirmed && now - d->made_ns > 8000000000ull) {
            LOG("[coop] drops: our %s (id %08x) never left the pouch: not a drop\n", d->name, d->id);
            if (d->sent) drop_gone_send(d, COOP_DROP_VANISHED);  // (34: shown early - the other game deletes its copy)
            drop_forget(d), i--;
            continue;
        }
        if (on_us) continue;
        // (TREEDROP, sim tq11: a copy made next to a tree still standing here sank through the ground) put back where
        // it lies there - only a known rest spot: one made still falling was put back up into the tree crown each time
        // it landed, falling again and again (user's split 2026-12-10)
        if (d->tree && !d->ours && d->tree_rest && p[1] < d->tree_at[1] - 3.0f && d->tree_fixes < 5 && now - d->tree_fix_ns > 2000000000ull) {
            d->tree_fixes++, d->tree_fix_ns = now;
            drop_copy_move(c, d, d->tree_at, d->tree_rot, "sank through the ground");
            continue;
        }
        if (cooknodrop_on() && d->ours && strncmp(d->name, "Weapon_", 7) && drops_in_cookpot(&drop_pots_now, p)) {
            if (!d->sent) {
                LOG("[coop] drops: our %s (id %08x) in cooking pot: not a drop\n", d->name, d->id);
                drop_forget(d), i--;
                continue;
            } else if (now - d->made_ns < 2000000000ull) {
                LOG("[coop] drops: our %s (id %08x) in cooking pot: recalling drop\n", d->name, d->id);
                drop_gone_send(d, COOP_DROP_VANISHED);
                drop_forget(d), i--;
                continue;
            }
        }
        // Sent: at rest (protocol 32) or, with DROPEARLY (34), as soon as it is off our Link - a menu drop even before
        // the pouch confirms it; when it then comes to rest (or rests again somewhere else) its spot follows (UPDATE).
        bool early = dropearly_on();
        float off_m = early && p[1] < me[1] + 0.6f ? GEAR_NEAR_M : (smooth_throw_on() && d->throw_fast ? 0.65f : 0.8f);  // (on the ground at Link's feet: not on him)
        bool may = d->ours && (d->confirmed || (early && d->menu)) && (d->resting || early) && bone_d > off_m;
        if (throwfix_on() && may && !d->sent && !paused && !d->resting && !d->menu) {
            if (smooth_throw_on() && d->throw_fast && d->vel_rb) {
                // Immediate throw release detected in WeaponThrow AS with real RB velocity: send without 4-frame delay.
            } else if (throwarc_on() && d->flying) {
                // Wait until the thrown weapon is clear of Link's arm-swing arc (>= 2.2 m away) and in stable free
                // flight, capped at 180 ms so short/wall throws still send promptly.
                bool vel_ready = my_d >= 2.2f && d->vel_samples >= 4 && (!d->vel_rb || d->vel_stable);
                if (!vel_ready && now - d->made_ns < 180000000ull) may = false;
            } else {
                // Wait 3 frames (~50 ms) so a thrown weapon has left Link's arm-swing arc and is in free ballistic flight
                bool vel_ready = d->vel_samples >= 3;
                if (!vel_ready && now - d->made_ns < 100000000ull) may = false;
            }
        }
        bool send_new = may && !d->sent, send_upd = false, send_mid = false;
        if (may && d->sent && early && d->resting && !paused && d->updates < DROP_UPDATES_MAX)
            send_upd = d->sent_moving || dist3(d->sent_pos, p) > 1.0f;
        else if (smooth_throw_on() && may && d->sent && d->flying && !d->resting && !paused &&
                 (throwpose_on() ? d->sent_ns && now - d->sent_ns >= 50000000ull
                                 : (d->mid_updates < 4 && d->sent_ns && now - d->sent_ns >= 120000000ull)))
            send_mid = true;
        if ((send_new || send_upd || send_mid) && have_partner && (d->tree || dist3(partner, p) < DROP_SHARE_M)) {
            CoopDrop e;
            memset(&e, 0, sizeof e);
            e.id = d->id, e.area = d->area;
            memcpy(e.pos, p, 12);
            if (throwpose_on()) {  // (108) its 6-DOF pose: orientation and angular velocity
                drop_read_quat(d->actor, e.rot);
                uint64_t rb0 = actor_rb(d->actor);
                float av[3];
                if (in_guest(rb0) && rb_get_angvel(c, rb0, av))
                    for (int k = 0; k < 3; k++) {
                        float v = av[k] * 256.0f;
                        e.angvel[k] = (int16_t)(v > 32512.0f ? 32512 : v < -32512.0f ? -32512 : lrintf(v));
                    }
            }
            e.life = !strncmp(d->name, "Weapon_", 7) ? (int32_t)LD32(d->actor + DROP_LIFE_OFS) : -1;
            if (e.life < -1 || e.life > 10000000) e.life = -1;
            e.flags = send_mid ? (COOP_DROP_F_UPDATE | COOP_DROP_F_MOVING)
                               : send_upd ? COOP_DROP_F_UPDATE : d->resting && !paused ? 0 : COOP_DROP_F_MOVING;
            if (d->tree) e.flags |= COOP_DROP_F_TREE;
            if ((e.flags & COOP_DROP_F_MOVING) && !paused && dropvel_on())  // (102) the copy flies on with it
                for (int k = 0; k < 3; k++) e.vel[k] = isfinite(d->vel[k]) ? fmaxf(-60.0f, fminf(60.0f, d->vel[k])) : 0;
            snprintf(e.name, sizeof e.name, "%s", d->name);
            struct WBonus wb;
            if (wb_actor_get(d->actor, d->name, &wb)) wb_pack(e.name, sizeof e.name, &wb, 1);  // (WEAPONBONUS, #176)
            bool ok = coop_net_send_event(COOP_EV_DROP, &e, sizeof e);
            if (ok) {
                if (send_mid) d->mid_updates++;
                else if (send_upd) d->updates++;
                d->sent = true, d->sent_moving = (e.flags & COOP_DROP_F_MOVING) != 0, d->sent_ns = now;
                memcpy(d->sent_pos, p, 12);
            }
            if (send_mid)
                ;  // (quiet mid-flight steering update)
            else if (send_upd)
                LOG("[coop] drops: our %s (id %08x) came to rest at %.1f %.1f %.1f: %s\n", d->name, d->id, p[0], p[1], p[2],
                    ok ? "told them (update)" : "update NOT sent (queue full)");
            else
                LOG("[coop] drops: our %s (id %08x, durability %d) %s at %.1f %.1f %.1f (vel %.1f %.1f %.1f m/s%s), %.0f m from the other player: %s\n",
                    d->name, d->id, e.life,
                    d->menu && paused ? "dropped from the menu (still open), hangs" : e.flags ? "left our Link, now" : "lies",
                    p[0], p[1], p[2], e.vel[0], e.vel[1], e.vel[2], d->vel_rb ? " rb" : "", dist3(partner, p),
                    ok ? "told them" : "NOT sent (queue full)");
        }
        // (TREEDROP) still lying here: told every TREEDROP_LIVE_NS, so a game without it keeps it / makes it.
        if (d->tree && treedrop_on() && have_partner && (d->sent || !d->ours) && d->resting && !paused &&
            now - d->live_ns >= TREEDROP_LIVE_NS) {
            CoopDrop e;
            memset(&e, 0, sizeof e);
            e.id = d->id, e.area = d->area, e.flags = COOP_DROP_F_TREE | COOP_DROP_F_LIVE;
            memcpy(e.pos, p, 12);
            drop_read_quat(d->actor, e.rot);
            e.life = !strncmp(d->name, "Weapon_", 7) ? (int32_t)LD32(d->actor + DROP_LIFE_OFS) : -1;
            if (e.life < -1 || e.life > 10000000) e.life = -1;
            snprintf(e.name, sizeof e.name, "%s", d->name);
            if (coop_drop_ok(&e)) coop_net_send_event(COOP_EV_DROP, &e, sizeof e);
            d->live_ns = now;
        }
    }
}
