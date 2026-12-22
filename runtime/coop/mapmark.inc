// Part of runtime/coop.c (included there, same translation unit), after mapicon.inc and looks.inc.
// (2026-11-21: change the map star into an arrow like Link's, in the colour the player picks; markers for
// everyone would be a nice option too)
//
// A. The other players on our map as an ARROW in their tunic colour, pointing where they face (minimap and full map).
//    The star stamp of mapicon.inc stays (it is our anchor: the game keeps its map-local position, already rotated /
//    scrolled / zoomed); its batched picture is hidden and the overlay (ui/menu.mm coop_arrows_draw) draws the arrow
//    at the same spot. RE (live, 2026-11-21):
//    - star object +0x08 wrapper, wrapper +0x10 = the batched picture pane "P_StampIcon_00"; its parent
//      "N_MapStampBtn_00" is the stamps' layout pane. Batch pane +0x1f0 instance count, +0x1f8 -> visibility bytes
//      (0xff shown) indexed by the object's +0x40. Writing 0 hides that one stamp (stays hidden; checked on the map).
//    - object +0x34/+0x38: map-local x/y; layout (1280x720, centre origin, y up) = N_MapStampBtn_00's global matrix
//      (pane +0x70, 3x4 row-major) times (x, y). Minimap: that pane is translated (510,-240) and scaled 0.9; full map:
//      at the origin, scale 1 (scroll and zoom are in the local coordinates).
//    - shown: every ancestor visible (pane +0x58 bit 0) with alpha (+0x59) > 0 (an open inventory hides the root).
//    - rotation: minimap = Link's own arrow pane "N_PlayerRotate_00" (under Pa_MapIcon_00): its screen angle theta_L
//      = atan2(m4, m0) = Link's yaw - camera yaw (seen -25.8 = 64.2 - 90). The partner's = theta_L + (yaw_P - yaw_L).
//      Full map (north up): theta = yaw - 180. Yaw: 0 = +z, 90 = +x (CoopState.yaw).
//    The star's own picture comes back if anything does not check out (pane names, counts): the star is the fallback.
//    SAVAGEWIND_COOP_MAPARROW=0: the old star only.
// B. Shared map markers (protocol 95, COOP_EV_MAPMARK): stamps and pins we place go to the others (Options > Co-op
//    "Shared map markers": Off / Pins only / All, g_settings.coop_sharemarks). The marker pools are polled: a new one
//    is sent (ADD), a shared one that went away is sent as DEL. Received ones are placed with the game's own placing
//    function (a real stamp / pin, saved like ours) and remembered, so they never echo back. Off = we neither send nor
//    take markers. SAVAGEWIND_COOP_SHAREMARKS=0: the same, whatever the setting.
#define A_MAPMARK_PLACE 0x7000d8a960ull  // (x0 mgr, w1 picker index, x2 &Vec3f, w3 0): the stamp UI's place
// picker index: 0..5 -> stamps No 27..32, 6..10 -> pins No 37..41 (moves that colour's pin), 11..13 -> stamps No 33..35

static int mapmark_pick_of(int no) {
    if (no >= 27 && no <= 32) return no - 27;
    if (no >= 37 && no <= 41) return 6 + (no - 37);
    if (no >= 33 && no <= 35) return 11 + (no - 33);
    return -1;
}
static bool mapmark_is_pin(int no) { return no >= 37 && no <= 41; }

// ------------------------------------------------------------------ A: the arrows
static struct {
    volatile int seq;  // odd while written (game thread); the overlay reads between two equal even values
    int n;
    CoopMapArrow a[MAPICON_SLOTS];
} maparrows;

static void maparrows_store(const CoopMapArrow *a, int n) {
    if (!n && !maparrows.n) return;
    __atomic_add_fetch(&maparrows.seq, 1, __ATOMIC_SEQ_CST);
    if (n > 0) memcpy(maparrows.a, a, sizeof(CoopMapArrow) * (size_t)n);
    maparrows.n = n;
    __atomic_add_fetch(&maparrows.seq, 1, __ATOMIC_SEQ_CST);
}
// (any thread: the overlay) out NULL: only how many
int coop_map_arrows(CoopMapArrow *out, int max) {
    for (int tries = 0; tries < 4; tries++) {
        int s0 = __atomic_load_n(&maparrows.seq, __ATOMIC_SEQ_CST);
        if (s0 & 1) continue;
        int n = maparrows.n;
        if (n > max && out) n = max;
        if (out && n > 0) memcpy(out, maparrows.a, sizeof(CoopMapArrow) * (size_t)n);
        if (__atomic_load_n(&maparrows.seq, __ATOMIC_SEQ_CST) == s0) return n;
    }
    return 0;
}

