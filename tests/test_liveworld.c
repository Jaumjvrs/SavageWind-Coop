// Unit tests for Live-World pause mask state machine, GetDemo item whitelist, and VFR double-tick pacing.
// Build & run: clang -O2 -Wall -Wextra -o /tmp/sw-build/test_liveworld.exe tests/test_liveworld.c -lm && /tmp/sw-build/test_liveworld.exe
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define LW_UI_PAUSE_MASK 0x06u

static bool starts(const char *s, const char *p) { return strncmp(s, p, strlen(p)) == 0; }

// Exact logic mirrored from runtime/coop/liveworld.inc
static bool liveworld_mask_is_ui_only(uint32_t mask) {
    return mask != 0 && (mask & ~LW_UI_PAUSE_MASK) == 0;
}

static bool liveworld_getdemo_item_safe(const char *item) {
    if (!item || !item[0]) return false;
    if (starts(item, "KeyItem") || starts(item, "Obj_DungeonClearSeal") || starts(item, "Obj_KorokNuts") ||
        starts(item, "Obj_DRStone") || starts(item, "Obj_WarpDLC") || starts(item, "Obj_HeroSoul") ||
        starts(item, "Obj_Proof") || starts(item, "Obj_DLC_") || starts(item, "PlayerStole") ||
        !strcmp(item, "Weapon_Sword_070") || !strcmp(item, "Weapon_Sword_071") ||
        !strcmp(item, "Weapon_Sword_072") || !strcmp(item, "Weapon_Bow_071") ||
        !strcmp(item, "GameRomPlayer"))
        return false;
    return starts(item, "Weapon_") || starts(item, "Item_") || starts(item, "Animal_") ||
           starts(item, "PutRupee") || starts(item, "Obj_Rupee") || starts(item, "BeeHome") ||
           starts(item, "Armor_");
}

// Simulated enter/exit/escalate state machine matching liveworld.inc
typedef struct {
    bool world_frozen;
    bool skipped_freeze;
    int native_enter_calls;
    int native_exit_calls;
} LwSim;

static void sim_enter(LwSim *s, uint32_t mask, bool coop_live) {
    if (coop_live && liveworld_mask_is_ui_only(mask)) {
        s->skipped_freeze = true;
        s->world_frozen = false;
        return;
    }
    s->world_frozen = true;
    s->skipped_freeze = false;
    s->native_enter_calls++;
}

static void sim_frame_escalate(LwSim *s, uint32_t mask) {
    if (s->skipped_freeze && !s->world_frozen && (mask & ~LW_UI_PAUSE_MASK)) {
        s->world_frozen = true;
        s->skipped_freeze = false;
        s->native_enter_calls++;
    }
}

static void sim_exit(LwSim *s) {
    if (!s->world_frozen && s->skipped_freeze) {
        s->skipped_freeze = false;
        return;
    }
    s->world_frozen = false;
    s->skipped_freeze = false;
    s->native_exit_calls++;
}

static void test_pause_masks(void) {
    // UI-only masks
    assert(!liveworld_mask_is_ui_only(0x00));
    assert(liveworld_mask_is_ui_only(0x02));  // PauseMenu / Map
    assert(liveworld_mask_is_ui_only(0x04));  // QuickSelect
    assert(liveworld_mask_is_ui_only(0x06));  // Both UI bits
    // Critical masks MUST freeze natively
    assert(!liveworld_mask_is_ui_only(0x20));   // System / Save / Load
    assert(!liveworld_mask_is_ui_only(0x22));   // PauseMenu + Save/Load
    assert(!liveworld_mask_is_ui_only(0x80));   // Applet
    assert(!liveworld_mask_is_ui_only(0x200));  // Ground/Map streaming load
    assert(!liveworld_mask_is_ui_only(0x202));  // Map + Ground load
    printf("[PASS] test_pause_masks\n");
}

