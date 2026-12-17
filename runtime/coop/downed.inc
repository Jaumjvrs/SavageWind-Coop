// Part of runtime/coop.c (included there, same translation unit).
// (103, REVIVE) Configurable handling for when a player's Link dies,
// the host's Options > Co-op "When a player dies" (settings coop_revive, sent to the guests in the name list):
//  - Game Over (default): as always; the old death rule (avatar.inc revive_died) puts us back next to the partner.
//  - Revive window: a Link killed on land stays down (no Game Over) for DOWNED_SECONDS. A partner who stands next to
//    the body and holds A for REVIVE_HOLD_NS gets it up with 3 hearts. If time runs out, nobody can help (no partner
//    up and near, the partner down too) or the death can't be revived (drowned, lava...), every player dies.
//  - Shared fate: when one dies, every player dies.
// SAVAGEWIND_COOP_DOWNED=0: the game's own Game Over only (this file does nothing).
// Mechanism verified live 2026-11-28:
//  - Hold: abort Demo006_0 (the Game Over event, requested by PlayerDead's enter) if it runs, empty the request queue
//    (mgr+0xe0), and keep u8 mgr+0x1d12b = 1 (EventMgr::requestEvent refuses): Link lies in DeadRagdoll, no Game Over.
//  - Up: setLife(pinfo, 12), the HUD heart effect, then changeChild(PlayerRoot, "待機"): AS Wait, Link walks.
//    PlayerRoot is not the AI program's top: top -> "Root" -> "Normal" (= PlayerRoot, 89 children incl. 待機, 死亡).
//    AI child lists: +0x28 count (u32), +0x30 entry array; 0x700107600c(entry) = its name.
//  - Game Over later: clear the refuse byte, 0x7000d14f50(player) requests Demo006_0 (the normal screen).
#define A_EV_CLEAR_REQUESTS 0x700110cf40ull
#define A_EV_ABORT          0x7001117818ull
#define A_SET_LIFE          0x7000cc7150ull
#define A_HUD_HEARTS_FX     0x7000e79e60ull
#define A_ROOT_CHANGE_CHILD 0x7000cae770ull
#define A_REQ_GAMEOVER      0x7000d14f50ull
#define A_AI_NAME           0x700107600cull
#define PLAYER_DEAD_ENTER   0x7000ca4b68ull  // PlayerDead::enter_ (a slot of its vtable)
#define STR_WAIT_JP         0x700160a272ull  // "待機"
#define DOWNED_SECONDS 30
#define REVIVE_LIFE 12                   // quarter hearts: 3 hearts
#define REVIVE_REACH_M 2.5f              // the helper's Link within this of the body to start reviving
#define REVIVE_HOLD_REACH_M 3.2f         // stay within this while holding A so minor jitter does not wipe progress
#define REVIVE_HOLD_NS 1500000000ull     // A held this long
#define REVIVE_RETRY_NS 1500000000ull    // cooldown before another REVIVE send if UP has not arrived yet
#define DOWNED_HELP_M 300.0f             // a partner farther than this can't come in time: no window
#define DOWNED_ALONE_NS 3000000000ull    // no partner able to help for this long while down: everyone dies
#define STANDUP_GUARD_NS 1500000000ull   // events still refused / cleared after getting up (a late Game Over request)
#define DIE_STALE_UP_NS 5000000000ull    // ignore a late DIE arriving right after that partner already sent UP

enum { DN_ALIVE, DN_DOWN, DN_UP, DN_DEAD };
static struct {
    int phase;
    uint64_t down_ns, up_until_ns, alone_ns, die_pending_ns;
    bool forced;      // a partner's DIE killed us: no window, no DIE back
    bool revived;     // a REVIVE for us came in
    bool fall_played; // (REVIVE_COMBAT) played "Dead" once if hit-reaction AS left Link upright
    uint64_t dead_anim_ns;  // (2026-11-30, DOWNED_ANIM) last time we enforced Dead AS while downed
    uint64_t standup_until_ns;  // (DOWNED_ANIM) when DamageLStand finishes and we switch PlayerRoot to Wait
    bool standup_pending;       // (DOWNED_ANIM) waiting for standup_until_ns before A_ROOT_CHANGE_CHILD(Wait)
    bool standup_logged;
    bool anchor_set;            // (DOWNED_STOP) horizontal (x, z) anchor locked once Link lands in DamageLStand
    double anchor_x, anchor_z;
    double last_y;
    bool have_last_y;
    int stable_y_frames;
    bool stop_logged;
    struct { bool on, near; uint64_t until_ns, hold_ns, on_ns, revive_sent_ns, up_ns; } other[COOP_MAX_PLAYERS];  // downed partners (their DOWNED)
    int dev_mode;     // `coop downed mode <n>` (dev): -1 none
    int dev_respawn;  // `coop downed respawn <n>` (dev): -1 none
    int logs;
} dn = {.dev_mode = -1, .dev_respawn = -1};

