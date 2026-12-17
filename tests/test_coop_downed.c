// Unit tests for downed slide-stop and revive reliability (runtime/coop/downed.inc).
// Exercises the real downed.inc implementation against synthetic guest memory without game assets or sockets.
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "control_cells.h"
#include "coop_net.h"

#define RT_ON_RESET(fn) static void fn(void)
#define LOG(...) ((void)0)
#define RIGID_BODY_VT 0x7001b87b20ull

typedef struct {
    uint64_t x[31];
} Cpu;

static uint8_t fake_mem[262144];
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

static uint8_t LD8(uint64_t a) { return *(const uint8_t *)(uintptr_t)a; }
static void ST8(uint64_t a, uint8_t v) { *(uint8_t *)(uintptr_t)a = v; }
static uint32_t LD32(uint64_t a) { uint32_t v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static void ST32(uint64_t a, uint32_t v) { memcpy((void *)(uintptr_t)a, &v, 4); }
static uint64_t LD64(uint64_t a) { uint64_t v; memcpy(&v, (const void *)(uintptr_t)a, 8); return v; }
static void ST64(uint64_t a, uint64_t v) { memcpy((void *)(uintptr_t)a, &v, 8); }
static void STF(uint64_t a, float v) { memcpy((void *)(uintptr_t)a, &v, 4); }

static bool starts(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }
static bool env_on(const char *name, int *cache) {
    if (*cache < 0) {
        const char *v = getenv(name);
        *cache = !(v && !strcmp(v, "0"));
    }
    return *cache != 0;
}
static bool look_on(const char *name) {
    const char *v = getenv(name);
    return !(v && !strcmp(v, "0"));
}

static uint64_t fake_now_ns = 10000000000ull;
uint64_t plat_now_ns(void) { return fake_now_ns; }

static struct { int coop_revive, coop_respawn; } g_settings = {COOP_REVIVE_WINDOW, COOP_RESPAWN_PARTNER};
static struct { uint64_t event_mgr; } g_site;
static struct { bool pending; uint64_t died_ns; } revive;
static void revive_died(uint64_t now) { revive.pending = true, revive.died_ns = now; }

struct RemoteAv {
    uint64_t actor;
    int pid;
    bool partner, fresh;
    CoopState rs;
};
static struct RemoteAv rav[COOP_MAX_PLAYERS];
static int rav_n;

static uint64_t fake_pinfo;
static uint32_t fake_area = 0x12345678u;
static bool fake_in_world = true;
static bool fake_in_event = false;
static uint64_t fake_buttons = 0;
static int fake_my_id = 1;
static char fake_player_as[64] = "Wait";

static uint64_t player_info_ptr(void) { return fake_pinfo; }
static uint32_t local_area(char *out, size_t cap) {
    if (out && cap) out[0] = 0;
    return fake_area;
}
static bool local_in_world(void) { return fake_in_world; }
static bool framepace_in_event(void) { return fake_in_event; }
uint64_t input_buttons_now(void) { return fake_buttons; }

bool coop_net_on(void) { return true; }
int coop_net_my_id(void) { return fake_my_id; }
int coop_net_revive(void) { return g_settings.coop_revive; }
int coop_net_respawn(void) { return g_settings.coop_respawn; }
void coop_net_set_revive(int mode) { (void)mode; }
void coop_net_set_respawn(int mode) { (void)mode; }

static int sent_ev_count;
static CoopRevive sent_evs[16];
bool coop_net_send_event(uint16_t type, const void *data, int len) {
    if (type == COOP_EV_REVIVE && len == (int)sizeof(CoopRevive) && sent_ev_count < 16)
        memcpy(&sent_evs[sent_ev_count++], data, sizeof(CoopRevive));
    return true;
}
bool coop_revive_ok(const CoopRevive *e) {
    if (e->what < COOP_REVIVE_EV_DOWNED || e->what > COOP_REVIVE_EV_DIE || e->pad) return false;
    if (e->what == COOP_REVIVE_EV_REVIVE && e->target >= COOP_MAX_PLAYERS) return false;
    if (e->what == COOP_REVIVE_EV_DOWNED && (e->seconds < 1 || e->seconds > 60)) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 10000.0f) return false;
    return true;
}

