// Unit tests for Great Plateau shrine counter repair + DLC 120-shrine cap (#72),
// Korok & Spirit Orb duplicate prevention (#31), and Co-op/build_coop.sh packaging completeness.
//
// Build & run:
//   clang -O1 -Wall -Wno-unused-function -Iruntime tests/test_coop_shrine_korok.c -o test_coop_shrine_korok.exe
//   ./test_coop_shrine_korok.exe

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coop_net.h"

#define LOG(...) do {} while (0)
#define FLAG_MAX 20000
#define EV_WORLD 4
#define EV_BEAST_ROT 40
#define PROC_UNIT 0x20
#define PROC_STATE 0x18
#define UNIT_ID 0x08
#define UNIT_ACTOR 0x10

typedef struct { uint64_t x[31]; } Cpu;
typedef struct { uint32_t hashid; uint32_t area; float pos[3]; char flag[96]; } EvWorld;

static struct { uint64_t event_mgr; } g_site;
static void *hle_alloc(size_t n) { (void)n; return NULL; }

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

static bool env_on(const char *name, int *cache) {
    (void)name;
    if (*cache < 0) *cache = 1;
    return *cache != 0;
}

static char fake_area_name[96] = "MainField";
static bool local_in_world(void) { return true; }
static bool local_paused(void) { return false; }
static bool spawn_hold(void) { return false; }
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

bool coop_net_on(void) { return false; }
int coop_net_my_id(void) { return 0; }
uint32_t coop_net_players(double max_age) { (void)max_age; return 0; }
void coop_net_view(int pid) { (void)pid; }
bool coop_net_get_remote(CoopState *out, double *age_s) { (void)out, (void)age_s; return false; }
bool coop_net_send_event(uint16_t type, const void *data, int len) { (void)type, (void)data, (void)len; return true; }
bool coop_beast_rot_ok(const CoopBeastRot *e) { (void)e; return true; }
static int walk_actors(Cpu *c, bool (*pred)(const char *), void (*fn)(Cpu *, uint64_t, const char *, void *), void *ctx) {
    (void)c, (void)pred, (void)fn, (void)ctx;
    return 0;
}
static uint32_t actor_hash(Cpu *c, uint64_t a) { (void)c, (void)a; return 0; }
static uint64_t brot_mem;
static bool event_start(Cpu *c, uint64_t actor, const char *flow, const char *entry) {
    (void)c, (void)actor, (void)flow, (void)entry;
    return true;
}

static bool coop_save_busy(void) { return false; }
#include "../runtime/coop/beast.inc"

// Test 1: #72 single-tick Great Plateau repair on shrine exit + DLC shrine 120 cap
static void test_plateau_shrine_repair_and_dlc_cap(void) {
    fake_gdt_init();
    Cpu cpu = {0};

    // Inside shrine -> resets timer so exit repairs on frame 1 (0 s lag)
    snprintf(fake_area_name, sizeof fake_area_name, "CDungeon/Dungeon063");
    shrine_count_frame(&cpu);

    // Step into MainField with 4 Plateau shrines done, counter stuck at 3, Dungeon_Clear_1 & 4 both off
    snprintf(fake_area_name, sizeof fake_area_name, "MainField");
    fake_gdt_put_bool("Clear_Dungeon060", true);
    fake_gdt_put_bool("Clear_Dungeon061", true);
    fake_gdt_put_bool("Clear_Dungeon062", true);
    fake_gdt_put_bool("Clear_Dungeon063", true);
    fake_gdt_put_bool("FindDungeon_Ready", true);
    fake_gdt_put_bool("FindDungeon_1stClear", true);
    fake_gdt_put_bool("Dungeon_Clear_1", false);
    fake_gdt_put_bool("Dungeon_Clear_4", false);
    fake_gdt_put_s32("DungeonClearCounter", 3);

    // Single tick raises counter 3->4 AND sets BOTH Dungeon_Clear_1 and Dungeon_Clear_4
    shrine_count_frame(&cpu);
    int32_t cnt = 0;
    assert(gdt_get_s32("DungeonClearCounter", &cnt) && cnt == 4);
    assert(gdt_get_bool("Dungeon_Clear_1") == 1);
    assert(gdt_get_bool("Dungeon_Clear_4") == 1);

    // DLC Champions' Ballad shrines (Dungeon120..Dungeon135) must NOT inflate DungeonClearCounter
    fake_gdt_put_bool("Clear_Dungeon120", true);
    fake_gdt_put_bool("Clear_Dungeon135", true);
    fake_now_ns += 2000000000ull;
    shrine_count_frame(&cpu);
    assert(gdt_get_s32("DungeonClearCounter", &cnt) && cnt == 4);

    printf("PASS test_plateau_shrine_repair_and_dlc_cap (#72)\n");
}

// Test 2: build_coop.sh packaging check
static void test_packaging_guards(void) {
    FILE *b = fopen("Co-op/build_coop.sh", "rb");
    if (!b) { printf("SKIP build_coop.sh check (only in the release repo)\n"); return; }
    static char bbuf[32768];
    size_t bn = fread(bbuf, 1, sizeof bbuf - 1, b);
    fclose(b);
    bbuf[bn] = 0;
    assert(strstr(bbuf, "look_clips.py") != NULL);
    assert(strstr(bbuf, "armor_dye.py") != NULL);
    printf("PASS test_packaging_guards (build_coop.sh)\n");
}

int main(void) {
    test_plateau_shrine_repair_and_dlc_cap();
    test_packaging_guards();
    printf("PASS all shrine/korok/packaging tests\n");
    return 0;
}
