// Unit tests for runtime/coop/objects.inc:
//  - Static breakables (Obj_Mineral*, BreakableRock*, etc.): unload/LOD-swap guard, no fb_set self-poisoning,
//    natural MapObject death (0x7001524598) with LOD-swap defer, and farbrk_frame coordination with kill_ns.
//  - Shrine dynamic objects & rolling hazards (DgnObj_StoneBall*, DgnObj_IronBall*, DgnObj_AncientBall*):
//    host fast settle, guest calm, stale pit-pose rejection on respawn, socket-only +0.4 m drop with rest
//    settling, and recent-motion (ro_move_ns) protection against distant takeovers.
//
// Build & run:
//   clang -O1 -Wall -Wno-unused-function -Iruntime tests/test_coop_objects.c -o test_coop_objects.exe
//   ./test_coop_objects.exe

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coop_net.h"

#define LOG(...) (0 ? printf(__VA_ARGS__) : 0)

#define ACTOR_MTX 0x48
#define ACTOR_MAPOBJ 0x7c8
#define PROC_ID 0x10
#define PROC_STATE 0x18
#define PROC_UNIT 0x20
#define UNIT_ID 0x08
#define UNIT_ACTOR 0x10
#define ACTOR_DELETE_REASON 0
#define RIGID_BODY_VT 0x7002001234ull
#define FAKE_LIFE_VF_ADDR 0x7001112220ull

typedef struct {
    uint64_t x[31];
    uint8_t v[32][16];
} Cpu;

// Guest memory arena (large enough for actors, units, physics bodies, map objects, scratch).
static uint8_t fake_mem[262144];
static size_t fake_bump = 0x100;
static uint8_t fake_scratch[0x400];
static size_t fake_scratch_used;

static bool in_guest(uint64_t a) {
    uintptr_t lo = (uintptr_t)fake_mem;
    uintptr_t hi = lo + sizeof fake_mem;
    uintptr_t slo = (uintptr_t)fake_scratch;
    uintptr_t shi = slo + sizeof fake_scratch;
    return (a >= (uint64_t)lo && a < (uint64_t)hi) || (a >= (uint64_t)slo && a < (uint64_t)shi);
}
static uint8_t LD8(uint64_t a) { return *(const uint8_t *)(uintptr_t)a; }
static uint32_t LD32(uint64_t a) { uint32_t v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static uint64_t LD64(uint64_t a) { uint64_t v; memcpy(&v, (const void *)(uintptr_t)a, 8); return v; }
static void ST8(uint64_t a, uint8_t v) { *(uint8_t *)(uintptr_t)a = v; }
static void ST32(uint64_t a, uint32_t v) { memcpy((void *)(uintptr_t)a, &v, 4); }
static void ST64(uint64_t a, uint64_t v) { memcpy((void *)(uintptr_t)a, &v, 8); }

static uint64_t fake_alloc(size_t n) {
    n = (n + 15u) & ~15u;
    assert(fake_bump + n <= sizeof fake_mem);
    uint64_t p = (uint64_t)(uintptr_t)(fake_mem + fake_bump);
    memset(fake_mem + fake_bump, 0, n);
    fake_bump += n;
    return p;
}

static void *hle_alloc(size_t n) {
    n = (n + 15u) & ~15u;
    assert(fake_scratch_used + n <= sizeof fake_scratch);
    void *p = fake_scratch + fake_scratch_used;
    memset(p, 0, n);
    fake_scratch_used += n;
    return p;
}

// Clock & env stubs
static uint64_t fake_now_ns = 100000000000ull;
static uint64_t plat_now_ns(void) { return fake_now_ns; }
static bool env_on(const char *name, int *cache) {
    (void)name;
    if (*cache < 0) *cache = 1;
    return *cache != 0;
}
static int look_on(const char *name) { (void)name; return 1; }
bool coop_log_detail(void) { return false; }

// Fake world / player / partner / network state
static char fake_area_name[96] = "MainField";
static bool fake_in_world = true;
static bool fake_is_host = false;
static uint64_t fake_pinfo;
static uint64_t fake_player_actor;
static uint32_t fake_world_players_mask = 1u;  // bit 0 = host
static CoopState fake_remote_state;
static double fake_remote_age = 0.02;
static int world_ev_origin = 0;
static bool carry_last_shared;
static int snd_mute_dev;
static float pup_spawn_drop;
static struct { uint64_t mgr; } mb_site;
static struct { uint64_t actor; int frames; uint32_t area; } avatar;
static struct { bool have; int kind; uint64_t targets[1]; struct { uint64_t x; } p[1]; } hr;
static struct { struct { uint64_t actor; } part[1]; } hs;
struct Pup { uint64_t actor, unit; uint32_t id; int frames; char name[32]; };
#define MOUNT_HORSE 1
static const char *const coop_anim_as[COOP_ANIM_COUNT] = {"CoopWait"};

static uint32_t crc_of(const char *s) {
    uint32_t c = 0xffffffffu;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        c ^= *p;
        for (int b = 0; b < 8; b++) c = (c >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(c & 1));
    }
    return ~c;
}

static bool local_in_world(void) { return fake_in_world; }
static uint32_t local_area(char *out, size_t cap) {
    if (out && cap) snprintf(out, cap, "%s", fake_area_name);
    return crc_of(fake_area_name);
}
static uint64_t player_info_ptr(void) { return fake_pinfo; }
static bool reload_guard(void) { return false; }
static bool magbeam_on(void) { return true; }
static bool magbeam_log(void) { return false; }
static char shold_local_as[64];  // (JUMPSOFT) our Link's animation
static bool waterpuz_on(void) { return true; }
static bool enemyloot_on(void) { return false; }  // default SAVAGEWIND_COOP_ONEWORLD=0
static bool gone_on(void) { return false; }
static bool fake_gone_flag = false;
static bool gone_flag_on(const char *name, uint32_t hash) { (void)name; (void)hash; return fake_gone_flag; }
static void loot_break(const char *name, uint32_t hash, const float pos[3], bool share) {
    (void)name; (void)hash; (void)pos; (void)share;
}
static bool gyro_partner_tilting(void) { return false; }
static bool gyro_maze_ball(uint32_t hash, bool *driving) { (void)hash; *driving = false; return false; }
static uint64_t fake_stasis_actor = 0;
static uint64_t stasis_target(Cpu *c) { (void)c; return fake_stasis_actor; }
static bool stasis_fake_holds(uint32_t hash, uint64_t now) { (void)hash; (void)now; return false; }
static bool stasis_on(void) { return true; }
static void stasis_fx(Cpu *c, uint64_t actor, bool start) { (void)c; (void)actor; (void)start; }
static int ice_block_near(const float p[3], float r) { (void)p; (void)r; return 0; }
static bool ice_mine_near(const float p[3]) { (void)p; return false; }
static bool evcalm_held(void) { return false; }
static bool downed_active(void) { return false; }
static bool downed_partner_down_ns(int pid, uint64_t *out) { (void)pid; (void)out; return false; }
static int multi_in_pid(void) { return 0; }
static bool multi_col_near(const float p[3], float r) { (void)p; (void)r; return false; }
static bool avatar_alive(void) { return false; }
static bool pup_alive(const struct Pup *p) { (void)p; return false; }
static bool pup_need(Cpu *c, struct Pup *p, const char *n) { (void)c; (void)p; (void)n; return false; }
static int pack_exists(const char *n) { (void)n; return 0; }
static bool horse_target_alive(const void *p, uint64_t a) { (void)p; (void)a; return false; }
static int rails_fill(Cpu *c, CoopObject *out, int max) { (void)c; (void)out; (void)max; return 0; }

