// Part of runtime/coop.c (included there, same translation unit): shared enemies: actor list, one health bar, run-time enemies, thaw, hit reaction.
// ---- shared world, Phase 0 list the live actors with a stable key.
// Every process (actor or not) has a pooled proc unit (actor+0x68) in one ring list: the node is at unit+0x10
// (prev, next), the unit holds the id at +0x40 and the live process at +0x48 (see avatar_alive). Walking the ring
// from the player's own unit visits every live process. Only actors are listed (the game's own type test:
// proc->vtable[0x10](proc, FUN_710056b6d0()), as FUN_7101173368 does). A placed actor's map object is at +0x7c8;
// FUN_710128d5b8(mapobj + 0x28, &u32, &SafeString "HashId") reads its HashId from the map data, which is the same
// on every copy of the game: the shared key.
#define A_ACTOR_TYPE 0x700056b6d0ull   // returns the Actor type info for the isA test
#define A_BYML_GET_U32 0x700128d5b8ull  // bool f(byml iterator *, u32 *out, SafeString *key)
#define A_STR_HASHID 0x7001626a71ull    // "HashId"
#define A_SAFESTRING_VT 0x7001bc32c8ull // the SafeString vtable FUN_7100d4e648 uses for its key
#define UNIT_NODE 0x10
#define ACTOR_MAPOBJ 0x7c8
static struct { volatile int pending; char filter[64]; float radius; } actlist;
// `coop call <fn> [x0 [x1 [x2 [x3]]]]`: dev test, runs one game function on the game thread and logs x0.
static struct { volatile int pending; uint64_t fn, x[4]; } devcall;
static uint64_t actlist_mem;  // guest scratch: out u32 at +0, SafeString key at +0x10 (reset on reboot)

// A placed actor's map HashId (0: none, e.g. spawned at run time).
static uint32_t actor_hash(Cpu *c, uint64_t a) {
    uint64_t mo = LD64(a + ACTOR_MAPOBJ);
    if (!in_guest(mo)) return 0;
    boot_mem(&actlist_mem, 0x40);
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

static float actor_dist(uint64_t a, const float me[3], float p[3]) {
    p[0] = *(float *)(uintptr_t)(a + ACTOR_MTX + 0x0c), p[1] = *(float *)(uintptr_t)(a + ACTOR_MTX + 0x1c);
    p[2] = *(float *)(uintptr_t)(a + ACTOR_MTX + 0x2c);
    float dx = p[0] - me[0], dy = p[1] - me[1], dz = p[2] - me[2];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

// Call fn for every live actor (game thread). want(name) filters by name before the type test (cheap). Returns the
// number of live processes seen, or -1 without a player.
typedef void (*ActorFn)(Cpu *c, uint64_t actor, const char *name, void *ctx);
static int walk_actors(Cpu *c, bool (*want)(const char *name), ActorFn fn, void *ctx) {
    uint64_t pinfo = player_info_ptr(), pa = pinfo ? LD64(pinfo + 0x60) : 0;
    uint64_t start = in_guest(pa) ? LD64(pa + PROC_UNIT) : 0;
    if (!in_guest(start)) return -1;
    Cpu saved = *c;
    guest_call(c, A_ACTOR_TYPE);
    uint64_t actor_type = c->x[0];
    *c = saved;
    int seen = 0;
    uint64_t u = start, unit_vt = LD64(start);
    for (unsigned step = 0; step < 16384; step++) {
        uint64_t next = LD64(u + UNIT_NODE + 8);
        // The ring also passes through the manager's list head, which is no unit: its "actor" field is garbage (a
        // call through it crashed both test games, 2026-11-07). Units all share the first word (vtable).
        uint64_t a = LD64(u) == unit_vt ? LD64(u + UNIT_ACTOR) : 0;
        if (in_guest(a) && LD32(u + UNIT_ID) == LD32(a + PROC_ID) && LD8(a + PROC_STATE) != 3) {
            seen++;
            char name[64];
            snprintf(name, sizeof name, "%.63s", (const char *)(uintptr_t)(a + 0x1c));
            uint64_t vt = LD64(a), isa = vt >= 0x7000000000ull && vt < 0x7100000000ull ? LD64(vt + 0x10) : 0;
            if ((!want || want(name)) && isa >= 0x7000000000ull && isa < 0x7003000000ull) {  // (main module code)
                c->x[0] = a; c->x[1] = actor_type;
                guest_call(c, isa);
                bool is_actor = c->x[0] & 1;
                *c = saved;
                if (is_actor) fn(c, a, name, ctx);
            }
        }
        if (!in_guest(next)) break;
        u = next - UNIT_NODE;
        if (u == start) break;
    }
    return seen;
}

static void list_one(Cpu *c, uint64_t a, const char *name, void *ctx) {
    unsigned *listed = ctx;
    float p[3], d = actor_dist(a, (const float *)(uintptr_t)(player_info_ptr() + 0x88), p);
    if (d > actlist.radius || (actlist.filter[0] && !strstr(name, actlist.filter))) return;
    LOG("[coop] actor %-32s hash %10u  at %8.1f %7.1f %8.1f  %5.1f m  (%llx)\n", name, actor_hash(c, a), p[0], p[1],
        p[2], d, (unsigned long long)a);
    (*listed)++;
}

static void list_actors(Cpu *c) {
    unsigned listed = 0;
    int seen = walk_actors(c, NULL, list_one, &listed);
    if (seen < 0) { LOG("[coop] actors: no player\n"); return; }
    LOG("[coop] actors: %u listed (%d live processes; filter \"%s\", within %.0f m)\n", listed, seen, actlist.filter,
        actlist.radius);
}

// ---- shared world, Phase 1: one enemy, one health bar.
// Enemies are matched by their map HashId. Each side keeps the running total of damage its own player dealt to each
// enemy (life drops we did not cause) and sends it; both set the life to start - own - peer's total. Writing the life
// is enough for the game to run the real death (seen: the plateau Bokoblin died and dropped its horn). Life: s32 at
// actor+0x848 (the enemy vtable's slot 0x2b8 returns that address).
// Position (Phase 2): the host runs the real enemy and sends where it is; the guest switches its copy's AI off with
// the game's own skip-AI bit (byte actor+0x518, bit 0x40: the actor job 0x700151f9d4 then does not call the AI root
// actor+0x558) and moves it there every frame: physics body position and rotation (*(*(actor+0x198)+0x920) + 0x1a0,
// + 0x1d0/0x1e0; the game derives the matrices). No fresh host position (the host does not have it loaded): own AI.
#define ENEMY_LIFE 0x848
#define ENEMY_FLAGS 0x518
#define ENEMY_SKIP_AI 0x40u
#define ENEMY_FOLLOW_MAX_AGE 1.0  // s: older host data and the guest's copy runs its own AI again
#define ENEMY_SCAN_NS 2000000000ull
#define ENEMY_RADIUS 120.0f
// Enemies remembered (totals of damage, positions). It used to be COOP_ENEMY_MAX (16) and never forgot one: after
// 16 different enemies in a session, no new enemy was shared at all. Now: 256, the packet carries the 16 most
// useful (enemies_frame), and a full table forgets the longest-unseen untouched enemy.
#define ENEMY_TABLE 256
#define FOLLOW_MAX 32
static volatile uint64_t follow_actor[FOLLOW_MAX];  // guest: copies following the host (read by job threads)
// (ENEMYLOOK, for enemy_look_job on the job threads; rebuilt with follow_actor each frame) the following copies whose
// look-at we solve: actor, its vtable and look-at object as recorded when it began to follow, whether a request is on.
static volatile uint64_t look_pub_actor[FOLLOW_MAX], look_pub_vt[FOLLOW_MAX], look_pub_obj[FOLLOW_MAX];
static volatile uint8_t look_pub_req[FOLLOW_MAX];
// (FARDEATH, enemies_frame.inc enemy_death_share / gate.inc world_event) SAVAGEWIND_COOP_FARDEATH=0: off.
static bool fardeath_on(void) {
    static int on = -1;
    return sw_on_c(FARDEATH, &on);
}
// (FARDEATH) enemies the partner killed while their copy here existed but was not set up (life 1, far): removing
// that copy did not help (probe_fardeath, 2026-12-02: the game placed it again from its loaded map object), so it
// dies the game's way (life 0) as soon as the game sets it up here (enemies_frame.inc).
static uint32_t fardead_hash[64];
static int fardead_n;
static void fardead_add(uint32_t h) {
    for (int k = 0; k < 64; k++) if (fardead_hash[k] == h) return;
    fardead_hash[fardead_n++ & 63] = h;
}
static bool fardead_take(uint32_t h) {
    for (int k = 0; k < 64; k++) if (h && fardead_hash[k] == h) { fardead_hash[k] = 0; return true; }
    return false;
}
static struct Enemy {
    uint32_t hash;
    uint64_t actor, unit;  // 0: not loaded here now (dead, unloaded, or not seen yet since a load)
    uint32_t unit_id;
    uint32_t elem_native, elem_remote, elem_shown, elem_unit_id;
    uint32_t elem_send, elem_recent;  // (2026-11-20) flags sent = native + any started in the last ELEMFOE_HOLD_NS
    uint64_t elem_recent_ns;
    uint64_t elem_status;
    bool ice_held;
    float ice_frame;
    int32_t base;          // its full life (the highest seen)
    int32_t last;          // the life we last saw or wrote
    bool life0_seen;       // (REVIVE) the game showed life 0 since its last life (so a full life is a new one)
    uint32_t own;          // damage our player dealt (running total, sent to the peer)
    uint32_t applied_remote;  // the peer's total last applied (for the log)
    uint64_t inject_ns;       // owner: when the peer's last damage was injected as a hit (0: none pending)
    bool knock_head;          // (STALKNOCK) the Stal body still had its skull linked when the knock went in
    uint64_t stalwait_said_ns;  // (STALWAIT) last log line
    bool mine;                // this side runs its AI now (the other side's copy follows ours)
    bool guest_runs;          // host's decision: the guest's player is nearer, the guest runs it
    bool busy_take;           // (ENEMYEVENT) host took this back from a busy guest: may go back without a host body
    uint64_t owner_ns;        // host: when guest_runs last changed (hysteresis)
    int8_t owner_pid;         // (58, host) which guest runs it while guest_runs (the partner with two players)
    int8_t cand_pid;          // (58, host) the guest the distance rule weighs against us (nearest world guest)
    uint64_t cand_ns;         // (58, host) when cand_pid / owner_pid last changed
    uint64_t no_handoff_until;  // host: a hand-over to the guest failed (no position came back): not before this
    bool aggro_handoff;         // host: the guest got it because its player hit it (aggro rule)
    int8_t fail_pid;            // (HANDFAIL, host) the guest a hand-over last failed with (sent no position)
    uint64_t fail_until;        // (HANDFAIL, host) that guest is not handed this enemy before this
    uint64_t swaphold_log_ns;   // (SWAPHOLD) last "last pose kept" log line
    bool dormant_said;          // (DORMANT) "not set up here yet" logged
    bool snx_eyeout;            // (STALNOXEYE) a Stalnox body with its eye out (life 1) last frame
    bool following;        // guest: AI off, moved to the host's position
    float shown[3];        // guest: where we put it last frame (smoothed toward the host's position)
    char playing[32];      // guest: the host's AS we last told the copy to play
    char own_as[32];       // (2026-11-14, wake) the AS our own AI had chosen when the copy started following
    char stuck_as[32];     // (STUCKWAKE) the mirrored AS it showed when this side took it over ("": not watched)
    uint64_t stuck_ns;     // (STUCKWAKE) since when
    int stuck_step;        // (STUCKWAKE) what was tried
    uint64_t wake_ns;      // (wake) when this side took it over with a replayed hit (0: no wake check pending)
    int wake_tries;        // (wake) extra hits injected because it still slept after the take-over
    bool wake_battle;      // (2026-11-14, softlock) taken over mid-fight: an idle AS counts as "asleep" in the check
    uint64_t follow_ns;    // (softlock) when this copy started following (own_as is only fresh just after that)
    uint64_t held_ns;      // (CARRYOWN, #118 bug 10) our player held this copy last (0: never)
    uint64_t noticed_ns;   // (NOTICE) when this following copy noticed our Link by itself (0: not)
    uint64_t echo_log_ns;  // (ALERTSWAP) last "an echo" log line
    char played_prev[32];  // (NOTICE) the AS we told it to play before `playing`
    char body_src[32];     // (BODYSLOT) the host's slot-0 AS we last derived slot 1 from
    char body_as[40];      // (BODYSLOT) the slot-1 AS we play for it ("" while trying)
    int body_try;          // (BODYSLOT) times body_as was put back since it was chosen (trace lines)
    uint64_t rise_ns;      // (STALRISE) when a buried Stal body here was last told to rise
    int rise_n;            // (STALRISE) rise tries since it was last up here
    uint64_t fight_ns;     // (softlock, host) when the side running it last showed a battle AS
    uint64_t alert_ns;     // (ALERTSWAP, host) since when it shows only alert ASes (0: not alerted)
    uint64_t alarm_ns;     // (LOOKOUT, host) a lookout: when the side running it last showed an alarm AS
    uint64_t armor_log_ns; // (ARMORAIM) last log line
    bool tgt_partner;      // (2026-11-14, target) we run it and point it at the other player's avatar
    uint64_t tgt_lost_ns;  // (LOSTAIM) since when, steered at the avatar, it shows only alert ASes (0: not)
    uint64_t tgt_avoid_until;  // (LOSTAIM) until then it is not steered at the avatar again
    float face_pre, face_job, face_jobs[6];  // (FACECHECK) largest facing error of the copy (deg) before job 0 / after a job / after job i
    uint64_t face_log_ns;      // (FACECHECK) last check
    uint64_t tgt_av;       // (n4) which remote avatar (the partner's or, MULTITARGET, an extra player's)
    int tgt_pid;           // (n4) and that player's id
    uint64_t tgt_ns, tgt_log_ns;
    uint64_t tgt_set_ns;   // (softlock) when we last wrote the avatar as its target
    uint64_t octo_wake_ns; // (Octoroks) when we last gave it our Link as target to keep it awake
    uint64_t octo_atk_ns;  // (Octoroks) when its last attack got the avatar as target
    unsigned tgt_overrides;  // (softlock) times the AI had put its own target back since the last log line
    float tgt_bias, tgt_score;  // (2026-11-15, threat) random lean toward the partner (m) / last score (partner - ours)
    uint64_t tgt_bias_until;    // (threat) when the lean is rolled again
    uint64_t tgt_wait_ns;       // (SWITCHHOLD) when a change of target first waited for the attack to end (0: none)
    uint64_t tgt_battle_ns, tgt_as_ns;  // (threat) when it last showed a battle AS here / when that was last read
    float rot[4];          // guest: the host's body rotation (quaternion x y z w) last written
    uint64_t body;         // guest: the copy's physics body found by enemy_follow this frame (used by enemy_reapply)
    uint64_t seen_ns;      // last frame it was loaded here (eviction: the table forgets the longest-unseen first)
    uint64_t hurt_ns;      // when our player last hurt it (sent first for a while: see enemies_frame)
    uint64_t peer_hit_ns;  // (2026-11-14, aggro) when the other player's damage total last rose
    uint64_t swap_ns;      // (0.1.1, FIGHTSWAP, host) since when the other player is clearly the nearer one in a fight
    uint32_t own_base, remote_base;  // (0.1.1, REVIVE) both damage totals when it last came back to life (Stalkoblin)
    bool remote_known;     // the peer's total was read once since it was attached (a first read is no new hit)
    bool animal;           // (2026-11-16, ANIMALS) a wild animal shared like an enemy (no targets, no wake kicks)
    bool spawned;          // created by the game at run time (no HashId): hash is a co-op id (COOP_ENEMY_SPAWNED)
    bool native;           // spawned: our game created it (we run it); else it is our copy of the peer's
    bool dead;             // spawned copy: it died here (never created again)
    uint64_t retry_ns;     // spawned copy: no new creation attempt before this
    uint64_t born_ns;      // spawned copy: when we created it (its life reads 1 until the game initialises it)
    float born_pos[3];     // (STALNIGHT) where a run-time Stal copy was spawned (its _Head spawns 1 m above this)
    int32_t raw;           // (ENEMYHP) its full life in the game's own units (the highest seen before scaling)
    uint32_t hp_pct;       // (ENEMYHP) the life percent this actor's life was raised to (0: not yet, a new actor)
    bool look_req;        // (ENEMYLOOK) follower: the owner's enemy looks at a player (request kept on)
    uint64_t look_who;     // (ENEMYLOOK) follower: whom the copy's look-at points at now (for the log)
    uint64_t look_vt, look_o;  // (ENEMYLOOK) follower: its actor's vtable and look-at object when it began to follow
    bool mtx_follow;       // (MTXPOS) follower: no body found, the copy is moved by its actor matrices
    float mtx_off[3];      // (MTXPOS) follower with a body: its body position minus its matrix position
    char own_log_as[24];   // (issue #5) a Stal body/head we run: its last AS written to the log
    uint64_t stalhit_ns;   // (issue #5, STALHIT) a following Stal body got the partner's hit: its own AI runs a while
    uint64_t apart_ns;     // (STALAPART) a following Stal body was knocked apart here with the runner's: own AI meanwhile
    uint64_t glide_ns;     // (SKULLGLIDE) since then it rolls over to theirs at a capped speed instead of jumping
    float glide_last[3], glide_max; int glide_frames;  // (SKULLGLIDE log: the actor's biggest move in one frame)
                           // (a head: thrown here by its body's real collapse then; left to the game for a moment)
    bool apart_pending;    // (STALAPART) the knock-apart hit waits for the copy's hit receiver (made once its AI runs)
    char apart_as[24];     // (STALAPART, log) our own AS while apart
    uint64_t apart_skip_ns;  // (STALAPART) the knock did not take here then: no new try for a while
    bool apart_took;       // (STALAPART) our own AS went to the falling-apart ones after the hit
    uint64_t apart_try_ns; // (STALAPARTRETRY) the last knock-apart try (0: none yet since the apart began)
    bool down_copy;        // (DOWNCOPY) apart_ns is a knock-down here (not a Stal falling apart): see enemies_frame.inc
    uint64_t down_plus_ns; // (DOWNLIFE, #95) enemy_inject_down added +1 life for its 1-damage hit then (0: no)
    uint8_t hk_kind, hk_pow;  // (HITKIND) the last received hit our own player's attack left in its receiver
    uint64_t hk_seen_ns, hk_send_ns;  // (HITKIND) when it was seen / when it raised our damage total (sent 0.6 s)
    uint64_t dthrow_ns, dthrow_still_ns;  // (DEATHTHROW) our copy died while following: since then / the runner's still
    float dthrow_last[3];  // (DEATHTHROW) the runner's last position seen
    bool dthrow_logged;
    uint64_t erag_killed_ns;  // (ENEMYRAG) our own player's hit killed our copy then (its real throw is here: we send it)
    uint64_t erag_wait_ns;  // (ENEMYRAG) a lethal partner hit waits here for the runner's ragdoll pose (life not yet 0)
    uint64_t down_end_ns;  // (DOWNEASE, #95) the copied knock-down ended then: the follow eases to the owner's pose
    uint64_t peer_dead_ns; // (PEERKILL, #95) the partner's game said it died there right after their hit: dies here too
    uint64_t react_ns;     // (HITREACT, #95) follower: a damage total rose then; its hit-reaction AS restarts once
    bool skull_off;        // (STALSKULL) this head copy was unlinked from its body here (link saved in skull_link)
    uint8_t skull_link[16];
    uint64_t skull_body;   // (STALSKULL) the body actor it was unlinked from
    uint64_t skull_seen_ns;  // (STALSKULL) when the other side last sent its loose skull
    uint8_t keep_link[16];   // (STALAPART) a head: the link its following body here last held it by (weak copy)
    uint64_t keep_body, keep_ns;  // (STALAPART) ... that body's actor, and when it last held it
    uint64_t skulldie_ns;  // (STALSKULLDIE) the other player broke this loose skull we run: life 0 written then
    uint64_t skullbroke_ns;  // (STALSKULLHIT) a head: when it was broken here or on the other side (its body stays down)
    uint64_t stalgone_ns;  // (STALSKULLDIE) a body copy with no skull: the runner's died for good then (removed 2.5 s on)
    uint64_t wake_buried;  // (STALWAKE) the buried map actor left asleep under an awake replacement
    uint64_t gone_ns;      // (STALRESET) when our copy went while alive, the other side's up (0: not like that)
    float gone_pos[3];     // (STALRESET) where it went
    uint64_t stalreset_ns; // (STALRESET) when our copy came back reset (buried) that way: flag sent a while
    uint64_t stalkill_ns;  // (STALRESET/STALNIGHT) when ours was last killed for the other side's reset / Die
    uint64_t deadwait_ns;  // (STALDEADWAIT) since when ours stands in DeadCheckWait (0: not)
    uint64_t extra_for;    // (EXTRAENEMIES) the actor of this placed enemy whose extra copies were made (0: none)
    uint64_t stal_keep_last_ns;  // (STALNIGHT) last frame STALFATE kept life > 0 on a following copy (anti-loop)
    uint64_t hitfx_ns;     // (HITFX) last partner-hit XLink spark/sound trigger (rate-limited)
    uint32_t hitfx_remote; // (HITFX) remote damage total last shown with sparks/sound (prevents repeat loops)
    char name[48];
} enemies[ENEMY_TABLE];
static int enemy_count;

// (#80, SAVELOADHP) Loading a save brought the enemies back to their start but not their health: the damage totals
// (ours and the partner's, kept for the whole session) were applied again to the reloaded copy (a player's log: the
// plateau Bokoblin re-attached 13/13 with own damage 12, set to 1). A load rewinds the loader's world, so the damage
// counted until then is forgotten here: both bases move to the current totals (the totals sent stay as they are; the
// other game keeps its own view until it loads too). When both players load, both start from full health again.
// Kills are not touched (SESSIONKILLS). SAVAGEWIND_COOP_SAVELOADHP=0: old behaviour.
// (LOADKILLS, GitHub #85: an enemy killed after the save came back at its spawn after the load and died at once) With the host's save rule on, every player loads the host's save together, so the whole
// group's world rewinds: kills made since that save are undone for everyone. The session's kill list (SESSIONKILLS,
// gate.inc) is meant for a player who loads alone; it set those kills again after the load and the enemy died as
// soon as it was set up. It is forgotten now when the host's save rule is on. SAVAGEWIND_COOP_LOADKILLS=0: kept.
// (LOADHOLD, GitHub #85: an enemy provoked before the load did not go back to its place after it) Right after the host's load it handed a nearby enemy to the guest, whose game had not
// loaded yet: the host's reloaded enemy then followed the guest's old, provoked one. After our load the host keeps
// every enemy until each guest's world went away and came back (its load), +3 s, or 30 s at most.
// SAVAGEWIND_COOP_LOADHOLD=0: off.
static bool hostsave_on(void);
static void sk_clear(const char *why);
#define LOADHOLD_SETTLE_NS 3000000000ull
#define LOADHOLD_MAX_NS 30000000000ull
static struct { uint64_t load_ns; uint32_t players; bool out[COOP_MAX_PLAYERS]; uint64_t back_ns[COOP_MAX_PLAYERS]; } eload;
static int loadhold_c = -1;
// (host, each frame from enemies_frame) watch every guest's world flag after our load: its load takes it away
static void enemy_load_watch(uint64_t now) {
    if (!eload.load_ns || !coop_net_is_host() || !sw_on_c(LOADHOLD, &loadhold_c)) return;
    // (the players at the load's start: our own load stops their packets, so a player can drop out of the live list)
    uint32_t players = eload.players | coop_net_players(5.0);
    bool any_out = false, all_back = true;
    for (int g = 1; g < COOP_MAX_PLAYERS; g++) {
        if (!(players & (1u << g))) continue;
        CoopState rs;
        double age = 99;
        coop_net_view(g);
        bool in = coop_net_get_remote(&rs, &age) && age <= 1.0 && (rs.flags & COOP_FLAG_IN_WORLD);
        coop_net_view(-1);
        if (!in) {
            if (!eload.out[g]) LOG("[coop] enemies: player %d is loading too\n", g);
            eload.out[g] = true, eload.back_ns[g] = 0;
        } else if (eload.out[g] && !eload.back_ns[g]) {
            eload.back_ns[g] = now;
        } else if (!eload.out[g] && !reload_guard()) {
            // (in the world once our own load is over: it got the load message when ours began, so its load is
            // done too; seen in testing: a guest's load fits inside the host's, which never sees it away)
            LOG("[coop] enemies: player %d is in the world after our load\n", g);
            eload.out[g] = true, eload.back_ns[g] = now;
        }
        if (eload.out[g]) {
            any_out = true;
            if (!eload.back_ns[g] || now - eload.back_ns[g] <= LOADHOLD_SETTLE_NS) all_back = false;
        }
    }
    if (any_out && all_back && !reload_guard()) {
        eload.load_ns = 0;
        LOG("[coop] enemies: load hold over: every player loaded too; enemies may change hands again\n");
    } else if (now - eload.load_ns > LOADHOLD_MAX_NS) {
        eload.load_ns = 0;
        LOG("[coop] enemies: load hold over (time cap)\n");
    }
}
// (host, per enemy) still holding enemies for guest gid after our load
static bool enemy_load_hold(int gid, uint64_t now) {
    if (!eload.load_ns || gid < 0 || gid >= COOP_MAX_PLAYERS || !sw_on_c(LOADHOLD, &loadhold_c))
        return false;
    if (reload_guard()) return true;
    return !(eload.back_ns[gid] && now - eload.back_ns[gid] > LOADHOLD_SETTLE_NS);
}
// (DEATHKEEP, Salon 2026-12-24: guest died in front of Ganon and came back beside host with Ganon reset to 5000 HP)
// A Game Over reload after our own death is ours alone: the other player's world goes on with damage dealt so far.
// SAVAGEWIND_COOP_DEATHKEEP=0: off.
static bool death_load_alone(void) {
    static int on_c = -1;
    CoopState rs;
    double age = 99;
    return sw_on_c(DEATHKEEP, &on_c) && revive.pending && coop_net_get_remote(&rs, &age) && age < 3.0 &&
           (rs.flags & COOP_FLAG_IN_WORLD);
}
static void enemies_save_loaded(void) {
    if (death_load_alone()) {
        LOG("[coop] reload: after our own death, the other player's world goes on: the damage dealt so far still counts\n");
        return;
    }
    static int kills_c = -1;
    if (hostsave_on() && sw_on_c(LOADKILLS, &kills_c)) sk_clear("everyone loads the host's save");
    if (coop_net_is_host() && sw_on_c(LOADHOLD, &loadhold_c)) {
        memset(&eload, 0, sizeof eload);
        eload.load_ns = plat_now_ns();
        eload.players = coop_net_players(5.0);
        for (int i = 0; i < enemy_count; i++) enemies[i].guest_runs = false;
        LOG("[coop] enemies: a load: the host keeps every enemy until the other players have loaded too\n");
    }
    static int on_c = -1;
    if (!sw_on_c(SAVELOADHP, &on_c)) return;
    // The partner's totals are cut at coop_net (also for enemies not in our table yet: a copy we first meet after the
    // load must not take the old damage either), so what remote_damage returns starts again from 0 here.
    int nr = coop_net_damage_forget(), n = 0;
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        if (e->own != e->own_base) n++;
        e->own_base = e->own, e->remote_base = 0, e->applied_remote = 0, e->hitfx_remote = 0;
    }
    LOG("[coop] reload: damage dealt before the load is forgotten here (ours on %d enemies, the others' on %d)\n", n, nr);
}
static volatile int enemy_report;  // `coop enemies`: log the table on the game thread
static uint64_t enemy_scan_ns;
static uint32_t enemy_area;

// (2026-11-16: sync the objects and things in the overworld, little animals and such)
// Placed wild animals (map HashId) are shared like enemies: the nearer player's game runs the animal, the other
// game's copy follows its body and AS, and the kill is shared (life totals). Not shared: animals the game spawns at
// run time (each game makes its own), birds, fish, insects and horses (horse.inc). SAVAGEWIND_COOP_ANIMALS=0: off.
static bool animals_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(ANIMALS);
    return on;
}
static bool animal_name(const char *n) {
    static const char *const kinds[] = {"Boar", "Deer", "Doe", "Elk", "WildGoat", "Fox", "Wolf", "Bear", "Rhino",
                                        "Bull", "Squirrel", "RupeeRabbit", "Kokko", "Sunazarashi", "Goat", "Sheep",
                                        "Cow", "Dog", "Cat", "Bear", "Hedgehog", "Rabbit",
                                        "Cassowary"};  // (2026-11-19 fauna: in AreaData's Animal list)
    if (strncmp(n, "Animal_", 7)) return false;
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++)
        if (!strncmp(n + 7, kinds[i], strlen(kinds[i])) && n[7 + strlen(kinds[i])] == '_') return true;
    return false;
}
// (DRAGONSKIP, 2026-12-26, GitHub #182: "Fire dragon missing for player 2") The three Dragons (Enemy_Dragon_Fire/Ice/
// Electric, and their _Far LOD actors) are invincible scripted rail flyers driven by the in-game clock, not combat
// enemies. Attaching them to enemy sync turned their AI off (ENEMY_SKIP_AI) and bounced ownership at 1,400 m, breaking
// their rail/LOD transition. Leave them to each game's own AI on the shared host clock. SAVAGEWIND_COOP_DRAGONSKIP=0: off.
static bool dragonskip_on(void) {
    static int on = -1;
    return sw_on_c(DRAGONSKIP, &on);
}
// (BOSSPART, 2026-12-27, GitHub #199: "Stone Talus: Player 2 cannot see the boss weak point")
// Boss subparts (Enemy_Golem_WeakPoint*, Enemy_Golem_*_Upper_Arm_*, Enemy_Golem_*_Lower_Arm_*, Enemy_Giant_WeakPoint,
// Enemy_GanonBeast_WeakPoint) are spawned and bone-attached by their parent boss actor. Syncing them as independent
// run-time enemies makes SPAWNDEDUP delete P2's own attached weak point and spawn a detached copy that self-destructs,
// leaving the weak point invisible on P2. Exclude them so each game's boss keeps its own subparts (HP syncs on the boss).
// SAVAGEWIND_COOP_BOSSPART=0: off.
static bool bosspart_on(void) {
    static int on = -1;
    return sw_on_c(BOSSPART, &on);
}
static bool enemy_is_boss_subpart(const char *name) {
    if (strstr(name, "_WeakPoint") != NULL) return true;
    if (!strncmp(name, "Enemy_Golem_", 12) &&
        (strstr(name, "_Upper_Arm_") != NULL || strstr(name, "_Lower_Arm_") != NULL))
        return true;
    return false;
}
// (PRIESTBOSS, Salon 2026-12-24) DLC final boss Monk Maz Koshia (Priest_Boss_Normal/Giant/ShadowClone_Real)
// is not named Enemy_*: include as a shared boss so both players share one fight. SAVAGEWIND_COOP_PRIESTBOSS=0: off.
static bool priest_name(const char *n) {
    static int c = -1;
    if (strncmp(n, "Priest_Boss_", 12)) return false;
    return (!strcmp(n + 12, "Normal") || !strcmp(n + 12, "Giant") || !strcmp(n + 12, "ShadowClone_Real")) &&
           sw_on_c(PRIESTBOSS, &c);
}
// (BEASTGUN, Salon 2026-12-26) The four cannons on Vah Medoh's back (RemainsWind_Battery_A_01) are enemies in all but
// their name (life 80, guardian beam). Share their life and end while keeping local AI (fixed on the Beast).
// SAVAGEWIND_COOP_BEASTGUN=0: off.
static bool beastgun_name(const char *n) {
    static int c = -1;
    return !strncmp(n, "RemainsWind_Battery", 19) && sw_on_c(BEASTGUN, &c);
}
static bool enemy_name(const char *name) {
    if (dragonskip_on() && !strncmp(name, "Enemy_Dragon_", 13)) return false;
    if (bosspart_on() && enemy_is_boss_subpart(name)) return false;
    return !strncmp(name, "Enemy_", 6) || priest_name(name) || beastgun_name(name) || (animals_on() && animal_name(name));
}

// The table entry for that id (created if new; -1 when the table is full of enemies still needed).
static int enemy_slot(uint32_t hash, const char *name) {
    int k = 0;
    while (k < enemy_count && enemies[k].hash != hash) k++;
    if (k < enemy_count) return k;
    if (enemy_count == ENEMY_TABLE) {  // full: forget one not loaded now: gone run-time enemies, untouched ones, oldest
        int best = -1;
        uint64_t now = plat_now_ns();
        for (int pass = 0; pass < 3 && best < 0; pass++)
            for (int i = 0; i < enemy_count; i++) {
                const struct Enemy *v = &enemies[i];
                if (v->actor) continue;
                if (pass == 0 && !(v->spawned && now - v->seen_ns > 30000000000ull)) continue;
                if (pass == 1 && (v->own || coop_net_remote_damage(v->hash))) continue;
                if (best < 0 || v->seen_ns < enemies[best].seen_ns) best = i;
            }
        if (best < 0) return -1;
        k = best;
    } else {
        enemy_count++;
    }
    memset(&enemies[k], 0, sizeof enemies[k]);
    enemies[k].hash = hash;
    enemies[k].seen_ns = plat_now_ns();
    snprintf(enemies[k].name, sizeof enemies[k].name, "%s", name);
    enemies[k].animal = !strncmp(name, "Animal_", 7);
    return k;
}

// ---- enemies the game created at run time (2026-11-08, protocol 12): no map HashId, so the side whose game made
// one ("native") gives it a co-op id and always runs it; the other side creates a copy by name where it is, and that
// copy follows it like any shared enemy (AI off, position/AS from the packet, damage totals both ways, shared
// death). The copy goes away when the native side stops reporting it loaded. Enemies both games spawn on their own
// (random spawns) are therefore shown twice: each side's own plus the other's copy.
// SAVAGEWIND_COOP_SPAWNED=0 turns this off.
static bool spawned_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(SPAWNED);
    return on;
}
// (2026-11-16: sync the enemies and things that appear randomly too) One shared set of random spawns: both
// games spawn their own random enemies/animals near their players. When the host reports a run-time enemy and the
// guest's game made one of the same kind near it (SPAWN_DEDUP_R), untouched by both players, the guest deletes its own
// and shows the copy of the host's instead (spawned_frame); the host waits SPAWN_DEDUP_GRACE before copying a guest
// spawn that has a host twin, so the guest has time to remove it. Run-time enemies the host runs may also be steered
// at the guest's avatar (enemy_target_frame), as placed ones. SAVAGEWIND_COOP_SPAWNDEDUP=0: off (each game's random
// spawns shown twice again, as before). Run-time wild animals (animal_name kinds; not birds, fish, insects) are
// shared like run-time enemies: SAVAGEWIND_COOP_SPAWNANIMALS=0 off (also off with ANIMALS=0).
static bool spawndedup_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(SPAWNDEDUP);
    return on;
}
static bool spawnanimals_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(SPAWNANIMALS);
    return on && animals_on();
}
static uint32_t spawn_counter;
// A new co-op id for a thing our game made at run time (enemies here; road travellers, roadnpc.inc).
static uint32_t rt_new_id(void) {
    // (RTIDSEED, 2026-12-03 play session: the host restarted its game and numbered its run-time enemies from 1 again;
    // the guest still held its earlier c0000005 as dead, so the host's new skeleton c0000005 was never copied there)
    // Each launch starts at its own random-ish point of the 26-bit counter, so ids of two launches don't meet.
    if (!spawn_counter && sw_on(RTIDSEED))
        spawn_counter = ((uint32_t)time(NULL) * 2654435761u ^ (uint32_t)plat_now_ns()) & 0x03ffff00u;
    return 0x80000000u | coop_net_id_tag() | (++spawn_counter & 0x03ffffffu);
}
static void spawned_seen(uint64_t a, const char *name, int32_t life) {
    if (!spawned_on()) return;
    if (!strncmp(name, "Animal_", 7) && !(spawnanimals_on() && animal_name(name))) return;  // (each game's own)
    for (int i = 0; i < enemy_count; i++)
        if (enemies[i].actor == a) return;  // (known: one of ours, or a copy we made)
    uint32_t id = rt_new_id();
    int k = enemy_slot(id, name);
    if (k < 0) return;
    struct Enemy *e = &enemies[k];
    e->spawned = e->native = e->mine = true;
    e->actor = a, e->unit = LD64(a + PROC_UNIT), e->unit_id = LD32(a + PROC_ID);
    e->base = e->last = e->raw = life;
    LOG("[coop] run-time enemy %s attached as %08x: life %d\n", e->name, id, life);
}

