// Included by coop.c after gate.inc (revive_pick_safe_spot, revive_ground). "Teleport to partner" (2026-12-01, co-op
// issue #21): Options > Co-op > Teleport to partner (or choosing the partner on the full map and pressing A: maptp in mapmark.inc) puts our Link beside another
// player. The menu / map / `coop tpbuddy [pid]` only queue a request; the game thread does the rest here.
//  - Overworld: the partner is in our area (MainField). The spot beside them is picked like the revive does it
//    (raycasts: ground, nothing above). Near (< TP_NEAR_M horizontally): Link's position cell is written directly
//    (what revive_frame does). Far: control_tp_request() holds Link while the ground around the target loads
//    (runtime/control_tp.c; control.c ticks it for co-op through control_tp_busy()), then a second look at the spot
//    once the ground is there (the first one could not raycast an unloaded map).
//  - Another stage (a shrine, a Divine Beast...): see TPSTAGE below.
// Refused with a short on-screen reason: partner unknown / loading / in another area / not on the ground / within
// TP_MIN_M, we are in an event, a loading screen, downed, riding, or the cooldown (10 s) runs.
// SAVAGEWIND_COOP_TPBUDDY=0 turns the whole feature off; the setting is Options > Co-op > "Teleport to partner".
#include "coop_tpbuddy.h"
#include "control.h"
#include "control_cells.h"

#define TP_MIN_M       10.0f
#define TP_COOLDOWN_NS 10000000000ull
#define TP_NOTICE_NS   5000000000ull
#define TP_FAR_TIMEOUT_NS 150000000000ull

static int tp_req_pending, tp_req_pid = -1;   // menu / dev thread -> game thread
static int tp_notice;
static uint64_t tp_notice_until, tp_cool_until;
static int tp_stage;                          // TP_ST_*
enum { TP_ST_IDLE, TP_ST_FAR, TP_ST_SETTLE, TP_ST_STAGE, TP_ST_LETGO };
static struct { int pid; uint64_t t0, settle_at; bool need_second; float from[3]; float dist; } tp;

static bool tpbuddy_env_on(void) {
    static int on = -1;
    return sw_on_c(TPBUDDY, &on);
}
bool coop_tpbuddy_enabled(void) { return tpbuddy_env_on() && g_settings.coop_tpbuddy && code_matches(); }
static float tp_near_m(void) {
    static float v = -1;
    if (v < 0) {
        const char *e = sw_text(TPBUDDY_NEAR);  // (dev: where the direct write stops, to measure it)
        v = e && atof(e) > 0 ? (float)atof(e) : 300.0f;
    }
    return v;
}
static void tp_set_notice(int st) {
    __atomic_store_n(&tp_notice_until, plat_now_ns() + TP_NOTICE_NS, __ATOMIC_RELAXED);
    __atomic_store_n(&tp_notice, st, __ATOMIC_RELEASE);
}
int coop_tpbuddy_status(bool recent_only) {
    int st = __atomic_load_n(&tp_notice, __ATOMIC_ACQUIRE);
    if (recent_only && st != TP_QUEUED && st != TP_GOING &&
        plat_now_ns() >= __atomic_load_n(&tp_notice_until, __ATOMIC_RELAXED)) return TP_IDLE;
    return st;
}
bool coop_tpbuddy_can_request(void) {
    return coop_tpbuddy_enabled() && coop_net_on() && !__atomic_load_n(&tp_req_pending, __ATOMIC_ACQUIRE) &&
           __atomic_load_n(&tp_stage, __ATOMIC_ACQUIRE) == TP_ST_IDLE;
}
bool coop_tpbuddy_request(int pid) {
    if (!coop_tpbuddy_can_request()) return false;
    __atomic_store_n(&tp_req_pid, pid, __ATOMIC_RELAXED);
    __atomic_store_n(&tp_req_pending, 1, __ATOMIC_RELEASE);
    tp_set_notice(TP_QUEUED);
    return true;
}

