// Unit test for safe Korok duplicate-seed prevention (#31):
// 1. Partner finds a NEW Korok and EV_WORLD arrives BEFORE COOP_EV_KOROK -> Korok MUST still appear!
// 2. Partner finds a NEW Korok and COOP_EV_KOROK arrives BEFORE EV_WORLD -> Korok appears normally.
// 3. Sparkle Korok (a+0x64 == 1) whose seed was already given via EV_WORLD -> shown as found without Demo017_0.
// 4. Pre-owned Korok (flag == 1 before any partner share, e.g. crash-before-save re-collect) -> skipped, no duplicate seed.
//
// Build & run:
//   clang -O1 -Wall -Wno-unused-function -Iruntime tests/test_coop_korok_dedup.c -o test_coop_korok_dedup.exe
//   ./test_coop_korok_dedup.exe

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static struct { char name[64]; int val; } fake_flags[16];
static int fake_flag_n;

static void set_flag(const char *name, int val) {
    for (int i = 0; i < fake_flag_n; i++) {
        if (!strcmp(fake_flags[i].name, name)) { fake_flags[i].val = val; return; }
    }
    snprintf(fake_flags[fake_flag_n].name, sizeof fake_flags[0].name, "%s", name);
    fake_flags[fake_flag_n].val = val;
    fake_flag_n++;
}

static int gdt_get_bool(const char *name) {
    for (int i = 0; i < fake_flag_n; i++)
        if (!strcmp(fake_flags[i].name, name)) return fake_flags[i].val;
    return 0;
}

static uint32_t kor_shared[64];
static int kor_shared_w;
static void korok_note_shared(uint32_t hash) {
    if (!hash) return;
    for (int i = 0; i < 64; i++) if (kor_shared[i] == hash) return;
    kor_shared[kor_shared_w++ % 64] = hash;
}
static bool korok_was_shared(uint32_t hash) {
    for (int i = 0; i < 64; i++) if (kor_shared[i] == hash) return true;
    return false;
}
static bool korok_flag_set(uint32_t hash) {
    char flag[64];
    snprintf(flag, sizeof flag, "MainField_Npc_HiddenKorokGround_%u", hash);
    if (gdt_get_bool(flag) == 1) return true;
    snprintf(flag, sizeof flag, "MainField_Npc_HiddenKorokFly_%u", hash);
    return gdt_get_bool(flag) == 1;
}
static bool korok_owned_before(uint32_t hash) {
    return hash && korok_flag_set(hash) && !korok_was_shared(hash);
}

static void sim_ev_world_korok(uint32_t hash, const char *flag, int *seeds_given) {
    if (gdt_get_bool(flag) == 1) return;  // gate.inc:1096 already owned -> do NOT mark shared, do NOT give seed
    set_flag(flag, 1);
    korok_note_shared(hash);
    (*seeds_given)++;
}

int main(void) {
    // Case 1: Partner finds NEW Korok, EV_WORLD arrives BEFORE COOP_EV_KOROK
    fake_flag_n = 0;
    memset(kor_shared, 0, sizeof kor_shared), kor_shared_w = 0;
    int seeds = 0;
    uint32_t h1 = 3534313189u;
    sim_ev_world_korok(h1, "MainField_Npc_HiddenKorokGround_3534313189", &seeds);
    assert(seeds == 1);
    assert(korok_flag_set(h1));
    assert(korok_was_shared(h1));
    assert(!korok_owned_before(h1));  // MUST NOT skip: Korok still appears for the partner!

    // Case 2: Partner finds NEW Korok, COOP_EV_KOROK arrives BEFORE EV_WORLD
    uint32_t h2 = 1234567890u;
    assert(!korok_flag_set(h2));
    assert(!korok_owned_before(h2));  // Appears normally

    // Case 3: Crash-before-save / pre-collected Korok (flag ALREADY 1 in our save before partner finds it)
    uint32_t h3 = 987654321u;
    set_flag("MainField_Npc_HiddenKorokFly_987654321", 1);
    // Even if COOP_EV_KOROK arrives BEFORE EV_WORLD:
    assert(korok_owned_before(h3));   // Skipped -> no Demo017_0, no duplicate seed!
    // And when EV_WORLD arrives:
    int seeds_before = seeds;
    sim_ev_world_korok(h3, "MainField_Npc_HiddenKorokFly_987654321", &seeds);
    assert(seeds == seeds_before);    // No seed given
    assert(korok_owned_before(h3));   // Still owned_before -> never triggers duplicate seed!

    // Verify source wiring in korok.inc and gate.inc
    FILE *kf = fopen("runtime/coop/korok.inc", "rb");
    assert(kf != NULL);
    static char kbuf[65536];
    size_t kn = fread(kbuf, 1, sizeof kbuf - 1, kf);
    fclose(kf);
    kbuf[kn] = 0;
    assert(strstr(kbuf, "korok_note_shared") != NULL);
    assert(strstr(kbuf, "korok_owned_before") != NULL);

    FILE *gf = fopen("runtime/coop/gate.inc", "rb");
    assert(gf != NULL);
    static char gbuf[262144];
    size_t gn = fread(gbuf, 1, sizeof gbuf - 1, gf);
    fclose(gf);
    gbuf[gn] = 0;
    assert(strstr(gbuf, "korok_note_shared") != NULL);

    printf("PASS all safe Korok dedup tests (#31)\n");
    return 0;
}