// (2026-11-27, STALHEAD; 3-player split playtest: "a skeleton enemy wasn't synced" with players 1 and 2 close) A
// Stalkoblin's loose head is a run-time actor with no HashId, so it was shared as a run-time spawn: each game gave its
// own head its own co-op id (c0000001 on player 1, 84000001 on player 2), and the guest's SPAWNDEDUP deleted its OWN
// head (its body then had none: it fell apart and got up out of step) and showed a lone copy of the host's instead.
// Now a head next to a map-placed Stal body of its kind (Enemy_X_Bone.._Head next to Enemy_X_Bone..) takes an id made
// from that body's HashId, the same in every game, and is shared like a placed enemy (nearer player runs it, damage
// and death shared; the body still follows its own head, STALBODY). A head with no free body near yet is looked at
// again next scan, never shared as a run-time spawn (a Stal head of a run-time body stays each game's own).
// SAVAGEWIND_COOP_STALHEAD=0: off (as before).
#define STALHEAD_R 3.0f
static bool enemy_alive(const struct Enemy *e);
static uint64_t enemy_body(uint64_t a);
static void enemy_ai(struct Enemy *e, bool on);
static void stal_head_settle(Cpu *c, struct Enemy *e, const char *why);  // (enemies_frame.inc, STALHEADFALL)
static bool stalhead_on(void) {
    static int c = -1;
    return sw_on_c(STALHEAD, &c);
}
// (2026-11-28, STALNIGHT) Run-time night Stalkoblins: share heads for run-time bodies too, despawn a run-time copy
// when the owner's dies for good (and rate-limit STALFATE life=0), stop the per-frame own-damage loop on following
// copies, and suppress guest ambient night-spawn Stal packs when near the host. SAVAGEWIND_COOP_STALNIGHT=0: off.
#define STAL_HOST_R 100.0f  // (108) was 60: between 60 and 100 m both games copied their own night packs
static bool stalnight_on(void) {
    static int c = -1;
    return sw_on_c(STALNIGHT, &c);
}
// (2026-11-29, CHUCHU) Chuchus (Enemy_Chuchu_*): map-placed ambush Chuchus load dormant/underground (IsNearCreate:
// life 1, no AS, no physics body) until a player walks within 15 m, and ambient packs spawn at run time per game
// (AutoPlacementNear_Enemy_Chuchu). Wake a dormant copy when the other side's is up, allow buried handoff when the
// guest triggers an ambush first, and suppress duplicate guest ambient packs near the host. SAVAGEWIND_COOP_CHUCHU=0: off.
#define CHUCHU_HOST_R 100.0f  // (108) was 60: the copy radius is SPAWN_NEAR (100 m)
static bool chuchu_on(void) {
    static int c = -1;
    return sw_on_c(CHUCHU, &c);
}
static bool chuchu_name(const char *n) {
    return !strncmp(n, "Enemy_Chuchu", 12);
}
// (108, BUG #6) A map-placed buried Chuchu that was killed here kept loading dormant again and re-triggering
// chuchu_rise. HashIds of Chuchus killed for good are remembered (ring; cleared on an area change or a blood moon),
// so their dormant map actor is removed instead of being woken.
static uint32_t chuchu_dead_hashes[64];
static int chuchu_dead_n;
static bool chuchu_dead(uint32_t hash) {
    static int on = -1;
    if (!sw_on_c(CHUCHUDEAD, &on)) return false;
    for (int i = 0; i < chuchu_dead_n; i++)
        if (chuchu_dead_hashes[i] == hash) return true;
    return false;
}
static void chuchu_mark_dead(uint32_t hash) {
    static int on = -1;
    if (!hash || !sw_on_c(CHUCHUDEAD, &on) || chuchu_dead(hash)) return;
    if (chuchu_dead_n == 64) {  // ring: drop the oldest
        memmove(chuchu_dead_hashes, chuchu_dead_hashes + 1, sizeof chuchu_dead_hashes - sizeof chuchu_dead_hashes[0]);
        chuchu_dead_n--;
    }
    chuchu_dead_hashes[chuchu_dead_n++] = hash;
    LOG("[coop] enemy %u: Chuchu dead for good: its dormant map copy will not wake again\n", hash);
}
static void chuchu_dead_clear(void) { chuchu_dead_n = 0; }
static bool stalsync2_on(void) {
    static int c = -1;
    return sw_on_c(STALSYNC2, &c);
}
static bool yigasync_on(void) {
    static int c = -1;
    return sw_on_c(YIGASYNC, &c);
}
static bool hitfx_on(void) {
    static int c = -1;
    return sw_on_c(HITFX, &c);
}
static bool yiga_name(const char *n) {
    return !strncmp(n, "Enemy_Assassin_", 15);
}
static bool stal_giant_name(const char *n) {
    return !strncmp(n, "Enemy_Giant_Bone", 16);
}
// (STALNOXEYE) the Stalnox itself, not its eye / arm / chin / rib parts
static bool stalnox_body_name(const char *n) {
    return !strcmp(n, "Enemy_Giant_Bone") || !strcmp(n, "Enemy_Giant_Bone_AllDay");
}
static bool stal_head_name(const char *n) {
    return !stal_giant_name(n) && strstr(n, "_Bone") != NULL && strstr(n, "_Head") != NULL;
}
static bool stal_body_name(const char *n) {
    return !stal_giant_name(n) && strstr(n, "_Bone") != NULL && strstr(n, "_Head") == NULL;
}
// (STALPAD, 2026-12-03, probe_stalhead_twice: the host's sword hit both Stal bodies it only followed: "kept at life 1",
// yet the game deleted both ~1 s later ("gone"), made them again as new buried copies and saved them dead; the split
// players saw the skeleton vanish and pop up again) A Stal body has life 1, so any hit of ours on a copy that only
// follows takes it to 0, and writing the life back afterwards is too late: the game has already started its death. A
// following Stal body now holds STAL_PAD + its life (enemies_frame main loop), so our hit never reaches 0; every read
// takes the real life back (stal_unpad), our hit still counts (sent: the runner's game knocks it apart, STALKNOCK).
// The real life goes back as soon as the copy is ours or stops following. SAVAGEWIND_COOP_STALPAD=0: off.
#define STAL_PAD 1000000
static bool stalpad_on(void) {
    static int c = -1;
    return sw_on_c(STALPAD, &c);
}
static int32_t stal_unpad(int32_t life) {
    if (life <= STAL_PAD / 2) return life;
    return life - STAL_PAD > 0 ? life - STAL_PAD : 0;
}
static bool stal_body_detached_as(const char *as) {
    if (!as || !as[0]) return true;
    return strstr(as, "BlownOff") != NULL || strstr(as, "NoHead") != NULL || strstr(as, "Search") != NULL ||
           strstr(as, "PreUnite") != NULL || strstr(as, "Unite") != NULL || strstr(as, "CatchHead") != NULL ||
           strstr(as, "Dead") != NULL || !strcmp(as, "Die");
}
static bool stal_busy_as(const char *as) {
    if (!as || !as[0]) return false;
    return !strncmp(as, "Appear", 6) || !strncmp(as, "UnderGroundAppear", 17) ||
           !strncmp(as, "BlownOff", 8) || !strncmp(as, "CatchArm", 8) ||
           !strncmp(as, "CatchHead", 9) || !strncmp(as, "PreUnite", 8) ||
           !strncmp(as, "Unite", 5) || strstr(as, "NoHead") != NULL ||
           !strncmp(as, "Down", 4) || !strncmp(as, "Die", 3) || !strncmp(as, "Dead", 4);
}
static uint32_t stal_head_id(uint32_t body_hash);
static struct Enemy *stal_head_body(uint32_t head_hash) {
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *b = &enemies[i];
        if (b->actor && stal_body_name(b->name) && stal_head_id(b->hash) == head_hash && enemy_alive(b))
            return b;
    }
    return NULL;
}
static uint32_t stal_head_id(uint32_t body_hash) {
    uint32_t id = (body_hash * 0x9e3779b1u) & 0x7fffffffu;  // (bit 31 clear: not a run-time spawn id)
    return id ? id : 1;
}
// (108, BUG #3b) Cross-head Unite: a body that re-united with a different skeleton's skull. The skull keeps the id of
// its original body, so its ownership would follow the wrong skeleton; the nearest loaded Stal body that actually
// carries it (the head plays AS Carried on its neck) wins instead.
// (STALCARRY, 2026-12-03 split-screen test: three Stalkoblins kept picking up each other's skulls; the distance guess
// named the wrong body) The body whose StalHead link holds the skull is its carrier; the guess below only when no
// body here holds it. SAVAGEWIND_COOP_STALCARRY=0: off (also the follower's carrier choice in stal_skull).
static struct Enemy *stal_head_holder(Cpu *c, uint64_t head);
static bool stalcarry_on(void) {
    static int c = -1;
    return sw_on_c(STALCARRY, &c);
}
// (STALAPART v2, 2026-12-03; enemies_frame.inc) A following Stal body falls apart for real here when the runner's does:
// its AI comes on and it gets the real knock-apart hit, so the game collapses it and throws its skull here too.
// On by default from 2026-12-03 (for the user's split test; probe_stalapart: the copy collapsed, its skull came off,
// it got up with the runner's); SAVAGEWIND_COOP_STALAPART=0: off (the copy only plays BlownOff, as before).
static bool stalapart_on(void) {
    static int c = -1;
    return sw_on_c(STALAPART, &c);
}
static struct Enemy *stal_head_carrier(Cpu *c, struct Enemy *head, uint64_t now) {
    if (!head->actor || !in_guest(head->actor)) return NULL;
    if (stalcarry_on()) {
        struct Enemy *h = stal_head_holder(c, head->actor);
        if (h) {
            if (h == stal_head_body(head->hash)) return NULL;  // its own body carries it
            static uint64_t said_link_ns;
            if (now - said_link_ns > 2000000000ull) {
                said_link_ns = now;
                LOG("[coop] enemy %s %u: held by %s %u (cross-head Unite, its link): its owner follows that body\n",
                    head->name, head->hash, h->name, h->hash);
            }
            return h;
        }
    }
    char has[64] = "";
    player_as_name(c, head->actor, has, sizeof has);
    if (strcmp(has, "Carried")) return NULL;  // (a loose skull in the air: its own id is right)
    float zero[3] = {0, 0, 0}, hp[3];
    actor_dist(head->actor, zero, hp);
    struct Enemy *best = NULL;
    float bd = 2.5f;
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *o = &enemies[i];
        if (o == head || !o->actor || !stal_body_name(o->name) || !enemy_alive(o)) continue;
        float q[3];
        float d = actor_dist(o->actor, hp, q);
        if (d < bd) bd = d, best = o;
    }
    if (!best) return NULL;
    struct Enemy *pair = stal_head_body(head->hash);
    if (pair && pair->actor && enemy_alive(pair)) {
        float q[3];
        if (actor_dist(pair->actor, hp, q) <= 2.5f) return NULL;  // its own body carries it
    }
    static uint64_t said_ns;
    if (now - said_ns > 2000000000ull) {
        said_ns = now;
        LOG("[coop] enemy %s %u: carried by %s %u (cross-head Unite): its owner follows that body\n", head->name,
            head->hash, best->name, best->hash);
    }
    return best;
}
// (STALHEADKILL, 2026-12-03, test_stalnight_real) A skull killed by a shared kill is removed on both sides (a life write
// does not run the game's head death), so a body still WEARING it was never told: it walked on headless (AS
// GrabAndShoot) and the follower's game even grew it a new skull. Call before the head copy is removed: when its body
// stands right under it (not fallen apart: then the game's own DeadCheckWait -> Die finishes it), that body goes too.
// Run-time (night) bodies are removed on each side (a life write on them only "gets up again"); a placed body is killed
// by the side that runs it, the game's way (AI on, life 0), and STALFATE takes the follower's copy along.
// SAVAGEWIND_COOP_STALHEADKILL=0: off.
static void stal_head_kill_body(Cpu *c, struct Enemy *head, uint64_t now) {
    static int on_c = -1;
    if (!sw_on_c(STALHEADKILL, &on_c) || !head->actor || !in_guest(head->actor)) return;
    struct Enemy *b = stal_head_carrier(c, head, now);
    if (!b) b = stal_head_body(head->hash);
    if (!b || !b->actor || !in_guest(b->actor) || !enemy_alive(b)) {
        LOG("[coop] enemy %s %u: its skull died: no live body found to take along\n", head->name, head->hash);
        return;
    }
    float zero[3] = {0, 0, 0}, hp[3], bp[3];
    actor_dist(head->actor, zero, hp);
    float d = actor_dist(b->actor, hp, bp);
    char bas[64] = "";
    player_as_name(c, b->actor, bas, sizeof bas);
    if (d > 2.5f || stal_body_detached_as(bas)) {  // (a loose skull, or a body already in pieces)
        LOG("[coop] enemy %s %u: its skull died %.1f m away (AS %s): the body stays (%s)\n", b->name, b->hash, d, bas,
            b->spawned ? "run-time" : b->mine ? "ours" : "followed");
        return;
    }
    if (b->spawned) {
        LOG("[coop] enemy %s %u: its skull died on it (AS %s, %.1f m): run-time body removed too\n", b->name, b->hash,
            bas, d);
        enemy_ai(b, true);
        despawn_now(c, b->actor, ACTOR_DELETE_REASON);
        b->actor = 0, b->following = false, b->last = 0, b->dead = true;
    } else if (b->mine) {
        LOG("[coop] enemy %s %u: its skull died on it (AS %s, %.1f m): the body dies too\n", b->name, b->hash, bas, d);
        enemy_ai(b, true);
        b->stalkill_ns = now;
        ST32(b->actor + ENEMY_LIFE, 0);
        b->last = 0;
    }
}
// The head's id (0: no free body of its kind within STALHEAD_R of it now)
// (STALPAIRLINK, 2026-12-03 split-screen test: two night Stalkoblins rose 1.7 m apart and the host paired each skull
// with the other's body by distance, the guest (one copy at a time) the right way: a body falling apart on one screen
// took the skull off the other skeleton on the other.) The body whose StalHead link holds this skull is its body; a
// body that holds another skull is never a candidate; distance only for a skull no body holds.
// SAVAGEWIND_COOP_STALPAIRLINK=0: off (distance only, as before).
static uint64_t stal_linked_head(Cpu *c, uint64_t body);
static uint32_t stal_head_pair(Cpu *c, uint64_t a, const char *name) {
    static int link_c = -1;
    bool by_link = sw_on_c(STALPAIRLINK, &link_c);
    const char *hp_s = strstr(name, "_Head");
    size_t bl = hp_s ? (size_t)(hp_s - name) : strlen(name);
    float zero[3] = {0, 0, 0}, hp[3], q[3];
    actor_dist(a, zero, hp);
    int best = -1;
    float bd = STALHEAD_R;
    bool linked = false;
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *b = &enemies[i];
        if ((!stalnight_on() && b->spawned) || !b->actor || strncmp(b->name, name, bl) ||
            (b->name[bl] && strcmp(b->name + bl, hp_s + 5)) || !enemy_alive(b))
            continue;
        uint32_t id = stal_head_id(b->hash);
        bool taken = false;
        for (int k = 0; k < enemy_count && !taken; k++)
            taken = enemies[k].hash == id && enemies[k].actor && enemies[k].actor != a && enemy_alive(&enemies[k]);
        // (STALPAIRDEAD, 2026-12-04, user's split test 2026-12-03 round 2) The skull of this body broke a moment ago
        // (its id's entry is dead now, so it no longer counts as taken above) or the body is going (STALFATE): a new
        // skull nearby (a re-made copy's own) took that dead id "nearest" and was then shared under it. Never pair a
        // skull to a body whose skull broke in the last 10 s or that is being removed. SAVAGEWIND_COOP_STALPAIRDEAD=0: off.
        static int pairdead_c = -1;
        if (!taken && sw_on_c(STALPAIRDEAD, &pairdead_c)) {
            uint64_t tnow = plat_now_ns();
            if (b->stalgone_ns) taken = true;
            for (int k = 0; k < enemy_count && !taken; k++)
                taken = enemies[k].hash == id && enemies[k].skullbroke_ns && tnow - enemies[k].skullbroke_ns < 10000000000ull;
            if (taken) {
                static uint64_t said;
                if (tnow - said > 2000000000ull)
                    said = tnow, LOG("[coop] enemy %s: not paired with %s %u (its skull just broke or it is going)\n",
                                     name, b->name, b->hash);
            }
        }
        if (by_link && !taken && in_guest(b->actor)) {
            uint64_t held = stal_linked_head(c, b->actor);
            if (held == a) {
                best = i, bd = actor_dist(b->actor, hp, q), linked = true;
                break;
            }
            if (held) continue;  // (this body holds another skull)
        }
        float d = taken ? STALHEAD_R : actor_dist(b->actor, hp, q);
        if (!taken && stalnight_on() && b->spawned && (b->born_pos[0] || b->born_pos[1] || b->born_pos[2])) {
            float dx = b->born_pos[0] - hp[0], dy = b->born_pos[1] - hp[1], dz = b->born_pos[2] - hp[2];
            float db = sqrtf(dx * dx + dy * dy + dz * dz);
            if (db < d) d = db;
        }
        if (d < bd) bd = d, best = i;
    }
    if (best < 0) return 0;
    LOG("[coop] enemy %s: the head of %s %u (%.1f m, %s), shared as %u\n", name, enemies[best].name,
        enemies[best].hash, bd, linked ? "its link" : "nearest", stal_head_id(enemies[best].hash));
    return stal_head_id(enemies[best].hash);
}

// (2026-12-02, LYNELTWIN, GitHub #23: "Zora's Domain mountain Lynel, each player got their own") Ploymus Mountain has
// two Enemy_Lynel_Junior_Mountain placements 20 m apart (TitleBG.pack I-4_Static: 2291678401 at 3845 591 -601 and
// 1396251553 at 3864 592 -603, both SyncLink'ed to LinkTagNone 3506628690, each with its own AlarmLynelTag), and a game
// sets up only one of them: the other stays a dormant actor (life 1, no body). The issue's host log had 2291678401 set
// up (2000/2000, fought and killed) and 1396251553 at life 1/1 the whole fight, so the other game had set up the other
// one: each player fought their own. Twins share one co-op id (the first of the pair), and each game's set-up twin is the
// one attached to it, so the set-up Lynels pair across games whichever twin each game picked.
// SAVAGEWIND_COOP_LYNELTWIN=0: off.
static const uint32_t enemy_twins[][2] = {{2291678401u, 1396251553u}};
static bool lyneltwin_on(void) {
    static int c = -1;
    return sw_on_c(LYNELTWIN, &c);
}
static uint32_t twin_id(uint32_t h, bool *twin) {
    *twin = false;
    if (!lyneltwin_on()) return h;
    for (size_t i = 0; i < sizeof enemy_twins / sizeof *enemy_twins; i++)
        if (h == enemy_twins[i][0] || h == enemy_twins[i][1]) return *twin = true, enemy_twins[i][0];
    return h;
}
static bool enemy_set_up(uint64_t a) {  // (LYNELTWIN) past the game's dormant first step (life 1, no body)
    int32_t l = (int32_t)LD32(a + ENEMY_LIFE);
    return l > 1 || enemy_body(a) != 0;
}

static void enemy_death_share(Cpu *c, struct Enemy *e);  // (DEADSAVE: enemies_frame.inc)
static bool erag_thrown(uint32_t hash);  // (ENEMYRAG: enemyrag.inc)
static bool erag_on(void);  // (ENEMYRAG: enemyrag.inc)
static bool eragdie_on(void);  // (ERAGDIE: enemyrag.inc)
static bool erag_sending(uint32_t hash);  // (ENEMYRAG: enemyrag.inc)
static bool beam_guardian_aiming(uint32_t hash);  // (issue #34: beams.inc)
static int gdt_get_bool(const char *name);
static void enemy_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)ctx;
    float p[3];
    if (actor_dist(a, (const float *)(uintptr_t)(player_info_ptr() + 0x88), p) > castle_enemy_radius(name, ENEMY_RADIUS)) return;
    int32_t life = (int32_t)LD32(a + ENEMY_LIFE);
    if (stal_body_name(name)) life = stal_unpad(life);  // (STALPAD)
    if (life <= 0 || life > 100000) return;
    uint32_t hash = actor_hash(c, a);
    // (108, BUG #2) Guest: a run-time Stal body of ours that is still underground is removed on sight while the host
    // is near, before its own AI can rise and throw rocks.
    // (2026-12-02, STALCOPY; a player's guest log: "copy created" then "ours, still underground ... removed" then the copy
    // "gone", over and over: the host's skeletons kept vanishing and respawning) Our own copy of the host's run-time
    // Stal also has no HashId and starts underground: it is not "ours", never remove it here.
    bool known = false;
    if (!hash && stal_body_name(name))
        for (int i = 0; i < enemy_count && !known; i++) known = enemies[i].actor == a;
    if (!hash && !known && stalnight_on() && !coop_net_is_host() && stal_body_name(name)) {
        char as0[40] = "";
        player_as_name(c, a, as0, sizeof as0);
        if (!as0[0] || !strncmp(as0, "UnderGround", 11)) {
            CoopState prs;
            double page = 99;
            if (coop_net_get_remote(&prs, &page) && page < 1.0 && (prs.flags & COOP_FLAG_IN_WORLD) &&
                prs.area == enemy_area) {
                float dx = prs.pos[0] - p[0], dy = prs.pos[1] - p[1], dz = prs.pos[2] - p[2];
                if (dx * dx + dy * dy + dz * dz < STAL_HOST_R * STAL_HOST_R) {
                    LOG("[coop] run-time enemy %s: ours, still underground (AS %s), the host is near: removed at once\n",
                        name, as0[0] ? as0 : "-");
                    despawn_now(c, a, ACTOR_DELETE_REASON);
                    return;
                }
            }
        }
    }
    if (!hash && stal_head_name(name) && stalhead_on()) {  // (STALHEAD) by its body's id, or not yet
        for (int i = 0; i < enemy_count; i++)
            if (enemies[i].actor == a) return;  // (paired already)
        if (!(hash = stal_head_pair(c, a, name))) return;
    }
    if (!hash) { spawned_seen(a, name, life); return; }
    bool twin = false;
    uint32_t raw_hash = hash;
    hash = twin_id(hash, &twin);  // (LYNELTWIN)
    int k = enemy_slot(hash, name);
    if (k < 0) return;
    struct Enemy *e = &enemies[k];
    if (twin && e->actor && e->actor != a && enemy_alive(e)) {
        // (LYNELTWIN) the other twin is attached: keep it unless it is dormant and this one is set up
        if (enemy_set_up(e->actor) || !enemy_set_up(a)) return;
        LOG("[coop] enemy %s %u: twin %u is the one set up here: it takes the shared id\n", name, hash, raw_hash);
        if (e->following) enemy_ai(e, true);
        e->following = false;
    }
    // (108, BUG #6) a map Chuchu killed for good: its dormant map actor must not rise again
    if (chuchu_on() && chuchu_name(name) && chuchu_dead(hash) && !enemy_body(a)) {
        LOG("[coop] enemy %s %u: dormant but already dead here: removed\n", name, hash);
        despawn_now(c, a, ACTOR_DELETE_REASON);
        return;
    }
    if (e->actor == a) return;
    // (CHUCHU) Never replace an awake Chuchu (woken by chuchu_rise) with a dormant buried map copy; if the map
    // later creates an awake copy of the same HashId, despawn our synthetic wake copy first so it isn't orphaned.
    // (STALWAKE) Same for a Stal body woken by stal_rise: its buried map actor is left where it is, asleep (AI off, so
    // it never climbs out). Removing it made the game create it again about every second (frame hitches to 0.5 s).
    static int swake_c = -1;
    if (e->actor && enemy_alive(e) && stal_body_name(e->name) && !actor_hash(c, e->actor) &&
        !enemy_body(a) && sw_on_c(STALWAKE, &swake_c)) {
        ST8(a + ENEMY_FLAGS, (uint8_t)(LD8(a + ENEMY_FLAGS) | ENEMY_SKIP_AI));
        if (e->wake_buried != a)
            LOG("[coop] enemy %s %u: its buried map copy stays asleep under the awake one\n", name, hash);
        e->wake_buried = a;
        return;
    }
    if (e->actor && enemy_alive(e) && chuchu_on() && chuchu_name(e->name) && enemy_body(e->actor)) {
        if (!enemy_body(a)) return;
        if (!actor_hash(c, e->actor)) {
            if (e->following) enemy_ai(e, true);
            despawn_now(c, e->actor, ACTOR_DELETE_REASON);
            e->actor = 0, e->following = false;
        }
    }
    // (Re)attached: a new copy of this enemy (first sight, or loaded again). Its life now is not damage.
    e->actor = a, e->unit = LD64(a + PROC_UNIT), e->unit_id = LD32(a + PROC_ID);
    e->hp_pct = 0;  // (ENEMYHP) a new actor has the game's own life
    e->skull_off = false, e->skull_body = 0, e->skulldie_ns = 0, e->stalgone_ns = 0;  // (STALSKULL: linked the game's way)
    e->wake_buried = 0;
    e->down_plus_ns = 0, e->down_end_ns = 0, e->peer_dead_ns = 0, e->react_ns = 0;  // (#95: per actor)
    // (2026-12-10, playtest log: a lookout killed 0.5 s after a mid-fight take-over still had its wake check pending; the
    // game loaded the dead one again, dormant, and the replayed hit set it up: it died a second time in both games)
    e->wake_ns = 0, e->wake_tries = 0, e->wake_battle = false, e->stuck_as[0] = 0, e->busy_take = false;
    if (life > e->raw) e->raw = life;
    e->following = false;
    e->seen_ns = e->born_ns = plat_now_ns();  // (born_ns: the AI warm-up in enemy_follow)
    if (life > e->base) e->base = life;
    e->last = life;
    // (0.1.1, REVIVE) A Stal body that fell apart is a NEW actor when it gets up: if the damage counted since its last
    // life already used that life up, this copy starts a new one (else the old totals killed it at once, test run 4).
    // Stal only: a normal enemy the partner killed must still load dead.
    static int revive_c = -1;
    uint32_t remote = coop_net_remote_damage(e->hash);
    uint64_t spent = (uint64_t)(e->own - e->own_base) + (remote >= e->remote_base ? remote - e->remote_base : 0);
    // (STALHEAD) also a paired Stal head: the next night's head of that body is a new one, not the one killed before
    bool stal = stal_body_name(e->name) || (stal_head_name(e->name) && stalhead_on());
    // (BEASTGUN) a cannon we saw destroyed is whole again (a destroyed one loads with life 1): the battle starts over
    bool newgun = beastgun_name(name) && life > 1 && e->life0_seen;
    if (newgun) e->life0_seen = false;
    if (e->base > 0 && spent >= (uint64_t)e->base && (stal || newgun) && sw_on_c(REVIVE, &revive_c)) {
        e->own_base = e->own, e->remote_base = remote;
        if (stalsync2_on() && stal_body_name(e->name)) e->applied_remote = remote;
        LOG("[coop] enemy %s %u got up again as a new copy: a new life\n", e->name, e->hash);
    }
    // (STALRESET) made again within 3 s of going while alive, over 6 m away: the game reset it here (buried at its
    // spawn spot; a body pulling itself together where it fell is not that)
    float gq[3];
    if (e->gone_ns && e->seen_ns - e->gone_ns < 3000000000ull && actor_dist(a, e->gone_pos, gq) > 6.0f) {
        e->stalreset_ns = e->seen_ns;
        LOG("[coop] enemy %s %u: reset here by the game while the other side's is up: the other side's dies too\n",
            e->name, e->hash);
    }
    e->gone_ns = 0;
    LOG("[coop] enemy %s %u attached: life %d/%d, own damage %u\n", e->name, e->hash, life, e->base, e->own);
    // (2026-12-03, DEADSAVE; split play: "when P2 teleported he saw enemies P1 didn't have") P1's save had 8 Bokoblins
    // killed in an earlier session (MainField_<name>_<hash> = 1: the game keeps them dormant, life 1, no body); P2's
    // save never killed them, so P2's game placed them alive. A placed enemy our save says is dead now goes out as a
    // death (enemy_death_share: the partner sets the flag, its copy dies once set up; replayed to later joiners).
    // SAVAGEWIND_COOP_DEADSAVE=0: off.
    static int deadsave_c = -1;
    char dsflag[96];
    if (!e->spawned && !twin && !enemy_set_up(a) && sw_on_c(DEADSAVE, &deadsave_c) &&
        snprintf(dsflag, sizeof dsflag, "MainField_%s_%u", e->name, e->hash) > 0 && gdt_get_bool(dsflag) == 1) {
        LOG("[coop] enemy %s %u: dead in our save (dormant here): told to the partners\n", e->name, e->hash);
        enemy_death_share(c, e);
    }
}

static bool enemy_alive(const struct Enemy *e) {
    if (!in_guest(e->actor) || !in_guest(e->unit)) return false;
    return LD32(e->unit + UNIT_ID) == e->unit_id && LD64(e->unit + UNIT_ACTOR) == e->actor &&
           LD8(e->actor + PROC_STATE) != 3;
}

// The enemy's main physics body. Bokoblin: *(*(actor+0x198)+0x920); that chain is wrong for a Moblin (+0x920 there
// holds a float). *(*(*(actor+0x578)+0x80)+0x410) reached the body on both (2026-11-08, verified by memory scan +
// pointer path). Accept a candidate only if it is a rigid body (vtable 0x7001b87b20, same on both) within 5 m of the
// actor's matrix position.
#define RIGID_BODY_VT 0x7001b87b20ull
static bool body_ok(uint64_t a, uint64_t b) {
    if (!in_guest(b) || LD64(b) != RIGID_BODY_VT) return false;
    const float *bp = (const float *)(uintptr_t)(b + 0x1a0);
    const float *m = (const float *)(uintptr_t)(a + ACTOR_MTX);
    float dx = bp[0] - m[3], dy = bp[1] - m[7], dz = bp[2] - m[11];
    return dx * dx + dy * dy + dz * dz < 25.0f;
}
static uint64_t enemy_body(uint64_t a) {
    uint64_t p = LD64(a + 0x578), q = in_guest(p) ? LD64(p + 0x80) : 0, b = in_guest(q) ? LD64(q + 0x410) : 0;
    if (body_ok(a, b)) return b;
    p = LD64(a + 0x198);
    b = in_guest(p) ? LD64(p + 0x920) : 0;
    if (body_ok(a, b)) return b;
    // (animals, 2026-11-16, not verified: the physics instance's main body, as objects.inc actor_rb's fast path)
    p = LD64(a + 0x190);
    b = in_guest(p) ? LD64(p + 0x78) : 0;
    return body_ok(a, b) ? b : 0;
}

// A following copy keeps the body it had (2026-11-16, soak probe: a follower's actor matrix can stay where it was
// while the body follows the owner's enemy, so body_ok's 5 m test dropped the body once the owner's enemy walked off
// and the copy stopped following): accepted again while one of enemy_body's pointer paths from this actor still leads
// to it and it is still a rigid body.
static bool body_linked(uint64_t a, uint64_t b) {
    if (!in_guest(b) || LD64(b) != RIGID_BODY_VT) return false;
    uint64_t p = LD64(a + 0x578), q = in_guest(p) ? LD64(p + 0x80) : 0;
    if (in_guest(q) && LD64(q + 0x410) == b) return true;
    p = LD64(a + 0x198);
    if (in_guest(p) && LD64(p + 0x920) == b) return true;
    p = LD64(a + 0x190);
    return in_guest(p) && LD64(p + 0x78) == b;
}
static uint64_t enemy_body_kept(const struct Enemy *e) {
    uint64_t b = enemy_body(e->actor);
    if (!b && e->following && body_linked(e->actor, e->body)) b = e->body;
    return b;
}

// (dev) `coop stalwatch <s>`: every Stal body/head we hold, 4x a second: our AS, place, physics body, who runs it,
// and the other side's AS and place for it.
static uint64_t stalwatch_until, stalwatch_next;
static void stalwatch_frame(Cpu *c) {
    uint64_t now = plat_now_ns();
    if (now > stalwatch_until) { stalwatch_until = 0; return; }
    if (now < stalwatch_next) return;
    stalwatch_next = now + 250000000ull;
    float zero[3] = {0, 0, 0};
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        if (!e->actor || !in_guest(e->actor) || !strstr(e->name, "_Bone")) continue;
        char as[64] = "", ras[32] = "";
        player_as_name(c, e->actor, as, sizeof as);
        float p[3], rp[3] = {0, 0, 0}, rrot[4];
        actor_dist(e->actor, zero, p);
        double age = 99;
        bool rf = coop_net_remote_enemy_pos(e->hash, rp, rrot, &age, ras, sizeof ras);
        float dx = p[0] - rp[0], dy = p[1] - rp[1], dz = p[2] - rp[2];
        // (STALCARRY, dev) a body: whose skull its link holds here; a head: taken off here (STALSKULL)
        char ln[48] = "";
        if (stal_body_name(e->name)) {
            uint64_t held = stal_linked_head(c, e->actor);
            uint32_t hh = 0;
            for (int j = 0; held && j < enemy_count; j++)
                if (enemies[j].actor == held) hh = enemies[j].hash;
            snprintf(ln, sizeof ln, " link %s%u", held ? (hh ? "" : "?") : "none ", hh);
        } else {
            snprintf(ln, sizeof ln, "%s", e->skull_off ? " off" : "");
        }
        LOG("[coop] stalwatch %s %u: AS %s at %.1f %.1f %.1f body %s %s%s%s%s | theirs %s at %.1f %.1f %.1f (%.1f m off, %.1f s old)\n",
            strstr(e->name, "_Head") ? "HEAD" : "body", e->hash, as[0] ? as : "-", p[0], p[1], p[2],
            enemy_body(e->actor) ? "yes" : "no", e->mine ? "mine" : "", e->following ? " following" : "",
            e->spawned ? " run-time" : "", ln, rf ? (ras[0] ? ras : "-") : "none", rp[0], rp[1], rp[2],
            rf ? sqrtf(dx * dx + dy * dy + dz * dz) : -1.0f, age);
    }
}

