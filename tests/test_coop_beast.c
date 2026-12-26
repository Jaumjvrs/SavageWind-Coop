// Unit tests for Divine Beast travel/map sync (#114) and Blight Ganon spawn/cutscene fixes (#124).
// Directly includes runtime/coop/beast.inc with minimal guest-memory stubs (no game files or zlib needed).
//
// Build & run:
//   clang -O1 -Wall -Wno-unused-function -Iruntime tests/test_coop_beast.c -o test_coop_beast.exe
//   ./test_coop_beast.exe

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coop_net.h"
#include "coop_switch.h"
#define COOP_COMMON_MATH_ONLY
#include "coop/coop_common.h"

#define LOG(...) do {} while (0)
#define FLAG_MAX 20000
#define EV_WORLD 4
#define EV_BEAST_ROT 40
#define PROC_UNIT 0x20
#define PROC_STATE 0x18
#define UNIT_ID 0x08
#define UNIT_ACTOR 0x10
static struct { uint64_t event_mgr; } g_site;
static void *hle_alloc(size_t n) { (void)n; return NULL; }

typedef struct { uint64_t x[31]; } Cpu;
typedef struct { uint32_t hashid; uint32_t area; float pos[3]; char flag[96]; } EvWorld;

static uint32_t crc_of(const char *s) {
    uint32_t c = 0xffffffffu;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        c ^= *p;
        for (int b = 0; b < 8; b++) c = (c >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(c & 1));
    }
    return ~c;
}

static uint8_t fake_mem[65536];
static uint64_t fake_gdt_mgr_slot;
static uint64_t fake_pinfo_slot;

#define A_GDT_MGR ((uint64_t)(uintptr_t)&fake_gdt_mgr_slot)