static bool pane_named(uint64_t p, const char *name) {
    if (!in_guest(p) || !in_guest(LD64(p))) return false;
    return !strncmp((const char *)(uintptr_t)(p + 0xb8), name, 24);
}
static const float *pane_mtx(uint64_t p) { return (const float *)(uintptr_t)(p + 0x70); }
// Every ancestor shown? alpha: the product of their alphas (0..1).
static bool pane_shown(uint64_t p, float *alpha) {
    float a = 1;
    for (int d = 0; d < 40 && in_guest(p); d++) {
        if (!(LD8(p + 0x58) & 1) || !LD8(p + 0x59)) return false;
        a *= LD8(p + 0x59) / 255.0f;
        p = LD64(p + 0x18);
    }
    *alpha = a;
    return true;
}
// Depth-first search under `root` for a pane named `name` (bounded).
static uint64_t pane_find(uint64_t root, const char *name, int depth, int *budget) {
    if (!in_guest(root) || --*budget < 0) return 0;
    if (pane_named(root, name)) return root;
    if (depth <= 0) return 0;
    uint64_t head = root + 0x20, node = LD64(root + 0x28);
    for (int k = 0; k < 64 && in_guest(node) && node != head; k++) {
        uint64_t r = pane_find(node - 8, name, depth - 1, budget);
        if (r) return r;
        node = LD64(node + 8);
    }
    return 0;
}
// Link's own minimap arrow pane, found from the stamps' layout pane (cached).
static uint64_t maparrow_link_pane(uint64_t layout) {
    static uint64_t from, found;
    static uint64_t last_try_ns;
    if (from == layout && pane_named(found, "N_PlayerRotate_00")) return found;
    if (from == layout && !found && plat_now_ns() - last_try_ns < 1000000000ull) return 0;
    from = layout, found = 0, last_try_ns = plat_now_ns();
    uint64_t top = layout;
    for (int d = 0; d < 8 && in_guest(top) && !pane_named(top, "Pa_MapIcon_00"); d++) top = LD64(top + 0x18);
    if (!pane_named(top, "Pa_MapIcon_00")) return 0;
    int budget = 400;
    found = pane_find(top, "N_PlayerRotate_00", 8, &budget);
    LOG("[coop] maparrow: Link's map arrow pane %s (%llx)\n", found ? "found" : "NOT found", (unsigned long long)found);
    return found;
}
static bool maparrow_on(void) {
    static int on = -1;
    if (on < 0) on = look_on("SAVAGEWIND_COOP_MAPARROW");
    return on;
}
// MAPDBG lines: 0 off (SAVAGEWIND_COOP_MAPDBG=0), 1 (default, 2026-12-01) one line per player every MAPDBG_LIGHT_NS
// so a play session's log carries the numbers, 2 (SAVAGEWIND_COOP_MAPDBG=1 or any other value) every 30th arrow.
#define MAPDBG_LIGHT_NS 15000000000ull
static int mapdbg_level(void) {
    static int on = -1;
    if (on < 0) {
        const char *v = getenv("SAVAGEWIND_COOP_MAPDBG");
        on = !v ? 1 : !strcmp(v, "0") ? 0 : 2;
    }
    return on;
}
// (2026-12-01) minimap scale (local units per metre): learnt per star slot, only from an attached star with a sane
// distance/spot, and kept in this range (seen 0.56). One shared value fed by every star could go far off in a
// 3-player session and then pinned a partner 2 m away on the rim. SAVAGEWIND_COOP_MAPSTAR=0: the old order
// (prediction over the star when they disagree by 12 units).
#define MAP_K_MIN 0.3f
#define MAP_K_MAX 1.0f
static bool mapstar_on(void) {
    static int on = -1;
    if (on < 0) on = look_on("SAVAGEWIND_COOP_MAPSTAR");
    return on;
}
static bool mapedge_on(void) {  // (the rim pin for a player off the minimap; SAVAGEWIND_COOP_MAPEDGE=0: off)
    static int on = -1;
    if (on < 0) on = look_on("SAVAGEWIND_COOP_MAPEDGE");
    return on;
}
static bool mapfix2_on(void) {
    static int on = -1;
    if (on < 0) on = look_on("SAVAGEWIND_COOP_MAPFIX2");
    return on;
}
static float local_link_yaw(bool *ok) {
    *ok = false;
    uint64_t pi = player_info_ptr();
    uint64_t a = pi ? LD64(pi + 0x60) : 0;
    if (!in_guest(a)) return 0;
    const float *m = (const float *)(uintptr_t)(a + ACTOR_MTX);
    if (!isfinite(m[0]) || !isfinite(m[2]) || (m[0] == 0 && m[2] == 0)) return 0;
    *ok = true;
    return atan2f(m[2], m[0]) * 180 / 3.14159265f;
}