// (STALPART, 2026-12-03 RE) How the game takes a skull off a Stal body and puts it back (1.9.0, runtime addresses):
// the body (cast 0x7000bd03c0) keeps named actor links at +0x1128 ("StalHead", "StalLeftArm", ...). BlownOff
// (0x700068076c) gets the head link (0x7000bd0790), throws the head's physics, tells the body's physics to stop
// colliding with it (0x7000bdfb80), clears the link (0x7000bd08d0) and refreshes the body model (0x7000bd18f0(body, 0, 1):
// Mt_Head hidden while no head is linked). Unite (0x7000a73e10) sets the link again (0x7000bd0870(body, link)).
#define A_STAL_HEADLINK 0x7000bd0790ull
#define A_STAL_NOCOLLIDE 0x7000bdfb80ull
#define A_STAL_UNLINK 0x7000bd08d0ull
#define A_STAL_LINK 0x7000bd0870ull
#define A_STAL_REFRESH 0x7000bd18f0ull
#define A_LINK_HAS 0x7001517e0cull
static uint64_t stalpart_mem;  // guest scratch: a saved head link (16 bytes) per call
static uint64_t stal_call(Cpu *c, uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2) {
    Cpu saved = *c;
    c->x[0] = a0; c->x[1] = a1; c->x[2] = a2;
    guest_call(c, fn);
    uint64_t r = c->x[0];
    *c = saved;
    return r;
}
// The actor the body's "StalHead" link holds (0: none)
static uint64_t stal_linked_head(Cpu *c, uint64_t body) {
    uint64_t link = stal_call(c, A_STAL_HEADLINK, body, 0, 0);
    if (!in_guest(link) || !(stal_call(c, A_LINK_HAS, link, 0, 0) & 1)) return 0;
    uint64_t base = LD64(link);
    return in_guest(base) ? LD64(base + 0x48) : 0;
}
// (STALSKULL2) The loaded Stal body here whose StalHead link holds this skull (any body: cross-head Unite), or NULL
static struct Enemy *stal_head_holder(Cpu *c, uint64_t head) {
    if (!head || !in_guest(head)) return NULL;
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *b = &enemies[i];
        if (b->actor && in_guest(b->actor) && stal_body_name(b->name) && enemy_alive(b) &&
            stal_linked_head(c, b->actor) == head)
            return b;
    }
    return NULL;
}
static bool stal_head_held(Cpu *c, uint64_t head) { return stal_head_holder(c, head) != NULL; }
// Off: what BlownOff does to the body (without the throw); the link is saved into save[16]. On: link save[16] again.
// (STALAPART) The body's StalHead link as stal_part saves it (a weak copy), while it holds a skull; else false
static bool stal_link_copy(Cpu *c, uint64_t body, uint8_t save[16]) {
    uint64_t link = stal_call(c, A_STAL_HEADLINK, body, 0, 0);
    if (!in_guest(link) || !(stal_call(c, A_LINK_HAS, link, 0, 0) & 1)) return false;
    memcpy(save, (void *)(uintptr_t)link, 16);
    save[0xc] = 0;
    return true;
}
static bool stal_part(Cpu *c, uint64_t body, bool off, uint8_t save[16]) {
    uint64_t link = stal_call(c, A_STAL_HEADLINK, body, 0, 0);
    if (!in_guest(link)) return false;
    boot_mem(&stalpart_mem, 0x20);
    if (off) {
        if (!(stal_call(c, A_LINK_HAS, link, 0, 0) & 1)) return false;
        memcpy(save, (void *)(uintptr_t)link, 16);
        save[0xc] = 0;  // (a weak copy: no reference count of its own)
        stal_call(c, A_STAL_NOCOLLIDE, body, link, 0);
        stal_call(c, A_STAL_UNLINK, body, 0, 0);
    } else {
        uint64_t base;
        memcpy(&base, save, 8);
        if (!in_guest(base)) return false;
        memcpy((void *)(uintptr_t)stalpart_mem, save, 16);
        if (!(stal_call(c, A_LINK_HAS, stalpart_mem, 0, 0) & 1)) return false;  // (that skull is gone)
        stal_call(c, A_STAL_LINK, body, stalpart_mem, 0);
    }
    stal_call(c, A_STAL_REFRESH, body, 0, 1);
    return true;
}
static volatile uint32_t stalpart_hash;
static volatile int stalpart_op;  // 1 off, 2 on, 3 info
static void stalpart_frame(Cpu *c) {
    uint32_t h = stalpart_hash;
    int op = stalpart_op;
    stalpart_op = 0;
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        if (e->hash != h || !e->actor || !in_guest(e->actor) || !stal_body_name(e->name)) continue;
        uint64_t before = stal_linked_head(c, e->actor);
        static uint8_t dev_save[16];
        bool ok = op == 3 ? true : stal_part(c, e->actor, op == 1, dev_save);
        uint64_t after = stal_linked_head(c, e->actor);
        struct Enemy *hd = NULL;
        for (int j = 0; j < enemy_count; j++)
            if (enemies[j].hash == stal_head_id(h) && stal_head_name(enemies[j].name)) hd = &enemies[j];
        LOG("[coop] stalpart %u %s: %s; linked head %llx -> %llx (our head copy %llx)\n", h,
            op == 1 ? "off" : op == 2 ? "on" : "info", ok ? "done" : "FAILED", (unsigned long long)before,
            (unsigned long long)after, hd ? (unsigned long long)hd->actor : 0ull);
        return;
    }
    LOG("[coop] stalpart %u: no such Stal body here\n", h);
}

// (2026-11-16, worker world2; spawns report: squirrels whose body is not found had no position, so they were neither
// copied nor deduped) A wild animal whose physics body enemy_body cannot find is shared by its actor matrix instead
// (position + facing; flag COOP_ENEMY_MTXPOS): the owner sends the matrix, a follower with a body puts its body there
// plus its own body-to-matrix offset, a follower without one writes both actor matrices (that moves a body-less
// actor). SAVAGEWIND_COOP_MTXPOS=0: off (such animals unshared again).
static bool mtxpos_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(MTXPOS);
    return on;
}
static bool keesepos_on(void) {  // (KEESEPOS, enemies_frame.inc enemy_entry)
    static int c = -1;
    return sw_on_c(KEESEPOS, &c);
}
// Both actor matrices from a position and a quaternion (moves an actor without a physics body).
static void enemy_put_mtx(uint64_t a, const float p[3], const float q[4]) {
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float m[12] = {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), p[0],
                   2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), p[1],
                   2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y), p[2]};
    memcpy((void *)(uintptr_t)(a + ACTOR_MTX), m, sizeof m);
    memcpy((void *)(uintptr_t)(a + ACTOR_MTX2), m, sizeof m);
}

static bool stasisfoe_controls_actor(uint64_t actor);
static uint64_t stasisfoe_aim_id;
// (HPGAUGE, GitHub #118 bug 7) The game's enemy health bar (FUN_710057f40c -> HUD 0x7000e1bdd4) shows only while
// life < max life (vtable +0xf0) and clamps life to it; ENEMYHP raised only the life, so a 200 % enemy looked full
// (no bar) until its extra life was gone. The max life of the enemies we scaled is raised by the same share. Read on
// actor job threads: the game thread publishes (actor, raw, base, pct) each frame. SAVAGEWIND_COOP_HPGAUGE=0: off.
#define A_ENEMY_MAXLIFE 0x700058137cull     // Enemy vtable +0xf0: General.Life (or a flag-gated override)
#define A_ENEMY_MAXLIFE_LV 0x700079a104ull  // a subclass's +0xf0 (adds levels; calls the one above directly)
#define HPMAX_PUB 64
static volatile uint64_t hpmax_actor[HPMAX_PUB];
static volatile int32_t hpmax_raw[HPMAX_PUB], hpmax_base[HPMAX_PUB];
static volatile uint32_t hpmax_pct[HPMAX_PUB];
static volatile int hpmax_n;
static GuestFn enemy_maxlife_orig, enemy_maxlife_lv_orig;
static int hpgauge_c = -1;
static bool hpgauge_on(void) { return sw_on_c(HPGAUGE, &hpgauge_c); }
static void hpmax_apply(Cpu *c, uint64_t a) {
    int n = hpmax_n;
    for (int i = 0; i < n && i < HPMAX_PUB; i++) {
        if (hpmax_actor[i] != a) continue;
        int32_t m = (int32_t)c->x[0];
        int64_t to = m == hpmax_raw[i] ? hpmax_base[i] : (int64_t)m * hpmax_pct[i] / 100;
        if (m > 0 && to > m && to <= 100000) c->x[0] = (uint64_t)(uint32_t)to;
        return;
    }
}
static void enemy_maxlife_hook(Cpu *c) {
    uint64_t a = c->x[0];
    enemy_maxlife_orig(c);
    hpmax_apply(c, a);
}
static void enemy_maxlife_lv_hook(Cpu *c) {
    uint64_t a = c->x[0];
    enemy_maxlife_lv_orig(c);
    hpmax_apply(c, a);
}
static GuestFn stasisfoe_ai_orig;
static bool stasisfoe_aim_actor(uint64_t actor) {
    uint64_t id = __atomic_load_n(&stasisfoe_aim_id, __ATOMIC_RELAXED);
    return id && in_guest(actor) && id == 1ull + LD32(actor + PROC_ID);
}
static void enemy_ai(struct Enemy *e, bool on) {
    // (STALPAD) a padded Stal body we take over gets its real life back before its AI runs (enemy_kick and
    // enemy_wake read the life right after this; probe_stalpad: the padded life went into e->last there, and the next
    // frame counted 1000000 as our own damage and sent it)
    if (on && stal_body_name(e->name) && in_guest(e->actor)) {
        int32_t raw = (int32_t)LD32(e->actor + ENEMY_LIFE);
        if (raw > STAL_PAD / 2) {
            int32_t real = stal_unpad(raw);
            if (real <= 0) real = e->last > 0 && e->last <= 100000 ? e->last : 1;
            ST32(e->actor + ENEMY_LIFE, (uint32_t)real);
            LOG("[coop] enemy %s %u: back to its real life %d (its AI runs here now)\n", e->name, e->hash, real);
        }
    }
    if (stasisfoe_controls_actor(e->actor)) return;
    uint8_t f = LD8(e->actor + ENEMY_FLAGS);
    ST8(e->actor + ENEMY_FLAGS, on ? (uint8_t)(f & ~ENEMY_SKIP_AI) : (uint8_t)(f | ENEMY_SKIP_AI));
}

// ---- thaw: the skip-AI bit is the game's general freeze flag (30+ checks): with it set, the skeleton stops too and
// the guest's copy is a statue. The actor's per-frame jobs are called through pointers (registered by the actor
// constructor 0x700151ec34), so we wrap the six that are not the AI job (0x700151f9d4): for a thawed actor the bit is
// cleared while the job runs and set again afterwards. Which jobs: thaw_mask bits, in thaw_jobs order.
static const uint64_t thaw_jobs[] = {0x700151f090ull, 0x700151f8ecull, 0x700151fdb4ull,
                                     0x700151fe18ull, 0x700152038cull, 0x70015203b0ull};
#define THAW_JOBS (int)(sizeof thaw_jobs / sizeof thaw_jobs[0])
static GuestFn thaw_orig[THAW_JOBS];
static volatile int thaw_mask = (1 << THAW_JOBS) - 1;  // all six; SAVAGEWIND_COOP_THAW_MASK overrides (tests)
static volatile uint64_t thaw_dev_actor;  // `coop thaw <actor> <mask>` (dev test)
static bool enemy_thawed(uint64_t a);
// While the local reticle is on a follower, confine our freeze bit to its AI job.
static bool stasisfoe_hook_on;  // (the Stasis part of this hook; WBIND alone installs it too)
static void stasisfoe_ai_body(Cpu *c);
static void stasisfoe_ai_job(Cpu *c) {
    uint64_t a = c->x[0];
    if (!wbind_dev() && wbind_mode() != 5) { stasisfoe_ai_body(c); return; }
    wbind_job_note(a, 2);  // (dev WBIND: order log; mode 5 places the weapon puppet before the game pushes its matrix)
    wbind5_place(c, a);
    c->x[0] = a;
    stasisfoe_ai_body(c);
    wbind_job_note(a, 4);
}
static void stasisfoe_ai_body(Cpu *c) {
    uint64_t a = c->x[0];
    if (stasisfoe_hook_on && stasisfoe_aim_actor(a) && enemy_thawed(a) && !(LD8(a + ENEMY_FLAGS) & ENEMY_SKIP_AI)) {
        ST8(a + ENEMY_FLAGS, LD8(a + ENEMY_FLAGS) | ENEMY_SKIP_AI);
        stasisfoe_ai_orig(c);
        ST8(a + ENEMY_FLAGS, LD8(a + ENEMY_FLAGS) & ~ENEMY_SKIP_AI);
    } else {
        stasisfoe_ai_orig(c);
    }
}
static void enemy_reapply(uint64_t a);
static void enemy_reapply_at(uint64_t a, int where);
static void enemy_look_job(Cpu *c, uint64_t a, bool before);

// (2026-11-18, events worker, dev `coop evanim`) calls of each wrapped job for one watched actor (the avatar)
static volatile uint64_t evjob_actor;
static volatile uint32_t evjob_calls[6];
static bool evanim_job(Cpu *c, int i, uint64_t a);  // (coop/evcalm.inc: an avatar in our event, unpaused)
static void thaw_call(Cpu *c, int i) {
    uint64_t a = c->x[0];
    if (a && a == evjob_actor) evjob_calls[i]++;
    if (evanim_job(c, i, a)) return;
    if (((thaw_mask >> i) & 1) && in_guest(a) && (a == thaw_dev_actor || enemy_thawed(a)) &&
        !stasisfoe_controls_actor(a) &&
        (LD8(a + ENEMY_FLAGS) & ENEMY_SKIP_AI)) {
        ST8(a + ENEMY_FLAGS, (uint8_t)(LD8(a + ENEMY_FLAGS) & ~ENEMY_SKIP_AI));
        if (i == 0) enemy_reapply_at(a, 0);  // (FACEPRE / FACECHECK)
        if (i == 0) enemy_look_job(c, a, true);  // (ENEMYLOOK: the spine solver the frozen copy's model update skips)
        thaw_orig[i](c);
        if (i == 0) enemy_look_job(c, a, false);
        ST8(a + ENEMY_FLAGS, (uint8_t)(LD8(a + ENEMY_FLAGS) | ENEMY_SKIP_AI));
        // Thawed jobs also move the copy on their own (job 0x700151f090 dragged it 30-50 m off the host's position;
        // with the put-back after that job only, half the samples were still 11-28 m off): put it back where the host
        // has it after every one. (FACECHECK: 1 + i says which job, for the facing numbers.)
        enemy_reapply_at(a, 1 + i);
    } else {
        thaw_orig[i](c);
    }
}
static void thaw_job0(Cpu *c) {
    uint64_t a = c->x[0];
    wbind_job_note(a, 1);
    thaw_call(c, 0);
    wbind_job_note(a, 3);
}
static void thaw_job1(Cpu *c) { thaw_call(c, 1); }
static void thaw_job2(Cpu *c) { thaw_call(c, 2); }
static void thaw_job3(Cpu *c) { thaw_call(c, 3); }
static void thaw_job4(Cpu *c) { thaw_call(c, 4); }
static void thaw_job5(Cpu *c) { thaw_call(c, 5); }
static void lightning_hooks_init(void);  // weather.inc
static void elemarrow_hooks_init(void);  // elemarrow.inc
static void treelink_hooks_init(void);  // trees.inc (TREELINK, #117)

// YIGAREPLACE (GitHub #135 / #136, kdsirius 2026-12-17: two guest crashes on 0.6.7, same object; also #117 / #118)
// A disguised Yiga traveller (Npc_Assassin_*) reveals itself with the AI action CreateAndReplaceAssassin (vtable
// 0x7001bdf8d8). Its enter creates an Enemy_Assassin_Junior and keeps a plain pointer to it at +0x28; its calc (slot
// +0xf8) places that Yiga and sets +0x30, and its finalize (slot +0x98) deletes the Yiga if calc never ran. When the
// Yiga is deleted before that (co-op's duplicate-spawn rule, a death reload's teardown), the pointer dangles: calc
// writes through it (#136) or finalize deletes it twice (#135). The three are vtable-called, so they are wrapped: enter
// records the Yiga's address, class table and proc id; before calc / finalize a pointer that no longer matches is
// cleared, and the game takes its own "no Yiga" path (the traveller stays a traveller) instead of crashing.
// SAVAGEWIND_COOP_YIGAREPLACE=0: as before. (dev) SAVAGEWIND_COOP_YIGAREPLACE_BREAK=1: the first created Yiga is
// deleted right after enter, as the bug does (with the guard off this must crash).
#define A_YIGAREPLACE_ENTER 0x700061eeb0ull
#define A_YIGAREPLACE_CALC 0x700061f0a0ull
#define A_YIGAREPLACE_FINAL 0x700061f268ull
#define YIGAREPLACE_N 16
static GuestFn yigarep_enter_orig, yigarep_calc_orig, yigarep_final_orig;
static int yigarep_c = -1, yigarep_break = -1;
// (dev) `coop yigainject <hex>`: a Yiga we spawned; the next reveal enter that made none gets it at +0x28 (a dev-spawned
// traveller's own create returns NULL), so calc / finalize / the break run on the same path as a real reveal.
static volatile uint64_t yigarep_inject;
static volatile uint64_t yigarep_npc;  // (dev, BREAK=3) the traveller to delete later: `coop yigakill`
static volatile int yigarep_kill;
static struct { uint64_t action, p, vt, unit; uint32_t id; } yigarep[YIGAREPLACE_N];
static int yigarep_w;
static volatile long yigarep_lock;
static void yigarep_take(void) { while (__sync_lock_test_and_set(&yigarep_lock, 1)) { } }
static void yigarep_give(void) { __sync_lock_release(&yigarep_lock); }
static bool yigarep_holds(uint64_t actor) {
    if (!actor) return false;
    bool held = false;
    yigarep_take();
    for (int i = 0; i < YIGAREPLACE_N; i++)
        if (yigarep[i].action && yigarep[i].p == actor) { held = true; break; }
    yigarep_give();
    return held;
}
static void yigarep_enter_hook(Cpu *c) {
    uint64_t action = c->x[0];
    yigarep_enter_orig(c);
    uint64_t p = in_guest(action + 0x38) ? LD64(action + 0x28) : 0;
    if (!p && yigarep_inject && in_guest(action + 0x38)) {
        p = yigarep_inject, yigarep_inject = 0;
        ST64(action + 0x28, p);
        LOG("[coop] yigareplace: (dev) the reveal made no Yiga: given %llx\n", (unsigned long long)p);
    }
    if (yigarep_break >= 0 && sw_text(YIGAREPLACE_TRACE))
        LOG("[coop] yigareplace: (trace) enter action %llx -> +0x28 %llx\n", (unsigned long long)action, (unsigned long long)p);
    if (!p || !in_guest(p + 0x180)) return;
    yigarep_take();
    int k = -1;
    for (int i = 0; i < YIGAREPLACE_N && k < 0; i++) if (yigarep[i].action == action) k = i;
    for (int i = 0; i < YIGAREPLACE_N && k < 0; i++) if (!yigarep[i].action) k = i;
    if (k < 0) k = yigarep_w++ % YIGAREPLACE_N;  // (ring: a record whose finalize never came is overwritten)
    yigarep[k].action = action, yigarep[k].p = p, yigarep[k].vt = LD64(p), yigarep[k].unit = LD64(p + PROC_UNIT);
    yigarep[k].id = LD32(p + PROC_ID);
    yigarep_give();
    LOG("[coop] yigareplace: a traveller reveals itself: Yiga %llx made (id %u)\n", (unsigned long long)p,
        LD32(p + PROC_ID));
    if (yigarep_break == 3) yigarep_npc = in_guest(action + 0x10) ? LD64(action + 8) : 0;  // (#135: Yiga now, traveller later)
    if (yigarep_break == 1 || yigarep_break == 2 || yigarep_break == 3) {
        int mode = yigarep_break;
        yigarep_break = 0;
        Cpu saved = *c;
        despawn_now(c, p, ACTOR_DELETE_REASON);
        *c = saved;
        LOG("[coop] yigareplace: (dev) the new Yiga deleted before the reveal places it\n");
        // (2 = the #135 path: the traveller goes too, so the action is finalized on delete without calc running)
        uint64_t npc = in_guest(action + 0x10) ? LD64(action + 8) : 0;
        if (mode == 2 && in_guest(npc + PROC_ID + 4)) {
            despawn_now(c, npc, ACTOR_DELETE_REASON);
            *c = saved;
            LOG("[coop] yigareplace: (dev) the traveller %llx deleted too (finalize path)\n", (unsigned long long)npc);
        }
    }
}
// Clears +0x28 when it no longer holds the Yiga enter made. `drop`: forget the record (finalize).
static void yigarep_check(uint64_t action, const char *step, bool drop) {
    if (!in_guest(action + 0x38)) return;
    uint64_t p = LD64(action + 0x28);
    yigarep_take();
    int k = -1;
    for (int i = 0; i < YIGAREPLACE_N && k < 0; i++) if (yigarep[i].action == action) k = i;
    const char *why = NULL;
    if (p) {
        if (k < 0) why = "not recorded";
        else if (yigarep[k].p != p) why = "another pointer";
        else if (!in_guest(p + 0x180)) why = "not in memory";
        else if (LD64(p) != yigarep[k].vt) why = "class table changed";
        else if (LD32(p + PROC_ID) != yigarep[k].id) why = "another actor there now";
        else if (LD8(p + PROC_STATE) == 3) why = "deleting";
        else if ((int32_t)LD32(p + 0x178) < 0) why = "dying";
        else if (yigarep[k].unit &&
                 (!in_guest(yigarep[k].unit + UNIT_ACTOR + 8) || LD32(yigarep[k].unit + UNIT_ID) != yigarep[k].id ||
                  LD64(yigarep[k].unit + UNIT_ACTOR) != p))
            why = "unit detached";
    }
    if (k >= 0 && (drop || why)) yigarep[k].action = 0;
    yigarep_give();
    if (!why) return;
    ST64(action + 0x28, 0);
    LOG("[coop] yigareplace: the Yiga this traveller made is gone (%s) at %s: link dropped, no crash\n", why, step);
}
static void yigarep_calc_hook(Cpu *c) {
    static int n;
    if (sw_text(YIGAREPLACE_TRACE) && n++ < 20)
        LOG("[coop] yigareplace: (trace) calc action %llx +0x28 %llx\n", (unsigned long long)c->x[0],
            (unsigned long long)(in_guest(c->x[0] + 0x38) ? LD64(c->x[0] + 0x28) : 0));
    yigarep_check(c->x[0], "calc", false);
    yigarep_calc_orig(c);
}
static void yigarep_final_hook(Cpu *c) {
    if (sw_text(YIGAREPLACE_TRACE))
        LOG("[coop] yigareplace: (trace) finalize action %llx +0x28 %llx\n", (unsigned long long)c->x[0],
            (unsigned long long)(in_guest(c->x[0] + 0x38) ? LD64(c->x[0] + 0x28) : 0));
    yigarep_check(c->x[0], "finalize", true);
    yigarep_final_orig(c);
}
static bool yigarep_on(void) {
    return sw_on_c(YIGAREPLACE, &yigarep_c);
}
static void yigarep_hooks_init(void) {
    const char *br = sw_text(YIGAREPLACE_BREAK);
    yigarep_break = br ? atoi(br) : 0;
    bool guard = yigarep_on();
    if (!guard && !yigarep_break) return;
    if ((yigarep_enter_orig = dispatch_lookup(A_YIGAREPLACE_ENTER)))
        hle_override(A_YIGAREPLACE_ENTER, yigarep_enter_hook, "coop Yiga reveal enter (record)");
    if (guard && (yigarep_calc_orig = dispatch_lookup(A_YIGAREPLACE_CALC)))
        hle_override(A_YIGAREPLACE_CALC, yigarep_calc_hook, "coop Yiga reveal calc (dangling Yiga guard)");
    if (guard && (yigarep_final_orig = dispatch_lookup(A_YIGAREPLACE_FINAL)))
        hle_override(A_YIGAREPLACE_FINAL, yigarep_final_hook, "coop Yiga reveal finalize (dangling Yiga guard)");
    LOG("[coop] yigareplace: guard %s, hooks enter %s calc %s finalize %s%s\n", guard ? "on" : "off",
        yigarep_enter_orig ? "on" : "not found", yigarep_calc_orig ? "on" : "-", yigarep_final_orig ? "on" : "-",
        yigarep_break ? " ((dev) break armed)" : "");
}

// Before the game runs (runtime/main.c): overrides are only seen by calls not yet cached. Co-op only.
void coop_hooks_init(void) {
    static const HostFn wraps[THAW_JOBS] = {thaw_job0, thaw_job1, thaw_job2, thaw_job3, thaw_job4, thaw_job5};
    const char *port = sw_text(PORT), *peer = sw_text(PEER);
    // (coop-menu) the menu may start co-op later, and hooks cannot be added then: installed too when it is on (they
    // only pass the call on while no partner's avatar / enemy copy exists)
    if ((!port || !*port) && (!peer || !*peer) && !coop_menu_on()) return;
    if (sw_text(THAW_MASK)) thaw_mask = (int)strtol(sw_text(THAW_MASK), NULL, 0);
    if (!code_matches()) { LOG("[coop] thaw: game code differs, off\n"); return; }
    astree_hooks_init();  // (protocol 29, coop/astree.inc) the avatar's AS inputs after the NPC's own update
    lightning_hooks_init();
    elemarrow_hooks_init();
    treelink_hooks_init();
    yigarep_hooks_init();
    if (hpgauge_on()) {  // (HPGAUGE)
        if ((enemy_maxlife_orig = dispatch_lookup(A_ENEMY_MAXLIFE)))
            hle_override(A_ENEMY_MAXLIFE, enemy_maxlife_hook, "coop enemy max life (health bar)");
        if ((enemy_maxlife_lv_orig = dispatch_lookup(A_ENEMY_MAXLIFE_LV)))
            hle_override(A_ENEMY_MAXLIFE_LV, enemy_maxlife_lv_hook, "coop enemy max life, levelled");
        LOG("[coop] hpgauge: max life hooks %s / %s\n", enemy_maxlife_orig ? "on" : "not found",
            enemy_maxlife_lv_orig ? "on" : "not found");
    }
    for (int i = 0; i < THAW_JOBS; i++)
        if (!(thaw_orig[i] = dispatch_lookup(thaw_jobs[i]))) { LOG("[coop] thaw: job %llx not found, off\n",
                                                                    (unsigned long long)thaw_jobs[i]); return; }
    for (int i = 0; i < THAW_JOBS; i++) hle_override(thaw_jobs[i], wraps[i], "coop thaw job");
    stasisfoe_hook_on = sw_on(STASISFOLLOW) && sw_on(STASISFOE) &&
                        sw_on(STASIS);
    if ((stasisfoe_hook_on || wbind_dev() || wbind_mode() == 5) && (stasisfoe_ai_orig = dispatch_lookup(0x700151f9d4ull)))
        hle_override(0x700151f9d4ull, stasisfoe_ai_job, "coop Stasis follower AI");
    LOG("[coop] thaw: %d actor jobs wrapped\n", THAW_JOBS);
}

// Guest: follow the host's copy (AI off) while its position is fresh and the enemy is alive; else run our own AI.
// The guest's copy plays the host's AS (slot 0): with its AI off nothing else picks one. SAVAGEWIND_COOP_ENEMY_ANIM=0
// turns this off (tests: compare with and without).
static bool enemy_anim_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(ENEMY_ANIM);
    return on;
}

// ---- (2026-11-16, ENEMYLOOK, protocol 55) whom the enemy's head looks at. Reported: on a target switch, enemies aim
// at one player while their head looks at the other. An actor's look-at object (aim.inc: obj = **(actor+0x5a0);
// +0x18 world target, +0x9c u16 bit 0x10 battle, +0xe4 u32 bit 0x2 look request) is fed every frame by its own AI;
// the follower's copy has its AI off, so its target stayed wherever its own AI last put it while the body (copied)
// turned to the owner's target. The owner sends whether its enemy looks at a player and which one (the one nearer
// the look target); the follower points its copy's look-at at the same player in its game (the owner's own Link =
// our avatar, the owner's partner = our Link). SAVAGEWIND_COOP_ENEMYLOOK=0: off (dev `coop enemylook 0|1`).
static volatile int enemylook_mode = -1;
static bool enemylook_on(void) {
    if (enemylook_mode < 0) enemylook_mode = sw_on(ENEMYLOOK);
    return enemylook_mode;
}
#define ENEMY_LOOK_HEIGHT 1.5f  // follower: look at this height above the player's feet (m)
#define ENEMY_LOOK_NEAR 4.0f // the look target counts as "at a player" this close to that player (m)
static uint64_t enemy_look_obj(uint64_t actor) {
    uint64_t h = in_guest(actor) ? LD64(actor + 0x5a0) : 0, o = in_guest(h) ? LD64(h) : 0;
    return in_guest(o) ? o : 0;
}
static float look_dist(const float *t, const float *pos) {
    float dx = t[0] - pos[0], dy = t[1] - pos[1], dz = t[2] - pos[2];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}
// (n6, protocol 61, MULTILOOK) More than two players: the owner also names the player by id (COOP_ENEMY_LOOK_PID:
// its own Link = our id, else the nearest remote avatar's player, extras included), and a follower turns its copy's
// head to that player (our Link when it is our id, else that player's avatar drawn here). With two players the id
// names the same player LOOK_PARTNER does. SAVAGEWIND_COOP_MULTILOOK=0: no ids (the protocol-55 rule only).

static bool multilook_on(void) { static int on = -1; if (on < 0) on = sw_on(MULTILOOK); return on; }
static uint64_t rav_actor_of(int pid) {  // the avatar of player pid drawn here (0: none)
    for (int t = 0; t < rav_n; t++)
        if (rav[t].pid == pid && in_guest(rav[t].actor)) return rav[t].actor;
    return 0;
}
// Owner: the COOP_ENEMY_LOOK* flags for an enemy we run.
static uint32_t enemy_look_flags(uint64_t actor) {
    uint64_t o = enemy_look_obj(actor);
    if (!enemylook_on() || !o || !(LD32(o + 0xe4) & 2)) return 0;
    const float *t = (const float *)(uintptr_t)(o + 0x18);
    if (!isfinite(t[0] + t[1] + t[2])) return 0;
    float dm = look_dist(t, (const float *)(uintptr_t)(player_info_ptr() + 0x88)), dp = 1e9f;
    if (rp->avatar.actor && avatar_alive()) {
        const float *am = (const float *)(uintptr_t)(rp->avatar.actor + ACTOR_MTX);
        float ap[3] = {am[3], am[7], am[11]};
        dp = look_dist(t, ap);
    }
    // (n6) the nearest extra player's avatar
    int xpid = -1;
    float dx = 1e9f;
    for (int k = 0; multilook_on() && k < rav_n; k++) {
        if (rav[k].partner || !in_guest(rav[k].actor)) continue;
        const float *am = (const float *)(uintptr_t)(rav[k].actor + ACTOR_MTX);
        float ap[3] = {am[3], am[7], am[11]}, d = look_dist(t, ap);
        if (d < dx) dx = d, xpid = rav[k].pid;
    }
    if (dm > ENEMY_LOOK_NEAR && dp > ENEMY_LOOK_NEAR && dx > ENEMY_LOOK_NEAR) return 0;  // (something else: no player)
    uint32_t battle = (LD16(o + 0x9c) & 0x10) ? COOP_ENEMY_LOOK_BATTLE : 0;
    if (dx < dm && dx < dp) {  // (an extra player: only by id)
        if (xpid < 0 || xpid >= COOP_MAX_PLAYERS) return 0;
        return COOP_ENEMY_LOOK | battle | COOP_ENEMY_LOOK_PID | ((uint32_t)xpid << COOP_ENEMY_LOOK_PID_SHIFT);
    }
    uint32_t f = COOP_ENEMY_LOOK | (dp < dm ? COOP_ENEMY_LOOK_PARTNER : 0) | battle;
    int pid = dp < dm ? coop_net_partner_id() : coop_net_my_id();
    if (multilook_on() && pid >= 0 && pid < COOP_MAX_PLAYERS)
        f |= COOP_ENEMY_LOOK_PID | ((uint32_t)pid << COOP_ENEMY_LOOK_PID_SHIFT);
    return f;
}
// Follower: point the copy's look-at where the owner's enemy looks (called every frame while it follows); enemy_look_job
// runs the game's spine solver for it (0x70010e9494(obj+0x10, obj+8): yaw/pitch per node). Probe 2026-11-16: the game runs
// that solver only from the model update FUN_7101525f3c, gated by the skip-AI bit (actor+0x518 & 0x40) that a
// following copy has set: its head never turned at all (yaw 0, request bit dropped every frame) while the owner's
// looked at its player. The thawed job 0x700151f090 then turns the nodes' yaw/pitch into the bones (aim.inc notes).
#define A_LOOK_SOLVE 0x70010e9494ull
static void enemy_look_follow(Cpu *c, struct Enemy *e) {
    (void)c;
    uint64_t o = enemy_look_obj(e->actor);
    if (!enemylook_on() || !o) return;
    uint32_t fl = 0;
    double fage = 99;
    if (!coop_net_remote_enemy_flags(e->hash, &fl, &fage) || fage > ENEMY_FOLLOW_MAX_AGE) return;
    uint64_t who = 0;
    int look_pid = -1;  // (n6: the player named by id; -1: the protocol-55 rule)
    if ((fl & COOP_ENEMY_LOOK) && (fl & COOP_ENEMY_LOOK_PID) && multilook_on())
        look_pid = (int)((fl & COOP_ENEMY_LOOK_PID_MASK) >> COOP_ENEMY_LOOK_PID_SHIFT);
    if (look_pid >= 0) who = look_pid == coop_net_my_id() ? LD64(player_info_ptr() + 0x60) : rav_actor_of(look_pid);
    else if (fl & COOP_ENEMY_LOOK) who = (fl & COOP_ENEMY_LOOK_PARTNER) ? LD64(player_info_ptr() + 0x60)
                                         : (rp->avatar.actor && avatar_alive() ? rp->avatar.actor : 0);
    uint32_t req = LD32(o + 0xe4);
    if (!in_guest(who)) {
        if (req & 2) ST32(o + 0xe4, req & ~0xc02u);  // (as the game's "drop the request", 0x71010e7644)
        e->look_who = 0;
        e->look_req = false;
    } else {
        const float *m = (const float *)(uintptr_t)(who + ACTOR_MTX);
        float t[3] = {m[3], m[7] + ENEMY_LOOK_HEIGHT, m[11]};
        memcpy((void *)(uintptr_t)(o + 0x18), t, 12);
        ST32(o + 0xe4, req | 2);
        e->look_req = true;
        uint16_t b = LD16(o + 0x9c);
        ST16(o + 0x9c, (fl & COOP_ENEMY_LOOK_BATTLE) ? (uint16_t)(b | 0x10) : (uint16_t)(b & ~0x10));
        if (e->look_who != who) {
            e->look_who = who;
            bool ours = look_pid >= 0 ? look_pid == coop_net_my_id() : (fl & COOP_ENEMY_LOOK_PARTNER) != 0;
            if (ours || look_pid < 0 || look_pid == coop_net_partner_id())
                LOG("[coop] enemy %s %u looks at %s (as the other side's)\n", e->name, e->hash,
                    ours ? "our player" : "the avatar");
            else
                LOG("[coop] enemy %s %u looks at player %d's avatar (as the other side's)\n", e->name, e->hash, look_pid);
        }
    }
}
// (job thread, from thaw_call around the thawed job 0x700151f090 of a following copy) The game's own frame runs the
// spine solver in the model update, which the frozen copy skips; we run it right before job 0, which turns the nodes'
// yaw/pitch into bone deltas (FUN_7101524db0 -> FUN_71010e9fd0). Probe 2026-11-16 run 4: solving at our frame start
// gave yaw -0.08 that was ~0 again by the next frame start. SAVAGEWIND_COOP_LOOKTRACE=1 (dev): yaw before / after.
// Hardened 2026-11-16 (one unexplained crash in run 5: a followed Bokoblin with a garbage vtable called from a job a
// few seconds after this first ran): the job thread reads only the look_pub_* lists (never enemies[], which the game
// thread changes) and solves only when the actor's vtable and look-at object are still the ones recorded when the
// copy began to follow, the vtable lies in the main module, and the node list looks sane. Skipped otherwise.
#define LOOK_NODES_MAX 16
static bool look_vt_ok(uint64_t vt) { return vt >= 0x7000000000ull && vt < 0x7003000000ull; }
static void enemy_look_job(Cpu *c, uint64_t a, bool before) {
    if (!enemylook_on()) return;
    int k = 0;
    while (k < FOLLOW_MAX && look_pub_actor[k] && look_pub_actor[k] != a) k++;
    if (k >= FOLLOW_MAX || look_pub_actor[k] != a) return;
    uint64_t vt = LD64(a), o = enemy_look_obj(a);
    if (!o || vt != look_pub_vt[k] || !look_vt_ok(vt) || o != look_pub_obj[k]) return;
    uint32_t nc = LD32(o + 0x28);
    uint64_t nodes = LD64(o + 0x30);
    if (nc > LOOK_NODES_MAX || (nc && !in_guest(nodes + (uint64_t)nc * 0x180))) return;
    bool req = look_pub_req[k];
    static int trace = -1;
    if (trace < 0) trace = sw_on(LOOKTRACE);
    bool nn = nc && in_guest(nodes);
    static _Thread_local float y0, y1;
    static _Thread_local uint32_t r0;
    if (before) {
        if (req) ST32(o + 0xe4, LD32(o + 0xe4) | 2);
        if (nn) memcpy(&y0, (void *)(uintptr_t)(nodes + 0x134), 4);
        r0 = LD32(o + 0xe4);
        Cpu saved = *c;  // (also without a request: the angles ease back to straight ahead)
        c->x[0] = o + 0x10; c->x[1] = o + 8;
        guest_call(c, A_LOOK_SOLVE);
        *c = saved;
        if (nn) memcpy(&y1, (void *)(uintptr_t)(nodes + 0x134), 4);
        return;
    }
    static uint64_t tr_ns;
    if (trace && nn && req && plat_now_ns() - tr_ns > 400000000ull) {
        tr_ns = plat_now_ns();
        float y2;
        memcpy(&y2, (void *)(uintptr_t)(nodes + 0x134), 4);
        LOG("[coop] looktrace %llx: req %x yaw %.3f -> solver %.3f -> after job 0 %.3f (req now %x)\n",
            (unsigned long long)a, r0, y0, y1, y2, LD32(o + 0xe4));
    }
}