static bool downed_on(void) {
    static int on = -1;
    if (on < 0) on = !(getenv("SAVAGEWIND_COOP_DOWNED") && !strcmp(getenv("SAVAGEWIND_COOP_DOWNED"), "0"));
    return on;
}
// (2026-11-28: play-test 11-28 showed real combat deaths arrive in AS DamageS/DamageM/DamageL when Demo006_0 starts
// on the same frame life hits 0; the old !starts(as, "Dead") rejected them all.) Only truly unrevivable deaths
// (drowning, lava/magma, abyss/bottomless, Master Sword) skip the revive window. SAVAGEWIND_COOP_REVIVE_COMBAT=0: old check.
static bool revive_combat_on(void) {
    static int on = -1;
    if (on < 0) on = look_on("SAVAGEWIND_COOP_REVIVE_COMBAT");
    return on;
}
// (2026-11-30, DOWNED_ANIM) Clean grounded collapse (Dead + FaceDead without 350 ms Fall/Damage hang, re-asserted if
// AS drifts) and stand-up animation (DamageLStand + FaceDamageLStand -> CoopStandup on partner) on revive.
// SAVAGEWIND_COOP_DOWNED_ANIM=0: off (old 350 ms Dead fallback + instant Wait pop on revive).
static bool downed_anim_on(void) {
    static int on = -1;
    return env_on("SAVAGEWIND_COOP_DOWNED_ANIM", &on);
}
static bool dn_unrevivable_as(const char *as) {
    if (!revive_combat_on()) return !starts(as, "Dead");
    return strstr(as, "SwimDead") || strstr(as, "MasterSword") || strstr(as, "Lava") || strstr(as, "Magma") ||
           strstr(as, "Abyss") || strstr(as, "Bottomless");
}
static int respawn_mode(void) {
    if (dn.dev_respawn >= 0 && dn.dev_respawn < COOP_RESPAWN_MODES)
        g_settings.coop_respawn = dn.dev_respawn, dn.dev_respawn = -1;
    coop_net_set_respawn(g_settings.coop_respawn);
    if (!coop_net_on()) return COOP_RESPAWN_PARTNER;
    int m = coop_net_respawn();
    return m >= 0 && m < COOP_RESPAWN_MODES ? m : COOP_RESPAWN_PARTNER;
}
static int downed_mode(void) {
    if (dn.dev_mode >= 0 && dn.dev_mode < COOP_REVIVE_MODES) g_settings.coop_revive = dn.dev_mode, dn.dev_mode = -1;
    coop_net_set_revive(g_settings.coop_revive);  // (what we send when hosting)
    respawn_mode();  // (keep host's coop_respawn synced to guests every frame)
    if (!downed_on() || !coop_net_on()) return COOP_REVIVE_OFF;
    int m = coop_net_revive();
    return m > 0 && m < COOP_REVIVE_MODES ? m : COOP_REVIVE_OFF;
}
// (avatar.inc) while we lie downed the world stays ours: no "dead, hide the avatar" and no move to the partner
static bool downed_active(void) { return dn.phase == DN_DOWN || dn.phase == DN_UP; }
static bool downed_is_alive(void) { return dn.phase == DN_ALIVE; }
// (ragdoll.inc) our Link lies in the revive window: its Havok ragdoll (when it has one) keeps being streamed
static bool downed_is_down(void) { return dn.phase == DN_DOWN; }
static bool dn_solo_mode(int mode) { return mode == COOP_REVIVE_WINDOW_SOLO; }
// (looks.inc) seconds left to revive player pid (0: not downed)
static float downed_partner_secs(int pid) {
    if (pid < 0 || pid >= COOP_MAX_PLAYERS || !dn.other[pid].on) return 0.0f;
    uint64_t now = plat_now_ns();
    if (now >= dn.other[pid].until_ns) return 0.0f;
    return (float)(dn.other[pid].until_ns - now) / 1000000000.0f;
}
static int downed_tag_secs(int pid) {
    float s = downed_partner_secs(pid);
    return s > 0.0f ? (int)ceilf(s) : 0;
}
static bool downed_partner_near(int pid) {
    return pid >= 0 && pid < COOP_MAX_PLAYERS && dn.other[pid].on && dn.other[pid].near;
}
// (108) partner pid is down (and we know since when): avatar.inc holds its lying pose after the first 0.85 s
static bool downed_partner_down_ns(int pid, uint64_t *since) {
    if (pid < 0 || pid >= COOP_MAX_PLAYERS || !dn.other[pid].on || !dn.other[pid].on_ns) return false;
    if (since) *since = dn.other[pid].on_ns;
    return true;
}
static float downed_partner_progress(int pid) {
    if (pid < 0 || pid >= COOP_MAX_PLAYERS || !dn.other[pid].on || !dn.other[pid].hold_ns) return 0.0f;
    uint64_t now = plat_now_ns();
    if (now <= dn.other[pid].hold_ns) return 0.0f;
    float p = (float)(now - dn.other[pid].hold_ns) / (float)REVIVE_HOLD_NS;
    return p > 1.0f ? 1.0f : p;
}
static float downed_self_secs(void) {
    if (dn.phase != DN_DOWN) return 0.0f;
    uint64_t now = plat_now_ns(), end = dn.down_ns + (uint64_t)DOWNED_SECONDS * 1000000000ull;
    if (now >= end) return 0.0f;
    return (float)(end - now) / 1000000000.0f;
}