static void as_name_slot(Cpu *c, uint64_t actor, int slot, char *out, size_t cap) {
    (void)c;
    (void)actor;
    (void)slot;
    snprintf(out, cap, "%s", fake_player_as);
}
static void play_anim(Cpu *c, uint64_t actor, const char *name, int slot) {
    (void)c;
    (void)actor;
    if (slot == 0) snprintf(fake_player_as, sizeof fake_player_as, "%s", name);
}
static uint64_t fake_as_tm;
static uint64_t as_layer_rec(uint64_t actor, int slot, int layer) {
    (void)actor;
    (void)slot;
    (void)layer;
    return fake_as_tm ? 1 : 0;
}
static uint64_t as_layer_time(Cpu *c, uint64_t rec) {
    (void)c;
    (void)rec;
    return fake_as_tm;
}
static uint64_t fake_pa, fake_mgr, fake_ev_obj, fake_ev_name;
static void set_event(const char *name) {
    if (!name || !name[0]) {
        ST64(fake_mgr + 0x1d2b8, 0);
        return;
    }
    snprintf((char *)(uintptr_t)fake_ev_name, 32, "%s", name);
    ST64(fake_ev_obj + 0x68, fake_ev_name);
    ST64(fake_mgr + 0x1d2b8, fake_ev_obj);
}
static void guest_call(Cpu *c, uint64_t fn) {
    if (fn == 0x7001117818ull) {  // A_EV_ABORT
        (void)c;
        ST64(fake_mgr + 0x1d2b8, 0);
    }
}

// Synthetic player rigid-body velocity and control_cell_player_pos
static uint64_t fake_rb_handle;
static float fake_rb_vel[3];
static int rb_set_linvel_calls;
static bool rb_get_linvel(Cpu *c, uint64_t rb, float out[3]) {
    (void)c;
    if (!rb || rb != fake_rb_handle) return false;
    memcpy(out, fake_rb_vel, 12);
    return true;
}
static void rb_set_linvel(Cpu *c, uint64_t rb, const float v[3]) {
    (void)c;
    if (!rb || rb != fake_rb_handle) return;
    memcpy(fake_rb_vel, v, 12);
    rb_set_linvel_calls++;
}

const ControlCell control_cell_player_pos = {"player.pos", "test", 0, CELL_F32, 3, NULL, 0, NULL};
static double fake_cell_pos[3];
static int cell_set_calls;
bool control_cell_get(const ControlCell *c, double *out) {
    if (c != &control_cell_player_pos) return false;
    memcpy(out, fake_cell_pos, sizeof fake_cell_pos);
    return true;
}
bool control_cell_set(const ControlCell *c, const double *in) {
    if (c != &control_cell_player_pos) return false;
    memcpy(fake_cell_pos, in, sizeof fake_cell_pos);
    cell_set_calls++;
    return true;
}

static bool fake_has_skl_root;
static float fake_skl_root_pos[3];
static bool bone_matrix(Cpu *c, uint64_t actor, const char *bone, float out[12]) {
    (void)c;
    (void)actor;
    if (!fake_has_skl_root || strcmp(bone, "Skl_Root")) return false;
    memset(out, 0, 48);
    out[0] = out[5] = out[10] = 1.0f;
    out[3] = fake_skl_root_pos[0];
    out[7] = fake_skl_root_pos[1];
    out[11] = fake_skl_root_pos[2];
    return true;
}

#include "../runtime/coop/downed.inc"