static uint64_t enemy_target_actor(uint64_t enemy);
// (2026-11-18, LOOKDIAG, dev: SAVAGEWIND_COOP_LOOKDIAG=1) ~4 lines/s per living enemy within 25 m of our Link: who runs
// it, its AS, whom it attacks, where its body faces and where its look-at points (degrees from the body's forward to
// our Link / the avatar / the look target; + = to its left), the look-at nodes' summed yaw (the head turn, degrees).
static void enemy_look_diag(Cpu *c, struct Enemy *e, uint64_t now) {
    static int on = -1;
    if (on < 0) on = sw_on(LOOKDIAG);
    static uint64_t last[ENEMY_TABLE];
    int idx = (int)(e - enemies);
    if (!on || idx < 0 || idx >= ENEMY_TABLE || now - last[idx] < 250000000ull) return;
    const float *em = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
    uint64_t pa = LD64(player_info_ptr() + 0x60);
    if (!in_guest(pa)) return;
    const float *pm = (const float *)(uintptr_t)(pa + ACTOR_MTX);
    float dx = pm[3] - em[3], dz = pm[11] - em[11];
    if (dx * dx + dz * dz > 25.0f * 25.0f) return;
    last[idx] = now;
    float fy = atan2f(em[2], em[10]);  // (body forward, yaw: 0 = +z, 90 = +x)
#define LD_ANG(px, pz) ({ float a_ = (atan2f((px) - em[3], (pz) - em[11]) - fy) * 57.29578f; \
        while (a_ > 180) a_ -= 360; while (a_ < -180) a_ += 360; a_; })
    float ap = LD_ANG(pm[3], pm[11]), aa = 999, al = 999, hy = 0;
    uint64_t av = rp->avatar.actor && avatar_alive() ? rp->avatar.actor : 0;
    if (av) { const float *m = (const float *)(uintptr_t)(av + ACTOR_MTX); aa = LD_ANG(m[3], m[11]); }
    uint64_t o = enemy_look_obj(e->actor);
    uint32_t req = 0, nc = 0;
    const char *lw = "-";
    if (o) {
        const float *t = (const float *)(uintptr_t)(o + 0x18);
        req = LD32(o + 0xe4);
        if (isfinite(t[0] + t[2])) al = LD_ANG(t[0], t[2]);
        float pp[3] = {pm[3], pm[7], pm[11]}, dpl = look_dist(t, pp), dav = 1e9f;
        if (av) { const float *m = (const float *)(uintptr_t)(av + ACTOR_MTX); float q[3] = {m[3], m[7], m[11]}; dav = look_dist(t, q); }
        lw = dpl < dav ? (dpl < ENEMY_LOOK_NEAR + 1 ? "PLAYER" : "near-none") : (dav < ENEMY_LOOK_NEAR + 1 ? "AVATAR" : "near-none");
        nc = LD32(o + 0x28);
        uint64_t nodes = LD64(o + 0x30);
        for (uint32_t k = 0; k < nc && k < LOOK_NODES_MAX && in_guest(nodes + (uint64_t)(k + 1) * 0x180); k++) {
            float y;
            memcpy(&y, (void *)(uintptr_t)(nodes + (uint64_t)k * 0x180 + 0x134), 4);
            if (isfinite(y)) hy += y;
        }
    }
#undef LD_ANG
    uint64_t ta = enemy_target_actor(e->actor);
    char as[64];
    player_as_name(c, e->actor, as, sizeof as);
    uint32_t fl = 0;
    double fage = 99;
    coop_net_remote_enemy_flags(e->hash, &fl, &fage);
    LOG("[coop] lookdiag %u %s AS %s target %s | body->player %.0f body->avatar %.0f body->look %.0f look@%s req %x "
        "nodes %u headyaw %.0f | sends %x their %x%s\n", e->hash, e->mine ? "OWNER" : e->following ? "FOLLOW" : "other",
        as, ta == pa ? "PLAYER" : (av && ta == av) ? "AVATAR" : ta ? "other" : "none", ap, aa, al, lw, req, nc,
        hy * 57.29578f, e->mine ? enemy_look_flags(e->actor) : 0,
        fl & (COOP_ENEMY_LOOK | COOP_ENEMY_LOOK_PARTNER | COOP_ENEMY_LOOK_BATTLE | COOP_ENEMY_LOOK_PID),
        e->tgt_partner ? " steered" : "");
}

#define WARM_NS 1500000000ull
static bool warm_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(ENEMY_WARM);
    return on;
}
// (2026-11-27, STALRISE; 3-player split playtest: "when p2 loaded, the stalkoblins were already in p1 game, so he
// didnt get them") A Stal body still underground has no physics body, so it cannot follow; it stayed buried until this
// game's own AI raised it, while the other side's fought. When the other side's is up (any AS but an UnderGround* one)
// and ours has no body: ours plays its rise (UnderGroundAppear), again every 4 s while it has no body - whoever runs
// it (second playtest: one try right after loading did nothing, and a fight hand-over to the buried side stopped the
// tries). (issue #5) Not when the other side's digs itself in (GroundEscape: a Stalkoblin that cannot reach the
// player goes back underground and comes up elsewhere; it had made ours climb straight out again). Then it follows (or runs) once its body is there. SAVAGEWIND_COOP_STALRISE=0: off.
static void stal_rise(Cpu *c, struct Enemy *e, uint64_t now) {
    static int rise_c = -1;
    if (!stal_body_name(e->name) || !sw_on_c(STALRISE, &rise_c)) return;
    if (enemy_body(e->actor)) {
        if (e->rise_n) LOG("[coop] enemy %s %u: up here now (after %d rise(s))\n", e->name, e->hash, e->rise_n);
        e->rise_n = 0;
        return;
    }
    // (issue #5, fight test 2026-11-28: a new buried copy was made to rise in its very first frame, before its own AI
    // had ever run, and stood at its spawn spot in UnderGroundAppear for minutes.) STALWAIT: a new copy's own AI runs
    // first (3 s). SAVAGEWIND_COOP_STALWAIT=0: off.
    static int wait_c = -1;
    // (STALBORN, 2026-12-03) born_ns is set after this frame's `now` was taken: on the attach frame now - born_ns
    // wrapped around and the wait was skipped (every re-made copy was forced to "rise" at once and stayed buried).
    if ((int64_t)(now - e->born_ns) < 3000000000ll && sw_on_c(STALWAIT, &wait_c)) return;
    // (STALSKULLHIT, probe_stalskull dev-1203-203054) Its skull was broken less than 8 s ago: the runner's body dies
    // with it (STALSKULLDIE, then STALFATE here); an awake replacement now came with a new skull of its own.
    uint32_t hid = stal_head_id(e->hash);
    for (int h = 0; h < enemy_count; h++)
        if (enemies[h].hash == hid && stal_head_name(enemies[h].name) && enemies[h].skullbroke_ns &&
            now - enemies[h].skullbroke_ns < 8000000000ull)
            return;
    float p[3], rot[4];
    double age = 99;
    char as[32];
    if (!(coop_net_remote_enemy_pos(e->hash, p, rot, &age, as, sizeof as) && age < ENEMY_FOLLOW_MAX_AGE) || !as[0] ||
        !strncmp(as, "UnderGround", 11) || !strcmp(as, "GroundEscape") || !strcmp(as, "Die") || now - e->rise_ns < 4000000000ull ||
        !local_in_world())
        return;
    char cur[64];
    player_as_name(c, e->actor, cur, sizeof cur);
    // (third playtest: 3 games at 20-40 fps, the rise takes longer than 4 s there, and each retry restarted it: never
    // up in 9 tries) While our rise still plays, let it finish; restart it only if it is stuck for 30 s.
    if ((!strcmp(cur, "UnderGroundAppear") || !strcmp(cur, "Unite")) && e->rise_n && now - e->rise_ns < 30000000000ull)
        return;
    e->rise_ns = now, e->rise_n++;
    // (issue #5, STALUNITE) A body that fell apart (BlownOff) comes back here as a NEW, buried actor while the other
    // side's pulls itself together where it fell (PreUnite / Unite): ours does the same instead of climbing out of the
    // ground (players saw it vanish and rise again). SAVAGEWIND_COOP_STALUNITE=0: always the rise.
    static int unite_c = -1;
    bool unite = (!strcmp(as, "BlownOff") || !strcmp(as, "PreUnite") || !strcmp(as, "Unite")) &&
                 sw_on_c(STALUNITE, &unite_c);
    // (STALWAKE, 2026-12-03) The game sometimes deletes a followed copy and makes it again buried at its spawn spot
    // (cause not found: not the life check of the thawed jobs, not a delete request seen by our hooks). That copy then
    // stays in UnderGroundAppear: the animation alone does not run the game's appear action, and doing that action's
    // first step by hand (hide bit off, physics up) left it pinned to its spawn spot (the action's leave step never
    // ran). So, like a dormant Chuchu (chuchu_rise), it is replaced by an awake body made at the other side's place:
    // the buried body is left asleep, its skull removed; the new body's own skull pairs again (STALHEAD, same shared id).
    // SAVAGEWIND_COOP_STALWAKE=0: off (only the animation, as before).
    // (STALWAKE2, 2026-12-03, probe_stalpad dev-1203-192001: our hit on a following copy lying in pieces made the game
    // kill it (its own kill report ~1 s later; padded life, and a hit on the runner's pile only speeds up its Unite);
    // the re-made buried copy played Unite, which does nothing on a buried body, and the next try waited 30 s: stuck
    // at its spawn spot 18 m away. The awake replacement now also while the other side's is in pieces; it then plays
    // their BlownOff/PreUnite/Unite and its skull comes off with theirs (STALSKULL). SAVAGEWIND_COOP_STALWAKE2=0: off.)
    static int wake_c = -1, wake2_c = -1;
    if ((!unite || sw_on_c(STALWAKE2, &wake2_c)) && !e->spawned && !spawn_hold() &&
        sw_on_c(STALWAKE, &wake_c)) {
        uint64_t a = spawn_now(c, e->name, p);
        if (!a) {
            LOG("[coop] enemy %s %u: buried copy, wake refused (try %d)\n", e->name, e->hash, e->rise_n);
            return;
        }
        uint32_t hid = stal_head_id(e->hash);
        for (int i = 0; i < enemy_count; i++) {
            struct Enemy *h = &enemies[i];
            if (h->hash != hid || !h->actor || !stal_head_name(h->name)) continue;
            despawn_now(c, h->actor, ACTOR_DELETE_REASON);
            h->actor = 0, h->following = false, h->skull_off = false, h->skull_body = 0;
        }
        // The buried body itself stays in its map slot, asleep (AI off, still hidden underground): removed, the game
        // made it again about every second while a player was near (hitches up to 0.5 s). enemy_seen ignores it.
        ST8(e->actor + ENEMY_FLAGS, (uint8_t)(LD8(e->actor + ENEMY_FLAGS) | ENEMY_SKIP_AI));
        e->wake_buried = e->actor;
        e->actor = a;
        e->unit = LD64(a + PROC_UNIT);
        e->unit_id = LD32(a + PROC_ID);
        e->following = false, e->mtx_follow = false, e->body = 0;
        e->playing[0] = 0;
        e->born_ns = now - 20000000000ull;  // (follows at once: no AI warm-up / STALCLIMB, its own AI never runs)
        int32_t life = (int32_t)LD32(a + ENEMY_LIFE);
        if (life > 0 && life <= 100000) e->last = life;
        LOG("[coop] enemy %s %u: buried copy here while the other side's is up (AS %s): replaced by an awake one at "
            "%.1f %.1f %.1f (try %d, %s)\n", e->name, e->hash, as, p[0], p[1], p[2], e->rise_n,
            e->mine ? "we run it" : "the other side runs it");
        return;
    }
    play_anim(c, e->actor, unite ? "Unite" : "UnderGroundAppear", 0);
    if (e->rise_n <= 3 || e->rise_n % 15 == 0)
        LOG("[coop] enemy %s %u: still underground here (AS %s) while the other side's is up (AS %s): %s (try %d, "
            "%s)\n", e->name, e->hash, cur[0] ? cur : "-", as, unite ? "pulls itself together" : "rises", e->rise_n, e->mine ? "we run it" : "the other side runs it");
}

// (2026-11-29, CHUCHU) A map-placed ambush Chuchu (IsNearCreate: true) stays dormant/underground here (life 1, no AS,
// no physics body) while our player is >15 m away even after the other player popped it up. Replace the dormant copy
// with an awake actor of the same kind at the owner's position, keeping the same map HashId slot so it follows, shares
// health/death, and can take over AI cleanly.
static void chuchu_rise(Cpu *c, struct Enemy *e, uint64_t now) {
    if (!chuchu_on() || !chuchu_name(e->name) || e->spawned || e->last <= 0) return;
    if (chuchu_dead(e->hash)) {  // (108, BUG #6) killed here: never wake this dormant map actor again
        if (e->actor && !enemy_body(e->actor)) {
            LOG("[coop] enemy %s %u: dormant but dead here: removed instead of woken\n", e->name, e->hash);
            despawn_now(c, e->actor, ACTOR_DELETE_REASON);
            e->actor = 0, e->following = false;
        }
        return;
    }
    if (enemy_body(e->actor)) {
        if (e->rise_n) {
            LOG("[coop] enemy %s %u: Chuchu up here now (after %d wake(s))\n", e->name, e->hash, e->rise_n);
            e->rise_n = 0;
        }
        return;
    }
    if ((int64_t)(now - e->born_ns) < 1000000000ll || now - e->rise_ns < 4000000000ull || !local_in_world() || spawn_hold())
        return;
    float p[3], rot[4];
    double age = 99;
    char as[32] = "";
    if (!(coop_net_remote_enemy_pos(e->hash, p, rot, &age, as, sizeof as) && age < ENEMY_FOLLOW_MAX_AGE)) return;
    if (!as[0] || !strcmp(as, "Die") || !strcmp(as, "Disappear")) return;
    e->rise_ns = now;
    e->rise_n++;
    uint64_t a = spawn_now(c, e->name, p);
    if (!a) {
        LOG("[coop] enemy %s %u: dormant Chuchu wake refused (try %d)\n", e->name, e->hash, e->rise_n);
        return;
    }
    despawn_now(c, e->actor, ACTOR_DELETE_REASON);
    e->actor = a;
    e->unit = LD64(a + PROC_UNIT);
    e->unit_id = LD32(a + PROC_ID);
    e->following = false;
    e->playing[0] = 0;
    e->born_ns = now;
    e->hp_pct = 0;
    int32_t life = (int32_t)LD32(a + ENEMY_LIFE);
    if (life > e->base && life <= 100000) e->base = life;
    if (life > e->raw && life <= 100000) e->raw = life;
    e->last = life;
    LOG("[coop] enemy %s %u: still underground here while the other side's is up (AS %s): woke copy at %.1f %.1f %.1f "
        "(life %d, try %d)\n", e->name, e->hash, as, p[0], p[1], p[2], life, e->rise_n);
}