// ------------------------------------------------------------------ maptp: teleport from the map (2026-12-02)
// On the full map, the map's cursor on another player's arrow picks them: the arrow gets a "Teleport (A)" label
// (ui/menu.mm) and A starts "Teleport to partner" to that player (input.c coop_maptp_buttons hides that A from the
// game, which would open the star stamp's Edit/Delete dialog, and closes the map with B). The jump itself is
// tpbuddy.inc's: it waits until the pause menu is closed, then far = the warp event's loading screen, near = a jump.
// The cursor is the map's own Pa_Cursor_00 pane (pc_cursor.c reads it the same way): its drawn spot is in the same
// layout space as the arrows (1280x720, centre origin, y up). SAVAGEWIND_COOP_MAPTP=0: off.
#include "coop_tpbuddy.h"
#define MAPTP_RADIUS 20.0f
static volatile int maptp_hover_pid = -1;
static bool maptp_cursor_ok;
static uint64_t maptp_cursor_pane;  // (the last one read: maptp_tooltip finds the tooltip's panes from its root)
static volatile int maptp_tip_ok;  // the game's own tooltip shows the partner (else ui/menu.mm draws a label)
static float maptp_cursor[2];
static bool maptp_on(void) {
    static int on = -1;
    if (on < 0) on = look_on("SAVAGEWIND_COOP_MAPTP");
    return on;
}
int coop_tpbuddy_maptp_hover(void) { return __atomic_load_n(&maptp_hover_pid, __ATOMIC_ACQUIRE); }
static bool maptp_gp(uint64_t p) { return p >= GUEST_LO && p < GUEST_HI - 0x100; }
// The full map open (not the inventory, no dialog over it) and its cursor's drawn spot.
static bool maptp_cursor_read(Cpu *c, float out[2]) {
    if (!g_site.screen_mgr || !g_site.pause_state || LD32(g_site.pause_state) != 2) return false;
    uint64_t mgr = LD64(g_site.screen_mgr);
    if (!maptp_gp(mgr) || LD32(mgr + 0x28) <= 0x3e) return false;
    uint64_t screens = LD64(mgr + 0x30);
    if (!maptp_gp(screens)) return false;
    uint64_t screen = LD64(screens + 8 * 0x2a);
    if (!maptp_gp(screen) || LD64(screen) != 0x7001ce8298ull || LD8(screen + 0xfe) != 2) return false;
    if (maptp_gp(LD64(screens + 8 * 0x2f))) return false;  // (the inventory)
    uint64_t m1 = LD64(screens + 8 * 0x39), m2 = LD64(screens + 8 * 0x3e);  // (a dialog / the stamp's Edit-Delete)
    if ((maptp_gp(m1) && LD8(m1 + 0xfe) == 2) || (maptp_gp(m2) && LD8(m2 + 0xfe) == 2)) return false;
    Cpu saved = *c;
    c->x[0] = screen, c->x[1] = (uintptr_t)"Pa_Cursor_00", c->x[2] = 0;
    guest_call(c, 0x7000f6f800ull);
    uint64_t pane = c->x[0];
    *c = saved;
    if (!maptp_gp(pane)) return false;
    maptp_cursor_pane = pane;
    out[0] = *(float *)(uintptr_t)(pane + 0x7c), out[1] = *(float *)(uintptr_t)(pane + 0x8c);
    return isfinite(out[0]) && isfinite(out[1]) && fabsf(out[0]) < 700 && fabsf(out[1]) < 400;
}
// (dev probe, `coop maptp dump`) the shown panes near the cursor, under the cursor's root and the stamps' root
static volatile int maptp_dump_pending;
static uint64_t maptp_stamp_root;
static void maptp_dump_tree(uint64_t p, int depth, int *budget, const float cur[2]) {
    if (!in_guest(p) || --*budget < 0 || depth > 14) return;
    float a;
    const float *m = pane_mtx(p);
    if (pane_shown(p, &a) && LD64(p) == 0x7001d0e878ull) {
        char nm[25];
        memcpy(nm, (const void *)(uintptr_t)(p + 0xb8), 24), nm[24] = 0;
        LOG("[coop] maptp dump: d%d %llx '%s' vt %llx at %.1f %.1f sc %.2f a %.2f flags %02x\n", depth,
            (unsigned long long)p, nm, (unsigned long long)LD64(p), m[3], m[7], m[0], a, LD8(p + 0x58));
        if (LD64(p) == 0x7001d0e878ull)  // (a TextBox: pointer fields that lead to UTF-16 text)
            for (unsigned off = 0xe0; off < 0xe8; off += 8) {
                uint64_t q = LD64(p + off);
                if (!in_guest(q)) continue;
                char hx[200];
                int k = 0;
                for (int i = 0; i < 24 && k < 180; i++) k += snprintf(hx + k, sizeof hx - k, "%04x ", LD16(q + 2 * i));
                LOG("[coop] maptp dump:    +%x -> %llx: %s | u16 +%x %u %u\n", off, (unsigned long long)q, hx, off,
                    LD16(p + off + 8), LD16(p + off + 10));
            }
    }
    uint64_t head = p + 0x20, node = LD64(p + 0x28);
    for (int k = 0; k < 200 && in_guest(node) && node != head; k++) {
        maptp_dump_tree(node - 8, depth + 1, budget, cur);
        node = LD64(node + 8);
    }
}
static void maptp_dump(Cpu *c) {
    float cur[2];
    if (!maptp_cursor_read(c, cur)) { LOG("[coop] maptp dump: map not open\n"); return; }
    uint64_t mgr = LD64(g_site.screen_mgr), screen = LD64(LD64(mgr + 0x30) + 8 * 0x2a);
    Cpu saved = *c;
    c->x[0] = screen, c->x[1] = (uintptr_t)"Pa_Cursor_00", c->x[2] = 0;
    guest_call(c, 0x7000f6f800ull);
    uint64_t pane = c->x[0];
    *c = saved;
    uint64_t roots[2] = {pane, maptp_stamp_root};
    for (int r = 0; r < 2; r++) {
        uint64_t top = roots[r];
        for (int d = 0; d < 20 && in_guest(top) && in_guest(LD64(top + 0x18)); d++) top = LD64(top + 0x18);
        LOG("[coop] maptp dump: root %d %llx (cursor %.1f %.1f)\n", r, (unsigned long long)top, cur[0], cur[1]);
        int budget = 6000;
        maptp_dump_tree(top, 0, &budget, cur);
    }
}
static void maptp_cursor_frame(Cpu *c) {
    if (__atomic_exchange_n(&maptp_dump_pending, 0, __ATOMIC_ACQ_REL)) maptp_dump(c);
    maptp_cursor_ok = false;
    if (!maptp_on() || !coop_tpbuddy_enabled() || !coop_net_on() || !local_in_world() || !local_paused()) return;
    maptp_cursor_ok = maptp_cursor_read(c, maptp_cursor);
}
// (the pad poll, input.c, after every other button source) A pressed with the cursor on a player: that A never reaches
// the game (held hidden until let go), the teleport is asked for, and B is held 0.2 s so the map closes.
uint64_t coop_maptp_buttons(uint64_t b) {
    static bool prev_a, a_hidden;
    static uint64_t b_until;
    bool a = b & 1ull;  // (BTN_A)
    bool edge = a && !prev_a;
    prev_a = a;
    if (a_hidden && !a) a_hidden = false;
    if (edge) {
        int pid = coop_tpbuddy_maptp_hover();
        if (pid >= 0) {
            a_hidden = true;
            bool ok = coop_tpbuddy_request(pid);
            LOG("[coop] maptp: A on player %d's arrow: teleport %s\n", pid, ok ? "asked for, closing the map" : "refused (busy)");
            if (ok) b_until = plat_now_ns() + 200000000ull;
        }
    }
    if (a_hidden) b &= ~1ull;
    if (b_until && plat_now_ns() < b_until) b |= 2ull;  // (BTN_B)
    else b_until = 0;
    return b;
}

