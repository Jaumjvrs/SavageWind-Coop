// Part of runtime/coop.c (included there, same translation unit), after looks.inc and mapmark.inc.
// (120, PING, GitHub #87: point a spot / object / enemy out to the other players without opening the map)
//
// In the Sheikah Slate's scope, ZL (mouse: right click) pings the spot in the middle of the view (the scope's own A still places a pin, and
// pins are already shared by mapmark.inc; X / B leave the scope, ZL does nothing there, seen live). The spot = where the camera's ray first hits the world (looks_world_ray,
// up to PING_RANGE m). Every player in the same area sees it for PING_SECS s:
// - over the world: a pin over the spot with the owner's name and the distance, or an arrow at the screen edge while
//   the spot is off screen (ui/menu.mm coop_pings_draw);
// - on the map and minimap: a gem stamp (No 35) placed with the map's own place call, as mapicon.inc's star.
// One ping per player: a new one replaces the old; ZL again on (within PING_UNDO_M m of) one's own ping takes it away
// for everyone (COOP_EV_PING DEL). Every game drops a ping by itself when its time is up, when its owner is no longer
// heard of, or when we are in another area.
// Not saved: the stamp's height is a tag no real stamp has (PING_TAG_Y - owner; the map is 2D), and the game writes
// the live stamps into its save data when it saves, so a tagged stamp can end up in a save. At every world entry (and
// whenever one of ours was replaced: a save rebuilds the icon list) every live stamp with a ping tag that is not a
// live ping is deleted with the game's own stamp delete (mapicon_delete_obj), as the player stars are.
// SAVAGEWIND_COOP_PING=0: off (none sent, none shown). SAVAGEWIND_COOP_PING_SECS: seconds one shows (1..600, 30).
// SAVAGEWIND_COOP_PINGSTAMP=0: no map stamp (the world marker only).
// Dev: `coop ping` (as ZL in the scope), `coop ping at x y z`, `coop ping clear` (ours away), `coop ping dump`.
#define PING_RANGE 600.0f
#define PING_UNDO_M 4.0f
#define PING_STAMP_NO 35
#define PING_RESEND_NS 5000000000ull
static struct PingSlot {
    bool on;
    uint16_t id;
    uint32_t area;
    float pos[3];
    uint64_t born_ns, until_ns, retry_ns;
    uint64_t obj, mgr;  // its map stamp (0: none)
} pings[COOP_MAX_PLAYERS];
static uint16_t ping_next_id;
static volatile int ping_req;  // (input thread: ZL in the scope)
static struct { volatile int pending; int op; float pos[3]; } ping_dev;  // op 1 aim, 2 at, 3 clear, 4 dump
static uint64_t ping_mem;
static int ping_sent, ping_got;

static bool ping_on(void) {
    static int c = -1;
    return env_on("SAVAGEWIND_COOP_PING", &c);
}
static bool pingstamp_on(void) {
    static int c = -1;
    return env_on("SAVAGEWIND_COOP_PINGSTAMP", &c);
}
static int ping_secs(void) {
    static int s = -1;
    if (s < 0) {
        const char *v = getenv("SAVAGEWIND_COOP_PING_SECS");
        s = v ? atoi(v) : 30;
        if (s < 1 || s > 600) s = 30;
    }
    return s;
}

// (the pad poll, input.c, after the other co-op button filters) ZL pressed while the scope is up: a ping is asked for
// and that ZL never reaches the game (held hidden until let go).
uint64_t coop_ping_buttons(uint64_t b) {
    static bool prev, hidden;
    bool x = b & (1ull << 8);  // (BTN_ZL)
    bool edge = x && !prev;
    prev = x;
    if (hidden && !x) hidden = false;
    if (edge && ping_on() && coop_net_on()) {
        uint64_t t = ping_scope_ns;
        if (t && plat_now_ns() - t < 300000000ull) hidden = true, ping_req = 1;
    }
    if (hidden) b &= ~(1ull << 8);
    return b;
}