// (SWAPHOLD, 2026-12-01, 3-player session) When an enemy changes hands, the new runner's first position can take more
// than ENEMY_FOLLOW_MAX_AGE to arrive (the old runner's data already expired; relayed positions also live 1 s): every
// copy that is not part of the swap dropped into its own AI for a moment ("own AI again (no position from the other
// side)", then "follows" again: the enemy twitched/snapped). During a hand-over a follower keeps its last pose for up
// to SWAP_HOLD_S instead. A hand-over is: on the host, it gave the enemy to a guest (or to another guest) less than
// SWAP_HOLD_S ago; on a guest, the host's flags are fresh and still say "loaded, someone else runs it" while the
// position (last one at most SWAP_HOLD_S old) is missing. Outside that, 1.0 s as before. SAVAGEWIND_COOP_SWAPHOLD=0: off.
#define SWAP_HOLD_S 3.0
static bool swap_hold(struct Enemy *e, double pos_age) {
    static int c = -1;
    // (not Stal parts or Chuchus: their bodies come and go with their own rules, STALSYNC2 / CHUCHU)
    if (!sw_on_c(SWAPHOLD, &c) || e->spawned || e->animal ||
        stal_body_name(e->name) || stal_head_name(e->name) || chuchu_name(e->name))
        return false;
    uint64_t now = plat_now_ns();
    bool hold;
    if (coop_net_is_host()) {
        hold = e->guest_runs && now - e->owner_ns < (uint64_t)(SWAP_HOLD_S * 1e9);
    } else {
        uint32_t fl = 0;
        double fage = 99;
        hold = pos_age < SWAP_HOLD_S && coop_net_remote_enemy_flags(e->hash, &fl, &fage) && fage < ENEMY_FOLLOW_MAX_AGE &&
               (fl & COOP_ENEMY_LOADED) && !(fl & COOP_ENEMY_GUEST_RUNS);
    }
    if (hold && now - e->swaphold_log_ns > 2000000000ull) {
        e->swaphold_log_ns = now;
        LOG("[coop] enemy %s %u: hand-over, no position yet (%.1f s): last pose kept\n", e->name, e->hash, pos_age);
    }
    return hold;
}
// (STALSKULL, 2026-12-03; play report: the skull falling off and being picked up was not shared) The skull is its own
// actor that the body pins to its neck while its "StalHead" link holds it (RE above, STALPART). The owner sends its
// skull's place only while it is loose (any AS but Carried). Then our copy is unlinked here the game's way (BlownOff's
// own calls) and put where theirs is, by its matrix (no physics body here); when theirs is carried again (Unite) or no
// longer sent, ours is linked back to its body. Returns true while it handled the skull. SAVAGEWIND_COOP_STALSKULL=0: off.
// (SKULLGLIDE, 2026-12-06: a fallen head jumped to the other game's spot) After STALAPART the two games' own throws
// leave the skull 3.4-8.4 m apart (test_stalapart.sh, "ends its own throw" lines); the usual follow (0.3-0.4 of the
// gap a frame, a snap past 8 m) crossed that in ~0.1 s. For up to 3 s after, ours moves at most 0.12 m a frame
// (~7 m/s at 60 fps), no snap, until it is within 0.2 m. SAVAGEWIND_COOP_SKULLGLIDE=0: the old jump.
static bool skullglide_on(void) {
    static int c = -1;
    return sw_on_c(SKULLGLIDE, &c);
}
// one smoothing step of shown toward p: k of the gap a frame (snap past snap_d2); gliding: capped as above
static void follow_step(struct Enemy *e, const float p[3], float k, float snap_d2, bool snap) {
    float d2 = 0;
    for (int i = 0; i < 3; i++) d2 += (p[i] - e->shown[i]) * (p[i] - e->shown[i]);
    if (e->glide_ns) {
        const float *am = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
        if (e->glide_frames > 0) {
            float jx = am[3] - e->glide_last[0], jy = am[7] - e->glide_last[1], jz = am[11] - e->glide_last[2];
            e->glide_max = fmaxf(e->glide_max, sqrtf(jx * jx + jy * jy + jz * jz));
        }
        e->glide_last[0] = am[3], e->glide_last[1] = am[7], e->glide_last[2] = am[11];
        e->glide_frames++;
        if (plat_now_ns() - e->glide_ns > 3000000000ull || d2 < 0.04f) {
            LOG("[coop] enemy %s %u: skull glide done in %.2f s, %d frames, %.2f m left, the actor's biggest move in a frame %.3f m\n",
                e->name, e->hash, (plat_now_ns() - e->glide_ns) / 1e9, e->glide_frames, sqrtf(d2), e->glide_max);
            e->glide_ns = 0;
        } else {
            float d = sqrtf(d2), step = fminf(d * k, 0.12f);
            for (int i = 0; i < 3; i++) e->shown[i] += (p[i] - e->shown[i]) * (step / d);
            return;
        }
    }
    for (int i = 0; i < 3; i++) e->shown[i] = (d2 > snap_d2 || snap) ? p[i] : e->shown[i] + (p[i] - e->shown[i]) * k;
}
static bool stal_skull(Cpu *c, struct Enemy *e, bool fresh, const float p[3], const float rot[4], const char *as,
                       int32_t life) {
    static int on_c = -1;
    if (!stal_head_name(e->name) || !sw_on_c(STALSKULL, &on_c) || !in_guest(e->actor)) return false;
    struct Enemy *b = stal_head_body(e->hash);
    bool loose = fresh && life > 0 && as[0] && strcmp(as, "Carried");
    if (!e->skull_off) {
        // (STALCARRY) the body here that holds ours: after a cross-head Unite that is not its own body
        struct Enemy *hb = stalcarry_on() ? stal_head_holder(c, e->actor) : b;
        if (hb && !hb->mine && hb->apart_ns && stalapart_on()) return false;  // (STALAPART: the game throws it here)
        if (!loose || !hb || !in_guest(hb->actor) || stal_linked_head(c, hb->actor) != e->actor) return false;
        if (!stal_part(c, hb->actor, true, e->skull_link)) return false;
        e->skull_off = true, e->skull_body = hb->actor, e->skull_seen_ns = plat_now_ns();
        enemy_ai(e, false);
        const float *am = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
        for (int k = 0; k < 3; k++) e->shown[k] = am[3 + 4 * k];
        e->following = true, e->mtx_follow = true, e->body = 0;
        LOG("[coop] enemy %s %u: the other side's skull is off (AS %s): ours taken off body %u too\n", e->name, e->hash,
            as, hb->hash);
    }
    uint64_t now = plat_now_ns();
    if (loose) e->skull_seen_ns = now;
    struct Enemy *to = NULL;  // (the body ours goes back on)
    if (!loose && life > 0 && now - e->skull_seen_ns < 60000000000ull) {
        // (STALCARRY) Theirs sits on a neck again (Carried): on the body here whose other-side copy stands under it -
        // also another skeleton's body (cross-head Unite) - never one that wears another skull here.
        if (stalcarry_on() && fresh && !strcmp(as, "Carried")) {
            float bd = 2.0f;
            for (int i = 0; i < enemy_count; i++) {
                struct Enemy *o = &enemies[i];
                if (!o->actor || !in_guest(o->actor) || !stal_body_name(o->name) || !enemy_alive(o)) continue;
                uint64_t held = stal_linked_head(c, o->actor);
                if (held && held != e->actor) continue;
                float op[3], orot[4];
                double oage = 99;
                char oas[32] = "";
                if (!coop_net_remote_enemy_pos(o->hash, op, orot, &oage, oas, sizeof oas) || oage >= ENEMY_FOLLOW_MAX_AGE)
                    continue;
                float dx = op[0] - p[0], dy = op[1] - p[1], dz = op[2] - p[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
                if (d < bd) bd = d, to = o;
            }
        }
        // Theirs no longer sent (or no carrier found): carried again on its own body's neck (Unite) - or held by their
        // player. Only the first puts ours back: their body must stand at our skull (else ours waits where it lay, up
        // to 60 s).
        if (!to && b) {
            float bp[3], brot[4];
            double bage = 99;
            char bas[32] = "";
            bool at = coop_net_remote_enemy_pos(b->hash, bp, brot, &bage, bas, sizeof bas) && bage < ENEMY_FOLLOW_MAX_AGE;
            float dx = bp[0] - e->shown[0], dy = bp[1] - e->shown[1], dz = bp[2] - e->shown[2];
            if (at && dx * dx + dy * dy + dz * dz <= 2.5f * 2.5f) to = b;
        }
        if (!to) {
            enemy_put_mtx(e->actor, e->shown, e->rot);
            return true;
        }
    } else if (!loose && b && b->actor == e->skull_body) {
        to = b;
    }
    if (!loose) {
        uint64_t held = to && in_guest(to->actor) ? stal_linked_head(c, to->actor) : 0;
        bool back = life > 0 && to && in_guest(to->actor) && (!held || held == e->actor) &&
                    stal_part(c, to->actor, false, e->skull_link);
        e->skull_off = false, e->skull_body = 0, e->following = false, e->mtx_follow = false;
        enemy_ai(e, true);
        LOG("[coop] enemy %s %u: the other side's skull is %s: ours %s %u\n", e->name, e->hash,
            fresh ? as : "no longer sent (carried)",
            back ? (to == b ? "back on its body" : "put on another skeleton's body (cross-head)") :
                   "left loose (body gone, dead or wearing another skull)",
            to ? to->hash : 0);
        return back;
    }
    follow_step(e, p, 0.4f, 64.0f, false);
    memcpy(e->rot, rot, sizeof e->rot);
    if (!(LD8(e->actor + ENEMY_FLAGS) & ENEMY_SKIP_AI)) enemy_ai(e, false);
    e->following = true, e->mtx_follow = true, e->body = 0;  // (again after a moment as ours)
    enemy_put_mtx(e->actor, e->shown, rot);
    return true;
}

// ---- NOTICE (one world, split test 2026-12-02: "the enemies do not see the players"; the same with
// SAVAGEWIND_COOP_ONEWORLD=0). The game's enemy AI only perceives its own game's Link. The game whose player is nearer
// (OWNER_MARGIN) runs an enemy; in the other game it follows, and when that copy noticed its own Link (guest log:
// "plays the host's Squat (was Notice)"), the next frame put the owner's idle AS back over it: the player it saw
// was never attacked, and the owner's AI, idle, never saw that player either (it only steers a fighting enemy at the
// avatar). Now a following copy whose game sets a Notice-type AS by itself (not one we played) while the owner's is
// not a battle AS keeps it for NOTICE_NS, and the enemy changes hands to that side: the host decides (the guest sends
// COOP_ENEMY_NOTICED). The take-over then finds a battle AS and kicks the AI awake at its own Link (WAKE_KICK).
// SAVAGEWIND_COOP_NOTICE=0 turns it off.
#define NOTICE_NS 2000000000ull
static bool battle_as(const char *as);
static bool alertswap_on(void);
static bool alert_as(const char *as);
// The owner's AS lets the other copy's notice take it: not fighting, and (ALERTSWAP, split test 5 2026-12-03) not on
// alert either - hand-overs of an enemy already looking about (Doubt) restarted its Notice each time, and the copy
// showed its own Notice over the owner's Doubt: both screens looped the alert animation.
static bool campmates_on(void);
static bool camp_has_mates(const struct Enemy *e);
static bool stalewake_on(void);
static bool notice_calm(const char *as) { return !battle_as(as) && !(alertswap_on() && alert_as(as)); }
// (ALERTSWAP, split test 9 2026-12-03: player 1 walked up to 50 m, no sight of the camp; player 2 hid near it. The
// copies in player 1's game played player 2's game's Notice, and their camp mates' own AI in player 1's game then
// "noticed" too (Bokoblins alert each other): NOTICE handed them to player 1, its AI looked about, player 2's copies
// echoed that back - the alert looped on both screens. Alone, at the same place, nothing.) A copy's own notice while a
// copy within NOTICE_ECHO_M shows the other game's alert or fight is that echo, not our Link: no hand-over.
#define NOTICE_ECHO_M 40.0f
// (split test 10 2026-12-03: a copy in player 1's game showed Notice by itself with player 1 over 100 m away and no
// mate on alert - not a sight of our Link. A copy's own notice counts only with our Link within NOTICE_NEAR_M.)
#define NOTICE_NEAR_M 40.0f
static bool notice_echo(const struct Enemy *e) {
    if (!alertswap_on()) return false;
    const float *m = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
    for (int i = 0; i < enemy_count; i++) {
        const struct Enemy *o = &enemies[i];
        if (o == e || !o->hash || !o->actor || !o->following || !o->playing[0]) continue;
        if (!alert_as(o->playing) && !battle_as(o->playing)) continue;
        const float *q = (const float *)(uintptr_t)(o->actor + ACTOR_MTX);
        float dx = q[3] - m[3], dy = q[7] - m[7], dz = q[11] - m[11];
        if (dx * dx + dy * dy + dz * dz < NOTICE_ECHO_M * NOTICE_ECHO_M) return true;
    }
    return false;
}
static bool notice_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(NOTICE);
    return on;
}
static bool notice_as(const char *as) {
    return !strstr(as, "CareFree") && (strstr(as, "Notice") || strstr(as, "Find") || strstr(as, "Warn") ||
                                       strstr(as, "Cry"));
}
static bool enemy_noticed(const struct Enemy *e, uint64_t now) {
    return notice_on() && e->following && e->noticed_ns && now - e->noticed_ns < NOTICE_NS;
}
// (BODYSLOT, #92 "enemies slide without animation") Enemies with two AS slots (Lynel) move their legs on slot 1:
// the runner plays Body_<slot-0 AS> there when the list has one (Wait -> Body_Wait, Move_Gear2 -> Body_Move_Gear2),
// else the same AS (QuickTurn on both slots; probe_slide 2026-12-08). The packet carries slot 0 only (it is full:
// 1472 B), so the copy derives slot 1; before this its slot 1 kept the pose of its last own AS (Search) and the legs
// did not walk while the body moved. The copy plays Body_<AS> there (read back at once) and keeps it.
// SAVAGEWIND_COOP_BODYSLOT=0: off.
static bool bodyslot_on(void) {
    static int on = -1;
    return sw_on_c(BODYSLOT, &on);
}
// Slot 0's AS: layer 0, else (BODYSLOT) layer 1/2. A walking Lynel plays its Move_*_Gear AS on slot 0's layer 1 with
// layer 0 empty (probe_slide 2026-12-08): the runner sent "" and the copy stayed in Wait while its body moved.
static void enemy_as_name(Cpu *c, uint64_t actor, char *out, size_t cap) {
    player_as_name(c, actor, out, cap);
    for (int l = 1; !out[0] && l < 3 && bodyslot_on(); l++) as_name_layer(c, actor, 0, l, out, cap);
}
static bool bodytrace_on(void) {
    static int on = -1;
    if (on < 0) on = sw_text(BODYTRACE) != NULL;
    return on;
}
static void enemy_body_slot(Cpu *c, struct Enemy *e, const char *as) {
    if (!bodyslot_on() || !as[0]) return;
    uint64_t asc = LD64(e->actor + ACTOR_AS);
    if (!in_guest(asc)) return;
    // The host's Wait (layer 0) ends its layer-1 Move; ours did not (probe_slide 3: Wait on layer 0 with
    // Move_Normal_Gear1 still on layer 1, walking in place). Our AI is off: whatever else is there we played.
    char l0[64], l1[64];
    as_name_layer(c, e->actor, 0, 0, l0, sizeof l0);
    as_name_layer(c, e->actor, 0, 1, l1, sizeof l1);
    if (l0[0] && l1[0] && strcmp(l1, l0) && !strcmp(l0, as)) stop_anim_l(c, e->actor, 0, 1);
    if (LD32(asc + 0xb8) < 2) return;
    char cur1[64];
    as_name_slot(c, e->actor, 1, cur1, sizeof cur1);
    if (strcmp(e->body_src, as)) {
        // A new slot-0 AS: Body_<AS> if the list has it (read back at once), else the game's own. (probe_slide 7: Body_Wait read back right after the play,
        // but the next frame showed Body_Move_Normal_Gear1 again - something of the copy's own (its horse-like
        // movement, the AI being off) keeps the last walk gear on slot 1 - so the choice is kept below.)
        char want[40];
        snprintf(e->body_src, sizeof e->body_src, "%s", as);
        e->body_as[0] = 0;
        // Only Body_<AS>: without one the game fills slot 1 itself (Lynel QuickTurn, probe_slide 7), and a Hinox
        // (4 slots, no Body_ ASes) has slot 1 empty on the host's side (probe_slide hinox): nothing to add there.
        snprintf(want, sizeof want, "Body_%s", as);
        if (strcmp(cur1, want)) {
            play_anim(c, e->actor, want, 1);  // (an unknown name: the game's lookup fails, nothing changes)
            as_name_slot(c, e->actor, 1, cur1, sizeof cur1);
        }
        if (!strcmp(cur1, want)) snprintf(e->body_as, sizeof e->body_as, "%s", want);
        else if (bodytrace_on()) LOG("[coop] bodytrace %s: no %s (slot 1: the game's own %s)\n", e->name, want, cur1);
        e->body_try = 0;
        return;
    }
    // Kept: put it back when something else replaced it - only a Body_ loop (the walk gear the copy keeps putting
    // back). A one-shot on both slots (QuickTurn) ends into the game's own follow-up (WaitStop, Body_Wait): left alone.
    if (e->body_as[0] && !strncmp(e->body_as, "Body_", 5) && strcmp(cur1, e->body_as)) {
        if (bodytrace_on() && e->body_try < 3)
            LOG("[coop] bodytrace %s: slot 1 showed %s again: back to %s\n", e->name, cur1, e->body_as);
        e->body_try++;
        play_anim(c, e->actor, e->body_as, 1);
    }
}
static void enemy_follow(Cpu *c, struct Enemy *e, int32_t life) {
    float p[3], rot[4];
    double age = 99;
    char as[32];
    bool fresh = coop_net_remote_enemy_pos(e->hash, p, rot, &age, as, sizeof as) && age < ENEMY_FOLLOW_MAX_AGE;
    if (!fresh) as[0] = 0;
    if (stal_skull(c, e, fresh, p, rot, as, life)) return;
    if (!fresh && life > 0 && e->spawned) return;  // (a copy has no AI of its own: it waits, or spawned_frame removes it)
    if (e->stalhit_ns && plat_now_ns() - e->stalhit_ns < 4000000000ull) return;  // (STALHIT: the game breaks it here)
    if (e->apart_ns && stal_head_name(e->name)) {  // (STALAPART: a skull its body's real collapse threw here)
        if (plat_now_ns() - e->apart_ns < 2000000000ull) return;  // (the game's throw first, then it follows theirs)
        e->apart_ns = 0;
        {   // how far ours landed from theirs (SKULLGLIDE: 3.4-8.4 m in test_stalapart)
            const float *hm = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
            float dx = hm[3] - p[0], dy = hm[7] - p[1], dz = hm[11] - p[2];
            LOG("[coop] enemy %s %u: thrown skull here ends its own throw %.2f m from theirs (AS theirs %s, fresh %d)%s\n",
                e->name, e->hash, sqrtf(dx * dx + dy * dy + dz * dz), as[0] ? as : "-", (int)fresh,
                skullglide_on() ? ": rolls over" : "");
            if (skullglide_on()) {
                e->glide_ns = plat_now_ns(), e->glide_frames = 0, e->glide_max = 0;
                for (int k = 0; k < 3; k++) e->shown[k] = hm[3 + 4 * k];  // (from where it lies here, not where it was before)
            }
        }
    }
    if (e->apart_ns) return;  // (STALAPART: falling apart and getting up on its own AI here)
    if (!fresh && life > 0 && e->following && swap_hold(e, age)) {
        enemy_reapply(e->actor);  // (SWAPHOLD: keep the last pose; AI stays off)
        return;
    }
    // (DEATHTHROW, GitHub #104 Bug 4, 2026-12-09) The killing blow throws the enemy in the game that runs it (the
    // hitter's: a hit takes the enemy over), ~12 m in probe_hitkb; a following copy here went to its own AI at life 0
    // and died where it stood. While the runner's dying copy still moves, ours keeps following it (up to 2 s), then dies
    // where it landed. An injected hit here cannot throw it (probe_hitkb2: no level did on flat ground; the throw comes
    // from the attacker's swing). SAVAGEWIND_COOP_DEATHTHROW=0: off.
    bool dthrow = false;
    if (life > 0) e->dthrow_ns = 0;
    // (ENEMYRAG) not for a copy our own player's hit killed: its real throw is here (sent to the others)
    bool killed_here = erag_on() && e->erag_killed_ns && plat_now_ns() - e->erag_killed_ns < 6000000000ull;
    if (fresh && life <= 0 && e->following && !killed_here) {
        static int dt_c = -1;
        uint64_t now = plat_now_ns();
        if (!e->dthrow_ns) {
            e->dthrow_ns = now, e->dthrow_still_ns = 0;
            memcpy(e->dthrow_last, p, sizeof e->dthrow_last);
        }
        float mx = p[0] - e->dthrow_last[0], my = p[1] - e->dthrow_last[1], mz = p[2] - e->dthrow_last[2];
        bool moving = mx * mx + my * my + mz * mz > 0.02f * 0.02f;
        memcpy(e->dthrow_last, p, sizeof e->dthrow_last);
        if (moving) e->dthrow_still_ns = 0;
        else if (!e->dthrow_still_ns) e->dthrow_still_ns = now;
        bool keep = sw_on_c(DEATHTHROW, &dt_c) && now - e->dthrow_ns < 2000000000ull &&
                    (now - e->dthrow_ns < 300000000ull || !e->dthrow_still_ns || now - e->dthrow_still_ns < 250000000ull);
        // (ENEMYRAG, enemyrag.inc) while the runner sends its moving ragdoll pose, ours follows it (up to 6 s)
        if (!keep && sw_on_c(DEATHTHROW, &dt_c) && now - e->dthrow_ns < 6000000000ull && erag_thrown(e->hash))
            keep = true;
        // (ERAGDIE) it dies its own death now: its ragdoll is moved along the runner's pose (enemyrag.inc)
        if (eragdie_on() && erag_thrown(e->hash)) keep = false;
        if (keep) {
            if (!e->dthrow_logged) {
                e->dthrow_logged = true;
                LOG("[coop] enemy %s %u: dead here, the runner's copy still moves (AS %s): following its throw (DEATHTHROW)\n",
                    e->name, e->hash, as[0] ? as : "-");
            }
            dthrow = true;
        }
        if (!keep && e->dthrow_logged) {
            const float *hm = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
            float dx = hm[3] - p[0], dz = hm[11] - p[2];
            LOG("[coop] enemy %s %u: DEATHTHROW ends after %.2f s, %.2f m from the runner's copy: dies here\n", e->name,
                e->hash, (now - e->dthrow_ns) / 1e9, sqrtf(dx * dx + dz * dz));
            e->dthrow_logged = false;
        }
    }
    if (!fresh || (life <= 0 && !dthrow)) {  // (dead: the game's death may need the AI; let it run)
        if (e->following) {
            if (life > 0) stal_head_settle(c, e, "no position from the other side");  // (STALHEADFALL)
            enemy_ai(e, true);
            e->following = false;
            LOG("[coop] enemy %s %u own AI again (%s)\n", e->name, e->hash, life <= 0 ? "dead" : "no position from the other side");
        }
        return;
    }
    // (STALSYNC2) While a Stal _Head is Carried on its body's neck bone and the runner's head is still attached
    // (Carried or within 1.8 m of a non-detached runner body), leave the follower's _Head on its own AI so BOTW keeps
    // it attached to the body's neck instead of yanking it off with rigid-body follow.
    if (stalsync2_on() && stal_head_name(e->name)) {
        struct Enemy *b = stalcarry_on() ? stal_head_holder(c, e->actor) : NULL;  // (STALCARRY: the body wearing it)
        if (!b) b = stal_head_body(e->hash);
        if (b) {
            char hcur[64];
            player_as_name(c, e->actor, hcur, sizeof hcur);
            if (!strcmp(hcur, "Carried")) {
                float zero[3] = {0, 0, 0}, bpos[3], hpos[3];
                actor_dist(b->actor, zero, bpos);
                if (actor_dist(e->actor, bpos, hpos) < 2.5f) {
                    bool runner_carried = !strcmp(as, "Carried");
                    if (!runner_carried) {
                        float bp[3], brot[4];
                        double bage = 99;
                        char bas[32] = "";
                        if (coop_net_remote_enemy_pos(b->hash, bp, brot, &bage, bas, sizeof bas) &&
                            bage < ENEMY_FOLLOW_MAX_AGE && !stal_body_detached_as(bas)) {
                            float dx = p[0] - bp[0], dy = p[1] - bp[1], dz = p[2] - bp[2];
                            if (dx * dx + dy * dy + dz * dz < 1.8f * 1.8f) runner_carried = true;
                        }
                    }
                    if (runner_carried) {
                        if (e->following) {
                            enemy_ai(e, true);
                            e->following = false;
                            LOG("[coop] enemy %s %u: head stays Carried on body %u (own AI kept)\n", e->name, e->hash,
                                b->hash);
                        }
                        return;
                    }
                }
            }
        }
    }
    // AI warm-up (2026-11-14): a copy frozen from its first frame has an AI that never ran; when it later became ours
    // (a hand-over) that AI stayed asleep in Hide and ignored real sword hits and injected ones (probe_aggro: guest
    // took over a sleeping Bokoblin, 8 s in Hide, 3 hits). The host's copy, whose AI had run before it was frozen,
    // woke at once on a hit after taking it back. So a fresh copy runs its own AI for WARM_NS before it follows.
    // SAVAGEWIND_COOP_ENEMY_WARM=0 turns this off.
    if (!e->following && !e->spawned && !(chuchu_on() && chuchu_name(e->name) && e->rise_n) && warm_on() &&
        plat_now_ns() - e->born_ns < WARM_NS)
        return;
    // (STALCLIMB, 2026-12-03) A Stal body still climbing out (its own AS UnderGroundAppear) is not frozen until the
    // game's appear action has finished (up to 15 s): frozen mid-climb, it never left that action, and the game's
    // own clean-up then deleted it. SAVAGEWIND_COOP_STALCLIMB=0: off.
    static int climb_c = -1;
    if (!e->following && stal_body_name(e->name) && plat_now_ns() - e->born_ns < 15000000000ull &&
        sw_on_c(STALCLIMB, &climb_c)) {
        char own[64];
        player_as_name(c, e->actor, own, sizeof own);
        if (!strncmp(own, "UnderGround", 11)) return;
    }
    uint64_t body = enemy_body_kept(e);
    uint32_t rfl = 0;
    double rfage = 99;
    coop_net_remote_enemy_flags(e->hash, &rfl, &rfage);
    bool their_mtx = (rfl & COOP_ENEMY_MTXPOS) != 0;
    if (!body && !(e->animal && mtxpos_on())) return;  // (a buried Stal body: stal_rise)
    const float *am = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
    if (e->following && e->mtx_follow != !body) {  // (body found / lost while following: shown is in the other frame)
        e->following = false;
        LOG("[coop] enemy %s %u: %s, following anew\n", e->name, e->hash, body ? "body found" : "body lost");
    }
    e->mtx_follow = !body;
    e->body = body;
    if (!e->following) {
        e->playing[0] = 0;  // Only an animation applied during this follow period can be released on takeover.
        e->played_prev[0] = 0, e->noticed_ns = 0;
        e->body_src[0] = e->body_as[0] = 0, e->body_try = 0;
        // (wake, 2026-11-14) The AS our own AI chose last: its current action waits on it (see enemy_wake).
        player_as_name(c, e->actor, e->own_as, sizeof e->own_as);
        enemy_ai(e, false);
        e->following = true;
        e->look_vt = LD64(e->actor), e->look_o = enemy_look_obj(e->actor);  // (ENEMYLOOK: checked on the job thread)
        e->wake_ns = 0;
        e->follow_ns = plat_now_ns();
        if (body) {
            memcpy(e->shown, (void *)(uintptr_t)(body + 0x1a0), 12);
            for (int k = 0; k < 3; k++) e->mtx_off[k] = e->shown[k] - am[3 + 4 * k];
        } else {
            for (int k = 0; k < 3; k++) e->shown[k] = am[3 + 4 * k];
        }
        LOG("[coop] enemy %s %u follows the other side (AI off; its own AS was %s)%s\n", e->name, e->hash,
            e->own_as[0] ? e->own_as : "-", body ? (their_mtx ? " - their matrix, our body" : "") : " - by its matrix (no body)");
    }
    if (body && their_mtx)  // (their feet; our body sits mtx_off above ours)
        for (int k = 0; k < 3; k++) p[k] += e->mtx_off[k];
    if (!(LD8(e->actor + ENEMY_FLAGS) & ENEMY_SKIP_AI)) enemy_ai(e, false);  // (something cleared it)
    float d2 = 0;
    for (int k = 0; k < 3; k++) d2 += (p[k] - e->shown[k]) * (p[k] - e->shown[k]);
    // (YIGASYNC) Snap immediately on Yiga teleport arrival (Appear / AppearEnd / FallAttack) with no smoothing lag.
    bool yiga_snap = yigasync_on() && yiga_name(e->name) && as[0] &&
                     (!strncmp(as, "Appear", 6) || !strcmp(as, "FallAttack")) &&
                     (strcmp(e->playing, as) || d2 > 4.0f);
    // (DOWNEASE, GitHub #95 "the knock-down / get-up teleports") Right after a copied knock-down (own AI, the game's
    // physics threw it) ours stands where its own fall left it, often metres from the owner's: pulled 30 % a frame
    // (snapped past 8 m) it jumped there. For 1.5 s after that it slides over (~1 s), snapping only past 20 m.
    // SAVAGEWIND_COOP_DOWNEASE=0: off.
    static int downease_c = -1;
    bool ease = e->down_end_ns && plat_now_ns() - e->down_end_ns < 1500000000ull && !yiga_snap &&
                sw_on_c(DOWNEASE, &downease_c);
    follow_step(e, p, ease ? 0.06f : 0.3f, ease ? 400.0f : 64.0f, yiga_snap);
    memcpy(e->rot, rot, sizeof e->rot);
    if (!body) {
        enemy_put_mtx(e->actor, e->shown, rot);  // (MTXPOS: no body here)
    } else {
        // Only the physics body: the game derives the actor matrices from it every frame. (Writing the host's matrix
        // position here, which is at the feet, put the body ~1 m into the ground and the copy lay flat.)
        if (yiga_snap) {
            static const uint32_t pos_at[] = {0x1a0, 0x1b0, 0x1c0, 0x250};
            for (int k = 0; k < 4; k++) memcpy((void *)(uintptr_t)(body + pos_at[k]), e->shown, 12);
            enemy_put_mtx(e->actor, e->shown, rot);
        } else {
            memcpy((void *)(uintptr_t)(body + 0x1a0), e->shown, 12);
        }
        memcpy((void *)(uintptr_t)(body + 0x1d0), rot, 16);
        memcpy((void *)(uintptr_t)(body + 0x1e0), rot, 16);
    }
    if (enemy_anim_on() && as[0] && !e->ice_held) {
        char cur[64];
        enemy_as_name(c, e->actor, cur, sizeof cur);
        uint64_t now = plat_now_ns();
        // (NOTICE) our game's own AS, not one we played: our Link was noticed. Kept while the hand-over comes.
        bool own_notice = notice_on() && !e->animal && life > 0 && !e->erag_wait_ns && e->playing[0] && strcmp(cur, e->playing) &&
                          strcmp(cur, e->played_prev) && strcmp(cur, as) && notice_as(cur) && notice_calm(as);
        float me_d = -1;
        if (own_notice && alertswap_on() && player_info_ptr()) {
            float p[3];
            me_d = actor_dist(e->actor, (const float *)(uintptr_t)(player_info_ptr() + 0x88), p);
            if (me_d > NOTICE_NEAR_M) {
                own_notice = false;
                if (now - e->echo_log_ns > NOTICE_NS)
                    LOG("[coop] enemy %s %u: own %s with our player %.0f m away: not ours\n", e->name, e->hash,
                        cur, me_d);
                e->echo_log_ns = now;
            }
        }
        if (own_notice && campmates_on() && camp_has_mates(e)) {
            // (CAMPMATES, split test 14 2026-12-03: copies of camp mates showed their own Notice with our Link 95 m
            // away - their talk, not a sight - and at 30 m that moved two of the group to our game: split, the loop
            // again. A group changes hands by its leader's distance, hits and fights; NOTICE is for lone enemies.)
            own_notice = false;
            if (now - e->echo_log_ns > NOTICE_NS)
                LOG("[coop] enemy %s %u: own %s in a group: not a hand-over (CAMPMATES)\n", e->name, e->hash, cur);
            e->echo_log_ns = now;
        }
        if (own_notice && notice_echo(e)) {
            own_notice = false;
            if (now - e->echo_log_ns > NOTICE_NS)
                LOG("[coop] enemy %s %u: own %s while a mate shows the other game's alert: an echo\n", e->name,
                    e->hash, cur);
            e->echo_log_ns = now;
        }
        if (own_notice) {
            if (!e->noticed_ns || now - e->noticed_ns > NOTICE_NS)
                LOG("[coop] enemy %s %u noticed our player here (AS %s; the other side's is %s; %.0f m): asking for it\n",
                    e->name, e->hash, cur, as, me_d);
            e->noticed_ns = now, e->follow_ns = now;  // (enemy_wake: this AS is our AI's own now)
            snprintf(e->own_as, sizeof e->own_as, "%s", cur);
        }
        if (enemy_noticed(e, now) && notice_calm(as)) return;
        // (HITREACT, GitHub #95 "the enemy stands still under the other player's hits") A copy plays the owner's AS
        // only when its NAME changes: hit after hit the owner restarts SmallDamage, the copy played it once (14 hits,
        // 5 reactions in the report's log). Each time a damage total rises (enemies_frame.inc react_ns), the reaction
        // the owner shows starts again here (once; waits up to 0.6 s for the owner's AS to show it).
        // SAVAGEWIND_COOP_HITREACT=0: off.
        static int hitreact_c = -1;
        if (e->react_ns && (now - e->react_ns > 600000000ull || life <= 0)) e->react_ns = 0;
        bool react_as = strstr(as, "Damage") != NULL;
        if (strcmp(cur, as)) {
            if (react_as) e->react_ns = 0;  // (a new start below: that is the reaction)
        } else if (e->react_ns && react_as && sw_on_c(HITREACT, &hitreact_c)) {
            e->react_ns = 0;
            play_anim(c, e->actor, as, 0);
            static int said;
            if (said++ < 60) LOG("[coop] enemy %s %u: %s again (a new hit; HITREACT)\n", e->name, e->hash, as);
        }
        // (ENEMYRAG) A dead copy does not play the runner's death AS while it follows: Die starts its own Havok ragdoll,
        // which overrides the runner's pose (probe_erag: bones 50-80 deg off once it ran). Its own death comes when it
        // stops following (DEATHTHROW end), from the pose it holds then.
        if ((life <= 0 || e->erag_wait_ns) && erag_on() && (strstr(as, "Die") || strstr(as, "Killed") || strstr(as, "Dead"))) {
            static int said;
            if (strcmp(e->playing, as) && said++ < 40)
                LOG("[coop] enemy %s %u: the runner's %s not played here (its ragdoll pose comes instead; ENEMYRAG)\n",
                    e->name, e->hash, as);
            snprintf(e->playing, sizeof e->playing, "%s", as);
            return;
        }
        // (KNOCKHOLD, 2026-12-12 split play-test, video 0:07: P2's knock-down hit sent P2's copy flying here at once,
        // then the runner's AS, still a beat old (Turn, Attack), pulled it up again, and the runner's knock-down came
        // back ~1 s later: "didn't send it flying".) After our own hit was sent (HITKIND) a copy already in its own
        // knock-down keeps it up to 1 s while the runner's AS is not one yet (DOWNCOPY takes over when it comes).
        // SAVAGEWIND_COOP_KNOCKHOLD=0: off.
        static int knockhold_c = -1;
        bool own_knock = !strncmp(cur, "BlownOff", 8) || !strncmp(cur, "Down", 4);
        bool their_knock = !strncmp(as, "BlownOff", 8) || !strncmp(as, "Down", 4);
        // (also when ours already lies there, Down*, and theirs is only starting, BlownOff: no fall again from the top)
        bool behind = !strncmp(cur, "Down", 4) && !strncmp(as, "BlownOff", 8);
        if (own_knock && (!their_knock || behind) && life > 0 && e->hk_send_ns && now - e->hk_send_ns < 1500000000ull &&
            sw_on_c(KNOCKHOLD, &knockhold_c)) {
            static int said;
            if (said++ < 40)
                LOG("[coop] enemy %s %u: our hit knocked it down here (%s); the runner's %s not played yet (KNOCKHOLD)\n",
                    e->name, e->hash, cur, as);
            return;
        }
        if (strcmp(cur, as)) {
            // (STALEWAKE) The first mirror of this follow period replaces what our AI asked for last: that request
            // (often Notice, from the partner's avatar walking up) shows only now, one read after own_as was taken.
            if (!e->playing[0] && cur[0] && stalewake_on()) snprintf(e->own_as, sizeof e->own_as, "%s", cur);
            play_anim(c, e->actor, as, 0);
            if (strcmp(e->playing, as)) {
                snprintf(e->played_prev, sizeof e->played_prev, "%s", e->playing);
                snprintf(e->playing, sizeof e->playing, "%s", as);
                LOG("[coop] enemy %s %u plays the host's %s (was %s)\n", e->name, e->hash, as, cur);
            }
        }
        enemy_body_slot(c, e, as);
    }
}

// (Read from the game's job threads: a stale answer only thaws or freezes one job run.)
static bool npc_thawed(uint64_t a);   // (coop/npc.inc: following townspeople)
static void npc_reapply(uint64_t a);
static bool enemy_thawed(uint64_t a) {
    if (npc_thawed(a)) return true;
    for (int i = 0; i < FOLLOW_MAX && follow_actor[i]; i++)  // (enemies_frame keeps this list short)
        if (follow_actor[i] == a) return true;
    return false;
}

// After a thawed job moved a following copy: its body and both matrices back to the host's pose (e->shown, e->rot).
// (FACECHECK, play-test 2026-12-05: a copy fighting the partner faced our Link instead) How far, in degrees, the
// copy's matrix faces from the owner's rotation (e->rot), seen right before we put it back.
static float face_err(uint64_t a, const float *q) {
    const float *m = (const float *)(uintptr_t)(a + ACTOR_MTX);
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float fx = 2 * (x * z + y * w), fz = 1 - 2 * (x * x + y * y);
    if (!isfinite(m[2] + m[10] + fx + fz)) return 0;
    float d = atan2f(m[2], m[10]) - atan2f(fx, fz);
    while (d > 3.14159265f) d -= 6.2831853f;
    while (d < -3.14159265f) d += 6.2831853f;
    return fabsf(d) * 57.29578f;
}
static void enemy_reapply_at(uint64_t a, int where);
static void enemy_reapply(uint64_t a) { enemy_reapply_at(a, 1); }
static void enemy_reapply_at(uint64_t a, int where) {  // where: 0 before job 0 (FACEPRE), 1 after a job
    if (npc_thawed(a)) { if (where) npc_reapply(a); return; }
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        if (!e->following || e->actor != a) continue;
        {
            float fe = face_err(a, e->rot);
            if (where && fe > e->face_job) e->face_job = fe;
            if (where >= 1 && where <= 6 && fe > e->face_jobs[where - 1]) e->face_jobs[where - 1] = fe;
            static int facescan = -1;  // (dev) SAVAGEWIND_COOP_FACESCAN=1: where in the body a rotation like the job's is
            if (facescan < 0) facescan = sw_on(FACESCAN);
            static uint64_t scan_ns[ENEMY_TABLE];
            if (facescan && where == 4 && fe > 30 && in_guest(e->body) && i < ENEMY_TABLE &&
                plat_now_ns() - scan_ns[i] > 700000000ull) {
                scan_ns[i] = plat_now_ns();
                const float *m = (const float *)(uintptr_t)(a + ACTOR_MTX);
                float my = atan2f(m[2], m[10]) * 57.29578f;
                char out[600];
                int n = snprintf(out, sizeof out, "mtx yaw %.0f, rot yaw %.0f; unit quats in body:", my,
                                 atan2f(2 * (e->rot[0] * e->rot[2] + e->rot[1] * e->rot[3]),
                                        1 - 2 * (e->rot[0] * e->rot[0] + e->rot[1] * e->rot[1])) * 57.29578f);
                for (uint32_t off = 0; off < 0x600 && n < (int)sizeof out - 40; off += 4) {
                    const float *q = (const float *)(uintptr_t)(e->body + off);
                    float nn = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
                    if (!(fabsf(nn - 1) < 0.01f) || fabsf(q[1]) < 0.05f) continue;
                    float qy = atan2f(2 * (q[0] * q[2] + q[1] * q[3]), 1 - 2 * (q[0] * q[0] + q[1] * q[1])) * 57.29578f;
                    n += snprintf(out + n, sizeof out - n, " +%x:%.0f", off, qy);
                }
                LOG("[coop] facescan %s %u: %s\n", e->name, e->hash, out);
                // the matrix's facing as an angle (rad) or a (sin, cos) / (x, z) direction, in the actor and body
                float yr = atan2f(m[2], m[10]), sn = sinf(yr), cs = cosf(yr);
                n = 0;
                for (int which = 0; which < 2; which++) {
                    uint64_t base = which ? e->body : a;
                    uint32_t span = which ? 0x600 : 0x1400;
                    for (uint32_t off = 0; off + 8 <= span && n < (int)sizeof out - 30; off += 4) {
                        const float *f = (const float *)(uintptr_t)(base + off);
                        bool ang = fabsf(f[0] - yr) < 0.02f && fabsf(yr) > 0.1f;
                        bool dir = fabsf(f[0] - sn) < 0.02f && (fabsf(f[1] - cs) < 0.02f || fabsf(f[2] - cs) < 0.02f) &&
                                   fabsf(sn) > 0.1f;
                        if (ang || dir)
                            n += snprintf(out + n, sizeof out - n, " %s+%x:%s", which ? "body" : "actor", off,
                                          ang ? "rad" : fabsf(f[1] - cs) < 0.02f ? "sc" : "s_c");
                    }
                }
                out[n] = 0;
                LOG("[coop] facescan %s %u: stale facing %.0f found at%s\n", e->name, e->hash, my, n ? out : " (nothing)");
            }
            if (!where && fe > e->face_pre) e->face_pre = fe;
        }
        // (FACEPRE) the owner's pose also right before job 0 (the model update), not only after each job: a job that
        // starts from the pose our physics left would pose the model facing that way. SAVAGEWIND_COOP_FACEPRE=0: off.
        static int facepre_c = -1;
        if (!where && !sw_on_c(FACEPRE, &facepre_c)) return;
        uint64_t body = e->body;  // (not enemy_body: mid-snap the body and the matrix can be > 5 m apart)
        if (e->mtx_follow && !body) { enemy_put_mtx(a, e->shown, e->rot); return; }  // (MTXPOS)
        if (!in_guest(body)) return;
        // (+0x1b0, +0x1c0 and +0x250 hold more copies of the position; without them the copy still jumped back
        // toward its old spot now and then: 2 of 8 samples 13-27 m off.)
        static const uint32_t pos_at[] = {0x1a0, 0x1b0, 0x1c0, 0x250};
        for (int k = 0; k < 4; k++) memcpy((void *)(uintptr_t)(body + pos_at[k]), e->shown, 12);
        memcpy((void *)(uintptr_t)(body + 0x1d0), e->rot, 16);
        memcpy((void *)(uintptr_t)(body + 0x1e0), e->rot, 16);
        // (FACEDIR, play-test 2026-12-05: a copy fighting the partner faced our Link) The pose job 0x700151fe18 turns
        // the body back to the facing direction kept at body +0x190 (x, y, z; probe_facing.sh FACESCAN: always that
        // stale facing, 30-120 deg off the owner's, e.g. the way its AI faced before the other game took it). So that
        // direction is the owner's too. SAVAGEWIND_COOP_FACEDIR=0: off.
        static int facedir_c = -1;
        if (sw_on_c(FACEDIR, &facedir_c)) {
            float q0 = e->rot[0], q1 = e->rot[1], q2 = e->rot[2], q3 = e->rot[3];
            float fx = 2 * (q0 * q2 + q1 * q3), fz = 1 - 2 * (q0 * q0 + q1 * q1);
            float *d = (float *)(uintptr_t)(body + 0x190);
            float hl = sqrtf(d[0] * d[0] + d[2] * d[2]), fl = sqrtf(fx * fx + fz * fz);
            // (FACEAXES, GitHub #159 play test 2026-12-21: the Dark Beast solid red and flat on the following screen) +0x190
            // is only the forward axis of the body's rotation: Havok keeps it as three columns, x +0x170, y +0x180,
            // z +0x190, then the position +0x1a0. With z alone the x axis kept the old facing, and a body the physics
            // does not rebuild (the beast) stayed sheared (x length 0.69 after a turn, inside out: red) until its next
            // turn. So all three are written. SAVAGEWIND_COOP_FACEAXES=0: z alone, as before.
            static int faceaxes_c = -1;
            if (!(isfinite(hl + fl) && hl > 0.5f && fl > 0.5f)) {
            } else if (sw_on_c(FACEAXES, &faceaxes_c)) {
                float *ax = (float *)(uintptr_t)(body + 0x170);  // (the 4th float of each column is left alone)
                ax[0] = 1 - 2 * (q1 * q1 + q2 * q2), ax[1] = 2 * (q0 * q1 + q2 * q3), ax[2] = 2 * (q0 * q2 - q1 * q3);
                ax[4] = 2 * (q0 * q1 - q2 * q3), ax[5] = 1 - 2 * (q0 * q0 + q2 * q2), ax[6] = 2 * (q1 * q2 + q0 * q3);
                ax[8] = fx, ax[9] = 2 * (q1 * q2 - q0 * q3), ax[10] = fz;
            } else {
                d[0] = fx / fl * hl, d[2] = fz / fl * hl;
            }
        }
        float x = e->rot[0], y = e->rot[1], z = e->rot[2], w = e->rot[3];  // quaternion -> 3x4 row-major
        float m[12] = {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), e->shown[0],
                       2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), e->shown[1],
                       2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y), e->shown[2]};
        memcpy((void *)(uintptr_t)(a + ACTOR_MTX), m, sizeof m);
        memcpy((void *)(uintptr_t)(a + ACTOR_MTX2), m, sizeof m);
        return;
    }
}

static bool eraguphold_on(void) {  // (ERAGUPHOLD, coop/enemyrag.inc)
    static int on = -1;
    if (on < 0) on = sw_on(ERAGUPHOLD);
    return on;
}
// (GETUPFIX, 2026-12-12: Gemini's diagnosis + base1 probe: the copy's get-up "jiggles" on the other screen) see
// coop/enemyrag.inc and coop/enemies_frame.inc. SAVAGEWIND_COOP_GETUPFIX=0: off.
static bool getupfix_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(GETUPFIX);
    return on;
}
static bool downcopylate_on(void) {  // (DOWNCOPYLATE, coop/enemies_frame.inc)
    static int on = -1;
    if (on < 0) on = sw_on(DOWNCOPYLATE);
    return on;
}
// (FACECHECK) once a second per following copy: a facing error over 30 degrees goes to the log.
// SAVAGEWIND_COOP_FACECHECK=0: no lines.
static void enemy_face_log(Cpu *c, struct Enemy *e, uint64_t now) {
    static int fc_c = -1;
    if (now - e->face_log_ns < 1000000000ull || !sw_on_c(FACECHECK, &fc_c)) return;
    e->face_log_ns = now;
    float fr = in_guest(e->actor) ? face_err(e->actor, e->rot) : 0;
    if (e->face_pre > 30 || e->face_job > 30 || fr > 30) {
        char as[64];
        player_as_name(c, e->actor, as, sizeof as);
        LOG("[coop] facing: %s %u copy off by %.0f deg before job 0, %.0f after a job, %.0f now (AS %s; jobs %.0f %.0f %.0f %.0f %.0f %.0f)\n",
            e->name, e->hash, e->face_pre, e->face_job, fr, as, e->face_jobs[0], e->face_jobs[1], e->face_jobs[2],
            e->face_jobs[3], e->face_jobs[4], e->face_jobs[5]);
    }
    e->face_pre = e->face_job = 0;
    memset(e->face_jobs, 0, sizeof e->face_jobs);
}

// ---- hit reaction (2026-11-08). Dev only now (`coop flinch`): 0x7000bdd410(actor, AttackInfo*) turned out to be
// the XLink side of a hit (sound/effect "Damage" and XLink property 0x16), not the flinch. A real sword hit passed
// {+0 0, +4 type 2, +8 damage 2, +0x10 the attacker's link, bytes +0x1b..+0x1d = 1}; our link is empty ({0, id -1}:
// the resolver 0x700056d8d8 treats id -1 as "no actor"). The real reaction comes from the received-hit fields
// (enemy_inject below), which the host uses for the other player's hits. SAVAGEWIND_COOP_FLINCH=0 turns that off
// (the life is then written directly, no reaction).
#define A_ENEMY_REACT 0x7000bdd410ull
static uint64_t flinch_mem;
static bool flinch_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(FLINCH);
    return on;
}
static void enemy_flinch(Cpu *c, uint64_t actor, int damage) {
    if (!flinch_mem) flinch_mem = (uint64_t)(uintptr_t)hle_alloc(0x100);
    if (!flinch_mem || !in_guest(actor)) return;
    uint8_t *m = (uint8_t *)(uintptr_t)flinch_mem;
    memset(m, 0, 0x100);
    int32_t type = 2;
    memcpy(m + 4, &type, 4);
    memcpy(m + 8, &damage, 4);
    ST64(flinch_mem + 0x10, flinch_mem + 0x80);  // the attacker link -> an empty handle
    ST32(flinch_mem + 0x88, 0xffffffffu);
    m[0x1b] = m[0x1c] = m[0x1d] = 1;
    Cpu saved = *c;
    c->x[0] = actor; c->x[1] = flinch_mem;
    for (int i = 2; i < 8; i++) c->x[i] = 0;
    guest_call(c, A_ENEMY_REACT);
    *c = saved;
}
static volatile uint64_t flinch_dev_actor;  // `coop flinch <actor>` (dev test)
static struct { uint64_t addr; volatile uint32_t len; volatile int fresh; int lines; uint8_t prev[0x400]; } watch;