// Network stubs (non-static to match coop_net.h declarations)
bool coop_net_is_host(void) { return fake_is_host; }
uint32_t coop_net_world_players(double max_age_s) { (void)max_age_s; return fake_world_players_mask; }
void coop_net_view(int pid) { (void)pid; }
bool coop_net_get_remote(CoopState *out, double *age_s) {
    *out = fake_remote_state;
    *age_s = fake_remote_age;
    return fake_world_players_mask != 0;
}

static CoopObject fake_sent_objs[COOP_OBJ_MAX];
static int fake_sent_obj_n;
void coop_net_set_objects(const CoopObject *o, int n) {
    fake_sent_obj_n = n;
    if (o && n > 0) memcpy(fake_sent_objs, o, sizeof *o * (size_t)n);
}

static bool fake_have_ro;
static CoopObject fake_ro;
static double fake_ro_age;
bool coop_net_remote_object(uint32_t hash, CoopObject *out, double *age_s) {
    if (!fake_have_ro || fake_ro.hash != hash) return false;
    *out = fake_ro;
    *age_s = fake_ro_age;
    return true;
}

static int fake_ev_sent_count;
static uint16_t fake_ev_last_type;
static uint8_t fake_ev_last_data[64];
static int fake_ev_last_len;
bool coop_net_send_event(uint16_t type, const void *data, int len) {
    fake_ev_sent_count++;
    fake_ev_last_type = type;
    fake_ev_last_len = len;
    if (len > 0 && (size_t)len <= sizeof fake_ev_last_data) memcpy(fake_ev_last_data, data, (size_t)len);
    return true;
}

// Fake actor table & guest_call hooks
#define FAKE_ACTORS_MAX 32
struct FakeActor {
    bool used;
    char name[48];
    uint32_t hash;
    uint32_t unit_id;
    uint64_t actor, unit, pi, body, rb, mo, vt;
    uint64_t life_addr;  // 0 = no life
    bool natural_delete_ok;
};
static struct FakeActor fake_actors[FAKE_ACTORS_MAX];
static int fake_actor_n;

static int fake_despawn_now_calls;
static uint64_t fake_despawn_now_last;
static int fake_natural_del_calls;
static uint64_t fake_natural_del_last;
static int fake_rb_set_transform_calls;
static float fake_rb_last_transform[12];
static float fake_rb_last_pos[3];
static float fake_rb_last_linvel[3], fake_rb_last_angvel[3];
static int fake_rb_set_angvel_calls;

static bool despawn_now(Cpu *c, uint64_t actor, int reason) {
    (void)c; (void)reason;
    fake_despawn_now_calls++;
    fake_despawn_now_last = actor;
    if (in_guest(actor)) ST8(actor + PROC_STATE, 3);
    return true;
}

static uint32_t actor_hash(Cpu *c, uint64_t a) {
    (void)c;
    for (int i = 0; i < fake_actor_n; i++)
        if (fake_actors[i].used && fake_actors[i].actor == a) return fake_actors[i].hash;
    return 0;
}