static uint64_t dn_pa(void) {
    uint64_t pi = player_info_ptr();
    uint64_t pa = pi ? LD64(pi + 0x60) : 0;
    return in_guest(pa) ? pa : 0;
}
static uint64_t dn_mgr(void) {
    uint64_t mgr = g_site.event_mgr ? LD64(g_site.event_mgr) : 0;
    return in_guest(mgr) ? mgr : 0;
}
static const char *dn_ev(uint64_t mgr, uint64_t *evp) {
    uint64_t ev = mgr ? LD64(mgr + 0x1d2b8) : 0;
    if (evp) *evp = in_guest(ev) ? ev : 0;
    uint64_t nm = in_guest(ev) ? LD64(ev + 0x68) : 0;
    return in_guest(nm) ? (const char *)(uintptr_t)nm : "";
}
static uint64_t dn_call(Cpu *c, uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2) {
    Cpu saved = *c;
    c->x[0] = a0; c->x[1] = a1; c->x[2] = a2;
    guest_call(c, fn);
    uint64_t r = c->x[0];
    *c = saved;
    return r;
}
static void dn_send(uint8_t what, uint8_t target, uint8_t seconds) {
    CoopRevive e = {what, target, seconds, 0, {0}};
    uint64_t pi = player_info_ptr();
    if (pi) memcpy(e.pos, (const void *)(uintptr_t)(pi + 0x88), 12);
    for (int k = 0; k < 3; k++)
        if (!isfinite(e.pos[k]) || fabsf(e.pos[k]) > 10000.0f) e.pos[k] = 0;
    bool ok = coop_net_send_event(COOP_EV_REVIVE, &e, sizeof e);
    static const char *const k[] = {"", "downed", "up", "revive", "die"};
    LOG("[coop] downed: sent %s%s\n", k[what <= 4 ? what : 0], ok ? "" : " (no partner to send it to)");
}
// (2026-11-30, DOWNED_GROUND) A downed Link can end up frozen ~0.5 m above the ground on the final frame of the
// death clip (Nml_Die) or of a knockback pose. A Havok ragdoll (SlippingDown*, DeadRagdoll) must be left alone: its
// bones are streamed and it lies on the slope. Everything else is replaced after the fall by DamageLStand, whose
// frame 0 is Link lying flat face-down; the frame is held at 0 until the revive releases it. SAVAGEWIND_COOP_DOWNED_GROUND=0.
static bool downed_ground_on(void) {
    static int on = -1;
    return env_on("SAVAGEWIND_COOP_DOWNED_GROUND", &on);
}
static bool dn_ragdoll_as(const char *as) { return !strcmp(as, "DeadRagdoll") || starts(as, "SlippingDown"); }
static void dn_hold_lying(Cpu *c, uint64_t actor) {
    uint64_t rec = as_layer_rec(actor, 0, 0), tm = rec ? as_layer_time(c, rec) : 0;
    if (!tm) return;
    STF(tm + 4, 0.0f);
    STF(tm + 8, 0.0f);
}
// (DOWNED_STOP) Heavy lethal hits (DamageL -> Fall) leave horizontal knockback velocity on Link's physics body when
// PlayerDead holds him in DamageLStand (no ground-friction braking runs), making him slide endlessly across flat ground.
// Zero horizontal linear velocity on Link's main rigid body and pin (x, z) once landed; keep y live so mid-air deaths
// still fall onto the ground. SAVAGEWIND_COOP_DOWNED_STOP=0: off.
static bool downed_stop_on(void) {
    static int on = -1;
    return env_on("SAVAGEWIND_COOP_DOWNED_STOP", &on);
}
static uint64_t dn_player_rb(uint64_t pa) {
    uint64_t p = in_guest(pa) ? LD64(pa + 0x578) : 0;
    uint64_t q = in_guest(p) ? LD64(p + 0x80) : 0;
    uint64_t body = in_guest(q) ? LD64(q + 0x410) : 0;
    if (!in_guest(body) || LD64(body) != RIGID_BODY_VT) return 0;
    uint64_t rb = LD64(body + 0x18);
    return in_guest(rb) && LD64(rb + 0x78) == body ? rb : 0;
}
static void dn_zero_horiz_vel(Cpu *c, uint64_t pa) {
    uint64_t rb = dn_player_rb(pa);
    if (!rb) return;
    float v[3] = {0, 0, 0};
    if (!rb_get_linvel(c, rb, v)) return;
    if (v[1] > -0.05f) v[1] = 0.0f;  // keep downward fall speed only; clear upward/horizontal knockback
    v[0] = 0.0f, v[2] = 0.0f;
    rb_set_linvel(c, rb, v);
}
static void dn_clear_anchor(void) {
    dn.anchor_set = false;
    dn.have_last_y = false;
    dn.stable_y_frames = 0;
    dn.stop_logged = false;
}
static void dn_stop_slide(Cpu *c, uint64_t pa) {
    if (!downed_stop_on()) return;
    dn_zero_horiz_vel(c, pa);
    double cur[3] = {0, 0, 0};
    if (!control_cell_get(&control_cell_player_pos, cur)) return;
    if (!dn.anchor_set) {
        if (dn.have_last_y && fabs(cur[1] - dn.last_y) < 0.08) dn.stable_y_frames++;
        else dn.stable_y_frames = 0;
        dn.last_y = cur[1], dn.have_last_y = true;
        if (dn.stable_y_frames >= 2) {
            dn.anchor_x = cur[0], dn.anchor_z = cur[2], dn.anchor_set = true;
            if (!dn.stop_logged) {
                dn.stop_logged = true;
                LOG("[coop] downed: anchored lying spot at %.2f %.2f %.2f (DOWNED_STOP)\n", cur[0], cur[1], cur[2]);
            }
        }
        return;
    }
    if (fabs(cur[0] - dn.anchor_x) > 1e-3 || fabs(cur[2] - dn.anchor_z) > 1e-3) {
        double pinned[3] = {dn.anchor_x, cur[1], dn.anchor_z};
        control_cell_set(&control_cell_player_pos, pinned);
    }
}
// Squared distance from local Link `me` to a downed partner: minimum of their PlayerInfo position and their rendered
// avatar's Skl_Root bone (during Havok ragdolls, the visible body can drift metres away from PlayerInfo +0x88).
static float dn_revive_dist2(Cpu *c, const struct RemoteAv *ra, const float me[3]) {
    float dx = ra->rs.pos[0] - me[0], dy = ra->rs.pos[1] - me[1], dz = ra->rs.pos[2] - me[2];
    float best = dx * dx + dy * dy + dz * dz;
    if (ra->actor && in_guest(ra->actor)) {
        float bw[12];
        if (bone_matrix(c, ra->actor, "Skl_Root", bw) && isfinite(bw[3] + bw[7] + bw[11])) {
            float bx = bw[3] - me[0], by = bw[7] - me[1], bz = bw[11] - me[2];
            float d2 = bx * bx + by * by + bz * bz;
            if (d2 < best) best = d2;
        }
    }
    return best;
}

