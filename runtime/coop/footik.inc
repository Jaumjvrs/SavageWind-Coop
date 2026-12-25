// Part of runtime/coop.c (included before coop/multi.inc, which runs it per extra avatar; state: rp->fik; uses objects.inc col /
// hcol, ragdoll.inc RagNode / rag_node_add / rag_node_del / r9 helpers, aim.inc bmod_*, looks.inc ray addresses).
//
// (FOOTIK, 2026-12-15, issue #122 and play tests: feet on slopes) On a slope the real Link's feet stand
// on the ground (the game's foot IK: the bone control's FootIkController; measured: ankles 7-17 cm apart, hips lower)
// while the avatar's stay level with each other, one foot in the air or in the ground. The game's own foot IK can not
// run on the avatar (any BoneControlUser crashes it: "accessing 0x188", 2026-12-15) and the reins' bone setter does
// nothing on its legs (BONETEST). So the avatar's legs are placed here, with bone modifier nodes (as ragdoll.inc
// does; the game applies node D after the animation: local L becomes L * D, children follow):
//   1. the animated pose of last frame is rebuilt from the final one with our D taken out (no feedback), and carried
//      to the avatar's matrix of this frame;
//   2. the ground under each ankle and each toe is found with a world raycast (terrain, ground, objects; our own Link
//      and this avatar's own collision body skipped);
//   3. each foot keeps its animated height above the avatar's base (the sender's position) but over the ground under
//      that foot (o = ground there - base); the hips go down by the lower foot's o (never up); each leg is bent with a
//      two-bone solve (knee turned about its hinge, then the leg turned about the hip onto the target) and the foot is
//      tilted along the slope (toe ground vs ankle ground, at most FIK_TILT_MAX);
//   4. the same D goes on the avatar's clothing copies with legs (slots 1 and 2; slot 0 follows the body by HAIRNECK).
// Only in standing / walking / crouching / guard / aim states (fik_anim_ok), blended in and out over FIK_BLEND_S;
// steps aside while the ragdoll pose drives the avatar. No packet change: the ground is this game's own.
// SAVAGEWIND_COOP_FOOTIK=0: off. Dev: SAVAGEWIND_COOP_FOOTIK_LOG=1: one line per 0.5 s (offsets, drop, tilt, error).
#define FIK_BLEND_S 0.2f
#define FIK_MAX_O 0.55f       // a foot more than this above / below the base: no ground for it (a ledge, a wall)
#define FIK_MAX_DROP 0.40f
#define FIK_TILT_MAX 0.6f     // radians (~34 deg)
#define FIK_LEG_GAIN 0.6f     // (measured against the real Link, see the target T)
#define FIK_TURN_MAX 2.1f     // radians (~120 deg): a larger turn of one bone is refused (with its whole leg)
// Game 1.9.0 physics RayCast helpers (found via FUN_7100bd78a0 / camera occlusion FUN_71006055fc)
#define A_RAY_CTOR         0x7001306b24ull  // (ray, ignore_group, 0xf)
#define A_RAY_DTOR         0x7001305278ull  // (ray)
#define A_RAY_LAYERS_WORLD 0x70012164b0ull  // (ray): enables layers 8, 10, 9, 2, 0xc (terrain, ground, trees, objects)
#define A_RAY_SET_SEG      0x70013054d0ull  // (ray, from[3], to[3])
#define A_RAY_CAST         0x7001306b80ull  // (ray, 0) -> bool hit
#define A_RAY_HIT_POS      0x70013060b4ull  // (ray, float out[3])
static const char *const fik_bones[FIK_N] = {"Skl_Root", "Leg_1_L", "Leg_2_L", "Ankle_L", "Leg_1_R", "Leg_2_R", "Ankle_R"};
static const int8_t fik_parent[FIK_N] = {-1, 0, 1, 2, 0, 4, 5};

