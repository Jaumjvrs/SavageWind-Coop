// Unit tests for enemy/boss/animal cutscene & true-pause AI release and ownership handoff
// (runtime/coop/enemies.inc + runtime/coop/enemies_frame.inc):
//   B1: Local event releases ENEMY_SKIP_AI + following and restores own AS via enemy_wake()
//       for all synced enemies, bosses, and animals (e.g. Demo013_0 Cucco, Water_Relic/RinelMt Lynel)
//   B2: Host in event / true pause yields control to a loaded free guest immediately while
//       keeping ENEMYRAG / DEADKEEP guards and avoiding false HANDFAIL blacklisting when both are busy;
//       busy side withholds frozen COOP_ENEMY_POS while keeping COOP_ENEMY_LOADED and damage.
//
// Build & run:
//   clang -O1 -Wall -Wno-unused-function -Iruntime tests/test_coop_enemy_event.c -o test_coop_enemy_event.exe
//   ./test_coop_enemy_event.exe

#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "coop_net.h"
#include "coop_switch.h"
#define COOP_COMMON_MATH_ONLY
#include "coop/coop_common.h"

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

static struct { int coop_enemyhp; } g_settings;

// Synthetic peer & actor state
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
static char fake_actor_as[64] = "Wait";
static char last_played_as[64] = "";
static int play_anim_calls = 0;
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
static void guest_call(Cpu *c, uint64_t fn) { (void)c, (void)fn; }
static bool guest_hook_replace(uint64_t a, GuestFn f, GuestFn *o) { (void)a, (void)f; if (o) *o = NULL; return true; }

static void player_as_name(Cpu *c, uint64_t a, char *out, size_t cap) {
    (void)c, (void)a;
    snprintf(out, cap, "%s", fake_actor_as);
}
static void as_name_layer(Cpu *c, uint64_t a, int slot, int layer, char *out, size_t cap) {
    (void)c, (void)a, (void)slot, (void)layer;
    if (out && cap) out[0] = 0;
}
static void as_name_slot(Cpu *c, uint64_t a, int slot, char *out, size_t cap) {
    (void)c, (void)a, (void)slot;
    if (out && cap) out[0] = 0;
}
static void play_anim(Cpu *c, uint64_t a, const char *name, int slot) {
    (void)c, (void)a, (void)slot;
    snprintf(last_played_as, sizeof last_played_as, "%s", name);
    snprintf(fake_actor_as, sizeof fake_actor_as, "%s", name);
    play_anim_calls++;
}
static void stop_anim_l(Cpu *c, uint64_t a, int slot, int layer) { (void)c, (void)a, (void)slot, (void)layer; }
static void stop_anim(Cpu *c, uint64_t a, int slot) { (void)c, (void)a, (void)slot; }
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
static char our_head[32];
static struct { bool pending; } revive;  // (avatar.inc: the head piece our Link wears)
static bool code_matches(void) { return true; }
bool coop_menu_on(void) { return false; }
static HostFn dispatch_lookup(uint64_t addr) { (void)addr; return NULL; }
static void hle_override(uint64_t addr, HostFn fn, const char *name) { (void)addr, (void)fn, (void)name; }
static void astree_hooks_init(void) {}
static void lightning_hooks_init(void) {}
static void elemarrow_hooks_init(void) {}
static void treelink_hooks_init(void) {}
#include "coop/player_state.inc"  // the real per-player state (rp)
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
int coop_net_remote_enemy_bar(uint32_t hash, double *age) { (void)hash, (void)age; return 0; }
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

#ifndef RT_ON_RESET
#define RT_ON_RESET(fn) __attribute__((unused)) static void fn(void)
#endif
static bool fake_host_down, fake_guest_down;
static bool downed_active(void) { return fake_host_down; }
static bool downed_peer_is_down(int pid) { return pid > 0 && fake_guest_down; }
#include "coop/bootmem.inc"
#include "coop/enemies.inc"

