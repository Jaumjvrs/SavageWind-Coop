// Part of runtime/coop.c (included after coop/ragdoll.inc: uses its quaternion helpers, bone_matrix, bmod_new_named):
// (ENEMYRAG, GitHub #104 Bug 4 follow-up, 2026-12-09) a dying enemy's ragdoll pose, copied from the game that runs it
// to the following copies (GitHub #104 bug 4: the thrown bodies differed; our own ragdoll is copied like this already).
//
// Research probe first: `coop skel <actor hex>` logs the actor's skeleton (bone index, parent, name) and which bones
// bone_matrix can read.
static volatile uint64_t erag_skel_dev;

// The name of skeleton bone record b (0x50 bytes: +0 name pointer to a BinString {u16 length; chars}).
static bool erag_bone_name(uint64_t b, char *out, size_t cap) {
    uint64_t np = LD64(b);
    out[0] = 0;
    if (!in_guest(np)) return false;
    unsigned len = LD16(np);
    if (len == 0 || len >= cap) return false;
    memcpy(out, (void *)(uintptr_t)(np + 2), len);
    out[len] = 0;
    for (unsigned k = 0; k < len; k++)
        if (out[k] < 0x20 || out[k] > 0x7e) { out[0] = 0; return false; }
    return true;
}

static void erag_skel_log(Cpu *c, uint64_t a) {
    if (!in_guest(a) || !in_guest(LD64(a + 0x4e0))) { LOG("[coop] skel %llx: no model\n", (unsigned long long)a); return; }
    for (int unit = 0; unit < 4; unit++) {
        uint64_t bones = rag_skel_bones(a, unit);
        if (!bones) { LOG("[coop] skel %llx unit %d: none\n", (unsigned long long)a, unit); break; }
        char line[1800];
        size_t n = 0;
        int count = 0, readable = 0;
        for (int i = 0; i < 256; i++) {
            uint64_t b = bones + (uint64_t)i * 0x50;
            if ((int)LD16(b + 0x18) != i) break;
            char nm[64];
            erag_bone_name(b, nm, sizeof nm);
            float w[12];
            bool ok = nm[0] && bone_matrix(c, a, nm, w);
            readable += ok;
            count++;
            int par = LD16(b + 0x1a);
            if (n < sizeof line - 80)
                n += (size_t)snprintf(line + n, sizeof line - n, " %d:%s<%d%s", i, nm[0] ? nm : "?", par == 0xffff ? -1 : par,
                                      ok ? "" : "!");
        }
        LOG("[coop] skel %llx unit %d: %d bones, %d readable:%s\n", (unsigned long long)a, unit, count, readable, line);
    }
}

static struct { volatile uint64_t actor, until_ns; uint64_t frame; } erag_watch;  // `coop ragwatch <actor> <s>` (dev)

static void erag_dev(Cpu *c) {
    if (erag_skel_dev) {
        uint64_t a = erag_skel_dev;
        erag_skel_dev = 0;
        erag_skel_log(c, a);
    }
    uint64_t a = erag_watch.actor;
    if (!a) return;
    if (plat_now_ns() >= erag_watch.until_ns || !in_guest(a)) { erag_watch.actor = 0, erag_watch.frame = 0; return; }
    if (erag_watch.frame++ % 3) return;
    const float *m = (const float *)(uintptr_t)(a + ACTOR_MTX);
    float r[12], h[12], wl[12];
    bool hr = bone_matrix(c, a, "Skl_Root", r), hh = bone_matrix(c, a, "Head", h), hw = bone_matrix(c, a, "Wrist_L", wl);
    char as[40] = "";
    player_as_name(c, a, as, sizeof as);
    LOG("[coop] ragwatch f%llu life %d AS %s | actor %.2f %.2f %.2f | root %.2f %.2f %.2f (%d) head %.2f %.2f %.2f wristL "
        "%.2f %.2f %.2f\n", (unsigned long long)erag_watch.frame, (int)LD32(a + 0x848), as, m[3], m[7], m[11],
        hr ? r[3] : 0, hr ? r[7] : 0, hr ? r[11] : 0, hr, hh ? h[3] : 0, hh ? h[7] : 0, hh ? h[11] : 0, hw ? wl[3] : 0,
        hw ? wl[7] : 0, hw ? wl[11] : 0);
}

// ---- (protocol 124) the pose itself
//
// Probe (2026-12-09, probe_ragwatch.sh, plateau camp Bokoblin killed by a real swing): AS "Die" at life 0; the Havok
// ragdoll moved its bones for ~2 s (Skl_Root fell 2.9 m, ~8.6 m sideways) and bone_matrix reads that pose (75 bones,
// Link's names for the main ones). The actor matrix is not the body: it sat up to 1.5 m off Skl_Root.
//
// Sender (erag_send): an enemy we run (not following a partner's) that died here: while its throw moves (Skl_Root
// moved in the last 0.7 s, up to 6 s after death) its rag_bones[] world rotations and Skl_Root's world position go out
// (COOP_POSE_ACTIVE), then 0.4 s with flags 0. Up to COOP_EPOSE_MAX at once, only with a partner within 120 m.
// Receiver (erag_recv): our copy of that enemy gets one bone modifier node per bone (as the avatar in ragdoll.inc):
// D = chain^-1 * S, S = the sender's bone rotation relative to its listed parent (Skl_Root: its world matrix in our
// actor frame). Blended in over 0.15 s; the last pose holds while the copy lies dead here (until it goes), and blends
// out over 0.35 s if it lives again. SAVAGEWIND_COOP_ENEMYRAG=0: off (nothing sent, nothing applied).
#define ERAG_OUT 8
#define ERAG_IN 4
#define ERAG_MAX_S 6.0f
#define ERAG_STILL_NS 700000000ull
#define ERAG_TAIL_NS 400000000ull
static bool erag_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(ENEMYRAG);
    return on;
}
// (ERAGDIE, 2026-12-10, user video 15-42-34: the copied body jumped 1 m up and down every frame, sat up just before its
// death, kept its club and went up in smoke 1.2 s after the real one) All of it came from keeping the copy alive (2.5 s)
// while the throw was copied. Needed before ERAGDRIVE; now the ragdoll bodies themselves are driven, so the copy dies
// the moment the partner's pose is here, and its own ragdoll is moved along their throw from the start.
// SAVAGEWIND_COOP_ERAGDIE=0: off (life held until the throw lies still, as before).
static bool eragdrive_on(void);
static bool eragdie_on(void) {
    static int on = -1;
    return sw_on_c(ERAGDIE, &on) && eragdrive_on();
}
static bool erag_kind_ok(const struct Enemy *e) {  // (Stal parts fall apart on their own rules; animals: other skeletons)
    return !e->animal && !stal_head_name(e->name) && !stal_body_name(e->name);
}
static struct {
    uint64_t actor;
    uint32_t hash;
    uint64_t dead_ns, moved_ns, tail_until_ns;
    float last_root[3];
    bool done, logged;
    bool down;  // (ERAGDOWN) a living knock-down, not a death throw
} erag_out[ERAG_OUT];
static unsigned erag_said;

