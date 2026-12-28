// Part of runtime/coop.c (included there, same translation unit, after npc.inc): road travellers and their donkeys
// the same for both players. (2026-12-04, ROADNPC; user split-screen play: a traveller with a donkey on the road by
// Kakariko walked in different places for the two players)
//
// Road travellers (Npc_Road_*) are not in the map data: each game spawns its own at run time near its own player (no
// HashId, so npc.inc, which matches NPCs by HashId, left them alone), and so are most donkeys (Animal_Donkey_*: only
// 16 are placed). Now, while the players are close, only the HOST's travellers and donkeys exist for both:
//  - the host gives each of its run-time travellers / donkeys a co-op id (as enemies.inc does for run-time enemies:
//    0x80000000 | the host's tag | counter), sends its name (spawn names, with the run-time enemies' names) and, in the
//    enemy packet (COOP_ENEMY_SPAWNED, like a run-time enemy), where it stands (actor matrix: feet + facing,
//    COOP_ENEMY_MTXPOS) and the AS it plays;
//  - the guest, with the host within ROAD_HOST_R in the same area, removes its own run-time travellers and donkeys
//    (not one its player is about to talk to or is in an event with) and creates a copy of each of the host's within
//    ROAD_NEAR of its player: AI off (skip-AI bit), moved to the host's pose (30% a frame, a snap over 8 m) and playing
//    the host's AS, its animation kept running by the thawed jobs (enemies.inc thaw_call via npc_thawed);
//  - talk lock (as npc.inc's NPC_TALK_R): the guest's player within NPC_TALK_R of a copy, or in an event (talk,
//    trade), the copy runs its own AI (so talking / trading works), then follows again once the player is
//    NPC_TALK_LEAVE_R away and the event is over. Nothing of a conversation is sent;
//  - a copy goes when the host stops reporting it (gone / unloaded there, 3 s) or is over ROAD_NEAR + 40 m away.
// Far apart (or no host), each game keeps its own travellers, as before. The host copies a guest's only with ROADSHARE.
// Wire: no layout change; spawn names now also accept "Npc_Road_" (coop_net.c spawn_name_ok). An older peer ignores
// them (its guest keeps its own travellers; a new guest next to an old host has none near the host).
// SAVAGEWIND_COOP_ROADNPC=0: off (each game its own travellers). With SAVAGEWIND_COOP_ROADLOG=1 or `coop road`: the
// table to the log (roadpos lines).
#define ROAD_MAX 24
#define ROAD_SEND_MAX 6
#define ROAD_RADIUS 140.0f       // host: our run-time travellers within this of our player are tracked / sent
#define ROAD_HOST_R 120.0f       // guest: the host this close: our own travellers go, the host's are shown
#define ROAD_NEAR 100.0f         // guest: copies of the host's travellers within this of our player
// (probe_roadtalk 8: the game deletes a donkey ~50 m from our player by itself; a copy made 50-100 m out went, was
// made again, went... every second - the "teleporting donkeys") Animals: copies made within ROAD_ANIMAL_NEAR only.
#define ROAD_ANIMAL_NEAR 40.0f
// (ROADNEAR, GitHub #31 2026-12-18: "merchants disappear and appear again") The same for people: the game deletes a
// traveller ~107 m from our player (all 24 "gone (copy" lines in the report's logs: 106.6-119.4 m), copies were made
// up to 100 m and made again at once. Now people within ROAD_PERSON_NEAR, and a copy the game deleted waits 5 s before
// it is made again. SAVAGEWIND_COOP_ROADNEAR=0: the old 100 m, no wait.
#define ROAD_PERSON_NEAR 90.0f
static int roadnear_c = -1;
static struct { uint32_t id; uint64_t ns; } road_retry[32];
static int road_retry_w;
#define ROAD_SCAN_NS 1000000000ull
#define ROAD_MAX_AGE 1.0         // s: older host data and the copy runs its own AI
#define ROAD_LIST_MAX 256        // the host's run-time entries read at once (as enemies_frame.inc SPAWN_LIST_MAX)
#define ROAD_BODY_UP 0.9f        // m: body above the matrix when its own offset is unknown or absurd (then it drops)
#define ROAD_FRESH_R 10.0f       // guest: our player this close: the follower is replaced by a fresh own-AI one
#define ROAD_FRESH_LEAVE_R 15.0f // guest: a fresh own-AI traveller (our player came to talk) is kept until we are this far
static bool road_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(ROADNPC);
    return on;
}
static bool road_fresh_on(void) {  // SAVAGEWIND_COOP_ROADFRESH=0: no fresh traveller for a talk (see road_frame)
    static int on = -1;
    if (on < 0) on = sw_on(ROADFRESH);
    return on;
}
// (2026-12-04, the user's idea: like the enemies) Guest: our own traveller of the same name as one of the host's is kept
// and follows the host's, instead of being removed and replaced by a copy: it has its own route and talk, and our game
// does not make it again every second. One the host does not have stays as it is. ROADADOPT=0: as before.
static bool road_adopt_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(ROADADOPT);
    return on;
}
// (2026-12-04, user split screen: player 2 talked to a traveller player 1 did not see) ROADSHARE: a guest's own
// traveller the host has none of is sent too, and the host shows a copy (as the guest does with the host's). Not the
// donkeys. SAVAGEWIND_COOP_ROADSHARE=0: off (only player 2 sees it).
static bool road_share_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(ROADSHARE);
    return on && road_adopt_on();
}
// (2026-12-05, split-screen play: the traveller kept walking for the other player during a talk) ROADHOLD: while a player
// talks to a traveller, that version of it leads: its entry carries COOP_ENEMY_LOOK (unused for travellers), and the
// other game's one stops and stands where it stands. A copy that walked over ROAD_DRIFT m from the owner's while it had
// its own AI is brought back to it. SAVAGEWIND_COOP_ROADHOLD=0: off.
#define ROAD_DRIFT 6.0f
#define ROAD_TALK_R 6.0f  // in an event, the nearest traveller within this is the one our player talks to
static bool road_hold_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(ROADHOLD);
    return on;
}
// (ROADSEAM, GitHub #31 2026-12-26: a traveller 35 m from player 2 jumped 85-90 m) Each game's own traveller of a name
// can be at another place of the road when it starts to follow the other game's (first meeting, after a talk, after a
// gap in the data). Over ROAD_SEAM_M apart it keeps its own AI until neither place is on our screen, then moves over.
// SAVAGEWIND_COOP_ROADSEAM=0: at once, as before.
#define ROAD_SEAM_M 3.0f
#define ROAD_BACK_MAX 25.0f  // m: one next to our player is not brought back over more than this
static int roadseam_c = -1;
static bool road_seam(uint64_t actor, const float to[3]) {
    if (!sw_on_c(ROADSEAM, &roadseam_c)) return false;
    const float *am = (const float *)(uintptr_t)(actor + ACTOR_MTX);
    float at[3] = {am[3], am[7], am[11]};
    float dx = to[0] - at[0], dy = to[1] - at[1], dz = to[2] - at[2];
    if (dx * dx + dy * dy + dz * dz < ROAD_SEAM_M * ROAD_SEAM_M) return false;
    return npc_on_screen(at) || npc_on_screen(to);
}
static bool roadlog_on(void) {  // SAVAGEWIND_COOP_ROADLOG=1: the table once a second (dev)
    static int on = -1;
    if (on < 0) on = sw_on(ROADLOG);
    return on;
}
static bool road_name(const char *n) { return !strncmp(n, "Npc_Road_", 9) || !strncmp(n, "Animal_Donkey_", 14); }