static uint64_t make_actor(const char *name, float x, float y, float z, int32_t life, bool with_body) {
    uint64_t a = fake_alloc(0x900);
    uint64_t u = fake_alloc(0x80);
    ST32(a + PROC_ID, 42);
    ST64(a + PROC_UNIT, u);
    ST8(a + PROC_STATE, 1);
    ST32(u + UNIT_ID, 42);
    ST64(u + UNIT_ACTOR, a);
    snprintf((char *)(uintptr_t)(a + 0x1c), 64, "%s", name);
    ST32(a + ENEMY_LIFE, (uint32_t)life);
    // Identity rotation + translation in ACTOR_MTX (row-major 3x4)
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
        STF32(body + 0x1dc, 1.0f);  // unit quaternion w=1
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
    fake_remote_state.pos[0] = 15.0f;
    fake_remote_enemy_fl = COOP_ENEMY_LOADED;
    fake_remote_enemy_fl_age = 0.05;
    fake_remote_pos_ok = true;
    fake_remote_pos[0] = 5.0f; fake_remote_pos[1] = 0.0f; fake_remote_pos[2] = 0.0f;
    fake_remote_rot[0] = 0.0f; fake_remote_rot[1] = 0.0f; fake_remote_rot[2] = 0.0f; fake_remote_rot[3] = 1.0f;
    fake_remote_pos_age = 0.05;
    snprintf(fake_remote_as, sizeof fake_remote_as, "Wait");
    snprintf(fake_actor_as, sizeof fake_actor_as, "Wait");
    last_played_as[0] = 0;
    play_anim_calls = 0;
    fake_stasis_actor = 0;
    fake_erag_sending = false;
    enemy_count = 0;
    memset(enemies, 0, sizeof enemies);
}

// B1: Local cutscene/event releases ENEMY_SKIP_AI and following on both animals (Cucco) and bosses (Lynel),
// restores own AS via enemy_wake(), and never overrides a Stasis-held actor.
static void test_b1_local_event_releases_ai_and_restores_as(void) {
    reset_env();
    Cpu cpu = {0};

    // Case 1: Following Cucco (Demo013_0 scenario)
    struct Enemy cucco = {0};
    snprintf(cucco.name, sizeof cucco.name, "Animal_Kokko_B");
    cucco.hash = 783277536u;
    cucco.animal = true;
    cucco.actor = make_actor("Animal_Kokko_B", 3.0f, 0.0f, 0.0f, 100, true);
    cucco.base = cucco.last = 100;
    cucco.following = true;
    cucco.follow_ns = fake_now_ns - 1000000000ull;
    snprintf(cucco.own_as, sizeof cucco.own_as, "Wait");
    snprintf(fake_actor_as, sizeof fake_actor_as, "Walk");
    ST8(cucco.actor + ENEMY_FLAGS, ENEMY_SKIP_AI);

    enemy_event_release(&cpu, &cucco);
    assert(!cucco.following);
    assert((LD8(cucco.actor + ENEMY_FLAGS) & ENEMY_SKIP_AI) == 0);
    assert(!strcmp(last_played_as, "Wait"));
    assert(play_anim_calls == 1);

    // Case 2: Following Lynel boss (Water_Relic/RinelMt scenario)
    struct Enemy lynel = {0};
    snprintf(lynel.name, sizeof lynel.name, "Enemy_Lynel_Junior_Mountain");
    lynel.hash = 2291678401u;
    lynel.actor = make_actor("Enemy_Lynel_Junior_Mountain", 5.0f, 0.0f, 0.0f, 2000, true);
    lynel.base = lynel.last = 2000;
    lynel.following = true;
    lynel.follow_ns = fake_now_ns - 1000000000ull;
    snprintf(lynel.own_as, sizeof lynel.own_as, "Wait");
    snprintf(fake_actor_as, sizeof fake_actor_as, "Move_Normal_Gear2");
    ST8(lynel.actor + ENEMY_FLAGS, ENEMY_SKIP_AI);

    enemy_event_release(&cpu, &lynel);
    assert(!lynel.following);
    assert((LD8(lynel.actor + ENEMY_FLAGS) & ENEMY_SKIP_AI) == 0);
    assert(!strcmp(last_played_as, "Wait"));

    // Case 3: Stale ENEMY_SKIP_AI bit even when following==false is also cleared
    ST8(lynel.actor + ENEMY_FLAGS, ENEMY_SKIP_AI);
    int calls_before = play_anim_calls;
    enemy_event_release(&cpu, &lynel);
    assert((LD8(lynel.actor + ENEMY_FLAGS) & ENEMY_SKIP_AI) == 0);
    assert(play_anim_calls == calls_before);  // no spurious enemy_wake when not following

    // Case 4: Stasis-controlled actor keeps its freeze bit untouched
    fake_stasis_actor = lynel.actor;
    ST8(lynel.actor + ENEMY_FLAGS, ENEMY_SKIP_AI);
    enemy_event_release(&cpu, &lynel);
    assert((LD8(lynel.actor + ENEMY_FLAGS) & ENEMY_SKIP_AI) != 0);
    fake_stasis_actor = 0;

    // Case 5: After event ends, enemy_follow() cleanly resumes following if peer still owns it
    lynel.born_ns = fake_now_ns - 20000000000ull;
    ST8(lynel.actor + ENEMY_FLAGS, 0);
    enemy_follow(&cpu, &lynel, lynel.last);
    assert(lynel.following);
    assert((LD8(lynel.actor + ENEMY_FLAGS) & ENEMY_SKIP_AI) != 0);

    printf("PASS test_b1_local_event_releases_ai_and_restores_as\n");
}