// The pose of actor a in world space (false: no Skl_Root).
static bool erag_read(Cpu *c, uint64_t a, CoopEnemyPose *p, float root_w[3]) {
    memset(p, 0, sizeof *p);
    p->count = COOP_POSE_BONES;
    for (int i = 0; i < COOP_POSE_BONES; i++) {
        float w[12], r9[9], q[4];
        if (!bone_matrix(c, a, rag_bones[i], w)) continue;
        r9_of(w, r9);
        horse_orthonormal(r9);
        q_from_r9(r9, q);
        q_norm(q);
        bool fine = true;
        for (int k = 0; k < 4; k++) fine = fine && isfinite(q[k]);
        if (!fine) continue;
        if (i == 0) {
            if (!isfinite(w[3]) || !isfinite(w[7]) || !isfinite(w[11])) continue;
            p->root[0] = w[3], p->root[1] = w[7], p->root[2] = w[11];
            memcpy(root_w, p->root, 12);
        }
        for (int k = 0; k < 4; k++) p->q[i][k] = (int16_t)lrintf(q[k] * 32767.0f);
        p->mask |= 1u << i;
    }
    return (p->mask & 1u) != 0;
}

static bool erag_sending(uint32_t hash) {
    for (int k = 0; k < ERAG_OUT; k++)
        if (erag_out[k].actor && erag_out[k].hash == hash && !erag_out[k].done) return true;
    return false;
}

static void erag_send(Cpu *c, uint64_t now) {
    CoopEnemyPose out[COOP_EPOSE_MAX];
    int n = 0;
    CoopState rs;
    double rage = 99;
    bool partner = coop_net_get_remote(&rs, &rage) && rage < 2.0 && (rs.flags & COOP_FLAG_IN_WORLD);
    // forget the ones gone / alive again
    for (int k = 0; k < ERAG_OUT; k++) {
        if (!erag_out[k].actor) continue;
        bool keep = false;
        for (int i = 0; i < enemy_count && !keep; i++) {
            struct Enemy *e = &enemies[i];
            keep = e->actor == erag_out[k].actor && e->hash == erag_out[k].hash && enemy_alive(e) &&
                   ((int32_t)LD32(e->actor + ENEMY_LIFE) <= 0 || erag_out[k].down);
        }
        if (!keep) memset(&erag_out[k], 0, sizeof erag_out[k]);
    }
    // (ERAGDOWN, 2026-12-10, GitHub #104 bug 4: "when you land a critical hit, enemies aren't launched backward with
    // force, they simply fall"; the get-up still jumps) A living enemy we run that lies in its knock-down (AS BlownOff
    // / Down*: thrown by the game's physics here) sends its pose like a death throw; the other game's copy (knocked
    // down there by DOWNCOPY) is held in it, ragdoll bodies included (ERAGDRIVE), until it is up again here.
    // SAVAGEWIND_COOP_ERAGDOWN=0: off.
    static int edown_c = -1;
    for (int i = 0; i < enemy_count && partner && sw_on_c(ERAGDOWN, &edown_c); i++) {
        struct Enemy *e = &enemies[i];
        if (!e->hash || !e->mine || !erag_kind_ok(e) || !enemy_alive(e)) continue;
        char as[64] = "";
        player_as_name(c, e->actor, as, sizeof as);
        bool down = !strncmp(as, "BlownOff", 8) || !strncmp(as, "Down", 4);
        int k, freek = -1;
        for (k = 0; k < ERAG_OUT; k++) {
            if (erag_out[k].actor == e->actor && erag_out[k].hash == e->hash) break;
            if (!erag_out[k].actor && freek < 0) freek = k;
        }
        if (k < ERAG_OUT && !erag_out[k].down) continue;  // (a death throw slot)
        if ((int32_t)LD32(e->actor + ENEMY_LIFE) <= 0) {  // (killed while down: the death throw takes over)
            if (k < ERAG_OUT) memset(&erag_out[k], 0, sizeof erag_out[k]);
            continue;
        }
        if (!down) {
            if (k < ERAG_OUT) {
                if (erag_said++ < 200)
                    LOG("[coop] enemyrag: %s %u up again here after %.2f s: knock-down pose no longer sent\n", e->name,
                        e->hash, (now - erag_out[k].dead_ns) / 1e9);
                memset(&erag_out[k], 0, sizeof erag_out[k]);
            }
            continue;
        }
        if (k == ERAG_OUT) {
            float zero[3] = {0, 0, 0}, ep[3];
            actor_dist(e->actor, zero, ep);
            float dx = ep[0] - rs.pos[0], dy = ep[1] - rs.pos[1], dz = ep[2] - rs.pos[2];
            if (freek < 0 || dx * dx + dy * dy + dz * dz > 120.0f * 120.0f) continue;
            k = freek;
            memset(&erag_out[k], 0, sizeof erag_out[k]);
            erag_out[k].actor = e->actor, erag_out[k].hash = e->hash, erag_out[k].dead_ns = now, erag_out[k].down = true;
        }
        if (n >= COOP_EPOSE_MAX || now - erag_out[k].dead_ns > 12000000000ull) continue;
        CoopEnemyPose p;
        float rw[3];
        if (!erag_read(c, e->actor, &p, rw)) continue;
        p.hash = e->hash;
        p.flags = COOP_POSE_ACTIVE | COOP_EPOSE_DOWN;
        if (!erag_out[k].logged && erag_said++ < 200) {
            LOG("[coop] enemyrag: %s %u knocked down here (we run it, AS %s): sending its pose\n", e->name, e->hash, as);
            erag_out[k].logged = true;
        }
        out[n++] = p;
    }
    for (int i = 0; i < enemy_count && partner; i++) {
        struct Enemy *e = &enemies[i];
        // (2026-12-09 split test: the killer's game is the one with the real throw, runner or not) only a copy our own
        // player's hit killed (enemies_frame.inc erag_killed_ns)
        if (!e->hash || !erag_kind_ok(e) || !enemy_alive(e) || !e->erag_killed_ns || now - e->erag_killed_ns > 6000000000ull)
            continue;
        if ((int32_t)LD32(e->actor + ENEMY_LIFE) > 0) continue;
        int k, freek = -1;
        for (k = 0; k < ERAG_OUT; k++) {
            if (erag_out[k].actor == e->actor && erag_out[k].hash == e->hash) break;
            if (!erag_out[k].actor && freek < 0) freek = k;
        }
        if (k < ERAG_OUT && erag_out[k].down) continue;  // (still in the knock-down list this frame)
        if (k == ERAG_OUT) {  // (a new death: only near the partner)
            float zero[3] = {0, 0, 0}, ep[3];
            actor_dist(e->actor, zero, ep);
            float dx = ep[0] - rs.pos[0], dy = ep[1] - rs.pos[1], dz = ep[2] - rs.pos[2];
            if (freek < 0 || dx * dx + dy * dy + dz * dz > 120.0f * 120.0f || now - e->erag_killed_ns > 1000000000ull) continue;
            CoopEnemyPose theirs;
            double tage = 99;
            // (both games ran it and both saw it die: the host's pose wins)
            if (!coop_net_is_host() && coop_net_remote_enemy_pose(e->hash, &theirs, &tage) && tage < 0.5) continue;
            k = freek;
            memset(&erag_out[k], 0, sizeof erag_out[k]);
            erag_out[k].actor = e->actor, erag_out[k].hash = e->hash, erag_out[k].dead_ns = now, erag_out[k].moved_ns = now;
            erag_out[k].last_root[0] = NAN;
        }
        if (erag_out[k].done || n >= COOP_EPOSE_MAX) continue;
        CoopEnemyPose p;
        float rw[3];
        if (!erag_read(c, e->actor, &p, rw)) continue;
        p.hash = e->hash;
        float mx = rw[0] - erag_out[k].last_root[0], my = rw[1] - erag_out[k].last_root[1], mz = rw[2] - erag_out[k].last_root[2];
        if (!isfinite(erag_out[k].last_root[0]) || mx * mx + my * my + mz * mz > 0.01f * 0.01f) erag_out[k].moved_ns = now;
        memcpy(erag_out[k].last_root, rw, sizeof rw);
        bool active = now - erag_out[k].dead_ns < (uint64_t)(ERAG_MAX_S * 1e9) && now - erag_out[k].moved_ns < ERAG_STILL_NS;
        if (active) erag_out[k].tail_until_ns = now + ERAG_TAIL_NS;
        else if (now >= erag_out[k].tail_until_ns) {
            erag_out[k].done = true;
            if (erag_said++ < 200)
                LOG("[coop] enemyrag: %s %u lies still after %.2f s: pose no longer sent\n", e->name, e->hash,
                    (now - erag_out[k].dead_ns) / 1e9);
            continue;
        }
        p.flags = active ? COOP_POSE_ACTIVE : 0;
        if (!erag_out[k].logged && erag_said++ < 200) {
            int nb = 0;
            for (int b = 0; b < COOP_POSE_BONES; b++) nb += p.mask >> b & 1;
            LOG("[coop] enemyrag: %s %u died here (we run it): sending its ragdoll pose, %d of %d bones\n", e->name, e->hash,
                nb, COOP_POSE_BONES);
            erag_out[k].logged = true;
        }
        out[n++] = p;
    }
    coop_net_set_enemy_poses(out, n);
}

