// Part of runtime/coop.c (included after coop/looks.inc: uses bone_matrix, looks_tints, rav[]): the outline on the
// other players (co-op issue #19, a low-vision request: "like Baldur's Gate 3, also when hidden behind objects").
//
// The game thread only reads the partner figures' bones and publishes them as capsules (a segment and a radius in world
// space, the player's colour); the drawing is a post pass of the Vulkan renderer (nvn/vulkan/exec.c outline_scene,
// shaders.c outline_mask.frag / outline_edge.frag): a pixel whose scene depth lies inside a capsule is the visible body,
// a pixel in a capsule's screen footprint whose scene is nearer is "hidden", and the edge of that mask is drawn.
// Options > Co-op "Player outline" (Off / When hidden / Always) and "Outline thickness" (g_settings.coop_outline,
// coop_outline_width). Nothing is sent over the network: it only draws the avatars that are already synced.
// SAVAGEWIND_COOP_OUTLINE=0: no capsules at all (the game side), SAVAGEWIND_COOP_OUTLINE_GPU=0: capsules but no pass
// (the renderer), SAVAGEWIND_COOP_OUTLINE_DEBUG=1: the raw mask in magenta instead of the outline.
// Dev: coop outline <0|1|2> [thickness 0-3] (sets the same options), coop outline (prints the state).
// (2026-12-06, user: a partner standing behind your own Link got the whitish "hidden" fill, which looked like a ghost
// in the rain) your own Link is published too, as capsules with colour -1: the mask pass does not count a pixel whose
// scene point lies in one of them as cover (a partner behind your Link is not "hidden"). SAVAGEWIND_COOP_OUTLINE_OWNCOVER=1:
// the old behaviour (your Link hides the partner like a wall).

#define OUTLINE_MAXCAPS 96  // (also exec.c OUTLINE_MAXCAPS_R)
#define OUTLINE_CAPS_PER_PLAYER 17

typedef struct { float a[3]; float r; float b[3]; float rgb; } OutlineCap;  // (rgb: 8 bits each, r | g << 8 | b << 16, as a float)
static struct { int seq; int n; OutlineCap c[OUTLINE_MAXCAPS]; } outline_pub;
static int outline_logged_n = -1;
static unsigned outline_frames;
static int outline_owncover = -1;  // (1: your own Link hides the partner like a wall, the old way; dev: coop outline owncover 0|1)

static void outline_store(const OutlineCap *c, int n) {
    if (!n && !outline_pub.n) return;
    __atomic_add_fetch(&outline_pub.seq, 1, __ATOMIC_SEQ_CST);
    if (n > 0) memcpy(outline_pub.c, c, sizeof(OutlineCap) * (size_t)n);
    outline_pub.n = n;
    __atomic_add_fetch(&outline_pub.seq, 1, __ATOMIC_SEQ_CST);
}

// (renderer thread) the capsules of the frame being drawn: how many (0: none), the sequence number so that the
// renderer can tell that the game thread stopped publishing (a loading screen); out holds OUTLINE_MAXCAPS * 8 floats
int rt_outline_caps(float *out, int *seq) {
    for (int tries = 0; tries < 4; tries++) {
        int s0 = __atomic_load_n(&outline_pub.seq, __ATOMIC_SEQ_CST);
        if (s0 & 1) continue;
        int n = outline_pub.n;
        if (n > OUTLINE_MAXCAPS) n = OUTLINE_MAXCAPS;
        if (n > 0) memcpy(out, outline_pub.c, sizeof(OutlineCap) * (size_t)n);
        if (__atomic_load_n(&outline_pub.seq, __ATOMIC_SEQ_CST) == s0) {
            *seq = s0;
            return n;
        }
    }
    return 0;
}
// (any thread, cheap) whether any capsule is published: the renderer opens its camera gate for it
int rt_outline_active(void) { return outline_pub.n > 0; }

static bool outline_on(void) {
    static int c = -1;
    return env_on("SAVAGEWIND_COOP_OUTLINE", &c);
}

