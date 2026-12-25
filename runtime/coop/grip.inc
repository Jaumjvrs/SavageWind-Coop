// Part of runtime/coop.c (included after coop/ragdoll.inc: uses the bone modifier nodes of aim.inc and the rotation
// helpers of ragdoll.inc): the avatar's right hand closes around a held two-handed weapon (2026-11-21: the
// other Link holding a hammer still floated a bit, not connected perfectly with his hand).
//
// Facts (PODDIAG 2026-11-18, see held_arm_bone in avatar.inc): with a two-handed sword / hammer drawn, the real Link's
// right wrist and Weapon_R are turned ~50 deg away from where the animation alone puts them (the game turns them by
// code), while the forearm Arm_2_R matches. HOLDARM sends the weapon relative to the forearm (right angle), HOLDGRIP puts
// its grip point on the avatar's own Weapon_R (right place); but the avatar's hand keeps the animation's wrist angle,
// so the handle crossed the fist at that angle instead of lying in it.
//
// Here (receiver only, no protocol change): while the partner's weapon is sent on Arm_2_R, one bone modifier node on
// the avatar's Wrist_R (and the same D on each armor puppet's Wrist_R: gloves / sleeves) turns the wrist so that the
// avatar's Weapon_R takes the weapon's own angle (the real Link holds a weapon with its origin and axes on Weapon_R).
// The node is applied by the game after the animation as L * D (bone-local, children follow: hand, fingers, Weapon_R).
//   M     = Wrist_R as read * D_prev^-1            (the wrist the animation alone gives)
//   Lw    = Wrist_R^-1 * Weapon_R                  (the skeleton's wrist -> weapon bone offset)
//   R_t   = R(Arm_2_R * rel) * R(Lw)^T             (the wrist angle that puts Weapon_R on the weapon's angle)
//   D     = [R(M)^T * R_t | 0]                     (a pure turn about the wrist: the hand stays on the forearm)
// Blended in over 0.15 s, out over 0.25 s; turns over GRIP_MAX_DEG are left alone (a bad frame).
// SAVAGEWIND_COOP_HOLDWRIST=0: off (the hand keeps the animation's angle, as before).
#define GRIP_IN_S 0.15f
#define GRIP_OUT_S 0.25f
#define GRIP_MAX_DEG 110.0f

