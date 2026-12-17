// Unit tests for COOP_REVIVE_EV_DIE handling (direct DIE vs stale post-UP/DN_DEAD DIE) in runtime/coop/downed.inc.
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "control_cells.h"
#include "coop_net.h"

#define LOG(...) ((void)0)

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

static uint64_t fake_pinfo, fake_pa, fake_mgr, fake_ev_obj, fake_ev_name, fake_as_tm;
static uint32_t fake_area = 0x12345678u;
static int fake_my_id = 1;
static char fake_player_as[64] = "Wait";
static int gameover_calls;

static uint64_t player_info_ptr(void) { return fake_pinfo; }
static uint32_t local_area(char *out, size_t cap) {
    if (out && cap) out[0] = 0;
    return fake_area;
}
static bool local_in_world(void) { return true; }
static bool framepace_in_event(void) { return false; }
uint64_t input_buttons_now(void) { return 0; }

bool coop_net_on(void) { return true; }
int coop_net_my_id(void) { return fake_my_id; }
int coop_net_revive(void) { return g_settings.coop_revive; }
int coop_net_respawn(void) { return g_settings.coop_respawn; }
void coop_net_set_revive(int mode) { (void)mode; }
void coop_net_set_respawn(int mode) { (void)mode; }
bool coop_net_send_event(uint16_t type, const void *data, int len) {
    (void)type;
    (void)data;
    (void)len;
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
static void guest_call(Cpu *c, uint64_t fn) {
    (void)c;
    if (fn == 0x7001117818ull) ST64(fake_mgr + 0x1d2b8, 0);  // A_EV_ABORT
    if (fn == 0x7000d14f50ull) gameover_calls++;             // A_REQ_GAMEOVER
}

// (merged with PR #134's DOWNED_STOP / Skl_Root revive distance: what those need, inert here)
#define RT_ON_RESET(fn) static void fn(void)
#define RIGID_BODY_VT 0x7001b87b20ull
static bool rb_get_linvel(Cpu *c, uint64_t rb, float out[3]) { (void)c, (void)rb, (void)out; return false; }
static void rb_set_linvel(Cpu *c, uint64_t rb, const float v[3]) { (void)c, (void)rb, (void)v; }
const ControlCell control_cell_player_pos = {"player.pos", "test", 0, CELL_F32, 3, NULL, 0, NULL};
bool control_cell_get(const ControlCell *c, double *out) { (void)c, (void)out; return false; }
bool control_cell_set(const ControlCell *c, const double *in) { (void)c, (void)in; return false; }
static bool bone_matrix(Cpu *c, uint64_t actor, const char *bone, float out[12]) {
    (void)c, (void)actor, (void)bone, (void)out;
    return false;
}

#include "../runtime/coop/downed.inc"

static void reset_world(int mode) {
    memset(&dn, 0, sizeof dn);
    dn.dev_mode = -1, dn.dev_respawn = -1;
    memset(fake_mem, 0, sizeof fake_mem);
    fake_bump = 0;
    fake_now_ns = 10000000000ull;
    g_settings.coop_revive = mode;
    g_settings.coop_respawn = COOP_RESPAWN_PARTNER;
    gameover_calls = 0;
    strcpy(fake_player_as, "Wait");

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

    rav_n = 1;
    memset(rav, 0, sizeof rav);
    rav[0].actor = fake_alloc(0x100);
    rav[0].pid = 0;
    rav[0].partner = true;
    rav[0].fresh = true;
    rav[0].rs.flags = COOP_FLAG_IN_WORLD;
    rav[0].rs.area = fake_area;
}

static void send_die_from(int pid) {
    CoopRevive ev = {COOP_REVIVE_EV_DIE, 0, 0, 0, {0.0f, 0.0f, 0.0f}};
    downed_ev((const uint8_t *)&ev, (int)sizeof ev, pid);
}

static void send_up_from(int pid) {
    CoopRevive ev = {COOP_REVIVE_EV_UP, 0, 0, 0, {0.0f, 0.0f, 0.0f}};
    downed_ev((const uint8_t *)&ev, (int)sizeof ev, pid);
}

static void test_shared_fate_direct_die(void) {
    reset_world(COOP_REVIVE_SHARED);
    send_die_from(0);
    assert(dn.die_pending_ns > fake_now_ns);
    printf("PASS test_shared_fate_direct_die\n");
}

static void test_window_unrevivable_direct_die(void) {
    reset_world(COOP_REVIVE_WINDOW);
    send_die_from(0);
    assert(dn.die_pending_ns > fake_now_ns);
    printf("PASS test_window_unrevivable_direct_die\n");
}

static void test_dual_death_triggers_immediate_gameover(void) {
    reset_world(COOP_REVIVE_WINDOW);
    Cpu cpu = {0};
    // Local player is already downed (DN_DOWN)
    ST32(fake_pa + 0x848, 0);
    strcpy(fake_player_as, "DamageM");
    snprintf((char *)(uintptr_t)fake_ev_name, 32, "Demo006_0");
    ST64(fake_ev_obj + 0x68, fake_ev_name);
    ST64(fake_mgr + 0x1d2b8, fake_ev_obj);
    downed_frame(&cpu);
    assert(dn.phase == DN_DOWN);

    // Standing partner dies directly (no prior DOWNED) -> must trigger immediate Game Over on next frame
    send_die_from(0);
    assert(dn.die_pending_ns > fake_now_ns);
    fake_now_ns += 16000000ull;
    downed_frame(&cpu);
    assert(dn.phase == DN_DEAD && gameover_calls == 1);
    printf("PASS test_dual_death_triggers_immediate_gameover\n");
}

static void test_stale_die_after_up_and_while_dead_ignored(void) {
    reset_world(COOP_REVIVE_WINDOW);
    // Partner just sent UP (reloaded alive) -> late DIE within DIE_STALE_UP_NS is ignored
    send_up_from(0);
    fake_now_ns += 1000000000ull;
    send_die_from(0);
    assert(dn.die_pending_ns == 0);

    // After DIE_STALE_UP_NS passes, a fresh direct DIE is accepted again
    fake_now_ns += DIE_STALE_UP_NS;
    send_die_from(0);
    assert(dn.die_pending_ns > fake_now_ns);

    // If local player is already DN_DEAD, incoming DIE is ignored and never kills player after reload
    reset_world(COOP_REVIVE_WINDOW);
    dn.phase = DN_DEAD;
    send_die_from(0);
    assert(dn.die_pending_ns == 0);
    printf("PASS test_stale_die_after_up_and_while_dead_ignored\n");
}

static void test_solo_and_off_ignore_shared_death(void) {
    reset_world(COOP_REVIVE_WINDOW_SOLO);
    send_die_from(0);
    assert(dn.die_pending_ns == 0);

    reset_world(COOP_REVIVE_OFF);
    send_die_from(0);
    assert(dn.die_pending_ns == 0);
    printf("PASS test_solo_and_off_ignore_shared_death\n");
}

int main(void) {
    test_shared_fate_direct_die();
    test_window_unrevivable_direct_die();
    test_dual_death_triggers_immediate_gameover();
    test_stale_die_after_up_and_while_dead_ignored();
    test_solo_and_off_ignore_shared_death();
    printf("PASS all downed direct-DIE tests\n");
    return 0;
}