// The AI that holds PlayerDead (PlayerRoot): PlayerDead (owner +8 == the player, a vtable slot == its enter_) from a walk
// over the objects reachable from the player's AI controller (+0x558), then the child lists from the AI program's top.
static bool dn_is_dead_ai(uint64_t x) {
    uint64_t vp = LD64(x);
    if (!in_guest(vp) || (vp & 7)) return false;
    for (int k = 0; k < 24; k++)
        if (LD64(vp + 8 * k) == PLAYER_DEAD_ENTER) return true;
    return false;
}
static uint64_t dn_find_root(uint64_t pa) {
    static uint64_t cand[4100], par[4100];
    uint64_t ctrl = LD64(pa + 0x558), dead = 0, top = 0;
    if (!in_guest(ctrl) || !in_guest(ctrl + 0x300)) return 0;
    int n = 0;
    cand[n] = ctrl, par[n++] = 0;
    for (int i = 0; i < n && n < 4000 && !dead; i++) {
        uint64_t x = cand[i];
        if (LD64(x + 8) == pa && dn_is_dead_ai(x)) { dead = x, top = par[i]; break; }
        for (uint32_t o = 0; o < 0x100 && n < 4000; o += 8) {
            uint64_t p = LD64(x + o);
            if (!in_guest(p) || (p & 7) || !in_guest(p + 0x400)) continue;
            for (int k = 0; k < 128 && n < 4000; k++) {
                uint64_t q = k ? LD64(p + 8 * k) : p;  // (k 0: the field itself points at an object)
                if (!in_guest(q) || (q & 7) || !in_guest(q + 0x40) || LD64(q + 8) != pa) continue;
                bool dup = false;
                for (int j = 0; j < n && !dup; j++) dup = cand[j] == q;
                if (!dup) cand[n] = q, par[n++] = x;
                if (!k) break;
            }
        }
    }
    if (!dead || !top) { LOG("[coop] downed: PlayerDead not found (%d objects looked at)\n", n); return 0; }
    int qn = 0;
    cand[qn++] = top;
    for (int i = 0; i < qn; i++) {
        uint64_t a = cand[i], arr = LD64(a + 0x30);
        int cn = (int)LD32(a + 0x28);
        if (cn <= 0 || cn > 200 || !in_guest(arr)) continue;
        for (int k = 0; k < cn; k++) {
            uint64_t e = LD64(arr + 8 * k);
            if (e == dead) return a;
            if (in_guest(e) && in_guest(e + 0x40) && qn < 4000) cand[qn++] = e;
        }
    }
    LOG("[coop] downed: PlayerDead's parent not found (%d AI nodes)\n", qn);
    return 0;
}