// B2: Host in cutscene / true pause yields control to a loaded free guest immediately (even mid-fight / closer),
// while preserving ENEMYRAG / DEADKEEP guards and skipping HANDFAIL when both sides are busy.
static void test_b2_host_busy_yields_and_avoids_false_handfail(void) {
    reset_env();
    Cpu cpu = {0};
    fake_is_host = true;

    struct Enemy lynel = {0};
    snprintf(lynel.name, sizeof lynel.name, "Enemy_Lynel_Junior_Mountain");
    lynel.hash = 2291678401u;
    lynel.actor = make_actor("Enemy_Lynel_Junior_Mountain", 3.0f, 0.0f, 0.0f, 2000, true);
    lynel.base = lynel.last = 2000;
    lynel.mine = true;
    lynel.guest_runs = false;
    lynel.fight_ns = fake_now_ns - 1000000000ull;  // mid-fight, host is much closer (3 m vs 15 m)
    lynel.owner_ns = fake_now_ns - 500000000ull;   // within OWNER_HOLD_NS

    // Normal play (host_busy == false): host keeps ownership
    enemy_owner(&cpu, &lynel, fake_now_ns, false);
    assert(!lynel.guest_runs && lynel.mine);

    // Host enters cutscene / true pause (host_busy == true): yields immediately to guest!
    enemy_owner(&cpu, &lynel, fake_now_ns, true);
    assert(lynel.guest_runs && !lynel.mine);

    // Both host and guest busy at the same time (guest withholds COOP_ENEMY_POS for > 2 s):
    // host_busy==true must NOT trigger HANDFAIL / 30 s blacklist!
    fake_remote_pos_ok = false;
    fake_now_ns += 3000000000ull;
    enemy_owner(&cpu, &lynel, fake_now_ns, true);
    assert(lynel.guest_runs);
    assert(lynel.no_handoff_until == 0);
    assert(lynel.fail_until == 0);

    // Once host leaves cutscene (host_busy == false) while guest still sends no position,
    // host reclaims ownership cleanly so the boss is never stuck.
    enemy_owner(&cpu, &lynel, fake_now_ns, false);
    assert(!lynel.guest_runs && lynel.mine);

    // Animal without rigid body (matrix-followed Cucco) also yields when host is busy
    struct Enemy cucco = {0};
    snprintf(cucco.name, sizeof cucco.name, "Animal_Kokko_B");
    cucco.hash = 3772381638u;
    cucco.animal = true;
    cucco.actor = make_actor("Animal_Kokko_B", 2.0f, 0.0f, 0.0f, 100, false);
    cucco.base = cucco.last = 100;
    cucco.mine = true;
    fake_remote_pos_ok = true;
    enemy_owner(&cpu, &cucco, fake_now_ns, true);
    assert(cucco.guest_runs && !cucco.mine);

    // DEADKEEP guard still blocks handing over a boss whose guest copy is dead (AS Die)
    struct Enemy dead_boss = {0};
    snprintf(dead_boss.name, sizeof dead_boss.name, "Enemy_Lynel_Junior_Mountain");
    dead_boss.hash = 1111u;
    dead_boss.actor = make_actor("Enemy_Lynel_Junior_Mountain", 3.0f, 0.0f, 0.0f, 2000, true);
    dead_boss.base = dead_boss.last = 2000;
    dead_boss.mine = true;
    snprintf(fake_remote_as, sizeof fake_remote_as, "Die");
    enemy_owner(&cpu, &dead_boss, fake_now_ns, true);
    assert(!dead_boss.guest_runs && dead_boss.mine);

    // ENEMYRAG guard still blocks handing over during copied death throw
    snprintf(fake_remote_as, sizeof fake_remote_as, "Wait");
    dead_boss.erag_wait_ns = fake_now_ns;
    enemy_owner(&cpu, &dead_boss, fake_now_ns, true);
    assert(!dead_boss.guest_runs && dead_boss.mine);

    // If guest is not in world, host keeps ownership even when busy
    dead_boss.erag_wait_ns = 0;
    fake_remote_state.flags = 0;
    enemy_owner(&cpu, &dead_boss, fake_now_ns, true);
    assert(!dead_boss.guest_runs && dead_boss.mine);

    printf("PASS test_b2_host_busy_yields_and_avoids_false_handfail\n");
}

