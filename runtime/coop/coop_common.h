// Small helpers every co-op part uses (2026-12-24): one place, included before the parts, so nobody has to declare them again.
// The unit tests take only the arithmetic (COOP_COMMON_MATH_ONLY) and bring their own pretend game for the rest.
#ifndef COOP_COMMON_H
#define COOP_COMMON_H
#include <math.h>
#include <string.h>

static bool starts(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }
static float dist3(const float a[3], const float b[3]) {
    float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}
// A quaternion x y z w and a position -> the game's 3x4 matrix, and its rotation part back.
static void quat_mtx(const float q[4], const float p[3], float m[12]) {
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float r[12] = {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), p[0],
                   2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), p[1],
                   2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y), p[2]};
    memcpy(m, r, sizeof r);
}
static void mtx_quat(const float m[12], float q[4]) {  // rotation part of a row-major 3x4 -> quaternion x y z w
    float r00 = m[0], r01 = m[1], r02 = m[2], r10 = m[4], r11 = m[5], r12 = m[6], r20 = m[8], r21 = m[9], r22 = m[10];
    float tr = r00 + r11 + r22;
    if (tr > 0) {
        float s = sqrtf(tr + 1.0f) * 2;
        q[3] = 0.25f * s, q[0] = (r21 - r12) / s, q[1] = (r02 - r20) / s, q[2] = (r10 - r01) / s;
    } else if (r00 > r11 && r00 > r22) {
        float s = sqrtf(1.0f + r00 - r11 - r22) * 2;
        q[3] = (r21 - r12) / s, q[0] = 0.25f * s, q[1] = (r01 + r10) / s, q[2] = (r02 + r20) / s;
    } else if (r11 > r22) {
        float s = sqrtf(1.0f + r11 - r00 - r22) * 2;
        q[3] = (r02 - r20) / s, q[0] = (r01 + r10) / s, q[1] = 0.25f * s, q[2] = (r12 + r21) / s;
    } else {
        float s = sqrtf(1.0f + r22 - r00 - r11) * 2;
        q[3] = (r10 - r01) / s, q[0] = (r02 + r20) / s, q[1] = (r12 + r21) / s, q[2] = 0.25f * s;
    }
    float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (!(n > 0.5f && n < 2.0f)) { q[0] = q[1] = q[2] = 0, q[3] = 1; return; }
    for (int k = 0; k < 4; k++) q[k] /= n;
}

#ifndef COOP_COMMON_MATH_ONLY
// Our own Link as last read (filled every frame in avatar.inc).
// world_since_ns: avatar spawning may start 3 s after it (reset by deaths and avatar deletions too).
// placed_since_ns: only the player's own placement (load done), for the shared enemies.
static struct { float pos[3]; uint64_t at_ns; bool have; uint64_t world_since_ns, placed_since_ns; float ground, vertical, lateral; } last_local;

// A world counts as loaded once the player has a position away from the origin (during a load PlayerInfo exists
// with 0,0,0) and a player actor, for 3 seconds without a break: no actor is created during a stage load.
static bool local_in_world(void) {
    return last_local.world_since_ns && plat_now_ns() - last_local.world_since_ns > 3000000000ull;
}

static bool in_guest(uint64_t a) { return a >= GUEST_LO && a < GUEST_HI; }
static uint64_t player_info_ptr(void) {
    uint64_t p = g_site.player_info ? LD64(g_site.player_info) : 0;
    return in_guest(p) ? p : 0;
}
#endif
#endif
