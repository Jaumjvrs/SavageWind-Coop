// Linux, amdgpu: how much of the game's heap this game may give the GPU (exec_memory.c backend_heap_set).
//
// The heap is GPU memory mapped at the game's addresses: about 3 GB of what the GPU may use of the RAM (GTT, half of it by
// default). Split screen wants one for each player. Where they don't fit, as on a handheld with 16 GB (Legion Go: 6316 MB of
// GTT, two heaps are 6284 MB), amdgpu moves a whole heap out and the other in at every submission: the RAM fills up, and
// split screen stops before player 2 is in the world. So each game that player 1's starts takes what is left: its heap's
// first part, and draws copy what they use of the rest (guest_direct, as past the end of a heap that grew; gsnap_info for
// what vertex shaders read by address). Sizes in MB. Tests: make test-heap-share.
#pragma once
#include <stdint.h>
#include "../../perfmon.h"

#define HEAP_SHARE_KEEP 512      // left free: this game's other buffers there (~60 MB), Steam's overlay, other programs
#define HEAP_SHARE_KEEP_NEXT 64  // ... and those of each game started after it
#define HEAP_SHARE_SPARE 256     // ... what the last game may take of that rather than do without a part of the heap, or all of it
#define HEAP_SHARE_TEXTURES 1280 // what a game's textures and targets take; where the VRAM is full they go to the GTT too
// Less is no use. The game's compute shaders write to the heap by address, up to its first 2400 MB (its particles; six places
// of the map traced), and what they write past the shared part is lost. (2000 MB: 2 frames per second, too)
#define HEAP_SHARE_LEAST 2440

// The part to share of a heap of `size`: all of it where it fits, 0 where the shaders are better off without it. `games`:
// how many of them are to fit, this one and those that will be started after it (1: this one).
static inline uint64_t heap_share_mb(uint64_t size, const PerfGpuMemory *m, int games) {
    if (m->gtt_total <= 0 || m->gtt_used < 0) return size;  // (not known: as if it fits)
    int64_t vram = m->vram_total > m->vram_used && m->vram_used >= 0 ? m->vram_total - m->vram_used : 0;
    for (int n = games; n > 0; n--) {
        int64_t textures = n * HEAP_SHARE_TEXTURES > vram ? n * HEAP_SHARE_TEXTURES - vram : 0;
        int64_t left = m->gtt_total - m->gtt_used - HEAP_SHARE_KEEP - (n - 1) * HEAP_SHARE_KEEP_NEXT - textures;
        int64_t most = (left + HEAP_SHARE_SPARE / n) / n;  // (less for the first games: the last one's room is there then)
        if (most >= (int64_t)size) return size;
        if (left / n >= HEAP_SHARE_LEAST) return (uint64_t)(left / n) & ~1ull;  // (2 MB pages)
        if (most >= HEAP_SHARE_LEAST) return HEAP_SHARE_LEAST;
    }
    return 0;
}