// B3 (COOP_ENEMY_BUSY): a guest that pauses mid-fight loses the enemy only while it is busy. HANDFAIL's 120 s block stays
// for a guest whose copy cannot run the enemy (loaded, not busy, never a position).
static void test_b3_busy_guest_is_not_blocked(void) {
    reset_env();
    Cpu cpu = {0};
    struct Enemy e = {0};
    snprintf(e.name, sizeof e.name, "Enemy_Lynel_Junior_Mountain");
    e.hash = 2291678401u;
    e.actor = make_actor("Enemy_Lynel_Junior_Mountain", 15.0f, 0.0f, 0.0f, 2000, true);  // at the guest's feet
    e.base = e.last = 2000;
    e.guest_runs = true, e.owner_pid = 1;
    e.owner_ns = fake_now_ns - 10000000000ull;

    // A tap on a menu: busy, but the last position is still fresh -> nothing changes
    fake_remote_enemy_fl = COOP_ENEMY_LOADED | COOP_ENEMY_BUSY;
    fake_remote_pos_age = 0.4;
    enemy_owner(&cpu, &e, fake_now_ns, false);
    assert(e.guest_runs);

    // Still in the menu, position stale -> the host runs it, and nothing blocks the guest
    fake_remote_pos_age = 1.5;
    enemy_owner(&cpu, &e, fake_now_ns, false);
    assert(!e.guest_runs && e.mine && e.fail_until == 0 && e.no_handoff_until == 0);

    // A long pause (60 s), the guest far nearer and the last one to hit it: never handed over, never marked
    for (int i = 0; i < 60; i++) {
        fake_now_ns += 1000000000ull;
        fake_remote_pos_age += 1.0;
        e.peer_hit_ns = fake_now_ns - 100000000ull;
        enemy_owner(&cpu, &e, fake_now_ns, false);
        assert(!e.guest_runs && e.fail_until == 0 && e.no_handoff_until == 0);
    }
    // Not even to a busy guest when the host pauses too
    enemy_owner(&cpu, &e, fake_now_ns, true);
    assert(!e.guest_runs);

    // The guest closes the menu -> it gets the enemy back at once
    fake_remote_enemy_fl = COOP_ENEMY_LOADED;
    e.peer_hit_ns = fake_now_ns;
    enemy_owner(&cpu, &e, fake_now_ns, false);
    assert(e.guest_runs && !e.mine);

    // Loaded, not busy, no position after the hand-over: HANDFAIL as before
    fake_remote_pos_ok = false;
    e.peer_hit_ns = 0;
    fake_now_ns += 2500000000ull;
    enemy_owner(&cpu, &e, fake_now_ns, false);
    assert(!e.guest_runs && e.fail_pid == 1 && e.fail_until == fake_now_ns + HANDFAIL_NS);

    // The host's copy still dormant (life 1, no body: frozen since it loaded): taken back too, so that its AI wakes it
    struct Enemy d = {0};
    snprintf(d.name, sizeof d.name, "Enemy_Bokoblin_Junior");
    d.hash = 1133377874u;
    d.actor = make_actor("Enemy_Bokoblin_Junior", 15.0f, 0.0f, 0.0f, 1, false);
    d.base = 13, d.last = 1;  // (known full life 13, map copy dormant life 1: as the host log showed, 1/13)
    d.guest_runs = true, d.owner_pid = 1, d.owner_ns = fake_now_ns - 10000000000ull;
    fake_remote_enemy_fl = COOP_ENEMY_LOADED | COOP_ENEMY_BUSY;
    fake_remote_pos_ok = true, fake_remote_pos_age = 1.5;
    enemy_owner(&cpu, &d, fake_now_ns, false);
    assert(!d.guest_runs && d.mine && d.fail_until == 0 && d.busy_take);

    // The guest closes the menu (not busy) and is nearer: the dormant host copy still goes back to it
    fake_remote_enemy_fl = COOP_ENEMY_LOADED;
    fake_remote_pos_age = 0.05;
    fake_now_ns += 5000000000ull;
    enemy_owner(&cpu, &d, fake_now_ns, false);
    assert(d.guest_runs && !d.mine && !d.busy_take && d.fail_until == 0);
    printf("PASS test_b3_busy_guest_is_not_blocked\n");
}