// Which player to go to: `want` (>= 0) or the nearest valid one. *why: what stopped it when none is valid.
static CoopState tp_other_rs;  // (set by tp_pick) the nearest fresh in-world player in ANOTHER area; tp_other_pid -1: none
static int tp_other_pid = -1;
static int tp_pick(int want, CoopState *out, int *why) {
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
    int best = -1, reason = TP_NO_PARTNER;
    float bd = 1e30f;
    tp_other_pid = -1;
    for (int pid = 0; pid < COOP_MAX_PLAYERS; pid++) {
        if (pid == coop_net_my_id() || (want >= 0 && pid != want)) continue;
        CoopState rs;
        double age = 99;
        coop_net_view(pid);
        bool have = coop_net_get_remote(&rs, &age) && age < 2.0;
        coop_net_view(-1);
        if (!have) continue;
        int r = !(rs.flags & COOP_FLAG_IN_WORLD) ? TP_LOADING : rs.area != here ? TP_ELSEWHERE :
                !revive_ground(&rs) ? TP_NOT_GROUND : 0;
        if (r == TP_ELSEWHERE && tp_other_pid < 0) tp_other_pid = pid, tp_other_rs = rs;
        if (r) {
            if (reason == TP_NO_PARTNER || r > reason) reason = r;
            continue;
        }
        float dx = rs.pos[0] - me[0], dy = rs.pos[1] - me[1], dz = rs.pos[2] - me[2], d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < bd) bd = d2, best = pid, *out = rs;
    }
    *why = best >= 0 ? 0 : reason;
    return best;
}

// Our own anim: ground, swimming, climbing, falling, gliding are fine to leave; riding, events and the like are not.
static bool tp_local_anim_ok(void) {
    int a = local_anim_now;
    return revive_ground_anim(a) || a == COOP_ANIM_FALL || a == COOP_ANIM_GLIDE || a == COOP_ANIM_JUMP ||
           (a >= COOP_ANIM_SWIM_WAIT && a <= COOP_ANIM_CLIMB) || a == COOP_ANIM_CLIMB_DOWN ||
           a == COOP_ANIM_CLIMB_LEFT || a == COOP_ANIM_CLIMB_RIGHT || (a >= COOP_ANIM_LADDER_WAIT && a <= COOP_ANIM_LADDER_DOWN);
}
// (Salon, 2026-12-24, LETGO) On a wall or a ladder the game puts Link back on it every frame: the short jump said
// "arrived" and nothing moved. So Link lets go first (B, the game's own way), then jumps.
static bool tp_holding_on(void) {
    int a = local_anim_now;
    return a == COOP_ANIM_CLIMB_WAIT || a == COOP_ANIM_CLIMB || a == COOP_ANIM_CLIMB_DOWN || a == COOP_ANIM_CLIMB_LEFT ||
           a == COOP_ANIM_CLIMB_RIGHT || (a >= COOP_ANIM_LADDER_WAIT && a <= COOP_ANIM_LADDER_DOWN);
}
static struct { int want, taps; bool chained; uint64_t next; } tp_letgo;

static bool tp_poke(const float to[3]) {
    uint64_t pa = control_cell_addr(&control_cell_player_pos);
    bool ok = pa && control_mem_poke(pa, (void *)to, 12);
    double y = to[1];  // (the fall's damage is the drop from the highest point: start it here)
    control_cell_set(&control_cell_player_fall_top, &y);
    control_cell_set(&control_cell_player_fall_top2, &y);
    return ok;
}

// ---- (Salon, 2026-12-23) Safety guards for partner teleports:
// 1. A swimmer who jumps onto dry land keeps the water body for a few frames and drops through the ground.
static struct { uint64_t until, look; float to[3]; int n, tries; bool there; } tp_keep;
static void tp_keep_start(const float to[3], uint64_t now) {
    memcpy(tp_keep.to, to, sizeof tp_keep.to);
    tp_keep.until = now + 3000000000ull, tp_keep.n = 0;
    tp_keep.look = now + 150000000ull, tp_keep.tries = 0, tp_keep.there = false;
}
static void tp_keep_frame(uint64_t now) {
    uint64_t pi = tp_keep.until ? player_info_ptr() : 0;
    if (!pi) return;
    if (now > tp_keep.until || tp_keep.n >= 12) { tp_keep.until = 0; return; }
    const float *me = (const float *)(uintptr_t)(pi + 0x88);
    float dx = me[0] - tp_keep.to[0], dz = me[2] - tp_keep.to[2];
    if (!tp_keep.there && now >= tp_keep.look) {
        if (dx * dx + dz * dz <= 9.0f) tp_keep.there = true;
        else if (tp_keep.tries < 6) {
            tp_keep.tries++, tp_keep.look = now + 150000000ull;
            bool ok = tp_poke(tp_keep.to);
            LOG("[coop] tpbuddy: still %.0f m from the spot (anim %d): moved again%s\n", sqrtf(dx * dx + dz * dz), local_anim_now, ok ? "" : " (refused)");
            return;
        } else tp_keep.there = true;
    }
    if (dx * dx + dz * dz > 9.0f || me[1] > tp_keep.to[1] - 1.5f) return;
    float to[3] = {tp_keep.to[0], tp_keep.to[1] + 0.3f, tp_keep.to[2]};
    bool ok = tp_poke(to);
    tp_keep.n++;
    LOG("[coop] tpbuddy: sank %.1f m below the spot (anim %d): put back%s\n", tp_keep.to[1] - me[1], local_anim_now, ok ? "" : " (refused)");
}
// 2. Eventide Island trial holds Link's gear; jumping away would leave Link empty-handed.
static bool tp_in_trial(void) { return gdt_get_bool("NakedIsland_OnceRetire") == 1 && gdt_get_bool("NakedIsland_Finish") != 1; }
// 3. Final boss fight: jumping out of the Sanctum leaves boss-room state behind.
static bool tp_in_last_fight(void) { return gdt_get_bool("FirstInHyruleCastleBossRoom") == 1; }