// ---- receiver
static struct ERagIn {
    uint64_t actor;
    uint32_t hash;
    struct RagNode n[COOP_POSE_BONES];
    int parent[COOP_POSE_BONES];
    bool parents_done, have_target, have_prev, logged;
    float w, q[COOP_POSE_BONES][4], root[3], a_prev[12];
    uint32_t mask;
    uint64_t last_ns, log_ns;
    // (ENEMYRAG interp, 2026-12-09 video: a tumbling body jumped at every 20 Hz packet) the last two packets as they
    // came, played ERAG_DELAY_S behind and blended between them
    // (2026-12-10: with only two packets kept, a delay longer than the 50 ms packet gap always played the older one:
    // steps, no blend) a short history; the pair around the play time is blended
#define ERAG_RING 8
    float rq[ERAG_RING][COOP_POSE_BONES][4], rroot[ERAG_RING][3];
    uint32_t rmask[ERAG_RING];
    uint64_t rrx[ERAG_RING];
    int rn, rhead;  // (count; the newest is rhead)
    // (ERAGDRIVE, 2026-12-10) the copy's own Havok ragdoll bodies, driven to the copied pose once it is dead here
    uint64_t rbw[24];  // (wrapper = ksys RigidBody; 0 = none)
    int rbone[24], nrb;
    float rbo[24][12];  // (body in its bone's frame, measured on the first dead frame)
    float tl[COOP_POSE_BONES][3];  // (each bone's offset in its parent's frame, same moment)
    bool drive_ready, drive_tried, have_rbo;
    // (ERAGUP) a living copy getting up (AS DownRecover): the game stops drawing it from the bodies part-way
    bool drive_off, have_tp;
    int off_frames;
    float tp[COOP_POSE_BONES][3];  // where the bodies were last told to put each bone
    uint32_t tp_mask;
    int drive_tries;
    bool down;  // (ERAGDOWN) the runner's pose is a living knock-down  // (frames looked for the bodies: the ragdoll is made a few frames after the death)
    float droot[3];  // (the root's last translation D, for the damping below)
    bool have_droot;
    bool dying;          // (ERAGDIE) a death throw, not a knock-down: the pose stays until the copy is dead and gone
    uint64_t fresh_ns;   // (the last time a packet was fresh)
    float held_frame[4];   // (ENEMYRAG freeze) slot 0 layers' frame held while the pose is applied
    bool frame_held[4];
    uint64_t held_inst[4];
    char name[48];
    bool up_held;  // (ERAGUPHOLD)
    bool no_own;   // (GETUPFIX) its own knock-down did not take: drawn like a standing copy (held AS, no bodies)
    bool cut;      // (GETUPFIX) the runner is up: the pose lets go fast
    bool gap;      // (GETUPFIX) the knock-down pose stopped coming
    bool r_blown;  // (GETUPFIX) the runner's AS was BlownOff last time it was read
} erag_in[ERAG_IN];

// (2026-12-09, split-screen test: the copied body glitched; log: 50-150 deg off while the throw moves) D is
// worked out from last frame's animated pose and applied on this frame's: a copy whose animation plays on (BattleWait,
// an attack) gets a wrong D every frame. Its AS layers' frames are held where they were while the pose is applied
// (as downed.inc holds Link's lying frame), so the animation under D stands still. SAVAGEWIND_COOP_ERAGFREEZE=0: off.
static void erag_freeze(Cpu *c, struct ERagIn *s) {
    static int on = -1;
    if (!sw_on_c(ERAGFREEZE, &on)) return;
    for (int l = 0; l < 4; l++) {
        uint64_t rec = as_layer_rec(s->actor, 0, l), tm = rec ? as_layer_time(c, rec) : 0;
        if (!tm) continue;
        if (s->held_inst[l] != LD64(rec + 0x18)) s->frame_held[l] = false, s->held_inst[l] = LD64(rec + 0x18);
        if (!s->frame_held[l]) {
            float f;
            memcpy(&f, (const void *)(uintptr_t)(tm + 4), 4);
            if (!isfinite(f)) continue;
            s->held_frame[l] = f, s->frame_held[l] = true;
        }
        memcpy((void *)(uintptr_t)(tm + 4), &s->held_frame[l], 4);
        memcpy((void *)(uintptr_t)(tm + 8), &s->held_frame[l], 4);
    }
}

static void erag_parents(struct ERagIn *s) {  // (as rag_parents, for this actor)
    int idx[COOP_POSE_BONES], unit = -1;
    for (int i = 0; i < COOP_POSE_BONES; i++) {
        idx[i] = s->n[i].on ? (int)(int16_t)LD16(s->n[i].node + 0x62) : -1;
        if (s->n[i].on && unit < 0) unit = (int)(int16_t)LD16(s->n[i].node + 0x60);
    }
    uint64_t bones = unit >= 0 ? rag_skel_bones(s->actor, unit) : 0;
    bool good = bones != 0;
    for (int i = 0; i < COOP_POSE_BONES && good; i++) {
        s->parent[i] = -1;
        if (idx[i] < 0) continue;
        if ((int)LD16(bones + (uint64_t)idx[i] * 0x50 + 0x18) != idx[i]) { good = false; break; }
        int b = (int)LD16(bones + (uint64_t)idx[i] * 0x50 + 0x1a);
        for (int steps = 0; b != 0xffff && steps < 128 && good; steps++) {
            if ((int)LD16(bones + (uint64_t)b * 0x50 + 0x18) != b) { good = false; break; }
            int hit = -1;
            for (int j = 0; j < COOP_POSE_BONES; j++)
                if (idx[j] == b) hit = j;
            if (hit >= 0) { s->parent[i] = hit; break; }
            b = (int)LD16(bones + (uint64_t)b * 0x50 + 0x1a);
        }
    }
    if (!good)
        for (int i = 0; i < COOP_POSE_BONES; i++) {
            int p = rag_parent_guess[i];
            while (p >= 0 && !s->n[p].on) p = rag_parent_guess[p];
            s->parent[i] = p;
        }
    s->parents_done = true;
    if (erag_said++ < 200) {
        char line[900];
        size_t n = 0;
        for (int i = 0; i < COOP_POSE_BONES; i++)
            if (s->n[i].on && n < sizeof line - 40)
                n += (size_t)snprintf(line + n, sizeof line - n, " %s<-%s", rag_bones[i],
                                      s->parent[i] >= 0 ? rag_bones[s->parent[i]] : "actor");
        LOG("[coop] enemyrag: %s %u hierarchy (%s):%s\n", s->name, s->hash, good ? "its skeleton" : "GUESSED", line);
    }
}