// B2 send guard + enemies_frame.inc wiring checks
static void test_b2_send_pos_guard_and_frame_wiring(void) {
    assert(enemy_should_send_pos(true, false));
    assert(!enemy_should_send_pos(true, true));
    assert(!enemy_should_send_pos(false, false));
    assert(!enemy_should_send_pos(false, true));

    // Verify enemies_frame.inc wires enemy_local_in_event, enemy_local_busy,
    // enemy_should_send_pos, enemy_event_release, and enemy_owner(..., local_busy).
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
    assert(strstr(buf, "enemy_local_in_event(void)") != NULL);
    assert(strstr(buf, "local_paused() && !lw.live") != NULL);
    assert(strstr(buf, "enemy_should_send_pos(e->mine, enemy_local_busy())") != NULL);
    assert(strstr(buf, "enemy_owner(c, e, now, local_busy)") != NULL);
    assert(strstr(buf, "enemy_event_release(c, e)") != NULL);
    assert(strstr(buf, "!local_ev && e->mine && !e->following) enemy_stuck_check") != NULL);
    assert(strstr(buf, "!local_ev && e->mine && !e->following && e->last > 0 && !e->animal) enemy_target_frame") != NULL);
    assert(strstr(buf, "!coop_net_is_host() && enemy_local_busy()) o->flags |= COOP_ENEMY_BUSY") != NULL);
    free(buf);

    printf("PASS test_b2_send_pos_guard_and_frame_wiring\n");
}