static unsigned maparrow_logs;
static void maparrow_frame(void) {
    CoopMapArrow out[MAPICON_SLOTS];
    int n = 0, full_map = 0;
    if (!maparrow_on() || !local_in_world()) {
        __atomic_store_n(&maptp_hover_pid, -1, __ATOMIC_RELEASE);
        maparrows_store(out, 0);
        return;
    }
    int partner = coop_net_partner_id();
    bool have_ly;
    float yaw_l = local_link_yaw(&have_ly);
    for (int s = 0; s < MAPICON_SLOTS; s++) {
        const struct Star *t = &stars[s];
        if (!(star_shown >> s & 1) || !star_still_ours(t)) continue;
        int pid = s == 0 ? partner : s - 1;
        if (pid < 0) continue;
        // (2026-11-21 test: with the partner far off the minimap the game detaches the star's picture, +0x08 = 0, and
        // stops updating its map-local spot; the stamps' panes stay. So the last panes seen are kept for the rim pin.)
        static uint64_t last_batch;
        uint64_t o = t->obj, w = LD64(o + 8);
        bool detached = !in_guest(w);
        uint64_t batch = detached ? last_batch : LD64(w + 0x10);
        if (!pane_named(batch, "P_StampIcon_00")) continue;
        uint64_t layout = LD64(batch + 0x18);
        if (!pane_named(layout, "N_MapStampBtn_00")) continue;
        if (!detached) last_batch = batch;
        maptp_stamp_root = batch;
        uint32_t idx = LD32(o + 0x40);
        uint64_t cnt = LD64(batch + 0x1f0), vis = LD64(batch + 0x1f8);
        // (Savage Wind 0.7.2 makes STAMPS_ICONS = 3000 icons, it was 100: the old limit of 1024 here hid every arrow, #167)
        if (cnt == 0 || cnt > 2 * STAMPS_ICONS || idx >= cnt || !in_guest(vis)) continue;
        // (MAPHIDE, GitHub #118 bug 2: markers vanished from the map) vis[] is shared by every stamp and the game reads a
        // 0 there as "remove this stamp" (FUN_7100dada28); our star is re-placed after menus, so idx could belong to one
        // of the player's own stamps for a moment. Only written while the picture is really our star's: its wrapper
        // points back at our object and uses this batch. SAVAGEWIND_COOP_MAPHIDE=0: the old write.
        static int maphide_c = -1;
        bool our_slot = !detached && LD64(w + 0x18) == o && LD64(w + 0x10) == batch;
        if (!detached && (our_slot || !env_on("SAVAGEWIND_COOP_MAPHIDE", &maphide_c)))
            ST8(vis + idx, 0);  // the star's own picture off (the arrow is drawn in its place)
        float alpha;
        if (!pane_shown(batch, &alpha) || alpha < 0.02f) continue;
        float lx = detached ? 0 : LDF32(o + 0x34), ly = detached ? 0 : LDF32(o + 0x38);
        if (!isfinite(lx) || !isfinite(ly)) continue;
        const float *m = pane_mtx(layout);
        float x = m[0] * lx + m[1] * ly + m[3], y = m[4] * lx + m[5] * ly + m[7];
        float sc = sqrtf(m[0] * m[0] + m[4] * m[4]);
        if (!isfinite(x) || !isfinite(y) || !(sc > 0.05f && sc < 10)) continue;
        bool mini = fabsf(m[3]) > 50 || fabsf(m[7]) > 50;
        if (!mini && (detached || fabsf(x) > 640 || fabsf(y) > 340)) continue;
        // the other player's yaw and place
        CoopState rs;
        double age = 99;
        coop_net_view(pid == partner ? -1 : pid);
        bool have = coop_net_get_remote(&rs, &age) && age < 10.0 && isfinite(rs.yaw) && isfinite(rs.pos[0]) &&
                    isfinite(rs.pos[2]);
        coop_net_view(-1);
        float yaw_p = have ? rs.yaw : 180;
        float theta_deg, map_rot = 0;  // map_rot: the minimap's turn (degrees, CCW) from north-up
        bool rim = false, near_c = false;
        float near_f = 0.8f;  // (the arrow's size up close; MAPTRUE: smaller while it overlaps Link's)
        float dist_m = -1, lab_x = 0, lab_y = 0;  // (rim pin label) metres to the partner (-1 unknown), its spot
        if (!mini) theta_deg = yaw_p - 180;
        else {
            uint64_t lp = maparrow_link_pane(layout);
            float eye[3], at[3];
            if (lp && have_ly) {
                const float *lm = pane_mtx(lp);
                float theta_l = atan2f(lm[4], lm[0]) * 180 / 3.14159265f;
                theta_deg = theta_l + (yaw_p - yaw_l);
                map_rot = theta_l - (yaw_l - 180);
            } else if (freecam_game_view(eye, at)) {
                float cam = atan2f(at[0] - eye[0], at[2] - eye[2]) * 180 / 3.14159265f;
                theta_deg = yaw_p - cam;
                map_rot = 180 - cam;
            } else {
                theta_deg = yaw_p - 180;
            }
            // Where they should be on the minimap, from the world: the game's map-local position of the star stops
            // following once it is far off the minimap (2026-11-21 test: stuck at the 25 m spot with the partner
            // 300 m away). Scale (local units per metre) learnt from the star while close, else 0.56 (seen: 25 m = 14).
            float me[3], pvx = 0, pvy = 0, d = 0;
            bool pred = have && player_pos(me);
            if (pred) {
                float dx = rs.pos[0] - me[0], dz = rs.pos[2] - me[2];
                d = sqrtf(dx * dx + dz * dz);
                pred = d > 1e-3f;
                dist_m = d;
                if (pred) {
                    float ux = dx / d, uy = -dz / d;  // (north-up map: right = +x, up = -z)
                    float r = map_rot * 3.14159265f / 180, cs = cosf(r), sn = sinf(r);
                    pvx = ux * cs - uy * sn, pvy = ux * sn + uy * cs;
                }
            }
            static float k_cal[MAPICON_SLOTS];
            float lr = sqrtf(lx * lx + ly * ly);
            bool safe = mapstar_on();
            if (safe) {
                if (pred && !detached && d > 10 && d < 60 && lr > 5 && lr < 80 && (lx * pvx + ly * pvy) > 0.95f * lr) {
                    float kn = lr / d;
                    if (kn >= MAP_K_MIN && kn <= MAP_K_MAX) k_cal[s] = k_cal[s] > 0 ? 0.9f * k_cal[s] + 0.1f * kn : kn;
                }
            } else if (pred && d > 5 && d < 100 && lr > 2 && lr < 80 && (lx * pvx + ly * pvy) > 0.95f * lr) {
                float kn = lr / d;
                if (kn > 0.05f && kn < 20) k_cal[0] = k_cal[0] > 0 ? 0.9f * k_cal[0] + 0.1f * kn : kn;
            }
            float k = k_cal[safe ? s : 0] > 0 ? k_cal[safe ? s : 0] : 0.56f;
            if (safe) k = k < MAP_K_MIN ? MAP_K_MIN : k > MAP_K_MAX ? MAP_K_MAX : k;
            int br = 0;  // (debug) 0 star's own spot, 1 rim, 2 predicted, 3 hidden
            // (MAPSTAR) the star's own spot first: it is the game's own mapping (rotation, zoom, centre). The world
            // prediction only for a detached star, a spot outside the circle, or a partner so far (even at the
            // smallest scale) that an attached star can only be stale.
            // (2026-12-02, session log 1202 lines 2586-2621: a partner ~150 m away, the star's spot 80-86 units out,
            // flipped between the circle and the rim pin every few frames.) Hysteresis: once pinned on the rim, the
            // star's spot must come back inside 70 units (76 to leave the circle). SAVAGEWIND_COOP_MAPFIX2=0: off.
            static bool was_rim[MAPICON_SLOTS];
            float in_r = !mapfix2_on() ? 86.0f : was_rim[s] ? 70.0f : 76.0f;  // (never past the rim pin at 72)
            // (2026-12-02 shots: the rim pin at 80 units sat half outside the circle; 72 keeps it inside)
            float rim_r = mapfix2_on() ? 72.0f : 80.0f;
            bool star_ok = safe && !detached && lr <= in_r && !(pred && d * MAP_K_MIN > 86.0f);
            if (star_ok) {
                br = 0;
            } else if (safe && !detached && lr > in_r) {  // (attached, off the circle: rim toward the star's spot)
                if (!mapedge_on()) continue;
                float ux = lx / lr, uy = ly / lr;
                x = m[3] + (m[0] * ux + m[1] * uy) * rim_r, y = m[7] + (m[4] * ux + m[5] * uy) * rim_r;
                rim = true, br = 1;
                lab_x = x + (m[3] - x) * 0.36f, lab_y = y + (m[7] - y) * 0.36f;  // (inward from the pin)
            } else if (pred && d * k > 86.0f) {  // (outside the minimap's circle)
                // (2026-11-21: the other player always shows up in the minimap) pinned on the rim, toward them
                if (!mapedge_on()) continue;
                x = m[3] + (m[0] * pvx + m[1] * pvy) * rim_r, y = m[7] + (m[4] * pvx + m[5] * pvy) * rim_r;
                rim = true, br = 1;
                lab_x = x + (m[3] - x) * 0.36f, lab_y = y + (m[7] - y) * 0.36f;  // (inward from the pin)
            } else if (pred && (safe || fabsf(lr - d * k) > 12.0f)) {  // (MAPSTAR: here only a detached star)
                br = 2;  // (the star's local spot is stale: use ours)
                x = m[3] + (m[0] * pvx + m[1] * pvy) * d * k, y = m[7] + (m[4] * pvx + m[5] * pvy) * d * k;
            } else if (lr > 86.0f || detached) {
                continue;  // (no world position: hide rather than draw it outside the circle)
            }
            was_rim[s] = rim;
            // (2026-12-02, MAPFIX2) Within ~20 m the partner's arrow (0.56 units per metre) lay on top of Link's own
            // and hid it (2026-12-01 shot em3_mini_d1: only the partner's arrow was seen): it is pushed out from the
            // centre, along the true direction, to just clear Link's arrow, and drawn a bit smaller.
            // (2026-12-05, MAPTRUE, GitHub #19 + user's play-test) That ring made a partner 1.6 m away look ~27 m away,
            // and within 2.5 m its direction was held in SCREEN terms, so on the rotating minimap it stayed put while
            // the map turned under it. Now up close the arrow is at the true spot from both positions (pv already
            // carries the minimap's turn, so it turns with the map every frame), smaller and a bit see-through so
            // Link's own arrow still shows. SAVAGEWIND_COOP_MAPTRUE=0: the ring as before.
            static int maptrue_c = -1;
            bool maptrue = pred && env_on("SAVAGEWIND_COOP_MAPTRUE", &maptrue_c);
            if (maptrue && !rim) {
                float vx = x - m[3], vy = y - m[7];
                if (sqrtf(vx * vx + vy * vy) < 17.0f * sc) {
                    x = m[3] + (m[0] * pvx + m[1] * pvy) * d * k, y = m[7] + (m[4] * pvx + m[5] * pvy) * d * k;
                    near_c = d * k < 5.0f;  // (overlapping Link's arrow, ~9 m: smaller, see-through; else full size)
                    near_f = 0.7f;
                }
            } else if (mapfix2_on() && !rim) {
                float vx = x - m[3], vy = y - m[7], L = sqrtf(vx * vx + vy * vy), minl = 17.0f * sc;
                if (L < minl) {
                    float ux = 0, uy = 0;
                    // (MAPNEAR, 2026-12-03: close to the partner their arrow jumped around Link's arrow.)
                    // Within ~30 m the arrow sits on this small ring, so its spot is only a direction, and the star's
                    // spot gives a jumpy one up close (it moves only every half metre; at 1-2 m that is a big turn).
                    // So: the direction from both positions now, eased, and held while closer than 2.5 m.
                    // SAVAGEWIND_COOP_MAPNEAR=0: the star's direction as before.
                    static float near_ang[MAPICON_SLOTS];
                    static uint64_t near_ns[MAPICON_SLOTS];
                    static int mapnear_c = -1;
                    if (pred && env_on("SAVAGEWIND_COOP_MAPNEAR", &mapnear_c)) {
                        float wx = m[0] * pvx + m[1] * pvy, wy = m[4] * pvx + m[5] * pvy;
                        float want = atan2f(wy, wx);
                        uint64_t tn = plat_now_ns();
                        bool fresh_n = near_ns[s] && tn - near_ns[s] < 500000000ull;
                        if (!fresh_n) near_ang[s] = want;
                        else if (d > 2.5f) {
                            float da = want - near_ang[s];
                            while (da > 3.14159265f) da -= 6.2831853f;
                            while (da < -3.14159265f) da += 6.2831853f;
                            near_ang[s] += da * (d > 6.0f ? 0.35f : 0.15f);
                        }
                        near_ns[s] = tn;
                        ux = cosf(near_ang[s]), uy = sinf(near_ang[s]);
                    } else if (L > 0.3f * sc) ux = vx / L, uy = vy / L;
                    else if (pred) {  // (too close for a direction on the map: the world one)
                        ux = m[0] * pvx + m[1] * pvy, uy = m[4] * pvx + m[5] * pvy;
                        float ul = sqrtf(ux * ux + uy * uy);
                        if (ul > 1e-4f) ux /= ul, uy /= ul; else ux = 0, uy = 1;
                    } else ux = 0, uy = 1;
                    x = m[3] + ux * minl, y = m[7] + uy * minl;
                    near_c = true;
                }
            }
            static uint64_t dbg_ns[MAPICON_SLOTS];
            static unsigned dbg_n[MAPICON_SLOTS];  // (per slot: one shared count skipped every other player)
            int dbg = mapdbg_level();
            uint64_t dnow = dbg == 1 ? plat_now_ns() : 0;
            if ((dbg == 2 && dbg_n[s]++ % 30 == 0) || (dbg == 1 && dnow - dbg_ns[s] > MAPDBG_LIGHT_NS)) {
                dbg_ns[s] = dnow;
                const float *lm = lp ? pane_mtx(lp) : m;
                LOG("[coop] MAPDBG pid %d branch %d star-local %.1f %.1f (lr %.1f) pred %d d %.1f k %.3f pv %.2f %.2f out %.1f %.1f | layout m0 %.3f m1 %.3f m4 %.3f m5 %.3f t %.1f %.1f | linkpane m0 %.3f m4 %.3f arrow_deg %.1f yaw_l %.1f yaw_p %.1f map_rot %.1f north %d\n",
                    pid, br, lx, ly, lr, pred, d, k, pvx, pvy, x, y, m[0], m[1], m[4], m[5], m[3], m[7], lm[0], lm[4], theta_deg, yaw_l, yaw_p, map_rot, game_opt_get(GOPT_MINIMAP_NORTH));
            }
        }
        CoopMapArrow *g = &out[n++];
        g->x = x, g->y = y, g->angle = theta_deg * 3.14159265f / 180, g->size = (mini ? 14 * looks_arrow_size() : 26) * sc * (near_c ? near_f : 1),
        g->alpha = alpha * (rim ? 0.7f : near_c ? 0.8f : 1);
        g->tint = coop_net_player_tint(pid);
        g->pid = pid, g->hover = 0, g->mini = mini;
        g->rim = rim, g->dist = rim ? dist_m : -1, g->lx = lab_x, g->ly = lab_y;
        static int last_mode[MAPICON_SLOTS];
        int mode = rim ? 3 : mini ? 2 : 1;
        if (mode != last_mode[s] || (coop_log_detail() && maparrow_logs % 120 == 0)) {
            last_mode[s] = mode;
            LOG("[coop] maparrow: player %d (%s) at layout %.1f %.1f, angle %.1f, size %.1f, tint %d\n", pid,
                rim ? "minimap rim" : mini ? "minimap" : "map", x, y, theta_deg, g->size, g->tint);
        }
        maparrow_logs++;
        if (!mini) full_map++;
    }
    // maptp: the full-map arrow nearest the map's cursor, within reach
    int hover = -1;
    if (maptp_cursor_ok && full_map && coop_tpbuddy_can_request()) {
        float bd = MAPTP_RADIUS * MAPTP_RADIUS;
        int bi = -1;
        for (int i = 0; i < n; i++) {
            float dx = out[i].x - maptp_cursor[0], dy = out[i].y - maptp_cursor[1], d2 = dx * dx + dy * dy;
            if (out[i].alpha > 0.3f && d2 < bd) bd = d2, bi = i;
        }
        if (bi >= 0) out[bi].hover = __atomic_load_n(&maptp_tip_ok, __ATOMIC_RELAXED) ? 2 : 1, hover = out[bi].pid;
    }
    static int last_hover = -1;
    if (hover != last_hover) {
        LOG("[coop] maptp: map cursor %s player %d (cursor %.1f %.1f)\n", hover >= 0 ? "on" : "off", hover >= 0 ? hover : last_hover,
            maptp_cursor[0], maptp_cursor[1]);
        last_hover = hover;
    }
    __atomic_store_n(&maptp_hover_pid, hover, __ATOMIC_RELEASE);
    maparrows_store(out, n);
}

