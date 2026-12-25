// Unit test for the state kept per player (runtime/coop/player_state.inc), with the real structure: 3+ players must not
// share it (#125: hair, effect and sound carriers leaked between them), and only the thread that works on an extra player
// may see that player through rp.
//   clang -O1 -Wall -Wno-unused-function -Iruntime tests/test_coop_multi.c -o test_coop_multi.exe
#undef NDEBUG
#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coop_net.h"
#include "coop/player_state.inc"

// What the avatar code does each frame: a new avatar gets new carriers, the same one keeps its own.
static int made;
static void tick(uint64_t actor, uint64_t effect) {
    if (rp->hn.actor != actor) {
        rp->hn.actor = actor;
        for (int i = 0; i < HN_N; i++) rp->hn.n[i].node = (uint64_t)++made;
    }
    if (rp->chemfx.h != effect) rp->chemfx.h = effect, made++;
    if (!rp->magne_snd_pup.actor) rp->magne_snd_pup.actor = actor + 1, made++;
    if (!rp->eat_snd_pup.actor) rp->eat_snd_pup.actor = actor + 2, made++;
    rp->gearlag.held_n[0]++;
}

static void fresh(const PlayerState *p) {
    assert(p->avl.sw_was_anim == -1 && p->nodepos_avatar.choice == -1 && p->ears.rows == -1);
    assert(!p->avatar.actor && !p->armor_pup[0].actor && !p->hr.have && !p->col.on);
}

static void *other_thread(void *seen) {
    *(PlayerState **)seen = rp;
    return NULL;
}

int main(void) {
    assert(rp == &rp_partner);
    fresh(&rp_partner);
    PlayerState *extra[2];
    for (int k = 0; k < 2; k++) {
        extra[k] = malloc(sizeof *extra[k]);
        assert(extra[k]);
        *extra[k] = (PlayerState)PLAYER_FRESH;
        fresh(extra[k]);
    }
    for (int frame = 0; frame < 100; frame++) {
        tick(0x1000, 1);
        for (int k = 0; k < 2; k++) rp = extra[k], tick(0x2000u + 0x1000u * (unsigned)k, 2u + (unsigned)k);
        rp = &rp_partner;
    }
    assert(made == 3 * (HN_N + 3));  // (each player's things once, not again every frame)
    assert(rp_partner.hn.actor == 0x1000 && extra[0]->hn.actor == 0x2000 && extra[1]->hn.actor == 0x3000);
    assert(rp_partner.gearlag.held_n[0] == 100 && extra[1]->gearlag.held_n[0] == 100);
    printf("PASS each player keeps their own state\n");

    rp = extra[0];
    PlayerState *seen = NULL;
    pthread_t t;
    assert(!pthread_create(&t, NULL, other_thread, &seen) && !pthread_join(t, NULL));
    assert(seen == &rp_partner && rp == extra[0]);
    printf("PASS other threads see the partner meanwhile\n");
    free(extra[0]);
    free(extra[1]);
    return 0;
}
