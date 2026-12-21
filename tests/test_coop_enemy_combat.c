// Unit tests for systemic enemy/boss combat ownership stability, multi-layer AS/STUCKWAKE/COMBATSTALL recovery,
// and boss internal sub-actor filtering (runtime/coop/enemies.inc + runtime/coop/enemies_frame.inc).
//
// Build & run:
//   clang -O1 -Wall -Wno-unused-function -Iruntime tests/test_coop_enemy_combat.c -o test_coop_enemy_combat.exe
//   ./test_coop_enemy_combat.exe

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "coop_net.h"

#define LOG(...) (0 ? printf(__VA_ARGS__) : 0)
#define PROC_ID 0x60
#define PROC_UNIT 0x68
#define PROC_STATE 100
#define UNIT_ID 0x40
#define UNIT_ACTOR 0x48
#define ACTOR_MTX 0x398
#define ACTOR_MTX2 0x3d0
#define ACTOR_AS 0x560
#define ACTOR_DELETE_REASON 0
#define RIGID_BODY_VT 0x7001b87b20ull
#define A_SAFESTRING_VT_SLOT ((uint64_t)(uintptr_t)&fake_safestring_vt_slot)

typedef struct { uint64_t x[31]; } Cpu;
typedef void (*GuestFn)(Cpu *);
typedef void (*HostFn)(Cpu *);

static uint8_t fake_mem[262144];
static size_t fake_bump = 0x100;
static uint64_t fake_pinfo_slot;
static uint64_t fake_safestring_vt_slot;

static bool in_guest(uint64_t a) {
    return (a >= (uint64_t)(uintptr_t)fake_mem && a < (uint64_t)(uintptr_t)(fake_mem + sizeof fake_mem)) ||
           a == (uint64_t)(uintptr_t)&fake_pinfo_slot ||
           a == (uint64_t)(uintptr_t)&fake_safestring_vt_slot;
}
static uint64_t fake_alloc(size_t n) {
    n = (n + 15u) & ~(size_t)15u;
    assert(fake_bump + n <= sizeof fake_mem);
    uint64_t p = (uint64_t)(uintptr_t)(fake_mem + fake_bump);
    memset(fake_mem + fake_bump, 0, n);
    fake_bump += n;
    return p;
}
static void *hle_alloc(size_t n) { return (void *)(uintptr_t)fake_alloc(n); }