// ------------------------------------------------------------------ B: shared markers
#define MAPMARK_MAX 128
static struct MarkKnown { int8_t no; bool shared, got; float pos[3]; } mm_known[MAPMARK_MAX];  // (got: the partner's)
static int mm_known_n;
static bool mm_primed;  // (the first poll in the world only records what is there)
static uint64_t mapmark_mem;
static int mm_sent, mm_got;

static bool sharemarks_on(void) {
    static int on = -1;
    if (on < 0) on = look_on("SAVAGEWIND_COOP_SHAREMARKS");
    return on && g_settings.coop_sharemarks > 0;
}
static bool mm_near(const float a[3], const float b[3]) { return fabsf(a[0] - b[0]) < 0.5f && fabsf(a[2] - b[2]) < 0.5f; }

typedef struct { uint64_t obj; int no; float pos[3]; } MarkNow;
// The enabled markers now: stamps (our player stars left out) and pins. Returns the count.
static int mapmark_list(MarkNow *out, int max) {
    uint64_t mgr = LD64(A_MAPICON_MGR);
    if (!in_guest(mgr)) return -1;
    int n = 0;
    for (int pool = 0; pool < 2; pool++) {
        uint64_t arr = LD64(mgr + (pool ? 0x660 : 0x618));
        int cap = (int)LD32(mgr + (pool ? 0x658 : 0x610));
        if (!in_guest(arr) || cap <= 0 || cap > STAMPS_MAX) continue;
        for (int i = 0; i < cap && n < max; i++) {
            uint64_t o = LD64(arr + 8 * (uint64_t)i);
            if (!in_guest(o) || !in_guest(LD64(o)) || !(LD32(o + 0x3c) & 0x10)) continue;
            int no = (int)LD32(o + 0x1c);
            if (pool) {
                if (!mapmark_is_pin(no)) {
                    uint32_t col = LD32(o + 0x40);
                    if (col > 4) continue;
                    no = 37 + (int)col;
                }
            } else {
                if (no < 27 || no > 35 || mapicon_is_tagged_star(o, NULL) || ping_tagged_stamp(o)) continue;
            }
            float p[3] = {LDF32(o + 0x28), LDF32(o + 0x2c), LDF32(o + 0x30)};
            if (!isfinite(p[0]) || !isfinite(p[1]) || !isfinite(p[2]) || p[0] <= -99999.0f) continue;
            out[n].obj = o, out[n].no = no;
            memcpy(out[n].pos, p, 12);
            n++;
        }
    }
    return n;
}
static void mm_known_add(int no, const float pos[3], bool shared) {
    if (mm_known_n >= MAPMARK_MAX) return;
    struct MarkKnown *k = &mm_known[mm_known_n++];
    k->no = (int8_t)no, k->shared = shared, k->got = false;
    memcpy(k->pos, pos, 12);
}
static void mm_known_del(int i) { mm_known[i] = mm_known[--mm_known_n]; }