static void test_dragonskip(void) {
    // Default (DRAGONSKIP on): the three scripted sky dragons and their _Far LOD actors are excluded
    assert(!enemy_name("Enemy_Dragon_Fire"));
    assert(!enemy_name("Enemy_Dragon_Fire_Far"));
    assert(!enemy_name("Enemy_Dragon_Ice"));
    assert(!enemy_name("Enemy_Dragon_Electric_Far"));
    // Regular enemies stay included
    assert(enemy_name("Enemy_Bokoblin_Junior"));
    assert(enemy_name("Enemy_Guardian_A"));
    printf("PASS test_dragonskip (#182)\n");
}

// #194 (DOWNEDHAND): when the player running a boss is downed (revive window), release BOSSHOLD and hand over to the
// standing player, and keep ownership on the standing player until the downed player is revived.
static void test_downedhand(void) {
    reset_env();
    fake_host_down = false;
    fake_guest_down = false;
    Cpu cpu = {0};
    struct Enemy boss = {0};
    snprintf(boss.name, sizeof boss.name, "Enemy_SiteBoss_Spear");
    boss.hash = 781518966u;
    boss.actor = make_actor("Enemy_SiteBoss_Spear", 2.0f, 0.0f, 0.0f, 800, true);
    boss.base = boss.last = 800;
    boss.mine = true;
    boss.guest_runs = false;
    boss.owner_ns = fake_now_ns - 10000000000ull;

    // Host runs Waterblight Ganon, then Host gets downed -> hands over to standing Guest despite BOSSHOLD
    fake_host_down = true;
    enemy_owner(&cpu, &boss, fake_now_ns, false);
    assert(boss.guest_runs && !boss.mine);

    // Standing Guest keeps it even if downed Host is closer (2 m vs 13 m)
    fake_now_ns += 5000000000ull;
    enemy_owner(&cpu, &boss, fake_now_ns, false);
    assert(boss.guest_runs && !boss.mine);

    // Now Host is revived and Guest gets downed -> hands back to standing Host despite BOSSHOLD
    fake_host_down = false;
    fake_guest_down = true;
    fake_now_ns += 5000000000ull;
    enemy_owner(&cpu, &boss, fake_now_ns, false);
    assert(!boss.guest_runs && boss.mine);

    // If BOTH are downed, keep current owner (no thrashing)
    fake_host_down = true;
    fake_guest_down = true;
    fake_now_ns += 5000000000ull;
    enemy_owner(&cpu, &boss, fake_now_ns, false);
    assert(!boss.guest_runs && boss.mine);

    fake_host_down = false;
    fake_guest_down = false;
    printf("PASS test_downedhand (#194)\n");
}

static void test_bosspart(void) {
    assert(!enemy_name("Enemy_Golem_WeakPoint"));
    assert(!enemy_name("Enemy_Golem_WeakPoint_02"));
    assert(!enemy_name("Enemy_Golem_R_WeakPoint"));
    assert(!enemy_name("Enemy_Golem_Upper_Arm_L"));
    assert(!enemy_name("Enemy_Golem_Lower_Arm_R"));
    assert(!enemy_name("Enemy_Golem_Fire_Upper_Arm_L"));
    assert(!enemy_name("Enemy_Golem_Ice_Lower_Arm_R"));
    assert(!enemy_name("Enemy_Giant_WeakPoint"));
    assert(!enemy_name("Enemy_GanonBeast_WeakPoint"));
    // Parent bosses and Pebblits stay synced
    assert(enemy_name("Enemy_Golem_Junior"));
    assert(enemy_name("Enemy_Golem_Fire"));
    assert(enemy_name("Enemy_Golem_Little"));
    assert(enemy_name("Enemy_Giant_Junior"));
    printf("PASS test_bosspart (#199)\n");
}

int main(void) {
    test_b1_local_event_releases_ai_and_restores_as();
    test_b2_host_busy_yields_and_avoids_false_handfail();
    test_b3_busy_guest_is_not_blocked();
    test_b2_send_pos_guard_and_frame_wiring();
    test_dragonskip();
    test_downedhand();
    test_bosspart();
    printf("PASS all enemy event/pause tests\n");
    return 0;
}