static float actor_dist(uint64_t a, const float ref[3], float out[3]) {
    const float *m = (const float *)(uintptr_t)(a + ACTOR_MTX);
    out[0] = m[3]; out[1] = m[7]; out[2] = m[11];
    float dx = out[0] - ref[0], dy = out[1] - ref[1], dz = out[2] - ref[2];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

static void walk_actors(Cpu *c, bool (*pred)(const char *), void (*cb)(Cpu *, uint64_t, const char *, void *), void *ctx) {
    for (int i = 0; i < fake_actor_n; i++) {
        struct FakeActor *fa = &fake_actors[i];
        if (!fa->used || LD8(fa->actor + PROC_STATE) == 3) continue;
        if (pred(fa->name)) cb(c, fa->actor, fa->name, ctx);
    }
}

static void guest_call(Cpu *c, uint64_t pc) {
    if (pc == FAKE_LIFE_VF_ADDR) {
        uint64_t a = c->x[0];
        c->x[0] = 0;
        for (int i = 0; i < fake_actor_n; i++) {
            if (fake_actors[i].used && fake_actors[i].actor == a) {
                c->x[0] = fake_actors[i].life_addr;
                return;
            }
        }
        return;
    }
    if (pc == 0x7001524598ull) {  // A_NATURAL_DELETE
        uint64_t a = c->x[0];
        assert(c->x[1] == 1);
        fake_natural_del_calls++;
        fake_natural_del_last = a;
        for (int i = 0; i < fake_actor_n; i++) {
            if (fake_actors[i].used && fake_actors[i].actor == a) {
                if (fake_actors[i].natural_delete_ok) {
                    ST8(a + PROC_STATE, 3);
                    if (fake_actors[i].mo) ST32(fake_actors[i].mo, LD32(fake_actors[i].mo) | 0x100000u);
                    c->x[0] = 1;
                } else {
                    c->x[0] = 0;
                }
                return;
            }
        }
        c->x[0] = 0;
        return;
    }
    if (pc == 0x70012d3d24ull) {  // A_RB_SET_TRANSFORM
        uint64_t rb = c->x[0], mptr = c->x[1];
        float m[12];
        memcpy(m, (const void *)(uintptr_t)mptr, sizeof m);
        fake_rb_set_transform_calls++;
        memcpy(fake_rb_last_transform, m, sizeof m);
        fake_rb_last_pos[0] = m[3]; fake_rb_last_pos[1] = m[7]; fake_rb_last_pos[2] = m[11];
        uint64_t body = LD64(rb + 0x78);
        if (in_guest(body)) memcpy((void *)(uintptr_t)(body + 0x1a0), fake_rb_last_pos, 12);
        return;
    }
    if (pc == 0x70012d316cull) {  // A_RB_SET_FIXED
        uint64_t rb = c->x[0];
        bool fixed = c->x[1] != 0;
        uint32_t fl = LD32(rb + 0x68);
        if (fixed) fl |= 0xc0000u;
        else fl &= ~0xc0000u;
        ST32(rb + 0x68, fl);
        return;
    }
    if (pc == 0x70012d3210ull) {  // A_RB_SET_LINVEL
        memcpy(fake_rb_last_linvel, (const void *)(uintptr_t)c->x[1], 12);
        return;
    }
    if (pc == 0x70012d32a8ull) {  // A_RB_SET_ANGVEL_D
        fake_rb_set_angvel_calls++;
        memcpy(fake_rb_last_angvel, (const void *)(uintptr_t)c->x[1], 12);
        return;
    }
}

#include "coop/objects.inc"

// Helpers to set up test fixtures cleanly
static void reset_env(const char *area, bool is_host, const float me_pos[3], const float partner_pos[3]) {
    memset(fake_mem, 0, sizeof fake_mem);
    fake_bump = 0x100;
    fake_scratch_used = 0;
    rb_mem = 0;
    memset(fake_actors, 0, sizeof fake_actors);
    fake_actor_n = 0;
    obj_n = 0; obj_area = 0; brk_n = 0; fbw_n = 0; sock_n = 0; fb_set_n = 0; fb_head = 0;
    brk_pend_n = 0; brk_pend_over = 0; fb_together = false;
    fake_despawn_now_calls = 0; fake_despawn_now_last = 0;
    fake_natural_del_calls = 0; fake_natural_del_last = 0;
    fake_rb_set_transform_calls = 0;
    fake_ev_sent_count = 0;
    fake_sent_obj_n = 0;
    fake_have_ro = false;
    fake_gone_flag = false;
    fake_stasis_actor = 0;
    mb_site.mgr = fake_alloc(8);  // pointer to guest global holding Magnesis manager ptr (0 = none)
    fake_in_world = true;
    fake_is_host = is_host;
    snprintf(fake_area_name, sizeof fake_area_name, "%s", area);
    fake_pinfo = fake_alloc(0x100);
    fake_player_actor = fake_alloc(0x100);
    ST64(fake_pinfo + 0x60, fake_player_actor);
    memcpy((void *)(uintptr_t)(fake_pinfo + 0x88), me_pos, 12);
    memset(&fake_remote_state, 0, sizeof fake_remote_state);
    fake_remote_state.flags = COOP_FLAG_IN_WORLD;
    fake_remote_state.area = crc_of(area);
    memcpy(fake_remote_state.pos, partner_pos, 12);
    fake_remote_age = 0.02;
    fake_world_players_mask = is_host ? 2u : 1u;  // host sees guest 1; guest sees host 0
    // Advance clock cleanly well past previous scan timers (static scan_ns / look_ns inside objects.inc)
    fake_now_ns += 60000000000ull;
}

static struct FakeActor *make_actor(const char *name, uint32_t hash, const float pos[3],
                                    bool with_rb, int32_t life, bool with_mo, uint32_t mo_flags) {
    assert(fake_actor_n < FAKE_ACTORS_MAX);
    struct FakeActor *fa = &fake_actors[fake_actor_n++];
    memset(fa, 0, sizeof *fa);
    fa->used = true;
    snprintf(fa->name, sizeof fa->name, "%s", name);
    fa->hash = hash;
    fa->unit_id = (uint32_t)(100 + fake_actor_n);
    fa->natural_delete_ok = true;
    fa->actor = fake_alloc(0x1000);
    fa->unit = fake_alloc(0x40);
    fa->vt = fake_alloc(0x400);
    ST64(fa->actor, fa->vt);
    ST32(fa->actor + PROC_ID, fa->unit_id);
    ST8(fa->actor + PROC_STATE, 1);
    ST64(fa->actor + PROC_UNIT, fa->unit);
    ST32(fa->unit + UNIT_ID, fa->unit_id);
    ST64(fa->unit + UNIT_ACTOR, fa->actor);
    float m[12] = {1, 0, 0, pos[0], 0, 1, 0, pos[1], 0, 0, 1, pos[2]};
    memcpy((void *)(uintptr_t)(fa->actor + ACTOR_MTX), m, sizeof m);
    if (life > 0) {
        ST64(fa->vt + A_ACTOR_LIFE_VF, FAKE_LIFE_VF_ADDR);
        fa->life_addr = fa->actor + 0x848;
        ST32(fa->life_addr, (uint32_t)life);
    }
    if (with_mo) {
        fa->mo = fake_alloc(0x40);
        ST32(fa->mo, mo_flags);
        ST64(fa->actor + ACTOR_MAPOBJ, fa->mo);
    }
    if (with_rb) {
        fa->pi = fake_alloc(0x100);
        fa->body = fake_alloc(0x200);
        fa->rb = fake_alloc(0x100);
        ST64(fa->actor + 0x190, fa->pi);
        ST64(fa->pi + 0x78, fa->body);
        ST64(fa->body, RIGID_BODY_VT);
        ST64(fa->body + 0x18, fa->rb);
        ST64(fa->rb + 0x78, fa->body);
        memcpy((void *)(uintptr_t)(fa->body + 0x1a0), pos, 12);
        float q[4] = {0, 0, 0, 1};
        memcpy((void *)(uintptr_t)(fa->body + 0x1d0), q, 16);
    }
    return fa;
}

static void move_actor_pos(struct FakeActor *fa, const float pos[3]) {
    float m[12] = {1, 0, 0, pos[0], 0, 1, 0, pos[1], 0, 0, 1, pos[2]};
    memcpy((void *)(uintptr_t)(fa->actor + ACTOR_MTX), m, sizeof m);
    if (fa->body) memcpy((void *)(uintptr_t)(fa->body + 0x1a0), pos, 12);
}

static void tick(Cpu *c, uint64_t dt_ns) {
    fake_now_ns += dt_ns;
    objects_frame(c);
}

static void test_brk_unload_vs_real_break(void) {
    Cpu c;
    memset(&c, 0, sizeof c);
    float me[3] = {0, 0, 0}, partner[3] = {5, 0, 0};
    reset_env("MainField", false, me, partner);

    // 1) Mineral 33 m away vanishes with life untouched -> LOD unload, NOT sent.
    float p_far[3] = {33, 0, 0};
    struct FakeActor *m1 = make_actor("Obj_Mineral_A_01", 2316418109u, p_far, false, 1, true, 0x08000883u);
    tick(&c, 100000000ull);  // area init
    tick(&c, 100000000ull);  // walk_actors discovers m1
    assert(brk_n == 1);
    tick(&c, 1200000000ull);  // > 1 s so fresh=true and life_at sampled
    assert(brks[0].life_at == m1->life_addr && brks[0].life_first == 1);
    // Unload without dropping life
    ST8(m1->actor + PROC_STATE, 3);
    tick(&c, 50000000ull);
    tick(&c, 350000000ull);  // flush window passes
    assert(fake_ev_sent_count == 0);
    assert(!fb_has(2316418109u));

    // 2) Mineral 20 m away gets bombed/arrowed (life drops 1 -> 0) and vanishes -> SENT, and NOT added to fb_set!
    float p_bomb[3] = {20, 0, 0};
    struct FakeActor *m2 = make_actor("Obj_Mineral_A_01", 135474329u, p_bomb, false, 1, true, 0x08000883u);
    tick(&c, 1500000000ull);  // look_ns fires, discovers m2
    assert(brk_n == 1);
    tick(&c, 1200000000ull);  // fresh=true, life_first=1
    ST32(m2->life_addr, 0);
    ST8(m2->actor + PROC_STATE, 3);
    tick(&c, 50000000ull);
    tick(&c, 350000000ull);
    assert(fake_ev_sent_count == 1);
    assert(fake_ev_last_type == EV_OBJ);
    EvObj ev;
    memcpy(&ev, fake_ev_last_data, sizeof ev);
    assert(ev.hash == 135474329u && ev.kind == EV_OBJ_GONE && ev.pad == 1);
    // Crucial: our own break must NOT poison fb_set (default ONEWORLD=0)!
    assert(!fb_has(135474329u));

    // 3) Mineral right next to Link (2 m) vanishes even without prior hit -> SENT.
    float p_near[3] = {2, 0, 0};
    struct FakeActor *m3 = make_actor("Obj_MineralBury_A_01", 3387453617u, p_near, false, 1, true, 0x08000883u);
    tick(&c, 1500000000ull);
    assert(brk_n == 1);
    tick(&c, 1200000000ull);
    ST8(m3->actor + PROC_STATE, 3);
    tick(&c, 50000000ull);
    tick(&c, 350000000ull);
    assert(fake_ev_sent_count == 2);
    assert(!fb_has(3387453617u));

    // 4) Lifeless breakable 50 m from us (partner standing next to it) unloads -> NOT sent by us!
    float partner_far[3] = {50, 0, 0};
    reset_env("MainField", false, me, partner_far);
    float p_by_partner[3] = {50, 0, 0};
    struct FakeActor *m4 = make_actor("Obj_Mineral_A_01", 44445555u, p_by_partner, false, 0, true, 0x08000883u);
    tick(&c, 100000000ull);
    tick(&c, 100000000ull);
    assert(brk_n == 1);
    tick(&c, 1200000000ull);
    ST8(m4->actor + PROC_STATE, 3);
    tick(&c, 50000000ull);
    tick(&c, 350000000ull);
    assert(fake_ev_sent_count == 0);
    puts("PASS: test_brk_unload_vs_real_break");
}

static void test_brk_despawn_natural_and_lod_defer(void) {
    Cpu c;
    memset(&c, 0, sizeof c);
    float me[3] = {0, 0, 0}, partner[3] = {5, 0, 0};
    reset_env("MainField", false, me, partner);

    // Kibako crate (brk_delete_only=true) currently mid-LOD-swap (0x0820028b: 0x200200 set, 0x800 clear).
    float p[3] = {10, 0, 0};
    struct FakeActor *crate = make_actor("KibakoZora_Contain_01", 152692347u, p, true, 1, true, 0x0820028bu);
    tick(&c, 100000000ull);
    tick(&c, 100000000ull);
    assert(obj_n == 1);

    // Partner breaks crate -> EV_OBJ_GONE arrives while mid-LOD-swap.
    EvObj ev;
    memset(&ev, 0, sizeof ev);
    ev.hash = 152692347u; ev.kind = EV_OBJ_GONE; ev.rot[3] = 1.0f; ev.pad = 1;
    objects_ev(&c, (const uint8_t *)&ev, (int)sizeof ev);
    // Must DEFER (neither A_NATURAL_DELETE nor raw despawn_now called during LOD swap!)
    assert(fake_natural_del_calls == 0);
    assert(fake_despawn_now_calls == 0);
    assert(obj_n == 1 && objs[0].kill_ns != 0 && objs[0].kill_despawn);
    // Even after a retry tick while still mid-LOD-swap, still deferred!
    tick(&c, 300000000ull);
    assert(fake_natural_del_calls == 0);
    assert(fake_despawn_now_calls == 0);
    assert(obj_n == 1);

    // MapObject finishes LOD swap (0x08000883: 0x800 set, 0x200200 clear) -> A_NATURAL_DELETE called!
    ST32(crate->mo, 0x08000883u);
    tick(&c, 300000000ull);
    assert(fake_natural_del_calls == 1 && fake_natural_del_last == crate->actor);
    assert(fake_despawn_now_calls == 0);
    assert((LD32(crate->mo) & 0x100000u) != 0);
    assert(obj_n == 0);

    // Non-map-object actor falls back cleanly to despawn_now().
    struct FakeActor *dyn = make_actor("Kibako_Contain_01", 77778888u, p, true, 1, false, 0);
    tick(&c, 1500000000ull);
    assert(obj_n == 1);
    ev.hash = 77778888u;
    objects_ev(&c, (const uint8_t *)&ev, (int)sizeof ev);
    assert(fake_despawn_now_calls == 1 && fake_despawn_now_last == dyn->actor);
    assert(obj_n == 0);
    puts("PASS: test_brk_despawn_natural_and_lod_defer");
}

static void test_farbrk_respects_inflight_kill_ns(void) {
    Cpu c;
    memset(&c, 0, sizeof c);
    float me[3] = {0, 0, 0}, partner[3] = {5, 0, 0};
    reset_env("MainField", false, me, partner);

    float p[3] = {8, 0, 0};
    struct FakeActor *ore = make_actor("Obj_Mineral_A_01", 94427902u, p, false, 1, true, 0x08000883u);
    tick(&c, 100000000ull);
    tick(&c, 2200000000ull);  // both objects_frame and farbrk_frame discover ore
    assert(brk_n == 1 && fbw_n == 1);

    // Remote break arrives while together: writes life=0 and sets kill_ns = now + 1.5 s.
    EvObj ev;
    memset(&ev, 0, sizeof ev);
    ev.hash = 94427902u; ev.kind = EV_OBJ_GONE; ev.rot[3] = 1.0f; ev.pad = 1;
    objects_ev(&c, (const uint8_t *)&ev, (int)sizeof ev);
    assert(LD32(ore->life_addr) == 0);
    assert(brks[0].kill_ns != 0 && !brks[0].kill_despawn);
    assert(fake_natural_del_calls == 0 && fake_despawn_now_calls == 0);

    // Next frames (< 1.5 s): farbrk_frame must NOT prematurely remove ore while life=0 break runs!
    tick(&c, 600000000ull);
    tick(&c, 600000000ull);
    assert(fake_natural_del_calls == 0 && fake_despawn_now_calls == 0);
    assert(brk_n == 1);

    // After 1.5 s fallback expires: brk_frame cleans it via A_NATURAL_DELETE (not raw despawn_now).
    tick(&c, 500000000ull);
    assert(fake_natural_del_calls == 1 && fake_natural_del_last == ore->actor);
    assert(fake_despawn_now_calls == 0);
    assert(brk_n == 0);
    puts("PASS: test_farbrk_respects_inflight_kill_ns");
}

static void test_shrine_stoneball_host_fast_settle_guest_calm(void) {
    assert(obj_is_shrine_hazard("DgnObj_StoneBall_005"));
    assert(obj_is_shrine_hazard("DgnObj_IronBall_01"));
    assert(obj_is_shrine_hazard("RockRoll_A"));
    assert(!obj_is_socket_ball("DgnObj_StoneBall_005"));
    assert(!obj_is_socket_ball("DgnObj_IronBall_01"));
    assert(!obj_is_socket_ball("DgnObj_SpikeBall_01"));
    assert(obj_is_socket_ball("DgnObj_AncientBall_03"));
    assert(obj_is_socket_ball("AncientBall"));

    Cpu c;
    memset(&c, 0, sizeof c);
    float me[3] = {0, 0, 0}, partner[3] = {2, 0, 0};

    // 1) Host in Dungeon005: newly-spawned rolling StoneBall is claimed after 0.25 s (not 3.0 s!).
    reset_env("CDungeon/Dungeon005", true, me, partner);
    float p0[3] = {0, 20, -30};
    struct FakeActor *b_host = make_actor("DgnObj_StoneBall_005", 2364289422u, p0, true, 0, false, 0);
    tick(&c, 100000000ull);  // area init
    tick(&c, 100000000ull);  // discovers b_host
    assert(obj_n == 1 && objs[0].shrine_hazard && objs[0].owner == 0);
    // Advance 0.30 s (> OBJ_HAZARD_SETTLE_NS=0.25s, << OBJ_SETTLE_NS=3.0s) and roll 1 m
    float p1[3] = {0, 19.5f, -29.0f};
    move_actor_pos(b_host, p1);
    tick(&c, 300000000ull);
    assert(objs[0].owner == 1 && objs[0].gen == 1);
    assert(fake_sent_obj_n == 1 && fake_sent_objs[0].hash == 2364289422u);

    // 2) Guest in Dungeon005: unowned rolling StoneBall 20 m away must NOT be claimed passively!
    reset_env("CDungeon/Dungeon005", false, me, partner);
    struct FakeActor *b_guest = make_actor("DgnObj_StoneBall_005", 2364289422u, p0, true, 0, false, 0);
    tick(&c, 100000000ull);
    tick(&c, 100000000ull);
    assert(obj_n == 1 && objs[0].shrine_hazard);
    tick(&c, 3500000000ull);  // > 3 s settled
    float p2[3] = {0, 15.0f, -20.0f};
    move_actor_pos(b_guest, p2);
    tick(&c, 100000000ull);
    assert(objs[0].owner == 0);  // guest stays calm, waits for host!

    // 3) Guest freezes that StoneBall with Stasis -> immediate takeover!
    fake_stasis_actor = b_guest->actor;
    tick(&c, 50000000ull);
    assert(objs[0].owner == 1 && objs[0].stasis);
    puts("PASS: test_shrine_stoneball_host_fast_settle_guest_calm");
}

static void test_shrine_hazard_stale_pit_pose_rejected(void) {
    Cpu c;
    memset(&c, 0, sizeof c);
    float me[3] = {0, 0, 0}, partner[3] = {2, 0, 0};
    reset_env("CDungeon/Dungeon005", false, me, partner);

    // Newborn StoneBall spawned at top of ramp (y = 20).
    float p_top[3] = {0, 20, -30};
    make_actor("DgnObj_StoneBall_005", 1658998946u, p_top, true, 0, false, 0);
    // Host's cached pose from previous boulder dying in pit (age = 0.50 s > OBJ_FRESH_CLAIM_S=0.35s).
    fake_have_ro = true;
    memset(&fake_ro, 0, sizeof fake_ro);
    fake_ro.hash = 1658998946u; fake_ro.gen = 2; fake_ro.flags = COOP_OBJ_OWNED; fake_ro.pid = 0;
    fake_ro.pos[0] = 0; fake_ro.pos[1] = -60; fake_ro.pos[2] = 20;
    fake_ro.rot[3] = 1.0f;
    fake_ro.vel[1] = -8.0f;
    fake_ro_age = 0.50;

    tick(&c, 100000000ull);
    tick(&c, 100000000ull);
    assert(obj_n == 1);
    // Must REJECT the stale pit pose (stays owner 0, never teleported to y=-60)!
    assert(objs[0].owner == 0);
    assert(fake_rb_set_transform_calls == 0);

    // Once Host sends a FRESH pose (age = 0.05 s < 0.35 s), Guest adopts and follows it.
    fake_ro.pos[0] = 0; fake_ro.pos[1] = 19; fake_ro.pos[2] = -28;
    fake_ro.vel[0] = 0; fake_ro.vel[1] = -1; fake_ro.vel[2] = 4;
    fake_ro_age = 0.05;
    tick(&c, 50000000ull);
    assert(objs[0].owner == 2);
    assert(fake_rb_set_transform_calls == 1);

    // Host's boulder despawns in pit -> stops sending -> age reaches 0.60 s (> OBJ_HAZARD_STALE_S=0.50s):
    // Guest lets go instead of dragging it to the pit for 1.5 s!
    fake_ro_age = 0.60;
    tick(&c, 50000000ull);
    assert(objs[0].owner == 0);
    puts("PASS: test_shrine_hazard_stale_pit_pose_rejected");
}

static void test_socket_drop_and_recent_motion_no_pingpong(void) {
    Cpu c;
    memset(&c, 0, sizeof c);
    float me[3] = {20, 0, 0}, partner[3] = {0, 0, 0};
    reset_env("CDungeon/Dungeon005", false, me, partner);

    // 1) StoneBall matching Host's resting pose must NOT be lifted +0.4 m.
    float p_sb[3] = {0, 5, 0};
    make_actor("DgnObj_StoneBall_005", 999111u, p_sb, true, 0, false, 0);
    fake_have_ro = true;
    memset(&fake_ro, 0, sizeof fake_ro);
    fake_ro.hash = 999111u; fake_ro.gen = 1; fake_ro.flags = COOP_OBJ_OWNED; fake_ro.pid = 0;
    memcpy(fake_ro.pos, p_sb, 12); fake_ro.rot[3] = 1.0f;
    fake_ro_age = 0.05;
    tick(&c, 100000000ull);
    tick(&c, 100000000ull);
    assert(obj_n == 1 && objs[0].owner == 2 && objs[0].matched);
    assert(fake_rb_set_transform_calls == 0);  // no +0.4 m lift on StoneBall!

    // 2) AncientBall matching Host's resting pose DOES lift +0.4 m, and rolling 0.35 m during drop settle
    //    updates o->rest so calm expiry does NOT trigger a false takeover!
    reset_env("CDungeon/Dungeon005", false, me, partner);
    float p_ab[3] = {0, 5, 0};
    struct FakeActor *ab = make_actor("DgnObj_AncientBall_03", 1319290744u, p_ab, true, 0, false, 0);
    fake_have_ro = true;
    memset(&fake_ro, 0, sizeof fake_ro);
    fake_ro.hash = 1319290744u; fake_ro.gen = 1; fake_ro.flags = COOP_OBJ_OWNED; fake_ro.pid = 0;
    memcpy(fake_ro.pos, p_ab, 12); fake_ro.rot[3] = 1.0f;
    fake_ro_age = 0.05;
    tick(&c, 100000000ull);
    tick(&c, 100000000ull);
    assert(obj_n == 1 && objs[0].owner == 2 && objs[0].matched);
    assert(fake_rb_set_transform_calls == 1);
    assert(fabsf(fake_rb_last_pos[1] - 5.4f) < 0.01f);  // +0.4 m drop ran on AncientBall!
    // Ball settles 0.35 m aside inside the calm window -> rest updates to new spot
    float p_landed[3] = {0.35f, 5.0f, 0};
    move_actor_pos(ab, p_landed);
    tick(&c, 500000000ull);
    // Advance past calm (1.5 s) + settle (3.0 s)
    tick(&c, 3500000000ull);
    // Still resting at p_landed: no false takeover from its own +0.4 m drop!
    assert(objs[0].owner == 2);

    // 3) AncientBall rolling from Host's Stasis launch hits a momentary ro.vel=0 frame while Guest is 20 m away:
    //    recent motion (ro_move_ns < 3 s) blocks distant takeover!
    fake_ro.pos[0] = 2.0f; fake_ro.vel[0] = 4.0f;
    tick(&c, 50000000ull);
    assert(objs[0].owner == 2 && !objs[0].matched && objs[0].ro_move_ns != 0);
    // 0.5 s later, Host's velocity momentarily reads 0 while Guest's copy drifted 0.8 m off o->put
    fake_ro.vel[0] = 0.0f;
    float p_drift[3] = {objs[0].put[0] + 0.8f, objs[0].put[1], objs[0].put[2]};
    move_actor_pos(ab, p_drift);
    tick(&c, 500000000ull);
    assert(objs[0].owner == 2);  // NOT stolen from 20 m away!

    // 4) After > 3.5 s of resting (ro_move_ns expired), Host slowly nudges their copy without vel >= 0.05:
    //    Guest un-matches and follows Host instead of falsely stealing ownership while Guest's copy stayed still.
    move_actor_pos(ab, fake_ro.pos);
    tick(&c, 3600000000ull);  // matched & ro_move_ns expired
    assert(objs[0].owner == 2 && objs[0].matched);
    tick(&c, 1600000000ull);  // drop_settle_ns finished
    fake_ro.pos[0] += 1.0f;
    tick(&c, 50000000ull);
    assert(objs[0].owner == 2 && !objs[0].matched);
    tick(&c, 50000000ull);
    assert(objs[0].owner == 2 && fabsf(fake_rb_last_pos[0] - fake_ro.pos[0]) < 0.05f);

    // 5) Once resting again, Guest's bomb/arrow moving it > 0.6 m CAN take over!
    move_actor_pos(ab, fake_ro.pos);
    tick(&c, 50000000ull);  // matched again
    tick(&c, 1600000000ull);  // drop_settle_ns finished
    float p_bombed[3] = {fake_ro.pos[0] + 0.8f, fake_ro.pos[1], fake_ro.pos[2]};
    move_actor_pos(ab, p_bombed);
    tick(&c, 50000000ull);
    assert(objs[0].owner == 1);  // legitimate remote-bomb/arrow move on a resting orb still takes over!
    puts("PASS: test_socket_drop_and_recent_motion_no_pingpong");
}

// A barrel that still creeps on the owner's side (0.05..0.15 m/s) and that our bomb / arrow moves from 20 m away is ours:
// the 3 s "still moving" memory is for what rolls by itself in a shrine only (test_fast_shrine part 3, 2026-11-10).
// (Shrines only: in the overworld RIVERFLOAT already blocks this claim, before PR #154 too.)
static void test_creeping_barrel_claimed_from_afar(const char *area) {
    Cpu c;
    memset(&c, 0, sizeof c);
    float me[3] = {20, 0, 0}, partner[3] = {0, 0, 0}, p[3] = {0, 5, 0};
    reset_env(area, false, me, partner);
    struct FakeActor *b = make_actor("Barrel", 777001u, p, true, 0, false, 0);
    fake_have_ro = true;
    memset(&fake_ro, 0, sizeof fake_ro);
    fake_ro.hash = 777001u; fake_ro.gen = 1; fake_ro.flags = COOP_OBJ_OWNED; fake_ro.pid = 0;
    memcpy(fake_ro.pos, p, 12); fake_ro.rot[3] = 1.0f;
    fake_ro_age = 0.05;
    tick(&c, 100000000ull);
    tick(&c, 100000000ull);
    assert(obj_n == 1 && objs[0].owner == 2 && objs[0].matched);
    tick(&c, 5000000000ull);  // (settled and calm)
    assert(objs[0].owner == 2 && objs[0].matched);
    // it creeps there and our player's bomb throws our copy 0.8 m aside in the same frame
    fake_ro.vel[0] = 0.08f;
    float blown[3] = {0.8f, 5.0f, 0};
    move_actor_pos(b, blown);
    tick(&c, 50000000ull);
    assert(objs[0].owner == 1);
    printf("PASS: test_creeping_barrel_claimed_from_afar (%s)\n", area);
}

static void test_farbrk_apart_lod_defer_and_natural_delete(void) {
    Cpu c;
    memset(&c, 0, sizeof c);
    float me[3] = {0, 0, 0}, partner_far[3] = {500, 0, 0};  // apart (> 120 m in MainField)
    reset_env("MainField", false, me, partner_far);

    // Remote break arrives while apart -> added to fb_set.
    EvObj ev;
    memset(&ev, 0, sizeof ev);
    ev.hash = 3958675968u; ev.kind = EV_OBJ_GONE; ev.rot[3] = 1.0f; ev.pad = 1;
    objects_ev(&c, (const uint8_t *)&ev, (int)sizeof ev);
    assert(fb_has(3958675968u));

    // Later, that mineral loads around us in mid-LOD-swap (0x0820028b).
    float p[3] = {55, 0, 0};
    struct FakeActor *ore = make_actor("Obj_MineralBury_A_01", 3958675968u, p, false, 1, true, 0x0820028bu);
    tick(&c, 100000000ull);  // area init
    tick(&c, 2200000000ull);  // farbrk_frame scans & discovers ore
    assert(fbw_n == 1);
    tick(&c, 600000000ull);  // > 0.5 s: triggers fb_has -> deferred because mid-LOD-swap!
    assert(fake_natural_del_calls == 0 && fake_despawn_now_calls == 0);
    assert(fbw_n == 1);

    // MapObject finishes LOD swap (0x08000883) -> natural death 0x7001524598 cleans it up!
    ST32(ore->mo, 0x08000883u);
    tick(&c, 300000000ull);
    assert(fake_natural_del_calls == 1 && fake_natural_del_last == ore->actor);
    assert(fake_despawn_now_calls == 0);
    assert((LD32(ore->mo) & 0x100000u) != 0);
    assert(fbw_n == 0);
    puts("PASS: test_farbrk_apart_lod_defer_and_natural_delete");
}

static void test_moving_socket_seating_dungeon061(void) {
    Cpu c;
    memset(&c, 0, sizeof c);
    float me[3] = {-15, 7, 15}, partner[3] = {-17, 7, 15};
    reset_env("CDungeon/Dungeon061", true, me, partner);  // Host observing Guest's ball

    // Local AncientBallSwitch2 moving on RailLift at +2.0 m/s along X
    float s_pos[3] = {0.0f, 10.0f, 0.0f};
    struct FakeActor *sock = make_actor("AncientBallSwitch2", 555001u, s_pos, false, 0, false, 0);
    float b_pos[3] = {0.0f, 10.5f, 0.0f};
    struct FakeActor *ball = make_actor("AncientBall", 2220482022u, b_pos, true, 0, false, 0);

    // Guest owns the ball, sitting in Guest's RailLift socket which lags Host's by 0.35 m
    fake_have_ro = true;
    memset(&fake_ro, 0, sizeof fake_ro);
    fake_ro.hash = 2220482022u; fake_ro.gen = 3; fake_ro.flags = COOP_OBJ_OWNED; fake_ro.pid = 2;
    fake_ro.rot[3] = 1.0f;
    fake_ro.vel[0] = 2.0f;
    fake_ro_age = 0.04;

    // Advance in 100 ms steps while both RailLift and remote ball move at +2.0 m/s (with 0.35 m phase offset)
    for (int step = 0; step < 7; step++) {
        s_pos[0] += 0.2f;
        move_actor_pos(sock, s_pos);
        fake_ro.pos[0] = s_pos[0] - 0.35f;
        fake_ro.pos[1] = s_pos[1] + 0.3f;
        fake_ro.pos[2] = s_pos[2];
        tick(&c, 100000000ull);
    }
    assert(obj_n == 1 && sock_n == 1);
    assert(objs[0].owner == 2 && objs[0].sock_actor == sock->actor);
    // Seated directly centered over LOCAL socket X/Z (not remote's -0.35 m offset into stone slab!)
    assert(fabsf(fake_rb_last_pos[0] - s_pos[0]) < 0.02f);
    assert(fabsf(fake_rb_last_pos[1] - (s_pos[1] + 0.7f)) < 0.02f);

    // While continuing to ride on the moving RailLift, NO more rb_set_transform calls!
    int calls_after_seat = fake_rb_set_transform_calls;
    for (int step = 0; step < 5; step++) {
        s_pos[0] += 0.2f;
        move_actor_pos(sock, s_pos);
        float local_b[3] = {s_pos[0], s_pos[1] + 0.3f, s_pos[2]};
        move_actor_pos(ball, local_b);
        fake_ro.pos[0] = s_pos[0] - 0.35f;
        tick(&c, 100000000ull);
    }
    assert(objs[0].sock_actor == sock->actor);
    assert(fake_rb_set_transform_calls == calls_after_seat);

    // Remote player knocks/moves the ball 4 m away -> un-seats immediately and resumes following
    fake_ro.pos[0] = s_pos[0] + 4.0f;
    tick(&c, 50000000ull);
    assert(objs[0].sock_actor == 0 && objs[0].owner == 2);
    assert(fake_rb_set_transform_calls > calls_after_seat);
    puts("PASS: test_moving_socket_seating_dungeon061");
}

static void test_hostauth_floating_chest_no_pingpong_and_guest_can_interact(void) {
    Cpu c;
    memset(&c, 0, sizeof c);
    float me[3] = {15, 7, 15}, partner[3] = {-15, 7, 15};
    reset_env("CDungeon/Dungeon061", false, me, partner);  // Guest in shrine, far from chest

    float p0[3] = {-13.0f, 4.1f, 2.1f};
    struct FakeActor *chest = make_actor("TBox_Dungeon_Wood", 3647020470u, p0, true, 0, false, 0);
    tick(&c, 100000000ull);  // discover
    tick(&c, 3500000000ull);  // settled

    // 1) Unowned chest drifts 0.35 m in shrine water on Guest -> HOSTAUTH blocks passive Guest claim!
    float p_drift[3] = {-12.65f, 4.1f, 2.1f};
    move_actor_pos(chest, p_drift);
    tick(&c, 100000000ull);
    assert(objs[0].owner == 0);

    // 2) Host claims chest and sends slowly drifting water pose; Guest's copy drifts 0.7 m off o->put ->
    //    HOSTAUTH blocks passive have_put steal from 20 m away!
    fake_have_ro = true;
    memset(&fake_ro, 0, sizeof fake_ro);
    fake_ro.hash = 3647020470u; fake_ro.gen = 1; fake_ro.flags = COOP_OBJ_OWNED; fake_ro.pid = 0;
    memcpy(fake_ro.pos, p0, 12); fake_ro.rot[3] = 1.0f;
    fake_ro.vel[0] = 0.25f;
    fake_ro_age = 0.04;
    tick(&c, 100000000ull);  // adopt owner=2
    assert(objs[0].owner == 2);
    tick(&c, 1600000000ull);  // calm expired, driven with have_put
    float p_off[3] = {objs[0].put[0] + 0.75f, objs[0].put[1], objs[0].put[2]};
    move_actor_pos(chest, p_off);
    tick(&c, 100000000ull);
    assert(objs[0].owner == 2);  // NOT stolen!

    // 3) After > 1 s of continuous water drift, shrine RIVERFLOAT holds Guest's copy cleanly.
    tick(&c, 1200000000ull);
    assert(objs[0].owner == 2 && objs[0].river_held);

    // 4) Guest swims right up to the chest (< 2.5 m, > 1 m closer than Host) -> Guest CAN take over!
    memcpy((void *)(uintptr_t)(fake_pinfo + 0x88), p0, 12);
    move_actor_pos(chest, p0);
    tick(&c, 100000000ull);
    assert(objs[0].owner == 1 && !objs[0].river_held);
    puts("PASS: test_hostauth_floating_chest_no_pingpong_and_guest_can_interact");
}

// (CHAINED, GitHub PR #158) a board on chains is steered by velocity, never set in place; a loose spike ball still is.
static void test_shrine_chained_steered_by_velocity(void) {
    assert(obj_is_chained("DgnObj_BoardIron_E", 1u) && obj_is_chained("DgnObj_HangedLamp_A", 2u));
    assert(obj_is_chained("DgnObj_SpikeBall_B", 311477207u) && !obj_is_chained("DgnObj_SpikeBall_B", 7u));
    assert(!obj_is_chained("DgnObj_BoardIron_D", 2392873530u) && !obj_is_chained("DgnObj_DoorIron_A", 3u));
    Cpu c;
    memset(&c, 0, sizeof c);
    float me[3] = {20, 0, 0}, partner[3] = {0, 0, 0}, p[3] = {0, 5, 0};
    for (int loose = 0; loose < 2; loose++) {
        reset_env("CDungeon/Dungeon058", false, me, partner);
        uint32_t h = loose ? 7u : 4166417922u;
        make_actor(loose ? "DgnObj_SpikeBall_B" : "DgnObj_BoardIron_E", h, p, true, 0, false, 0);
        fake_have_ro = true;
        memset(&fake_ro, 0, sizeof fake_ro);
        fake_ro.hash = h, fake_ro.gen = 1, fake_ro.flags = COOP_OBJ_OWNED;
        fake_ro.pos[0] = 0.5f, fake_ro.pos[1] = 5;
        fake_ro.rot[1] = 0.0998334f, fake_ro.rot[3] = 0.9950042f;  // 0.2 rad about +y
        fake_ro_age = 0;
        fake_rb_set_angvel_calls = 0;
        tick(&c, 100000000ull);
        tick(&c, 100000000ull);
        assert(obj_n == 1 && objs[0].owner == 2);
        if (loose) {
            assert(fake_rb_set_transform_calls > 0 && fake_rb_set_angvel_calls == 0);
        } else {
            assert(fake_rb_set_transform_calls == 0 && !objs[0].have_put);
            assert(fabsf(fake_rb_last_linvel[0] - 0.5f * OBJ_CHAIN_GAIN) < 0.01f);
            fake_ro.pos[0] = 50.0f;  // a reset far away: set in place once
            tick(&c, 50000000ull);
            assert(fake_rb_set_transform_calls == 1);
        }
    }
    const float id[4] = {0, 0, 0, 1}, y[4] = {0, 0.0998334f, 0, 0.9950042f}, ny[4] = {0, -0.0998334f, 0, -0.9950042f};
    float w[3];
    quat_steer(id, y, 8.0f, 6.0f, w);
    assert(fabsf(w[1] - 1.6f) < 0.01f && fabsf(w[0]) < 1e-5f && fabsf(w[2]) < 1e-5f);
    quat_steer(id, ny, 8.0f, 6.0f, w);  // (the same turn, other sign)
    assert(fabsf(w[1] - 1.6f) < 0.01f);
    quat_steer(y, id, 100.0f, 6.0f, w);
    assert(fabsf(w[1] + 6.0f) < 0.01f);  // capped, back the other way
    puts("PASS: test_shrine_chained_steered_by_velocity");
}

// The rune manager's +0x318 is a component of the held actor, +0x320 its body wrapper: that one takes the object over.
static void test_magnesis_takes_over(void) {
    Cpu c;
    memset(&c, 0, sizeof c);
    float me[3] = {5, 0, 0}, partner[3] = {0, 0, 0}, p[3] = {0, 5, 0};
    reset_env("CDungeon/Dungeon058", false, me, partner);
    struct FakeActor *b = make_actor("DgnObj_BoardIron_E", 4166417922u, p, true, 0, false, 0);
    fake_have_ro = true;
    memset(&fake_ro, 0, sizeof fake_ro);
    fake_ro.hash = 4166417922u, fake_ro.gen = 3, fake_ro.flags = COOP_OBJ_OWNED;
    memcpy(fake_ro.pos, p, 12), fake_ro.rot[3] = 1;
    fake_ro_age = 0.05;
    tick(&c, 100000000ull);
    tick(&c, 100000000ull);
    assert(obj_n == 1 && objs[0].owner == 2);
    uint64_t mgr = fake_alloc(0x400), comp = fake_alloc(0x40);
    ST64(mb_site.mgr, mgr);
    ST64(mgr + 0x318, comp), ST64(mgr + 0x320, b->rb);
    tick(&c, 16000000ull);
    assert(objs[0].owner == 2);  // (aiming only: not connected)
    ST8(mgr + 0x331, 1);
    tick(&c, 16000000ull);
    assert(objs[0].owner == 1 && objs[0].gen == 4);
    fake_ro.gen = 9;
    tick(&c, 16000000ull);
    assert(objs[0].owner == 1);  // kept while we hold it
    ST8(mgr + 0x331, 0), ST64(mgr + 0x318, 0);
    tick(&c, 16000000ull);
    assert(objs[0].owner == 2);  // let go: a newer claim of theirs counts again
    puts("PASS: test_magnesis_takes_over");
}

int main(void) {
    test_brk_unload_vs_real_break();
    test_brk_despawn_natural_and_lod_defer();
    test_farbrk_respects_inflight_kill_ns();
    test_farbrk_apart_lod_defer_and_natural_delete();
    test_shrine_stoneball_host_fast_settle_guest_calm();
    test_shrine_hazard_stale_pit_pose_rejected();
    test_socket_drop_and_recent_motion_no_pingpong();
    test_creeping_barrel_claimed_from_afar("CDungeon/Dungeon005");
    test_moving_socket_seating_dungeon061();
    test_hostauth_floating_chest_no_pingpong_and_guest_can_interact();
    test_shrine_chained_steered_by_velocity();
    test_magnesis_takes_over();
    puts("ALL OBJECTS TESTS PASSED");
    return 0;
}
