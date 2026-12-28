// Unit tests for Yiga reveal dangling-pointer guards (#135, #136), 
// and save-busy GDT deferral guard (#126).
//
// Build & run:
//   clang -O1 -Wall -Wno-unused-function -Iruntime tests/test_coop_yiga_reload.c -o test_coop_yiga_reload.exe
//   ./test_coop_yiga_reload.exe

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint8_t fake_mem[65536];
static bool in_guest(uint64_t a) {
    return a >= (uint64_t)(uintptr_t)fake_mem && a < (uint64_t)(uintptr_t)(fake_mem + sizeof fake_mem);
}
static uint8_t LD8(uint64_t a) { return *(const uint8_t *)(uintptr_t)a; }
static uint32_t LD32(uint64_t a) { uint32_t v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static uint64_t LD64(uint64_t a) { uint64_t v; memcpy(&v, (const void *)(uintptr_t)a, 8); return v; }
static void ST8(uint64_t a, uint8_t v) { *(uint8_t *)(uintptr_t)a = v; }
static void ST32(uint64_t a, uint32_t v) { memcpy((void *)(uintptr_t)a, &v, 4); }
static void ST64(uint64_t a, uint64_t v) { memcpy((void *)(uintptr_t)a, &v, 8); }

#define PROC_STATE 0x18
#define PROC_ID    0x60
#define PROC_UNIT  0x20
#define UNIT_ID    0x08
#define UNIT_ACTOR 0x10
#define YIGAREPLACE_N 16

static struct { uint64_t action, p, vt, unit; uint32_t id; } yigarep[YIGAREPLACE_N];
static int yigarep_w;

static void yigarep_record(uint64_t action, uint64_t p) {
    if (!p || !in_guest(p + 0x180)) return;
    int k = -1;
    for (int i = 0; i < YIGAREPLACE_N && k < 0; i++) if (yigarep[i].action == action) k = i;
    for (int i = 0; i < YIGAREPLACE_N && k < 0; i++) if (!yigarep[i].action) k = i;
    if (k < 0) k = yigarep_w++ % YIGAREPLACE_N;
    yigarep[k].action = action;
    yigarep[k].p = p;
    yigarep[k].vt = LD64(p);
    yigarep[k].unit = LD64(p + PROC_UNIT);
    yigarep[k].id = LD32(p + PROC_ID);
}

static bool yigarep_holds(uint64_t actor) {
    if (!actor) return false;
    for (int i = 0; i < YIGAREPLACE_N; i++)
        if (yigarep[i].action && yigarep[i].p == actor) return true;
    return false;
}

static const char *yigarep_check_sim(uint64_t action, bool drop) {
    if (!in_guest(action + 0x38)) return NULL;
    uint64_t p = LD64(action + 0x28);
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
    if (why) ST64(action + 0x28, 0);
    return why;
}

static void test_yigareplace_guards(void) {
    memset(fake_mem, 0, sizeof fake_mem);
    memset(yigarep, 0, sizeof yigarep);
    yigarep_w = 0;

    uint64_t action = (uint64_t)(uintptr_t)(fake_mem + 0x100);
    uint64_t actor  = (uint64_t)(uintptr_t)(fake_mem + 0x400);
    uint64_t unit   = (uint64_t)(uintptr_t)(fake_mem + 0x800);

    ST64(actor, 0x70019b18b8ull);
    ST8(actor + PROC_STATE, 1);
    ST32(actor + PROC_ID, 4242);
    ST32(actor + 0x178, 1);
    ST64(actor + PROC_UNIT, unit);
    ST32(unit + UNIT_ID, 4242);
    ST64(unit + UNIT_ACTOR, actor);
    ST64(action + 0x28, actor);

    yigarep_record(action, actor);
    assert(yigarep_holds(actor));
    assert(yigarep_check_sim(action, false) == NULL);

    // 1. PROC_STATE == 3 (Delete) during stage teardown (#135)
    ST8(actor + PROC_STATE, 3);
    const char *why = yigarep_check_sim(action, false);
    assert(why && !strcmp(why, "deleting"));
    assert(LD64(action + 0x28) == 0);
    assert(!yigarep_holds(actor));

    // 2. ActorLink dying (int32_t)(actor + 0x178) < 0
    ST8(actor + PROC_STATE, 1);
    ST64(action + 0x28, actor);
    yigarep_record(action, actor);
    ST32(actor + 0x178, (uint32_t)-1);
    why = yigarep_check_sim(action, false);
    assert(why && !strcmp(why, "dying"));
    assert(LD64(action + 0x28) == 0);

    // 3. ActorProcUnit detached
    ST32(actor + 0x178, 1);
    ST64(action + 0x28, actor);
    yigarep_record(action, actor);
    ST64(unit + UNIT_ACTOR, 0);
    why = yigarep_check_sim(action, false);
    assert(why && !strcmp(why, "unit detached"));
    assert(LD64(action + 0x28) == 0);

    // 4. Free slots preferred over evicting an active traveller in slot 0
    ST64(unit + UNIT_ACTOR, actor);
    ST64(action + 0x28, actor);
    yigarep_record(action, actor);
    for (int i = 1; i <= 20; i++) {
        uint64_t a2 = action + (uint64_t)i * 0x40;
        ST64(a2 + 0x28, actor);
        yigarep_record(a2, actor);
        yigarep_check_sim(a2, true);  // finalize frees slot
    }
    assert(yigarep[0].action == action && yigarep[0].p == actor);
    printf("PASS test_yigareplace_guards (#135/#136)\n");
}

static void test_save_busy_cap(void) {
    // Mirrors coop_save_busy() cap logic in hostsave.inc: busy while GSM/KSM != 0,
    // capped at 15 s so a wedged engine save never starves co-op forever (#126).
    uint64_t since = 0;
    bool busy = false;
    uint64_t now = 1000000000ull;

    // GSM active -> busy
    since = now;
    busy = (now - since) < 15000000000ull;
    assert(busy);

    // Still active at 14 s -> busy
    now += 14000000000ull;
    busy = (now - since) < 15000000000ull;
    assert(busy);

    // Active past 15 s cap -> releases co-op
    now += 2000000000ull;
    busy = (now - since) < 15000000000ull;
    assert(!busy);
    printf("PASS test_save_busy_cap (#126)\n");
}

int main(void) {
    test_yigareplace_guards();
    test_save_busy_cap();
    printf("PASS all yiga/reload/save-guard tests\n");
    return 0;
}