// ------------------------------------------------------------------ the map stamp
static bool ping_stamp_ours(const struct PingSlot *p, int pid) {
    uint64_t o = p->obj;
    return in_guest(o) && in_guest(LD64(o)) && p->mgr == LD64(A_MAPICON_MGR) && (LD32(o + 0x3c) & 0x10) &&
           (int32_t)LD32(o + 0x1c) == PING_STAMP_NO && LDF32(o + 0x2c) == PING_TAG_Y - (float)pid &&
           LDF32(o + 0x28) == p->pos[0] && LDF32(o + 0x30) == p->pos[2];
}
static bool ping_stamp_place(Cpu *c, struct PingSlot *p, int pid) {
    uint64_t mgr = LD64(A_MAPICON_MGR);
    if (!in_guest(mgr)) return false;
    if (!in_guest(LD64(mgr + 0x650))) mapicon_refresh_free(c, mgr);
    uint64_t obj = LD64(mgr + 0x650);
    if (!in_guest(obj)) return false;  // (no free stamp)
    if (!ping_mem) ping_mem = (uint64_t)(uintptr_t)hle_alloc(0x20);
    if (!ping_mem) return false;
    float pos[3] = {p->pos[0], PING_TAG_Y - (float)pid, p->pos[2]};
    memcpy((void *)(uintptr_t)ping_mem, pos, 12);
    Cpu saved = *c;
    c->x[0] = mgr; c->x[1] = PING_STAMP_NO; c->x[2] = ping_mem; c->x[3] = 0;
    guest_call(c, A_MAPICON_PLACE);
    *c = saved;
    p->obj = obj, p->mgr = mgr;
    bool ok = ping_stamp_ours(p, pid);
    if (!ok) p->obj = p->mgr = 0;  // (an unknown result is left to the next world entry's clean-up)
    return ok;
}
static void ping_stamp_remove(Cpu *c, struct PingSlot *p, int pid) {
    if (ping_stamp_ours(p, pid)) {
        mapicon_delete_obj(c, p->obj);
        mapicon_refresh_free(c, LD64(A_MAPICON_MGR));
    }
    p->obj = p->mgr = 0;
}
// Every live ping-tagged stamp that is not one of our live pings' (saved ones come back with a load / a save's
// rebuild) deleted natively. Returns the count.
static int ping_clean_stamps(Cpu *c) {
    uint64_t mgr = LD64(A_MAPICON_MGR);
    if (!in_guest(mgr)) return -1;
    uint64_t arr = LD64(mgr + 0x618);
    int cap = (int)LD32(mgr + 0x610);
    if (!in_guest(arr) || cap <= 0 || cap > STAMPS_MAX) return 0;
    int n = 0;
    for (int i = 0; i < cap; i++) {
        uint64_t o = LD64(arr + 8 * (uint64_t)i);
        if (!in_guest(o) || !in_guest(LD64(o)) || !(LD32(o + 0x3c) & 0x10)) continue;
        if ((int32_t)LD32(o + 0x1c) != PING_STAMP_NO || !ping_tagged_stamp(o)) continue;
        bool live = false;
        for (int p = 0; p < COOP_MAX_PLAYERS && !live; p++) live = pings[p].on && o == pings[p].obj && ping_stamp_ours(&pings[p], p);
        if (live) continue;
        if (mapicon_delete_obj(c, o)) n++;
    }
    if (n) mapicon_refresh_free(c, mgr);
    return n;
}

