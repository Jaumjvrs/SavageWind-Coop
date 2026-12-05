// Unit tests for Live-World per-frame unfreeze state machine and VFR double-tick pacing.
// Build & run: clang -O2 -Wall -Wextra -o /tmp/sw-build/test_liveworld.exe tests/test_liveworld.c -lm && /tmp/sw-build/test_liveworld.exe
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define LW_UI_PAUSE_MASK 0x06u

static bool liveworld_mask_is_ui_only(uint32_t mask) {
    return mask != 0 && (mask & ~LW_UI_PAUSE_MASK) == 0;
}

typedef struct {
    bool unfrozen;
    int exit_pause_calls;
    int enter_pause_calls;
} LwSim;

static void sim_frame(LwSim *s, uint32_t act, uint32_t req, bool enabled) {
    uint32_t combined = act | req;
    if (act == 0) {
        s->unfrozen = false;
        return;
    }
    if (s->unfrozen && (!enabled || !liveworld_mask_is_ui_only(combined))) {
        s->enter_pause_calls++;
        s->unfrozen = false;
        return;
    }
    if (!enabled) return;
    if (!s->unfrozen && liveworld_mask_is_ui_only(combined)) {
        s->exit_pause_calls++;
        s->unfrozen = true;
    }
}

static void test_pause_masks(void) {
    assert(!liveworld_mask_is_ui_only(0x00));
    assert(liveworld_mask_is_ui_only(0x02));   // PauseMenu / Map
    assert(liveworld_mask_is_ui_only(0x04));   // QuickSelect
    assert(liveworld_mask_is_ui_only(0x06));   // Both UI bits
    assert(!liveworld_mask_is_ui_only(0x20));  // System / Save / Load
    assert(!liveworld_mask_is_ui_only(0x22));  // PauseMenu + Save/Load
    assert(!liveworld_mask_is_ui_only(0x80));  // Applet
    assert(!liveworld_mask_is_ui_only(0x200)); // Ground/Map streaming load
    printf("[PASS] test_pause_masks\n");
}

static void test_per_frame_state_machine(void) {
    LwSim s = {0};

    // 1. Default OFF: opening menu does nothing
    sim_frame(&s, 0x02, 0x00, false);
    assert(!s.unfrozen && s.exit_pause_calls == 0 && s.enter_pause_calls == 0);

    // 2. Enabled: open inventory -> exitWorldPause called once; stays unfrozen across frames; closes cleanly
    sim_frame(&s, 0x02, 0x00, true);
    assert(s.unfrozen && s.exit_pause_calls == 1);
    sim_frame(&s, 0x02, 0x00, true);
    assert(s.unfrozen && s.exit_pause_calls == 1);
    sim_frame(&s, 0x00, 0x00, true);
    assert(!s.unfrozen && s.enter_pause_calls == 0);

    // 3. Open inventory (unfrozen) -> Save/Load arrives (0x22) -> re-engages enterWorldPause once
    sim_frame(&s, 0x02, 0x00, true);
    assert(s.unfrozen && s.exit_pause_calls == 2);
    sim_frame(&s, 0x02, 0x20, true);
    assert(!s.unfrozen && s.enter_pause_calls == 1);
    sim_frame(&s, 0x00, 0x00, true);
    assert(!s.unfrozen && s.enter_pause_calls == 1);

    // 4. Setting toggled OFF while menu is open -> re-engages enterWorldPause cleanly
    sim_frame(&s, 0x04, 0x00, true);
    assert(s.unfrozen && s.exit_pause_calls == 3);
    sim_frame(&s, 0x04, 0x00, false);
    assert(!s.unfrozen && s.enter_pause_calls == 2);

    // 5. Critical pause directly (0x200 Ground load) -> never unfrozen
    sim_frame(&s, 0x200, 0x00, true);
    assert(!s.unfrozen && s.exit_pause_calls == 3);
    printf("[PASS] test_per_frame_state_machine\n");
}

static void test_vfr_double_tick_pacing(void) {
    double period = 1.0 / 60.0;
    double smooth = period, real = 0, given = 0, last_step = 0;
    for (int f = 0; f < 300; f++) {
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
    assert(fabs(ratio - 1.0) < 0.05);
    printf("[PASS] test_vfr_double_tick_pacing (given/real = %.4f)\n", ratio);
}

int main(void) {
    test_pause_masks();
    test_per_frame_state_machine();
    test_vfr_double_tick_pacing();
    printf("ALL LIVEWORLD TESTS PASSED\n");
    return 0;
}
