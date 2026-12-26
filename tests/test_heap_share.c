// runtime/nvn/vulkan/heap_share.h: the part of the game's heap a game may give the GPU beside another game's (Linux, amdgpu).
// The first cases are a Legion Go's own counters (Z1 Extreme, 16 GB of which 3 GB are VRAM); the others are made up.
#include <stdio.h>
#include "nvn/vulkan/heap_share.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
#define HEAP 3142

static uint64_t share(int64_t gtt_total, int64_t gtt_used, int64_t vram_total, int64_t vram_used, int games) {
    const PerfGpuMemory m = {gtt_total, gtt_used, vram_total, vram_used};
    return heap_share_mb(HEAP, &m, games);
}

int main(void) {
    // Legion Go, Steam's Gaming Mode: player 1 alone has all of its heap in the GTT, player 2 what is left of it
    CHECK(share(6316, 143, 3072, 300, 1) == HEAP);
    uint64_t p2 = share(6316, 143 + HEAP + 60, 3072, 1300, 1);
    CHECK(p2 >= HEAP_SHARE_LEAST && p2 < HEAP);
    CHECK(143 + HEAP + 60 + (int64_t)p2 + 60 <= 6316 - 400);
    // ... with player 2 expected, player 1 leaves about as much as it takes
    uint64_t one = share(6316, 143, 3072, 300, 2), two = share(6316, 143 + (int64_t)one + 60, 3072, 1300, 1);
    CHECK(one >= 2700 && one < HEAP && two >= 2700 && two < HEAP);
    CHECK(143 + (int64_t)one + 60 + (int64_t)two + 60 <= 6316 - 400);
    // ... after another game, Steam's own programs still hold 842 MB of it
    one = share(6316, 842, 3072, 200, 2), two = share(6316, 842 + (int64_t)one + 60, 3072, 1300, 1);
    CHECK(one >= HEAP_SHARE_LEAST && one < HEAP && two >= HEAP_SHARE_LEAST && two < HEAP);
    // ... player 1 leaves player 2 enough or takes all it can, its textures larger than planned too (1080p: 1900 MB of VRAM
    // used); 200 MB stay free for what both take later
    for (int64_t used = 0; used < 2000; used++) {
        one = share(6316, used, 3072, 200, 2), two = share(6316, used + (int64_t)one + 60, 3072, 1900, 1);
        CHECK(one == HEAP || (two >= HEAP_SHARE_LEAST && two < HEAP));
        CHECK(one == HEAP || used + (int64_t)one + 60 + (int64_t)two + 60 + 108 <= 6316 - 200);
    }
    // ... beside a desktop that holds 936 MB of it, two halves are too little: player 1 all it can, player 2 none
    one = share(6316, 936, 3072, 700, 2);
    CHECK(one == HEAP && share(6316, 936 + HEAP + 60, 3072, 1700, 1) == 0);
    // ... player 3 none: never the few hundred MB left
    CHECK(share(6316, 143 + HEAP + 60 + (int64_t)p2 + 60, 3072, 2900, 1) == 0);
    // a GPU with little VRAM (Steam Deck: 1 GB) keeps its textures in the GTT: room is left for them
    CHECK(share(8128, 300, 1024, 500, 1) == HEAP);
    CHECK(share(8128, 300 + HEAP + 700, 1024, 1000, 1) < share(8128, 300 + HEAP + 700, 8192, 1000, 1));
    // ... player 2 there, with up to 800 MB held by other programs: always enough of its heap
    for (int64_t used = 0; used <= 800; used++) CHECK(share(8128, used + HEAP + 50, 1024, 1024, 1) >= HEAP_SHARE_LEAST);
    // plenty of RAM: all whole
    CHECK(share(15900, 400, 8176, 900, 1) == HEAP && share(15900, 400, 8176, 900, 2) == HEAP);
    CHECK(share(15900, 400 + HEAP + 60, 8176, 2400, 1) == HEAP);
    // whole 2 MB pages; the limit itself; counters that make no sense: as if it fits, as before
    for (int64_t used = 0; used < 6316; used++) CHECK(!(share(6316, used, 4096, 0, 1 + used % 3) & 1));
    CHECK(share(HEAP + HEAP_SHARE_KEEP, 0, 4096, 0, 1) == HEAP);
    CHECK(share(HEAP_SHARE_LEAST + HEAP_SHARE_KEEP, 0, 4096, 0, 1) == HEAP_SHARE_LEAST);
    CHECK(share(HEAP_SHARE_LEAST + HEAP_SHARE_KEEP - HEAP_SHARE_SPARE, 0, 4096, 0, 1) == HEAP_SHARE_LEAST);
    CHECK(share(HEAP_SHARE_LEAST + HEAP_SHARE_KEEP - HEAP_SHARE_SPARE - 1, 0, 4096, 0, 1) == 0);
    CHECK(share(0, 0, 0, 0, 1) == HEAP && share(6316, -1, 4096, 0, 1) == HEAP && share(6316, 7000, 4096, 0, 2) == 0);
    if (fails) return 1;
    printf("heap share: ok\n");
    return 0;
}