static void erag_release(Cpu *c, struct ERagIn *s, bool alive) {
    for (int i = 0; i < COOP_POSE_BONES; i++) {
        if (s->n[i].on && alive) rag_node_del(c, s->n[i].node, s->actor);
        bmod_release(&s->n[i].node);
    }
    memset(s, 0, sizeof *s);
}

#define ERAG_DELAY_S 0.10  // (0.07 still clamped on late packets: 2026-12-10 user video, minor glitches)
static void erag_interp(struct ERagIn *s, const CoopEnemyPose *p, double age, uint64_t now) {
    uint64_t rx = now - (uint64_t)(age * 1e9);
    if (!s->rn || rx > s->rrx[s->rhead] + 5000000ull) {  // (a new packet)
        int h = s->rn ? (s->rhead + 1) % ERAG_RING : 0;
        for (int i = 0; i < COOP_POSE_BONES; i++) {
            if (!(p->mask >> i & 1)) continue;
            float q[4] = {p->q[i][0] / 32767.0f, p->q[i][1] / 32767.0f, p->q[i][2] / 32767.0f, p->q[i][3] / 32767.0f};
            q_norm(q);
            memcpy(s->rq[h][i], q, sizeof q);
        }
        memcpy(s->rroot[h], p->root, sizeof s->rroot[h]);
        s->rmask[h] = p->mask, s->rrx[h] = rx, s->rhead = h;
        if (s->rn < ERAG_RING) s->rn++;
    }
    uint64_t t = now - (uint64_t)(ERAG_DELAY_S * 1e9);
    int hi = s->rhead, lo = -1;  // (newest packet at or after t, and the one before it)
    for (int k = 1; k < s->rn; k++) {
        int j = (s->rhead - k + ERAG_RING) % ERAG_RING;
        if (s->rrx[j] <= t) { lo = j; break; }
        hi = j;
    }
    float a = 1;
    if (lo >= 0 && s->rrx[hi] > s->rrx[lo] && s->rmask[lo] == s->rmask[hi]) {
        a = (float)((double)(t - s->rrx[lo]) / (double)(s->rrx[hi] - s->rrx[lo]));
        a = a < 0 ? 0 : a > 1 ? 1 : a;
    } else lo = -1;  // (t before the oldest kept: the oldest is shown)
    for (int i = 0; i < COOP_POSE_BONES; i++) {
        if (!(s->rmask[hi] >> i & 1)) continue;
        if (lo < 0 || a >= 1) memcpy(s->q[i], s->rq[hi][i], sizeof s->q[i]);
        else q_slerp(s->rq[lo][i], s->rq[hi][i], a, s->q[i]);
    }
    for (int k = 0; k < 3; k++)
        s->root[k] = lo < 0 ? s->rroot[hi][k] : s->rroot[lo][k] + (s->rroot[hi][k] - s->rroot[lo][k]) * a;
    s->mask = s->rmask[hi], s->have_target = true;
}