// Is another player up, in our area and near enough to come and help?
static bool dn_partner_can_help(void) {
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    uint64_t pi = player_info_ptr();
    if (!pi) return false;
    const float *me = (const float *)(uintptr_t)(pi + 0x88);
    for (int i = 0; i < rav_n; i++) {
        const struct RemoteAv *ra = &rav[i];
        if (!ra->fresh || ra->pid < 0 || ra->pid >= COOP_MAX_PLAYERS || !(ra->rs.flags & COOP_FLAG_IN_WORLD) ||
            ra->rs.area != here || dn.other[ra->pid].on)
            continue;
        float dx = ra->rs.pos[0] - me[0], dy = ra->rs.pos[1] - me[1], dz = ra->rs.pos[2] - me[2];
        if (dx * dx + dy * dy + dz * dz < DOWNED_HELP_M * DOWNED_HELP_M) return true;
    }
    return false;
}

static void dn_hold(Cpu *c, uint64_t mgr) {
    uint64_t ev = 0;
    const char *evn = dn_ev(mgr, &ev);
    if (ev && !strcmp(evn, "Demo006_0")) dn_call(c, A_EV_ABORT, ev, 0, 0);
    if (LD32(mgr + 0xe0)) dn_call(c, A_EV_CLEAR_REQUESTS, mgr, 0, 0);
    ST8(mgr + 0x1d12b, 1);
}
static void dn_game_over(Cpu *c, uint64_t pa, uint64_t mgr, const char *why) {
    dn_clear_anchor();
    ST8(mgr + 0x1d12b, 0);
    dn_call(c, A_REQ_GAMEOVER, pa, 0, 0);
    dn.phase = DN_DEAD;
    revive_died(plat_now_ns());  // arm post-reload teleport back to partner (resets since_ns)
    LOG("[coop] downed: Game Over (%s)\n", why);
}
static void dn_stand_up(Cpu *c, uint64_t pa, uint64_t mgr) {
    dn_clear_anchor();
    if (downed_stop_on()) dn_zero_horiz_vel(c, pa);
    uint64_t root = dn_find_root(pa);
    if (!root) {
        dn_send(dn_solo_mode(downed_mode()) ? COOP_REVIVE_EV_UP : COOP_REVIVE_EV_DIE, 0, 0);
        dn_game_over(c, pa, mgr, "could not get Link up");
        return;
    }
    dn_call(c, A_SET_LIFE, player_info_ptr(), REVIVE_LIFE, 0);
    dn_call(c, A_HUD_HEARTS_FX, 0, 0, 0);
    uint64_t now = plat_now_ns();
    if (downed_anim_on()) {
        // Play DamageLStand while still in PlayerDead so PlayerWait does not overwrite slot 0 on frame 1;
        // switch PlayerRoot to Wait once the stand-up clip finishes (~0.85 s).
        play_anim(c, pa, "DamageLStand", 0);
        play_anim(c, pa, "FaceDamageLStand", 3);
        dn.standup_until_ns = now + 850000000ull;
        dn.standup_pending = true;
        dn.standup_logged = false;
    } else {
        dn_call(c, A_ROOT_CHANGE_CHILD, root, STR_WAIT_JP, 0);
        dn.standup_until_ns = 0;
        dn.standup_pending = false;
    }
    dn.phase = DN_UP, dn.up_until_ns = now + STANDUP_GUARD_NS;
    revive.pending = false;  // (avatar.inc: no move to the partner, we never reloaded)
    dn_send(COOP_REVIVE_EV_UP, 0, 0);
    LOG("[coop] downed: revived, life %d%s\n", (int)LD32(pa + 0x848),
        downed_anim_on() ? " (playing DamageLStand)" : "");
}

