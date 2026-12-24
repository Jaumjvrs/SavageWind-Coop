// Unit test for RELOADGUARD on real Game Over / save-manager reloads without false positives
// in revive-window mode (#135). Directly includes runtime/coop/reload.inc.
//
// Build & run:
//   clang -O1 -Wall -Wno-unused-function -Iruntime tests/test_coop_reload.c -o test_coop_reload.exe
//   ./test_coop_reload.exe

#include "coop_switch.h"
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define LOG(...) do {} while (0)

static uint64_t fake_now_ns = 10000000000ull;
static uint64_t plat_now_ns(void) { return fake_now_ns; }


static bool fake_in_event;
static const char *fake_ev_name = "";
static bool framepace_in_event(void) { return fake_in_event; }
static const char *framepace_event_name(void) { return fake_ev_name; }

static struct { uint64_t world_since_ns; } last_local;
static bool fake_in_world = true;
static bool local_in_world(void) { return fake_in_world; }

static int fake_save_loaded_calls;
static void enemies_save_loaded(void) { fake_save_loaded_calls++; }

static uint8_t fake_gsm_mem[0x100];
static uint32_t fake_scene_st;
static uint64_t fake_gsm_ptr;

static bool in_guest(uint64_t a) {
    return a >= (uint64_t)(uintptr_t)fake_gsm_mem &&
           a < (uint64_t)(uintptr_t)(fake_gsm_mem + sizeof fake_gsm_mem);
}

static uint32_t LD32(uint64_t a) {
    if (a == 0x7001e11da4ull) return fake_scene_st;
    uint32_t v = 0;
    memcpy(&v, (const void *)(uintptr_t)a, 4);
    return v;
}

static uint64_t LD64(uint64_t a) {
    if (a == 0x7001e166e8ull) return fake_gsm_ptr;
    uint64_t v = 0;
    memcpy(&v, (const void *)(uintptr_t)a, 8);
    return v;
}

#include "../runtime/coop/reload.inc"

static void reset_sim(void) {
    memset(&rguard, 0, sizeof rguard);
    rguard_had_world = false;
    memset(fake_gsm_mem, 0, sizeof fake_gsm_mem);
    fake_gsm_ptr = (uint64_t)(uintptr_t)fake_gsm_mem;
    fake_scene_st = 0;
    fake_in_event = false;
    fake_ev_name = "";
    fake_in_world = true;
    last_local.world_since_ns = 1000000000ull;
    fake_save_loaded_calls = 0;
    fake_now_ns = 10000000000ull;
}

static void set_gsm_state(uint32_t st) {
    memcpy(fake_gsm_mem + RELOAD_GSM_STATE, &st, 4);
}

int main(void) {
    // 1. Enter world once, then revive-window mode briefly runs Demo006_0 in place (scene == 0, gsm == 0) -> MUST NOT arm
    reset_sim();
    reload_guard_frame(fake_now_ns);  // establishes rguard_had_world = true
    assert(rguard_had_world);
    fake_in_event = true;
    fake_ev_name = "Demo006_0";
    reload_guard_frame(fake_now_ns);
    assert(!reload_guard());
    assert(fake_save_loaded_calls == 0);

    // Sitting on Game Over screen for 90 s: avatar.inc zeroes world_since_ns 3.5 s after death -> still MUST NOT arm early
    last_local.world_since_ns = 0;
    fake_in_world = false;
    fake_now_ns += 90000000000ull;
    reload_guard_frame(fake_now_ns);
    assert(!reload_guard());

    // 2. Player presses Continue on Game Over (even with world_since_ns == 0!) -> scene != 0 -> arms immediately
    fake_scene_st = 1;
    reload_guard_frame(fake_now_ns);
    assert(reload_guard());
    assert(fake_save_loaded_calls == 1);

    // Link returns to world -> settles after 3 s and clears cleanly
    fake_in_event = false;
    fake_ev_name = "";
    fake_scene_st = 0;
    fake_now_ns += 5000000000ull;
    last_local.world_since_ns = fake_now_ns;
    fake_in_world = true;
    reload_guard_frame(fake_now_ns);
    assert(reload_guard());
    fake_now_ns += RELOAD_SETTLE_NS;
    reload_guard_frame(fake_now_ns);
    assert(!reload_guard());

    // 3. Normal warp / shrine entry (scene != 0, no Demo006_0, gsm != 5) -> MUST NOT arm
    reset_sim();
    reload_guard_frame(fake_now_ns);
    fake_scene_st = 2;
    set_gsm_state(0);
    reload_guard_frame(fake_now_ns);
    assert(!reload_guard());

    // 4. Direct GSM save load (scene != 0, gsm == 5, even with world_since_ns == 0 after death) -> arms immediately
    last_local.world_since_ns = 0;
    fake_in_world = false;
    set_gsm_state(5);
    reload_guard_frame(fake_now_ns);
    assert(reload_guard());
    assert(fake_save_loaded_calls == 1);

    // 5. Title screen initial load (never entered world yet: rguard_had_world == false) -> MUST NOT arm
    reset_sim();
    last_local.world_since_ns = 0;
    fake_in_world = false;
    fake_scene_st = 1;
    set_gsm_state(5);
    reload_guard_frame(fake_now_ns);
    assert(!reload_guard());

    // 6. Classic pause-menu Demo025_2 still works unchanged
    reset_sim();
    fake_in_event = true;
    fake_ev_name = "Demo025_2";
    reload_guard_frame(fake_now_ns);
    assert(reload_guard());
    assert(fake_save_loaded_calls == 1);

    printf("PASS all reload guard tests (#135)\n");
    return 0;
}