static void reset_world(void) {
    coop_downed_reset();
    memset(fake_mem, 0, sizeof fake_mem);
    fake_bump = 0;
    fake_now_ns = 10000000000ull;
    g_settings.coop_revive = COOP_REVIVE_WINDOW;
    g_settings.coop_respawn = COOP_RESPAWN_PARTNER;
    revive.pending = false;
    rav_n = 0;
    memset(rav, 0, sizeof rav);
    sent_ev_count = 0;
    fake_in_world = true;
    fake_in_event = false;
    fake_buttons = 0;
    fake_my_id = 1;
    strcpy(fake_player_as, "Wait");
    fake_has_skl_root = false;
    memset(fake_skl_root_pos, 0, sizeof fake_skl_root_pos);
    memset(fake_rb_vel, 0, sizeof fake_rb_vel);
    rb_set_linvel_calls = 0;
    cell_set_calls = 0;

    fake_pinfo = fake_alloc(0x100);
    fake_pa = fake_alloc(0x900);
    fake_mgr = fake_alloc(0x1d400);
    fake_ev_obj = fake_alloc(0x80);
    fake_ev_name = fake_alloc(0x40);
    fake_as_tm = fake_alloc(0x40);
    ST64(fake_pinfo + 0x60, fake_pa);
    ST32(fake_pa + 0x848, 12);

    uint64_t mgr_slot = fake_alloc(16);
    ST64(mgr_slot, fake_mgr);
    g_site.event_mgr = mgr_slot;

    // Player rigid body chain: pa + 0x578 -> +0x80 -> +0x410 (vtable RIGID_BODY_VT) -> +0x18 (rb wrapper, +0x78 == body)
    uint64_t p578 = fake_alloc(0x100);
    uint64_t p80 = fake_alloc(0x500);
    uint64_t body = fake_alloc(0x100);
    uint64_t rb = fake_alloc(0x100);
    ST64(fake_pa + 0x578, p578);
    ST64(p578 + 0x80, p80);
    ST64(p80 + 0x410, body);
    ST64(body, RIGID_BODY_VT);
    ST64(body + 0x18, rb);
    ST64(rb + 0x78, body);
    fake_rb_handle = rb;

    // One live partner nearby so dn_partner_can_help() is true
    uint64_t av = fake_alloc(0x100);
    rav[0].actor = av;
    rav[0].pid = 0;
    rav[0].partner = true;
    rav[0].fresh = true;
    rav[0].rs.flags = COOP_FLAG_IN_WORLD;
    rav[0].rs.area = fake_area;
    rav[0].rs.pos[0] = 5.0f;
    rav[0].rs.pos[1] = 10.0f;
    rav[0].rs.pos[2] = 20.0f;
    rav_n = 1;

    float me[3] = {5.8f, 10.0f, 26.5f};
    memcpy((void *)(uintptr_t)(fake_pinfo + 0x88), me, 12);
    fake_cell_pos[0] = me[0], fake_cell_pos[1] = me[1], fake_cell_pos[2] = me[2];
}

// Test 1: Heavy lethal hit (DamageL -> Fall) on flat ground stops sliding once DamageLStand takes hold.
static void test_downed_stop_slide_on_ground(void) {
    reset_world();
    Cpu cpu = {0};

    // Lethal heavy knockback hit (Demo006_0 fires on the same frame life hits 0 in AS DamageL)
    ST32(fake_pa + 0x848, 0);
    strcpy(fake_player_as, "DamageL");
    set_event("Demo006_0");
    fake_rb_vel[0] = 1.25f, fake_rb_vel[1] = 0.0f, fake_rb_vel[2] = -0.25f;
    downed_frame(&cpu);
    assert(dn.phase == DN_DOWN);

    // 1.0 s later: still in Fall with horizontal knockback velocity on flat floor y = 10.0
    strcpy(fake_player_as, "Fall");
    fake_now_ns += 1000000000ull;
    downed_frame(&cpu);
    assert(!strcmp(fake_player_as, "DamageLStand"));
    assert(rb_set_linvel_calls >= 1);
    assert(fabsf(fake_rb_vel[0]) < 1e-5f && fabsf(fake_rb_vel[2]) < 1e-5f);

    // Two stable-y frames lock the horizontal anchor
    fake_now_ns += 33000000ull;
    downed_frame(&cpu);
    fake_now_ns += 33000000ull;
    downed_frame(&cpu);
    assert(dn.anchor_set);
    double ax = dn.anchor_x, az = dn.anchor_z;

    // Simulate engine character controller trying to drift horizontally across the shrine floor
    fake_cell_pos[0] += 0.35;
    fake_cell_pos[2] -= 0.07;
    fake_cell_pos[1] = 9.99;
    fake_now_ns += 33000000ull;
    downed_frame(&cpu);
    assert(fabs(fake_cell_pos[0] - ax) < 1e-6);
    assert(fabs(fake_cell_pos[2] - az) < 1e-6);
    assert(fabs(fake_cell_pos[1] - 9.99) < 1e-6);  // live y preserved
    assert(cell_set_calls >= 1);
    printf("PASS test_downed_stop_slide_on_ground\n");
}

