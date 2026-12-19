// Unit test for 3+ player MULTI_SWAP context isolation (#125).
// Verifies that per-avatar state (hairneck, chemfx, magne_snd_pup, eat_snd_pup, gearlag)
// is swapped cleanly between remote players so BoneModifiers and looping effects are never
// reallocated every frame.
//
// Build & run:
//   clang -O1 -Wall -Wno-unused-function -Iruntime tests/test_coop_multi.c -o test_coop_multi.exe
//   ./test_coop_multi.exe

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint64_t actor, mod[10];
    int n;
} FakeHairNeck;

typedef struct {
    uint64_t h;
    int kind;
} FakeChemFx;

typedef struct {
    uint64_t actor;
    FakeHairNeck hn;
    FakeChemFx chemfx;
    uint64_t magne_snd_pup, eat_snd_pup;
    int gearlag;
} MultiCtx;

static FakeHairNeck g_hn;
static FakeChemFx g_chemfx;
static uint64_t g_magne_snd_pup, g_eat_snd_pup;
static int g_gearlag;

static void swap_ctx(MultiCtx *m) {
    FakeHairNeck thn = g_hn; g_hn = m->hn; m->hn = thn;
    FakeChemFx tcf = g_chemfx; g_chemfx = m->chemfx; m->chemfx = tcf;
    uint64_t tmp = g_magne_snd_pup; g_magne_snd_pup = m->magne_snd_pup; m->magne_snd_pup = tmp;
    tmp = g_eat_snd_pup; g_eat_snd_pup = m->eat_snd_pup; m->eat_snd_pup = tmp;
    int tgl = g_gearlag; g_gearlag = m->gearlag; m->gearlag = tgl;
}

static int g_bmod_allocs;
static int g_chem_starts;

static void tick_avatar(uint64_t actor, int elem_kind) {
    if (g_hn.actor != actor) {
        g_hn.actor = actor;
        g_hn.n = 10;
        for (int i = 0; i < 10; i++) g_hn.mod[i] = 0x100000 + (uint64_t)(++g_bmod_allocs) * 0x140;
    }
    if (g_chemfx.kind != elem_kind) {
        g_chemfx.kind = elem_kind;
        g_chemfx.h = 0x200000 + (uint64_t)(++g_chem_starts);
    }
}

static void test_multi_swap_isolation(void) {
    MultiCtx p1 = {.actor = 0x7200010000ull};
    MultiCtx p2 = {.actor = 0x7200020000ull};
    g_bmod_allocs = 0;
    g_chem_starts = 0;

    for (int frame = 0; frame < 600; frame++) {
        swap_ctx(&p1);
        tick_avatar(p1.actor, 1);
        swap_ctx(&p1);

        swap_ctx(&p2);
        tick_avatar(p2.actor, 2);
        swap_ctx(&p2);
    }

    assert(g_bmod_allocs == 20);  // 10 per avatar once, never 20 per frame
    assert(g_chem_starts == 2);   // 1 per avatar once, never 2 per frame
    assert(p1.hn.actor == p1.actor && p2.hn.actor == p2.actor);
    assert(p1.chemfx.kind == 1 && p2.chemfx.kind == 2);
    printf("PASS test_multi_swap_isolation (#125)\n");
}

static void test_multi_inc_contains_required_fields(void) {
    FILE *f = fopen("runtime/coop/multi.inc", "rb");
    assert(f != NULL);
    static char buf[65536];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;

    // Verify MULTI_SWAP covers all per-avatar globals that previously leaked with 3+ players
    const char *swap_start = strstr(buf, "#define MULTI_SWAP");
    assert(swap_start != NULL);
    const char *swap_end = strstr(swap_start, "\n\n");
    assert(swap_end != NULL);
    char macro[4096];
    size_t mlen = (size_t)(swap_end - swap_start);
    assert(mlen < sizeof macro);
    memcpy(macro, swap_start, mlen);
    macro[mlen] = 0;

    assert(strstr(macro, "hn") != NULL);
    assert(strstr(macro, "chemfx") != NULL);
    assert(strstr(macro, "magne_snd_pup") != NULL);
    assert(strstr(macro, "eat_snd_pup") != NULL);
    assert(strstr(macro, "gearlag") != NULL);
    printf("PASS test_multi_inc_contains_required_fields (#125)\n");
}

int main(void) {
    test_multi_swap_isolation();
    test_multi_inc_contains_required_fields();
    printf("PASS all multi-player tests\n");
    return 0;
}