static bool grip_on(void) {
    static int c_ = -1;
    return sw_on_c(HOLDWRIST, &c_);
}
static void grip_release_all(void) {
    for (int i = 0; i <= COOP_ARMOR_SLOTS; i++) bmod_release(&rp->grip_node[i].node);
    memset(rp->grip_node, 0, sizeof rp->grip_node);
}
// Our node on actor a's Wrist_R (slot i), linked once; false when it cannot be.
static bool grip_link(Cpu *c, int i, uint64_t a) {
    if (rp->grip_node[i].actor != a)
        bmod_release(&rp->grip_node[i].node), rp->grip_node[i].actor = a, rp->grip_node[i].on = false, rp->grip_node[i].failed = false;
    if (!a || rp->grip_node[i].failed) return false;
    if (rp->grip_node[i].on) return true;
    if (!rp->grip_node[i].node && !(rp->grip_node[i].node = bmod_new_named(c, "Wrist_R"))) return false;
    Cpu saved = *c;
    c->x[0] = a; c->x[1] = rp->grip_node[i].node; c->x[2] = 0;
    guest_call(c, A_BMOD_ADD);
    *c = saved;
    rp->grip_node[i].on = LD8(rp->grip_node[i].node + 8) != 0;
    if (coop_look_log() || i == 0)
        LOG("[coop] look: hold wrist modifier on %s Wrist_R %s (HOLDWRIST)\n", i ? "armor puppet" : "avatar",
            rp->grip_node[i].on ? "linked" : "NOT linked");
    if (!rp->grip_node[i].on) rp->grip_node[i].failed = true, bmod_release(&rp->grip_node[i].node);  // (no Wrist_R: a head piece)
    return rp->grip_node[i].on;
}
static void grip_frame(Cpu *c, const CoopState *rs, bool have) {
    bool live = grip_on() && rp->avatar.actor && avatar_alive() && rp->avatar.frames >= 6 && local_in_world();
    if (!live || rp->grip.actor != rp->avatar.actor) {  // (gone / reloading / a new avatar: its modifier list went with it)
        if (rp->grip.actor) grip_release_all(), memset(&rp->grip, 0, sizeof rp->grip);
        if (!live) return;
        rp->grip.actor = rp->avatar.actor;
    }
    uint64_t now = plat_now_ns();
    float dt = rp->grip.last_ns && now > rp->grip.last_ns ? (float)((now - rp->grip.last_ns) / 1e9) : 1 / 60.0f;
    if (dt > 0.1f) dt = 0.1f;
    rp->grip.last_ns = now;
    const CoopGear *g = have ? &rs->gear[COOP_GEAR_WEAPON] : NULL;
    bool want = g && g->name[0] && g->bone == COOP_BONE_ARM_R && hold_grip_on() && rp->rag.w <= 0;
    float wr[12], wp[12], ar[12], dinv[12], mn[12], wri[12], lw[12], tw[12];
    if (want && bone_matrix(c, rp->avatar.actor, "Wrist_R", wr) && bone_matrix(c, rp->avatar.actor, "Weapon_R", wp) &&
        bone_matrix(c, rp->avatar.actor, "Arm_2_R", ar) && mtx_inv(wr, wri)) {
        if (rp->grip.have_d && mtx_inv(rp->grip.d, dinv)) mtx_mul(wr, dinv, mn);
        else memcpy(mn, wr, sizeof mn);
        mtx_mul(wri, wp, lw);
        mtx_mul(ar, g->rel, tw);
        float rm[9], rl[9], rt9[9], rt[9], rd[9], q[4];
        r9_of(tw, rt9), r9_of(lw, rl), r9_of(mn, rm);
        for (int i = 0; i < 3; i++)  // rt = R(tw) * R(lw)^T
            for (int j = 0; j < 3; j++) rt[i * 3 + j] = rt9[i * 3] * rl[j * 3] + rt9[i * 3 + 1] * rl[j * 3 + 1] + rt9[i * 3 + 2] * rl[j * 3 + 2];
        r9_tmul(rm, rt, rd);  // rd = R(M)^T * rt
        q_from_r9(rd, q);
        q_norm(q);
        float deg = 2 * acosf(fminf(1.0f, fabsf(q[3]))) * 57.29578f;
        if (isfinite(deg) && deg <= GRIP_MAX_DEG) {
            if (rp->grip.have_q) q_slerp(rp->grip.q, q, dt * 25 > 1 ? 1 : dt * 25, rp->grip.q);  // (a little smoothing)
            else memcpy(rp->grip.q, q, sizeof q);
            rp->grip.have_q = true;
            if (coop_look_log() && now > rp->grip.said_ns)
                rp->grip.said_ns = now + 3000000000ull, LOG("[coop] look: %s held: avatar wrist turned %.0f deg (HOLDWRIST)\n", g->name, deg);
        }
    }
    // (GRIPSNAP, 2026-12-13, user video: at a draw the big sword first showed off the hand) A weapon that has just come
    // into the hand (nothing turned yet) gets the whole turn at once: the 0.15 s blend-in showed the sword crossing the
    // fist while the wrist caught up. Blending out (and a change while held) are smooth as before.
    // SAVAGEWIND_COOP_GRIPSNAP=0: blend in as before.
    static int snap = -1;
    if (snap < 0) snap = sw_on(GRIPSNAP);
    if (snap && want && rp->grip.have_q && rp->grip.w <= 0) rp->grip.w = 1;
    else rp->grip.w += want && rp->grip.have_q ? dt / GRIP_IN_S : -dt / GRIP_OUT_S;
    rp->grip.w = rp->grip.w > 1 ? 1 : rp->grip.w < 0 ? 0 : rp->grip.w;
    if (rp->grip.w <= 0 && !rp->grip.have_d) return;  // (nothing written yet / back to the identity already)
    float id[4] = {0, 0, 0, 1}, qb[4], r9[9], dn[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    if (rp->grip.w > 0 && rp->grip.have_q) {
        q_slerp(id, rp->grip.q, rp->grip.w, qb);
        r9_from_q(qb, r9);
        for (int i = 0; i < 3; i++) dn[i * 4] = r9[i * 3], dn[i * 4 + 1] = r9[i * 3 + 1], dn[i * 4 + 2] = r9[i * 3 + 2];
    }
    for (int i = 0; i <= COOP_ARMOR_SLOTS; i++) {
        uint64_t a = i == 0 ? rp->avatar.actor
                     : rp->armor_pup[i - 1].actor && rp->armor_pup[i - 1].frames >= 6 && pup_alive(&rp->armor_pup[i - 1]) ? rp->armor_pup[i - 1].actor : 0;
        if (grip_link(c, i, a)) memcpy((void *)(uintptr_t)(rp->grip_node[i].node + 0x68), dn, 48);
    }
    memcpy(rp->grip.d, dn, sizeof dn);
    rp->grip.have_d = rp->grip.w > 0;
    if (rp->grip.w <= 0) rp->grip.have_q = false;
}