static void rb_set_transform(Cpu *c, uint64_t rb, const float m[12]);  // (objects.inc)
static void rb_set_linvel(Cpu *c, uint64_t rb, const float v[3]);
#define ERAG_RB_VT 0x7001b87b20ull  // (RIGID_BODY_VT, enemies.inc)
static bool eragdrive_on(void) {
    static int on = -1;
    return sw_on_c(ERAGDRIVE, &on);
}
// The ragdoll's bodies (probe_ragbody, 2026-12-10, open-ead decomp names): Actor::mPhysics (InstanceSet) +0x578 ->
// +0x28 -> +0x10 (the ragdoll instance) -> +0x130 an array of havok bodies; each one's name at +0xb0 ("Ragdoll_<bone>"),
// its ksys wrapper at +0x18, its world transform at +0x170 (3 rotation columns, then the position at +0x1a0).
static void erag_find_bodies(struct ERagIn *s) {
    s->nrb = 0;
    uint64_t set = LD64(s->actor + 0x578), x = in_guest(set) ? LD64(set + 0x28) : 0;
    uint64_t ri = in_guest(x) ? LD64(x + 0x10) : 0, arr = in_guest(ri) ? LD64(ri + 0x130) : 0;
    if (!in_guest(arr) || !in_guest(arr + 0x200)) return;
    for (uint32_t o = 0; o < 0x200 && s->nrb < 24; o += 8) {
        uint64_t b = LD64(arr + o);
        if (!in_guest(b) || (b & 7) || !in_guest(b + 0x200) || LD64(b) != ERAG_RB_VT) continue;
        uint64_t np = LD64(b + 0xb0) & ~1ull, w = LD64(b + 0x18);  // (hkStringPtr: bit 0 is a flag)
        if (!in_guest(np) || !in_guest(w) || strncmp((const char *)(uintptr_t)np, "Ragdoll_", 8)) continue;
        const char *bn = (const char *)(uintptr_t)np + 8;
        for (int i = 0; i < COOP_POSE_BONES; i++)
            if (!strcmp(bn, rag_bones[i])) { s->rbw[s->nrb] = w, s->rbone[s->nrb] = i, s->nrb++; break; }
    }
}
static void erag_body_mtx(uint64_t w, float m[12]) {
    uint64_t b = LD64(w + 0x78);  // (the wrapper's havok body, objects.inc actor_rb)
    for (int r = 0; r < 3; r++) {
        for (int k = 0; k < 3; k++) memcpy(&m[r * 4 + k], (void *)(uintptr_t)(b + 0x170 + 0x10 * k + 4 * r), 4);
        memcpy(&m[r * 4 + 3], (void *)(uintptr_t)(b + 0x1a0 + 4 * r), 4);
    }
}
// Dead here: its ragdoll draws the bones. First dead frame: each body's place in its bone's frame (O = W^-1 B) and each
// bone's offset in its parent's. Then every frame: the bones' target world matrices (copied rotations, the root's
// copied position, the children placed by those offsets), and each body set to target * O, at rest.
static void erag_drive(Cpu *c, struct ERagIn *s, float W[][12], const bool *have) {
    if (!s->drive_tried) {
        erag_find_bodies(s);
        if (!s->nrb && (s->drive_tries == 0 || s->drive_tries == 30 || s->drive_tries == 89)) {  // (diagnosis)
            uint64_t set = LD64(s->actor + 0x578), x = in_guest(set) ? LD64(set + 0x28) : 0;
            uint64_t ri = in_guest(x) ? LD64(x + 0x10) : 0, arr = in_guest(ri) ? LD64(ri + 0x130) : 0;
            int vt = 0, named = 0;
            if (in_guest(arr) && in_guest(arr + 0x200))
                for (uint32_t o = 0; o < 0x200; o += 8) {
                    uint64_t b = LD64(arr + o);
                    if (in_guest(b) && !(b & 7) && in_guest(b + 0x200) && LD64(b) == ERAG_RB_VT) {
                        vt++;
                        uint64_t np = LD64(b + 0xb0) & ~1ull;
                        if (in_guest(np) && !strncmp((const char *)(uintptr_t)np, "Ragdoll_", 8)) named++;
                    }
                }
            LOG("[coop] enemyrag: %s %u body search %d: set %llx x %llx ragdoll %llx array %llx, %d bodies, %d named\n",
                s->name, s->hash, s->drive_tries, (unsigned long long)set, (unsigned long long)x, (unsigned long long)ri,
                (unsigned long long)arr, vt, named);
        }
        if (!s->nrb && ++s->drive_tries < 90) return;  // (look again next frame, up to ~1.5 s)
        // (2026-12-10, probe_erag: the bodies exist before the game switches the ragdoll on, and lie where they were last
        // used; measured then, every body was set metres off and the enemy flew stretched) Once it is on, the bones are drawn
        // from the bodies and our modifiers do nothing: each body is near its drawn bone, and in the same place in its
        // bone's frame two frames in a row. Until then the modifiers alone hold the pose.
        float ext = 0;
        float (*W0)[12] = W;
        const bool *h0 = have;
        for (int i = 1; i < COOP_POSE_BONES; i++) {
            if (!h0[i] || !h0[0]) continue;
            float dx = W0[i][3] - W0[0][3], dy = W0[i][7] - W0[0][7], dz = W0[i][11] - W0[0][11];
            float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 > ext) ext = d2;
        }
        ext = sqrtf(ext);
        bool ok = s->nrb > 0, agree = s->have_rbo;
        float far_m = 0, diff_m = 0;
        for (int k = 0; k < s->nrb && ok; k++) {
            float wi[12], b[12], o[12];
            if (!h0[s->rbone[k]] || !mtx_inv(W0[s->rbone[k]], wi)) { ok = false; break; }
            erag_body_mtx(s->rbw[k], b);
            mtx_mul(wi, b, o);
            float f = sqrtf(o[3] * o[3] + o[7] * o[7] + o[11] * o[11]), df = 0, dr = 0;
            for (int r = 0; r < 3; r++) {
                df += (o[r * 4 + 3] - s->rbo[k][r * 4 + 3]) * (o[r * 4 + 3] - s->rbo[k][r * 4 + 3]);
                for (int q = 0; q < 3; q++) dr += (o[r * 4 + q] - s->rbo[k][r * 4 + q]) * (o[r * 4 + q] - s->rbo[k][r * 4 + q]);
            }
            if (!(f <= far_m)) far_m = f;
            if (!(sqrtf(df) <= diff_m)) diff_m = sqrtf(df);
            if (!(sqrtf(df) < 0.12f * (ext > 1 ? ext : 1)) || !(dr < 0.25f)) agree = false;  // (dr: ~20 deg)
            memcpy(s->rbo[k], o, sizeof o);
        }
        s->have_rbo = ok;
        bool near_b = ok && far_m < 0.6f * (ext > 0.5f ? ext : 0.5f);
        static int body_log = -1;
        if (body_log < 0) { const char *ev = sw_text(ERAG_FRAMES); body_log = ev && *ev == '1'; }
        if (body_log)
            LOG("[coop] eragb %u try %d bodies %d farthest %.2f m from its bone (size %.2f), moved %.2f since last, %s\n",
                s->hash, s->drive_tries, s->nrb, far_m, ext, diff_m, near_b && agree ? "agree" : "no");
        if (!(near_b && agree) && ++s->drive_tries < 90) return;
        s->drive_tried = true;
        ok = near_b && agree;
        for (int i = 0; i < COOP_POSE_BONES && ok; i++) {
            int pi = s->parent[i];
            if (pi < 0 || !h0[i] || !h0[pi]) { s->tl[i][0] = s->tl[i][1] = s->tl[i][2] = 0; continue; }
            float d[3] = {W0[i][3] - W0[pi][3], W0[i][7] - W0[pi][7], W0[i][11] - W0[pi][11]};
            for (int r = 0; r < 3; r++)  // (R_parent^T d)
                s->tl[i][r] = W0[pi][r] * d[0] + W0[pi][4 + r] * d[1] + W0[pi][8 + r] * d[2];
        }
        s->drive_ready = ok;
        if (erag_said++ < 200)
            LOG("[coop] enemyrag: %s %u dead here: %d ragdoll bodies found after %d frame(s), %s (ERAGDRIVE)\n", s->name,
                s->hash, s->nrb, s->drive_tries, ok ? "driven to the copied pose" : "not driven");
    }
    if (!s->drive_ready) return;
    float T[COOP_POSE_BONES][12];
    bool done[COOP_POSE_BONES] = {false};
    for (int pass = 0; pass < 4; pass++)
        for (int i = 0; i < COOP_POSE_BONES; i++) {
            if (done[i] || !(s->mask >> i & 1)) continue;
            int pi = s->parent[i];
            float r[9];
            r9_from_q(s->q[i], r);
            float pos[3];
            if (pi < 0) memcpy(pos, s->root, sizeof pos);
            else {
                if (!done[pi]) continue;
                for (int k = 0; k < 3; k++)
                    pos[k] = T[pi][k * 4 + 3] + T[pi][k * 4] * s->tl[i][0] + T[pi][k * 4 + 1] * s->tl[i][1] +
                             T[pi][k * 4 + 2] * s->tl[i][2];
            }
            float t[12] = {r[0], r[1], r[2], pos[0], r[3], r[4], r[5], pos[1], r[6], r[7], r[8], pos[2]};
            memcpy(T[i], t, sizeof t);
            done[i] = true;
        }
    s->tp_mask = 0;
    for (int i = 0; i < COOP_POSE_BONES; i++)
        if (done[i]) {
            for (int r = 0; r < 3; r++) s->tp[i][r] = T[i][r * 4 + 3];
            s->tp_mask |= 1u << i;
        }
    s->have_tp = true;
    static const float zero[3] = {0, 0, 0};
    for (int k = 0; k < s->nrb; k++) {
        int i = s->rbone[k];
        if (!done[i] || !in_guest(s->rbw[k]) || LD64(LD64(s->rbw[k] + 0x78)) != ERAG_RB_VT) continue;
        float m[12];
        mtx_mul(T[i], s->rbo[k], m);
        bool fine = true;
        for (int j = 0; j < 12; j++) fine = fine && isfinite(m[j]) && fabsf(m[j]) < 100000;
        if (!fine) continue;
        rb_set_transform(c, s->rbw[k], m);
        rb_set_linvel(c, s->rbw[k], zero);
    }
}