// A received hit, written the way a real sword hit leaves it for one frame (2026-11-08, `coop watch` on the
// plateau Bokoblin's receiver *(actor+0x840) during a hit): +0x44/+0x48 damage, +0x50 0, +0x54 kind (15 there;
// the AttackInfo of other hits had 2), +0x5c 2, +0x6c 0, +0x7c 2, +0x8c 0x10. The next frame the game resets them.
#define ENEMY_RECEIVER 0x840
#define ENEMY_CONTACT 0x708  // (COPYBUMP, enemies_frame.inc) the contact damage record: +0 a link to the actor touching it
static bool enemy_inject(uint64_t actor, int damage, int kind) {
    uint64_t r = LD64(actor + ENEMY_RECEIVER);
    if (!in_guest(r)) return false;
    ST32(r + 0x44, (uint32_t)damage);
    ST32(r + 0x48, (uint32_t)damage);
    ST32(r + 0x50, 0);
    ST32(r + 0x54, (uint32_t)kind);
    ST32(r + 0x5c, 2);
    ST32(r + 0x6c, 0);
    ST32(r + 0x7c, 2);
    ST32(r + 0x8c, 0x10);
    return true;
}
// (STALKNOCK, 2026-12-03, probe_stalrecv: one real sword swing knocked a Stalkoblin body apart) The receiver held for
// that one frame: +0x44 5, +0x48 5, +0x50 0, +0x54 0x16, +0x5c 2, +0x6c 0, +0x7c 5 (+0x8c untouched). The partner-hit
// injection above (kind 15, damage 1, +0x7c 2, +0x8c 0x10) only made it flinch (SmallDamage). This one is that real
// hit; its power is at least 5 (a Stal body has life 1, any hit is enough). The game keeps the body's life at 1 while
// it falls apart. SAVAGEWIND_COOP_STALKNOCK=0: off (the flinch hit + life 0 as before).
static bool stalknock_on(void) {
    static int c = -1;
    return sw_on_c(STALKNOCK, &c);
}
static bool enemy_inject_knock(uint64_t actor, int damage) {
    uint64_t r = LD64(actor + ENEMY_RECEIVER);
    if (!in_guest(r)) return false;
    uint32_t d = damage < 5 ? 5u : (uint32_t)damage;
    ST32(r + 0x44, d);
    ST32(r + 0x48, d);
    ST32(r + 0x50, 0);
    ST32(r + 0x54, 0x16);
    ST32(r + 0x5c, 2);
    ST32(r + 0x6c, 0);
    ST32(r + 0x7c, d);
    return true;
}
// (DOWNCOPY, enemies_frame.inc) The knock-down hit (receiver kind 22, level 8: probe_knockinj 2026-12-08, a
// Bokoblin went BlownOff -> DownWait -> DownRecover) with no life kept: +1 first, then a 1-damage hit (as enemy_kick).
static bool enemy_inject_down(struct Enemy *e) {
    uint64_t r = LD64(e->actor + ENEMY_RECEIVER);
    if (!in_guest(r)) return false;
    int32_t life = (int32_t)LD32(e->actor + ENEMY_LIFE);
    bool plus = life > 0 && life < e->base;
    if (plus) ST32(e->actor + ENEMY_LIFE, (uint32_t)(life + 1));
    enemy_inject(e->actor, plus ? 1 : 0, 22);
    ST32(r + 0x7c, 8);
    e->last = life;
    e->down_plus_ns = plus ? plat_now_ns() : 0;  // (DOWNLIFE, enemies_frame.inc: a life write before the game takes it)
    return true;
}
// (2026-12-01) A hit the game can take through its damage receiver, or, when that receiver is not there (a Stal head
// is its own actor class; a follower's receiver is not created while its AI is off), a plain life write: the game
// still reacts to a life that reached 0 in its own update. Returns whether a receiver took it. The caller owns the
// bookkeeping (e->last / inject_ns) as before.
static bool hitkind_on(void) {
    static int c = -1;
    return sw_on_c(HITKIND, &c);
}
static bool enemy_hit(uint64_t actor, int damage) {
    if (enemy_inject(actor, damage, 15)) return true;
    int32_t life = (int32_t)LD32(actor + ENEMY_LIFE);
    ST32(actor + ENEMY_LIFE, (uint32_t)(life > damage ? life - damage : 0));
    return false;
}
// Take-over after our own hit (aggro, 2026-11-14): our player hit our following copy while its AI was off, so the
// game never reacted to that hit here. When the enemy becomes ours because of it, replay it as a received hit (kind
// 15, flinch; it also wakes a sleeping enemy into battle against our Link). The damage is already in its life: life
// +1 and a 1-damage hit (net 0; a hit the game ignores is undone by the 0.3 s life write in enemies_frame).
// SAVAGEWIND_COOP_AGGRO_KICK=0 turns it off.
#define KICK_NS 2000000000ull
static bool kick_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(AGGRO_KICK);
    return on;
}
static void enemy_kick(struct Enemy *e, uint64_t now) {
    int32_t life = (int32_t)LD32(e->actor + ENEMY_LIFE);
    if (life <= 0 || !in_guest(LD64(e->actor + ENEMY_RECEIVER))) return;
    // (HITKIND) our player's hit that handed it to us, as its game took it here (a knock-down hit knocks it down)
    bool hk = e->hk_seen_ns && now - e->hk_seen_ns < 1500000000ull && hitkind_on();
    int kind = hk ? e->hk_kind : 15;
    if (life < e->base) {
        ST32(e->actor + ENEMY_LIFE, (uint32_t)(life + 1));
        enemy_inject(e->actor, 1, kind);
    } else {
        enemy_inject(e->actor, 0, kind);
    }
    if (hk) {
        ST32(LD64(e->actor + ENEMY_RECEIVER) + 0x7c, e->hk_pow);
        LOG("[coop] enemy %s %u: taken over after our hit: replayed as kind %u power %u (HITKIND)\n", e->name, e->hash,
            e->hk_kind, e->hk_pow);
        e->hk_seen_ns = 0;
    }
    e->last = life;
    e->inject_ns = now;
}
// AS names of a sleeping / hidden enemy (Bokoblin camp: Hide).
static uint64_t ew_weapon(uint64_t a, int k, char *name, size_t cap);  // (coop/enemyweapon.inc)
static bool asleep_as(const char *as) { return !strcmp(as, "Hide") || strstr(as, "Sleep"); }
// ---- softlock fixes (2026-11-14, play-test: enemy AI did not switch targets smoothly and often stayed
// softlocked until hit). Seen in the play-test logs
// (play-test/, play-test-p2/): two archer Bokoblins fighting the guest were taken back by the host with the 6 m
// distance rule; enemy_wake gave them the AS their AI had 36 s before (Wait, StandTalk) and both stood idle ~25 s on
// both screens until the host hit them. The frozen AI of a following copy keeps its pre-fight state; a hand-over
// resumes it as it was. Four rules, each with an off switch:
//  - BATTLE_HOLD: no distance hand-over while the enemy fights (only a hit, or its player far away, moves it);
//  - WAKE_FRESH: give the copy's own AS back only if it started following < 3 s ago (else that AS is stale);
//  - WAKE_KICK: a copy taken over mid-fight (it showed a battle AS, or a player hit it within 10 s) gets a 0-damage
//    hit and the local player as its target, and the wake check treats an idle AS as asleep;
//  - TARGET_CALM: steer only fighting enemies at the avatar, and re-write that target at most every 0.5 s.
// A battle AS (Bokoblin/Moblin/Lizalfos names seen in the logs and the AS lists).
static bool battle_as(const char *as) {
    static const char *const sub[] = {"Battle", "Arrow", "Bow", "Attack", "Guard", "Grab", "Damage", "Throw",
                                      "Search", "Notice", "Cry", "Rush", "Jump", "Dash", "Find", "Warn", "Noise",
                                      "Signal"};
    // (Signal, split 2026-12-04 01:31: a camp lookout blowing its horn - the camp's alarm - counted as calm, so the
    // calm-enemy rules (distance, CAMPMATES, a copy's own Notice) could move it mid-alarm; seen looping Signal.)
    if (!as[0] || strstr(as, "CareFree")) return false;  // (SearchCareFree: a calm look-around)
    if (!strcmp(as, "Run") || !strcmp(as, "Turn")) return true;
    for (size_t i = 0; i < sizeof sub / sizeof sub[0]; i++)
        if (strstr(as, sub[i])) return true;
    return false;
}
// (ENEMYHP, 2026-11-27: enemy life grows with the number of players; the host chooses)
// Shared enemies get a percent more life per extra player in the session (50: 2 players 150%, 3 players
// 200%; 0 = off, the game's own life: the default). The host decides (Options > Co-op "Enemy life", settings coop_enemyhp;
// SAVAGEWIND_COOP_ENEMYHP overrides it on that PC) and sends it in its name list (protocol 101); a guest uses the
// host's and leaves enemies at the game's own life until it has heard it. Each game raises a new actor's life itself,
// by the same rule: the shared health bar works on `base - damage`, so both sides need the same base. The count is
// the most players heard at once this session (a partner's short drop does not shrink it); when it grows or the host
// changes the setting, enemies already met follow (damage taken is kept). Hits and kills stay the game's own (a
// raised life, not scaled damage: a scaled-back killing blow would come too late). Not raised: animals, Stal bodies
// (each game's body follows its own head; the heads are raised).
static uint32_t enemy_hp_pct(void) {
    static int env = -2, said = -2;
    static unsigned n_max = 1;
    if (env == -2) {
        const char *v = sw_text(ENEMYHP);
        env = v && *v ? atoi(v) : -1;
        if (env > COOP_ENEMY_HP_MAX) env = COOP_ENEMY_HP_MAX;
        if (env < -1) env = 0;
    }
    int mine = env >= 0 ? env : g_settings.coop_enemyhp;
    coop_net_set_enemy_hp(mine);  // (what we send when hosting)
    int per = coop_net_enemy_hp();
    if (per != said) {
        said = per;
        if (per < 0) LOG("[coop] enemy life: waiting for the host's setting\n");
        else LOG("[coop] enemy life: +%d%% per extra player%s\n", per, per ? "" : " (off)");
    }
    if (per <= 0) return 100;
    unsigned n = 1 + (unsigned)__builtin_popcount(coop_net_players(3.0));
    if (n > n_max) {
        n_max = n;
        LOG("[coop] enemy life: %u players: enemies get %u%% of their life\n", n_max, 100 + per * (n_max - 1));
    }
    return 100 + (uint32_t)per * (n_max - 1);
}
// Set this actor's life to its share (life = the life read this frame; updated). Keeps the damage it has taken.
static void enemy_hp_scale(struct Enemy *e, int32_t *life) {
    if (*life <= 0 || e->animal || stal_body_name(e->name)) return;
    uint32_t pct = enemy_hp_pct();
    if (e->hp_pct == pct) return;
    // (HPSETUP, GitHub #110: after the host's death the Stalnox had 1000 of 2000 life there, so the guest's hits did
    // nothing on that screen) An enemy loaded again starts in the game's first step (life 1) while its full life is known
    // from before: the extra life went onto that 1 (1 + 13), then the game's set-up wrote its own life over it (13 of
    // 26). It waits until the game has set it up. SAVAGEWIND_COOP_HPSETUP=0: off.
    static int hpsetup_c = -1;
    if (!e->hp_pct && *life == 1 && e->raw > 1 && sw_on_c(HPSETUP, &hpsetup_c)) return;
    if (!e->hp_pct && *life > e->raw) e->raw = *life;
    if (e->raw <= 0) return;
    int64_t want = (int64_t)e->raw * pct / 100;
    if (want > 100000) want = 100000;
    int64_t from = e->hp_pct ? e->base : e->raw;  // (a new actor has the game's own life; else ours at hp_pct)
    int64_t to = *life + (want - from);           // (lower too: the host turned it down; never kills)
    if (to < 1) to = 1;
    if (to > 100000) to = 100000;
    if (to != *life) {
        *life = (int32_t)to;
        ST32(e->actor + ENEMY_LIFE, (uint32_t)*life);
    }
    e->base = (int32_t)want;
    e->last = *life;
    if (e->hp_pct != pct && (pct != 100 || e->hp_pct))
        LOG("[coop] enemy %s %u life set to %u%%: %d (full %d -> %d)\n", e->name, e->hash, pct, *life, e->raw,
            e->base);
    e->hp_pct = pct;
}
// (HPGAUGE, game thread, once a frame) the scaled enemies' actors for the max-life hook
static void hpmax_publish(void) {
    if (!hpgauge_on()) return;
    int n = 0;
    for (int i = 0; i < enemy_count && n < HPMAX_PUB; i++) {
        const struct Enemy *e = &enemies[i];
        if (!e->actor || e->animal || e->hp_pct <= 100 || e->raw <= 0 || e->base <= e->raw) continue;
        hpmax_raw[n] = e->raw, hpmax_base[n] = e->base, hpmax_pct[n] = e->hp_pct;
        __atomic_store_n(&hpmax_actor[n], e->actor, __ATOMIC_RELEASE);
        n++;
    }
    for (int i = n; i < hpmax_n && i < HPMAX_PUB; i++) hpmax_actor[i] = 0;
    hpmax_n = n;
}
// (BOSSBAR, Salon) Boss health bar at the top of the screen (Hinox, Stalhinox, Talus, Molduga) on the follower too.
// Actor +0xe90: 4 shown, 1 hidden. SAVAGEWIND_COOP_BOSSBAR=0: off.
#define ENEMY_BAR 0xe90
#define BOSSBAR_CALM_NS 15000000000ull
static struct { uint32_t hash; uint64_t fight; int shown; } bossbar[8];
static int bossbar_c = -1;
static bool bossbar_name(const char *n) {
    return !strncmp(n, "Enemy_Giant_", 12) || !strncmp(n, "Enemy_Sandworm", 14) ||
           (!strncmp(n, "Enemy_Golem_", 12) && strncmp(n, "Enemy_Golem_Little", 18));
}
static bool bossbar_on(void) { return sw_on_c(BOSSBAR, &bossbar_c); }
static void bossbar_say(const char *name, uint64_t actor, char as[32]) {
    if (!bossbar_on() || !bossbar_name(name) || !memchr(as, 0, COOP_ENEMY_AS_BAR)) return;
    as[COOP_ENEMY_AS_BAR] = LD32(actor + ENEMY_BAR) == 4 ? 4 : 1;
}
static void bossbar_frame(Cpu *c, uint64_t now) {
    if (!bossbar_on() || !coop_net_on()) return;
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        if (!e->actor || (!e->following && !e->mine) || !bossbar_name(e->name)) continue;
        int k = -1, old = 0;
        for (int j = 0; j < 8; j++) {
            if (bossbar[j].hash == e->hash) k = j;
            if (bossbar[j].fight < bossbar[old].fight) old = j;
        }
        uint32_t was = LD32(e->actor + ENEMY_BAR), to = was;
        if (e->following) {
            double age = 99;
            int v = coop_net_remote_enemy_bar(e->hash, &age);
            if (!v || age > 1.5) continue;
            if (k < 0) k = old, bossbar[k].hash = e->hash, bossbar[k].shown = 0;
            bossbar[k].fight = now;
            to = (int32_t)LD32(e->actor + ENEMY_LIFE) > 0 ? (uint32_t)v : 1;
        } else {
            if (k < 0 || was != 4) continue;
            char as[64] = "";
            player_as_name(c, e->actor, as, sizeof as);
            if (battle_as(as)) bossbar[k].fight = now;
            if (now - bossbar[k].fight > BOSSBAR_CALM_NS) to = 1;
        }
        if (was != to && (was == 4 || to == 4)) ST32(e->actor + ENEMY_BAR, to);
        if (bossbar[k].shown != (int)to) {
            bossbar[k].shown = (int)to;
            LOG("[coop] bossbar: %s %u: %s (%s, was %u)\n", e->name, e->hash, to == 4 ? "shown" : "hidden",
                e->following ? "as in the other game" : "ours now, no fight", was);
        }
    }
}
static int battle_hold_c = -1, wake_fresh_c = -1, wake_kick_c = -1, target_calm_c = -1;
static bool battle_hold_on(void) { return sw_on_c(BATTLE_HOLD, &battle_hold_c); }
static bool wake_fresh_on(void) { return sw_on_c(WAKE_FRESH, &wake_fresh_c); }
static bool wake_kick_on(void) { return sw_on_c(WAKE_KICK, &wake_kick_c); }
static bool target_calm_on(void) { return sw_on_c(TARGET_CALM, &target_calm_c); }
#define FIGHT_NS 4000000000ull     // a battle AS counts this long (Wait/Walk frames between swings)
#define FIGHT_HIT_NS 10000000000ull  // a hit this recent: taken over mid-fight
#define WAKE_FRESH_NS 3000000000ull
#define OWNER_FAR 40.0f            // in a fight, a distance hand-over only when its player is this far from it
#define TGT_RESET_NS 150000000ull  // (2026-11-15: 0.5 s let the AI put its own Link back 4 times in 2 s; test_combat)

// ---- wake on take-over (2026-11-14, combat2). Cause of the "deaf" copy (all 5 failing take-overs in the
// test_enemy_aggro / probe_aggro guest logs, dev-1114-10*-37778): the copy's own AI had just noticed the guest's Link
// (AS Notice, a one-shot) when it started following, and the following code then played the host's AS on it (Hide,
// a loop). The frozen AI's current action still waited for ITS AS (Notice) to end; when the AI was switched back on
// that AS never came, so the action never finished and the AI sat in Hide, ignoring hits. In the one take-over that
// woke (dev-1114-104248), the host's AS at the hand-over was the same kind (Notice -> BattleWait). Fix: on a
// take-over, give the AI back the AS it had chosen itself (own_as, read when following started), then replay our hit
// (enemy_kick). If it still shows a sleeping AS 0.6 s later, replay a hit again (twice at most); the host's fallback
// (still asleep 1.5 s after an aggro hand-over -> back to the host) stays. SAVAGEWIND_COOP_ENEMY_WAKE=0 turns it off.
#define WAKE_RETRY_NS 600000000ull
#define WAKE_TRIES 2
// (STALEWAKE, automatic split test 2026-12-03) A calm camp that changed hands after following for minutes stood in
// Talk / ListenStart / Dance with the new side's Link 13 m away, deaf to everything but hits; the player saw "enemies
// that see neither player". Each copy's AI had been frozen just as it asked for Notice (the partner's avatar walking
// up) and the mirror replaced that Notice at once; WAKE_FRESH then kept the stale own AS on the take-over, so the
// frozen action waited for a Notice that never came. Playing Notice on one by hand woke it (Run, Search). So an alert
// the AI asked for is given back at any age, unless the copy shows a fight (the battle kick wakes those).
// SAVAGEWIND_COOP_STALEWAKE=0: off (WAKE_FRESH alone, as before).
static int stalewake_c = -1;
static bool stalewake_on(void) { return sw_on_c(STALEWAKE, &stalewake_c); }
static bool wake_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(ENEMY_WAKE);
    return on;
}
// Just after enemy_ai(e, true) on a take-over (game thread).
static void enemy_wake(Cpu *c, struct Enemy *e) {
    if (!wake_on() || !e->own_as[0]) return;
    char cur[64];
    player_as_name(c, e->actor, cur, sizeof cur);
    if (wake_fresh_on()) {  // (softlock, 2026-11-14: "Hide given back (was showing Run)"; "Run given back (was Die)")
        int32_t life = (int32_t)LD32(e->actor + ENEMY_LIFE);
        bool stale_alert = stalewake_on() && (alert_as(e->own_as) || notice_as(e->own_as)) && !battle_as(cur);
        if (life <= 0 || (plat_now_ns() - e->follow_ns > WAKE_FRESH_NS && !stale_alert)) return;
    }
    if (strcmp(cur, e->own_as)) {
        play_anim(c, e->actor, e->own_as, 0);
        LOG("[coop] enemy %s %u wake: its own AI's AS %s given back (was showing %s)\n", e->name, e->hash, e->own_as,
            cur[0] ? cur : "-");
    }
}
// Every frame for an enemy this side runs: still asleep after a take-over with a replayed hit -> hit it again.
static void enemy_wake_check(Cpu *c, struct Enemy *e, uint64_t now) {
    if (!e->wake_ns || now - e->wake_ns < WAKE_RETRY_NS) return;
    char cur[64];
    player_as_name(c, e->actor, cur, sizeof cur);
    // (108, BUG #4) a Stal body assembling / catching its arm is awake: replayed hits must not repeat
    bool busy = stalsync2_on() && stal_body_name(e->name) && stal_busy_as(cur);
    if ((!asleep_as(cur) && !(e->wake_battle && !battle_as(cur))) || busy) {
        LOG("[coop] enemy %s %u wake: awake (AS %s) after %d extra hit(s)\n", e->name, e->hash, cur, e->wake_tries);
        e->wake_ns = 0, e->wake_battle = false;
    } else if (e->wake_tries >= WAKE_TRIES) {
        LOG("[coop] enemy %s %u wake: still asleep (AS %s) after %d extra hits\n", e->name, e->hash, cur, e->wake_tries);
        e->wake_ns = 0, e->wake_battle = false;
    } else {
        e->wake_tries++;
        enemy_kick(e, now);
        e->wake_ns = now;
        LOG("[coop] enemy %s %u wake: still %s, hit replayed again (%d)\n", e->name, e->hash, cur, e->wake_tries);
    }
}
// (STUCKWAKE, GitHub #110: "the Stalnox froze when the host died") A copy taken over while it showed the other side's
// one-shot move (HipDrop, AttackHandL, BattleTurn) stood in it for up to a minute, taking hits without a reaction: its AI's
// frozen action waits for ITS OWN AS to end, which the mirror had replaced, and the wake check took the shown move for a
// fight. Still in the same one-shot this long after the take-over: the AS its AI had asked for is given back, then
// the slot is stopped (the action's AS counts as over), then a hit. SAVAGEWIND_COOP_STUCKWAKE=0: off.
static int stuckwake_c = -1;
static bool stuck_oneshot(const char *as) {
    return strstr(as, "Attack") || strstr(as, "HipDrop") || strstr(as, "Turn") || strstr(as, "Throw") ||
           strstr(as, "PullOut") || !strcmp(as, "Catch") || !strcmp(as, "SmallDamage");
}
static bool boss_on(const struct Enemy *e);  // (BOSSHOLD, below)
static bool downed_active(void);  // (downed.inc, #194 DOWNEDHAND)
static bool downed_peer_is_down(int pid);  // (downed.inc, #194 DOWNEDHAND)
static void enemy_stuck_start(Cpu *c, struct Enemy *e, uint64_t now) {
    char cur[64];
    e->stuck_as[0] = 0;
    player_as_name(c, e->actor, cur, sizeof cur);
    if (e->last <= 0 || e->animal || stal_body_name(e->name) || stal_head_name(e->name) || strcmp(cur, e->playing) ||
        !(stuck_oneshot(cur) || boss_on(e)) || !sw_on_c(STUCKWAKE, &stuckwake_c))
        return;
    snprintf(e->stuck_as, sizeof e->stuck_as, "%.31s", cur);
    e->stuck_ns = now, e->stuck_step = 0;
}
static void enemy_stuck_check(Cpu *c, struct Enemy *e, uint64_t now) {
    if (!e->stuck_as[0]) return;
    char cur[64];
    player_as_name(c, e->actor, cur, sizeof cur);
    if (strcmp(cur, e->stuck_as)) {
        if (e->stuck_step)
            LOG("[coop] enemy %s %u stuck: free again (AS %s) after step %d\n", e->name, e->hash, cur[0] ? cur : "-", e->stuck_step);
        e->stuck_as[0] = 0;
        return;
    }
    if (now - e->stuck_ns < (e->stuck_step ? 1000000000ull : strstr(cur, "HipDrop") ? 6000000000ull : 3000000000ull)) return;
    e->stuck_ns = now, e->stuck_step++;
    const char *did = "given up";
    if (e->stuck_step == 1 && e->own_as[0] && strcmp(e->own_as, cur)) {
        play_anim(c, e->actor, e->own_as, 0);
        snprintf(e->stuck_as, sizeof e->stuck_as, "%.31s", e->own_as);
        did = "its own AS given back";
    } else if (e->stuck_step <= 2) {
        e->stuck_step = 2;
        stop_anim(c, e->actor, 0);
        did = "the slot stopped";
    } else if (e->stuck_step == 3) {
        enemy_kick(e, now);
        did = "hit";
    } else {
        e->stuck_as[0] = 0;
    }
    LOG("[coop] enemy %s %u stuck in %s since the take-over (own AS %s, flags %02x, life %d): %s\n", e->name, e->hash,
        cur, e->own_as[0] ? e->own_as : "-", LD8(e->actor + ENEMY_FLAGS), (int32_t)LD32(e->actor + ENEMY_LIFE), did);
}
// ---- the partner as a target (2026-11-14, combat2). In the game that runs an enemy, the other player is only the
// avatar (a puppet), so the enemy fought only the local Link. Found with Ghidra (not yet seen live):
//  - an enemy keeps its target in an object at enemy+0xc48 whose link (BaseProcLink: +0 proc unit, +8 id, +0xc
//    acquired) is at enemy+0xc50; 0x7000aa6b60(enemy) returns that link (101 callers: the AI's "get target"),
//    0x7000aa6ac0(enemy) = "has a target" (44 callers).
//  - 0x7000aa6a00(enemy, link*, mtx34* or 0, pos* or 0) sets it (-> 0x70007a3608(enemy+0xc48, ...): copies the link,
//    with 0/0 reads the target actor's matrix and position itself); the AI calls it when it finds the player and from
//    the hit message (msg 0/1/4: target = the attacker, 0x70008648fc).
//  - 0x7000bcc230(enemy) = set the target to the player (link = player actor + 0x68: every actor carries its own
//    link there, 0x7000bd4dd0 returns the player's).
// So the side that runs an enemy points it at the avatar (link avatar+0x68) while the partner is the better target:
// the partner hit it last, or the partner is clearly nearer and our player did not hit it just now. The avatar has no
// hit body here, but the partner's copy of the enemy plays the same AS at the same spot (enemy_follow), and its attack
// hits the partner's real Link in the partner's game (seen 2026-11-08: guest lost 2 hearts next to a following
// Moblin copy): no damage packet is needed. Enemy arrows / thrown rocks aimed at the avatar exist only in the
// owner's game: arrows.inc (FOE_ARROWS) and shots.inc (FOE_SHOTS) hit the partner with them. Asleep enemies are not steered (a target does not wake
// them). SAVAGEWIND_COOP_ENEMY_TARGET=0 turns it off.
#define A_ENEMY_SET_TARGET 0x7000aa6a00ull
#define A_ENEMY_TARGET_PLAYER 0x7000bcc230ull
#define ENEMY_TARGET_LINK 0xc50
#define TGT_RANGE 30.0f              // the partner must be this close to the enemy
#define TGT_MARGIN 2.5f              // ... and this much nearer than our player (no recent hits)
#define TGT_HOLD_NS 1500000000ull    // at most one change of target per 1.5 s
#define LOSTAIM_NS 5000000000ull      // (LOSTAIM) only alert ASes this long at the avatar: given up
#define LOSTAIM_AVOID_NS 12000000000ull  // (LOSTAIM) then not steered at the avatar for this long
#define OCTO_MIN 20.0f               // (Octoroks: their AI shoots at 20..35 m)
#define OCTO_MAX 35.0f
#define OCTO_WAKE_NS 3000000000ull
#define OCTO_REST_NS 4000000000ull   // after an attack at the avatar, no wake for this long: its AI attacks at once
                                     // when it notices someone (IsFirstAttackIntervalZero; run 15: 39 shots in 42 s)