static bool mapmark_place(Cpu *c, int no, const float pos[3]) {
    int pick = mapmark_pick_of(no);
    uint64_t mgr = LD64(A_MAPICON_MGR);
    if (pick < 0 || !in_guest(mgr)) return false;
    if (!mapmark_is_pin(no)) {
        if (!in_guest(LD64(mgr + 0x650))) mapicon_refresh_free(c, mgr);
        if (!in_guest(LD64(mgr + 0x650))) return false;  // (no free stamp)
    }
    if (!mapmark_mem) mapmark_mem = (uint64_t)(uintptr_t)hle_alloc(0x20);
    memcpy((void *)(uintptr_t)mapmark_mem, pos, 12);
    Cpu saved = *c;
    c->x[0] = mgr; c->x[1] = (uint64_t)pick; c->x[2] = mapmark_mem; c->x[3] = 0;
    guest_call(c, A_MAPMARK_PLACE);
    *c = saved;
    return true;
}
static bool mapmark_remove(Cpu *c, int no, const float pos[3]) {
    MarkNow now[256];
    int n = mapmark_list(now, 256);
    for (int i = 0; i < n; i++) {
        if (now[i].no != no || !mm_near(now[i].pos, pos)) continue;
        mapicon_delete_obj(c, now[i].obj);
        if (!mapmark_is_pin(no)) mapicon_refresh_free(c, LD64(A_MAPICON_MGR));
        return true;
    }
    return false;
}

static void mapmark_send(int what, int no, const float pos[3]) {
    CoopMapMark e = {0};
    e.what = (uint8_t)what, e.no = (uint8_t)no;
    memcpy(e.pos, pos, 12);
    if (coop_net_send_event(COOP_EV_MAPMARK, &e, sizeof e)) mm_sent++;
}