// Test 2: Mid-air death preserves downward fall speed and does not anchor until Link lands.
static void test_downed_midair_fall_not_frozen(void) {
    reset_world();
    Cpu cpu = {0};

    ST32(fake_pa + 0x848, 0);
    strcpy(fake_player_as, "DamageL");
    set_event("Demo006_0");
    fake_cell_pos[1] = 444.0;
    downed_frame(&cpu);
    assert(dn.phase == DN_DOWN);

    // At +1.0 s, still falling rapidly (-0.4 m per frame, vy = -5.0)
    strcpy(fake_player_as, "Fall");
    fake_rb_vel[0] = 1.5f, fake_rb_vel[1] = -5.0f, fake_rb_vel[2] = -0.5f;
    fake_now_ns += 1000000000ull;
    downed_frame(&cpu);
    assert(fabsf(fake_rb_vel[0]) < 1e-5f && fabsf(fake_rb_vel[2]) < 1e-5f);
    assert(fabsf(fake_rb_vel[1] - (-5.0f)) < 1e-5f);  // downward gravity preserved
    assert(!dn.anchor_set);

    fake_cell_pos[1] = 443.5;
    fake_now_ns += 33000000ull;
    downed_frame(&cpu);
    assert(!dn.anchor_set);

    // Lands at y = 442.0 -> 2 stable frames lock anchor at ground
    fake_cell_pos[1] = 442.0;
    fake_rb_vel[1] = 0.0f;
    fake_now_ns += 33000000ull;
    downed_frame(&cpu);
    fake_now_ns += 33000000ull;
    downed_frame(&cpu);
    fake_now_ns += 33000000ull;
    downed_frame(&cpu);
    assert(dn.anchor_set);
    printf("PASS test_downed_midair_fall_not_frozen\n");
}

// Test 3: Revive checks visible Skl_Root bone position when Havok ragdoll drifts away from PlayerInfo +0x88.
static void test_revive_uses_skl_root_when_ragdoll_drifts(void) {
    reset_world();
    Cpu cpu = {0};

    CoopRevive dn_ev = {COOP_REVIVE_EV_DOWNED, 0, 30, 0, {0.0f, 10.0f, 20.0f}};
    downed_ev((const uint8_t *)&dn_ev, (int)sizeof dn_ev, 0);

    // Partner's PlayerInfo is 6 m away (> 2.5 m), but visible Skl_Root ragdoll torso is 1.2 m away
    rav[0].rs.pos[0] = 0.0f, rav[0].rs.pos[1] = 10.0f, rav[0].rs.pos[2] = 26.5f;
    fake_has_skl_root = true;
    fake_skl_root_pos[0] = 4.8f, fake_skl_root_pos[1] = 10.0f, fake_skl_root_pos[2] = 26.5f;

    fake_buttons = 1ull;  // holding A
    downed_frame(&cpu);
    assert(downed_partner_near(0));
    assert(dn.other[0].hold_ns != 0);

    fake_now_ns += REVIVE_HOLD_NS;
    downed_frame(&cpu);
    assert(sent_ev_count == 1 && sent_evs[0].what == COOP_REVIVE_EV_REVIVE && sent_evs[0].target == 0);
    printf("PASS test_revive_uses_skl_root_when_ragdoll_drifts\n");
}