// (gate.inc world_event_from) COOP_EV_REVIVE from player `origin`
static void downed_ev(const uint8_t *data, int len, int origin) {
    if (len != (int)sizeof(CoopRevive) || origin < 0 || origin >= COOP_MAX_PLAYERS) return;
    CoopRevive e;
    memcpy(&e, data, sizeof e);
    if (!coop_revive_ok(&e)) { LOG("[coop] downed: a bad revive event dropped\n"); return; }
    uint64_t now = plat_now_ns();
    if (e.what == COOP_REVIVE_EV_DOWNED) {
        dn.other[origin].on = true, dn.other[origin].near = false;
        dn.other[origin].until_ns = now + e.seconds * 1000000000ull, dn.other[origin].hold_ns = 0;
        dn.other[origin].on_ns = now, dn.other[origin].revive_sent_ns = 0, dn.other[origin].up_ns = 0;
        LOG("[coop] downed: player %d is down at %.1f %.1f %.1f (%d s to revive them: stand next to them, hold A)\n",
            origin, e.pos[0], e.pos[1], e.pos[2], e.seconds);
    } else if (e.what == COOP_REVIVE_EV_UP) {
        dn.other[origin].on = false, dn.other[origin].near = false, dn.other[origin].hold_ns = 0;
        dn.other[origin].revive_sent_ns = 0, dn.other[origin].up_ns = now;
        LOG("[coop] downed: player %d is up again\n", origin);
    } else if (e.what == COOP_REVIVE_EV_REVIVE) {
        if (e.target != coop_net_my_id()) return;
        LOG("[coop] downed: player %d revives us%s\n", origin, dn.phase == DN_DOWN ? "" : " (we are not down: ignored)");
        if (dn.phase == DN_DOWN) dn.revived = true;
    } else if (e.what == COOP_REVIVE_EV_DIE) {
        // Direct DIE (without a prior DOWNED) is sent by COOP_REVIVE_SHARED, unrevivable deaths (pit/lava/drown),
        // and when the last standing partner dies while we are already downed. Only reject as stale when we are
        // already dead/reloading, or when this partner just sent UP (reloaded/revived) and has not gone down again.
        bool stale_up = !dn.other[origin].on && dn.other[origin].up_ns && now - dn.other[origin].up_ns < DIE_STALE_UP_NS;
        if (dn.phase == DN_DEAD || stale_up) {
            LOG("[coop] downed: player %d's die is stale (%s): ignored\n", origin,
                dn.phase == DN_DEAD ? "already dead here" : "just came back up");
            return;
        }
        dn.other[origin].on = false, dn.other[origin].near = false, dn.other[origin].hold_ns = 0;
        dn.other[origin].revive_sent_ns = 0;
        int m = downed_mode();
        if (m == COOP_REVIVE_OFF || dn_solo_mode(m)) {
            LOG("[coop] downed: player %d died (no shared death here)\n", origin);
            return;
        }
        LOG("[coop] downed: player %d died: we die too\n", origin);
        dn.die_pending_ns = now + 20000000000ull;
    }
}