#define TGT_HIT_NS 4000000000ull     // a hit counts this long for the choice
static bool target_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(ENEMY_TARGET);
    return on;
}
// ---- threat score (2026-11-15: combat was too easy when an enemy could only pay attention to 1 player). The
// side running an enemy picks its target between both players like a small aggro table: each player
// scores minus their distance (m), plus THREAT_HIT if they hit it in the last TGT_HIT_NS (+THREAT_LAST for the latest
// hitter), plus THREAT_STICK for the current target (no ping-pong), minus THREAT_SPREAD per other fighting enemy near it
// (that we run) already on that player, so a group splits between both players instead of all chasing one, plus a
// random lean of up to +-THREAT_JITTER m toward the partner, rolled again every 4-7 s. Highest score wins; one change
// per TGT_HOLD_NS at most. SAVAGEWIND_COOP_THREAT=0: the 2026-11-14 rule (last hitter, else clearly nearer).
#define THREAT_HIT 8.0f
#define THREAT_LAST 2.0f
#define THREAT_STICK 3.0f
#define THREAT_SPREAD 3.0f
#define THREAT_JITTER 2.0f
#define THREAT_NEAR 20.0f
#define THREAT_CLOSE 6.0f              // nearer than this, distance does not matter
#define THREAT_BORED_NS 6000000000ull  // on one target this long, it starts to lose interest
#define THREAT_AS_NS 250000000ull  // how often the enemy's AS is read for "is it fighting"
static int threat_c = -1;
static bool threat_on(void) { return sw_on_c(THREAT, &threat_c); }
static float threat_rand(void) {  // 0..1
    static uint32_t s = 0;
    if (!s) s = (uint32_t)plat_now_ns() | 1;
    s ^= s << 13, s ^= s >> 17, s ^= s << 5;
    return (s >> 8) / 16777216.0f;
}
// (n4) Is this one of the remote avatars drawn here (rav: multi.inc)?
#define TGT_AV_STICK 3.0f  // (n4) the avatar it is steered at counts this much nearer than another remote avatar
static int multitarget_c = -1;
static bool multitarget_on(void) { return sw_on_c(MULTITARGET, &multitarget_c); }
static bool rav_has(uint64_t a) {
    for (int t = 0; a && t < rav_n; t++)
        if (rav[t].actor == a) return true;
    return false;
}
static bool threat_pick(struct Enemy *e, float dm, float dp, bool our_hit, bool their_hit, uint64_t now) {
    if (now >= e->tgt_bias_until) {
        e->tgt_bias = (threat_rand() * 2 - 1) * THREAT_JITTER;
        e->tgt_bias_until = now + 4000000000ull + (uint64_t)(threat_rand() * 3e9);
    }
    // (test_combat 2026-11-15, first build: both players at 3-4 m, the Bokoblin only ever fought the one it started
    // on - it walks up to its target, so that one is always nearer, and the stick bonus held it. Now distance counts
    // only beyond THREAT_CLOSE, and after THREAT_BORED_NS on one target the stick bonus turns into a malus.)
    float sm = -(dm > THREAT_CLOSE ? dm : THREAT_CLOSE), sp = -(dp > THREAT_CLOSE ? dp : THREAT_CLOSE) + e->tgt_bias;
    if (our_hit) sm += THREAT_HIT;
    if (their_hit) sp += THREAT_HIT;
    if (our_hit && their_hit) {
        if (e->peer_hit_ns > e->hurt_ns) sp += THREAT_LAST;
        else sm += THREAT_LAST;
    }
    // (stick: +THREAT_STICK for THREAT_BORED_NS on one target, then down to -THREAT_STICK over the same time again)
    if (!e->tgt_ns) e->tgt_ns = now;
    float held = (float)((double)(now - e->tgt_ns) / THREAT_BORED_NS), stick = THREAT_STICK;
    if (held > 1) stick = held >= 2 ? -THREAT_STICK : THREAT_STICK * (1 - 2 * (held - 1));
    if (e->tgt_partner) sp += stick;
    else sm += stick;
    const float *em = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
    float epos[3] = {em[3], em[7], em[11]}, q[3];
    int np = 0, nm = 0;
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *o = &enemies[i];
        if (o == e || !o->actor || !o->mine || o->following || o->last <= 0 || !o->tgt_battle_ns ||
            now - o->tgt_battle_ns > FIGHT_NS || actor_dist(o->actor, epos, q) > THREAT_NEAR)
            continue;
        if (o->tgt_partner) np++;
        else nm++;
    }
    sp -= THREAT_SPREAD * np;
    sm -= THREAT_SPREAD * nm;
    e->tgt_score = sp - sm;
    return sp > sm;
}
// The actor an enemy targets now (0: none / not resolvable).
static uint64_t enemy_target_actor(uint64_t enemy) {
    uint64_t unit = LD64(enemy + ENEMY_TARGET_LINK);
    uint32_t id = LD32(enemy + ENEMY_TARGET_LINK + 8);
    if (!in_guest(unit) || id == 0xffffffffu || LD32(unit + UNIT_ID) != id) return 0;
    uint64_t a = LD64(unit + UNIT_ACTOR);
    return in_guest(a) ? a : 0;
}
static uint64_t tgt_link_mem;  // a link {unit, id, acquired 0} built from the actor's handle (as PROC_UNIT / PROC_ID)
static void enemy_set_target(Cpu *c, uint64_t enemy, uint64_t target_actor) {
    if (target_actor) {
        if (!tgt_link_mem) tgt_link_mem = (uint64_t)(uintptr_t)hle_alloc(0x20);
        uint64_t unit = LD64(target_actor + PROC_UNIT);
        if (!tgt_link_mem || !in_guest(unit)) return;
        // (the game passes actor+0x68 itself, 0x7000bd4dd0; our own copy only relies on the handle fields the
        // avatar code already validates: unit at actor+0x68, id at actor+0x60 = unit+0x40)
        memset((void *)(uintptr_t)tgt_link_mem, 0, 0x20);
        ST64(tgt_link_mem, unit);
        ST32(tgt_link_mem + 8, LD32(target_actor + PROC_ID));
    }
    Cpu saved = *c;
    c->x[0] = enemy;
    if (target_actor) {
        c->x[1] = tgt_link_mem; c->x[2] = 0; c->x[3] = 0;
        guest_call(c, A_ENEMY_SET_TARGET);
    } else {
        guest_call(c, A_ENEMY_TARGET_PLAYER);
    }
    *c = saved;
}
// ---- (2026-11-18, SWITCHHOLD) Reported: enemies aim at one player while looking at the other when they switch target.
// a two-game test run 1 (LOOKDIAG): the look-at of the side running the enemy always follows its target at once
// (owner samples: look = target), but an attack's direction is fixed when it starts: a change of target in the middle
// of JumpAttack / Cry / GrabAndShoot left the body (and weapon) on the old player for the rest of the action while the
// head turned to the new one, on the owner and so on the follower (which copies both). In the plain game the target
// never changes mid-action. So a change of target waits while the enemy plays a committed action (an attack, a shot, a
// throw, a roar, a hit reaction, a jump or rush), at most SWITCH_HOLD_MAX_NS, and happens at the next free moment.
// SAVAGEWIND_COOP_SWITCHHOLD=0: off (switch at once, as before).
#define SWITCH_HOLD_MAX_NS 4000000000ull
static int switchhold_c = -1;
static bool switchhold_on(void) { return sw_on_c(SWITCHHOLD, &switchhold_c); }
static bool committed_as(const char *as) {
    static const char *const sub[] = {"Attack", "Shoot", "Throw", "Arrow", "Bow", "Cry", "Rush", "Jump", "Dash",
                                      "Grab", "Damage", "Swing", "Spin", "Tackle", "Fire", "Breath"};
    for (size_t i = 0; i < sizeof sub / sizeof sub[0]; i++)
        if (strstr(as, sub[i])) return true;
    return false;
}
// true: the change of target waits (called when the target rule wants a change now)
static bool switch_hold(Cpu *c, struct Enemy *e, uint64_t now) {
    if (!switchhold_on()) return false;
    char cur[64];
    player_as_name(c, e->actor, cur, sizeof cur);
    if (!committed_as(cur)) {
        if (e->tgt_wait_ns) LOG("[coop] enemy %s %u: target change after its action (waited %.1f s, AS now %s)\n",
                                e->name, e->hash, (now - e->tgt_wait_ns) / 1e9, cur[0] ? cur : "-");
        e->tgt_wait_ns = 0;
        return false;
    }
    if (!e->tgt_wait_ns) {
        e->tgt_wait_ns = now;
        LOG("[coop] enemy %s %u: target change waits for its action to end (AS %s)\n", e->name, e->hash, cur);
    }
    if (now - e->tgt_wait_ns < SWITCH_HOLD_MAX_NS) return true;
    LOG("[coop] enemy %s %u: target change after waiting %.1f s (AS still %s)\n", e->name, e->hash,
        (now - e->tgt_wait_ns) / 1e9, cur);
    e->tgt_wait_ns = 0;
    return false;
}
// Every frame for an awake enemy this side runs (not following).
// (GUARDIANPICK, GitHub #31 2026-12-18, user's choice "option 2": "the Guardians follow my partner, not me; only if I
// pass right next to them") A Guardian we run aimed only at our own Link (GUARDIANAIM: steering it every TGT_HOLD_NS
// restarted its lock-on forever, 12-01) and changed hands only when the other player almost touched it. Now it picks
// its target itself, but only between shots: the nearer player (our Link or the partner's avatar; GPICK_MARGIN m of
// stickiness), held at least GPICK_HOLD_NS, never changed while its laser aims or in the wind-up after it
// (beam_guardian_aiming). A beam at the avatar is sent (beams.inc) and flies at that player's own Link in their game,
// with their own hit and guard. LOSTAIM gives it our Link back if it never aims at the avatar.
// NOT WORKING YET, so OFF by default (=1: on): test_guardpick.sh 12-18 at Buzzina's Fixed_Moss 15757298 - after the
// pick the AI's target link (+0xc50) read 0 within 0.4 s every time and it never aimed or fired at the avatar: the
// Guardian AI drops a target it does not perceive (as Bokoblins / Lynels do, LOSTAIM / LYNELAIM). Needs RE of how a
// Guardian acquires its target. SAVAGEWIND_COOP_GPICKLOG=1 (dev): the picker's inputs every 2 s.
#define GPICK_RANGE 60.0f
#define GPICK_MARGIN 5.0f
#define GPICK_HOLD_NS 6000000000ull
static void guardian_pick(Cpu *c, struct Enemy *e, uint64_t now) {
    static int gplog = -1;  // SAVAGEWIND_COOP_GPICKLOG=1 (dev): the picker's inputs every 2 s
    if (gplog < 0) gplog = sw_on(GPICKLOG);
    static uint64_t gplog_ns;
    if (gplog && now - gplog_ns > 2000000000ull) {
        gplog_ns = now;
        float q[3];
        uint64_t l5 = LD64(e->actor + 0x15a8);
        float t18c4 = 0.0f;
        if (in_guest(e->actor + 0x18c8)) memcpy(&t18c4, (const void *)(uintptr_t)(e->actor + 0x18c4), 4);
        LOG("[coop] gpick %u: aiming %d st %u l5 %llx b48 %u/%u t18c4 %.1f rav_n %d partner %d fresh %d inworld %d area %d/%08x-%08x tgt_ns %.1f s ago, player %.1f m, target %llx\n",
            e->hash, beam_guardian_aiming(e->hash), LD32(e->actor + 0x14d8), (unsigned long long)l5,
            in_guest(l5) ? LD8(l5 + 0x48) : 0, in_guest(l5) ? LD8(l5 + 0x49) : 0, t18c4,
            rav_n, rav_n ? rav[0].partner : -1, rav_n ? rav[0].fresh : -1,
            rav_n ? !!(rav[0].rs.flags & COOP_FLAG_IN_WORLD) : -1, rav_n ? rav[0].rs.area == enemy_area : -1,
            rav_n ? rav[0].rs.area : 0, enemy_area, (now - e->tgt_ns) / 1e9,
            actor_dist(e->actor, (const float *)(uintptr_t)(player_info_ptr() + 0x88), q),
            (unsigned long long)enemy_target_actor(e->actor));
    }
    uint64_t cur = enemy_target_actor(e->actor);
    if (e->tgt_partner && e->tgt_av && cur == e->tgt_av && in_guest(e->tgt_av) && in_guest(e->actor + 0x18c8)) {
        uint64_t l5 = LD64(e->actor + 0x15a8);
        if (in_guest(l5)) {
            const float *ap = (const float *)(uintptr_t)(e->tgt_av + ACTOR_MTX);
            float hit[3];
            memcpy(hit, (const void *)(uintptr_t)(l5 + 0x18), 12);
            float dx = hit[0] - ap[3], dy = hit[1] - (ap[7] + 0.9f), dz = hit[2] - ap[11];
            if (dx * dx + dy * dy + dz * dz < 3.0f * 3.0f || now - e->tgt_ns < 500000000ull) {
                float z = 0.0f;
                memcpy((void *)(uintptr_t)(e->actor + 0x18c4), &z, 4);
                memcpy((void *)(uintptr_t)(e->actor + 0x18c0), &z, 4);
            }
        }
    }
    if (beam_guardian_aiming(e->hash)) return;  // (its lock-on runs: never touched)
    const struct RemoteAv *cand = NULL;
    float dp = 1e9f;
    for (int t = 0; t < rav_n; t++) {
        const struct RemoteAv *ra = &rav[t];
        if ((!ra->partner && !multitarget_on()) || !ra->fresh || !(ra->rs.flags & COOP_FLAG_IN_WORLD) ||
            ra->rs.area != enemy_area || ra->rs.anim == COOP_ANIM_DIE)
            continue;
        float q[3];
        const float *ap = (const float *)(uintptr_t)(ra->actor + ACTOR_MTX);
        float avpos[3] = {ap[3], ap[7], ap[11]};
        float d = actor_dist(e->actor, avpos, q);
        if (!cand || d < dp) cand = ra, dp = d;
    }
    float p[3];
    float dm = actor_dist(e->actor, (const float *)(uintptr_t)(player_info_ptr() + 0x88), p);
    bool want = cand && dp < GPICK_RANGE && now >= e->tgt_avoid_until &&
                (e->tgt_partner ? dp < dm + GPICK_MARGIN : dp + GPICK_MARGIN < dm);
    if (want != e->tgt_partner || (want && cand->actor != e->tgt_av)) {
        if (now - e->tgt_ns < GPICK_HOLD_NS) return;
        e->tgt_partner = want;
        e->tgt_ns = now;
        e->tgt_lost_ns = 0;
        if (want) e->tgt_av = cand->actor, e->tgt_pid = cand->pid;
        enemy_set_target(c, e->actor, want ? cand->actor : 0);
        if (in_guest(e->actor + 0x18c8)) {
            float z = 0.0f;
            memcpy((void *)(uintptr_t)(e->actor + 0x18c4), &z, 4);
            memcpy((void *)(uintptr_t)(e->actor + 0x18c0), &z, 4);
        }
        LOG("[coop] enemy %s %u: Guardian aims at %s (player %.1f m, avatar %.1f m) (GUARDIANPICK)\n", e->name, e->hash,
            want ? "the other player (avatar)" : "our player", dm, cand ? dp : -1.0f);
    } else if (want && cur != e->tgt_av && now - e->tgt_ns > TGT_HOLD_NS) {  // (its AI took our Link again: back)
        e->tgt_ns = now;
        enemy_set_target(c, e->actor, e->tgt_av);
        if (in_guest(e->actor + 0x18c8)) {
            float z = 0.0f;
            memcpy((void *)(uintptr_t)(e->actor + 0x18c4), &z, 4);
            memcpy((void *)(uintptr_t)(e->actor + 0x18c0), &z, 4);
        }
    } else if (!want && cur && rav_has(cur) && now - e->tgt_ns > TGT_HOLD_NS) {  // (it picked the avatar itself)
        e->tgt_ns = now;
        enemy_set_target(c, e->actor, 0);
        if (in_guest(e->actor + 0x18c8)) {
            float z = 0.0f;
            memcpy((void *)(uintptr_t)(e->actor + 0x18c4), &z, 4);
            memcpy((void *)(uintptr_t)(e->actor + 0x18c0), &z, 4);
        }
    }
}
static void enemy_target_frame(Cpu *c, struct Enemy *e, uint64_t now) {
    // (run-time enemies: the native side's own AI only, as before - unless SPAWNDEDUP: the host's random spawns are
    // the guest's too then, so they may go for the guest's avatar like placed enemies)
    if (!target_on() || (e->spawned && !(e->native && spawndedup_on()))) return;
    // (ARMORAIM, split 2026-12-05: a lookout that saw both players never rang its bell - it looped BattleWait / Noise /
    // Cry; sim bD1: 15 s of Warn, its target neither our Link nor the avatar; sim bC1 named it: Dm_CoopA_Armor_043_
    // Upper.) The avatar's clothes are puppet actors (avatar.inc) the enemy AI can see and pick as its target, and a
    // puppet is no player: the AI never goes on (bell, attack). So a target that is an avatar puppet becomes our Link;
    // if the other player is the one it should chase, the usual rules move it (NOTICE in the other game, LOSTSWAP).
    // SAVAGEWIND_COOP_ARMORAIM=0: off.
    {
        static int armoraim_c = -1;
        uint64_t t = enemy_target_actor(e->actor);
        const char *tn = t ? (const char *)(uintptr_t)(t + 0x1c) : "";
        if (t && !strncmp(tn, "Dm_CoopA_", 9) && sw_on_c(ARMORAIM, &armoraim_c)) {
            enemy_set_target(c, e->actor, 0);
            e->tgt_partner = false;
            e->tgt_ns = now;
            if (now - e->armor_log_ns > 5000000000ull)
                LOG("[coop] enemy %s %u aimed at the avatar's %.40s: our player instead (ARMORAIM)\n", e->name,
                    e->hash, tn);
            e->armor_log_ns = now;
        }
    }
    if (now - e->tgt_as_ns > THREAT_AS_NS) {  // (threat: which enemies we run are fighting, for the group spread)
        char as[64];
        player_as_name(c, e->actor, as, sizeof as);
        if (battle_as(as) || boss_on(e)) e->tgt_battle_ns = now;  // (BOSSHOLD: a boss is always fighting)
        e->tgt_as_ns = now;
        // (LOSTAIM, split play-test 2026-12-05: the camp's last Bokoblin, steered at the partner's avatar, played
        // only Turn - the "?" on both screens - for half a minute and attacked nobody; the game's enemy AI does not
        // really perceive the avatar.) Steered at the avatar and showing only alert ASes (Turn, Notice, Search...) for
        // LOSTAIM_NS: our Link is its target again (its AI sees that one and goes on), and it is not steered at the
        // avatar for LOSTAIM_AVOID_NS. If the other player is the nearer one, LOSTSWAP moves it to their game.
        // SAVAGEWIND_COOP_LOSTAIM=0: off.
        static int lostaim_c = -1;
        bool gaiming = !strncmp(e->name, "Enemy_Guardian", 14) && beam_guardian_aiming(e->hash);  // (GUARDIANPICK: aiming = it sees it)
        if (e->tgt_partner && alert_as(as) && !gaiming && sw_on_c(LOSTAIM, &lostaim_c)) {
            if (!e->tgt_lost_ns) e->tgt_lost_ns = now;
            else if (now - e->tgt_lost_ns > LOSTAIM_NS) {
                e->tgt_lost_ns = 0;
                e->tgt_partner = false;
                e->tgt_ns = now;
                e->tgt_avoid_until = now + LOSTAIM_AVOID_NS;
                enemy_set_target(c, e->actor, 0);
                LOG("[coop] enemy %s %u: steered at the avatar but only %s for %.0f s: our player again (LOSTAIM)\n",
                    e->name, e->hash, as, LOSTAIM_NS / 1e9);
            }
        } else {
            e->tgt_lost_ns = 0;
        }
    }
    // (2026-12-01, Reddit report: a Great Plateau Guardian kept targeting both players and never fired) A Guardian
    // needs several seconds of steady aim before its beam; steering its AI between our Link and the partner's avatar
    // every TGT_HOLD_NS restarts that lock-on forever. So a Guardian is never steered: the nearer player's game runs
    // it (ownership) and it aims at that game's own Link. SAVAGEWIND_COOP_GUARDIANAIM=0: steered like every enemy.
    {
        static int guardianaim = -1;
        if (guardianaim < 0) guardianaim = sw_num(GUARDIANAIM, 1);
        // (2026-12-06, LYNELAIM, GitHub #34 "Lynels freeze in place and do not attack": test_lynel.sh ploymus, host
        // 4 m from the Lynel: steered at the guest's avatar it played only Search, LOSTAIM gave it our Link back, and
        // it stood in Search for 30 s anyway; with SAVAGEWIND_COOP_ENEMY_TARGET=0 it attacked (AttackSwordNear1).)
        // So Lynels are not steered either: the nearer player's game runs it, at its own Link.
        // SAVAGEWIND_COOP_LYNELAIM=0: steered like every enemy.
        static int lynelaim_c = -1;
        bool lynel = !strncmp(e->name, "Enemy_Lynel", 11) && sw_on_c(LYNELAIM, &lynelaim_c);
        if ((guardianaim && !strncmp(e->name, "Enemy_Guardian", 14)) || lynel) {
            static int gpick = -1;  // (GUARDIANPICK: ON by default; SAVAGEWIND_COOP_GUARDIANPICK=0 turns it off)
            // (only Enemy_Guardian_A*: Stalkers and the rooted Fixed ones. guardian_pick writes their sight timers
            // +0x18c0/+0x18c4 and reads the eye +0x15a8 - verified on that class only. Scouts (Mini, profile Enemy),
            // Skywatchers (B) and turrets (C) are other classes: they keep GUARDIANAIM, our own Link only.)
            if (!lynel && !strncmp(e->name, "Enemy_Guardian_A", 16) && sw_on_c(GUARDIANPICK, &gpick)) {
                guardian_pick(c, e, now);
                return;
            }
            if (e->tgt_partner || rav_has(enemy_target_actor(e->actor))) {
                e->tgt_partner = false;
                e->tgt_ns = now;
                enemy_set_target(c, e->actor, 0);
                LOG("[coop] enemy %s %u: %s not steered at the avatar (own Link only)\n", e->name, e->hash,
                    lynel ? "Lynel" : "Guardian");
            }
            return;
        }
    }
    // (n4, 2026-11-17) The other player is the remote avatar nearest to it: the partner's, or with MULTITARGET an extra
    // player's (rav: multi.inc; the one it targets now counts TGT_AV_STICK m nearer, no ping-pong between two).
    // SAVAGEWIND_COOP_MULTITARGET=0: only the partner's avatar (as before n4).
    const struct RemoteAv *cand = NULL;
    float dp = 1e9f, best_rank = 1e9f;
    for (int t = 0; t < rav_n; t++) {
        const struct RemoteAv *ra = &rav[t];
        if ((!ra->partner && !multitarget_on()) || !ra->fresh || !(ra->rs.flags & COOP_FLAG_IN_WORLD) ||
            ra->rs.area != enemy_area || ra->rs.anim == COOP_ANIM_DIE)
            continue;
        float q[3];
        const float *ap = (const float *)(uintptr_t)(ra->actor + ACTOR_MTX);
        float avpos[3] = {ap[3], ap[7], ap[11]};
        float d = actor_dist(e->actor, avpos, q), rank = d - (ra->actor == e->tgt_av ? TGT_AV_STICK : 0);
        if (!cand || rank < best_rank) cand = ra, dp = d, best_rank = rank;
    }
    bool av = cand != NULL;
    uint64_t cav = av ? cand->actor : 0;
    bool want = false;
    if (av) {
        float p[3];
        float dm = actor_dist(e->actor, (const float *)(uintptr_t)(player_info_ptr() + 0x88), p);
        bool their_hit = e->peer_hit_ns && now - e->peer_hit_ns < TGT_HIT_NS;
        bool our_hit = e->hurt_ns && now - e->hurt_ns < TGT_HIT_NS;
        if (dp < TGT_RANGE) {
            if (!threat_on()) {  // (the 2026-11-14 rule: last hitter, else clearly nearer)
                if (their_hit && (!our_hit || e->peer_hit_ns > e->hurt_ns)) want = true;
                else if (!our_hit && !their_hit) want = e->tgt_partner ? dp < dm + TGT_MARGIN : dp + TGT_MARGIN < dm;
            } else {
                want = threat_pick(e, dm, dp, our_hit, their_hit, now);
            }
        }
        if (now < e->tgt_avoid_until) want = false;  // (LOSTAIM, above)
    }
    bool old_ok = false;  // (n4) the avatar it is steered at is still here
    for (int t = 0; t < rav_n; t++) old_ok |= e->tgt_av && rav[t].actor == e->tgt_av;
    bool switch_av = want && e->tgt_partner && cav != e->tgt_av;  // (n4: from one remote avatar to another)
    if (want != e->tgt_partner || (switch_av && old_ok)) {
        if (now - e->tgt_ns < TGT_HOLD_NS) return;
        if (strncmp(e->name, "Enemy_Octarock", 14) && switch_hold(c, e, now)) return;  // (Octoroks: their own aim rule)
        if (want && rav_n > 1)
            LOG("[coop] enemy %s %u target: player %d's avatar (%s)\n", e->name, e->hash, cand->pid,
                cand->partner ? "the partner" : "an extra player");
        e->tgt_partner = want;
        e->tgt_ns = now;
        LOG("[coop] enemy %s %u target: %s (score %.1f)\n", e->name, e->hash,
            want ? "the other player (avatar)" : "our player", e->tgt_score);
    } else if (e->tgt_wait_ns) {
        e->tgt_wait_ns = 0;  // (SWITCHHOLD: the rule changed its mind while it waited)
    }
    if (e->tgt_partner && want) e->tgt_av = cav, e->tgt_pid = cand->pid;
    uint64_t tav = e->tgt_partner && e->tgt_av ? e->tgt_av : cav;  // (n4) the avatar it goes for
    static int tgttrace = -1;  // SAVAGEWIND_COOP_TGTTRACE=1 (dev): ~10 lines/s per steered-capable enemy
    if (tgttrace < 0) tgttrace = sw_on(TGTTRACE);
    static uint64_t tt_ns[ENEMY_TABLE];
    int tti = (int)(e - enemies);
    if (tgttrace && av && tti >= 0 && tti < ENEMY_TABLE && now - tt_ns[tti] > 100000000ull) {
        tt_ns[tti] = now;
        uint64_t ta = enemy_target_actor(e->actor), pa = LD64(player_info_ptr() + 0x60);
        const float *em = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
        const float *am = (const float *)(uintptr_t)(tav + ACTOR_MTX), *pm = (const float *)(uintptr_t)(pa + ACTOR_MTX);
        float ax = am[3] - em[3], az = am[11] - em[11], px = pm[3] - em[3], pz = pm[11] - em[11];
        float al = sqrtf(ax * ax + az * az) + 1e-4f, pl = sqrtf(px * px + pz * pz) + 1e-4f;
        char as[64];
        player_as_name(c, e->actor, as, sizeof as);
        LOG("[coop] tgttrace %u want %s target %s AS %s face->avatar %.2f (%.1f m) face->player %.2f (%.1f m)\n", e->hash,
            e->tgt_partner ? "avatar" : "player", ta == tav ? "AVATAR" : ta == pa ? "PLAYER" : ta ? "other" : "none",
            as, (em[2] * ax + em[10] * az) / al, al, (em[2] * px + em[10] * pz) / pl, pl);
    }
    // (2026-11-15, test_shots runs 9-10) A hiding Octorok whose target is the avatar never attacks: it looks around
    // (Search) and hides again, also when the avatar stands in its 20-35 m range - and then it ignores our Link too.
    // With our Link as its target it notices it and shoots. So an Octorok keeps our Link as target and gets the avatar
    // only while it plays an attack AS (HideAttackStart / HideAttack): its shot aims at the target of that moment
    // (run 12: the rock flew at the avatar). It also never notices the avatar, and after an attack at it hides for
    // good, so while the avatar is its target and stands where it would shoot (OCTO_MIN..OCTO_MAX m, its AI's
    // AttackDistMin / FarDist) it is given our Link as target every OCTO_WAKE_NS ("it noticed someone").
    // SAVAGEWIND_COOP_OCTO_AIM=0: Octoroks are steered like every enemy (and stay hidden); =2 (dev): the avatar is
    // always the wanted target.
    static int octo_aim = -1;
    if (octo_aim < 0) octo_aim = sw_num(OCTO_AIM, 1);
    if (octo_aim && !strncmp(e->name, "Enemy_Octarock", 14)) {
        uint64_t t = enemy_target_actor(e->actor);
        char cur[64];
        player_as_name(c, e->actor, cur, sizeof cur);
        bool wantp = av && (e->tgt_partner || octo_aim == 2);
        if (wantp) {
            const float *em = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
            const float *am = (const float *)(uintptr_t)(tav + ACTOR_MTX);
            float d = sqrtf((am[3] - em[3]) * (am[3] - em[3]) + (am[11] - em[11]) * (am[11] - em[11]));
            wantp = d >= OCTO_MIN && d <= OCTO_MAX;
        }
        bool atk = wantp && strstr(cur, "Attack") && !strstr(cur, "AttackEnd");
        if (atk && t != tav) {
            enemy_set_target(c, e->actor, tav);
            e->octo_atk_ns = now;
            LOG("[coop] enemy %s %u: attack (AS %s) aimed at the avatar\n", e->name, e->hash, cur);
        } else if (!atk && av && rav_has(t) && (!wantp || now - e->octo_atk_ns > OCTO_REST_NS)) {
            enemy_set_target(c, e->actor, 0);
        } else if (wantp && !atk && t != tav && now - e->octo_wake_ns > OCTO_WAKE_NS &&
                   now - e->octo_atk_ns > OCTO_REST_NS) {
            e->octo_wake_ns = now;
            enemy_set_target(c, e->actor, 0);
        }
        return;
    }
    if (!e->tgt_partner) {
        // (also after a take-over: the AI may still hold the avatar we gave it before the enemy changed hands)
        if (av && rav_has(enemy_target_actor(e->actor))) {
            char ca[64];  // (SWITCHHOLD: not in the middle of an action, as for a change of target above)
            if (switchhold_on() && (player_as_name(c, e->actor, ca, sizeof ca), committed_as(ca)) &&
                now - e->tgt_ns < SWITCH_HOLD_MAX_NS)
                return;
            enemy_set_target(c, e->actor, 0);
        }
        return;
    }
    if (enemy_target_actor(e->actor) == tav) return;
    char cur[64];
    player_as_name(c, e->actor, cur, sizeof cur);
    if (asleep_as(cur)) return;  // (asleep: leave it; it targets whoever wakes it)
    // (FETCHAIM, split test 15 2026-12-03: Bokoblins running to a weapon stand were turned at the avatar every 0.5 s
    // - "AS Run; the AI replaced it 5 times" - and never reached the weapon. Its Catch target, a link at +0xea8 like
    // its weapon list, names the weapon it goes for (WEAPONPROBE): not steered then. SAVAGEWIND_COOP_FETCHAIM=0: off.)
    static int fetchaim_c = -1;
    if (sw_on_c(FETCHAIM, &fetchaim_c)) {
        uint64_t unit = LD64(e->actor + 0xea8);
        uint32_t id = LD32(e->actor + 0xea8 + 8);
        if (in_guest(unit) && id != 0xffffffffu && LD32(unit + UNIT_ID) == id) {
            uint64_t w = LD64(unit + UNIT_ACTOR);
            char held[48];
            if (in_guest(w) && !strncmp((const char *)(uintptr_t)(w + 0x1c), "Weapon_", 7) &&
                ew_weapon(e->actor, 0, held, sizeof held) != w && ew_weapon(e->actor, 1, held, sizeof held) != w)
                return;  // (not yet in its hands)
        }
    }
    // (softlock, 2026-11-14: TARGET_CALM. The play-test logs showed aims in AS Wait/EatMeat/"" and fast Turn <->
    // BattleWait while steered: written every frame, our target fought the AI's own choice. Now only a fighting enemy
    // is steered, and the target is written again at most every 0.5 s; how often the AI put its own back is logged.)
    if (target_calm_on()) {
        // (ALERTSWAP, split test 4 2026-12-03: both players hid behind a wall; enemies only on alert - Notice, Turn -
        // were turned at the avatar every 0.5 s and kept staring at it. An alert is its own AI's search: not steered.)
        if (!battle_as(cur) || (alertswap_on() && alert_as(cur))) return;
        if (now - e->tgt_set_ns < TGT_RESET_NS) return;
        if (e->tgt_set_ns && now - e->tgt_set_ns < 3000000000ull) e->tgt_overrides++;  // (the AI replaced ours)
    }
    // (SWITCHHOLD) the AI put its own target back and started an action at it: not turned in the middle of it
    if (switchhold_on() && committed_as(cur) && e->tgt_set_ns && now - e->tgt_set_ns < SWITCH_HOLD_MAX_NS) return;
    enemy_set_target(c, e->actor, tav);
    e->tgt_set_ns = now;
    if (now - e->tgt_log_ns > 2000000000ull) {
        e->tgt_log_ns = now;
        LOG("[coop] enemy %s %u now aims at the avatar (AS %s; the AI replaced it %u time(s) since the last line)\n",
            e->name, e->hash, cur, e->tgt_overrides);
        e->tgt_overrides = 0;
    }
}
static struct { volatile uint64_t actor; int mode; } target_dev;  // `coop target` (dev): 0 show, 1 avatar, 2 player
static struct { volatile uint64_t actor; int damage, kind, level; } inject_dev;  // (level: receiver +0x7c, 0 = 2)
static struct { volatile uint64_t actor; } kill_dev;  // `coop kill` (dev): life 0, no hit
static volatile int equip_dev;  // `coop equip` (dev)
static volatile uint64_t as_dev_actor;  // `coop as <actor>` (dev): the AS it plays and its output signals, to the log

// Who runs an enemy's AI (2026-11-08): the side whose player is nearer, so enemies fight whoever is next to them.
// The host decides (guest_runs, sent as COOP_ENEMY_GUEST_RUNS) with hysteresis: the guest must be OWNER_MARGIN m
// nearer than the host to take it, and it goes back when the host is that much nearer, at most every OWNER_HOLD_NS.
// The guest takes it only while the guest reports it loaded; the host takes it back when the guest stops sending
// where it is. SAVAGEWIND_COOP_HANDOFF=0: the host always runs every enemy (the old behaviour).
#define OWNER_MARGIN 6.0f
#define OWNER_HOLD_NS 3000000000ull
// Combat ownership (2026-11-14, SAVAGEWIND_COOP_AGGRO=0: the rule above only): the last hitter, else the rule above.
// (A 3 m / 2 s nearer rule was tried: a guest dodging around its enemy made it change hands every 2 s.)
#define AGGRO_NS 10000000000ull           // a hit counts this long ("it is angry at whoever hit it")
#define AGGRO_RANGE 30.0f                 // ... while the hitter stays this close to it
#define AGGRO_HOLD_NS 1200000000ull       // at most one switch per 1.2 s (both players hitting it in turn)
#define STALWAIT_NS 1000000000ull         // (STALWAIT, below) a Stal body hit by the non-runner keeps its runner 1 s
#define FIGHTSWAP_NEAR 5.0f               // (FIGHTSWAP, below) the other player this close to the enemy ...
#define FIGHTSWAP_MARGIN 4.0f             // ... and this much nearer than the player whose game runs it ...
#define FIGHTSWAP_NS 1500000000ull        // ... for this long
// (Salon, 2026-12-26: MASKSWAP) Kilton's masks: a player who wears the mask of an enemy's kind is one of them. The game
// that runs the enemy looks at its own Link's mask only: with the masked player beside the other one, the enemy shouted at
// the other but never struck. So in a fight an enemy does not stay with, nor go to, a player whose mask fools it while the
// other player shows their face. SAVAGEWIND_COOP_MASKSWAP=0: off.
#define MASKSWAP_RANGE 20.0f
#define MASKSWAP_NS 1000000000ull
static bool mask_fools(const char *head, const char *enemy) {
    if (strncmp(head, "Armor_", 6)) return false;
    bool boko = strstr(enemy, "Bokoblin"), mori = strstr(enemy, "Moriblin"), liza = strstr(enemy, "Lizalfos"),
         lynel = strstr(enemy, "Lynel");
    int n = atoi(head + 6);
    return n == 22 ? boko : n == 45 ? mori : n == 55 ? liza : n == 56 ? lynel : n == 172 && (boko || mori || liza || lynel);
}
#define FIGHTSWAP_HOLD_NS 4000000000ull   // at most one such hand-over per 4 s
#define LOST_FIGHT_NS 20000000000ull      // (LOSTSWAP, below) a search this soon after a battle AS is a lost target
// (2026-11-15: switching the AI between games felt weird in a fight, and an enemy could only pay attention
// to 1 player) The aggro hand-over is now OFF by default (SAVAGEWIND_COOP_AGGRO=1 turns it back
// on): an enemy stays with the game that runs it for the whole fight (BATTLE_HOLD; it moves only when its player is
// OWNER_FAR away), the other player's hits reach it as received hits, and whom it attacks is chosen by
// enemy_target_frame between both players (threat score), not by changing hands.
static bool aggro_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(AGGRO);
    return on;
}
// ---- ALERTSWAP (split test 2026-12-03; the same code without ONEWORLD). A Bokoblin noticed player 2 and went on
// alert; player 2 hid, player 1 attacked the camp, and that enemy never turned to player 1. Logs: player 2's game ran
// it (NOTICE), it cycled Notice/Turn/Warn there, and BATTLE_HOLD counted those as a fight, so the distance rule never
// moved it; player 1's hits reached it as received hits in player 2's game ("the hit was ignored") and the avatar we
// aimed it at was replaced by its AI. It changed hands only when player 1 stood 0.8 m from it (FIGHTSWAP). Now:
//  - BATTLE_HOLD / FIGHTSWAP count a mere alert (Notice, Warn, Turn, Search, Find, Cry, Noise, Doubt) only for its
//    first ALERT_HOLD_NS after the last change of hands: an enemy still only alerted after that goes to the nearer
//    player by the distance rule. (Split test 2 2026-12-03, alerts counted not at all: an enemy NOTICE gave player 2's
//    game went back to player 1's 3 s later, its wake kick alerted it there, player 2's copy noticed again - 4
//    hand-overs, "?" over the heads of far enemies, and alerted Bokoblins threw camp boxes);
//  - the other player's hit hands it over when the player whose game runs it has not hit it for AGGRO_NS (the
//    AGGRO rule, one-sided: two players hitting it in turn do not toss it back and forth).
// SAVAGEWIND_COOP_ALERTSWAP=0: off (as before).
#define ALERTSWAP_HIT_NS 3000000000ull  // the other player's hit this recent hands it over
#define ALERT_HOLD_NS 10000000000ull    // an alert holds the enemy this long after a change of hands
static int alertswap_c = -1;
static bool alertswap_on(void) { return sw_on_c(ALERTSWAP, &alertswap_c); }
static bool alert_as(const char *as) {
    static const char *const sub[] = {"Notice", "Warn", "Search", "Find", "Cry", "Noise", "Doubt"};
    if (!strcmp(as, "Turn")) return true;
    for (size_t i = 0; i < sizeof sub / sizeof sub[0]; i++)
        if (strstr(as, sub[i])) return true;
    return false;
}
// ---- CAMPMATES (split tests 7-12 2026-12-03). Hidden near a camp, the enemies cycled Notice / Doubt in the game
// that ran them, also with no hand-over, only once the camp's enemies were run by both games; alone, or with every
// enemy in one game, nothing. A copy's own Notice had no target, and they were in Talk / ListenStart: camp Bokoblins
// talk in pairs, and a mate run by the other game is a copy here with its AI off - the talk breaks off, the enemy looks
// about and starts again. So calm enemies (no fight, no alert) within CAMP_M of each other are run by one game: that
// of their group's leader (the lowest hash among them), which follows the usual rules. SAVAGEWIND_COOP_CAMPMATES=0: off.
#define CAMP_M 10.0f
static int campmates_c = -1;
static bool campmates_on(void) { return sw_on_c(CAMPMATES, &campmates_c); }
static const struct Enemy *camp_leader(const struct Enemy *e) {
    const float *m = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
    const struct Enemy *l = e;
    for (int i = 0; i < enemy_count; i++) {
        const struct Enemy *o = &enemies[i];
        if (o == e || !o->hash || !o->actor || o->animal || o->spawned || !enemy_alive(o) || o->hash >= l->hash)
            continue;
        const float *q = (const float *)(uintptr_t)(o->actor + ACTOR_MTX);
        float dx = q[3] - m[3], dy = q[7] - m[7], dz = q[11] - m[11];
        if (dx * dx + dy * dy + dz * dz < CAMP_M * CAMP_M) l = o;
    }
    return l;
}
static bool camp_has_mates(const struct Enemy *e) {
    const float *m = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
    for (int i = 0; i < enemy_count; i++) {
        const struct Enemy *o = &enemies[i];
        if (o == e || !o->hash || !o->actor || o->animal || o->spawned || !enemy_alive(o)) continue;
        const float *q = (const float *)(uintptr_t)(o->actor + ACTOR_MTX);
        float dx = q[3] - m[3], dy = q[7] - m[7], dz = q[11] - m[11];
        if (dx * dx + dy * dy + dz * dz < CAMP_M * CAMP_M) return true;
    }
    return false;
}
// ---- LOOKOUT (split 2026-12-04 23:22) A camp's lookout rang its bell and the camp only looked up ("!") and went back
// to its fire; in the plain game it takes up its weapons and runs at the player. The lookout ran in the host's game
// (it had noticed someone), the camp, calm, went to the guest's (the nearer player) right after the lookout's Notice:
// the alarm went off in a game where the camp were copies with their AI off, and in the other game the lookout was
// the copy. So while a lookout (an Enemy_*_Guard_* - those on towers - in Notice / Warn / Signal / a battle AS, not
// its idle Turn) is in alarm, and LOOKOUT_NS after, the calm enemies within LOOKOUT_M of it (its camp: ~45-50 m at the
// plateau camp) are run by the game that runs the lookout; no distance or CAMPMATES rule moves them out meanwhile.
// SAVAGEWIND_COOP_LOOKOUT=0: off.
#define LOOKOUT_M 60.0f
#define LOOKOUT_NS 20000000000ull
static int lookout_c = -1;
static bool lookout_on(void) { return sw_on_c(LOOKOUT, &lookout_c); }
static bool lookout_alarm_as(const struct Enemy *e, const char *as) {
    if (!strstr(e->name, "_Guard_") || !as[0] || !strcmp(as, "Turn")) return false;
    return strstr(as, "Notice") || strstr(as, "Warn") || strstr(as, "Signal") || (battle_as(as) && !alert_as(as));
}
static const struct Enemy *lookout_of(const struct Enemy *e, uint64_t now) {
    const float *m = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
    for (int i = 0; i < enemy_count; i++) {
        const struct Enemy *o = &enemies[i];
        if (o == e || !o->hash || !o->actor || !o->alarm_ns || now - o->alarm_ns > LOOKOUT_NS || !enemy_alive(o))
            continue;
        const float *q = (const float *)(uintptr_t)(o->actor + ACTOR_MTX);
        float dx = q[3] - m[3], dy = q[7] - m[7], dz = q[11] - m[11];
        if (dx * dx + dy * dy + dz * dz < LOOKOUT_M * LOOKOUT_M) return o;
    }
    return NULL;
}
// (sim bB1) The game that takes over a camp mate for this runs it from its own frozen AI: one left in a Talk from long
// before kept talking through the bell. So an enemy taken over next to a lookout this game runs in alarm wakes as one
// taken over mid-fight (WAKE_KICK, enemies_frame.inc): a 0-damage hit, our player as its target.
static bool lookout_rings_here(Cpu *c, const struct Enemy *e) {
    if (!lookout_on() || e->animal) return false;
    const float *m = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
    for (int i = 0; i < enemy_count; i++) {
        const struct Enemy *o = &enemies[i];
        if (o == e || !o->mine || !o->actor || !enemy_alive(o) || !strstr(o->name, "_Guard_")) continue;
        const float *q = (const float *)(uintptr_t)(o->actor + ACTOR_MTX);
        float dx = q[3] - m[3], dy = q[7] - m[7], dz = q[11] - m[11];
        if (dx * dx + dy * dy + dz * dz >= LOOKOUT_M * LOOKOUT_M) continue;
        char as[64];
        player_as_name(c, o->actor, as, sizeof as);
        if (lookout_alarm_as(o, as)) return true;
    }
    return false;
}
// BATTLE_HOLD's "fights": a battle AS, but an alert only while it is fresh (see above).
static bool fight_as(struct Enemy *e, const char *as, uint64_t now) {
    if (!battle_as(as) && !(alertswap_on() && alert_as(as))) return e->alert_ns = 0, false;
    if (!alertswap_on() || !alert_as(as)) return e->alert_ns = 0, true;
    if (!e->alert_ns) e->alert_ns = now;
    uint64_t since = e->alert_ns > e->owner_ns ? e->alert_ns : e->owner_ns;
    return now - since < ALERT_HOLD_NS;
}
static bool handoff_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(HANDOFF);
    return on;
}
// (58, host, SAVAGEWIND_COOP_MULTIWORLD) With more than one guest sharing the world, the rule below weighs us against
// one guest: the one running it (while it fights, or until another is OWNER_MARGIN m nearer, at most every
// OWNER_HOLD_NS), else the nearest world guest that has it loaded. A switch between two guests happens here directly.
// Returns that guest's id (-1: none has it loaded). With two players it is always the partner.
// (HANDFAIL, 2026-12-01, 3-player session) A guest that was handed this enemy and sent no position for it (its copy
// stayed dormant: life 1/1, never woken) is not handed it again for HANDFAIL_NS. Before, the host retried every ~30 s
// and each try made the other copies drop the enemy for a moment. SAVAGEWIND_COOP_HANDFAIL=0: off.
#define HANDFAIL_NS 120000000000ull
static bool handfail_on(void) {
    static int c = -1;
    return sw_on_c(HANDFAIL, &c);
}
static bool hand_failed(const struct Enemy *e, int g, uint64_t now) {
    return handfail_on() && g > 0 && e->fail_pid == g && now < e->fail_until;
}
static int guardlock_c = -1;
static bool guardlock_active(const struct Enemy *e) {
    return !strncmp(e->name, "Enemy_Guardian", 14) && beam_guardian_aiming(e->hash) &&
           sw_on_c(GUARDLOCK, &guardlock_c);
}
// (ENEMYEVENT) Local cutscene / event and true-pause handling for all synced enemies, bosses, and animals:
// (1) while a local event runs, release ENEMY_SKIP_AI and skip enemy_follow() so scripted events (e.g. Demo013_0
//     Cucco swarm, Water_Relic/RinelMt Lynel intro) never deadlock waiting on a frozen actor;
// (2) while the owner is in an event or true pause (not Live World), yield host ownership to a free guest and
//     withhold frozen COOP_ENEMY_POS poses (keeping COOP_ENEMY_LOADED and damage) so free peers never see statues.
// (3) a guest that is busy says so (COOP_ENEMY_BUSY): the host takes its enemies back once its positions are stale, and
//     hands it none meanwhile. No HANDFAIL: that is for a copy that cannot run the enemy, and it kept the enemy from a
//     guest that had only opened a menu for 120 s.
// SAVAGEWIND_COOP_ENEMYEVENT=0: off.
static bool enemy_event_on(void) {
    static int c = -1;
    return sw_on_c(ENEMYEVENT, &c);
}
// (BOSSHOLD, GitHub #159 "Ganon sometimes froze") A castle boss / Blight changed hands all through the fight: its
// moves between attacks (Wait, Walk, Power, Down_*) are no battle AS, so the calm distance rule gave it to whoever was
// 6 m nearer. A calm take-over wakes nothing, and the new side's AI, frozen in an old action, stood in Wait (the report's
// log: 14 to 58 s after such a hand-over). A boss fight has one runner: the game that has it keeps it while its player is
// in the fight; the target rule turns the boss to the other player. SAVAGEWIND_COOP_BOSSHOLD=0: off.
static bool boss_name(const char *n) {
    return !strcmp(n, "Enemy_Ganon") || !strcmp(n, "Enemy_GanonBeast") || !strncmp(n, "Enemy_SiteBoss_", 15) || priest_name(n);
}
static bool boss_on(const struct Enemy *e) {
    static int c = -1;
    return boss_name(e->name) && sw_on_c(BOSSHOLD, &c);
}
static bool boss_hold(const struct Enemy *e, float runner_dist) {
    return boss_on(e) && e->last > 0 && runner_dist < (!strcmp(e->name, "Enemy_GanonBeast") ? 700.0f : 100.0f);
}
static int enemy_pick_guest(struct Enemy *e, uint32_t worlds, uint64_t now) {
    int best = -1, cur = e->guest_runs ? e->owner_pid : e->cand_pid;
    float bd = 1e30f, cd = 1e30f;
    bool cur_busy = false;
    for (int g = 1; g < 8; g++) {
        if (!(worlds & (1u << g))) continue;
        if (hand_failed(e, g, now) && !(e->guest_runs && g == e->owner_pid)) continue;
        uint32_t fl = 0;
        double fage = 99, rage = 99;
        if (!coop_net_enemy_flags_of(g, e->hash, &fl, &fage) || fage >= 3.0 || !(fl & COOP_ENEMY_LOADED)) continue;
        if ((fl & COOP_ENEMY_BUSY) && enemy_event_on() && !(e->guest_runs && g == e->owner_pid)) continue;
        CoopState rs;
        coop_net_view(g);
        bool ok = coop_net_get_remote(&rs, &rage) && rage <= 1.0 && (rs.flags & COOP_FLAG_IN_WORLD);
        coop_net_view(-1);
        if (!ok) continue;
        float p[3], d = actor_dist(e->actor, rs.pos, p);
        if (g == cur) {
            float bp[3], br[4];
            double bage = 99;
            cd = d;
            cur_busy = (fl & COOP_ENEMY_BUSY) && enemy_event_on() &&
                       !(coop_net_enemy_pos_of(g, e->hash, bp, br, &bage) && bage < ENEMY_FOLLOW_MAX_AGE);
        }
        if (g == cur && cur_busy) continue;  // (chosen below only when no other guest can)
        if (d < bd) bd = d, best = g;
    }
    if (best < 0 && cur_busy) best = cur;
    if (best < 0) return -1;
    int want = cur;
    bool cur_ok = cur > 0 && cd < 1e29f;
    bool fighting = e->guest_runs && e->fight_ns && now - e->fight_ns < FIGHT_NS && cd < OWNER_FAR;
    bool locked = e->guest_runs && (guardlock_active(e) || boss_hold(e, cd));
    if (!cur_ok) want = best;
    else if (best != cur && cur_busy) want = best;  // (ENEMYEVENT: a free guest takes a busy one's enemy)
    else if (best != cur && !fighting && !locked && now - e->cand_ns > OWNER_HOLD_NS && bd + OWNER_MARGIN < cd) want = best;
    if (want != cur) {
        e->cand_ns = now;
        if (e->guest_runs) {
            LOG("[coop] enemy %s %u: player %d runs it now (was player %d)\n", e->name, e->hash, want, cur);
            e->owner_pid = (int8_t)want, e->owner_ns = now;
        }
    }
    e->cand_pid = (int8_t)want;
    return want;
}
static bool enemy_should_send_pos(bool mine, bool local_busy) {
    return mine && !(enemy_event_on() && local_busy);
}
static void enemy_event_release(Cpu *c, struct Enemy *e) {
    if (!e || !e->actor || !in_guest(e->actor)) return;
    bool was_following = e->following;
    bool frozen = !stasisfoe_controls_actor(e->actor) && (LD8(e->actor + ENEMY_FLAGS) & ENEMY_SKIP_AI) != 0;
    if (!was_following && !frozen) return;
    enemy_ai(e, true);
    e->following = false;
    if (was_following) {
        enemy_wake(c, e);
        LOG("[coop] enemy %s %u: local event runs: own AI restored (ENEMYEVENT)\n", e->name, e->hash);
    }
}