static struct Road {
    uint32_t id;            // co-op id (host: ours; guest copy: the host's)
    uint64_t actor, unit;
    uint32_t unit_id;
    bool native;            // our game made it (host: sent; guest: removed near the host)
    bool lock, following;   // copy: our player close / in an event (own AI); AI off, moved to the host's pose
    uint64_t body;
    float off[3], shown[3], rot[4];
    char playing[32];
    uint64_t as_ns;         // copy: when we last told it to play an AS
    float spd_p[3], speed;  // copy: the host's position 0.4 s ago and its smoothed speed (m/s)
    uint64_t spd_ns;
    uint64_t body_ns;       // copy: the last search for its body (none yet: searched again twice a second)
    uint64_t far_ns;        // copy, locked: since when our player is NPC_TALK_LEAVE_R away (0: not away)
    uint64_t retry_ns;      // guest: no new copy of this id before this
    float dist;
    char name[48];
    char talk[32];          // copy: the host's traveller's talk entry (road_talk_set)
    bool talk_said;         // copy: its talk entry was logged
    bool adopted;           // guest: our own game's traveller, following the host's one of the same name (ROADADOPT)
    float rel[3];           // adopted: where it got its own AI back, and when (a jump from there: replaced)
    uint64_t rel_ns;
    bool seam;              // waits to be off our screen before it moves to the other game's place (ROADSEAM)
    uint64_t sync_ns, sync_next_ns;  // copy: brought back to the owner's until then; not again before (ROADHOLD)
} roads[ROAD_MAX];
static int road_count;
static uint32_t road_area;
static volatile int road_report;  // `coop road`
static uint32_t road_removed, road_copies;  // (counts for the log / tests)

static bool road_animal(const char *name) { return strncmp(name, "Animal_", 7) == 0; }
// The travellers that ride a horse (their AI program is NpcTraveler[Warrior]Rider). A copy would stand in the air where
// the rider sits: the horse does not follow. So a guest's own rider is not shown to the host (ROADSHARE).
static bool road_rider(const char *name) {
    static const uint8_t n[] = {5, 6, 8, 14, 17, 21, 23, 25, 26, 33, 34, 35, 36, 40, 41};
    if (strncmp(name, "Npc_Road_", 9)) return false;
    int v = atoi(name + 9);
    for (size_t i = 0; i < sizeof n; i++)
        if (n[i] == v) return true;
    return false;
}
static float road_near(const char *name) {
    return road_animal(name) ? ROAD_ANIMAL_NEAR : sw_on_c(ROADNEAR, &roadnear_c) ? ROAD_PERSON_NEAR : ROAD_NEAR;
}
static bool road_alive(const struct Road *r) {
    if (!in_guest(r->actor) || !in_guest(r->unit)) return false;
    return LD32(r->unit + UNIT_ID) == r->unit_id && LD64(r->unit + UNIT_ACTOR) == r->actor &&
           LD8(r->actor + PROC_STATE) != 3;
}
static void road_ai(struct Road *r, bool on) {
    uint8_t f = LD8(r->actor + ENEMY_FLAGS);
    ST8(r->actor + ENEMY_FLAGS, on ? (uint8_t)(f & ~ENEMY_SKIP_AI) : (uint8_t)(f | ENEMY_SKIP_AI));
}
static void road_release(struct Road *r, const char *why) {
    if (r->following && road_alive(r)) road_ai(r, true);
    if (r->following) LOG("[coop] road %s %08x own AI again (%s)\n", r->name, r->id, why);
    r->following = false;
    r->playing[0] = 0;
}
// (job threads: thawed jobs) the following copies and their poses, rebuilt each frame
static volatile uint64_t road_pub_actor[ROAD_MAX], road_pub_body[ROAD_MAX];
static float road_pub_pos[ROAD_MAX][3], road_pub_off[ROAD_MAX][3], road_pub_rot[ROAD_MAX][4];
static bool road_thawed(uint64_t a) {
    for (int i = 0; i < ROAD_MAX; i++)
        if (road_pub_actor[i] == a) return true;
    return false;
}
static void road_reapply(uint64_t a) {
    for (int i = 0; i < ROAD_MAX; i++)
        if (road_pub_actor[i] == a) {
            npc_put(a, road_pub_body[i], road_pub_pos[i], road_pub_off[i], road_pub_rot[i]);
            return;
        }
}
static void road_drop(int i) {  // (forget entry i; the caller removed or released its actor)
    roads[i] = roads[--road_count];
}

// The co-op ids: the same counter as the run-time enemies (enemies.inc rt_new_id), so the ids never meet.
static uint32_t rt_new_id(void);