// (gate.inc's event dispatch, game thread, in the world)
static void mapmark_ev(Cpu *c, const uint8_t *data, int len) {
    if (len != (int)sizeof(CoopMapMark)) return;
    CoopMapMark e;
    memcpy(&e, data, sizeof e);
    if (!coop_mapmark_ok(&e)) { LOG("[coop] mapmark: a bad marker event dropped\n"); return; }
    if (!sharemarks_on()) { LOG("[coop] mapmark: marker event ignored (shared markers off)\n"); return; }
    mm_got++;
    if (e.what == COOP_MAPMARK_ADD) {
        for (int i = 0; i < mm_known_n; i++)
            if (mm_known[i].no == e.no && mm_near(mm_known[i].pos, e.pos)) return;  // (have it already)
        // (PINKEEP, GitHub #118 bug 2) The game has one pin per colour: placing the partner's pin moved the player's own
        // pin of that colour away ("my markers disappear"). Our own pin of that colour in use: the partner's not placed.
        // SAVAGEWIND_COOP_PINKEEP=0: placed (ours moves), as before.
        static int pinkeep_c = -1;
        if (mapmark_is_pin(e.no) && env_on("SAVAGEWIND_COOP_PINKEEP", &pinkeep_c))
            for (int i = 0; i < mm_known_n; i++)
                if (mm_known[i].no == e.no && !mm_known[i].got) {
                    LOG("[coop] mapmark: got pin No %d, our own pin of that colour is in use: not moved\n", e.no);
                    return;
                }
        if (mapmark_is_pin(e.no))  // (placing moves our pin of that colour: forget the old spot without a DEL)
            for (int i = mm_known_n - 1; i >= 0; i--)
                if (mm_known[i].no == e.no) mm_known_del(i);
        bool ok = mapmark_place(c, e.no, e.pos);
        if (ok) {
            mm_known_add(e.no, e.pos, true);
            mm_known[mm_known_n - 1].got = true;
        }
        LOG("[coop] mapmark: got marker No %d at %.1f %.1f %.1f: %s\n", e.no, e.pos[0], e.pos[1], e.pos[2],
            ok ? "placed" : "NOT placed (no map / no free stamp)");
    } else {
        for (int i = mm_known_n - 1; i >= 0; i--)
            if (mm_known[i].no == e.no && mm_near(mm_known[i].pos, e.pos)) mm_known_del(i);
        bool ok = mapmark_remove(c, e.no, e.pos);
        LOG("[coop] mapmark: marker No %d at %.1f %.1f removed by the other player: %s\n", e.no, e.pos[0], e.pos[2],
            ok ? "removed here" : "not here");
    }
}

static struct { volatile int pending; int op; int no; float pos[3]; } mapmark_dev;  // op 1 dump, 2 place, 3 del, 4 policy
static void mapmark_poll(Cpu *c) {
    MarkNow now[256];
    int n = mapmark_list(now, 256);
    if (n < 0) return;
    if (!mm_primed) {
        mm_known_n = 0;
        for (int i = 0; i < n; i++) mm_known_add(now[i].no, now[i].pos, false);
        mm_primed = true;
        LOG("[coop] mapmark: %d marker(s) on our map (not sent: they were there before)\n", n);
        return;
    }
    int policy = sharemarks_on() ? g_settings.coop_sharemarks : 0;
    bool peers = coop_net_players(10.0) != 0;
    // gone first (a moved pin = its old spot gone, then the new one)
    bool seen[MAPMARK_MAX] = {0};
    for (int i = 0; i < n; i++)
        for (int k = 0; k < mm_known_n; k++)
            if (!seen[k] && mm_known[k].no == now[i].no && mm_near(mm_known[k].pos, now[i].pos)) { seen[k] = true; break; }
    for (int k = mm_known_n - 1; k >= 0; k--) {
        if (seen[k]) continue;
        // (PINKEEP, #118 bug 2) the partner's pin gone because we placed our own pin of that colour (one pin per
        // colour: the game moved it): not a removal, so not sent (it removed the partner's own pin on their map)
        static int pinkeep2_c = -1;
        bool moved_by_ours = false;
        if (mm_known[k].got && mapmark_is_pin(mm_known[k].no) && env_on("SAVAGEWIND_COOP_PINKEEP", &pinkeep2_c))
            for (int i = 0; i < n && !moved_by_ours; i++) moved_by_ours = now[i].no == mm_known[k].no;
        if (moved_by_ours)
            LOG("[coop] mapmark: the partner's pin No %d replaced by our own pin of that colour: theirs kept on their map\n",
                mm_known[k].no);
        else if (mm_known[k].shared && policy && peers) {
            mapmark_send(COOP_MAPMARK_DEL, mm_known[k].no, mm_known[k].pos);
            LOG("[coop] mapmark: shared marker No %d at %.1f %.1f removed: sent\n", mm_known[k].no, mm_known[k].pos[0],
                mm_known[k].pos[2]);
        }
        seen[k] = seen[mm_known_n - 1];
        mm_known_del(k);
    }
    for (int i = 0; i < n; i++) {
        bool known = false;
        for (int k = 0; k < mm_known_n && !known; k++)
            known = mm_known[k].no == now[i].no && mm_near(mm_known[k].pos, now[i].pos);
        if (known) continue;
        bool share = peers && (policy == 2 || (policy == 1 && mapmark_is_pin(now[i].no)));
        if (share) mapmark_send(COOP_MAPMARK_ADD, now[i].no, now[i].pos);
        mm_known_add(now[i].no, now[i].pos, share);
        LOG("[coop] mapmark: new marker No %d at %.1f %.1f %.1f: %s\n", now[i].no, now[i].pos[0], now[i].pos[1],
            now[i].pos[2], share ? "sent to the others" : policy ? "kept (not shared: setting)" : "kept (sharing off)");
    }
}

// maptp: the game's own map tooltip for the partner, as for a shrine or tower. With the cursor on the partner's star
// stamp the game shows "Icon" (T_Name_*) and its button prompt "Select" (T_Guide_*), and a highlighted copy of the star
// (Pa_MapIconBtn_00). While the cursor is on a player: the name panes say that player's name, the prompt says
// "Teleport" (the game's own A icon stays beside it), and the star copy is hidden (our arrow is there). The texts are
// set with the TextBox's own SetString (vtable +0x140, as pc_cursor.c does) and put back when the cursor leaves.
// (2026-12-02 probe `coop maptp dump`: T_Name_00/_03 at the big label, T_Guide_00/_02 its prompt, T_Name_01 /
// T_Guide_01 a second copy in the cursor part; all TextBox vt 0x7001d0e878, text at +0xe0.)
extern const char *rt_tr(const char *en);  // (ui/game_options.mm: the overlay's translation, any thread)
#define MAPTP_TEXTS 6
static const char *const maptp_pane_names[MAPTP_TEXTS + 1] = {"T_Name_00", "T_Name_01", "T_Name_03", "T_Guide_00",
                                                               "T_Guide_01", "T_Guide_02", "Pa_MapIconBtn_00"};