static bool fik_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(FOOTIK);
    return on;
}
static bool fik_log_on(void) {
    static int on = -1;
    if (on < 0) { const char *e = sw_text(FOOTIK_LOG); on = e && *e == '1'; }
    return on;
}
static bool fik_anim_ok(unsigned a) {
    switch (a) {
    case COOP_ANIM_WAIT: case COOP_ANIM_WALK: case COOP_ANIM_RUN: case COOP_ANIM_DASH: case COOP_ANIM_SQUAT_WAIT:
    case COOP_ANIM_SQUAT_MOVE: case COOP_ANIM_GUARD: case COOP_ANIM_BOW: case COOP_ANIM_BOW_SHOOT: case COOP_ANIM_TIRED:
    case COOP_ANIM_BRAKE: case COOP_ANIM_TURN: case COOP_ANIM_TURN_LOCKON: case COOP_ANIM_LOOK_AROUND:
    case COOP_ANIM_THROW_AIM: case COOP_ANIM_CARRY: case COOP_ANIM_GET:
        return true;
    default:
        return false;
    }
}

// The ground's height under (x, z) between y0 (above) and y1 (below); this avatar's own body and our Link skipped.
static bool fik_ground(Cpu *c, float x, float y0, float y1, float z, float *gy) {
    if (!rp->fik.ray_mem) rp->fik.ray_mem = (uint64_t)(uintptr_t)hle_alloc(0x140);
    if (!rp->fik.ray_mem) return false;
    uint64_t pinfo = player_info_ptr(), pa = pinfo ? LD64(pinfo + 0x60) : 0;
    uint64_t phys = in_guest(pa) ? LD64(pa + 0x578) : 0;
    uint64_t ignore_grp = in_guest(phys) ? LD64(phys + 0x188) : 0;
    if (!in_guest(ignore_grp)) ignore_grp = 0;
    float from[3] = {x, y0, z}, to[3] = {x, y1, z};
    for (int step = 0; step < 3 && from[1] > to[1] + 0.01f; step++) {
        uint64_t m = rp->fik.ray_mem;
        memset((void *)(uintptr_t)m, 0, 0x100);
        memcpy((void *)(uintptr_t)(m + 0x100), from, 12);
        memcpy((void *)(uintptr_t)(m + 0x110), to, 12);
        Cpu saved = *c;
        c->x[0] = m; c->x[1] = ignore_grp; c->x[2] = 0xf;
        guest_call(c, A_RAY_CTOR);
        *c = saved;
        c->x[0] = m;
        guest_call(c, A_RAY_LAYERS_WORLD);
        *c = saved;
        c->x[0] = m; c->x[1] = m + 0x100; c->x[2] = m + 0x110;
        guest_call(c, A_RAY_SET_SEG);
        *c = saved;
        c->x[0] = m; c->x[1] = 0;
        guest_call(c, A_RAY_CAST);
        bool hit = (c->x[0] & 1) != 0;
        *c = saved;
        uint64_t rb = hit ? LD64(m + 0xe0) : 0;
        float hp[3] = {0, 0, 0};
        if (hit) {
            c->x[0] = m; c->x[1] = m + 0x120;
            guest_call(c, A_RAY_HIT_POS);
            *c = saved;
            memcpy(hp, (const void *)(uintptr_t)(m + 0x120), 12);
        }
        c->x[0] = m;
        guest_call(c, A_RAY_DTOR);
        *c = saved;
        if (!hit || !isfinite(hp[1])) return false;
        if (rb && (rb == rp->col.rb || rb == rp->hcol.rb)) { from[1] = hp[1] - 0.02f; continue; }  // (its own body: go on below)
        *gy = hp[1];
        return true;
    }
    return false;
}