// Host: names of our run-time travellers for the spawn-name rotation (enemies_frame.inc spawned_frame).
static int road_native_names(CoopSpawnName *out, int max) {
    int n = 0;
    if (!road_on()) return 0;
    for (int i = 0; i < road_count && n < max; i++)
        if (roads[i].native && roads[i].actor && roads[i].id) {
            out[n] = (CoopSpawnName){.id = roads[i].id};
            snprintf(out[n].name, sizeof out[n].name, "%s", roads[i].name);
            n++;
        }
    return n;
}

typedef struct { uint64_t a; char name[48]; } RoadSeen;
static struct { RoadSeen s[1024]; int n; } road_seen;
static void road_seen_one(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)c, (void)ctx;
    if (road_seen.n < 1024) {
        road_seen.s[road_seen.n].a = a;
        snprintf(road_seen.s[road_seen.n].name, sizeof road_seen.s[0].name, "%s", name);
        road_seen.n++;
    }
}

// (2026-12-04, user split screen: player 2's talk with a traveller ended at once, no dialog) A traveller's talk line is
// the event entry its AI keeps in the actor at +0x9d8 (a string with its buffer inside the actor), set from the route it
// walks (RE: 0x7100996934). A copy has no route, so its entry stays empty. The host sends its traveller's entry in the
// AS field, marked '@' (its travellers report no AS), and the guest sets it on the copy with the game's own string copy.
// SAVAGEWIND_COOP_ROADTALK=0: off.
#define NPC_TALK_ENTRY 0x9d8
#define A_STR_ASSIGN 0x700057a734ull  // (x0 the string, x1 SafeString *)
static bool road_talk_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(ROADTALK);
    return on;
}
static bool road_talk_ok(const char *s) {  // (an entry name: letters, digits, '_')
    int n = 0;
    for (; s[n]; n++)
        if (n >= 30 || !(isalnum((unsigned char)s[n]) || s[n] == '_')) return false;
    return n > 0;
}
static const char *road_talk_get(uint64_t actor) {  // NULL: not the string we expect there
    uint64_t st = actor + NPC_TALK_ENTRY;
    uint32_t cap = LD32(st + 0x10);
    if (LD64(st + 8) != st + 0x14 || cap < 0x20 || cap > 0x200) return NULL;
    return (const char *)(uintptr_t)(st + 0x14);
}
static void road_talk_set(Cpu *c, struct Road *r) {
    static uint64_t mem;  // guest scratch: a SafeString {vtable, text}, the text at +0x10
    if (!r->talk[0] || !road_talk_on() || road_animal(r->name) || !road_alive(r)) return;
    const char *cur = road_talk_get(r->actor);
    if (cur && (!strcmp(cur, r->talk) || (r->adopted && cur[0]))) return;  // (an adopted one has its own)
    boot_mem(&mem, 0x40);
    if (cur && mem) {
        ST64(mem, LD64(A_SAFESTRING_VT_SLOT) + 0x10);
        ST64(mem + 8, mem + 0x10);
        memcpy((void *)(uintptr_t)(mem + 0x10), r->talk, sizeof r->talk);
        Cpu saved = *c;
        c->x[0] = r->actor + NPC_TALK_ENTRY;
        c->x[1] = mem;
        guest_call(c, A_STR_ASSIGN);
        *c = saved;
    }
    if (!r->talk_said)
        LOG("[coop] road %s %08x: talk entry %s%s\n", r->name, r->id, r->talk, cur ? "" : " NOT set (no string there)");
    r->talk_said = true;
}

// The follower's pose and AS (as npc.inc npc_follow).
static void road_follow(Cpu *c, struct Road *r, const float p[3], const float rot[4], const char *as) {
    const float *am = (const float *)(uintptr_t)(r->actor + ACTOR_MTX);
    if (!r->following) {
        uint64_t body = enemy_body(r->actor);
        r->body = body;
        for (int k = 0; k < 3; k++) {
            r->shown[k] = am[3 + 4 * k];
            r->off[k] = body ? ((const float *)(uintptr_t)(body + 0x1a0))[k] - am[3 + 4 * k] : 0.0f;
        }
        // (test_roadnpc run 6: a copy's body can lie far from its matrix - it stayed where the copy was made, or was
        // found only later - and an offset taken then kept it there: with its own AI again (talk lock) the copy
        // jumped back to it, 40 m off, every frame. A far body is put under the matrix instead.)
        float o2 = r->off[0] * r->off[0] + r->off[1] * r->off[1] + r->off[2] * r->off[2];
        if (o2 > 4.0f) r->off[0] = 0, r->off[1] = ROAD_BODY_UP, r->off[2] = 0;
        r->body_ns = plat_now_ns();
        road_ai(r, false);
        r->following = true;
        r->playing[0] = 0;
        float dx = p[0] - r->shown[0], dz = p[2] - r->shown[2];
        LOG("[coop] road %s %08x follows the host (AI off; %.1f m apart; %s, offset %.2f %.2f %.2f%s)\n", r->name,
            r->id, sqrtf(dx * dx + dz * dz), body ? "body + matrix" : "matrix only", r->off[0], r->off[1], r->off[2],
            o2 > 4.0f ? " was far: set" : "");
    }
    if (!(LD8(r->actor + ENEMY_FLAGS) & ENEMY_SKIP_AI)) road_ai(r, false);
    if (r->body && !(in_guest(r->body) && LD64(r->body) == RIGID_BODY_VT)) r->body = 0;
    if (!r->body && plat_now_ns() - r->body_ns > 500000000ull) {  // (no body at the start: a fresh copy has none yet)
        r->body_ns = plat_now_ns();
        if ((r->body = enemy_body(r->actor)) != 0) {
            r->off[0] = 0, r->off[1] = ROAD_BODY_UP, r->off[2] = 0;
            r->rot[0] = 2.0f;  // (not "same": put at once)
            LOG("[coop] road %s %08x: its body found, moved with it\n", r->name, r->id);
        }
    }
    float d2 = 0;
    for (int k = 0; k < 3; k++) d2 += (p[k] - r->shown[k]) * (p[k] - r->shown[k]);
    float dq = fabsf(rot[0] * r->rot[0] + rot[1] * r->rot[1] + rot[2] * r->rot[2] + rot[3] * r->rot[3]);
    bool same = d2 < 0.0004f && dq > 0.9999f;
    for (int k = 0; k < 3; k++) r->shown[k] = d2 > 64.0f ? p[k] : r->shown[k] + (p[k] - r->shown[k]) * 0.3f;
    memcpy(r->rot, rot, sizeof r->rot);
    if (!same) npc_put(r->actor, r->body, r->shown, r->off, r->rot);
    // (test_roadnpc runs 1-4: the host's travellers report no AS - every slot reads empty on a native traveller, even
    // at 15 m, though the copy's read "Walk" - so the copy kept its first AS: walking in place, or "walking" at the
    // 8 m/s a runner moves.) No AS from the host: Wait / Walk / Run by the host's speed over the last 0.4 s.
    // SAVAGEWIND_COOP_ROADAS=0: off (the copy keeps its own AS).
    static int roadas_c = -1;
    uint64_t now = plat_now_ns();
    if (!r->spd_ns) memcpy(r->spd_p, p, 12), r->spd_ns = now;
    else if (now - r->spd_ns > 400000000ull) {
        float dx = p[0] - r->spd_p[0], dz = p[2] - r->spd_p[2];
        float v = sqrtf(dx * dx + dz * dz) / ((now - r->spd_ns) / 1e9f);
        r->speed = r->speed * 0.5f + v * 0.5f;
        memcpy(r->spd_p, p, 12), r->spd_ns = now;
    }
    char guess[8] = "";
    if (!as[0] && sw_on_c(ROADAS, &roadas_c)) {
        // (hysteresis: Wait under 0.3 m/s, Walk to 3.5 m/s, Run above; the band keeps the AS when near a limit)
        const char *was = r->playing;
        bool run = r->speed > (strcmp(was, "Run") ? 3.5f : 2.8f);
        bool wait = r->speed < (strcmp(was, "Wait") ? 0.3f : 0.6f);
        snprintf(guess, sizeof guess, "%s", run ? "Run" : wait ? "Wait" : "Walk");
        as = guess;
    }
    if (as[0]) {
        char cur[64];
        player_as_name(c, r->actor, cur, sizeof cur);
        bool changed = strcmp(r->playing, as) != 0;
        // (a new AS at once; the same one again at most once a second, in case the actor has no such AS)
        if (strcmp(cur, as) && (changed || now - r->as_ns > 1000000000ull)) {
            play_anim(c, r->actor, as, 0);
            r->as_ns = now;
            if (changed)
                LOG("[coop] road %s %08x plays %s (%s; was %s)\n", r->name, r->id, as,
                    guess[0] ? "by the host's speed" : "the host's", cur[0] ? cur : "-");
        }
        if (changed) snprintf(r->playing, sizeof r->playing, "%s", as);
    }
}