static void erag_apply(Cpu *c, struct ERagIn *s, float dt, bool want, const CoopEnemyPose *p, bool fresh, double age) {
    static int interp_on = -1;
    if (fresh && p->mask && sw_on_c(ERAGINTERP, &interp_on)) {
        erag_interp(s, p, age, plat_now_ns());
    } else if (fresh && p->mask) {
        float k = dt * 20 > 1 || s->w <= 0 || !s->have_target ? 1 : dt * 20;
        for (int i = 0; i < COOP_POSE_BONES; i++) {
            if (!(p->mask >> i & 1)) continue;
            float q[4] = {p->q[i][0] / 32767.0f, p->q[i][1] / 32767.0f, p->q[i][2] / 32767.0f, p->q[i][3] / 32767.0f};
            q_norm(q);
            if (!(s->mask >> i & 1) || k >= 1) memcpy(s->q[i], q, sizeof q);
            else q_slerp(s->q[i], q, k, s->q[i]);
        }
        if (p->mask & 1u)
            for (int k3 = 0; k3 < 3; k3++)
                s->root[k3] = (s->mask & 1u) && k < 1 ? s->root[k3] + (p->root[k3] - s->root[k3]) * k : p->root[k3];
        s->mask = p->mask, s->have_target = true;
    }
    float w0 = s->w;
    // (2026-12-10: the 0.15 s blend-in mixed the copy's own pose into exactly the throw's fastest part, 20-55 deg off)
    // an enemy's copy takes the pose at once
    if (want) s->w = 1;
    else s->w -= dt / (s->cut ? 0.08f : RAG_OUT_S);
    s->w = s->w > 1 ? 1 : s->w < 0 ? 0 : s->w;
    if (!s->have_target) s->w = 0;
    float a_now[12];
    memcpy(a_now, (void *)(uintptr_t)(s->actor + ACTOR_MTX), sizeof a_now);
    if (w0 <= 0 && s->w > 0 && erag_said++ < 200)
        LOG("[coop] enemyrag: %s %u: our copy takes the runner's ragdoll pose\n", s->name, s->hash);
    if (s->w <= 0) {
        if (w0 > 0) {
            for (int i = 0; i < COOP_POSE_BONES; i++) {
                if (s->n[i].on) rag_node_del(c, s->n[i].node, s->actor);
                s->n[i].on = false, s->n[i].have_d = false;
            }
            if (erag_said++ < 200) LOG("[coop] enemyrag: %s %u: our copy's pose is its own again\n", s->name, s->hash);
        }
        memcpy(s->a_prev, a_now, sizeof a_now), s->have_prev = true;
        return;
    }
    bool added = false;
    for (int i = 0; i < COOP_POSE_BONES; i++) {
        struct RagNode *n = &s->n[i];
        if (n->on || n->failed) continue;
        if (!n->node && !(n->node = bmod_new_named(c, rag_bones[i]))) continue;
        n->on = rag_node_add(c, s->actor, n->node), n->have_d = false, added = true;
        if (!n->on) n->failed = true, bmod_release(&n->node);
    }
    if (added || !s->parents_done) erag_parents(s);
    int32_t life_here = (int32_t)LD32(s->actor + ENEMY_LIFE);
    if (fresh) s->down = (p->flags & COOP_EPOSE_DOWN) != 0;
    if (life_here > 0 && (!s->down || s->no_own)) erag_freeze(c, s);  // (a knock-down: its own get-up must not wait)
    bool own_down = false;
    if (s->down && life_here > 0 && !s->no_own) {
        char das[64] = "";
        player_as_name(c, s->actor, das, sizeof das);
        own_down = !strncmp(das, "BlownOff", 8) || !strncmp(das, "Down", 4);
    }
    // (ERAGUPHOLD, 2026-12-12, user split video 17-20-01 1:02.7-1:03.1 at 60 fps: the copy getting up lifts, drops back,
    // lifts, then jumps upright in one frame; the runner's does not) Our modifiers are worked out from last frame's
    // animated pose, and its own DownRecover moves fast, so they fight it. Its own get-up is held still (as erag_freeze
    // does for a standing copy), so the runner's pose is drawn exactly; when the runner's is up, DOWNCOPY ends and the
    // copy plays the runner's next AS (enemies_frame.inc). If the pose stops coming, w fades and the hold lets go.
    // SAVAGEWIND_COOP_ERAGUPHOLD=0: off.
    if (own_down && life_here > 0 && eraguphold_on()) {
        char hs[64] = "";
        player_as_name(c, s->actor, hs, sizeof hs);
        if (!strncmp(hs, "DownRecover", 11)) {
            if (!s->up_held && erag_said++ < 200)
                LOG("[coop] enemyrag: %s %u gets up: its own get-up held, the runner's pose drawn (ERAGUPHOLD)\n", s->name, s->hash);
            s->up_held = true;
            erag_freeze(c, s);
            // (GETUPFIX, fix3 60 fps logs: the drawn body lagged the runner's 2-3 frames into the hop while ERAGUP
            // waited for the bodies to be 0.2 m off two frames in a row) its own get-up is held: the bodies no longer
            // matter, the bones take the pose from the first frame
            if (getupfix_on() && s->drive_ready && !s->drive_off) {
                s->drive_off = true;
                if (erag_said++ < 200)
                    LOG("[coop] enemyrag: %s %u gets up: pose by the bones from its first frame (GETUPFIX)\n", s->name, s->hash);
            }
        }
    }
    float W[COOP_POSE_BONES][12];
    bool have[COOP_POSE_BONES];
    for (int i = 0; i < COOP_POSE_BONES; i++) have[i] = s->n[i].on && bone_matrix(c, s->actor, rag_bones[i], W[i]);
    // (ERAGDOWN) also a living copy in its own knock-down (DOWNCOPY): its ragdoll is live then, like a dead one's
    // (ERAGUP, probe_fix95 2026-12-10: up to 1 m off for 0.6 s while getting up, our modifiers resting) the drawn bones no
    // longer follow the bodies two frames in a row: from here the modifiers hold the pose again
    if (own_down && s->drive_ready && !s->drive_off && s->have_tp) {
        char uas[64] = "";
        player_as_name(c, s->actor, uas, sizeof uas);
        float sum = 0;
        int n = 0;
        for (int i = 0; i < COOP_POSE_BONES; i++) {
            if (!have[i] || !(s->tp_mask >> i & 1)) continue;
            float dx = W[i][3] - s->tp[i][0], dy = W[i][7] - s->tp[i][1], dz = W[i][11] - s->tp[i][2];
            sum += sqrtf(dx * dx + dy * dy + dz * dz), n++;
        }
        s->off_frames = !strncmp(uas, "DownRecover", 11) && n && sum / n > 0.2f ? s->off_frames + 1 : 0;
        if (s->off_frames >= 2) {
            s->drive_off = true;
            if (erag_said++ < 200)
                LOG("[coop] enemyrag: %s %u gets up: no longer drawn from its bodies (%.2f m off), pose by the bones (ERAGUP)\n",
                    s->name, s->hash, sum / n);
        }
    }
    if (eragdrive_on() && (life_here <= 0 || (own_down && !s->drive_off)) && s->have_target) erag_drive(c, s, W, have);
    static int eframe = -1;  // SAVAGEWIND_COOP_ERAG_FRAMES=1 (dev): the drawn body against its target, every frame
    if (eframe < 0) { const char *ev = sw_text(ERAG_FRAMES); eframe = ev && *ev == '1'; }
    if (eframe && have[0] && have[5]) {
        char fas[40] = "";
        player_as_name(c, s->actor, fas, sizeof fas);
        float deg[2];
        for (int j = 0; j < 2; j++) {
            int b = j ? 5 : 0;
            float r9[9], q[4];
            r9_of(W[b], r9);
            horse_orthonormal(r9);
            q_from_r9(r9, q);
            q_norm(q);
            float dot = fabsf(q[0] * s->q[b][0] + q[1] * s->q[b][1] + q[2] * s->q[b][2] + q[3] * s->q[b][3]);
            deg[j] = 2 * acosf(dot > 1 ? 1 : dot) * 57.2958f;
        }
        LOG("[coop] eragf %u t %.3f life %d down %d drive %d AS %s target %.2f %.2f %.2f drawn %.2f %.2f %.2f deg %.0f %.0f\n",
            s->hash, (double)(plat_now_ns() % 1000000000000ull) / 1e9, life_here, s->down, s->drive_ready, fas, s->root[0],
            s->root[1], s->root[2], W[0][3], W[0][7], W[0][11], deg[0], deg[1]);
    }
    float ap_inv[12], an_inv[12];
    if (!mtx_inv(s->have_prev ? s->a_prev : a_now, ap_inv) || !mtx_inv(a_now, an_inv)) return;
    memcpy(s->a_prev, a_now, sizeof a_now), s->have_prev = true;
    int applied = 0;
    for (int i = 0; i < COOP_POSE_BONES; i++) {
        struct RagNode *n = &s->n[i];
        if (!n->on || !have[i] || !(s->mask >> i & 1)) continue;
        int pi = s->parent[i];
        if (pi >= 0 && (!have[pi] || !(s->mask >> pi & 1))) continue;
        float pinv[12], t1[12], chain[12], dinv[12], cinv[12];
        if (pi >= 0) { if (!mtx_inv(W[pi], pinv)) continue; }
        else memcpy(pinv, ap_inv, sizeof pinv);
        mtx_mul(pinv, W[i], t1);
        if (n->have_d && mtx_inv(n->d, dinv)) mtx_mul(t1, dinv, chain);
        else memcpy(chain, t1, sizeof chain);
        if (!mtx_inv(chain, cinv)) continue;
        float rc[9], rs[9], s12[12];
        r9_from_q(s->q[i], rc);
        if (pi >= 0) {
            float rp[9];
            r9_from_q(s->q[pi], rp);
            r9_tmul(rp, rc, rs);
            float t[12] = {rs[0], rs[1], rs[2], chain[3], rs[3], rs[4], rs[5], chain[7], rs[6], rs[7], rs[8], chain[11]};
            memcpy(s12, t, sizeof t);
        } else {  // (the root: its world matrix in the actor frame the next pose is drawn with)
            float wt[12] = {rc[0], rc[1], rc[2], s->root[0], rc[3], rc[4], rc[5], s->root[1], rc[6], rc[7], rc[8], s->root[2]};
            mtx_mul(an_inv, wt, s12);
        }
        float d[12], dr[9], dq[4], id[4] = {0, 0, 0, 1}, bq[4];
        mtx_mul(cinv, s12, d);
        r9_of(d, dr);
        horse_orthonormal(dr);
        q_from_r9(dr, dq);
        q_norm(dq);
        q_slerp(id, dq, s->w, bq);
        r9_from_q(bq, dr);
        if (s->drive_ready && eragdie_on() && (life_here <= 0 || (own_down && !s->drive_off))) {  // (the bodies draw it: our D rests)
            static const float idm[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
            memcpy((void *)(uintptr_t)(n->node + 0x68), idm, sizeof idm);
            n->have_d = false, s->have_droot = false;
            applied++;
            continue;
        }
        float dn[12] = {dr[0], dr[1], dr[2], pi < 0 ? d[3] * s->w : 0, dr[3], dr[4], dr[5], pi < 0 ? d[7] * s->w : 0,
                        dr[6], dr[7], dr[8], pi < 0 ? d[11] * s->w : 0};
        // (2026-12-10 log: a resting body's drawn root flipped 0.75 m up and down every frame, its target still: the
        // root's translation D overshoots by its own size) half of the new D, half of the last: the flip's middle at once
        if (pi < 0) {
            if (s->have_droot)
                for (int k = 0; k < 3; k++) dn[3 + 4 * k] = 0.5f * (dn[3 + 4 * k] + s->droot[k]);
            for (int k = 0; k < 3; k++) s->droot[k] = dn[3 + 4 * k];
            s->have_droot = true;
        }
        bool fine = true;
        for (int k = 0; k < 12; k++) fine = fine && isfinite(dn[k]) && fabsf(dn[k]) < 200;
        if (!fine) continue;
        memcpy((void *)(uintptr_t)(n->node + 0x68), dn, sizeof dn);
        memcpy(n->d, dn, sizeof dn);
        n->have_d = true;
        applied++;
    }
    uint64_t now = plat_now_ns();
    static int erag_full = -1;  // SAVAGEWIND_COOP_ERAG_LOG=1: the per-frame diagnosis 200 times a session, not 40
    if (erag_full < 0) { const char *e = sw_text(ERAG_LOG); erag_full = e && *e == '1'; }
    if (now >= s->log_ns && erag_said < (erag_full ? 200u : 40u)) {
        s->log_ns = now + 150000000ull;
        erag_said++;
        // (diagnosis) our drawn bones (read before this frame's D) against the target: world rotation angle off
        char err[160];
        size_t en = 0;
        static const int ix[4] = {0, 3, 5, 9};
        for (int j = 0; j < 4; j++) {
            int b = ix[j];
            float r[9], q[4];
            if (!have[b] || !(s->mask >> b & 1)) continue;
            r9_of(W[b], r);
            horse_orthonormal(r);
            q_from_r9(r, q);
            q_norm(q);
            float dot = fabsf(q[0] * s->q[b][0] + q[1] * s->q[b][1] + q[2] * s->q[b][2] + q[3] * s->q[b][3]);
            en += (size_t)snprintf(err + en, sizeof err - en, " %s %.0f", rag_bones[b], 2 * acosf(dot > 1 ? 1 : dot) * 57.2958f);
        }
        const float *am = (const float *)(uintptr_t)(s->actor + ACTOR_MTX);
        LOG("[coop] enemyrag: %s %u weight %.2f, %d bones driven, root target %.2f %.2f %.2f, ours %.2f %.2f %.2f, actor "
            "%.2f %.2f %.2f, deg off:%s (life %d, packet age %.2f s, %s)\n", s->name, s->hash, s->w, applied, s->root[0],
            s->root[1], s->root[2], have[0] ? W[0][3] : 0, have[0] ? W[0][7] : 0, have[0] ? W[0][11] : 0, am[3], am[7],
            am[11], err, (int)LD32(s->actor + ENEMY_LIFE), age, fresh && (p->flags & COOP_POSE_ACTIVE) ? "thrown" : "holds");
    }
}

static void erag_recv(Cpu *c, uint64_t now) {
    // our copies with a fresh pose from their runner get a slot
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        if (!e->hash || !erag_kind_ok(e) || !enemy_alive(e) || erag_sending(e->hash)) continue;
        CoopEnemyPose p;
        double age = 99;
        if (!coop_net_remote_enemy_pose(e->hash, &p, &age) || age > 0.3 || !(p.flags & COOP_POSE_ACTIVE)) continue;
        // (GETUPFIX: a knock-down pose is let go at 0.2 s old; a slot made again from it then snapped back for a frame)
        if (getupfix_on() && (p.flags & COOP_EPOSE_DOWN) && age > 0.15) continue;
        int k, freek = -1;
        for (k = 0; k < ERAG_IN; k++) {
            if (erag_in[k].actor == e->actor && erag_in[k].hash == e->hash) break;
            if (!erag_in[k].actor && freek < 0) freek = k;
        }
        if (k < ERAG_IN || freek < 0) continue;
        memset(&erag_in[freek], 0, sizeof erag_in[freek]);
        erag_in[freek].actor = e->actor, erag_in[freek].hash = e->hash;
        snprintf(erag_in[freek].name, sizeof erag_in[freek].name, "%s", e->name);
    }
    for (int k = 0; k < ERAG_IN; k++) {
        struct ERagIn *s = &erag_in[k];
        if (!s->actor) continue;
        struct Enemy *e = NULL;
        for (int i = 0; i < enemy_count && !e; i++)
            if (enemies[i].actor == s->actor && enemies[i].hash == s->hash) e = &enemies[i];
        bool alive = e && enemy_alive(e) && local_in_world();
        if (!alive || erag_sending(s->hash)) {  // (gone: its modifier list went with it)
            if (erag_said++ < 200) LOG("[coop] enemyrag: %s %u: our copy is gone (or ours runs it now)\n", s->name, s->hash);
            erag_release(c, s, alive);
            continue;
        }
        float dt = s->last_ns && now > s->last_ns ? (float)((now - s->last_ns) / 1e9) : 1 / 60.0f;
        if (dt > 0.1f) dt = 0.1f;
        s->last_ns = now;
        CoopEnemyPose p;
        double age = 99;
        bool fresh = coop_net_remote_enemy_pose(s->hash, &p, &age) && age < 0.5;
        int32_t life = (int32_t)LD32(s->actor + ENEMY_LIFE);
        bool want = (fresh && (p.flags & COOP_POSE_ACTIVE)) || (s->have_target && life <= 0);  // (dead here: it holds)
        if (s->cut && life > 0) want = false;  // (GETUPFIX: erag_cut)
        if (fresh) s->fresh_ns = now, s->dying = !(p.flags & COOP_EPOSE_DOWN);
        // (GETUPFIX) A living knock-down. (a) Up again there: the runner sends the pose only while its AS is
        // BlownOff / Down*, every tick, but the last packet counted as fresh for 0.5 s more and w then faded 0.35 s, while
        // our copy already played Turn / BattleWait: 0.85 s of the old pose bent over a live one (base1: 43-74 deg). A
        // pose older than 0.2 s now means the runner's is up: it lets go at once and fast. (The enemy AS stream is no
        // judge of that: fix2, it still said BattleWait at the start of a BlownOff.) (b) Knocked down again while this
        // slot still holds the last one's get-up (the pose comes again after a gap, or the runner's AS turns BlownOff):
        // ERAGDRIVE never ran again (drive_tried / drive_off kept) and DownRecover started 40-75 deg off. The
        // per-knock-down state starts over.
        if (getupfix_on() && life > 0 && s->down) {
            bool flowing = fresh && age < 0.2 && (p.flags & COOP_POSE_ACTIVE) && (p.flags & COOP_EPOSE_DOWN);
            float gp[3], gr[4];
            double gage = 99;
            char gas[32] = "";
            bool gblown = coop_net_remote_enemy_pos(s->hash, gp, gr, &gage, gas, sizeof gas) && gage < 0.3 &&
                          !strncmp(gas, "BlownOff", 8);
            if (!flowing) {
                if (!s->cut && s->w > 0 && erag_said++ < 200)
                    LOG("[coop] enemyrag: %s %u: the runner's is up (no knock-down pose for %.2f s): pose let go (GETUPFIX)\n",
                        s->name, s->hash, age);
                s->cut = true, s->gap = true, want = false;
            } else if (s->gap || (gblown && !s->r_blown && (s->up_held || s->drive_off || s->no_own))) {
                if (erag_said++ < 200)
                    LOG("[coop] enemyrag: %s %u: knocked down again there: a new knock-down here (GETUPFIX)\n", s->name,
                        s->hash);
                s->drive_tried = s->drive_ready = s->drive_off = s->have_rbo = s->have_tp = s->up_held = false;
                s->no_own = s->cut = s->gap = false, s->off_frames = s->drive_tries = 0;
                for (int l = 0; l < 4; l++) s->frame_held[l] = false;
            }
            s->r_blown = gblown;
        }
        // (the throw lay still, the copy's death not applied yet: the pose let go for that moment and it sat up)
        if (eragdie_on() && s->dying && s->have_target && now - s->fresh_ns < 1500000000ull) want = true;
        erag_apply(c, s, dt, want, &p, fresh, age);
        if (s->w <= 0 && !want) erag_release(c, s, true);
    }
}