// ------------------------------------------------------------------ pings
static void ping_set(Cpu *c, int pid, uint16_t id, uint32_t area, const float pos[3], int secs) {
    struct PingSlot *p = &pings[pid];
    if (p->on) ping_stamp_remove(c, p, pid);
    uint64_t now = plat_now_ns();
    p->on = true, p->id = id, p->area = area;
    memcpy(p->pos, pos, 12);
    p->born_ns = now, p->until_ns = now + (uint64_t)secs * 1000000000ull, p->retry_ns = 0;
    bool st = pingstamp_on() && ping_stamp_place(c, p, pid);
    if (!st) p->retry_ns = now + 1000000000ull;
    LOG("[coop] ping: player %d's ping %u at %.1f %.1f %.1f for %d s (map stamp %s)\n", pid, id, pos[0], pos[1], pos[2],
        secs, st ? "placed" : pingstamp_on() ? "NOT placed yet" : "off");
}
static void ping_clear(Cpu *c, int pid, const char *why) {
    struct PingSlot *p = &pings[pid];
    if (!p->on) return;
    ping_stamp_remove(c, p, pid);
    p->on = false;
    LOG("[coop] ping: player %d's ping %u removed (%s)\n", pid, p->id, why);
}
static void ping_send(int what, int me, const struct PingSlot *p, int secs) {
    CoopPing e = {0};
    e.what = (uint8_t)what, e.owner = (uint8_t)me, e.id = p->id, e.area = p->area;
    if (what == COOP_PING_ADD) memcpy(e.pos, p->pos, 12), e.secs = (uint16_t)secs;
    if (!coop_ping_ok(&e)) { LOG("[coop] ping: not sent (bad values)\n"); return; }
    if (coop_net_send_event(COOP_EV_PING, &e, sizeof e)) ping_sent++;
}
// The spot in the middle of the view.
static bool ping_aim(Cpu *c, float out[3]) {
    float eye[3], at[3];
    if (!freecam_game_view(eye, at)) return false;
    float d[3] = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]};
    float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(l > 1e-3f)) return false;
    float to[3] = {eye[0] + d[0] / l * PING_RANGE, eye[1] + d[1] / l * PING_RANGE, eye[2] + d[2] / l * PING_RANGE};
    bool hit = looks_world_ray(c, eye, to, out) && isfinite(out[0]) && isfinite(out[1]) && isfinite(out[2]);
    if (!hit)
        LOG("[coop] ping: no hit from the camera (eye %.2f %.2f %.2f, look %.3f %.3f %.3f)\n", eye[0], eye[1], eye[2], at[0],
            at[1], at[2]);
    return hit;
}
// Ours: a new ping at pos (or, close to our live one, our ping taken away).
static void ping_local(Cpu *c, const float pos[3], uint32_t here) {
    int me = coop_net_my_id();
    if (me < 0 || me >= COOP_MAX_PLAYERS) { LOG("[coop] ping: no player id yet\n"); return; }
    struct PingSlot *p = &pings[me];
    if (p->on) {
        float dx = p->pos[0] - pos[0], dy = p->pos[1] - pos[1], dz = p->pos[2] - pos[2];
        if (dx * dx + dy * dy + dz * dz < PING_UNDO_M * PING_UNDO_M) {
            ping_send(COOP_PING_DEL, me, p, 0);
            ping_clear(c, me, "taken away by us: sent");
            return;
        }
    }
    if (!++ping_next_id) ping_next_id = 1;
    ping_set(c, me, ping_next_id, here, pos, ping_secs());
    ping_send(COOP_PING_ADD, me, p, ping_secs());
    LOG("[coop] ping: ours sent (%d sent in all)\n", ping_sent);
}

// (gate.inc's event dispatch, game thread, in the world)
static void ping_ev(Cpu *c, const uint8_t *data, int len, int origin) {
    if (len != (int)sizeof(CoopPing)) return;
    CoopPing e;
    memcpy(&e, data, sizeof e);
    if (!coop_ping_ok(&e)) { LOG("[coop] ping: a bad ping event dropped\n"); return; }
    if (!ping_on()) return;
    int pid = origin >= 0 && origin < COOP_MAX_PLAYERS ? origin : e.owner;
    if (pid == coop_net_my_id()) return;
    ping_got++;
    char ab[96];
    uint32_t here = local_area(ab, sizeof ab);
    if (e.what == COOP_PING_ADD) {
        if (e.area != here) {
            LOG("[coop] ping: player %d's ping %u ignored (another area)\n", pid, e.id);
            return;
        }
        struct PingSlot *s = &pings[pid];
        if (s->on && s->id == e.id && !memcmp(s->pos, e.pos, 12)) {  // (the owner's refresh: only the time)
            s->until_ns = plat_now_ns() + (uint64_t)e.secs * 1000000000ull;
            return;
        }
        ping_set(c, pid, e.id, e.area, e.pos, e.secs);
    } else if (pings[pid].on && pings[pid].id == e.id) {
        ping_clear(c, pid, "taken away by its owner");
    }
}