// Test 4: Hold-reach hysteresis (2.5 m -> 3.2 m) prevents jitter reset; partner stays downed until UP arrives so retry works.
static void test_revive_hysteresis_and_retry(void) {
    reset_world();
    Cpu cpu = {0};

    CoopRevive dn_ev = {COOP_REVIVE_EV_DOWNED, 0, 30, 0, {3.8f, 10.0f, 26.5f}};
    downed_ev((const uint8_t *)&dn_ev, (int)sizeof dn_ev, 0);

    // Start at 2.0 m (< 2.5 m)
    rav[0].rs.pos[0] = 3.8f, rav[0].rs.pos[1] = 10.0f, rav[0].rs.pos[2] = 26.5f;
    fake_buttons = 1ull;
    downed_frame(&cpu);
    assert(downed_partner_near(0));
    uint64_t t0 = dn.other[0].hold_ns;
    assert(t0 != 0);

    // Partner drifts slightly to 2.9 m (> 2.5 m, < 3.2 m) mid-hold -> progress MUST NOT reset
    rav[0].rs.pos[0] = 2.9f;
    fake_now_ns += 800000000ull;
    downed_frame(&cpu);
    assert(dn.other[0].hold_ns == t0);
    assert(downed_partner_progress(0) > 0.5f);

    // Complete 1.5 s hold -> REVIVE sent, partner stays marked downed while awaiting UP
    fake_now_ns += 750000000ull;
    downed_frame(&cpu);
    assert(sent_ev_count == 1 && sent_evs[0].what == COOP_REVIVE_EV_REVIVE);
    assert(dn.other[0].on);          // NOT prematurely cleared before COOP_REVIVE_EV_UP
    assert(!downed_partner_near(0)); // suppressed during retry cooldown

    // Suppose first REVIVE packet was lost: after REVIVE_RETRY_NS, rescuer can revive again
    rav[0].rs.pos[0] = 4.0f;
    fake_now_ns += REVIVE_RETRY_NS + 10000000ull;
    downed_frame(&cpu);
    assert(downed_partner_near(0));
    assert(dn.other[0].hold_ns != 0);
    fake_now_ns += REVIVE_HOLD_NS;
    downed_frame(&cpu);
    assert(sent_ev_count == 2 && sent_evs[1].what == COOP_REVIVE_EV_REVIVE);

    // Partner finally sends UP -> clears downed state cleanly
    CoopRevive up_ev = {COOP_REVIVE_EV_UP, 0, 0, 0, {4.0f, 10.0f, 26.5f}};
    downed_ev((const uint8_t *)&up_ev, (int)sizeof up_ev, 0);
    assert(!dn.other[0].on);
    printf("PASS test_revive_hysteresis_and_retry\n");
}

// Test 5: RT_ON_RESET hook clears all per-boot downed state.
static void test_downed_reset(void) {
    reset_world();
    dn.phase = DN_DOWN;
    dn.anchor_set = true;
    dn.other[0].on = true;
    coop_downed_reset();
    assert(dn.phase == DN_ALIVE);
    assert(!dn.anchor_set);
    assert(!dn.other[0].on);
    assert(dn.dev_mode == -1 && dn.dev_respawn == -1);
    printf("PASS test_downed_reset\n");
}

int main(void) {
    test_downed_stop_slide_on_ground();
    test_downed_midair_fall_not_frozen();
    test_revive_uses_skl_root_when_ragdoll_drifts();
    test_revive_hysteresis_and_retry();
    test_downed_reset();
    printf("PASS all downed sync tests\n");
    return 0;
}