static struct {
    uint64_t root, pane[MAPTP_TEXTS + 1];
    uint16_t orig[MAPTP_TEXTS][96], ours[2][64];  // (ours: the name and the prompt last written)
    bool saved, btn_hidden;
} mtt;
static int maptp_utf16(const char *s, uint16_t *out, int cap) {
    int n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && n < cap - 1) {
        uint32_t cp = *p++;
        if (cp >= 0xc0) {
            int more = cp >= 0xf0 ? 3 : cp >= 0xe0 ? 2 : 1;
            cp &= 0x3f >> more;
            while (more-- && (*p & 0xc0) == 0x80) cp = cp << 6 | (*p++ & 0x3f);
        }
        if (cp > 0xffff) cp = '?';
        out[n++] = (uint16_t)cp;
    }
    out[n] = 0;
    return n;
}
static bool maptp_text_is(uint64_t pane, const uint16_t *t) {
    uint64_t q = LD64(pane + 0xe0);
    if (!in_guest(q)) return false;
    for (int i = 0; i < 96; i++) {
        if (LD16(q + 2 * i) != t[i]) return false;
        if (!t[i]) return true;
    }
    return false;
}
static void maptp_set_text(Cpu *c, uint64_t pane, const uint16_t *t) {
    if (!in_guest(pane) || LD64(pane) != 0x7001d0e878ull || maptp_text_is(pane, t)) return;
    int len = 0;
    while (t[len]) len++;
    Cpu saved = *c;
    c->x[0] = pane, c->x[1] = (uintptr_t)t, c->x[2] = (uint64_t)len;
    guest_call(c, LD64(LD64(pane) + 0x140));
    *c = saved;
}
static void maptp_tooltip(Cpu *c) {
    int pid = maptp_cursor_ok ? __atomic_load_n(&maptp_hover_pid, __ATOMIC_ACQUIRE) : -1;
    if (!maptp_cursor_ok) {  // (the map closed: its panes may be gone; nothing is touched)
        mtt.saved = mtt.btn_hidden = false;
        __atomic_store_n(&maptp_tip_ok, 0, __ATOMIC_RELAXED);
        return;
    }
    uint64_t root = maptp_cursor_pane;
    for (int d = 0; d < 20 && in_guest(root) && in_guest(LD64(root + 0x18)); d++) root = LD64(root + 0x18);
    if (root != mtt.root) {
        memset(&mtt, 0, sizeof mtt);
        mtt.root = root;
        int found = 0;
        for (int i = 0; i <= MAPTP_TEXTS; i++) {
            int budget = 8000;
            mtt.pane[i] = pane_find(root, maptp_pane_names[i], 18, &budget);
            if (i < MAPTP_TEXTS && mtt.pane[i] && LD64(mtt.pane[i]) != 0x7001d0e878ull) mtt.pane[i] = 0;
            found += mtt.pane[i] != 0;
        }
        LOG("[coop] maptp: map tooltip panes: %d of %d found\n", found, MAPTP_TEXTS + 1);
    }
    uint64_t btn = mtt.pane[MAPTP_TEXTS];
    if (pid < 0) {
        if (mtt.saved) {  // (put the game's texts back where ours still show: not over a new icon's)
            for (int i = 0; i < MAPTP_TEXTS; i++)
                if (mtt.pane[i] && mtt.orig[i][0] && maptp_text_is(mtt.pane[i], mtt.ours[i < 3 ? 0 : 1]))
                    maptp_set_text(c, mtt.pane[i], mtt.orig[i]);
            mtt.saved = false;
        }
        if (mtt.btn_hidden && in_guest(btn)) ST8(btn + 0x58, LD8(btn + 0x58) | 1);
        mtt.btn_hidden = false;
        __atomic_store_n(&maptp_tip_ok, 0, __ATOMIC_RELAXED);
        return;
    }
    char name8[64] = "";
    if (!coop_net_player_name(pid, name8, sizeof name8) || !name8[0]) snprintf(name8, sizeof name8, "P%d", pid + 1);
    uint16_t name[64], guide[64];
    maptp_utf16(name8, name, 64);
    maptp_utf16(rt_tr("Teleport"), guide, 64);
    if (!mtt.saved) {
        for (int i = 0; i < MAPTP_TEXTS; i++) {
            mtt.orig[i][0] = 0;
            uint64_t q = mtt.pane[i] ? LD64(mtt.pane[i] + 0xe0) : 0;
            if (!in_guest(q)) continue;
            int k = 0;
            for (; k < 95 && LD16(q + 2 * k); k++) mtt.orig[i][k] = LD16(q + 2 * k);
            mtt.orig[i][k] = 0;
        }
        mtt.saved = true;
    }
    memcpy(mtt.ours[0], name, sizeof name), memcpy(mtt.ours[1], guide, sizeof guide);
    int set = 0;
    for (int i = 0; i < MAPTP_TEXTS; i++)
        if (mtt.pane[i]) maptp_set_text(c, mtt.pane[i], i < 3 ? name : guide), set += i < 3;
    if (in_guest(btn) && (LD8(btn + 0x58) & 1)) ST8(btn + 0x58, LD8(btn + 0x58) & ~1), mtt.btn_hidden = true;
    __atomic_store_n(&maptp_tip_ok, set > 0, __ATOMIC_RELAXED);
}

static void mapmark_frame(Cpu *c) {
    maptp_cursor_frame(c);
    maparrow_frame();
    maptp_tooltip(c);
    if (!local_in_world()) { mm_primed = false; mm_known_n = 0; return; }
    if (mapmark_dev.pending) {
        mapmark_dev.pending = 0;
        if (mapmark_dev.op == 1) {
            MarkNow now[256];
            int n = mapmark_list(now, 256);
            LOG("[coop] mapmark (dev): %d marker(s), %d known, sent %d, got %d, setting %d\n", n, mm_known_n, mm_sent,
                mm_got, g_settings.coop_sharemarks);
            for (int i = 0; i < n; i++)
                LOG("[coop] mapmark (dev): marker No %d at %.2f %.2f %.2f obj %llx\n", now[i].no, now[i].pos[0],
                    now[i].pos[1], now[i].pos[2], (unsigned long long)now[i].obj);
        } else if (mapmark_dev.op == 2) {
            bool ok = mapmark_place(c, mapmark_dev.no, mapmark_dev.pos);
            LOG("[coop] mapmark (dev): place No %d: %s\n", mapmark_dev.no, ok ? "ok" : "FAILED");
        } else if (mapmark_dev.op == 3) {
            bool ok = mapmark_remove(c, mapmark_dev.no, mapmark_dev.pos);
            LOG("[coop] mapmark (dev): remove No %d: %s\n", mapmark_dev.no, ok ? "ok" : "not found");
        } else if (mapmark_dev.op == 4) {
            g_settings.coop_sharemarks = mapmark_dev.no;
            LOG("[coop] mapmark (dev): setting -> %d\n", mapmark_dev.no);
        }
    }
    static int tick;
    if (++tick % 6) return;
    mapmark_poll(c);
}