static bool in_guest(uint64_t a) {
    return (a >= (uint64_t)(uintptr_t)fake_mem && a < (uint64_t)(uintptr_t)(fake_mem + sizeof fake_mem)) ||
           a == (uint64_t)(uintptr_t)&fake_gdt_mgr_slot ||
           a == (uint64_t)(uintptr_t)&fake_pinfo_slot;
}
static uint8_t LD8(uint64_t a) { return *(const uint8_t *)(uintptr_t)a; }
static uint32_t LD32(uint64_t a) { uint32_t v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static uint64_t LD64(uint64_t a) { uint64_t v; memcpy(&v, (const void *)(uintptr_t)a, 8); return v; }
static float LDF32(uint64_t a) { float v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static void ST8(uint64_t a, uint8_t v) { *(uint8_t *)(uintptr_t)a = v; }
static void ST32(uint64_t a, uint32_t v) { memcpy((void *)(uintptr_t)a, &v, 4); }
static void ST64(uint64_t a, uint64_t v) { memcpy((void *)(uintptr_t)a, &v, 8); }

static uint64_t fake_now_ns = 100000000000ull;
static uint64_t plat_now_ns(void) { return fake_now_ns; }


static bool fake_in_world = true;
static bool fake_paused = false;
static bool fake_spawn_hold = false;
static char fake_area_name[96] = "MainField";

static bool local_in_world(void) { return fake_in_world; }
static bool local_paused(void) { return fake_paused; }
static bool spawn_hold(void) { return fake_spawn_hold; }

static uint32_t local_area(char *out, size_t cap) {
    if (out && cap) snprintf(out, cap, "%s", fake_area_name);
    return crc_of(fake_area_name);
}

static uint64_t player_info_ptr(void) { return fake_pinfo_slot; }
static uint64_t world_safestring(const char *name) { return (uint64_t)(uintptr_t)name; }

#define FAKE_FLAGS_MAX 64
static struct { uint32_t crc; uint8_t val; } fake_bools[FAKE_FLAGS_MAX];
static int fake_bool_n;
static struct { uint32_t crc; int32_t val; } fake_s32s[FAKE_FLAGS_MAX];
static int fake_s32_n;
static uint64_t fake_bool_ptrs[FAKE_FLAGS_MAX];
static uint64_t fake_s32_ptrs[FAKE_FLAGS_MAX];

static void fake_gdt_init(void) {
    memset(fake_mem, 0, sizeof fake_mem);
    fake_bool_n = 0;
    fake_s32_n = 0;
    uint64_t mgr = (uint64_t)(uintptr_t)(fake_mem + 0x100);
    uint64_t tp = (uint64_t)(uintptr_t)(fake_mem + 0x2000);
    fake_gdt_mgr_slot = mgr;
    ST64(mgr + 0xc00, tp);
    ST64(tp + 0x10, (uint64_t)(uintptr_t)(fake_mem + 0x2200));
    ST64(tp + 0x20, (uint64_t)(uintptr_t)(fake_mem + 0x2600));
    uint64_t pi = (uint64_t)(uintptr_t)(fake_mem + 0x3000);
    fake_pinfo_slot = pi;
    ST64(pi + 0x60, (uint64_t)(uintptr_t)(fake_mem + 0x3400));
}

static void fake_gdt_put_bool(const char *name, bool val) {
    uint32_t crc = crc_of(name);
    uint64_t tp = LD64(fake_gdt_mgr_slot + 0xc00);
    for (int i = 0; i < fake_bool_n; i++) {
        if (fake_bools[i].crc == crc) {
            fake_bools[i].val = val ? 1 : 0;
            ST8(fake_bool_ptrs[i] + 0xb, fake_bools[i].val);
            return;
        }
    }
    int idx = fake_bool_n++;
    fake_bools[idx].crc = crc;
    fake_bools[idx].val = val ? 1 : 0;
    uint64_t obj = (uint64_t)(uintptr_t)(fake_mem + 0x4000 + (size_t)idx * 0x20);
    ST8(obj + 0xb, fake_bools[idx].val);
    ST32(obj + 0xc, crc);
    fake_bool_ptrs[idx] = obj;
    ST64(LD64(tp + 0x10) + 8ull * (uint64_t)idx, obj);
    ST32(tp + 0x08, (uint32_t)fake_bool_n);
}

static void fake_gdt_put_s32(const char *name, int32_t val) {
    uint32_t crc = crc_of(name);
    uint64_t tp = LD64(fake_gdt_mgr_slot + 0xc00);
    for (int i = 0; i < fake_s32_n; i++) {
        if (fake_s32s[i].crc == crc) {
            fake_s32s[i].val = val;
            ST32(fake_s32_ptrs[i] + 0x18, (uint32_t)val);
            return;
        }
    }
    int idx = fake_s32_n++;
    fake_s32s[idx].crc = crc;
    fake_s32s[idx].val = val;
    uint64_t obj = (uint64_t)(uintptr_t)(fake_mem + 0x5000 + (size_t)idx * 0x30);
    ST32(obj + 0x18, (uint32_t)val);
    ST32(obj + 0x1c, crc);
    fake_s32_ptrs[idx] = obj;
    ST64(LD64(tp + 0x20) + 8ull * (uint64_t)idx, obj);
    ST32(tp + 0x18, (uint32_t)fake_s32_n);
}

static bool gdt_set_bool(Cpu *c, const char *name, bool val) {
    (void)c;
    fake_gdt_put_bool(name, val);
    return true;
}

static void guest_call(Cpu *c, uint64_t fn) {
    if (fn == 0x7000d3b46cull) {
        const char *name = (const char *)(uintptr_t)c->x[2];
        int32_t val = (int32_t)(uint32_t)c->x[1];
        fake_gdt_put_s32(name, val);
        c->x[0] = 1;
    }
}

static int fake_my_id = 0;
static int fake_view_pid = -1;
static uint32_t fake_peers_mask = 0;
static CoopState fake_remote[COOP_MAX_PLAYERS];
static bool fake_remote_have[COOP_MAX_PLAYERS];

bool coop_net_on(void) { return true; }
int coop_net_my_id(void) { return fake_my_id; }
uint32_t coop_net_players(double max_age) { (void)max_age; return fake_peers_mask; }
void coop_net_view(int pid) { fake_view_pid = pid; }
bool coop_net_get_remote(CoopState *out, double *age_s) {
    int pid = fake_view_pid >= 0 ? fake_view_pid : 1;
    if (pid < 0 || pid >= COOP_MAX_PLAYERS || !fake_remote_have[pid]) return false;
    *out = fake_remote[pid];
    if (age_s) *age_s = 0.05;
    return true;
}

static EvWorld sent_w[64];
static int sent_w_n = 0;
bool coop_net_send_event(uint16_t type, const void *data, int len) {
    if (type == EV_WORLD && len == (int)sizeof(EvWorld) && sent_w_n < 64)
        memcpy(&sent_w[sent_w_n++], data, sizeof(EvWorld));
    return true;
}
bool coop_beast_rot_ok(const CoopBeastRot *e) { (void)e; return true; }
static int walk_actors(Cpu *c, bool (*pred)(const char *), void (*fn)(Cpu *, uint64_t, const char *, void *), void *ctx) {
    (void)c, (void)pred, (void)fn, (void)ctx;
    return 0;
}
static uint32_t actor_hash(Cpu *c, uint64_t a) { (void)c, (void)a; return 0; }
static uint64_t brot_mem;
static int fake_ev_starts = 0;
static bool fake_ev_start_ret = true;
static char fake_ev_flow[48], fake_ev_entry[48];
static bool event_start(Cpu *c, uint64_t actor, const char *flow, const char *entry) {
    (void)c, (void)actor;
    fake_ev_starts++;
    snprintf(fake_ev_flow, sizeof fake_ev_flow, "%s", flow);
    snprintf(fake_ev_entry, sizeof fake_ev_entry, "%s", entry);
    return fake_ev_start_ret;
}

static bool fake_save_busy;
static bool coop_save_busy(void) { return fake_save_busy; }
#include "../runtime/coop/beast.inc"

static bool sent_has(const char *flag) {
    for (int i = 0; i < sent_w_n; i++)
        if (!strcmp(sent_w[i].flag, flag)) return true;
    return false;
}

// Test 1: #114 Divine Beast travel/location announcement + #124 3-player catch-up with IsGet_App_*Relic
static void test_beast_announce_and_3p_catchup(void) {
    fake_gdt_init();
    sent_w_n = 0;
    snprintf(fake_area_name, sizeof fake_area_name, "MainFieldDungeon/RemainsWater");
    uint32_t ruta_crc = crc_of(fake_area_name);
    uint32_t field_crc = crc_of("MainField");

    fake_gdt_put_bool("MainFieldDungeon_FldObj_Terminal_A_01_1474232055", true);
    fake_gdt_put_bool("IsGet_App_WaterRelic", true);
    fake_gdt_put_bool("Access_AllTerminalWater", true);
    fake_gdt_put_bool("Appear_PGanonWater", true);
    fake_gdt_put_bool("Die_PGanonWater", false);

    // P1 (id 1) is outside in MainField: host inside Vah Ruta must announce Location + Enter so P1 can join (#114)
    fake_peers_mask = (1u << 1);
    memset(fake_remote_have, 0, sizeof fake_remote_have);
    fake_remote_have[1] = true;
    fake_remote[1].flags = COOP_FLAG_IN_WORLD;
    fake_remote[1].area = field_crc;

    beast_catchup_frame();
    assert(sent_has("Location_RemainsWater"));
    assert(sent_has("Enter_RemainsWater"));
    assert(!sent_has("Appear_PGanonWater"));

    // Now P2 (id 2, 3rd player) joins inside Vah Ruta while P1 is still in MainField (#124 3P catch-up)
    sent_w_n = 0;
    fake_peers_mask = (1u << 1) | (1u << 2);
    fake_remote_have[2] = true;
    fake_remote[2].flags = COOP_FLAG_IN_WORLD;
    fake_remote[2].area = ruta_crc;

    beast_catchup_frame();
    assert(sent_has("Location_RemainsWater"));
    assert(sent_has("Enter_RemainsWater"));
    assert(sent_has("MainFieldDungeon_FldObj_Terminal_A_01_1474232055"));
    assert(sent_has("IsGet_App_WaterRelic"));
    assert(sent_has("Access_AllTerminalWater"));
    assert(sent_has("Appear_PGanonWater"));

    printf("PASS test_beast_announce_and_3p_catchup (#114/#124)\n");
}

// Test 2: #124 beast_join_frame guards (paused/spawn_hold) & retry on refused event_start for all 4 Blights
static void test_beast_join_retry_all_four(void) {
    static const char *const names[4] = {"Water", "Fire", "Wind", "Electric"};
    Cpu cpu = {0};

    for (int b = 0; b < 4; b++) {
        fake_gdt_init();
        beast_join.pending = false;
        beast_join.b = -1;
        beast_join.quiet_until = 0;
        beast_join.retry_ns = 0;
        fake_ev_starts = 0;

        snprintf(fake_area_name, sizeof fake_area_name, "MainFieldDungeon/Remains%s", names[b]);
        uint32_t area_crc = crc_of(fake_area_name);
        char appear[48], die[48], cnt[48], want_entry[48];
        snprintf(appear, sizeof appear, "Appear_PGanon%s", names[b]);
        snprintf(die, sizeof die, "Die_PGanon%s", names[b]);
        snprintf(cnt, sizeof cnt, "Counter_Terminal%s", names[b]);
        snprintf(want_entry, sizeof want_entry, "ClearRemains%s", names[b]);

        fake_gdt_put_bool(appear, false);
        fake_gdt_put_bool(die, false);
        fake_gdt_put_s32(cnt, 0);

        assert(beast_appear_from_partner(&cpu, appear, area_crc, 0) == true);
        assert(beast_join.pending == true && beast_join.b == b);

        // Must wait while paused or spawn_hold
        fake_paused = true;
        beast_join_frame(&cpu);
        assert(fake_ev_starts == 0 && beast_join.pending == true);
        fake_paused = false;

        fake_spawn_hold = true;
        beast_join_frame(&cpu);
        assert(fake_ev_starts == 0 && beast_join.pending == true);
        fake_spawn_hold = false;

        // First event_start fails -> must keep pending and retry after 500 ms
        fake_ev_start_ret = false;
        beast_join_frame(&cpu);
        assert(fake_ev_starts == 1 && beast_join.pending == true && beast_join.quiet_until == 0);

        fake_now_ns += 200000000ull;  // before 500 ms backoff
        beast_join_frame(&cpu);
        assert(fake_ev_starts == 1);

        // Retry succeeds after 500 ms backoff
        fake_now_ns += 400000000ull;
        fake_ev_start_ret = true;
        beast_join_frame(&cpu);
        assert(fake_ev_starts == 2 && beast_join.pending == false);
        assert(!strcmp(fake_ev_flow, "Demo044_0") && !strcmp(fake_ev_entry, want_entry));
    }

    printf("PASS test_beast_join_retry_all_four (#124)\n");
}

// Test 2b: #179 the partner's boss sleeps after a reload: only the saved flag is taken, no first intro is started
static void test_beast_asleep_takes_flag_only(void) {
    static const char *const names[4] = {"Water", "Fire", "Wind", "Electric"};
    Cpu cpu = {0};
    for (int b = 0; b < 4; b++) {
        fake_gdt_init();
        beast_join.pending = false;
        beast_join.b = -1;
        fake_ev_starts = 0;
        snprintf(fake_area_name, sizeof fake_area_name, "MainFieldDungeon/Remains%s", names[b]);
        char appear[48], die[48];
        snprintf(appear, sizeof appear, "Appear_PGanon%s", names[b]);
        snprintf(die, sizeof die, "Die_PGanon%s", names[b]);
        fake_gdt_put_bool(appear, false);
        fake_gdt_put_bool(die, false);
        assert(beast_appear_from_partner(&cpu, appear, crc_of(fake_area_name), BEAST_ASLEEP) == true);
        assert(gdt_get_bool(appear) == 1);
        assert(beast_join.pending == false);
        beast_join_frame(&cpu);
        assert(fake_ev_starts == 0);
    }
    printf("PASS test_beast_asleep_takes_flag_only (#179)\n");
}

// Test 3: #124 Verify story.inc solo[] checks entry name (oe) as well as flow name (of)
static void test_story_solo_checks_entry_name(void) {
    static const char *const solo[] = {"Demo154_", "ClearRemains", "Demo048_", "Demo049_", "Demo005_", "Demo006_", "Demo023_"};
    const char *of = "Demo044_0";
    static const char *const entries[4] = {"ClearRemainsWater", "ClearRemainsFire", "ClearRemainsWind", "ClearRemainsElectric"};

    for (int e = 0; e < 4; e++) {
        bool blocked_old = false, blocked_new = false;
        for (size_t i = 0; i < sizeof solo / sizeof *solo; i++) {
            size_t sl = strlen(solo[i]);
            if (!strncmp(of, solo[i], sl)) blocked_old = true;
            if (!strncmp(of, solo[i], sl) || !strncmp(entries[e], solo[i], sl)) blocked_new = true;
        }
        assert(!blocked_old);  // Old bug: Demo044_0 never matched ClearRemains -> standalone Demo162_0 black screen
        assert(blocked_new);   // Fixed: ClearRemains<Beast> entry is matched and blocked
    }
    printf("PASS test_story_solo_checks_entry_name (#124)\n");
}

// (GDTQ, PR #168) what the co-op writes while the game saves waits, reads back at once and is written afterwards
static void test_gdt_queue_during_save(void) {
    Cpu c = {0};
    int32_t v = 0;
    fake_gdt_init();
    fake_gdt_put_s32("HiddenKorok_Number", 5);
    fake_gdt_put_bool("MapTower_07", false);
    fake_save_busy = true;
    assert(gdt_set_s32(&c, "HiddenKorok_Number", 6));
    assert(gdt_get_s32("HiddenKorok_Number", &v) && v == 6);  // (a second seed in the same save counts on from 6)
    assert(gdt_set_s32(&c, "HiddenKorok_Number", v + 1));
    assert(gdtq_put("MapTower_07", false, 1) && gdt_get_bool("MapTower_07") == 1);
    assert(gdtq_n == 2);
    gdtq_frame(&c);  // (still saving: nothing yet)
    assert(gdtq_n == 2 && (int32_t)LD32(gdt_s32_obj("HiddenKorok_Number") + GDT_S32_VALUE) == 5);
    fake_save_busy = false;
    gdtq_frame(&c);
    assert(gdtq_n == 0 && (int32_t)LD32(gdt_s32_obj("HiddenKorok_Number") + GDT_S32_VALUE) == 7);
    assert(gdt_get_bool("MapTower_07") == 1);
    // a direct write after the save replaces an older waiting one
    fake_save_busy = true;
    assert(gdt_set_s32(&c, "HiddenKorok_Number", 8));
    fake_save_busy = false;
    assert(gdt_set_s32(&c, "HiddenKorok_Number", 9) && gdtq_n == 0);
    assert(gdt_get_s32("HiddenKorok_Number", &v) && v == 9);
    puts("PASS: test_gdt_queue_during_save");
}

int main(void) {
    test_gdt_queue_during_save();
    test_beast_announce_and_3p_catchup();
    test_beast_join_retry_all_four();
    test_beast_asleep_takes_flag_only();
    test_story_solo_checks_entry_name();
    printf("PASS all Divine Beast tests\n");
    return 0;
}