// Game thread, every frame
static void downed_frame(Cpu *c) {
    uint64_t now = plat_now_ns(), pa = dn_pa(), mgr = dn_mgr();
    int mode = downed_mode();
    for (int p = 0; p < COOP_MAX_PLAYERS; p++) {  // (a DOWNED whose time ran out long ago: forgotten)
        if (dn.other[p].on && now > dn.other[p].until_ns + 10000000000ull)
            dn.other[p].on = false, dn.other[p].near = false, dn.other[p].hold_ns = 0, dn.other[p].revive_sent_ns = 0;
        if (dn.phase != DN_ALIVE) dn.other[p].near = false, dn.other[p].hold_ns = 0;
    }
    if (!pa || !mgr) return;
    int life = (int)LD32(pa + 0x848);
    char as[64];
    as_name_slot(c, pa, 0, as, sizeof as);
    bool dead = life <= 0 && (strstr(as, "Dead") || starts(as, "Die") || !strcmp(dn_ev(mgr, NULL), "Demo006_0"));
    bool pit = !strcmp(dn_ev(mgr, NULL), "Demo048_0");  // (108) a shrine's bottomless pit: no body to revive
    {  // (2026-12-01, Reddit report: a Game Over whose Continue could not be pressed) diagnostic only: the Game Over
       // screen (Demo006) has been up a long time: log the co-op death state once a minute so a player's log shows it
        static uint64_t go_since_ns, go_logged_ns;
        if (!strncmp(dn_ev(mgr, NULL), "Demo006_", 8)) {
            if (!go_since_ns) go_since_ns = now, go_logged_ns = now;
            if (now - go_since_ns > 60000000000ull && now - go_logged_ns >= 60000000000ull) {
                go_logged_ns = now;
                LOG("[coop] gameover: screen up %d s, life %d, mgr+0x1d12b=%d, dn.phase=%d, revive.pending=%d, mode %d, event %s\n",
                    (int)((now - go_since_ns) / 1000000000ull), life, (int)LD8(mgr + 0x1d12b), (int)dn.phase, (int)revive.pending,
                    mode, dn_ev(mgr, NULL));
            }
        } else
            go_since_ns = 0;
    }
    switch (dn.phase) {
    case DN_ALIVE:
        if (!dead) {
            dn.forced = false;
            // a partner's death takes us with it (shared fate / their window ran out), once we can die
            if (dn.die_pending_ns && now > dn.die_pending_ns) dn.die_pending_ns = 0;
            if (dn.die_pending_ns && life > 0 && local_in_world() && !framepace_in_event()) {
                dn.die_pending_ns = 0, dn.forced = true;
                dn_call(c, A_SET_LIFE, player_info_ptr(), 0, 0);
                LOG("[coop] downed: our Link dies with the other player (life %d -> %d)\n", life, (int)LD32(pa + 0x848));
                break;
            }
            // revive a downed partner: next to the body, A held
            uint64_t pi = player_info_ptr();
            const float *me = (const float *)(uintptr_t)(pi + 0x88);
            bool a = (input_buttons_now() & 1ull) && local_in_world() && !framepace_in_event() && life > 0;
            for (int p = 0; p < COOP_MAX_PLAYERS; p++) dn.other[p].near = false;
            for (int i = 0; i < rav_n; i++) {
                const struct RemoteAv *ra = &rav[i];
                int p = ra->pid;
                if (p < 0 || p >= COOP_MAX_PLAYERS || !dn.other[p].on) continue;
                float reach = dn.other[p].hold_ns ? REVIVE_HOLD_REACH_M : REVIVE_REACH_M;
                float d2 = dn_revive_dist2(c, ra, me);
                bool cooling = dn.other[p].revive_sent_ns && now - dn.other[p].revive_sent_ns < REVIVE_RETRY_NS;
                bool near = ra->fresh && d2 < reach * reach;
                dn.other[p].near = near && !cooling && now <= dn.other[p].until_ns;
                if (!near || !a || cooling || now > dn.other[p].until_ns) { dn.other[p].hold_ns = 0; continue; }
                if (!dn.other[p].hold_ns) dn.other[p].hold_ns = now, LOG("[coop] downed: reviving player %d (hold A)\n", p);
                if (now - dn.other[p].hold_ns >= REVIVE_HOLD_NS) {
                    dn_send(COOP_REVIVE_EV_REVIVE, (uint8_t)p, 0);
                    dn.other[p].revive_sent_ns = now;
                    dn.other[p].near = false, dn.other[p].hold_ns = 0;
                }
            }
            break;
        }
        // our Link just died
        dn.die_pending_ns = 0;
        if (dn.forced || mode == COOP_REVIVE_OFF) {
            if (dn.forced) LOG("[coop] downed: our Link died with the other player\n");
            dn.phase = DN_DEAD;
            revive_died(now);
        } else if (mode == COOP_REVIVE_SHARED) {
            dn_send(COOP_REVIVE_EV_DIE, 0, 0);
            dn.phase = DN_DEAD;
            revive_died(now);
        } else if (pit || dn_unrevivable_as(as)) {  // (drowned, lava, abyss/pit, Master Sword: no body to revive)
            if (pit) LOG("[coop] downed: fell into the abyss (Demo048_0): can't be revived\n");
            if (dn_solo_mode(mode)) {
                LOG("[coop] downed: died (AS %s): can't be revived, solo Game Over\n", as);
            } else {
                LOG("[coop] downed: died (AS %s): can't be revived, everyone dies\n", as);
                dn_send(COOP_REVIVE_EV_DIE, 0, 0);
            }
            dn.phase = DN_DEAD;
            revive_died(now);
        } else if (!dn_partner_can_help()) {
            if (dn_solo_mode(mode)) {
                LOG("[coop] downed: died with no partner near to help, solo Game Over\n");
            } else {
                LOG("[coop] downed: died with no partner near to help, everyone dies\n");
                dn_send(COOP_REVIVE_EV_DIE, 0, 0);
            }
            dn.phase = DN_DEAD;
            revive_died(now);
        } else {
            dn_hold(c, mgr);
            dn_clear_anchor();
            dn.phase = DN_DOWN, dn.down_ns = now, dn.alone_ns = 0, dn.revived = false, dn.fall_played = false;
            dn.dead_anim_ns = 0;
            if (downed_ground_on()) {
                // (a Havok ragdoll is left alone; an upright death or hit pose gets the game's fall animation)
                if (!dn_ragdoll_as(as) && !strstr(as, "Damage") && !starts(as, "Dead") && !starts(as, "Die")) {
                    play_anim(c, pa, "LandDamage", 0);
                    play_anim(c, pa, "FaceDead", 3);
                    dn.dead_anim_ns = now;
                    LOG("[coop] downed: playing LandDamage so Link falls (was AS %s)\n", as);
                }
            } else if (downed_anim_on() && !strstr(as, "Dead") && !starts(as, "Die") && !strstr(as, "Damage")) {
                play_anim(c, pa, "Dead", 0);
                play_anim(c, pa, "FaceDead", 3);
                dn.fall_played = true, dn.dead_anim_ns = now;
                LOG("[coop] downed: playing Dead immediately so Link collapses (was AS %s)\n", as);
            }
            dn_send(COOP_REVIVE_EV_DOWNED, 0, DOWNED_SECONDS);
            LOG("[coop] downed: our Link is down (AS %s, mode %d): %d s for a partner to revive us\n", as, mode, DOWNED_SECONDS);
        }
        break;
    case DN_DOWN:
        if (life > 0) {  // (108) a manual System > Load restored Link while we were down: no late Game Over
            dn_clear_anchor();
            ST8(mgr + 0x1d12b, 0);
            dn.phase = DN_ALIVE, dn.standup_pending = false, dn.revived = false, dn.die_pending_ns = 0;
            dn_send(COOP_REVIVE_EV_UP, 0, 0);
            LOG("[coop] downed: life %d again while downed (reloaded?): up\n", life);
            break;
        }
        dn_hold(c, mgr);
        if (downed_ground_on()) {
            // ragdoll deaths (SlippingDown*, DeadRagdoll) keep their Havok pose; every other one lies flat
            if (!dn_ragdoll_as(as) && now - dn.down_ns >= 950000000ull) {
                if (strcmp(as, "DamageLStand")) {
                    play_anim(c, pa, "DamageLStand", 0);
                    play_anim(c, pa, "FaceDead", 3);
                    LOG("[coop] downed: lying pose on the ground (was AS %s)\n", as);
                }
                dn_hold_lying(c, pa);
                dn_stop_slide(c, pa);
            }
        } else if (downed_anim_on()) {
            bool is_dead_as = strstr(as, "Dead") != NULL || starts(as, "Die");
            uint64_t wait_ns = dn.fall_played ? 500000000ull : 120000000ull;
            if (!is_dead_as && now - dn.down_ns >= wait_ns && (!dn.dead_anim_ns || now - dn.dead_anim_ns >= 500000000ull)) {
                play_anim(c, pa, "Dead", 0);
                play_anim(c, pa, "FaceDead", 3);
                dn.fall_played = true, dn.dead_anim_ns = now;
                LOG("[coop] downed: playing Dead so Link stays collapsed (was AS %s)\n", as);
            }
        } else if (revive_combat_on() && !dn.fall_played && now - dn.down_ns > 350000000ull) {
            dn.fall_played = true;
            if (!strstr(as, "Dead")) {
                play_anim(c, pa, "Dead", 0);
                LOG("[coop] downed: playing Dead so Link collapses (was AS %s)\n", as);
            }
        }
        if (dn.revived) { dn.revived = false, dn_stand_up(c, pa, mgr); break; }
        if (dn.die_pending_ns) {
            dn.die_pending_ns = 0;
            dn_game_over(c, pa, mgr, "the other player died");
            break;
        }
        if (now - dn.down_ns > DOWNED_SECONDS * 1000000000ull) {
            if (dn_solo_mode(mode)) {
                dn_send(COOP_REVIVE_EV_UP, 0, 0);
                dn_game_over(c, pa, mgr, "nobody revived us in time (solo)");
            } else {
                dn_send(COOP_REVIVE_EV_DIE, 0, 0);
                dn_game_over(c, pa, mgr, "nobody revived us in time");
            }
            break;
        }
        if (dn_partner_can_help()) dn.alone_ns = 0;
        else if (!dn.alone_ns) dn.alone_ns = now;
        else if (now - dn.alone_ns > DOWNED_ALONE_NS) {
            if (dn_solo_mode(mode)) {
                dn_send(COOP_REVIVE_EV_UP, 0, 0);
                dn_game_over(c, pa, mgr, "no partner left to revive us (solo)");
            } else {
                dn_send(COOP_REVIVE_EV_DIE, 0, 0);
                dn_game_over(c, pa, mgr, "no partner left to revive us");
            }
        }
        break;
    case DN_UP:
        if (dn.standup_pending) {
            if (!dn.standup_logged && now >= dn.standup_until_ns - 700000000ull) {
                dn.standup_logged = true;
                LOG("[coop] downed: stand-up AS after 150 ms: %s\n", as[0] ? as : "-");
            }
            if (now >= dn.standup_until_ns) {
                dn.standup_pending = false;
                uint64_t root = dn_find_root(pa);
                if (root) dn_call(c, A_ROOT_CHANGE_CHILD, root, STR_WAIT_JP, 0);
                LOG("[coop] downed: stand-up finished, switched to Wait (root %s)\n", root ? "ok" : "missing");
            }
        }
        if (now < dn.up_until_ns) {  // (a Game Over asked for late: refused)
            if (LD32(mgr + 0xe0)) dn_call(c, A_EV_CLEAR_REQUESTS, mgr, 0, 0), LOG("[coop] downed: a late event request cleared\n");
            ST8(mgr + 0x1d12b, 1);
        } else {
            ST8(mgr + 0x1d12b, 0);
            dn.phase = DN_ALIVE;
            LOG("[coop] downed: back to normal (life %d, AS %s)\n", life, as);
        }
        break;
    case DN_DEAD:
        if (life > 0 && !dead) {
            ST8(mgr + 0x1d12b, 0);
            dn_send(COOP_REVIVE_EV_UP, 0, 0);
            dn.phase = DN_ALIVE, dn.die_pending_ns = 0;  // (after the reload; (108) tell the partner we are alive again)
            LOG("[coop] downed: reloaded alive (life %d, AS %s)\n", life, as);
        }
        break;
    }
}

RT_ON_RESET(coop_downed_reset) {
    memset(&dn, 0, sizeof dn);
    dn.dev_mode = -1, dn.dev_respawn = -1;
}