// Each frame (from enemies_frame, before the packet is built): returns how many entries it wrote to out.
// Guest: the id of the host's traveller of that name (0: it has none).
static uint32_t road_host_id(const char *want) {
    static CoopEnemyDamage rem[ROAD_LIST_MAX];
    static double heard[ROAD_LIST_MAX];
    int n = coop_net_remote_spawned(rem, heard, ROAD_LIST_MAX);
    for (int i = 0; i < n; i++) {
        char name[COOP_SPAWN_NAME_LEN];
        if (heard[i] < 3.0 && (rem[i].flags & COOP_ENEMY_LOADED) && coop_net_id_origin(rem[i].hash) == 0 &&
            coop_net_remote_spawn_name(rem[i].hash, name, sizeof name) && !strcmp(name, want))
            return rem[i].hash;
    }
    return 0;
}
static int road_frame(Cpu *c, uint64_t now, CoopEnemyDamage *out, int max) {
    static bool was_on;
    static uint64_t scan_ns, copy_ns;
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    bool placed = last_local.placed_since_ns && now - last_local.placed_since_ns > 3000000000ull;
    bool live = road_on() && npc_on() && spawned_on() && coop_net_on();
    bool ready = local_in_world() && placed;
    // (test_roadnpc run 3: a teleport resets `placed` for 3 s; the table was cleared then, the host's travellers got new
    // ids and the guest's copies of the old ids popped out and in again) Only switching off or a new area clears the
    // table; while not ready (a teleport, a load) the followers are not moved and nothing is sent, and the entries
    // whose actors went meanwhile are dropped by road_alive afterwards.
    if (!live || here != road_area) {
        if (was_on || road_count) {
            for (int k = 0; k < ROAD_MAX; k++) road_pub_actor[k] = 0;
            for (int i = 0; i < road_count; i++) {
                struct Road *r = &roads[i];
                // (our copies of the host's, still alive: own AI again, and removed when that is safe - not during a
                // load - as no traveller spawner of ours owns them)
                if (!r->native && r->actor && road_alive(r)) {
                    road_release(r, live ? "area changed" : "off");
                    if (ready && !r->adopted) despawn_now(c, r->actor, ACTOR_DELETE_REASON);
                }
            }
            road_count = 0;
        }
        road_area = here;
        was_on = false;
        if (!live) return 0;
    }
    if (!ready) {
        for (int k = 0; k < ROAD_MAX; k++) road_pub_actor[k] = 0;
        return 0;
    }
    was_on = true;
    const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
    bool host = coop_net_is_host();
    CoopState rs;
    double rage = 99;
    bool peer_here = coop_net_get_remote(&rs, &rage) && rage < 1.0 && (rs.flags & COOP_FLAG_IN_WORLD) &&
                     rs.area == here;
    float hd2 = 1e30f;
    if (peer_here) {
        float dx = rs.pos[0] - me[0], dy = rs.pos[1] - me[1], dz = rs.pos[2] - me[2];
        hd2 = dx * dx + dy * dy + dz * dz;
    }
    bool peer_near = peer_here && hd2 < ROAD_HOST_R * ROAD_HOST_R;
    bool host_near = !host && peer_near;
    // (2026-12-04, user split screen: player 2 talked to a copy - "[event] Npc_Road_003" - but evcalm_held covers only
    // the shared-cutscene hold, so 3 s into the talk the copy was "left" and followed the host again, 36 m away) Any
    // event of ours (a talk, a trade) counts.
    bool in_event = evcalm_held() || framepace_in_event();
    // drop dead entries
    for (int i = 0; i < road_count; i++)
        if (!road_alive(&roads[i])) {
            const struct Road *g = &roads[i];
            if (g->actor)
                LOG("[coop] road %s %08x gone (%s, %s, actor %llx, last %.1f m)\n", g->name, g->id,
                    g->native ? "ours" : "copy", g->following ? "following" : "own AI", (unsigned long long)g->actor,
                    g->dist);
            if (!g->native && g->id && sw_on_c(ROADNEAR, &roadnear_c))  // (ROADNEAR) not made again at once
                road_retry[road_retry_w++ % 32].id = g->id, road_retry[(road_retry_w - 1) % 32].ns = plat_now_ns() + 5000000000ull;
            road_drop(i--);
        }
    // ---- scan: our game's run-time travellers / donkeys
    if (now >= scan_ns) {
        // (guest with the host near: 4x as often, so a traveller our spawner makes again goes before it shows;
        // test_roadnpc run 1: ~1 new one every 2 s at the Dueling Peaks stable while the host was near)
        scan_ns = now + (host_near ? ROAD_SCAN_NS / 4 : ROAD_SCAN_NS);
        road_seen.n = 0;
        for (int i = 0; i < road_count; i++) {  // (our own far away: forgotten, a new id if it comes back)
            float p[3];
            if (roads[i].native && actor_dist(roads[i].actor, me, p) > ROAD_RADIUS + 20.0f) road_drop(i--);
        }
        walk_actors(c, road_name, road_seen_one, NULL);
        for (int s = 0; s < road_seen.n; s++) {
            uint64_t a = road_seen.s[s].a;
            int k = 0;
            while (k < road_count && roads[k].actor != a) k++;
            if (k < road_count) continue;  // (known: ours, or our copy of the host's)
            float p[3];
            float d = actor_dist(a, me, p);
            if (d > ROAD_RADIUS || actor_hash(c, a)) continue;  // (far, or placed in the map: each game its own)
            if (host_near) {
                // guest: the host is near, its travellers are shown; ours goes (not while our player is right at it
                // or in an event: about to talk / trading)
                if (in_event) continue;
                bool person = road_adopt_on() && !road_animal(road_seen.s[s].name);
                uint32_t id = person ? road_host_id(road_seen.s[s].name) : 0;
                if (person && !id) {  // (the host has no such traveller: ours stays, and the host is shown it)
                    if (!road_share_on()) continue;
                } else if (person) {  // (close to our player: own AI until it left)
                    int e = 0;
                    while (e < road_count && roads[e].id != id) e++;
                    if (e < road_count && d >= NPC_TALK_LEAVE_R && (roads[e].lock || roads[e].adopted)) {  // (our player is at the copy: that stays)
                        despawn_now(c, a, ACTOR_DELETE_REASON);
                        continue;
                    }
                    if (e == ROAD_MAX) continue;
                    if (e < road_count) despawn_now(c, roads[e].actor, ACTOR_DELETE_REASON);
                    else road_count++;
                    struct Road *r = &roads[e];
                    memset(r, 0, sizeof *r);
                    r->id = id, r->actor = a, r->unit = LD64(a + PROC_UNIT), r->unit_id = LD32(a + PROC_ID);
                    r->adopted = true, r->dist = d;
                    snprintf(r->name, sizeof r->name, "%s", road_seen.s[s].name);
                    LOG("[coop] road %s %08x: our own traveller now follows the host's (%.1f m from our player)\n", r->name, id, d);
                    continue;
                }
                if (!person) {
                    if (d < NPC_TALK_LEAVE_R) continue;
                    if (road_removed < 200 || road_removed % 20 == 0) LOG("[coop] road %s: ours (run-time, %.1f m from our player), the host is %.0f m away: removed (the "
                        "host's are shown; %llx)\n", road_seen.s[s].name, d, sqrtf(hd2), (unsigned long long)a);
                    despawn_now(c, a, ACTOR_DELETE_REASON);
                    road_removed++;
                    continue;
                }
            }
            if (road_count == ROAD_MAX) continue;
            struct Road *r = &roads[road_count++];
            memset(r, 0, sizeof *r);
            r->actor = a, r->unit = LD64(a + PROC_UNIT), r->unit_id = LD32(a + PROC_ID);
            r->native = true, r->dist = d;
            snprintf(r->name, sizeof r->name, "%s", road_seen.s[s].name);
            // (ROADRIDER, GitHub #31 2026-12-18: "the passing NPCs run super fast") The host's riders were copied to the
            // guest without their horse: a man moving at a horse's speed. Like a guest's rider, not sent: each game keeps
            // its own, on its horse. SAVAGEWIND_COOP_ROADRIDER=0: the host sends them again.
            static int rider_c = -1;
            bool send_rider = !road_rider(r->name) || !sw_on_c(ROADRIDER, &rider_c);
            r->id = (host && send_rider) || (road_share_on() && !road_animal(r->name) && !road_rider(r->name)) ? rt_new_id() : 0;  // (0: never sent)
            LOG("[coop] road %s attached as %08x (%.1f m, ours)\n", r->name, r->id, d);
        }
        // guest: our own ones already tracked when the host came near go too
        if (host_near)
            for (int i = 0; i < road_count; i++) {
                struct Road *r = &roads[i];
                float p[3];
                if (!r->native) continue;
                float d = actor_dist(r->actor, me, p);
                if (in_event || d < NPC_TALK_LEAVE_R) continue;
                if (road_adopt_on() && !road_animal(r->name)) {  // (the next scan lets it follow the host's)
                    uint32_t id = road_host_id(r->name);
                    if (road_share_on() && !id) continue;  // (the host has none: ours is shown there)
                    int e = 0;
                    while (e < road_count && roads[e].id != id) e++;
                    if (id && e == road_count && sw_on_c(ROADSEAM, &roadseam_c)) {
                        // (at once, not at the next scan: a copy was made meanwhile, two of them for a moment)
                        if (r->following) road_release(r, "it follows the host's now");
                        r->id = id, r->native = false, r->adopted = true, r->dist = d;
                        LOG("[coop] road %s %08x: our own traveller now follows the host's (%.1f m from our player)\n",
                            r->name, id, d);
                        continue;
                    }
                    road_drop(i--);
                    continue;
                }
                if (road_removed < 20 || road_removed % 20 == 0) LOG("[coop] road %s: ours (run-time, %.1f m from our player), the host is %.0f m away: removed (the "
                    "host's are shown)\n", r->name, d, sqrtf(hd2));
                despawn_now(c, r->actor, ACTOR_DELETE_REASON);
                road_removed++;
                road_drop(i--);
            }
    }
    // ---- copies of the host's (ROADSHARE, host: of a guest's) (create / remove twice a second, follow every frame)
    if (!host || road_share_on()) {
        if (now >= copy_ns) {
            copy_ns = now + 500000000ull;
            static CoopEnemyDamage rem[ROAD_LIST_MAX];
            static double heard[ROAD_LIST_MAX];
            int n = peer_here ? coop_net_remote_spawned(rem, heard, ROAD_LIST_MAX) : 0;
            // our copies the host stopped reporting, or far away: removed
            for (int i = 0; i < road_count; i++) {
                struct Road *r = &roads[i];
                if (r->native) continue;
                uint32_t fl = 0;
                double fage = 99;
                bool there = peer_here && coop_net_remote_enemy_flags(r->id, &fl, &fage) && fage < 3.0 &&
                             (fl & COOP_ENEMY_LOADED) && (fl & COOP_ENEMY_SPAWNED);
                float q[3];
                bool far = actor_dist(r->actor, me, q) > road_near(r->name) + (road_animal(r->name) ? 15.0f : 40.0f);
                if (there && !far) continue;
                if (r->lock && there) continue;  // (our player is talking to it: left alone until done)
                LOG("[coop] road %s %08x: copy removed (%s)\n", r->name, r->id,
                    there ? "far away" : "the host no longer has it");
                road_release(r, "removed");
                if (!r->adopted) despawn_now(c, r->actor, ACTOR_DELETE_REASON);
                road_drop(i--);
            }
            for (int i = 0; i < n && peer_near; i++) {
                const CoopEnemyDamage *e = &rem[i];
                if (heard[i] >= 3.0 || !(e->flags & COOP_ENEMY_LOADED) || (coop_net_id_origin(e->hash) == 0) == host) continue;
                char name[COOP_SPAWN_NAME_LEN];
                if (!coop_net_remote_spawn_name(e->hash, name, sizeof name) || !road_name(name)) continue;
                int k = 0;  // (host: none next to our own of that name either: the guest's will follow ours)
                while (k < road_count && roads[k].id != e->hash && !(host && roads[k].native && !strcmp(roads[k].name, name))) k++;
                if (k < road_count) continue;  // (copy exists)
                bool wait = false;
                for (int t = 0; t < 32 && !wait; t++) wait = road_retry[t].id == e->hash && now < road_retry[t].ns;
                if (wait || road_count == ROAD_MAX) continue;
                float p[3], rot[4];
                double age = 99;
                uint32_t fl = 0;
                double fage = 99;
                if (!coop_net_remote_enemy_pos(e->hash, p, rot, &age, NULL, 0) || age >= ROAD_MAX_AGE ||
                    !coop_net_remote_enemy_flags(e->hash, &fl, &fage) || !(fl & COOP_ENEMY_MTXPOS)) {
                    static uint64_t why_ns;
                    if (now - why_ns > 5000000000ull) {
                        why_ns = now;
                        LOG("[coop] road %s %08x: no copy yet (position %.1f s old, flags %x)\n", name, e->hash, age, fl);
                    }
                    continue;
                }
                float dx = p[0] - me[0], dy = p[1] - me[1], dz = p[2] - me[2];
                if (dx * dx + dy * dy + dz * dz > road_near(name) * road_near(name)) continue;
                uint64_t a = spawn_now(c, name, p);
                if (!a) {
                    road_retry[road_retry_w % 32].id = e->hash, road_retry[road_retry_w++ % 32].ns = now + 5000000000ull;
                    LOG("[coop] road %s %08x: the game did not create a copy\n", name, e->hash);
                    continue;
                }
                struct Road *r = &roads[road_count++];
                memset(r, 0, sizeof *r);
                r->id = e->hash, r->actor = a, r->unit = LD64(a + PROC_UNIT), r->unit_id = LD32(a + PROC_ID);
                snprintf(r->name, sizeof r->name, "%s", name);
                road_copies++;
                LOG("[coop] road %s %08x: copy of the host's created at %.1f %.1f %.1f\n", name, e->hash, p[0], p[1],
                    p[2]);
            }
        }
        int pub = 0;
        for (int i = 0; i < road_count; i++) {
            struct Road *r = &roads[i];
            uint32_t tfl = 0;
            double tage = 99;
            // (the other player talks to this traveller, and ours is not in an event)
            bool ptalk = road_hold_on() && !in_event && peer_here && r->id && !road_animal(r->name) &&
                         coop_net_remote_enemy_flags(r->id, &tfl, &tage) && tage < 1.0 && (tfl & COOP_ENEMY_LOOK);
            if (r->native) {  // ours: stands where the other player's copy is being talked to
                float tp[3], trot[4];
                double ta = 99;
                if (ptalk && coop_net_remote_enemy_pos(r->id, tp, trot, &ta, NULL, 0) && ta < ROAD_MAX_AGE) {
                    float tl = trot[0] * trot[0] + trot[1] * trot[1] + trot[2] * trot[2] + trot[3] * trot[3];
                    if (tl > 0.8f && tl < 1.2f) {
                        road_follow(c, r, tp, trot, "");
                        if (pub < ROAD_MAX) {
                            road_pub_actor[pub] = 0;
                            road_pub_body[pub] = r->body;
                            memcpy(road_pub_pos[pub], r->shown, 12), memcpy(road_pub_off[pub], r->off, 12);
                            memcpy(road_pub_rot[pub], r->rot, 16);
                            road_pub_actor[pub++] = r->actor;
                        }
                        continue;
                    }
                }
                if (r->following) road_release(r, "the other player's talk ended");
                continue;
            }
            float q[3];
            r->dist = actor_dist(r->actor, me, q);
            // (probe_roadtalk 5: the fresh traveller walks its own way, left the 5 m ring, was snapped back to the
            // host's and replaced again - several swaps in a row looked like teleports; it is now kept while our
            // player is within ROAD_FRESH_LEAVE_R)
            // (user split screen 2: player 2 pressed A on the follower, the talk began, "in an event" swapped it at
            // once and the talk lost its NPC) The swap happens on the way in, at ROAD_FRESH_R, before talk range.
            float leave = road_fresh_on() ? (r->lock ? ROAD_FRESH_LEAVE_R : ROAD_FRESH_R)
                                          : (r->lock ? NPC_TALK_LEAVE_R : NPC_TALK_R);
            bool lock = in_event || r->dist < leave;
            // (run 6: the lock went on and off every frame; it now ends only after our player is away for 1.5 s)
            if (r->lock && !lock) {
                if (!r->far_ns) r->far_ns = now;
                if (now - r->far_ns < 1500000000ull) lock = true;
            } else r->far_ns = 0;
            if (ptalk) lock = false;  // (stands still with the owner's while the other player talks)
            float op[3], orot[4], cp[3];
            double oage = 99;
            if (lock && road_hold_on() && !in_event && !road_animal(r->name) &&
                coop_net_remote_enemy_pos(r->id, op, orot, &oage, NULL, 0) && oage < ROAD_MAX_AGE) {
                actor_dist(r->actor, me, cp);
                float ox = op[0] - cp[0], oz = op[2] - cp[2];
                float od = sqrtf(ox * ox + oz * oz);
                bool too_far = sw_on_c(ROADSEAM, &roadseam_c) && (r->seam || od > ROAD_BACK_MAX);  // (never across the view)
                if (od > ROAD_DRIFT && !too_far && r->dist > 4.0f && now >= r->sync_next_ns) {
                    r->sync_ns = now + 700000000ull, r->sync_next_ns = now + 4000000000ull;
                    LOG("[coop] road %s %08x: %.1f m from the owner's: brought back\n", r->name, r->id, od);
                }
                if (now < r->sync_ns) lock = false;
            }
            if (lock != r->lock)
                LOG("[coop] road %s %08x: %s\n", r->name, r->id,
                    lock ? "our player is close / in an event: its own AI" : "our player left: follows the host again");
            r->lock = lock;
            float p[3], rot[4];
            double age = 99;
            char as[32] = "";
            bool fresh = coop_net_remote_enemy_pos(r->id, p, rot, &age, as, sizeof as) && age < ROAD_MAX_AGE;
            if (as[0] == '@') {  // (the host's traveller's talk entry, not an animation)
                if (road_talk_ok(as + 1) && strcmp(r->talk, as + 1)) {
                    snprintf(r->talk, sizeof r->talk, "%s", as + 1);
                    r->talk_said = false;
                }
                as[0] = 0;
            }
            if (!in_event) road_talk_set(c, r);
            float ql = rot[0] * rot[0] + rot[1] * rot[1] + rot[2] * rot[2] + rot[3] * rot[3];
            if (lock || !fresh || !(ql > 0.8f && ql < 1.2f)) {
                if (r->adopted && lock && road_alive(r)) {
                    const float *am = (const float *)(uintptr_t)(r->actor + ACTOR_MTX);
                    if (r->following) {
                        for (int k = 0; k < 3; k++) r->rel[k] = am[3 + 4 * k];
                        r->rel_ns = now;
                    } else if (r->rel_ns && now - r->rel_ns < 3000000000ull && !in_event) {
                        float jx = am[3] - r->rel[0], jz = am[11] - r->rel[2];
                        uint64_t a2 = jx * jx + jz * jz > 144.0f ? spawn_now(c, r->name, r->rel) : 0;
                        if (a2) {
                            LOG("[coop] road %s %08x: jumped %.1f m with its own AI: replaced by a fresh one\n", r->name,
                                r->id, sqrtf(jx * jx + jz * jz));
                            despawn_now(c, r->actor, ACTOR_DELETE_REASON);
                            r->actor = a2, r->unit = LD64(a2 + PROC_UNIT), r->unit_id = LD32(a2 + PROC_ID);
                            r->body = 0, r->following = r->adopted = false, r->playing[0] = 0, r->talk_said = false;
                            road_talk_set(c, r);
                            continue;
                        }
                    }
                }
                if (!r->adopted && r->following && lock && !in_event && road_fresh_on() && road_alive(r)) {
                    // (2026-12-04, probe_roadtalk: with its own AI again a follower jumped 70-80 m - its AI / physics
                    // state still held where it was made, as npc_put only writes fields - so talking to it failed;
                    // the game's RigidBody setTransform on its body crashed, run 2.) Our player comes to talk: the
                    // follower is replaced by a fresh traveller made where it stands, with its own AI from the start.
                    // It follows the host again (and is replaced again) once our player has left.
                    // SAVAGEWIND_COOP_ROADFRESH=0: the old way (the follower's own AI).
                    const float *am = (const float *)(uintptr_t)(r->actor + ACTOR_MTX);
                    float sp[3] = {am[3], am[7], am[11]};
                    uint64_t a2 = spawn_now(c, r->name, sp);
                    if (a2) {
                        despawn_now(c, r->actor, ACTOR_DELETE_REASON);
                        r->actor = a2, r->unit = LD64(a2 + PROC_UNIT), r->unit_id = LD32(a2 + PROC_ID);
                        r->body = 0, r->following = false, r->playing[0] = 0;
                        r->talk_said = false;
                        road_talk_set(c, r);
                        LOG("[coop] road %s %08x: replaced by a fresh one with its own AI at %.1f %.1f %.1f (our "
                            "player is close)\n", r->name, r->id, sp[0], sp[1], sp[2]);
                        continue;
                    }
                }
                if (r->following) road_release(r, lock ? "our player is close / in an event" : "no fresh position");
                continue;
            }
            bool seam = !r->following && !ptalk && now >= r->sync_ns && road_seam(r->actor, p);
            if (seam != r->seam) {
                float sx = p[0] - q[0], sz = p[2] - q[2];
                LOG("[coop] road %s %08x: %s (%.1f m between them, %.1f m from our player)\n", r->name, r->id,
                    seam ? "on our screen: keeps its own way for now" : "off our screen: moves to the other game's place",
                    sqrtf(sx * sx + sz * sz), r->dist);
                r->seam = seam;
            }
            if (seam) continue;
            road_follow(c, r, p, rot, as);
            if (r->following && pub < ROAD_MAX) {
                road_pub_actor[pub] = 0;  // (invalid while rewritten)
                road_pub_body[pub] = r->body;
                memcpy(road_pub_pos[pub], r->shown, 12), memcpy(road_pub_off[pub], r->off, 12);
                memcpy(road_pub_rot[pub], r->rot, 16);
                road_pub_actor[pub++] = r->actor;
            }
        }
        for (int k = pub; k < ROAD_MAX; k++) road_pub_actor[k] = 0;
    }
    // ---- packet entries for our travellers, nearest to the other player first
    int m = 0;
    uint64_t talk_actor = 0;  // (ROADHOLD) the traveller our player talks to
    if (road_hold_on() && in_event) {
        float best = ROAD_TALK_R, q[3];
        struct Road *t = NULL;
        for (int i = 0; i < road_count; i++) {
            float d = road_animal(roads[i].name) ? 1e9f : actor_dist(roads[i].actor, me, q);
            if (d < best) best = d, t = &roads[i];
        }
        if (t) talk_actor = t->actor;
        // a copy: the owner's game gets its place (no SPAWNED flag: it is the owner's traveller, not a new one)
        if (t && !t->native && t->id && peer_here && m < max) {
            CoopEnemyDamage *o = &out[m++];
            *o = (CoopEnemyDamage){.hash = t->id, .flags = COOP_ENEMY_LOADED | COOP_ENEMY_POS | COOP_ENEMY_MTXPOS |
                                                           COOP_ENEMY_LOOK};
            const float *mt = (const float *)(uintptr_t)(t->actor + ACTOR_MTX);
            o->pos[0] = mt[3], o->pos[1] = mt[7], o->pos[2] = mt[11];
            mtx_quat(mt, o->rot);
        }
        static uint64_t said;
        if (talk_actor && said != talk_actor)
            LOG("[coop] road %s %08x: our player talks to it (%.1f m, %s)\n", t->name, t->id, best,
                t->native ? "ours" : "copy");
        said = talk_actor;
    }
    if (host || (peer_near && road_share_on())) {
        int order[ROAD_MAX], no = 0;
        float key[ROAD_MAX];
        for (int i = 0; i < road_count; i++) {
            struct Road *r = &roads[i];
            if (!r->native || !r->actor || !r->id) continue;
            float q[3];
            r->dist = actor_dist(r->actor, me, q);
            key[i] = peer_here ? actor_dist(r->actor, rs.pos, q) : r->dist;
            int k = no++;
            while (k > 0 && key[order[k - 1]] > key[i]) order[k] = order[k - 1], k--;
            order[k] = i;
        }
        for (int j = 0; j < no && m < max; j++) {
            struct Road *r = &roads[order[j]];
            if (r->dist > ROAD_RADIUS) continue;
            CoopEnemyDamage *o = &out[m++];
            *o = (CoopEnemyDamage){.hash = r->id, .flags = COOP_ENEMY_SPAWNED | COOP_ENEMY_LOADED |
                                                           COOP_ENEMY_POS | COOP_ENEMY_MTXPOS};
            if (r->actor == talk_actor) o->flags |= COOP_ENEMY_LOOK;
            const float *mt = (const float *)(uintptr_t)(r->actor + ACTOR_MTX);
            o->pos[0] = mt[3], o->pos[1] = mt[7], o->pos[2] = mt[11];
            mtx_quat(mt, o->rot);
            const char *talk = road_talk_on() && !road_animal(r->name) ? road_talk_get(r->actor) : NULL;
            if (talk && road_talk_ok(talk)) snprintf(o->as, sizeof o->as, "@%s", talk);
            else player_as_name(c, r->actor, o->as, sizeof o->as);
        }
    }
    if (roadlog_on() || road_report) {
        static uint64_t log_ns;
        if (road_report || now - log_ns > 1000000000ull) {
            log_ns = now;
            if (road_report == 2) {  // `coop road near` (dev): every actor within 40 m, any name
                road_seen.n = 0;
                walk_actors(c, NULL, road_seen_one, NULL);
                for (int s = 0; s < road_seen.n; s++) {
                    float p[3];
                    float d = actor_dist(road_seen.s[s].a, me, p);
                    if (d < 40.0f)
                        LOG("[coop] roadnear %s at %.1f m, hash %08x (%llx)\n", road_seen.s[s].name, d,
                            actor_hash(c, road_seen.s[s].a), (unsigned long long)road_seen.s[s].a);
                }
            } else if (road_report) {  // (2026-12-04, donkeys: every traveller / donkey actor our game has, tracked or not)
                road_seen.n = 0;
                walk_actors(c, road_name, road_seen_one, NULL);
                for (int s = 0; s < road_seen.n; s++) {
                    float p[3];
                    LOG("[coop] roadseen %s at %.1f m, hash %08x (%llx)\n", road_seen.s[s].name,
                        actor_dist(road_seen.s[s].a, me, p), actor_hash(c, road_seen.s[s].a),
                        (unsigned long long)road_seen.s[s].a);
                }
            }
            for (int i = 0; i < road_count; i++) {
                struct Road *r = &roads[i];
                const float *mt = (const float *)(uintptr_t)(r->actor + ACTOR_MTX);
                char cur[64];
                player_as_name(c, r->actor, cur, sizeof cur);
                LOG("[coop] roadpos %08x %s at %.2f %.2f %.2f as %s %s%s dist %.1f spd %.1f (%llx)\n", r->id, r->name, mt[3], mt[7],
                    mt[11], cur[0] ? cur : "-", r->native ? "ours" : r->following ? "follows" : "own-ai",
                    r->lock ? " (close)" : "", r->dist, r->speed, (unsigned long long)r->actor);
            }
            LOG("[coop] road: %d tracked, %s, host %s%.0f m, removed %u, copies made %u\n", road_count,
                host ? "host" : "guest", peer_here ? "" : "away ", peer_here ? sqrtf(hd2) : 0.0f, road_removed,
                road_copies);
            road_report = 0;
        }
    }
    return m;
}