// 3x3 rotation about unit axis u by angle t (rows)
static void fik_axis_rot(const float u[3], float t, float r[9]) {
    float cs = cosf(t), sn = sinf(t), k = 1 - cs, x = u[0], y = u[1], z = u[2];
    r[0] = cs + x * x * k,     r[1] = x * y * k - z * sn, r[2] = x * z * k + y * sn;
    r[3] = y * x * k + z * sn, r[4] = cs + y * y * k,     r[5] = y * z * k - x * sn;
    r[6] = z * x * k - y * sn, r[7] = z * y * k + x * sn, r[8] = cs + z * z * k;
}
static void fik_r9v(const float r[9], const float v[3], float o[3]) {
    o[0] = r[0] * v[0] + r[1] * v[1] + r[2] * v[2];
    o[1] = r[3] * v[0] + r[4] * v[1] + r[5] * v[2];
    o[2] = r[6] * v[0] + r[7] * v[1] + r[8] * v[2];
}
static float fik_len(const float v[3]) { return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
static void fik_cross(const float a[3], const float b[3], float o[3]) {
    o[0] = a[1] * b[2] - a[2] * b[1], o[1] = a[2] * b[0] - a[0] * b[2], o[2] = a[0] * b[1] - a[1] * b[0];
}
// the rotation taking direction a onto direction b (shortest)
static void fik_rot_between(const float a0[3], const float b0[3], float r[9]) {
    float la = fik_len(a0), lb = fik_len(b0), a[3], b[3], ax[3];
    static const float id[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    memcpy(r, id, sizeof id);
    if (la < 1e-5f || lb < 1e-5f) return;
    for (int i = 0; i < 3; i++) a[i] = a0[i] / la, b[i] = b0[i] / lb;
    fik_cross(a, b, ax);
    float s = fik_len(ax), cdot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    if (s < 1e-6f) return;
    for (int i = 0; i < 3; i++) ax[i] /= s;
    fik_axis_rot(ax, atan2f(s, cdot), r);
}
// m with its rotation turned by r (on the left, about m's own origin)
static void fik_turn(const float r[9], const float m[12], float o[12]) {
    float mr[9], nr[9];
    r9_of(m, mr);
    r9_mul(r, mr, nr);
    float t[12] = {nr[0], nr[1], nr[2], m[3], nr[3], nr[4], nr[5], m[7], nr[6], nr[7], nr[8], m[11]};
    memcpy(o, t, sizeof t);
}

static void fik_unlink(Cpu *c) {
    bool av = rp->fik.actor && rp->fik.actor == rp->avatar.actor && avatar_alive();
    for (int i = 0; i < FIK_N; i++) {
        if (rp->fik.n[i].on && av) rag_node_del(c, rp->fik.n[i].node, rp->fik.actor);
        rp->fik.n[i].on = false, rp->fik.n[i].have_d = false;
    }
    for (int s = 0; s < COOP_ARMOR_SLOTS; s++)
        for (int i = 0; i < FIK_N; i++) {
            if (rp->fik.pup[s].on[i] && rp->fik.pup[s].actor == rp->armor_pup[s].actor && pup_alive(&rp->armor_pup[s]))
                rag_node_del(c, rp->fik.pup[s].node[i], rp->fik.pup[s].actor);
            rp->fik.pup[s].on[i] = false;
        }
    rp->fik.have_last = false;
}
static void fik_release_all(void) {
    for (int i = 0; i < FIK_N; i++) bmod_release(&rp->fik.n[i].node);
    for (int s = 0; s < COOP_ARMOR_SLOTS; s++)
        for (int i = 0; i < FIK_N; i++) bmod_release(&rp->fik.pup[s].node[i]);
}
static void fik_pups_apply(Cpu *c, int i, const float d[12]) {
    for (int s = 1; s < COOP_ARMOR_SLOTS; s++) {  // (slot 0, head / hair: HAIRNECK puts it on the body's)
        uint64_t a = rp->armor_pup[s].actor && rp->armor_pup[s].frames >= 6 && pup_alive(&rp->armor_pup[s]) ? rp->armor_pup[s].actor : 0;
        if (rp->fik.pup[s].actor != a) {
            rp->fik.pup[s].actor = a;
            for (int k = 0; k < FIK_N; k++) bmod_release(&rp->fik.pup[s].node[k]);
            memset(rp->fik.pup[s].node, 0, sizeof rp->fik.pup[s].node);
            memset(rp->fik.pup[s].on, 0, sizeof rp->fik.pup[s].on);
            memset(rp->fik.pup[s].failed, 0, sizeof rp->fik.pup[s].failed);
        }
        if (!a || rp->fik.pup[s].failed[i]) continue;
        if (!rp->fik.pup[s].on[i]) {
            if (!rp->fik.pup[s].node[i] && !(rp->fik.pup[s].node[i] = bmod_new_named(c, fik_bones[i]))) continue;
            rp->fik.pup[s].on[i] = rag_node_add(c, a, rp->fik.pup[s].node[i]);
            if (!rp->fik.pup[s].on[i]) { rp->fik.pup[s].failed[i] = true, bmod_release(&rp->fik.pup[s].node[i]); continue; }  // (no legs)
        }
        memcpy((void *)(uintptr_t)(rp->fik.pup[s].node[i] + 0x68), d, 48);
    }
}

static void footik_frame(Cpu *c, const CoopState *rs, bool have) {
    bool live = fik_on() && rp->avatar.actor && avatar_alive() && rp->avatar.frames >= 6 && local_in_world();
    if (!live) {
        if (rp->fik.actor) fik_release_all(), memset(&rp->fik.n, 0, sizeof rp->fik.n), memset(rp->fik.pup, 0, sizeof rp->fik.pup), rp->fik.actor = 0, rp->fik.w = 0;
        return;
    }
    if (rp->fik.actor != rp->avatar.actor) {
        fik_release_all();
        memset(rp->fik.n, 0, sizeof rp->fik.n);
        memset(rp->fik.pup, 0, sizeof rp->fik.pup);
        rp->fik.actor = rp->avatar.actor, rp->fik.w = 0, rp->fik.o[0] = rp->fik.o[1] = rp->fik.tilt[0] = rp->fik.tilt[1] = 0, rp->fik.have_last = false;
    }
    uint64_t now = plat_now_ns();
    float dt = rp->fik.last_ns && now > rp->fik.last_ns ? (float)((now - rp->fik.last_ns) / 1e9) : 1 / 60.0f;
    if (dt > 0.1f) dt = 0.1f;
    rp->fik.last_ns = now;
    bool aside = rag_active_pose();
    bool want = have && !aside && fik_anim_ok(rs->anim);
    float w0 = rp->fik.w;
    rp->fik.w += want ? dt / FIK_BLEND_S : -dt / FIK_BLEND_S;
    rp->fik.w = rp->fik.w > 1 ? 1 : rp->fik.w < 0 ? 0 : rp->fik.w;
    if (aside) rp->fik.w = 0;
    if (rp->fik.w <= 0) {
        if (w0 > 0 || rp->fik.n[0].on) fik_unlink(c);
        rp->fik.o[0] = rp->fik.o[1] = rp->fik.tilt[0] = rp->fik.tilt[1] = 0;
        return;
    }
    for (int i = 0; i < FIK_N; i++) {
        struct RagNode *n = &rp->fik.n[i];
        if (n->on || n->failed) continue;
        if (!n->node && !(n->node = bmod_new_named(c, fik_bones[i]))) continue;
        n->on = rag_node_add(c, rp->fik.actor, n->node), n->have_d = false;
        if (!n->on) n->failed = true, bmod_release(&n->node);
    }
    for (int i = 0; i < FIK_N; i++)
        if (!rp->fik.n[i].on) return;  // (a bone missing: nothing placed)
    // 1. last frame's final pose, our D taken out -> the animated pose relative to each parent
    float W[FIK_N][12], rel[FIK_N][12], Wt[2][12], relt[2][12];
    static const char *const toes[2] = {"Toe_L", "Toe_R"};
    for (int i = 0; i < FIK_N; i++)
        if (!bone_matrix(c, rp->fik.actor, fik_bones[i], W[i])) return;
    for (int s = 0; s < 2; s++)
        if (!bone_matrix(c, rp->fik.actor, toes[s], Wt[s])) return;
    float a_now[12], a_prev[12], inv[12], t1[12], dinv[12];
    memcpy(a_now, (void *)(uintptr_t)(rp->fik.actor + ACTOR_MTX), sizeof a_now);
    memcpy(a_prev, rp->avatar.have_prev ? rp->avatar.mtx_prev : a_now, sizeof a_prev);
    for (int i = 0; i < FIK_N; i++) {
        int p = fik_parent[i];
        if (!mtx_inv(p < 0 ? a_prev : W[p], inv)) return;
        mtx_mul(inv, W[i], t1);
        if (rp->fik.n[i].have_d && mtx_inv(rp->fik.n[i].d, dinv)) mtx_mul(t1, dinv, rel[i]);
        else memcpy(rel[i], t1, sizeof t1);
    }
    for (int s = 0; s < 2; s++) {
        if (!mtx_inv(W[s ? 6 : 3], inv)) return;
        mtx_mul(inv, Wt[s], relt[s]);
    }
    float Wa[FIK_N][12];  // the animated pose at this frame's avatar matrix
    for (int i = 0; i < FIK_N; i++) mtx_mul(fik_parent[i] < 0 ? a_now : Wa[fik_parent[i]], rel[i], Wa[i]);
    // (log) how far last frame's placed ankles were from their targets
    float err[2] = {0, 0};
    if (rp->fik.have_last) err[0] = W[3][7] - rp->fik.last_target[0], err[1] = W[6][7] - rp->fik.last_target[1];
    // 2. the ground under each ankle and toe
    float base = a_now[7], o_t[2], tilt_t[2];
    for (int s = 0; s < 2; s++) {
        const float *an = Wa[s ? 6 : 3];
        float toe[12], g = 0, gt = 0;
        mtx_mul(an, relt[s], toe);
        o_t[s] = 0, tilt_t[s] = 0;
        float top = fmaxf(an[7], base) + 0.6f, bot = fminf(an[7], base) - 0.7f;
        if (!fik_ground(c, an[3], top, bot, an[11], &g) || fabsf(g - base) > FIK_MAX_O) continue;
        o_t[s] = g - base;
        float dx = toe[3] - an[3], dz = toe[11] - an[11], hd = sqrtf(dx * dx + dz * dz);
        if (hd > 0.05f && fik_ground(c, toe[3], top, bot, toe[11], &gt) && fabsf(gt - g) < 0.4f) {
            tilt_t[s] = atan2f(gt - g, hd);
            tilt_t[s] = tilt_t[s] > FIK_TILT_MAX ? FIK_TILT_MAX : tilt_t[s] < -FIK_TILT_MAX ? -FIK_TILT_MAX : tilt_t[s];
        }
    }
    float k = dt * 12 > 1 ? 1 : dt * 12;
    if (w0 <= 0) k = 1;  // (fresh in: no slide from 0)
    for (int s = 0; s < 2; s++) rp->fik.o[s] += (o_t[s] - rp->fik.o[s]) * k, rp->fik.tilt[s] += (tilt_t[s] - rp->fik.tilt[s]) * k;
    float oe[2] = {rp->fik.o[0] * rp->fik.w, rp->fik.o[1] * rp->fik.w};
    float drop = fminf(0, fminf(oe[0], oe[1]));
    // (the real Link's hips also go lower the steeper the ground: footik2-c 8 cm on ~34 deg vs 3 cm on a gentle slope,
    // beyond the lower foot's height): 0.3 m * (1 - cos(mean foot slope)), at most 6 cm
    float sl = (fabsf(rp->fik.tilt[0]) + fabsf(rp->fik.tilt[1])) * 0.5f, extra = 0.3f * (1 - cosf(sl)) * rp->fik.w;
    drop -= extra < 0.06f ? extra : 0.06f;
    if (drop < -FIK_MAX_DROP) drop = -FIK_MAX_DROP;
    // 3. the new pose
    float Wn[FIK_N][12], D[FIK_N][12], cur[12];
    memcpy(Wn[0], Wa[0], sizeof Wn[0]);
    Wn[0][7] += drop;
    if (!mtx_inv(Wa[0], inv)) return;
    mtx_mul(inv, Wn[0], D[0]);
    float target_y[2];
    for (int s = 0; s < 2; s++) {
        int H = s ? 4 : 1, K = H + 1, A = H + 2;
        float Hn[12], Kc[12], Ac[12];
        mtx_mul(Wn[0], rel[H], Hn);
        mtx_mul(Hn, rel[K], Kc);
        mtx_mul(Kc, rel[A], Ac);
        float h[3] = {Hn[3], Hn[7], Hn[11]}, kp[3] = {Kc[3], Kc[7], Kc[11]}, ap[3] = {Ac[3], Ac[7], Ac[11]};
        // (the real Link bends each leg by ~0.6 of the ground under it: probes footik-fik2 / footik2-b, gentle slope 7 vs
        // 11 cm, steep slope uphill leg 12 vs 20.5 cm shorter, downhill 4 vs 7 cm)
        float T[3] = {Wa[A][3], Wa[A][7] + drop + (oe[s] - drop) * FIK_LEG_GAIN, Wa[A][11]};
        target_y[s] = T[1];
        float hk[3] = {kp[0] - h[0], kp[1] - h[1], kp[2] - h[2]}, ka[3] = {ap[0] - kp[0], ap[1] - kp[1], ap[2] - kp[2]};
        float ht[3] = {T[0] - h[0], T[1] - h[1], T[2] - h[2]};
        float la = fik_len(hk), lb = fik_len(ka), d = fik_len(ht);
        if (la < 0.05f || lb < 0.05f) return;
        float dmin = fabsf(la - lb) + 0.01f, dmax = (la + lb) * 0.999f;
        d = d < dmin ? dmin : d > dmax ? dmax : d;
        // knee: turn the shin about the hinge so the hip-to-ankle distance becomes d
        float nax[3];
        fik_cross(hk, ka, nax);
        float nl = fik_len(nax);
        if (nl < 1e-4f) nax[0] = a_now[0], nax[1] = a_now[4], nax[2] = a_now[8], nl = fik_len(nax);  // (straight: the side axis)
        for (int i = 0; i < 3; i++) nax[i] /= nl;
        float ha[3] = {ap[0] - h[0], ap[1] - h[1], ap[2] - h[2]}, lc = fik_len(ha);
        float ca = (la * la + lb * lb - lc * lc) / (2 * la * lb);
        float cd = (la * la + lb * lb - d * d) / (2 * la * lb);
        ca = ca > 1 ? 1 : ca < -1 ? -1 : ca, cd = cd > 1 ? 1 : cd < -1 ? -1 : cd;
        float phi = acosf(cd) - acosf(ca), R1[9], best[9], bestd = 1e9f;
        for (int sg = -1; sg <= 1; sg += 2) {
            float r[9], u[3];
            fik_axis_rot(nax, phi * (float)sg, r);
            fik_r9v(r, ka, u);
            float e[3] = {kp[0] + u[0] - h[0], kp[1] + u[1] - h[1], kp[2] + u[2] - h[2]};
            float de = fabsf(fik_len(e) - d);
            if (de < bestd) bestd = de, memcpy(best, r, sizeof best);
        }
        memcpy(R1, best, sizeof R1);
        float ka2[3], a2[3];
        fik_r9v(R1, ka, ka2);
        a2[0] = kp[0] + ka2[0] - h[0], a2[1] = kp[1] + ka2[1] - h[1], a2[2] = kp[2] + ka2[2] - h[2];
        // leg: turned about the hip so the ankle lands on the target
        float R2[9], R21[9], hk2[3];
        fik_rot_between(a2, ht, R2);
        r9_mul(R2, R1, R21);
        fik_turn(R2, Hn, Wn[H]);
        fik_r9v(R2, hk, hk2);
        float Kt[12];
        fik_turn(R21, Kc, Kt);
        Kt[3] = h[0] + hk2[0], Kt[7] = h[1] + hk2[1], Kt[11] = h[2] + hk2[2];
        memcpy(Wn[K], Kt, sizeof Kt);
        // foot: its animated world turn, tilted along the slope (about the side axis of the foot's heading)
        float toe[12];
        mtx_mul(Wa[A], relt[s], toe);
        float fw[3] = {toe[3] - Wa[A][3], 0, toe[11] - Wa[A][11]}, up[3] = {0, 1, 0}, side[3], Rt[9];
        fik_cross(fw, up, side);
        float sl = fik_len(side);
        if (sl > 1e-4f) {
            for (int i = 0; i < 3; i++) side[i] /= sl;
            fik_axis_rot(side, -rp->fik.tilt[s] * rp->fik.w * FIK_LEG_GAIN, Rt);
        } else fik_axis_rot(up, 0, Rt);
        fik_turn(Rt, Wa[A], Wn[A]);
        // D for leg, shin and foot: D = (parent new * rel)^-1 * new; the foot keeps the chain's position
        mtx_mul(Wn[0], rel[H], cur);
        if (!mtx_inv(cur, inv)) return;
        mtx_mul(inv, Wn[H], D[H]);
        mtx_mul(Wn[H], rel[K], cur);
        if (!mtx_inv(cur, inv)) return;
        mtx_mul(inv, Wn[K], D[K]);
        mtx_mul(Wn[K], rel[A], cur);
        Wn[A][3] = cur[3], Wn[A][7] = cur[7], Wn[A][11] = cur[11];
        if (!mtx_inv(cur, inv)) return;
        mtx_mul(inv, Wn[A], D[A]);
    }
    // 4. checked, cleaned (non-root: a pure turn) and written to the avatar and its clothing copies. A leg is placed
    // whole or not at all (play test 2026-12-15 11:09: one refused bone left a half-bent leg, its foot 25 cm off).
    static const float idm[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    float dn[FIK_N][12], ang[FIK_N];
    bool fine[FIK_N];
    for (int i = 0; i < FIK_N; i++) {
        float dr[9], q[4];
        r9_of(D[i], dr);
        horse_orthonormal(dr);
        q_from_r9(dr, q);
        q_norm(q);
        r9_from_q(q, dr);
        float t[12] = {dr[0], dr[1], dr[2], i == 0 ? D[i][3] : 0, dr[3], dr[4], dr[5], i == 0 ? D[i][7] : 0,
                       dr[6], dr[7], dr[8], i == 0 ? D[i][11] : 0};
        memcpy(dn[i], t, sizeof t);
        float tr = (t[0] + t[5] + t[10] - 1) * 0.5f;
        ang[i] = acosf(tr > 1 ? 1 : tr < -1 ? -1 : tr);
        fine[i] = ang[i] < FIK_TURN_MAX && t[3] * t[3] + t[7] * t[7] + t[11] * t[11] < 0.5f * 0.5f;
        for (int j = 0; j < 12; j++) fine[i] = fine[i] && isfinite(t[j]);
    }
    int bad = 0;
    float bad_ang = 0;
    for (int s = 0; s < 2; s++) {
        int H = s ? 4 : 1;
        if (fine[0] && fine[H] && fine[H + 1] && fine[H + 2]) continue;
        for (int i = H; i < H + 3; i++) bad_ang = fmaxf(bad_ang, ang[i]), memcpy(dn[i], idm, sizeof idm);
        bad |= 1 << s;
    }
    if (!fine[0]) memcpy(dn[0], idm, sizeof idm), bad |= 4;
    for (int i = 0; i < FIK_N; i++) {
        memcpy((void *)(uintptr_t)(rp->fik.n[i].node + 0x68), dn[i], sizeof dn[i]);
        memcpy(rp->fik.n[i].d, dn[i], sizeof dn[i]);
        rp->fik.n[i].have_d = true;
        fik_pups_apply(c, i, dn[i]);
    }
    rp->fik.last_target[0] = target_y[0], rp->fik.last_target[1] = target_y[1], rp->fik.have_last = true;
    if (fik_log_on() && now >= rp->fik.log_ns) {
        rp->fik.log_ns = now + 500000000ull;
        LOG("[coop] footik: anim %u w %.2f ground L %.3f R %.3f drop %.3f tilt %.1f %.1f deg, ankle off target L %.3f R %.3f, "
            "turns hip %.0f %.0f knee %.0f %.0f, refused %d (%.0f deg) at %.1f %.1f %.1f\n",
            (unsigned)rs->anim, rp->fik.w, rp->fik.o[0], rp->fik.o[1], drop, rp->fik.tilt[0] * 57.3f, rp->fik.tilt[1] * 57.3f, err[0], err[1],
            ang[1] * 57.3f, ang[4] * 57.3f, ang[2] * 57.3f, ang[5] * 57.3f, bad, bad_ang * 57.3f, a_now[3], a_now[7], a_now[11]);
    }
}