// The spot beside the partner: the revive's raycast pick, else (ground not loaded here yet) behind them, a little up.
static bool tp_spot(Cpu *c, const CoopState *rs, float to[3]) {
    if (revive_pick_safe_spot(c, rs->pos, rs->yaw, to)) return true;
    float yaw = rs->yaw * 3.14159265f / 180.0f;
    to[0] = rs->pos[0] - 1.5f * sinf(yaw), to[1] = rs->pos[1] + 1.0f, to[2] = rs->pos[2] - 1.5f * cosf(yaw);
    return false;
}

// ---- TPCOVER (2026-12-02, user report, paraphrased: make the teleport in one hop, the way it is now is too weird): a far jump goes
// through the travel place nearest the partner (TPWARP below) and then a short jump. From the travel's loading screen
// until Link stands beside the partner the screen stays dark (menu.mm draws it, with a line of text), so the player
// sees one trip: Link leaves, a loading screen, Link is there. SAVAGEWIND_COOP_TPCOVER=0: the two hops are seen.
#define TP_COVER_IN_NS   250000000ull
#define TP_COVER_OUT_NS  600000000ull
#define TP_COVER_HOLD_NS 400000000ull     // (dark a moment after the arrival: the ground and the camera settle)
#define TP_COVER_MAX_NS  45000000000ull   // (never dark longer than this, whatever happens)
static uint64_t tp_cover_from, tp_cover_end;  // (game thread writes, render thread reads; 0: none)
static void tp_cover_start(uint64_t now) {
    static int on = -1;
    if (!sw_on_c(TPCOVER, &on) || __atomic_load_n(&tp_cover_from, __ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&tp_cover_end, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&tp_cover_from, now, __ATOMIC_RELEASE);
    LOG("[coop] tpbuddy: screen dark until the arrival\n");
}
static void tp_cover_stop(uint64_t now) {
    if (__atomic_load_n(&tp_cover_from, __ATOMIC_ACQUIRE) && !__atomic_load_n(&tp_cover_end, __ATOMIC_ACQUIRE))
        __atomic_store_n(&tp_cover_end, now + TP_COVER_HOLD_NS, __ATOMIC_RELEASE);
}
// 0..1: how dark the screen is now (render thread)
float coop_tpbuddy_cover(void) {
    uint64_t from = __atomic_load_n(&tp_cover_from, __ATOMIC_ACQUIRE), end = __atomic_load_n(&tp_cover_end, __ATOMIC_ACQUIRE);
    if (!from) return 0;
    uint64_t now = plat_now_ns();
    if (now < from) return 0;
    if (!end && now - from > TP_COVER_MAX_NS) end = from + TP_COVER_MAX_NS;
    float a = now - from >= TP_COVER_IN_NS ? 1.0f : (float)(now - from) / TP_COVER_IN_NS;
    if (end && now >= end) {
        if (now - end >= TP_COVER_OUT_NS) {
            __atomic_store_n(&tp_cover_from, 0, __ATOMIC_RELEASE);
            return 0;
        }
        float b = 1.0f - (float)(now - end) / TP_COVER_OUT_NS;
        if (b < a) a = b;
    }
    return a;
}

static void tp_finish(int status, const char *what) {
    tp_cover_stop(plat_now_ns());
    tp_stage = TP_ST_IDLE;
    __atomic_store_n(&tp_stage, TP_ST_IDLE, __ATOMIC_RELEASE);
    tp_cool_until = plat_now_ns() + (status == TP_DONE ? TP_COOLDOWN_NS : 2000000000ull);
    tp_set_notice(status);
    LOG("[coop] tpbuddy: %s\n", what);
}


// ---- level 2 (SAVAGEWIND_COOP_TPSTAGE=1; off by default): the partner is in another stage.
// The game's own warp event (Demo005_0, `0x7000e81a30(mapName, posName, actor)`, the one its map travel and the Divine
// Beast escapes use) takes us to a named start position: a shrine / Divine Beast has "Entrance_1" (map data
// Map/CDungeon/Static.smubin, Map/MainFieldDungeon/Static.smubin); a shrine's way out is the overworld's
// "StartPos_CDungeonNNN" in the section of the partner. Leaving a stage ends with the normal overworld jump.
#define A_WARP_EVENT 0x7000e81a30ull
static bool tpstage_on(void) {
    const char *e = sw_text(TPSTAGE);
    return e && !strcmp(e, "1");
}
static struct { uint32_t crc; char name[48]; } tp_areas[160];
static int tp_areas_n;
static void tp_areas_init(void) {
    if (tp_areas_n) return;
    char t[48];
    for (int i = 0; i < 160; i++) {
        if (i < 150) snprintf(t, sizeof t, "CDungeon/Dungeon%03d", i);
        else if (i == 150) snprintf(t, sizeof t, "MainField");
        else {
            static const char *beast[4] = {"Water", "Fire", "Wind", "Electric"};
            if (i - 151 >= 4) break;
            snprintf(t, sizeof t, "MainFieldDungeon/Remains%s", beast[i - 151]);
        }
        tp_areas[tp_areas_n].crc = (uint32_t)crc32(0, (const Bytef *)t, (uInt)strlen(t));
        snprintf(tp_areas[tp_areas_n].name, sizeof tp_areas[0].name, "%s", t);
        tp_areas_n++;
    }
}
static const char *tp_area_name(uint32_t crc) {
    tp_areas_init();
    for (int i = 0; i < tp_areas_n; i++) if (tp_areas[i].crc == crc) return tp_areas[i].name;
    return NULL;
}
static uint64_t tp_warp_mem;
static bool tp_warp(Cpu *c, const char *map, const char *pos) {
    uint64_t pi = player_info_ptr(), pa = pi ? LD64(pi + 0x60) : 0;
    if (!in_guest(pa) || strlen(map) >= 0x70 || strlen(pos) >= 0x70) return false;
    boot_mem(&tp_warp_mem, 0x100);
    if (!tp_warp_mem) return false;
    memset((void *)(uintptr_t)tp_warp_mem, 0, 0x100);
    memcpy((void *)(uintptr_t)tp_warp_mem, map, strlen(map) + 1);
    memcpy((void *)(uintptr_t)(tp_warp_mem + 0x80), pos, strlen(pos) + 1);
    Cpu saved = *c;
    c->x[0] = tp_warp_mem, c->x[1] = tp_warp_mem + 0x80, c->x[2] = pa;
    guest_call(c, A_WARP_EVENT);
    *c = saved;
    return true;
}
static struct { volatile int pending; char map[48], pos[48]; } tp_dev;  // `coop tpstage <map> <pos>` (dev probe)
// field: an overworld warp (TPWARP below); saw: its event / loading was seen; calm_at: when it ended (+ a moment)
static struct { bool on, chain, field, saw; uint32_t area; int pid; uint64_t t0, calm_at; char here[48]; } tpst;

// ---- TPWARP (2026-12-02, user's 3-player test): a far jump straight to the partner could land before the ground
// there had loaded: Link fell into the void again and again (the game's fall event Demo048_0, damage each time) until
// he was downed. Far from the partner we now use the game's own travel (the warp event above: Link vanishes, the game
// loads the place, Link appears) to the named place nearest to the partner (a shrine exit or tower; not a goddess statue: arriving there starts its talk, Demo348_1;
// overlay coop_warp_points.txt from the game's Map/MainField/Static.smubin, written by build_overlay.py; usually
// ~300 m, at most ~1 km from anywhere), then the short jump from there. SAVAGEWIND_COOP_TPWARP=0: the old way.
#define TP_WARP_MAX 200
static struct { char sec[8], pos[32]; float x, y, z; } tp_wp[TP_WARP_MAX];
static int tp_wp_n = -1;
static void tp_wp_load(void) {
    if (tp_wp_n >= 0) return;
    tp_wp_n = 0;
    const char *dir = getenv("SAVAGEWIND_ROMFS_OVERLAY");
    char path[600], line[160];
    snprintf(path, sizeof path, "%s/coop_warp_points.txt", dir ? dir : "");
    FILE *f = dir && *dir ? fopen(path, "r") : NULL;
    while (f && tp_wp_n < TP_WARP_MAX && fgets(line, sizeof line, f)) {
        char s[16], p[64];
        float x, y, z;
        if (sscanf(line, "%15s %63s %f %f %f", s, p, &x, &y, &z) != 5 || !strncmp(p, "Goddess", 7)) continue;
        if (strlen(s) != 3 || s[0] < 'A' || s[0] > 'J' || s[1] != '-' || s[2] < '1' || s[2] > '8' || strlen(p) >= 32) continue;
        if (!isfinite(x) || !isfinite(y) || !isfinite(z) || fabsf(x) > 6000 || fabsf(z) > 5000) continue;
        snprintf(tp_wp[tp_wp_n].sec, sizeof tp_wp[0].sec, "%s", s);
        snprintf(tp_wp[tp_wp_n].pos, sizeof tp_wp[0].pos, "%s", p);
        tp_wp[tp_wp_n].x = x, tp_wp[tp_wp_n].y = y, tp_wp[tp_wp_n].z = z, tp_wp_n++;
    }
    if (f) fclose(f);
    LOG("[coop] tpbuddy: %d travel places read%s\n", tp_wp_n, f ? "" : " (no coop_warp_points.txt: far jumps go straight)");
}
// The named place nearest to the partner, when going there first saves a long straight jump; -1: none.
static int tp_wp_pick(const CoopState *rs, float hd, float *dist) {
    static int on = -1;
    if (!sw_on_c(TPWARP, &on)) return -1;
    tp_wp_load();
    int best = -1;
    float bd = 1e30f;
    for (int i = 0; i < tp_wp_n; i++) {
        float dx = tp_wp[i].x - rs->pos[0], dz = tp_wp[i].z - rs->pos[2], d = sqrtf(dx * dx + dz * dz);
        if (d < bd) bd = d, best = i;
    }
    *dist = bd;
    return best >= 0 && bd < 1200.0f && bd + 200.0f < hd ? best : -1;
}
// Try the stage change; true: started (the frame function watches it).
static bool tp_stage_start(Cpu *c, uint64_t now, int pid, const CoopState *rs) {
    char here[96];
    uint32_t here_crc = local_area(here, sizeof here);
    const char *there = tp_area_name(rs->area);
    if (!tpstage_on() || !there) return false;
    char map[48], pos[48];
    bool chain = false;
    if (!strcmp(here, "MainField")) {  // into the shrine / Divine Beast the partner is in
        // (Salon, 2026-12-24) Dungeon120..135 are the expansion's: a game without it has no such map.
        int dn = !strncmp(there, "CDungeon/Dungeon", 16) ? atoi(there + 16) : 0;
        if (dn >= 120 && dn <= 135 && !(fs_aoc_present(1) && fs_aoc_present(2))) {
            LOG("[coop] tpbuddy: %s is part of the expansion, which this game does not have\n", there);
            return false;
        }
        snprintf(map, sizeof map, "%s", there), snprintf(pos, sizeof pos, "Entrance_1");
    } else if (!strcmp(there, "MainField") && !strncmp(here, "CDungeon/Dungeon", 16)) {  // out of a shrine, then to them
        int col = (int)((rs->pos[0] + 5000.0f) / 1000.0f), row = (int)((rs->pos[2] + 4000.0f) / 1000.0f) + 1;
        snprintf(map, sizeof map, "MainField/%c-%d", 'A' + (col < 0 ? 0 : col > 9 ? 9 : col), row < 1 ? 1 : row > 8 ? 8 : row);
        snprintf(pos, sizeof pos, "StartPos_CDungeon%s", here + 16);  // ("CDungeon/Dungeon" is 16 characters: "NNN" follows)
        chain = true;
    } else {
        return false;
    }
    (void)here_crc;
    if (!tp_warp(c, map, pos)) return false;
    tpst.on = true, tpst.chain = chain, tpst.field = false, tpst.saw = false, tpst.area = chain ? (uint32_t)crc32(0, (const Bytef *)"MainField", 9) : rs->area;
    tpst.pid = pid, tpst.t0 = now;
    snprintf(tpst.here, sizeof tpst.here, "%s", here);
    LOG("[coop] tpbuddy: stage change from %s: warp event %s / %s (partner %d is in %s)\n", here, map, pos, pid, there);
    return true;
}

static void tp_start(Cpu *c, int want, uint64_t now, bool chained) {
    uint64_t pi = player_info_ptr(), pa_act = pi ? LD64(pi + 0x60) : 0;
    if (!chained && now < tp_cool_until) { tp_set_notice(TP_COOLDOWN); LOG("[coop] tpbuddy: refused (cooldown)\n"); return; }
    if (!downed_is_alive() || !in_guest(pa_act) || (int)LD32(pa_act + 0x848) <= 0 || framepace_in_event() ||
        spawn_hold() || (!tp_letgo.taps && !tp_local_anim_ok())) {
        tp_set_notice(TP_BUSY);
        LOG("[coop] tpbuddy: refused (busy: event, loading, downed or riding; anim %d)\n", local_anim_now);
        return;
    }
    if (!chained && tp_in_trial()) {
        tp_set_notice(TP_TRIAL);
        LOG("[coop] tpbuddy: refused (the lost island's trial holds our gear)\n");
        return;
    }
    CoopState rs;
    int why = 0;
    int pid = tp_pick(want, &rs, &why);
    if (tp_in_last_fight()) {  // (a partner in the same room can still be joined)
        const float *me = (const float *)(uintptr_t)(pi + 0x88);
        float dx = pid < 0 ? 1e4f : rs.pos[0] - me[0], dz = pid < 0 ? 0 : rs.pos[2] - me[2];
        if (dx * dx + dz * dz > 300.0f * 300.0f) {
            tp_set_notice(TP_LASTFIGHT);
            LOG("[coop] tpbuddy: refused (the last fight: the game lets nobody travel out of it)\n");
            return;
        }
    }
    if (pid < 0 && why == TP_ELSEWHERE && tp_other_pid >= 0 && !chained && tp_stage_start(c, now, tp_other_pid, &tp_other_rs)) {
        tp_stage = TP_ST_STAGE;
        __atomic_store_n(&tp_stage, TP_ST_STAGE, __ATOMIC_RELEASE);
        tp_set_notice(TP_GOING);
        return;
    }
    if (pid < 0) {
        tp_set_notice(why);
        LOG("[coop] tpbuddy: refused (%s)\n", why == TP_LOADING ? "the partner is loading" :
            why == TP_ELSEWHERE ? "the partner is in another area" : why == TP_NOT_GROUND ? "the partner is not on the ground" :
            "no other player");
        return;
    }
    const float *me = (const float *)(uintptr_t)(pi + 0x88);
    float dx = rs.pos[0] - me[0], dz = rs.pos[2] - me[2], hd = sqrtf(dx * dx + dz * dz);
    float dy = rs.pos[1] - me[1];
    if (sqrtf(hd * hd + dy * dy) <= TP_MIN_M) {
        tp_set_notice(TP_TOO_CLOSE);
        LOG("[coop] tpbuddy: refused (already %.0f m from player %d)\n", sqrtf(hd * hd + dy * dy), pid);
        return;
    }
    if (hd < tp_near_m() && tp_holding_on() && tp_letgo.taps < 4) {
        LOG("[coop] tpbuddy: hanging on (anim %d): letting go first\n", local_anim_now);
        control_input_tap(1, 100000000ull);
        tp_letgo.want = want, tp_letgo.chained = chained, tp_letgo.taps++, tp_letgo.next = now + 700000000ull;
        tp_stage = TP_ST_LETGO;
        __atomic_store_n(&tp_stage, TP_ST_LETGO, __ATOMIC_RELEASE);
        tp_set_notice(TP_GOING);
        return;
    }
    tp_letgo.taps = 0;
    float to[3];
    bool clear = tp_spot(c, &rs, to);
    tp.pid = pid, tp.t0 = now, tp.need_second = !clear, tp.dist = hd;
    memcpy(tp.from, me, sizeof tp.from);
    if (hd < tp_near_m()) {
        bool ok = tp_poke(to);
        if (!ok) { tp_finish(TP_FAILED, "could not move Link (position cell)"); return; }
        tp_keep_start(to, now);
        LOG("[coop] tpbuddy: near jump %.0f m (dy %.1f) to player %d at %.1f %.1f %.1f (%s; we were at %.0f %.0f %.0f)\n",
            hd, dy, pid, to[0], to[1], to[2], clear ? "safe spot" : "fallback spot", me[0], me[1], me[2]);
        if (clear) { tp_finish(TP_DONE, "arrived"); return; }
        tp.settle_at = now + 700000000ull, tp_stage = TP_ST_SETTLE;
        __atomic_store_n(&tp_stage, TP_ST_SETTLE, __ATOMIC_RELEASE);
        tp_set_notice(TP_GOING);
        return;
    }
    float wd = 0;
    int wi = chained ? -1 : tp_wp_pick(&rs, hd, &wd);
    if (wi >= 0) {
        char map[48], area[96];
        snprintf(map, sizeof map, "MainField/%s", tp_wp[wi].sec);
        if (tp_warp(c, map, tp_wp[wi].pos)) {
            tpst.on = true, tpst.chain = true, tpst.field = true, tpst.saw = false, tpst.calm_at = 0;
            tpst.area = local_area(area, sizeof area), tpst.pid = pid, tpst.t0 = now;
            snprintf(tpst.here, sizeof tpst.here, "%s", area);
            LOG("[coop] tpbuddy: travel to %s / %s (%.0f m from player %d, who is %.0f m away; we were at %.0f %.0f %.0f)\n",
                map, tp_wp[wi].pos, wd, pid, hd, me[0], me[1], me[2]);
            tp_stage = TP_ST_STAGE;
            __atomic_store_n(&tp_stage, TP_ST_STAGE, __ATOMIC_RELEASE);
            tp_set_notice(TP_GOING);
            return;
        }
        LOG("[coop] tpbuddy: travel to %s / %s refused: the straight jump\n", map, tp_wp[wi].pos);
    }
    if (!control_tp_request(to[0], to[1], to[2])) { tp_finish(TP_FAILED, "the teleport helper is busy"); return; }
    LOG("[coop] tpbuddy: far jump %.0f m (dy %.1f) to player %d at %.1f %.1f %.1f (we were at %.0f %.0f %.0f)\n", hd, dy,
        pid, to[0], to[1], to[2], me[0], me[1], me[2]);
    tp_stage = TP_ST_FAR;
    __atomic_store_n(&tp_stage, TP_ST_FAR, __ATOMIC_RELEASE);
    tp_set_notice(TP_GOING);
}

static void tpbuddy_frame(Cpu *c) {
    uint64_t now = plat_now_ns();
    tp_keep_frame(now);
    if (tp_stage == TP_ST_IDLE) tp_cover_stop(now);  // (TPCOVER: a chained jump refused, or anything else that ended)
    if (tp_stage == TP_ST_LETGO) {  // (LETGO: off the wall, or 700 ms gone: again from the start)
        if (now < tp_letgo.next && (tp_holding_on() || !tp_local_anim_ok())) return;
        tp_stage = TP_ST_IDLE;
        __atomic_store_n(&tp_stage, TP_ST_IDLE, __ATOMIC_RELEASE);
        tp_start(c, tp_letgo.want, now, tp_letgo.chained);
        if (tp_stage != TP_ST_LETGO) tp_letgo.taps = 0;
        return;
    }
    if (tp_stage == TP_ST_STAGE) {  // (the warp event, the load, the new world)
        if (now - tpst.t0 > 90000000000ull) { tpst.on = false; tp_finish(TP_FAILED, "stage change timed out"); return; }
        if (tpst.field && !local_in_world()) tp_cover_start(now);  // (TPCOVER: from the travel's loading screen on)
        if (!local_in_world() || framepace_in_event() || spawn_hold()) { tpst.saw = true, tpst.calm_at = 0; return; }
        if (tpst.field) {  // (TPWARP: the overworld travel ended; a moment of plain play, then the short jump)
            if (!tpst.saw) {
                if (now - tpst.t0 < 8000000000ull) return;
                tpst.on = false;
                tp_stage = TP_ST_IDLE;
                __atomic_store_n(&tp_stage, TP_ST_IDLE, __ATOMIC_RELEASE);
                LOG("[coop] tpbuddy: the travel did not start: the straight jump instead\n");
                tp_start(c, tpst.pid, now, true);
                return;
            }
            if (!tpst.calm_at) { tpst.calm_at = now + 1000000000ull; return; }
            if (now < tpst.calm_at) return;
            tpst.on = false;
            tp_stage = TP_ST_IDLE;
            __atomic_store_n(&tp_stage, TP_ST_IDLE, __ATOMIC_RELEASE);
            const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
            LOG("[coop] tpbuddy: travel done after %.1f s, now at %.0f %.0f %.0f: the short jump to player %d\n",
                (now - tpst.t0) / 1e9, me[0], me[1], me[2], tpst.pid);
            tp_start(c, tpst.pid, now, true);
            return;
        }
        char area[96];
        uint32_t here = local_area(area, sizeof area);
        if (here == tpst.area || (strcmp(area, tpst.here) && !tpst.chain)) {
            bool chain = tpst.chain;
            tpst.on = false;
            LOG("[coop] tpbuddy: stage change done: now in %s after %.1f s\n", area, (now - tpst.t0) / 1e9);
            tp_stage = TP_ST_IDLE;
            __atomic_store_n(&tp_stage, TP_ST_IDLE, __ATOMIC_RELEASE);
            if (chain) tp_start(c, tpst.pid, now, true);   // (the overworld: now the jump to them)
            else tp_finish(TP_DONE, "arrived in the partner's stage");
            return;
        }
        if (now - tpst.t0 > 8000000000ull && !strcmp(area, tpst.here)) {  // (still where we were, nothing running)
            tpst.on = false;
            tp_finish(TP_FAILED, "the warp event did not start");
        }
        return;
    }
    if (!local_in_world()) {
        if (tp_stage != TP_ST_IDLE) tp_finish(TP_FAILED, "world unloaded during the jump");
        return;
    }
    if (tp_dev.pending) {
        tp_dev.pending = 0;
        char a0[96];
        uint32_t a0c = local_area(a0, sizeof a0);
        bool ok = tp_warp(c, tp_dev.map, tp_dev.pos);
        LOG("[coop] tpbuddy: dev warp %s / %s from %s (crc %08x): %s\n", tp_dev.map, tp_dev.pos, a0, a0c, ok ? "called" : "refused");
    }
    if (tp_stage == TP_ST_FAR) {
        char msg[200];
        int st = control_tp_status(msg, sizeof msg);
        if (st == 2) {
            tp.settle_at = now + 700000000ull;
            tp_stage = TP_ST_SETTLE;
            __atomic_store_n(&tp_stage, TP_ST_SETTLE, __ATOMIC_RELEASE);
            tp.need_second = true;
            LOG("[coop] tpbuddy: far jump arrived after %.1f s (%s)\n", (now - tp.t0) / 1e9, msg);
        } else if (st == 3 || st == 0) {
            char m[240];
            snprintf(m, sizeof m, "far jump failed (%s)", msg);
            tp_finish(TP_FAILED, m);
        } else if (now - tp.t0 > TP_FAR_TIMEOUT_NS) {
            tp_finish(TP_FAILED, "far jump timed out");
        }
        return;
    }
    if (tp_stage == TP_ST_SETTLE) {
        if (now < tp.settle_at) return;
        // the ground is loaded now: the partner may have moved on, and the first spot was a guess
        CoopState rs;
        int why = 0, pid = tp_pick(tp.pid, &rs, &why);
        if (pid < 0) { tp_finish(TP_DONE, "arrived (the partner is no longer there to refine the spot)"); return; }
        float to[3];
        bool clear = tp_spot(c, &rs, to);
        const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
        float dx = to[0] - me[0], dy = to[1] - me[1], dz = to[2] - me[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
        float pdx = rs.pos[0] - me[0], pdz = rs.pos[2] - me[2];
        if (clear && d > 0.6f && d < 12.0f) {
            bool ok = tp_poke(to);
            tp_keep_start(to, now);
            LOG("[coop] tpbuddy: refined to the safe spot %.1f %.1f %.1f (moved %.1f m)%s\n", to[0], to[1], to[2], d,
                ok ? "" : " (could not move Link)");
        }
        char m[160];
        snprintf(m, sizeof m, "done: %.1f m from player %d (ground %s)", sqrtf(pdx * pdx + pdz * pdz), pid, clear ? "found" : "not seen");
        tp_finish(TP_DONE, m);
        return;
    }
    if (rst.tp_to) {  // (RESTTP: a passed rest vote takes everyone to the sleeper, once their scene is over)
        int pid = rst.tp_to - 1;
        CoopState rs;
        int why = 0;
        if (now > rst.tp_until) {
            rst.tp_to = 0;
            LOG("[coop] rest: gave up going to the sleeper (player %d not reachable in time)\n", pid);
        } else if (tp_stage == TP_ST_IDLE && !__atomic_load_n(&tp_req_pending, __ATOMIC_ACQUIRE) && !local_paused() &&
                   !spawn_hold() && !framepace_in_event() && tp_local_anim_ok() && downed_is_alive() &&
                   (tp_pick(pid, &rs, &why) >= 0 || why == TP_ELSEWHERE)) {
            rst.tp_to = 0, tp_cool_until = 0;
            LOG("[coop] rest: going to the sleeper (player %d)%s\n", pid, why == TP_ELSEWHERE ? " in another area" : "");
            tp_start(c, pid, now, false);
            return;
        }
    }
    if (__atomic_load_n(&tp_req_pending, __ATOMIC_ACQUIRE)) {
        if (local_paused() || spawn_hold()) return;  // (the menu is open: it goes when it closes)
        int want = __atomic_load_n(&tp_req_pid, __ATOMIC_RELAXED);
        __atomic_store_n(&tp_req_pending, 0, __ATOMIC_RELEASE);
        tp_start(c, want, now, false);
    }
}