static void test_state_machine_balance(void) {
    // 1. Open inventory -> close inventory: 0 native freezes, 0 native unfreezes
    LwSim s = {0};
    sim_enter(&s, 0x02, true);
    assert(!s.world_frozen && s.skipped_freeze);
    assert(s.native_enter_calls == 0 && s.native_exit_calls == 0);
    sim_exit(&s);
    assert(!s.world_frozen && !s.skipped_freeze);
    assert(s.native_enter_calls == 0 && s.native_exit_calls == 0);

    // 2. Open inventory (live) -> open Save/Load (0x22) -> close all: MUST balance 1 enter + 1 exit!
    sim_enter(&s, 0x02, true);
    assert(!s.world_frozen && s.skipped_freeze);
    sim_frame_escalate(&s, 0x22);
    assert(s.world_frozen && !s.skipped_freeze && s.native_enter_calls == 1);
    sim_exit(&s);
    assert(!s.world_frozen && !s.skipped_freeze);
    assert(s.native_enter_calls == 1 && s.native_exit_calls == 1);

    // 3. Ground loading pause (0x200): native enter + native exit
    sim_enter(&s, 0x200, true);
    assert(s.world_frozen && s.native_enter_calls == 2);
    sim_exit(&s);
    assert(!s.world_frozen && s.native_exit_calls == 2);

    // 4. Rapid open/close stress (100 cycles)
    for (int i = 0; i < 100; i++) {
        sim_enter(&s, (i & 1) ? 0x02 : 0x04, true);
        sim_exit(&s);
    }
    assert(s.native_enter_calls == 2 && s.native_exit_calls == 2);
    printf("[PASS] test_state_machine_balance\n");
}

static void test_getdemo_whitelist(void) {
    // Safe standard pickups -> non-blocking HUD toast
    assert(liveworld_getdemo_item_safe("Weapon_Sword_001"));
    assert(liveworld_getdemo_item_safe("Weapon_Bow_002"));
    assert(liveworld_getdemo_item_safe("Weapon_Shield_001"));
    assert(liveworld_getdemo_item_safe("Item_Fruit_A"));
    assert(liveworld_getdemo_item_safe("Item_Ore_A"));
    assert(liveworld_getdemo_item_safe("Animal_Insect_F"));
    assert(liveworld_getdemo_item_safe("PutRupee_Red"));
    assert(liveworld_getdemo_item_safe("Armor_001_Upper"));

    // Quest / key / progression items -> MUST stay native
    assert(!liveworld_getdemo_item_safe(""));
    assert(!liveworld_getdemo_item_safe(NULL));
    assert(!liveworld_getdemo_item_safe("GameRomPlayer"));
    assert(!liveworld_getdemo_item_safe("KeyItem_001"));
    assert(!liveworld_getdemo_item_safe("Obj_DungeonClearSeal"));
    assert(!liveworld_getdemo_item_safe("Obj_KorokNuts"));
    assert(!liveworld_getdemo_item_safe("Obj_DRStone_Get"));
    assert(!liveworld_getdemo_item_safe("Obj_HeroSoul_Zora"));
    assert(!liveworld_getdemo_item_safe("PlayerStole2"));
    assert(!liveworld_getdemo_item_safe("Weapon_Sword_070"));  // Master Sword
    assert(!liveworld_getdemo_item_safe("Weapon_Bow_071"));    // Bow of Light
    printf("[PASS] test_getdemo_whitelist\n");
}

static void test_vfr_double_tick_pacing(void) {
    // Simulate 60 fps where BOTW calls VFR::updateInterval twice per presented frame (e.g. 1 ms + 15.667 ms).
    // With live_menu using `smooth` instead of `period`, cumulative `given` must track `real` at 1.0x (not 2.0x).
    double period = 1.0 / 60.0;
    double smooth = period, real = 0, given = 0, last_step = 0;
    for (int f = 0; f < 300; f++) {  // 5 seconds at 60 fps = 600 VFR updates
        double dts[2] = {0.001, period - 0.001};
        for (int k = 0; k < 2; k++) {
            double s = dts[k];
            smooth += (s - smooth) * 0.05;
            real += s;
            double step = smooth + (real - given) * 0.02;
            if (last_step > 0 && step > last_step * 1.03) step = last_step * 1.03;
            if (last_step > 0 && step < last_step * 0.97) step = last_step * 0.97;
            if (step < 1.0 / 360.0) step = 1.0 / 360.0;
            if (step > 0.05) step = 0.05;
            last_step = step;
            given += step;
        }
    }
    double ratio = given / real;
    assert(fabs(ratio - 1.0) < 0.05);  // within 5% of 1.0x real-time (NOT 2.0x!)
    printf("[PASS] test_vfr_double_tick_pacing (given/real = %.4f)\n", ratio);
}

int main(void) {
    test_pause_masks();
    test_state_machine_balance();
    test_getdemo_whitelist();
    test_vfr_double_tick_pacing();
    printf("ALL LIVEWORLD TESTS PASSED\n");
    return 0;
}
