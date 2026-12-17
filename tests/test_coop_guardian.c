// Unit tests for Guardian co-op beam/aim locking and follower copysrc lifecycle (runtime/coop/beams.inc).
// Exercises the real beams.inc implementation against synthetic guest memory without game assets or sockets.
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coop_net.h"

#define RT_ON_RESET(fn) static void fn(void)
#define LOG(...) ((void)0)

#define ACTOR_DELETE_REASON 0
#define ACTOR_MTX 0x398
#define UNIT_NODE 0x10
#define UNIT_ID 0x40
#define UNIT_ACTOR 0x48
#define PROC_ID 0x60
#define PROC_UNIT 0x68
#define PROC_STATE 100
#define ENEMY_FLAGS 0x518
#define ENEMY_SKIP_AI 0x40u

typedef struct {
    uint64_t x[31];
} Cpu;

static uint8_t fake_mem[65536];
static size_t fake_bump;

static bool in_guest(uint64_t a) {
    uint64_t lo = (uint64_t)(uintptr_t)fake_mem;
    return a >= lo && a < lo + sizeof fake_mem;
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

static uint8_t LD8(uint64_t a) { return *(const uint8_t *)(uintptr_t)a; }
static void ST8(uint64_t a, uint8_t v) { *(uint8_t *)(uintptr_t)a = v; }
static uint32_t LD32(uint64_t a) { uint32_t v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static void ST32(uint64_t a, uint32_t v) { memcpy((void *)(uintptr_t)a, &v, 4); }
static uint64_t LD64(uint64_t a) { uint64_t v; memcpy(&v, (const void *)(uintptr_t)a, 8); return v; }
static void ST64(uint64_t a, uint64_t v) { memcpy((void *)(uintptr_t)a, &v, 8); }
static float LDF32(uint64_t a) { float v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static void STF32(uint64_t a, float v) { memcpy((void *)(uintptr_t)a, &v, 4); }

static float dist3(const float a[3], const float b[3]) {
    float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}
static bool env_on(const char *name, int *cache) {
    if (*cache < 0) {
        const char *v = getenv(name);
        *cache = !(v && !strcmp(v, "0"));
    }
    return *cache != 0;
}

static uint64_t fake_now_ns = 10000000000ull;
uint64_t plat_now_ns(void) { return fake_now_ns; }

struct Enemy {
    uint64_t actor;
    uint32_t hash;
    int32_t last;
    char name[48];
    bool mine, following;
};
static struct Enemy enemies[16];
static int enemy_count;

struct RemoteAv {
    uint64_t actor;
    int pid;
    bool partner, fresh;
    CoopState rs;
};
static struct RemoteAv rav[COOP_MAX_PLAYERS];
static int rav_n;

static uint64_t fake_pinfo;
static bool fake_in_world = true;
static float fake_me[3] = {0.0f, 0.0f, 0.0f};
static uint32_t fake_area = 0x12345678u;
static int fake_my_id = 0;

static uint64_t player_info_ptr(void) { return fake_pinfo; }
static bool local_in_world(void) { return fake_in_world; }
static bool spawn_hold(void) { return false; }
static void drop_me(float out[3]) { memcpy(out, fake_me, 12); }
static uint32_t local_area(char *out, size_t cap) {
    if (out && cap) out[0] = 0;
    return fake_area;
}
int coop_net_my_id(void) { return fake_my_id; }

static int sent_ev_count;
static CoopBeam sent_evs[16];
bool coop_net_send_event(uint16_t type, const void *data, int len) {
    if (type == COOP_EV_BEAM && len == (int)sizeof(CoopBeam) && sent_ev_count < 16) {
        memcpy(&sent_evs[sent_ev_count++], data, sizeof(CoopBeam));
    }
    return true;
}
bool coop_beam_ok(const CoopBeam *e) {
    if (!e->area || e->what < COOP_BEAM_SHOT || e->what > COOP_BEAM_AIM_END || e->kind >= COOP_BEAM_KINDS || e->pad ||
        e->target < -1 || e->target >= COOP_MAX_PLAYERS)
        return false;
    for (int k = 0; k < 3; k++) {
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 100000.0f || !isfinite(e->aim[k])) return false;
        if (fabsf(e->aim[k]) > (e->target >= 0 ? 20.0f : 100000.0f)) return false;
    }
    if (!isfinite(e->speed)) return false;
    return e->what == COOP_BEAM_SHOT ? e->speed >= 1.0f && e->speed <= 1000.0f : e->speed == 0.0f;
}

static uint64_t elink_live_effect(uint64_t handle) { return in_guest(handle) ? LD64(handle) : 0; }

static struct { uint64_t actor, action; } fake_ai_map[16];
static int fake_ai_n;
static uint64_t wp_find_ai(uint64_t actor, uint64_t vt) {
    (void)vt;
    for (int i = 0; i < fake_ai_n; i++)
        if (fake_ai_map[i].actor == actor) return fake_ai_map[i].action;
    return 0;
}

static int fx_kills;
static int spawned_shots;
static void guest_call(Cpu *c, uint64_t fn) {
    if (fn == 0x700056d010ull) {  // A_FX_KILL_H
        uint64_t h = c->x[0];
        fx_kills++;
        if (in_guest(h)) ST64(h, 0);
    } else if (fn == 0x7001100bd0ull) {  // A_FX_EMIT_H
        uint64_t h = c->x[8];
        uint64_t fx = fake_alloc(0x200);
        if (in_guest(h)) ST64(h, fx);
    } else if (fn == 0x7001395354ull) {  // A_SND_EMIT_H
        uint64_t h = c->x[8];
        if (in_guest(h)) ST64(h, 1);
    } else if (fn == 0x700056cc8cull) {  // A_SND_STOP
        uint64_t h = c->x[0];
        if (in_guest(h)) ST64(h, 0);
    }
}
static bool despawn_now(Cpu *c, uint64_t a, int reason) {
    (void)c;
    (void)reason;
    if (in_guest(a)) ST8(a + PROC_STATE, 3);
    return true;
}
static uint64_t spawn_mtx_now(Cpu *c, const char *name, const float mtx[12]) {
    (void)c;
    (void)name;
    (void)mtx;
    spawned_shots++;
    uint64_t a = fake_alloc(0x600);
    ST32(a + PROC_ID, (uint32_t)(9000 + spawned_shots));
    return a;
}

#include "../runtime/coop/beams.inc"

// ---- Synthetic process ring helpers
#define FAKE_UNIT_VT 0x1122334455667788ull
static uint64_t ring_units[32];
static int ring_n;
static uint32_t next_proc_id = 100;

static void set_pos(uint64_t actor, float x, float y, float z) {
    STF32(actor + ACTOR_MTX + 0x0c, x);
    STF32(actor + ACTOR_MTX + 0x1c, y);
    STF32(actor + ACTOR_MTX + 0x2c, z);
}

static uint64_t add_actor(const char *name, float x, float y, float z, uint64_t *out_unit) {
    uint64_t a = fake_alloc(0x600);
    uint64_t u = fake_alloc(0x80);
    uint32_t id = next_proc_id++;
    snprintf((char *)(uintptr_t)(a + 0x1c), 48, "%s", name);
    ST32(a + PROC_ID, id);
    ST64(a + PROC_UNIT, u);
    ST8(a + PROC_STATE, 1);
    set_pos(a, x, y, z);

    ST64(u, FAKE_UNIT_VT);
    ST32(u + UNIT_ID, id);
    ST64(u + UNIT_ACTOR, a);
    ring_units[ring_n++] = u;
    for (int i = 0; i < ring_n; i++) {
        uint64_t cur = ring_units[i];
        uint64_t nxt = ring_units[(i + 1) % ring_n];
        ST64(cur + UNIT_NODE + 8, nxt + UNIT_NODE);
    }
    if (out_unit) *out_unit = u;
    return a;
}

static uint64_t add_aim_action(uint64_t actor, bool live_laser, bool live_target) {
    uint64_t act = fake_alloc(0x200);
    ST64(act, VT_GUARDIAN_AIM_BEAM);
    ST64(act + 8, actor);
    if (live_laser) {
        uint64_t fx = fake_alloc(0x200);
        STF32(fx + 0x110, 15.0f);
        STF32(fx + 0xcc, LDF32(actor + ACTOR_MTX + 0x0c));
        STF32(fx + 0xdc, LDF32(actor + ACTOR_MTX + 0x1c) + 1.5f);
        STF32(fx + 0xec, LDF32(actor + ACTOR_MTX + 0x2c));
        ST64(act + AIMB_LASER_H, fx);
    }
    if (live_target) {
        uint64_t fx = fake_alloc(0x200);
        ST64(act + AIMB_TARGET_H, fx);
    }
    ST32(act + AIMB_TICK, 1);
    STF32(act + AIMB_END, 0.0f);
    STF32(act + AIMB_END + 4, 0.8f);
    STF32(act + AIMB_END + 8, 0.0f);
    fake_ai_map[fake_ai_n].actor = actor;
    fake_ai_map[fake_ai_n].action = act;
    fake_ai_n++;
    return act;
}

static void reset_world(void) {
    coop_beams_reset();
    memset(fake_mem, 0, sizeof fake_mem);
    fake_bump = 0;
    enemy_count = 0;
    memset(enemies, 0, sizeof enemies);
    rav_n = 0;
    memset(rav, 0, sizeof rav);
    ring_n = 0;
    fake_ai_n = 0;
    fx_kills = 0;
    sent_ev_count = 0;
    spawned_shots = 0;
    fake_in_world = true;
    fake_now_ns = 10000000000ull;

    fake_pinfo = fake_alloc(0x100);
    uint64_t pa = add_actor("GameRomPlayer", 0.0f, 0.0f, 0.0f, NULL);
    ST64(fake_pinfo + 0x60, pa);

    // One remote avatar by default
    uint64_t av = add_actor("RemoteAvatar", 12.0f, 0.0f, 0.0f, NULL);
    rav[0].actor = av;
    rav[0].pid = 1;
    rav[0].partner = true;
    rav[0].fresh = true;
    rav_n = 1;
}

// Test 1: Owner-side pre-shot grace holds beam_guardian_aiming() after laser ends until shot fires or grace expires.
static void test_owner_aim_grace(void) {
    reset_world();
    Cpu cpu = {0};
    uint64_t g_actor = add_actor("Enemy_Guardian_A_Fixed_Moss", 10.0f, 0.0f, 0.0f, NULL);
    uint64_t act = add_aim_action(g_actor, true, true);
    enemies[0] = (struct Enemy){.actor = g_actor, .hash = 1001u, .last = 500, .mine = true, .following = false};
    strcpy(enemies[0].name, "Enemy_Guardian_A_Fixed_Moss");
    enemy_count = 1;

    // Frame 1: targeting laser is live -> aiming lock active
    beams_frame(&cpu);
    assert(beam_guardian_aiming(1001u));

    // Frame 2: laser ends (lock-on beep / pre-shot wind-up) -> COOP_BEAM_AIM_END sent, lock MUST remain held
    ST64(act + AIMB_LASER_H, 0);
    fake_now_ns += 50000000ull;
    beams_frame(&cpu);
    assert(sent_ev_count >= 2 && sent_evs[sent_ev_count - 1].what == COOP_BEAM_AIM_END);
    assert(beam_guardian_aiming(1001u));

    // Mid wind-up (+0.6 s): still locked
    fake_now_ns += 600000000ull;
    assert(beam_guardian_aiming(1001u));

    // Shot fires -> beam_shot_send() immediately releases the pre-shot grace lock
    struct BeamFlight fl = {.first = {10.0f, 1.5f, 0.0f}, .last = {6.0f, 1.5f, 0.0f}, .dir = {-1.0f, 0.0f, 0.0f}, .kind = 0};
    beam_shot_send(&fl, fake_area, "GuardianBeam", fake_now_ns);
    assert(!beam_guardian_aiming(1001u));

    // Cancelled aim (no shot): grace expires automatically after BEAM_AIM_GRACE_NS
    uint64_t fx2 = fake_alloc(0x200);
    STF32(fx2 + 0x110, 12.0f);
    STF32(fx2 + 0xcc, 10.0f);
    STF32(fx2 + 0xdc, 1.5f);
    STF32(fx2 + 0xec, 0.0f);
    ST64(act + AIMB_LASER_H, fx2);
    ST32(act + AIMB_TICK, 2);
    fake_now_ns += 100000000ull;
    beams_frame(&cpu);
    assert(beam_guardian_aiming(1001u));
    ST64(act + AIMB_LASER_H, 0);
    fake_now_ns += 50000000ull;
    beams_frame(&cpu);
    assert(beam_guardian_aiming(1001u));
    fake_now_ns += BEAM_AIM_GRACE_NS - 10000000ull;
    assert(beam_guardian_aiming(1001u));
    fake_now_ns += 20000000ull;
    assert(!beam_guardian_aiming(1001u));
    printf("PASS test_owner_aim_grace\n");
}

// Test 2: Follower/Host-side pre-shot grace holds beam_guardian_aiming() after COOP_BEAM_AIM_END until COOP_BEAM_SHOT.
static void test_follower_aim_grace(void) {
    reset_world();
    Cpu cpu = {0};
    uint64_t g_actor = add_actor("Enemy_Guardian_A_Fixed_Moss", 15.0f, 0.0f, 0.0f, NULL);
    enemies[0] = (struct Enemy){.actor = g_actor, .hash = 2002u, .last = 500, .mine = false, .following = true};
    strcpy(enemies[0].name, "Enemy_Guardian_A_Fixed_Moss");
    enemy_count = 1;

    CoopBeam aim = {.hash = 2002u, .area = fake_area, .what = COOP_BEAM_AIM, .kind = 1, .target = 0, .pos = {0, 1.5f, 0}, .aim = {0, 0, 0}, .speed = 0.0f};
    beam_ev(&cpu, (const uint8_t *)&aim, (int)sizeof aim);
    assert(beam_guardian_aiming(2002u));

    // AIM_END arrives before shot -> lview stopped, grace keeps GUARDLOCK active during wind-up
    fake_now_ns += 100000000ull;
    CoopBeam end = {.hash = 2002u, .area = fake_area, .what = COOP_BEAM_AIM_END, .kind = 1, .target = -1};
    beam_ev(&cpu, (const uint8_t *)&end, (int)sizeof end);
    assert(beam_guardian_aiming(2002u));
    fake_now_ns += 500000000ull;
    assert(beam_guardian_aiming(2002u));

    // COOP_BEAM_SHOT arrives -> spawns local beam and releases grace lock immediately
    CoopBeam shot = {.hash = 2002u, .area = fake_area, .what = COOP_BEAM_SHOT, .kind = 0, .target = 0, .pos = {15.0f, 1.5f, 0.0f}, .aim = {0, 0, 0}, .speed = 200.0f};
    beam_ev(&cpu, (const uint8_t *)&shot, (int)sizeof shot);
    assert(spawned_shots == 1);
    assert(!beam_guardian_aiming(2002u));
    printf("PASS test_follower_aim_grace\n");
}

// Test 3: Promoted non-cannon Guardian (is_cannon == false) is evicted from copysrc[] even while another follower
// Guardian remains within 150 m, so its own targeting laser is no longer killed each frame.
static void test_copysrc_evicts_promoted_body(void) {
    reset_world();
    Cpu cpu = {0};
    uint64_t g1 = add_actor("Enemy_Guardian_A_Fixed_Moss", 20.0f, 0.0f, 0.0f, NULL);
    uint64_t g2 = add_actor("Enemy_Guardian_A_Fixed_Moss", 60.0f, 0.0f, 0.0f, NULL);
    uint64_t act1 = add_aim_action(g1, true, true);
    enemies[0] = (struct Enemy){.actor = g1, .hash = 3001u, .last = 500, .mine = false, .following = true};
    strcpy(enemies[0].name, "Enemy_Guardian_A_Fixed_Moss");
    enemies[1] = (struct Enemy){.actor = g2, .hash = 3002u, .last = 500, .mine = false, .following = true};
    strcpy(enemies[1].name, "Enemy_Guardian_A_Fixed_Moss");
    enemy_count = 2;

    // While g1 is a follower, beams_frame enrolls it in copysrc[] and kills its own laser/target FX
    beams_frame(&cpu);
    assert(fx_kills == 2);
    assert(LD64(act1 + AIMB_LASER_H) == 0 && LD64(act1 + AIMB_TARGET_H) == 0);

    // Promote g1 to Owner while g2 remains a follower within 150 m
    enemies[0].mine = true;
    enemies[0].following = false;
    uint64_t fx_l = fake_alloc(0x200), fx_t = fake_alloc(0x200);
    STF32(fx_l + 0x110, 18.0f);
    STF32(fx_l + 0xcc, 20.0f);
    STF32(fx_l + 0xdc, 1.5f);
    STF32(fx_l + 0xec, 0.0f);
    ST64(act1 + AIMB_LASER_H, fx_l);
    ST64(act1 + AIMB_TARGET_H, fx_t);
    int kills_before = fx_kills;

    fake_now_ns += 50000000ull;
    beams_frame(&cpu);
    assert(fx_kills == kills_before);
    assert(LD64(act1 + AIMB_LASER_H) == fx_l && LD64(act1 + AIMB_TARGET_H) == fx_t);
    for (int i = 0; i < BEAM_LASERS; i++) assert(copysrc[i].actor != g1);
    printf("PASS test_copysrc_evicts_promoted_body\n");
}

// Test 4: Adjacent (<12 m) owned Guardian body and cannon are never falsely enrolled/frozen by a nearby follower.
static void test_copysrc_nearby_owner_not_silenced(void) {
    reset_world();
    Cpu cpu = {0};
    uint64_t owned_body = add_actor("Enemy_Guardian_A", 20.0f, 0.0f, 0.0f, NULL);
    uint64_t owned_cannon = add_actor("GuardianBeamCannon", 20.5f, 1.5f, 0.0f, NULL);
    uint64_t follow_body = add_actor("Enemy_Guardian_A", 26.0f, 0.0f, 0.0f, NULL);
    uint64_t follow_cannon = add_actor("GuardianBeamCannon", 26.5f, 1.5f, 0.0f, NULL);
    enemies[0] = (struct Enemy){.actor = owned_body, .hash = 4001u, .last = 1500, .mine = true, .following = false};
    strcpy(enemies[0].name, "Enemy_Guardian_A");
    enemies[1] = (struct Enemy){.actor = follow_body, .hash = 4002u, .last = 1500, .mine = false, .following = true};
    strcpy(enemies[1].name, "Enemy_Guardian_A");
    enemy_count = 2;

    beams_frame(&cpu);
    assert((LD8(owned_cannon + ENEMY_FLAGS) & ENEMY_SKIP_AI) == 0);
    assert((LD8(follow_cannon + ENEMY_FLAGS) & ENEMY_SKIP_AI) != 0);
    for (int i = 0; i < BEAM_LASERS; i++) {
        assert(copysrc[i].actor != owned_body);
        assert(copysrc[i].actor != owned_cannon);
    }
    printf("PASS test_copysrc_nearby_owner_not_silenced\n");
}

// Test 5: Partner leaves (rav_n == 0) and !local_in_world() both thaw frozen GuardianBeamCannon turrets.
static void test_turret_thaw_on_rav0_and_leave_world(void) {
    reset_world();
    Cpu cpu = {0};
    uint64_t body = add_actor("Enemy_Guardian_A", 20.0f, 0.0f, 0.0f, NULL);
    uint64_t cannon = add_actor("GuardianBeamCannon", 20.2f, 1.5f, 0.0f, NULL);
    enemies[0] = (struct Enemy){.actor = body, .hash = 5001u, .last = 1500, .mine = false, .following = true};
    strcpy(enemies[0].name, "Enemy_Guardian_A");
    enemy_count = 1;

    // Frozen while following with partner present
    beams_frame(&cpu);
    assert((LD8(cannon + ENEMY_FLAGS) & ENEMY_SKIP_AI) != 0);

    // Partner disconnects / enters shrine -> rav_n drops to 0 and Guardian returns to owner
    rav_n = 0;
    enemies[0].mine = true;
    enemies[0].following = false;
    fake_now_ns += 50000000ull;
    beams_frame(&cpu);
    assert((LD8(cannon + ENEMY_FLAGS) & ENEMY_SKIP_AI) == 0);
    for (int i = 0; i < BEAM_LASERS; i++) assert(copysrc[i].actor == 0);

    // Freeze again, then leave world (!local_in_world) -> turret must still thaw before copysrc is zeroed
    rav_n = 1;
    enemies[0].mine = false;
    enemies[0].following = true;
    fake_now_ns += 1100000000ull;
    beams_frame(&cpu);
    assert((LD8(cannon + ENEMY_FLAGS) & ENEMY_SKIP_AI) != 0);

    fake_in_world = false;
    fake_now_ns += 50000000ull;
    beams_frame(&cpu);
    assert((LD8(cannon + ENEMY_FLAGS) & ENEMY_SKIP_AI) == 0);
    for (int i = 0; i < BEAM_LASERS; i++) assert(copysrc[i].actor == 0);
    printf("PASS test_turret_thaw_on_rav0_and_leave_world\n");
}

// Test 6: RT_ON_RESET hook clears all per-boot beam state including aim_grace and beam_keys.
static void test_beams_reset(void) {
    reset_world();
    beam_aim_grace_set(6001u, fake_now_ns);
    assert(beam_guardian_aiming(6001u));
    assert(beam_mem() && beam_keys != 0);
    coop_beams_reset();
    assert(!beam_guardian_aiming(6001u));
    assert(beam_keys == 0);
    printf("PASS test_beams_reset\n");
}

// Test 7: 5 follower Guardians with separate GuardianBeamCannon parts (10 actors, exceeding the old cap of 6) all
// enroll in copysrc[], freeze their cannons with ENEMY_SKIP_AI, and silence their local targeting effects.
static void test_many_follower_guardians_freeze_all(void) {
    reset_world();
    Cpu cpu = {0};
    uint64_t cannons[5], acts[5];
    for (int i = 0; i < 5; i++) {
        float x = 20.0f + (float)i * 20.0f;
        uint64_t body = add_actor("Enemy_Guardian_C", x, 0.0f, 0.0f, NULL);
        cannons[i] = add_actor("GuardianBeamCannon", x + 0.5f, 1.5f, 0.0f, NULL);
        acts[i] = add_aim_action(cannons[i], true, true);
        enemies[i] = (struct Enemy){
            .actor = body, .hash = (uint32_t)(7001 + i), .last = 1500, .mine = false, .following = true};
        strcpy(enemies[i].name, "Enemy_Guardian_C");
    }
    enemy_count = 5;

    beams_frame(&cpu);
    for (int i = 0; i < 5; i++) {
        assert((LD8(cannons[i] + ENEMY_FLAGS) & ENEMY_SKIP_AI) != 0);
        assert(LD64(acts[i] + AIMB_LASER_H) == 0 && LD64(acts[i] + AIMB_TARGET_H) == 0);
    }
    assert(fx_kills == 10);
    printf("PASS test_many_follower_guardians_freeze_all\n");
}

// Test 8: 5 owned Guardians with separate GuardianBeamCannon parts (10 actors, exceeding the old cap of 6) all enroll
// in aimsrc[], send COOP_BEAM_AIM, and stay protected by beam_guardian_aiming() / GUARDLOCK.
static void test_many_owner_guardians_aim_all(void) {
    reset_world();
    Cpu cpu = {0};
    for (int i = 0; i < 5; i++) {
        float x = 20.0f + (float)i * 20.0f;
        uint64_t body = add_actor("Enemy_Guardian_C", x, 0.0f, 0.0f, NULL);
        uint64_t cannon = add_actor("GuardianBeamCannon", x + 0.5f, 1.5f, 0.0f, NULL);
        add_aim_action(cannon, true, true);
        enemies[i] = (struct Enemy){
            .actor = body, .hash = (uint32_t)(8001 + i), .last = 1500, .mine = true, .following = false};
        strcpy(enemies[i].name, "Enemy_Guardian_C");
    }
    enemy_count = 5;

    beams_frame(&cpu);
    assert(sent_ev_count == 5);
    for (int i = 0; i < 5; i++) {
        assert(beam_guardian_aiming((uint32_t)(8001 + i)));
    }
    printf("PASS test_many_owner_guardians_aim_all\n");
}

int main(void) {
    test_owner_aim_grace();
    test_follower_aim_grace();
    test_copysrc_evicts_promoted_body();
    test_copysrc_nearby_owner_not_silenced();
    test_turret_thaw_on_rav0_and_leave_world();
    test_beams_reset();
    test_many_follower_guardians_freeze_all();
    test_many_owner_guardians_aim_all();
    printf("PASS all Guardian sync tests\n");
    return 0;
}