static void enemy_owner(Cpu *c, struct Enemy *e, uint64_t now, bool host_busy) {
    // (108, BUG #3) A paired Stal head is run by whoever runs its body while that body is loaded here. Before, a loose
    // skull used to be handed to the nearer player on its own and froze on the other side while its body tried to
    // CatchHead/Unite with it.
    if (stalsync2_on() && stal_head_name(e->name) && !e->spawned) {
        struct Enemy *b = stal_head_carrier(c, e, now);  // (108) cross-head Unite: the body actually carrying it
        if (!b) b = stal_head_body(e->hash);
        if (b && b->actor && enemy_alive(b)) {
            if (coop_net_is_host()) {
                if (e->guest_runs != b->guest_runs) e->owner_ns = now;
                e->guest_runs = b->guest_runs;
                e->mine = !b->guest_runs;
                if (b->guest_runs && b->owner_pid > 0) e->owner_pid = b->owner_pid;
            } else {
                e->mine = b->mine;
            }
            return;
        }
    }
    uint32_t flags = 0;
    double age = 99;
    // (58) the guest weighed against us: the partner, or with more world guests the one enemy_pick_guest names
    int gid = coop_net_is_host() ? coop_net_partner_id() : 0;
    uint32_t worlds = coop_net_is_host() ? coop_net_world_players(1.0) & ~1u : 0;
    bool multi = gid > 0 ? (worlds & ~(1u << gid)) != 0 : worlds != 0;
    if (multi) gid = enemy_pick_guest(e, worlds, now);
    bool known = multi ? gid > 0 && coop_net_enemy_flags_of(gid, e->hash, &flags, &age)
                       : coop_net_remote_enemy_flags(e->hash, &flags, &age);
    bool heard = known && age < ENEMY_FOLLOW_MAX_AGE;
    // (host: the guest's packet holds 16 enemies; one missing for a moment must not move the enemy back: in a soak
    // run with ~15 enemies loaded, Chuchus at the edge of that list changed hands 9 times in 3 minutes)
    bool heard_long = known && age < 3.0;
    if (!coop_net_is_host()) {  // guest: ours when the host says so, or when the host does not have it
        bool host_runs = heard && (flags & COOP_ENEMY_LOADED) && !(flags & COOP_ENEMY_GUEST_RUNS);
        // (n6, HOLDFOLLOW) 3+ players: a copy we follow stays followed while its entry is missing from the host's
        // packet for up to 3 s. The 3-player test showed player 1 taking an Octorok player 2 ran for one packet
        // gap at a time ("this side runs it now" then "follows" again, 4 times in 40 s): two runners for a moment.
        static int holdfollow_c = -1;
        uint32_t others = coop_net_players(5.0);
        if (!host_runs && !e->mine && heard_long && (flags & COOP_ENEMY_LOADED) && !(flags & COOP_ENEMY_GUEST_RUNS) &&
            (others & (others - 1)) && sw_on_c(HOLDFOLLOW, &holdfollow_c)) {
            host_runs = true;
            static uint64_t said_ns;
            if (now - said_ns > 2000000000ull)
                said_ns = now, LOG("[coop] enemy %s %u: not in the host's packet for %.1f s: still followed\n", e->name,
                                   e->hash, age);
        }
        e->mine = !host_runs;
        return;
    }
    bool was = e->guest_runs;
    CoopState rs;
    double rage = 99;
    float me[3], p[3];
    memcpy(me, (const void *)(uintptr_t)(player_info_ptr() + 0x88), 12);
    bool got = false;
    if (gid > 0) {
        if (multi) coop_net_view(gid);
        got = coop_net_get_remote(&rs, &rage);
        coop_net_view(-1);
    }
    bool yield_busy = host_busy && enemy_event_on();
    bool guest_busy = enemy_event_on() && known && (flags & COOP_ENEMY_BUSY);
    if (enemy_load_hold(gid, now) || !handoff_on() || !got || rage > 1.0 ||
        !(rs.flags & COOP_FLAG_IN_WORLD) || !(heard_long && (flags & COOP_ENEMY_LOADED))) {
        e->guest_runs = false;  // (the guest is not there, or does not have it loaded; LOADHOLD: or not loaded yet)
    } else if (guest_busy) {
        // The guest is in a cutscene or true pause: no enemy goes to it, and ours to run again once its last position is
        // stale (a tap on a menu changes nothing), also when our copy has no body yet: it was frozen since it loaded and
        // only its own AI wakes it (test_enemy_pause.sh: else nobody ran it for the whole menu). Both busy: as it is.
        float bp[3], br[4];
        double bage = 99;
        bool fresh = coop_net_remote_enemy_pos(e->hash, bp, br, &bage, NULL, 0) && bage < ENEMY_FOLLOW_MAX_AGE;
        if (e->guest_runs && !host_busy && !fresh) {
            e->guest_runs = false;
            e->busy_take = true;
            LOG("[coop] enemy %s %u: the guest is in an event or a menu: back to the host (ENEMYEVENT)\n", e->name, e->hash);
        }
    } else if (yield_busy) {
        // Host is in a cutscene or true pause: yield control to a loaded in-world guest immediately
        // (still subject to ENEMYRAG / DEADKEEP guards below) so the guest's enemy does not freeze.
        bool body = enemy_body(e->actor) != 0;
        if (!e->guest_runs && (body || e->animal) && !hand_failed(e, gid, now))
            e->guest_runs = true, e->aggro_handoff = false;
    } else if (hand_failed(e, gid, now) && !e->guest_runs) {
        // (HANDFAIL: this guest's copy could not run it last time: the host keeps it)
    } else if (now >= e->no_handoff_until) {
        // (only enemies with a physics body: a dormant one - a Chuchu still underground: life 1, no AS, no body -
        // has no position to send, and changed hands every 3 s in a soak run)
        float dh = actor_dist(e->actor, me, p), dg = actor_dist(e->actor, rs.pos, p);
        bool body = enemy_body(e->actor) != 0;
        // (STALSYNC2) Lock Stal body ownership during assembly/emergence/knockdown transitions (Appear*, BlownOff*,
        // CatchArm*, CatchHead*, PreUnite*, Unite*, NoHead*, Down*, Die*) so ownership never flips mid-transition.
        bool stal_lock = false;
        if (stalsync2_on() && stal_body_name(e->name)) {
            char las[64] = "", ras[32] = "";
            float sq[3], sr[4];
            double sqage = 99;
            player_as_name(c, e->actor, las, sizeof las);
            if (!(coop_net_remote_enemy_pos(e->hash, sq, sr, &sqage, ras, sizeof ras) && sqage < ENEMY_FOLLOW_MAX_AGE))
                ras[0] = 0;
            if (stal_busy_as(las) || stal_busy_as(ras)) stal_lock = true;
            // (STALWAIT, 2026-12-03, probe_stalpad: the guest's hit on the host's skeleton moved it to the guest's game
            // at once - aggro / FIGHTSWAP - before the host's game had knocked it apart; the guest's take-over only
            // replayed a flinch (SmallDamage), so the hit never broke it: "p2 can't kill the skeletons") A hit by the
            // player who does not run it holds its owner STALWAIT_NS, so the runner's game knocks it apart first (its
            // BlownOff/Unite AS then keeps the lock until it is together again; after that aggro moves it as before).
            // SAVAGEWIND_COOP_STALWAIT=0: off.
            static int stalwait_c = -1;
            uint64_t other_hit = e->guest_runs ? e->hurt_ns : e->peer_hit_ns;
            if (stalknock_on() && other_hit && now - other_hit < STALWAIT_NS &&
                sw_on_c(STALWAIT, &stalwait_c)) {
                if (!stal_lock && now - e->stalwait_said_ns > 3000000000ull) {
                    e->stalwait_said_ns = now;
                    LOG("[coop] enemy %s %u: hit by the player who does not run it: stays with the %s while that game "
                        "knocks it apart\n", e->name, e->hash, e->guest_runs ? "guest" : "host");
                }
                stal_lock = true;
            }
        }
        // (issue #34, PR 57 by ryanharbaoui24-svg, GUARDLOCK) Lock Guardian ownership while its targeting laser is
        // charging (and through its brief pre-shot wind-up) so hand-over never aborts the shot.
        // SAVAGEWIND_COOP_GUARDLOCK=0: off.
        if (!stal_lock && guardlock_active(e))
            stal_lock = true;
        // (#194, DOWNEDHAND) If the player running this enemy/boss is downed (revive window) and the other player is
        // standing, release BOSSHOLD/STALWAIT and hand over to the standing player so bosses keep fighting instead of
        // freezing in Wait_Down. While the other player is downed, keep ownership on the standing player.
        // SAVAGEWIND_COOP_DOWNEDHAND=0: off.
        static int downedhand_c = -1;
        bool h_down = downed_active(), g_down = downed_peer_is_down(gid);
        bool dh_on = sw_on_c(DOWNEDHAND, &downedhand_c) && (h_down != g_down);
        if (dh_on && (e->guest_runs ? g_down : h_down)) {
            if (e->guest_runs || body || e->animal) {
                e->guest_runs = !e->guest_runs;
                e->aggro_handoff = e->guest_runs;
                e->busy_take = !e->guest_runs;
                LOG("[coop] enemy %s %u: runner is downed: hand-over to the %s (DOWNEDHAND)\n",
                    e->name, e->hash, e->guest_runs ? "guest" : "host");
            }
            stal_lock = true;
        } else if (dh_on) {
            stal_lock = true;  // (standing player already runs it: do not hand to the downed player)
        } else if (!stal_lock && boss_hold(e, e->guest_runs ? dg : dh)) stal_lock = true;  // (BOSSHOLD)
        int want = -1;  // aggro: -1 no recent hit, 0 host, 1 guest
        // (NOTICE) the following side's copy noticed its Link while the running side's is not fighting: theirs now.
        // (want set: no distance / fight rule moves it back this frame; then BATTLE_HOLD keeps it while it fights)
        if (!stal_lock && notice_on() && body && !e->animal && now - e->owner_ns > AGGRO_HOLD_NS &&
            (e->guest_runs ? enemy_noticed(e, now) : (flags & COOP_ENEMY_NOTICED) != 0)) {
            char oas[64] = "";
            float q[3], r[4];
            double qage = 99;
            if (!e->guest_runs) player_as_name(c, e->actor, oas, sizeof oas);
            else if (!coop_net_remote_enemy_pos(e->hash, q, r, &qage, oas, sizeof oas)) oas[0] = 0;
            if (notice_calm(oas)) {
                e->guest_runs = !e->guest_runs, e->aggro_handoff = e->guest_runs;
                want = e->guest_runs;
                LOG("[coop] enemy %s %u noticed the %s's player there (our AS %s): hand-over\n", e->name, e->hash,
                    e->guest_runs ? "guest" : "host", oas[0] ? oas : "-");
            }
        }
        if (!stal_lock && aggro_on()) {
            // Combat (2026-11-14): the enemy fights whoever hit it last (within AGGRO_NS, hitter within
            // AGGRO_RANGE); otherwise the distance rule. The game's enemy AI only knows its own game's Link, so
            // "who runs it" IS "whom it attacks": before this, a camp fought by both players was run by the host
            // (the guest had to be 6 m nearer) and every enemy chased the host.
            uint64_t gh = e->peer_hit_ns, hh = e->hurt_ns;  // (host side: peer = the guest)
            bool g_recent = gh && now - gh < AGGRO_NS && dg < AGGRO_RANGE;
            bool h_recent = hh && now - hh < AGGRO_NS && dh < AGGRO_RANGE;
            if (g_recent && (!h_recent || gh > hh)) want = 1;
            else if (h_recent) want = 0;
            if (want >= 0 && now - e->owner_ns > AGGRO_HOLD_NS && (bool)want != e->guest_runs && (!want || body))
                e->guest_runs = want, e->aggro_handoff = want;
        } else if (!stal_lock && want < 0 && alertswap_on() && !e->animal && now - e->owner_ns > AGGRO_HOLD_NS) {
            // (ALERTSWAP) the other player hit it just now, the runner's player not for AGGRO_NS: the other's now
            uint64_t run_hit = e->guest_runs ? e->peer_hit_ns : e->hurt_ns;
            uint64_t oth_hit = e->guest_runs ? e->hurt_ns : e->peer_hit_ns;
            float oth_d = e->guest_runs ? dh : dg;
            if (oth_hit && now - oth_hit < ALERTSWAP_HIT_NS && oth_d < AGGRO_RANGE &&
                !(run_hit && now - run_hit < AGGRO_NS) && (e->guest_runs || body)) {
                e->guest_runs = !e->guest_runs, e->aggro_handoff = e->guest_runs;
                want = e->guest_runs;
                LOG("[coop] enemy %s %u: hit by the %s's player, not by the other for %.0f s: hand-over\n", e->name,
                    e->hash, e->guest_runs ? "guest" : "host", AGGRO_NS / 1e9);
            }
        }
        // (softlock, 2026-11-14: BATTLE_HOLD) While it fights (the side running it showed a battle AS in the last
        // FIGHT_NS), the distance rule does not move it unless its player is OWNER_FAR away: the new side's frozen AI
        // would wake in its pre-fight state (seen: archers shooting at the guest went idle for ~25 s when the host
        // walked up). Whom it attacks is then the target rule's job (enemy_target_frame), not a change of hands.
        bool fighting = false;
        if (battle_hold_on()) {
            char as[64] = "";
            float q[3], r[4];
            double qage = 99;
            if (!e->guest_runs) player_as_name(c, e->actor, as, sizeof as);
            else if (!(coop_net_remote_enemy_pos(e->hash, q, r, &qage, as, sizeof as) && qage < ENEMY_FOLLOW_MAX_AGE))
                as[0] = 0;
            if (fight_as(e, as, now)) e->fight_ns = now;  // (ALERTSWAP: an old alert alone is no fight)
            if (lookout_alarm_as(e, as)) e->alarm_ns = now;
            fighting = e->fight_ns && now - e->fight_ns < FIGHT_NS && (e->guest_runs ? dg : dh) < OWNER_FAR;
        }
        // (0.1.1, FIGHTSWAP. Playtest 2026-11-26: the enemy only seemed to switch when attacked by the
        // other player, maybe by proximity. The logs showed why: the side running a fighting enemy points it at
        // the avatar, but its AI puts its own Link back 8-13 times in 2 s, and in a fight it changed hands only at
        // OWNER_FAR.) In a fight, the enemy moves to the other player's game when that player is the clearly nearer
        // one - within FIGHTSWAP_NEAR m of it and FIGHTSWAP_MARGIN m nearer than the player whose game runs it, for
        // FIGHTSWAP_NS - at most once per FIGHTSWAP_HOLD_NS. Its own AI there then fights the nearest Link (the
        // take-over wakes it as for any hand-over). SAVAGEWIND_COOP_FIGHTSWAP=0: off (BATTLE_HOLD as before).
        static int fightswap_c = -1;
        if (!stal_lock && want < 0 && fighting && sw_on_c(FIGHTSWAP, &fightswap_c)) {
            float own = e->guest_runs ? dg : dh, other = e->guest_runs ? dh : dg;
            static int maskswap_c = -1;
            bool own_mask = false, other_mask = false;
            if (sw_on_c(MASKSWAP, &maskswap_c)) {
                own_mask = mask_fools(e->guest_runs ? rs.armor[0] : our_head, e->name);
                other_mask = mask_fools(e->guest_runs ? our_head : rs.armor[0], e->name);
            }
            if (own_mask && !other_mask && other < MASKSWAP_RANGE && (e->guest_runs || body)) {
                if (!e->swap_ns) {
                    e->swap_ns = now;
                } else if (now - e->swap_ns > MASKSWAP_NS && now - e->owner_ns > FIGHTSWAP_HOLD_NS) {
                    e->swap_ns = 0;
                    e->guest_runs = !e->guest_runs, e->aggro_handoff = e->guest_runs;
                    LOG("[coop] enemy %s %u: the mask of the player it is with fools it, the %s has none: hand-over\n",
                        e->name, e->hash, e->guest_runs ? "guest" : "host");
                }
            } else if (!(other < FIGHTSWAP_NEAR && other + FIGHTSWAP_MARGIN < own) || (!e->guest_runs && !body) ||
                       (other_mask && !own_mask)) {
                e->swap_ns = 0;
            } else if (!e->swap_ns) {
                e->swap_ns = now;
            } else if (now - e->swap_ns > FIGHTSWAP_NS && now - e->owner_ns > FIGHTSWAP_HOLD_NS) {
                e->swap_ns = 0;
                e->guest_runs = !e->guest_runs, e->aggro_handoff = e->guest_runs;
                LOG("[coop] enemy %s %u: in a fight, the %s is the nearer player (%.1f m vs %.1f m): hand-over\n",
                    e->name, e->hash, e->guest_runs ? "guest" : "host", other, own);
            }
        }
        // (LOSTSWAP, split 2026-12-04: of 3 Bokoblins fighting, one turned its back and went back to its campfire
        // until a player walked up and it noticed him again.) The side running it points it at the avatar, but its
        // AI cannot perceive the avatar (as for Octoroks, enemy_target_frame): it loses it, searches (Search /
        // QuickSearch / NpcDefeatSearch: seen 30 s with the other player 3 m away, sim ag1) and gives up. So an enemy
        // that searches right after a fight, with the other player within AGGRO_RANGE and FIGHTSWAP_MARGIN m nearer
        // than the runner's player, moves to the other player's game, whose AI sees that Link (the take-over wakes
        // it mid-fight), at most once per FIGHTSWAP_HOLD_NS. SAVAGEWIND_COOP_LOSTSWAP=0: off.
        static int lostswap_c = -1;
        if (!stal_lock && want < 0 && e->fight_ns && now - e->fight_ns < LOST_FIGHT_NS && !e->animal &&
            now - e->owner_ns > FIGHTSWAP_HOLD_NS && (e->guest_runs || body) &&
            sw_on_c(LOSTSWAP, &lostswap_c)) {
            float own = e->guest_runs ? dg : dh, other = e->guest_runs ? dh : dg;
            char las[64] = "";
            float lq[3], lr[4];
            double lage = 99;
            if (!e->guest_runs) player_as_name(c, e->actor, las, sizeof las);
            else if (!(coop_net_remote_enemy_pos(e->hash, lq, lr, &lage, las, sizeof las) && lage < ENEMY_FOLLOW_MAX_AGE))
                las[0] = 0;
            if (strstr(las, "Search") && !strstr(las, "CareFree") && other < AGGRO_RANGE &&
                other + FIGHTSWAP_MARGIN < own) {
                e->swap_ns = 0;
                e->guest_runs = !e->guest_runs, e->aggro_handoff = e->guest_runs;
                LOG("[coop] enemy %s %u: lost its target after a fight (AS %s), the %s is nearer (%.1f m vs %.1f m): "
                    "hand-over\n", e->name, e->hash, las, e->guest_runs ? "guest" : "host", other, own);
            }
        }
        // (LOOKOUT) a calm enemy near a lookout in alarm goes to the game that runs the lookout (see lookout_of)
        bool alarmed = false;
        if (!stal_lock && want < 0 && !fighting && !e->animal && body && lookout_on()) {
            const struct Enemy *o = lookout_of(e, now);
            if (o) {
                alarmed = true;
                if (o->guest_runs != e->guest_runs) {
                    e->guest_runs = o->guest_runs, e->aggro_handoff = false;
                    LOG("[coop] enemy %s %u: near the lookout %s %u in alarm: in the %s's game with it (LOOKOUT)\n",
                        e->name, e->hash, o->name, o->hash, e->guest_runs ? "guest" : "host");
                }
            }
        }
        if (!stal_lock && want < 0 && !fighting && !alarmed && now - e->owner_ns > OWNER_HOLD_NS) {
            // (CHUCHU/STALNIGHT) If our copy is still underground while the guest walked into its trigger radius,
            // hand it to the guest so the guest sends its awake position and chuchu_rise/stal_rise can wake ours.
            bool chuchu_buried_guest = chuchu_on() && chuchu_name(e->name) && !body && dg < 16.0f;
            bool stal_buried_guest = stalnight_on() && stal_body_name(e->name) && !body && dg < 20.0f;
            // (DORMANTHAND, 2026-12-02, 3-player split playtest) A camp the host's game has not set up yet (life 1, no
            // body: the host is far) while a guest stands at it: the host kept it, so the guest's set-up copy followed
            // a host copy that sends no position (frozen, then its own AI: an enemy only that guest saw, and kills
            // there did not reach the host's copy). The nearer guest runs it, so its game sends where it is.
            // SAVAGEWIND_COOP_DORMANTHAND=0: off.
            static int dhand_c = -1;
            bool dormant_guest = !body && !e->animal && !e->spawned && !chuchu_name(e->name) &&
                                 !stal_body_name(e->name) && !stal_head_name(e->name) &&
                                 e->base <= 1 && (int32_t)LD32(e->actor + ENEMY_LIFE) <= 1 && dg < 40.0f &&
                                 sw_on_c(DORMANTHAND, &dhand_c);
            bool to_guest = !e->guest_runs && dg + OWNER_MARGIN < dh &&
                            (body || chuchu_buried_guest || stal_buried_guest || dormant_guest ||
                             (e->busy_take && e->actor && in_guest(e->actor) && dg < 40.0f));
            bool to_host = e->guest_runs && dh + OWNER_MARGIN < dg;
            if (to_guest) e->guest_runs = true, e->aggro_handoff = false;
            else if (to_host) e->guest_runs = false;
            if ((to_guest || to_host) && body)  // (split play-test 2026-12-05: the one hand-over with no reason logged)
                LOG("[coop] enemy %s %u: calm, the %s is nearer (%.1f m vs %.1f m): hand-over\n", e->name, e->hash,
                    to_guest ? "guest" : "host", to_guest ? dg : dh, to_guest ? dh : dg);
        }
        // (CAMPMATES) a calm enemy goes to the game that runs its group's leader (see camp_leader). (Split 2026-12-04
        // 13:10: two camp lookouts dead in the host's save - dormant here, life 1, no body - changed hands ~30 times a
        // second for 4 s once the guest came: DORMANTHAND above gave them to the guest, this rule took them back in
        // the same frame. A copy with no body here cannot run anything, and a change made above this frame stands.)
        if (!stal_lock && want < 0 && !fighting && !alarmed && !e->alert_ns && !e->animal && campmates_on() && body &&
            e->guest_runs == was && now - e->owner_ns > OWNER_HOLD_NS) {
            const struct Enemy *l = camp_leader(e);
            if (l && l->guest_runs != e->guest_runs) {
                e->guest_runs = l->guest_runs, e->aggro_handoff = false;
                LOG("[coop] enemy %s %u: with its group's %s %u in the %s's game (CAMPMATES)\n", e->name, e->hash,
                    l->name, l->hash, e->guest_runs ? "guest" : "host");
            }
        }
    }
    // The guest took it but sends no position: it does not run it (yet, or any more). After a grace period, back,
    // and no new try for 30 s.
    float gp[3], gr[4];
    double gage = 99;
    if (!yield_busy && !guest_busy && was && e->guest_runs && now - e->owner_ns > 2000000000ull &&  // (was: owner_ns is this hand-over's time)
        !(coop_net_remote_enemy_pos(e->hash, gp, gr, &gage, NULL, 0) && gage < ENEMY_FOLLOW_MAX_AGE)) {
        int failed = multi ? e->owner_pid : gid;
        e->guest_runs = false;
        e->no_handoff_until = now + 30000000000ull;
        if (handfail_on() && failed > 0) {
            e->fail_pid = (int8_t)failed, e->fail_until = now + HANDFAIL_NS;
            LOG("[coop] enemy %s %u: player %d sent no position after the hand-over: not handed to it again for %d s\n",
                e->name, e->hash, failed, (int)(HANDFAIL_NS / 1000000000ull));
        }
    }
    // Asleep after a hit (2026-11-14): the guest's copy of an enemy was frozen since it loaded; when a hit hands it
    // over, its own AI sometimes stays asleep (AS Hide) and ignores even further sword hits (2 of 4 runs of
    // test_enemy_aggro/probe_aggro; cause not found). A hit always wakes an enemy, so: still asleep 1.5 s after an
    // aggro hand-over -> back to the host (its AI was awake), no new hand-over for 30 s (old behaviour: the host's
    // enemy takes the guest's hits as received hits).
    char gas[32] = "";
    if (!yield_busy && !guest_busy && was && e->guest_runs && e->aggro_handoff && now - e->owner_ns > 1500000000ull &&
        now - e->owner_ns < 3000000000ull && coop_net_remote_enemy_pos(e->hash, gp, gr, &gage, gas, sizeof gas) &&
        asleep_as(gas)) {
        e->guest_runs = false;
        e->no_handoff_until = now + 30000000000ull;
        LOG("[coop] enemy %s %u still asleep (%s) in the guest's game after its hit: back to the host\n", e->name,
            e->hash, gas);
    }
    // (DEADKEEP, GitHub #95 "dark enemy": the host's player hit the host's copy, dead there, and the hit rule handed it
    // to that dead copy; the guest's live one then followed it into Die, went dark, and was woken out of Die when it
    // came back) A change of hands never goes to a copy that is dead: the host's (life 0 here) or the guest's (it
    // sends AS Die). SAVAGEWIND_COOP_DEADKEEP=0: off.
    // (ENEMYRAG) no change of hands while a death throw is copied (the copy holds its life for it; a new runner would
    // start its own death and ragdoll): user's split test 2026-12-09 handed it over at the kill.
    if (e->guest_runs != was && erag_on() && (e->erag_wait_ns || erag_sending(e->hash) ||
                                             (e->erag_killed_ns && now - e->erag_killed_ns < 6000000000ull))) {
        static uint64_t esaid_ns;
        if (now - esaid_ns > 1000000000ull)
            esaid_ns = now, LOG("[coop] enemy %s %u: not handed to the %s during its copied death throw (ENEMYRAG)\n",
                                e->name, e->hash, e->guest_runs ? "guest" : "host");
        e->guest_runs = was;
    }
    static int deadkeep_c = -1;
    if (e->guest_runs != was && !strstr(e->name, "Stal") && sw_on_c(DEADKEEP, &deadkeep_c)) {
        char das[32] = "";
        float dq[3], dr[4];
        double dage = 99;
        bool g_fresh = coop_net_remote_enemy_pos(e->hash, dq, dr, &dage, das, sizeof das) && dage < ENEMY_FOLLOW_MAX_AGE;
        bool g_dead = g_fresh && !strncmp(das, "Die", 3);
        bool dead_there;
        if (!e->guest_runs)  // (to the host: only while the guest's copy still runs and lives; else nobody's is alive)
            dead_there = g_fresh && !g_dead && e->actor && e->base > 1 &&
                         (e->last <= 0 || (int32_t)LD32(e->actor + ENEMY_LIFE) <= 0);
        else
            dead_there = g_dead;
        if (dead_there) {
            static uint64_t said_ns;
            if (now - said_ns > 1000000000ull)
                said_ns = now, LOG("[coop] enemy %s %u: not handed to the %s: its copy there is dead (DEADKEEP)\n",
                                   e->name, e->hash, e->guest_runs ? "guest" : "host");
            e->guest_runs = was;
        }
    }
    if (e->guest_runs && !was) e->owner_pid = (int8_t)gid;
    if (e->guest_runs != was) {
        e->owner_ns = now;
        if (multi && e->guest_runs) LOG("[coop] enemy %s %u: player %d runs it now\n", e->name, e->hash, gid);
        else if (multi) LOG("[coop] enemy %s %u: the host runs it now\n", e->name, e->hash);
        else LOG("[coop] enemy %s %u: %s runs it now\n", e->name, e->hash, e->guest_runs ? "the guest" : "the host");
    }
    if (e->guest_runs) e->busy_take = false;  // (the guest runs it again: no dormant exception needed)
    e->mine = !e->guest_runs;
}