// (GETUPFIX, enemies_frame.inc) the copy's copied knock-down ended because the runner's is up: the pose lets go now
static void erag_cut(uint32_t hash) {
    for (int k = 0; k < ERAG_IN; k++)
        if (erag_in[k].actor && erag_in[k].hash == hash && erag_in[k].down) erag_in[k].cut = true;
}
// (GETUPFIX, enemies_frame.inc) the copy's own knock-down did not take: drawn like a standing copy until the next one
static void erag_no_own(uint32_t hash) {
    for (int k = 0; k < ERAG_IN; k++)
        if (erag_in[k].actor && erag_in[k].hash == hash) {
            erag_in[k].no_own = true;
            for (int l = 0; l < 4; l++) erag_in[k].frame_held[l] = false;
        }
}

// (DEATHTHROW, enemies.inc) the runner still sends this enemy's moving ragdoll: our copy keeps following its position
static bool erag_thrown(uint32_t hash) {
    CoopEnemyPose p;
    double age = 99;
    return erag_on() && coop_net_remote_enemy_pose(hash, &p, &age) && age < 0.3 && (p.flags & COOP_POSE_ACTIVE) &&
           !(p.flags & COOP_EPOSE_DOWN);  // (a knock-down is no death throw)
}

// (enemies_frame.inc) A following copy the partner just killed keeps its life while the runner's throw streams (the
// stream may start a moment after the damage: up to ERAG_WAIT_NS is waited for it; at most ERAG_MAX_S in all).
#define ERAG_WAIT_NS 400000000ull
static bool erag_holds_life(struct Enemy *e, uint64_t now) {
    if (!erag_on() || !erag_kind_ok(e)) return false;
    if (!e->erag_wait_ns) {
        e->erag_wait_ns = now;
        if (erag_said++ < 200)
            LOG("[coop] enemyrag: %s %u: the partner's killing hit; our copy's life waits for their ragdoll pose\n", e->name,
                e->hash);
    }
    uint64_t t = now - e->erag_wait_ns;
    bool hold = t < (uint64_t)(ERAG_MAX_S * 1e9) && (t < ERAG_WAIT_NS || erag_thrown(e->hash));
    if (eragdie_on() && erag_thrown(e->hash)) {  // (the pose is here: it dies now, its ragdoll follows theirs)
        if (erag_said++ < 200)
            LOG("[coop] enemyrag: %s %u: their pose is here after %.2f s: our copy dies now, its ragdoll follows "
                "(ERAGDIE)\n", e->name, e->hash, t / 1e9);
        return false;
    }
    if (!hold && erag_said++ < 200)
        LOG("[coop] enemyrag: %s %u: its life goes to 0 here after %.2f s (%s)\n", e->name, e->hash, t / 1e9,
            erag_thrown(e->hash) ? "time limit" : "the runner's throw lies still / no pose came");
    return hold;
}

static void erag_frame(Cpu *c) {
    if (!erag_on()) return;
    uint64_t now = plat_now_ns();
    if (!local_in_world()) {
        coop_net_set_enemy_poses(NULL, 0);
        for (int k = 0; k < ERAG_IN; k++)
            if (erag_in[k].actor) {
                for (int i = 0; i < COOP_POSE_BONES; i++) bmod_release(&erag_in[k].n[i].node);
                memset(&erag_in[k], 0, sizeof erag_in[k]);
            }
        memset(erag_out, 0, sizeof erag_out);
        return;
    }
    erag_send(c, now);
    erag_recv(c, now);
}