static uint8_t LD8(uint64_t a) { assert(in_guest(a)); return *(const uint8_t *)(uintptr_t)a; }
static void ST8(uint64_t a, uint8_t v) { assert(in_guest(a)); *(uint8_t *)(uintptr_t)a = v; }
static uint16_t LD16(uint64_t a) { assert(in_guest(a)); uint16_t v; memcpy(&v, (const void *)(uintptr_t)a, 2); return v; }
static void ST16(uint64_t a, uint16_t v) { assert(in_guest(a)); memcpy((void *)(uintptr_t)a, &v, 2); }
static uint32_t LD32(uint64_t a) { assert(in_guest(a)); uint32_t v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static void ST32(uint64_t a, uint32_t v) { assert(in_guest(a)); memcpy((void *)(uintptr_t)a, &v, 4); }
static uint64_t LD64(uint64_t a) { assert(in_guest(a)); uint64_t v; memcpy(&v, (const void *)(uintptr_t)a, 8); return v; }
static void ST64(uint64_t a, uint64_t v) { assert(in_guest(a)); memcpy((void *)(uintptr_t)a, &v, 8); }
static float LDF32(uint64_t a) { assert(in_guest(a)); float v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static void STF32(uint64_t a, float v) { assert(in_guest(a)); memcpy((void *)(uintptr_t)a, &v, 4); }

static uint64_t fake_now_ns = 100000000000ull;
static uint64_t plat_now_ns(void) { return fake_now_ns; }

static bool env_on(const char *name, int *cache);
static bool look_on(const char *name) { (void)name; return true; }
static struct { int coop_enemyhp; } g_settings;

// Synthetic peer, AS layers, and call counters
static bool fake_is_host = true;
static bool fake_remote_ok = true;
static double fake_remote_age = 0.05;
static CoopState fake_remote_state;
static uint32_t fake_remote_enemy_fl = COOP_ENEMY_LOADED;
static double fake_remote_enemy_fl_age = 0.05;
static bool fake_remote_pos_ok = true;
static float fake_remote_pos[3] = {10.0f, 0.0f, 0.0f};
static float fake_remote_rot[4] = {0.0f, 0.0f, 0.0f, 1.0f};
static double fake_remote_pos_age = 0.05;
static char fake_remote_as[32] = "Wait";

static char fake_layer_as[2][3][64];  // [slot][layer]
static int stop_calls[2][3];
static int play_calls[2];
static char last_played[2][64];
static int target_player_calls = 0;

static uint64_t fake_stasis_actor = 0;
static bool fake_erag_sending = false;
static bool fake_in_world = true;
static char fake_area_name[96] = "MainField";

static uint64_t player_info_ptr(void) { return fake_pinfo_slot; }
static bool local_in_world(void) { return fake_in_world; }
static uint32_t local_area(char *out, size_t cap) {
    if (out && cap) snprintf(out, cap, "%s", fake_area_name);
    return 1u;
}
static bool spawn_hold(void) { return false; }
static bool reload_guard(void) { return false; }
static uint64_t spawn_now(Cpu *c, const char *n, const float p[3]) { (void)c, (void)n, (void)p; return 0; }
static bool despawn_now(Cpu *c, uint64_t a, int r) { (void)c, (void)a, (void)r; return false; }
static void guest_call(Cpu *c, uint64_t fn) {
    (void)c;
    if (fn == 0x7000bcc230ull) target_player_calls++;  // A_ENEMY_TARGET_PLAYER
}
static bool guest_hook_replace(uint64_t a, GuestFn f, GuestFn *o) { (void)a, (void)f; if (o) *o = NULL; return true; }

static void player_as_name(Cpu *c, uint64_t a, char *out, size_t cap) {
    (void)c, (void)a;
    snprintf(out, cap, "%s", fake_layer_as[0][0]);
}
static void as_name_layer(Cpu *c, uint64_t a, int slot, int layer, char *out, size_t cap) {
    (void)c, (void)a;
    if (slot >= 0 && slot < 2 && layer >= 0 && layer < 3)
        snprintf(out, cap, "%s", fake_layer_as[slot][layer]);
    else if (out && cap)
        out[0] = 0;
}
static void as_name_slot(Cpu *c, uint64_t a, int slot, char *out, size_t cap) {
    as_name_layer(c, a, slot, 0, out, cap);
}
static void play_anim(Cpu *c, uint64_t a, const char *name, int slot) {
    (void)c, (void)a;
    if (slot >= 0 && slot < 2) {
        snprintf(fake_layer_as[slot][0], sizeof fake_layer_as[slot][0], "%s", name);
        snprintf(last_played[slot], sizeof last_played[slot], "%s", name);
        play_calls[slot]++;
    }
}
static void stop_anim_l(Cpu *c, uint64_t a, int slot, int layer) {
    (void)c, (void)a;
    if (slot >= 0 && slot < 2 && layer >= 0 && layer < 3) {
        fake_layer_as[slot][layer][0] = 0;
        stop_calls[slot][layer]++;
    }
}
static void stop_anim(Cpu *c, uint64_t a, int slot) { stop_anim_l(c, a, slot, 0); }
static uint64_t as_layer_rec(uint64_t a, int l, int s) { (void)a, (void)l, (void)s; return 0; }
static const char *as_layer_name(uint64_t r) { (void)r; return ""; }
static void as_list(Cpu *c, uint64_t a, char *out, size_t cap) { (void)c, (void)a; if (out && cap) out[0] = 0; }
static bool stasisfoe_controls_actor(uint64_t a) { return a && a == fake_stasis_actor; }
static GuestFn stasisfoe_ai_orig;
static bool wbind_dev(void) { return false; }
static int wbind_mode(void) { return 0; }
static void wbind_job_note(uint64_t a, int k) { (void)a, (void)k; }
static void wbind5_place(Cpu *c, uint64_t a) { (void)c, (void)a; }
static bool evanim_job(Cpu *c, int i, uint64_t a) { (void)c, (void)i, (void)a; return false; }
static bool beam_guardian_aiming(uint32_t h) { (void)h; return false; }
static bool erag_on(void) { return true; }
static bool eragdie_on(void) { return false; }
static bool erag_thrown(uint32_t h) { (void)h; return false; }
static bool erag_sending(uint32_t h) { (void)h; return fake_erag_sending; }
static bool hostsave_on(void) { return false; }
static void sk_clear(const char *why) { (void)why; }
static int gdt_get_bool(const char *name) { (void)name; return 0; }
static bool npc_thawed(uint64_t a) { (void)a; return false; }
static void npc_reapply(uint64_t a) { (void)a; }
static uint64_t ew_weapon(uint64_t a, int k, char *name, size_t cap) {
    (void)a, (void)k;
    if (name && cap) name[0] = 0;
    return 0;
}
struct Enemy;
static void stal_head_settle(Cpu *c, struct Enemy *e, const char *why) { (void)c, (void)e, (void)why; }
static void enemy_death_share(Cpu *c, struct Enemy *e) { (void)c, (void)e; }
static bool extraenemies_on(void) { return false; }
static int extraenemies_mult(void) { return 1; }
static void elemfoe_apply_hit(Cpu *c, uint64_t a, uint32_t k) { (void)c, (void)a, (void)k; }
static void yiga_rearm(uint64_t a) { (void)a; }
static float castle_enemy_radius(const char *name, float def) { (void)name; return def; }
static bool avatar_alive(void) { return false; }
static bool code_matches(void) { return true; }
bool coop_menu_on(void) { return false; }
static HostFn dispatch_lookup(uint64_t addr) { (void)addr; return NULL; }
static void hle_override(uint64_t addr, HostFn fn, const char *name) { (void)addr, (void)fn, (void)name; }
static void astree_hooks_init(void) {}
static void lightning_hooks_init(void) {}
static void elemarrow_hooks_init(void) {}
static void treelink_hooks_init(void) {}
static struct { uint64_t actor; } avatar;
typedef struct RemoteAv {
    uint64_t actor;
    int pid;
    bool fresh;
    CoopState rs;
    bool partner;
} RemoteAv;
static RemoteAv rav[COOP_MAX_PLAYERS];
static int rav_n = 0;

// Non-static stubs matching coop_net.h declarations
bool coop_net_on(void) { return true; }
bool coop_net_is_host(void) { return fake_is_host; }
int coop_net_partner_id(void) { return 1; }
uint32_t coop_net_id_tag(void) { return 0x04000000u; }
uint32_t coop_net_players(double max_age) { (void)max_age; return 0x3u; }
uint32_t coop_net_world_players(double max_age) { (void)max_age; return 0x3u; }
void coop_net_view(int pid) { (void)pid; }
bool coop_net_get_remote(CoopState *out, double *age) {
    if (!fake_remote_ok) return false;
    *out = fake_remote_state;
    if (age) *age = fake_remote_age;
    return true;
}
bool coop_net_remote_enemy_flags(uint32_t hash, uint32_t *flags, double *age) {
    (void)hash;
    if (flags) *flags = fake_remote_enemy_fl;
    if (age) *age = fake_remote_enemy_fl_age;
    return true;
}
bool coop_net_enemy_flags_of(int pid, uint32_t hash, uint32_t *flags, double *age) {
    (void)pid;
    return coop_net_remote_enemy_flags(hash, flags, age);
}
bool coop_net_remote_enemy_pos(uint32_t hash, float pos[3], float rot[4], double *age, char *as, size_t as_cap) {
    (void)hash;
    if (!fake_remote_pos_ok) return false;
    if (pos) memcpy(pos, fake_remote_pos, 12);
    if (rot) memcpy(rot, fake_remote_rot, 16);
    if (age) *age = fake_remote_pos_age;
    if (as && as_cap) snprintf(as, as_cap, "%s", fake_remote_as);
    return true;
}
void coop_net_set_enemy_hp(int per) { (void)per; }
int coop_net_enemy_hp(void) { return 0; }
bool coop_net_send_event(uint16_t type, const void *data, int len) { (void)type, (void)data, (void)len; return true; }
uint32_t coop_net_remote_damage(uint32_t hash) { (void)hash; return 0; }
bool coop_net_enemy_pos_of(int pid, uint32_t hash, float pos[3], float rot[4], double *age) {
    (void)pid;
    return coop_net_remote_enemy_pos(hash, pos, rot, age, NULL, 0);
}

#include "coop/enemies.inc"

static uint64_t make_actor(const char *name, float x, float y, float z, int32_t life, bool with_body) {
    uint64_t a = fake_alloc(0x900);
    uint64_t u = fake_alloc(0x80);
    uint64_t rcv = fake_alloc(0x100);
    ST32(a + PROC_ID, 42);
    ST64(a + PROC_UNIT, u);
    ST8(a + PROC_STATE, 1);
    ST32(u + UNIT_ID, 42);
    ST64(u + UNIT_ACTOR, a);
    snprintf((char *)(uintptr_t)(a + 0x1c), 64, "%s", name);
    ST32(a + ENEMY_LIFE, (uint32_t)life);
    ST64(a + ENEMY_RECEIVER, rcv);
    STF32(a + ACTOR_MTX + 0x00, 1.0f);
    STF32(a + ACTOR_MTX + 0x0c, x);
    STF32(a + ACTOR_MTX + 0x14, 1.0f);
    STF32(a + ACTOR_MTX + 0x1c, y);
    STF32(a + ACTOR_MTX + 0x28, 1.0f);
    STF32(a + ACTOR_MTX + 0x2c, z);
    if (with_body) {
        uint64_t phys = fake_alloc(0x960);
        uint64_t body = fake_alloc(0x300);
        ST64(a + 0x198, phys);
        ST64(phys + 0x920, body);
        ST64(body, RIGID_BODY_VT);
        STF32(body + 0x1a0, x);
        STF32(body + 0x1a4, y);
        STF32(body + 0x1a8, z);
        STF32(body + 0x1dc, 1.0f);
    }
    return a;
}

static void reset_env(void) {
    memset(fake_mem, 0, sizeof fake_mem);
    fake_bump = 0x100;
    fake_pinfo_slot = fake_alloc(0x100);
    fake_safestring_vt_slot = fake_alloc(0x40);
    STF32(fake_pinfo_slot + 0x88, 0.0f);
    STF32(fake_pinfo_slot + 0x8c, 0.0f);
    STF32(fake_pinfo_slot + 0x90, 0.0f);

    fake_now_ns = 100000000000ull;
    fake_is_host = true;
    fake_remote_ok = true;
    fake_remote_age = 0.05;
    memset(&fake_remote_state, 0, sizeof fake_remote_state);
    fake_remote_state.flags = COOP_FLAG_IN_WORLD;
    fake_remote_enemy_fl = COOP_ENEMY_LOADED;
    fake_remote_enemy_fl_age = 0.05;
    fake_remote_pos_ok = true;
    fake_remote_pos[0] = 5.0f; fake_remote_pos[1] = 0.0f; fake_remote_pos[2] = 0.0f;
    fake_remote_rot[0] = 0.0f; fake_remote_rot[1] = 0.0f; fake_remote_rot[2] = 0.0f; fake_remote_rot[3] = 1.0f;
    fake_remote_pos_age = 0.05;
    snprintf(fake_remote_as, sizeof fake_remote_as, "Wait");
    memset(fake_layer_as, 0, sizeof fake_layer_as);
    memset(stop_calls, 0, sizeof stop_calls);
    memset(play_calls, 0, sizeof play_calls);
    memset(last_played, 0, sizeof last_played);
    target_player_calls = 0;
    fake_stasis_actor = 0;
    fake_erag_sending = false;
    enemy_count = 0;
    memset(enemies, 0, sizeof enemies);
}

// C1: Multi-layer AS detection and expanded battle/committed action recognition across bosses & layer-1 movers.
static void test_c1_layer1_as_and_battle_tables(void) {
    reset_env();
    Cpu cpu = {0};

    assert(battle_as("Move_Normal_Gear3"));
    assert(battle_as("Move_Normal_Gear4"));
    assert(!battle_as("Move_Normal_Gear1"));
    assert(!battle_as("Move_Normal_Gear2"));
    assert(battle_as("BattleTurn"));
    assert(battle_as("QuickTurn"));
    assert(battle_as("Howl"));
    assert(battle_as("FireBreathLoop"));
    assert(battle_as("StunLoop"));
    assert(battle_as("HipDrop"));
    assert(battle_as("Appear"));
    assert(battle_as("Disappear"));
    assert(!battle_as("UnderGroundAppear"));
    assert(!battle_as("Wait"));

    assert(committed_as("AttackSwordNear1"));
    assert(committed_as("BattleTurn"));
    assert(committed_as("QuickTurn"));
    assert(committed_as("StunLoop"));
    assert(committed_as("Howl"));
    assert(committed_as("FireBreathLoop"));
    assert(committed_as("HipDrop"));
    assert(committed_as("Appear"));
    assert(!committed_as("UnderGroundAppear"));
    assert(!committed_as("Move_Normal_Gear3"));
    assert(!committed_as("BattleWait"));

    // enemy_follow records layer-1 AS into e->own_as when layer 0 is empty
    struct Enemy lynel = {0};
    snprintf(lynel.name, sizeof lynel.name, "Enemy_Lynel_Junior_Mountain");
    lynel.hash = 2291678401u;
    lynel.actor = make_actor("Enemy_Lynel_Junior_Mountain", 5.0f, 0.0f, 0.0f, 2000, true);
    lynel.base = lynel.last = 2000;
    lynel.born_ns = fake_now_ns - 20000000000ull;
    fake_layer_as[0][0][0] = 0;
    snprintf(fake_layer_as[0][1], sizeof fake_layer_as[0][1], "Move_Normal_Gear3");
    snprintf(fake_remote_as, sizeof fake_remote_as, "BattleWait");

    enemy_follow(&cpu, &lynel, lynel.last);
    assert(lynel.following);
    assert(!strcmp(lynel.own_as, "Move_Normal_Gear3"));

    printf("PASS test_c1_layer1_as_and_battle_tables\n");
}

// C2: Committed-action ownership lock (OWNERLOCK) prevents mid-attack/mid-turn/mid-stun rips,
// layer-1 Move_Normal_Gear3 keeps BATTLE_HOLD active, FIGHTSWAP uses 2.5 s / 8 s hysteresis,
// and OWNER_LOCK_MAX_NS caps the lock so a wedged AI never traps ownership forever.
static void test_c2_owner_action_lock_and_fightswap_hysteresis(void) {
    reset_env();
    Cpu cpu = {0};
    fake_is_host = true;

    struct Enemy lynel = {0};
    snprintf(lynel.name, sizeof lynel.name, "Enemy_Lynel_Junior_Mountain");
    lynel.hash = 2291678401u;
    lynel.actor = make_actor("Enemy_Lynel_Junior_Mountain", 15.0f, 0.0f, 0.0f, 2000, true);
    lynel.base = lynel.last = 2000;
    lynel.mine = true;
    lynel.guest_runs = false;
    lynel.owner_ns = fake_now_ns - 20000000000ull;  // long past any hold
    // Host is at x=0 (15 m from Lynel), guest is right on top of Lynel at x=16 (1 m away)
    fake_remote_state.pos[0] = 16.0f;
    // Guest hit it just now; host hasn't hit it (would trigger ALERTSWAP if unlocked!)
    lynel.peer_hit_ns = fake_now_ns - 500000000ull;

    // 1. Mid-StunLoop / BattleTurn / AttackSwordNear1 on host: OWNERLOCK blocks ALERTSWAP & FIGHTSWAP!
    snprintf(fake_layer_as[0][0], sizeof fake_layer_as[0][0], "StunLoop");
    enemy_owner(&cpu, &lynel, fake_now_ns);
    assert(!lynel.guest_runs && lynel.mine);
    assert(lynel.owner_lock_ns == fake_now_ns);

    snprintf(fake_layer_as[0][0], sizeof fake_layer_as[0][0], "AttackSwordNear1");
    fake_now_ns += 1000000000ull;
    enemy_owner(&cpu, &lynel, fake_now_ns);
    assert(!lynel.guest_runs && lynel.mine);

    // 2. Committed action finishes into layer-1 Move_Normal_Gear3 (layer 0 empty):
    //    - Clear guest's recent hit so we test BATTLE_HOLD + FIGHTSWAP hysteresis cleanly.
    lynel.peer_hit_ns = 0;
    lynel.owner_ns = fake_now_ns - 5000000000ull;  // 5 s since last owner change (< 8 s FIGHTSWAP_HOLD_NS!)
    fake_layer_as[0][0][0] = 0;
    snprintf(fake_layer_as[0][1], sizeof fake_layer_as[0][1], "Move_Normal_Gear3");
    enemy_owner(&cpu, &lynel, fake_now_ns);
    assert(!lynel.guest_runs && lynel.mine);  // BATTLE_HOLD recognizes layer-1 Move_Normal_Gear3 -> calm distance does NOT rip!
    assert(lynel.owner_lock_ns == 0);
    assert(lynel.swap_ns == fake_now_ns);     // FIGHTSWAP timer started

    // At +1.8 s (< 2.5 s FIGHTSWAP_NS) and 6.8 s since owner_ns (< 8 s): still host!
    fake_now_ns += 1800000000ull;
    enemy_owner(&cpu, &lynel, fake_now_ns);
    assert(!lynel.guest_runs && lynel.mine);

    // At +1.0 s more (total swap_ns 2.8 s > 2.5 s, total owner_ns 7.8 s < 8 s): still host!
    fake_now_ns += 1000000000ull;
    enemy_owner(&cpu, &lynel, fake_now_ns);
    assert(!lynel.guest_runs && lynel.mine);

    // At +0.5 s more (total owner_ns 8.3 s > 8 s): clean hand-over to nearer guest!
    fake_now_ns += 500000000ull;
    enemy_owner(&cpu, &lynel, fake_now_ns);
    assert(lynel.guest_runs && !lynel.mine);

    // 3. Safety cap: if guest gets wedged in BattleTurn for > 6 s (OWNER_LOCK_MAX_NS), host can reclaim via ALERTSWAP
    lynel.owner_ns = fake_now_ns - 15000000000ull;
    lynel.hurt_ns = fake_now_ns - 500000000ull;  // host hits it
    lynel.peer_hit_ns = 0;
    snprintf(fake_remote_as, sizeof fake_remote_as, "BattleTurn");
    enemy_owner(&cpu, &lynel, fake_now_ns);
    assert(lynel.guest_runs);  // locked at t=0
    fake_now_ns += 3000000000ull;
    lynel.hurt_ns = fake_now_ns - 200000000ull;
    enemy_owner(&cpu, &lynel, fake_now_ns);
    assert(lynel.guest_runs);  // still locked at +3 s
    fake_now_ns += 3500000000ull;  // +6.5 s > OWNER_LOCK_MAX_NS (6 s)
    lynel.hurt_ns = fake_now_ns - 200000000ull;
    enemy_owner(&cpu, &lynel, fake_now_ns);
    assert(!lynel.guest_runs && lynel.mine);  // cap released -> host reclaimed!

    printf("PASS test_c2_owner_action_lock_and_fightswap_hysteresis\n");
}

// C3: STUCKWAKE covers layer-1 locomotion + BODYSLOT slot 1 cleanup, and COMBATSTALL frees bosses standing still under hits.
static void test_c3_stuckwake_multilayer_and_combat_stall(void) {
    reset_env();
    Cpu cpu = {0};

    // Part A: STUCKWAKE after takeover while showing layer-1 Move_Normal_Gear3 + BODYSLOT slot-1 Body_Move_Normal_Gear3
    struct Enemy lynel = {0};
    snprintf(lynel.name, sizeof lynel.name, "Enemy_Lynel_Junior_Mountain");
    lynel.hash = 2291678401u;
    lynel.actor = make_actor("Enemy_Lynel_Junior_Mountain", 10.0f, 0.0f, 0.0f, 2000, true);
    lynel.base = lynel.last = 2000;
    lynel.mine = true;
    lynel.wake_battle = true;
    snprintf(lynel.playing, sizeof lynel.playing, "Move_Normal_Gear3");
    snprintf(lynel.own_as, sizeof lynel.own_as, "BattleWait");
    snprintf(lynel.body_as, sizeof lynel.body_as, "Body_Move_Normal_Gear3");
    fake_layer_as[0][0][0] = 0;
    snprintf(fake_layer_as[0][1], sizeof fake_layer_as[0][1], "Move_Normal_Gear3");
    snprintf(fake_layer_as[1][0], sizeof fake_layer_as[1][0], "Body_Move_Normal_Gear3");

    enemy_stuck_start(&cpu, &lynel, fake_now_ns);
    assert(!strcmp(lynel.stuck_as, "Move_Normal_Gear3"));

    // Step 1 at +3.1 s: restores own_as ("BattleWait")
    fake_now_ns += 3100000000ull;
    enemy_stuck_check(&cpu, &lynel, fake_now_ns);
    assert(lynel.stuck_step == 1);
    assert(!strcmp(last_played[0], "BattleWait"));

    // Still wedged in BattleWait at +1.1 s -> Step 2 clears slot 0 layer 0, slot 0 layer 1, AND slot 1 layer 0!
    fake_now_ns += 1100000000ull;
    enemy_stuck_check(&cpu, &lynel, fake_now_ns);
    assert(lynel.stuck_step == 2);
    assert(stop_calls[0][0] == 1);
    assert(stop_calls[0][1] == 1);
    assert(stop_calls[1][0] == 1);
    assert(lynel.body_as[0] == 0);

    // Part B: Ongoing COMBATSTALL when an owned boss freezes in place (< 0.35 m) for 4 s under hits
    reset_env();
    struct Enemy boss = {0};
    snprintf(boss.name, sizeof boss.name, "Enemy_Lynel_Junior_Mountain");
    boss.hash = 2291678401u;
    boss.actor = make_actor("Enemy_Lynel_Junior_Mountain", 10.0f, 0.0f, 0.0f, 1500, true);
    boss.base = 2000; boss.last = 1500;
    boss.mine = true;
    boss.hurt_ns = fake_now_ns;
    snprintf(boss.body_as, sizeof boss.body_as, "Body_BattleTurn");
    snprintf(fake_layer_as[0][0], sizeof fake_layer_as[0][0], "BattleTurn");

    // t=0: arms stall watch
    enemy_stuck_check(&cpu, &boss, fake_now_ns);
    assert(boss.stall_ns == fake_now_ns);
    assert(stop_calls[0][0] == 0);

    // t=+2 s: still < 4 s -> no recovery yet
    fake_now_ns += 2000000000ull;
    boss.hurt_ns = fake_now_ns;
    enemy_stuck_check(&cpu, &boss, fake_now_ns);
    assert(stop_calls[0][0] == 0);

    // t=+4.1 s (> 4 s, moved 0.05 m < 0.35 m under hits) -> clears all layers + kicks + resets target!
    fake_now_ns += 2100000000ull;
    boss.hurt_ns = fake_now_ns;
    STF32(boss.actor + ACTOR_MTX + 0x0c, 10.05f);
    enemy_stuck_check(&cpu, &boss, fake_now_ns);
    assert(stop_calls[0][0] == 1);
    assert(stop_calls[0][1] == 1);
    assert(stop_calls[1][0] == 1);
    assert(target_player_calls == 1);
    assert(LD32(LD64(boss.actor + ENEMY_RECEIVER) + 0x44) == 1u);  // enemy_kick injected

    // Part C: Exempt states (StunLoop, moving boss, ice_held) must NOT trigger COMBATSTALL
    reset_env();
    struct Enemy stunned = {0};
    snprintf(stunned.name, sizeof stunned.name, "Enemy_Lynel_Junior_Mountain");
    stunned.hash = 2291678401u;
    stunned.actor = make_actor("Enemy_Lynel_Junior_Mountain", 10.0f, 0.0f, 0.0f, 1500, true);
    stunned.base = 2000; stunned.last = 1500;
    stunned.mine = true;
    stunned.hurt_ns = fake_now_ns;
    snprintf(fake_layer_as[0][0], sizeof fake_layer_as[0][0], "StunLoop");
    enemy_stuck_check(&cpu, &stunned, fake_now_ns);
    fake_now_ns += 5000000000ull;
    stunned.hurt_ns = fake_now_ns;
    enemy_stuck_check(&cpu, &stunned, fake_now_ns);
    assert(stop_calls[0][0] == 0);
    assert(target_player_calls == 0);

    printf("PASS test_c3_stuckwake_multilayer_and_combat_stall\n");
}

// C4: Runtime boss internal sub-actors (*_Attention, *_WeakPoint) are never tracked as standalone run-time enemies,
// while real run-time enemies (including Enemy_Giant_Bone_Eye) remain tracked.
static void test_c4_boss_subpart_filter(void) {
    reset_env();
    uint64_t a1 = make_actor("Enemy_Giant_Attention", 5.0f, 0.0f, 0.0f, 100, false);
    uint64_t a2 = make_actor("Enemy_Giant_WeakPoint", 5.0f, 0.0f, 0.0f, 100, false);
    uint64_t a3 = make_actor("Enemy_Golem_WeakPoint", 5.0f, 0.0f, 0.0f, 100, false);
    uint64_t a4 = make_actor("Enemy_Sandworm_WeakPoint", 5.0f, 0.0f, 0.0f, 100, false);
    spawned_seen(a1, "Enemy_Giant_Attention", 100);
    spawned_seen(a2, "Enemy_Giant_WeakPoint", 100);
    spawned_seen(a3, "Enemy_Golem_WeakPoint", 100);
    spawned_seen(a4, "Enemy_Sandworm_WeakPoint", 100);
    assert(enemy_count == 0);

    uint64_t real1 = make_actor("Enemy_Bokoblin_Junior", 5.0f, 0.0f, 0.0f, 13, true);
    uint64_t real2 = make_actor("Enemy_Giant_Bone_Eye", 5.0f, 0.0f, 0.0f, 400, true);
    spawned_seen(real1, "Enemy_Bokoblin_Junior", 13);
    spawned_seen(real2, "Enemy_Giant_Bone_Eye", 400);
    assert(enemy_count == 2);

    printf("PASS test_c4_boss_subpart_filter\n");
}

// C5: Verify enemies_frame.inc wiring for multi-layer takeover read, symmetric DEAFAI, and stall reset.
static void test_c5_frame_wiring(void) {
    FILE *f = fopen("runtime/coop/enemies_frame.inc", "rb");
    assert(f != NULL);
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    assert(sz > 0);
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1);
    assert(buf != NULL);
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[n] = 0;
    assert(strstr(buf, "enemy_as_name(c, e->actor, shown, sizeof shown)") != NULL);
    assert(strstr(buf, "if (local_hit && !e->spawned && asleep_as(shown)") != NULL);
    assert(strstr(buf, "enemy_stop_mirrored_as(c, e);") != NULL);
    assert(strstr(buf, "e->stuck_as[0] = 0, e->stall_as[0] = 0, e->stall_ns = 0;") != NULL);
    free(buf);

    printf("PASS test_c5_frame_wiring\n");
}

int main(void) {
    test_c1_layer1_as_and_battle_tables();
    test_c2_owner_action_lock_and_fightswap_hysteresis();
    test_c3_stuckwake_multilayer_and_combat_stall();
    test_c4_boss_subpart_filter();
    test_c5_frame_wiring();
    printf("PASS all enemy combat/stall/subpart tests\n");
    return 0;
}