// the segments (joint to joint) and their radii, in metres; "Head+" is a sphere above the Head joint
static const struct { const char *a, *b; float r; } outline_segs[OUTLINE_CAPS_PER_PLAYER] = {
    {"Waist", "Spine_1", 0.17f}, {"Spine_1", "Spine_2", 0.18f}, {"Spine_2", "Neck", 0.17f}, {"Neck", "Head", 0.10f},
    {"Head+", "Head+", 0.14f},
    {"Arm_1_L", "Arm_2_L", 0.08f}, {"Arm_2_L", "Wrist_L", 0.07f}, {"Arm_1_R", "Arm_2_R", 0.08f}, {"Arm_2_R", "Wrist_R", 0.07f},
    {"Waist", "Leg_1_L", 0.11f}, {"Waist", "Leg_1_R", 0.11f},
    {"Leg_1_L", "Leg_2_L", 0.10f}, {"Leg_2_L", "Ankle_L", 0.085f}, {"Leg_1_R", "Leg_2_R", 0.10f}, {"Leg_2_R", "Ankle_R", 0.085f},
    {"Ankle_L", "Toe_L", 0.07f}, {"Ankle_R", "Toe_R", 0.07f},
};

static float outline_pack_rgb(int tint) {
    float r = 1, g = 1, b = 1;  // (no colour chosen: white)
    if (tint > 0 && tint < COOP_TINT_COUNT) {
        r = looks_tints[tint][0], g = looks_tints[tint][1], b = looks_tints[tint][2];
        if (tint == COOP_TINT_BLACK) r = g = b = 0.5f;  // (black on a dark scene would not show)
        float m = fmaxf(r, fmaxf(g, b));
        if (m < 0.75f) { float k = 0.75f / m; r *= k, g *= k, b *= k; }  // (the tunic colours are dark: the outline is bright)
        if (r > 1) r = 1;
        if (g > 1) g = 1;
        if (b > 1) b = 1;
    }
    unsigned v = (unsigned)(r * 255.0f + 0.5f) | (unsigned)(g * 255.0f + 0.5f) << 8 | (unsigned)(b * 255.0f + 0.5f) << 16;
    return (float)v;
}

// The capsules of one figure (OUTLINE_CAPS_PER_PLAYER at most) into out, colour rgb; how many
static int outline_actor_caps(Cpu *c, uint64_t actor, float rgb, OutlineCap *out) {
    float pos[24][3];
    bool have[24] = {false};
    const char *names[24];
    int nb = 0;
    for (int s = 0; s < OUTLINE_CAPS_PER_PLAYER; s++) {
        for (int e = 0; e < 2; e++) {
            const char *nm = e ? outline_segs[s].b : outline_segs[s].a;
            int k = 0;
            while (k < nb && strcmp(names[k], nm)) k++;
            if (k < nb) continue;
            if (nb >= 24) break;
            names[nb] = nm;
            bool head_top = !strcmp(nm, "Head+");
            float bm[12];
            if (bone_matrix(c, actor, head_top ? "Head" : nm, bm) && isfinite(bm[3] + bm[7] + bm[11])) {
                have[nb] = true;
                pos[nb][0] = bm[3], pos[nb][1] = bm[7] + (head_top ? 0.11f : 0.0f), pos[nb][2] = bm[11];
            }
            nb++;
        }
    }
    int got = 0;
    for (int s = 0; s < OUTLINE_CAPS_PER_PLAYER; s++) {
        int ia = -1, ib = -1;
        for (int k = 0; k < nb; k++) {
            if (!strcmp(names[k], outline_segs[s].a)) ia = k;
            if (!strcmp(names[k], outline_segs[s].b)) ib = k;
        }
        if (ia < 0 || ib < 0 || !have[ia] || !have[ib]) continue;
        OutlineCap *oc = &out[got];
        memcpy(oc->a, pos[ia], sizeof oc->a);
        memcpy(oc->b, pos[ib], sizeof oc->b);
        oc->r = outline_segs[s].r + 0.025f;  // (a margin for the frame the renderer is behind)
        oc->rgb = rgb;
        got++;
    }
    return got;
}