// ------------------------------------------------------------------ the world markers (overlay)
static struct {
    volatile int seq;  // odd while written (game thread); the overlay reads between two equal even values
    int n;
    CoopPingMark m[COOP_MAX_PLAYERS];
} ping_marks;
static void ping_marks_store(const CoopPingMark *m, int n) {
    if (!n && !ping_marks.n) return;
    __atomic_add_fetch(&ping_marks.seq, 1, __ATOMIC_SEQ_CST);
    if (n > 0) memcpy(ping_marks.m, m, sizeof(CoopPingMark) * (size_t)n);
    ping_marks.n = n;
    __atomic_add_fetch(&ping_marks.seq, 1, __ATOMIC_SEQ_CST);
}
int coop_ping_marks(CoopPingMark *out, int max) {
    for (int tries = 0; tries < 4; tries++) {
        int s0 = __atomic_load_n(&ping_marks.seq, __ATOMIC_SEQ_CST);
        if (s0 & 1) continue;
        int n = ping_marks.n;
        if (n > max && out) n = max;
        if (out && n > 0) memcpy(out, ping_marks.m, sizeof(CoopPingMark) * (size_t)n);
        if (__atomic_load_n(&ping_marks.seq, __ATOMIC_SEQ_CST) == s0) return n;
    }
    return 0;
}
static void ping_marks_frame(uint64_t now) {
    CoopPingMark out[COOP_MAX_PLAYERS];
    int n = 0;
    float eye[3] = {0}, at[3] = {0}, proj[4] = {0};
    bool cam_ok = !framepace_loading_ui() && !framepace_paused() && !framepace_menu_ui() && !framepace_in_event() &&
                  !freecam_active() && freecam_game_view(eye, at);
    if (cam_ok) rt_world_projection(proj);
    if (cam_ok && !(proj[0] > 1e-4f && proj[1] > 1e-4f)) cam_ok = false;
    float f[3] = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]}, r[3] = {0}, u[3] = {0};
    if (cam_ok) {
        float fl = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
        if (fl < 1e-4f) cam_ok = false;
        else f[0] /= fl, f[1] /= fl, f[2] /= fl;
        r[0] = -f[2], r[1] = 0, r[2] = f[0];
        float rl = sqrtf(r[0] * r[0] + r[2] * r[2]);
        if (rl < 1e-4f) cam_ok = false;
        else r[0] /= rl, r[2] /= rl;
        u[0] = r[1] * f[2] - r[2] * f[1], u[1] = r[2] * f[0] - r[0] * f[2], u[2] = r[0] * f[1] - r[1] * f[0];
    }
    int me = coop_net_my_id();
    float me_pos[3];
    bool have_me = player_pos(me_pos) != 0;
    static int said[COOP_MAX_PLAYERS];  // (log on a change: 1 on screen, 2 edge)
    for (int pid = 0; cam_ok && pid < COOP_MAX_PLAYERS; pid++) {
        const struct PingSlot *p = &pings[pid];
        if (!p->on) { said[pid] = 0; continue; }
        float d[3] = {p->pos[0] - eye[0], p->pos[1] - eye[1], p->pos[2] - eye[2]};
        float dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (have_me) {  // (the distance shown: from our Link, not from the camera)
            float e[3] = {p->pos[0] - me_pos[0], p->pos[1] - me_pos[1], p->pos[2] - me_pos[2]};
            dist = sqrtf(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
        }
        float cx = d[0] * r[0] + d[1] * r[1] + d[2] * r[2];
        float cy = d[0] * u[0] + d[1] * u[1] + d[2] * u[2];
        float z = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
        float x = z >= 0.3f ? cx / (z * proj[0] * proj[1]) : 0.0f;
        float y = z >= 0.3f ? cy / (z * proj[0]) : 0.0f;
        CoopPingMark *m = &out[n++];
        memset(m, 0, sizeof *m);
        m->edge = z < 0.3f || fabsf(x) > 0.95f || fabsf(y) > 0.95f;
        if (!m->edge) {
            m->x = x * 0.5f + 0.5f, m->y = 0.5f - y * 0.5f, m->angle = 1.5707963f;
        } else {
            float sx = cx / (proj[0] * proj[1]), sy = -cy / proj[0];
            if (z < 0.3f && fabsf(cx) < 0.3f * fabsf(z)) sy = fmaxf(sy, 0.5f);
            float sl = sqrtf(sx * sx + sy * sy);
            if (sl < 1e-4f) sx = 0.0f, sy = 1.0f;
            else sx /= sl, sy /= sl;
            m->x = 0.5f + sx * 0.43f, m->y = 0.5f + sy * 0.41f, m->angle = atan2f(sy, sx);
        }
        m->dist = dist, m->aspect = proj[1];
        float left = (float)(int64_t)(p->until_ns - now) / 1e9f;
        m->alpha = left >= 3.0f ? 1.0f : left > 0 ? left / 3.0f : 0.0f;
        m->age = (float)(now - p->born_ns) / 1e9f;
        m->tint = coop_net_player_tint(pid);
        m->mine = pid == me;
        if (!coop_net_player_name(pid, m->name, sizeof m->name) || !m->name[0])
            snprintf(m->name, sizeof m->name, "P%d", pid + 1);
        int mode = m->edge ? 2 : 1;
        if (said[pid] != mode) {
            said[pid] = mode;
            LOG("[coop] ping: player %d's ping %s (%.3f %.3f, %.1f m)\n", pid, m->edge ? "off screen: edge arrow" : "on screen",
                m->x, m->y, dist);
        }
    }
    ping_marks_store(out, n);
}