// Game thread, once a frame (looks_frame)
static void outline_frame(Cpu *c) {
    int mode = g_settings.coop_outline;
    if (!outline_on() || mode <= 0 || mode > 2 || !local_in_world() || framepace_loading_ui() || framepace_in_event()) {
        outline_store(NULL, 0);
        return;
    }
    float eye[3], at[3], proj[4] = {0};
    if (!freecam_game_view(eye, at)) { outline_store(NULL, 0); return; }
    rt_world_projection(proj);
    float f[3] = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]};
    float fl = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (fl < 1e-4f || !(proj[0] > 1e-4f && proj[1] > 1e-4f)) { outline_store(NULL, 0); return; }
    f[0] /= fl, f[1] /= fl, f[2] /= fl;
    float r[3] = {-f[2], 0, f[0]}, rl = sqrtf(r[0] * r[0] + r[2] * r[2]);
    if (rl < 1e-4f) { outline_store(NULL, 0); return; }
    r[0] /= rl, r[2] /= rl;
    float u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
    char area_buf[96];
    uint32_t here = local_area(area_buf, sizeof area_buf);
    OutlineCap caps[OUTLINE_MAXCAPS];
    int n = 0, nplayers = 0;
    for (int i = 0; i < rav_n; i++) {
        const struct RemoteAv *ra = &rav[i];
        if (!ra->fresh || !ra->actor || ra->pid < 0 || ra->pid >= COOP_MAX_PLAYERS || !(ra->rs.flags & COOP_FLAG_IN_WORLD)) continue;
        if (here && ra->rs.area != here) continue;
        if (n + OUTLINE_CAPS_PER_PLAYER > OUTLINE_MAXCAPS) break;
        const float *m = (const float *)(uintptr_t)(ra->actor + ACTOR_MTX);
        float p[3] = {m[3], m[7] + 0.9f, m[11]};
        if (!isfinite(p[0]) || !isfinite(p[1]) || !isfinite(p[2])) continue;
        float d[3] = {p[0] - eye[0], p[1] - eye[1], p[2] - eye[2]};
        float z = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
        if (z < -1.0f || z > 250.0f) continue;  // (behind the camera or far: nothing to draw)
        float zz = fmaxf(z, 0.3f);
        float x = (d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) / (zz * proj[0] * proj[1]);
        float y = (d[0] * u[0] + d[1] * u[1] + d[2] * u[2]) / (zz * proj[0]);
        if (z < 0.3f || fabsf(x) > 1.6f || fabsf(y) > 1.6f) {
            if (z < 3.0f || fabsf(x) > 2.5f || fabsf(y) > 2.5f) continue;  // (a figure's edge may be in view; the renderer culls the rest)
        }
        float rgb = outline_pack_rgb(looks_tint_on() ? coop_net_player_tint(ra->pid) : 0);
        int got = outline_actor_caps(c, ra->actor, rgb, caps + n);
        n += got;
        if (got) nplayers++;
        static int logs;
        if (logs < 12 && (got < OUTLINE_CAPS_PER_PLAYER)) {
            logs++;
            LOG("[outline] player %d: %d of %d capsules\n", ra->pid, got, OUTLINE_CAPS_PER_PLAYER);
        }
    }
    if (outline_owncover < 0) outline_owncover = getenv("SAVAGEWIND_COOP_OUTLINE_OWNCOVER") && atoi(getenv("SAVAGEWIND_COOP_OUTLINE_OWNCOVER")) != 0;
    if (nplayers && !outline_owncover && n + OUTLINE_CAPS_PER_PLAYER <= OUTLINE_MAXCAPS) {
        uint64_t pinfo = g_site.player_info ? LD64(g_site.player_info) : 0;
        uint64_t pa = in_guest(pinfo) ? LD64(pinfo + 0x60) : 0;
        if (in_guest(pa)) {  // (your own Link: not cover, see the top)
            int got = outline_actor_caps(c, pa, -1.0f, caps + n);
            // (wider: hair, sleeves, shield and gear stick out of the body capsules; specks were left there,
            // local/owncover/b_rain0.png. Only "not cover", so a margin costs nothing elsewhere)
            for (int k = 0; k < got; k++) caps[n + k].r += 0.06f;
            n += got;
        }
    }
    outline_store(caps, n);
    outline_frames++;
    if (n != outline_logged_n) {
        outline_logged_n = n;
        LOG("[outline] %d players, %d capsules published (mode %d, thickness %d, first colour %06x)\n", nplayers, n, mode, g_settings.coop_outline_width, n ? (unsigned)caps[0].rgb : 0u);
    }
}

static void outline_reset(void) {
    outline_store(NULL, 0);
    outline_logged_n = -1;
}