static void ping_frame(Cpu *c) {
    static int world_frames;
    static bool cleaned;
    if (!ping_on() || !local_in_world()) {
        for (int p = 0; p < COOP_MAX_PLAYERS; p++) pings[p].on = false, pings[p].obj = pings[p].mgr = 0;
        world_frames = 0, cleaned = false, ping_req = 0;
        ping_marks_store(NULL, 0);
        return;
    }
    if (world_frames < 60) ++world_frames;
    if (!cleaned && world_frames >= 60) {
        cleaned = true;
        int n = ping_clean_stamps(c);
        if (n > 0) LOG("[coop] ping: %d old ping stamp(s) removed from the map\n", n);
    }
    uint64_t now = plat_now_ns();
    char ab[96];
    uint32_t here = local_area(ab, sizeof ab);
    if (ping_dev.pending) {
        ping_dev.pending = 0;
        int me = coop_net_my_id();
        if (ping_dev.op == 1 || ping_dev.op == 2) {
            float pos[3];
            bool ok = ping_dev.op == 2 ? (memcpy(pos, ping_dev.pos, 12), true) : ping_aim(c, pos);
            if (ok) ping_local(c, pos, here);
            else LOG("[coop] ping (dev): nothing in sight\n");
        } else if (ping_dev.op == 3 && me >= 0 && me < COOP_MAX_PLAYERS && pings[me].on) {
            ping_send(COOP_PING_DEL, me, &pings[me], 0);
            ping_clear(c, me, "dev clear: sent");
        } else if (ping_dev.op == 4) {
            uint64_t mgr = LD64(A_MAPICON_MGR);
            int tagged = 0;
            uint64_t arr = in_guest(mgr) ? LD64(mgr + 0x618) : 0;
            int cap = in_guest(mgr) ? (int)LD32(mgr + 0x610) : 0;
            for (int i = 0; in_guest(arr) && i < cap && i < STAMPS_MAX; i++) {
                uint64_t o = LD64(arr + 8 * (uint64_t)i);
                if (in_guest(o) && in_guest(LD64(o)) && (LD32(o + 0x3c) & 0x10) && (int32_t)LD32(o + 0x1c) == PING_STAMP_NO &&
                    ping_tagged_stamp(o)) {
                    tagged++;
                    LOG("[coop] ping (dev): live ping stamp %llx at %.2f %.2f %.2f\n", (unsigned long long)o, LDF32(o + 0x28),
                        LDF32(o + 0x2c), LDF32(o + 0x30));
                }
            }
            LOG("[coop] ping (dev): me %d, sent %d, got %d, live ping stamps %d, scope %.1f s ago\n", me, ping_sent, ping_got,
                tagged, ping_scope_ns ? (double)(now - ping_scope_ns) / 1e9 : -1.0);
            for (int p = 0; p < COOP_MAX_PLAYERS; p++)
                if (pings[p].on)
                    LOG("[coop] ping (dev): player %d ping %u at %.2f %.2f %.2f, %.1f s left, stamp %s\n", p, pings[p].id,
                        pings[p].pos[0], pings[p].pos[1], pings[p].pos[2], (double)(int64_t)(pings[p].until_ns - now) / 1e9,
                        ping_stamp_ours(&pings[p], p) ? "ok" : "none");
        }
    }
    if (ping_req) {
        ping_req = 0;
        float pos[3];
        if (ping_aim(c, pos)) ping_local(c, pos, here);
        else LOG("[coop] ping: ZL in the scope, but nothing in sight within %.0f m\n", PING_RANGE);
    }
    uint32_t heard = coop_net_players(10.0);
    int me = coop_net_my_id();
    // Ours again every PING_RESEND_NS with the time left: a player who joined, came back from a load or into our area
    // after we pinged sees it too (an unchanged one only refreshes its time there).
    static uint64_t resend_ns;
    if (me >= 0 && me < COOP_MAX_PLAYERS && pings[me].on && now - resend_ns > PING_RESEND_NS) {
        resend_ns = now;
        int64_t left = (int64_t)(pings[me].until_ns - now) / 1000000000ll;
        if (left >= 1 && heard) ping_send(COOP_PING_ADD, me, &pings[me], (int)left);
    }
    bool cleaned_now = false;
    for (int pid = 0; pid < COOP_MAX_PLAYERS; pid++) {
        struct PingSlot *p = &pings[pid];
        if (!p->on) continue;
        if ((int64_t)(now - p->until_ns) >= 0) { ping_clear(c, pid, "time is up"); continue; }
        if (pid != me && !(heard >> pid & 1)) { ping_clear(c, pid, "its owner is gone"); continue; }
        if (p->area != here) { ping_clear(c, pid, "another area"); continue; }
        if (!pingstamp_on() || ping_stamp_ours(p, pid)) continue;
        if (p->obj && !cleaned_now) {  // (ours was replaced: a save rebuilt the icon list; its copy may be back)
            cleaned_now = true;
            int k = ping_clean_stamps(c);
            LOG("[coop] ping: player %d's map stamp was replaced (a save?): %d tagged stamp(s) removed, placing anew\n", pid, k);
            p->obj = p->mgr = 0, p->retry_ns = now + 100000000ull;
            continue;
        }
        if (now < p->retry_ns) continue;
        p->retry_ns = now + 1000000000ull;
        bool st = ping_stamp_place(c, p, pid);
        if (!st) p->obj = p->mgr = 0;
        LOG("[coop] ping: player %d's map stamp %s\n", pid, st ? "placed" : "could not be placed (no map / no free stamp)");
    }
    ping_marks_frame(now);
}
