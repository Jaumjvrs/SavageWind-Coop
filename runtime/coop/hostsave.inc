// Part of runtime/coop.c (included there, same translation unit).
// HOSTSAVE (protocol 118, 2026-12-07; GitHub #80, FairoxSama's idea): the host's option "Host saves for everyone"
// (Options > Co-op > Rules, g_settings.coop_hostsave, off by default; SAVAGEWIND_COOP_HOSTSAVE=0/1 overrides it). With
// it on, only the host saves and loads, and every guest's game follows:
//   - The host's game makes a manual save or an autosave (any way: pause menu, the game's own autosave): it sends
//     COOP_EV_HOSTSAVE {manual / auto, a fresh id} as the save starts. Each guest makes the same kind of save at once
//     (or as soon as it is back in the world, up to 60 s). Every game writes "slot -> id" for the slot its save went to
//     into coop_hostsave.txt in its save folder (next to save_0; with the save file's time, so a save made later
//     without co-op is not taken for the co-op one).
//   - The host's game loads a save (pause menu Load, Game Over Continue): it sends {load, that slot's id}; each guest
//     loads its own slot with that id (none known: its newest save). RELOADGUARD is switched on as for Demo025_2.
//   - A guest can't save or load on its own: the game flag SaveProhibition is set (only when it was 0, and only that
//     one is cleared again: the game sets it itself in places), which also stops the guest's own autosaves, so the
//     autosave slots stay in step; the pause menu's Load screen is backed out of with Cancel.
// Each player keeps their own save files; nothing is copied between PCs.
//
// The game facts (RE 2026-12-07; runtime addresses):
//   GSM (game save manager) = *0x7001e166e8: +0x3c state (0 idle; 1..3 manual save; 8..12 autosave; 5 a load reads),
//   +0x2c last saved / loaded slot. KSM (system SaveMgr) = *0x7001e3b3b8: +0x38 0 idle / 1 reading / 2 writing a
//   file, +0x148 the job's slot (= the folder number of save_0/N). Scene load sequence u32 0x7001e11da4 (0 = in the
//   world). Pause save/load screen mode u32 0x7001dac9dc (0 Save, 1 Load, 3 none; it stays after the screen closes).
//   Manual save 0x7000d4e3dc(GSM), autosave 0x7000d4e648(GSM, 0), load request 0x7000c4e2f4(slot, 1).
#include "services/save_profiles.h"
#include <time.h>
#define SV_GSM_PTR 0x7001e166e8ull
#define SV_KSM_PTR 0x7001e3b3b8ull
#define SV_FN_MANUAL_SAVE 0x7000d4e3dcull   // bool (GSM*): the pause menu's Save (picks the manual slot, state 1)
#define SV_FN_AUTOSAVE 0x7000d4e648ull      // bool (GSM*, actor* or 0): an AutoSave anchor's request (state 8)
#define SV_FN_LOAD_REQ 0x7000c4e2f4ull      // void (int slot, bool): the scene's load request (pause menu Load, game over)
#define HS_SCENE_STATE 0x7001e11da4ull
#define HS_SCREEN_MODE 0x7001dac9dcull      // the pause save/load screen: 0 Save, 1 Load, 3 none
#define HS_GSM_STATE 0x3c
#define HS_GSM_LAST_SLOT 0x2c
#define HS_GSM_SLOT 0x30                    // (the slot of the running save / load)
#define HS_KSM_BUSY 0x38
#define HS_KSM_SLOT 0x148
#define HS_SLOTS 8
#define HS_PAUSE_MENU 0x02u                 // (pause bits: the pause menu / map)
#define HS_WAIT_NS 60000000000ull           // a guest's save / load waits this long for a good moment
#define HS_FILE "coop_hostsave.txt"

// `coop sv watch 0|1 | save | auto | load <slot> [flag]` (dev, RE 2026-12-07): the watcher logs every change of the
// save managers, the pause save/load screen's globals and the scene state; the others call the game's functions.
static struct { volatile int pending, watch; int op, slot, flag; } sv_dev;
static void sv_dev_frame(Cpu *c) {
    static uint32_t last[16];
    static bool have;
    if (sv_dev.watch) {
        uint64_t g = LD64(SV_GSM_PTR), k = LD64(SV_KSM_PTR);
        uint32_t v[16] = {0};
        if (in_guest(g)) v[0] = LD32(g + 0x3c), v[1] = LD32(g + 0x30), v[2] = LD32(g + 0x2c), v[3] = LD32(g + 0x28),
                         v[4] = *(const uint16_t *)(uintptr_t)(g + 0x1b68);
        if (in_guest(k)) v[5] = LD32(k + 0x38), v[6] = LD32(k + 0x148), v[7] = LD32(k + 0x14c);
        v[8] = LD32(0x7001dac9d0ull), v[9] = LD32(0x7001dac9d4ull), v[10] = LD32(0x7001dac9d8ull),
        v[11] = LD32(0x7001dac9dcull), v[12] = LD8(0x7001e31ce0ull) | LD8(0x7001e31ce1ull) << 8;
        v[13] = LD32(0x7001e11da4ull), v[14] = LD32(0x7001e11d94ull);
        uint64_t m = LD64(A_GDT_MGR);
        v[15] = in_guest(m) ? LD32(m + 0xc18) : 0;
        if (!have || memcmp(v, last, sizeof v)) {
            LOG("[coop] sv gsm st %u slot %d last %d auto %d fl %04x | ksm %u slot %d %d | scr d0 %d d4 %d d8 %d mode %d "
                "conf %04x | scene %u seq %u | gdt c18 %08x\n", v[0], (int)v[1], (int)v[2], (int)v[3], v[4], v[5],
                (int)v[6], (int)v[7], (int)v[8], (int)v[9], (int)v[10], (int)v[11], v[12], v[13], v[14], v[15]);
            memcpy(last, v, sizeof v), have = true;
        }
    }
    if (!sv_dev.pending) return;
    sv_dev.pending = 0;
    uint64_t g = LD64(SV_GSM_PTR);
    if (!in_guest(g)) { LOG("[coop] sv: no GSM\n"); return; }
    if (sv_dev.op == 3) reload_guard_start("dev load");  // (a code load runs no Demo025_2)
    Cpu saved = *c;
    const char *what = "?";
    if (sv_dev.op == 1) { c->x[0] = g; guest_call(c, SV_FN_MANUAL_SAVE); what = "manual save"; }
    else if (sv_dev.op == 2) { c->x[0] = g; c->x[1] = 0; guest_call(c, SV_FN_AUTOSAVE); what = "autosave"; }
    else if (sv_dev.op == 3) {
        c->x[0] = (uint64_t)(uint32_t)sv_dev.slot; c->x[1] = (uint64_t)(sv_dev.flag & 1);
        guest_call(c, SV_FN_LOAD_REQ); what = "load request";
    }
    uint64_t ret = c->x[0];
    *c = saved;
    LOG("[coop] sv %s (slot %d) -> %llx; gsm st %u slot %d\n", what, sv_dev.slot, (unsigned long long)ret, LD32(g + 0x3c),
        (int)LD32(g + 0x30));
}

static struct {
    bool have;                 // the watcher's last values are set
    uint32_t gsm_st, ksm_st, scene;
    int ksm_slot;              // the slot of the running KSM job (latched while it writes / reads)
    int kind;                  // a save in progress: COOP_HOSTSAVE_MANUAL / _AUTO, 0 none
    uint32_t cur_id;           // its id (0: not a co-op save)
    uint64_t kind_ns;
    bool wrote;                // the save in progress reached its writing states
    bool load_seen;            // this scene load's save read was seen
    uint32_t last_id;          // (host) the last id made
    // guest
    int req_kind;              // what the host asked for and we still have to do (COOP_HOSTSAVE_*), 0 none
    uint32_t req_id;
    uint64_t req_ns, step_ns, retry_ns;
    int req_step;              // save: 0 clear our SaveProhibition, 1 call the save
    bool saving;               // our save call runs: SaveProhibition stays 0 until the GSM is idle again
    uint64_t saving_ns;
    bool we_set;               // SaveProhibition = 1 is ours
    uint64_t prohib_ns;
    bool menu_was;             // the pause menu was open last frame
    bool backing;              // we are backing out of the Load screen
    uint64_t back_next_ns;
    int back_presses;
    // the side file
    bool file_read;
    uint32_t slot_id[HS_SLOTS];
    int64_t slot_time[HS_SLOTS];  // the save file's time when the id was recorded
    int stamp_slot;
    uint64_t stamp_ns;
} hsv = {.ksm_slot = -1, .stamp_slot = -1};

static bool hostsave_on(void) {  // the host's choice as this game uses it (ours when hosting)
    const char *e = sw_text(HOSTSAVE);
    if (e && *e && atoi(e) == 0) return false;
    return coop_net_hostsave() == 1;
}
// A guest connected to a host (heard in the last 10 s) that has the option on.
static bool hostsave_guest(void) {
    return !coop_net_is_host() && hostsave_on() && (coop_net_players(10.0) & 1u);
}

static void hs_file_path(char *out, size_t cap) { snprintf(out, cap, "%s/%s", sp_session_save_dir(), HS_FILE); }
static int64_t hs_save_time(int slot) {  // the slot's game_data.sav time (0: none)
    char p[1024];
    snprintf(p, sizeof p, "%s/save_0/%d/game_data.sav", sp_session_save_dir(), slot);
    struct stat st;
    return stat(p, &st) == 0 ? (int64_t)st.st_mtime : 0;
}
static void hs_file_read(void) {
    if (hsv.file_read) return;
    hsv.file_read = true;
    char p[1024];
    hs_file_path(p, sizeof p);
    FILE *f = fopen(p, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        int slot = -1;
        unsigned long id = 0;
        long long t = 0;
        if (sscanf(line, "%d %lu %lld", &slot, &id, &t) >= 2 && slot >= 0 && slot < HS_SLOTS)
            hsv.slot_id[slot] = (uint32_t)id, hsv.slot_time[slot] = (int64_t)t;
    }
    fclose(f);
}
static void hs_file_write(void) {
    char p[1024];
    hs_file_path(p, sizeof p);
    FILE *f = fopen(p, "w");
    if (!f) { LOG("[coop] hostsave: can't write %s\n", p); return; }
    for (int s = 0; s < HS_SLOTS; s++) fprintf(f, "%d %u %lld\n", s, hsv.slot_id[s], (long long)hsv.slot_time[s]);
    fclose(f);
}
// The id of what slot holds now (0: not a co-op save, or saved again since without us).
static uint32_t hs_slot_id(int slot) {
    hs_file_read();
    if (slot < 0 || slot >= HS_SLOTS || !hsv.slot_id[slot]) return 0;
    int64_t t = hs_save_time(slot);
    return t && t == hsv.slot_time[slot] ? hsv.slot_id[slot] : 0;
}
static void hs_record(int slot, uint32_t id) {
    hs_file_read();
    hsv.slot_id[slot] = id, hsv.slot_time[slot] = hs_save_time(slot);
    hsv.stamp_slot = slot, hsv.stamp_ns = plat_now_ns() + 2000000000ull;  // (again once the file has surely been closed)
    hs_file_write();
}
static uint32_t hs_new_id(void) {
    uint32_t id = (uint32_t)time(NULL);
    if (id <= hsv.last_id) id = hsv.last_id + 1;
    if (!id) id = 1;
    return hsv.last_id = id;
}
static const char *hs_kind_name(int k) {
    return k == COOP_HOSTSAVE_MANUAL ? "manual save" : k == COOP_HOSTSAVE_AUTO ? "autosave" : k == COOP_HOSTSAVE_LOAD ? "load" : "?";
}
static void hs_send(int kind, uint32_t id) {
    CoopHostSave e = {(uint8_t)kind, {0}, id};
    bool ok = coop_hostsave_ok(&e) && coop_net_send_event(COOP_EV_HOSTSAVE, &e, sizeof e);
    LOG("[coop] hostsave: host %s, id %u: %s\n", hs_kind_name(kind), id, ok ? "sent to the other players" : "NOT sent (no partner / queue full)");
}

// (gate.inc world_event_from) COOP_EV_HOSTSAVE from the host.
static void hostsave_ev(const uint8_t *data, int len, int origin) {
    CoopHostSave e;
    if (len != (int)sizeof e) return;
    memcpy(&e, data, sizeof e);
    if (!coop_hostsave_ok(&e)) { LOG("[coop] hostsave: a bad event dropped\n"); return; }
    const char *env = sw_text(HOSTSAVE);
    if (coop_net_is_host() || origin != 0 || (env && *env && atoi(env) == 0)) {
        LOG("[coop] hostsave: %s (id %u) from player %d ignored here\n", hs_kind_name(e.kind), e.id, origin);
        return;
    }
    if (hsv.req_kind == COOP_HOSTSAVE_LOAD && e.kind != COOP_HOSTSAVE_LOAD) {
        LOG("[coop] hostsave: the host's %s (id %u) comes while its load is still to do here: the load goes first, this save is skipped\n",
            hs_kind_name(e.kind), e.id);
        return;
    }
    if (hsv.req_kind) LOG("[coop] hostsave: the host's %s (id %u) replaces the %s still waiting here (id %u)\n",
                         hs_kind_name(e.kind), e.id, hs_kind_name(hsv.req_kind), hsv.req_id);
    hsv.req_kind = e.kind, hsv.req_id = e.id, hsv.req_ns = plat_now_ns(), hsv.req_step = 0, hsv.retry_ns = 0;
    LOG("[coop] hostsave: the host made a %s (id %u): doing the same here\n", hs_kind_name(e.kind), e.id);
}

static bool hostsave_ours(void) { return hsv.we_set; }
static void hs_after_load_off(uint64_t gsm) {
    if (coop_room_saving() || !coop_net_is_host()) ST16(gsm + 0x1b68, LD16(gsm + 0x1b68) & ~4u);
}
static bool hs_prohib_set(Cpu *c, bool on) {
    bool ok = gdt_set_bool(c, "SaveProhibition", on);
    if (!ok) LOG("[coop] hostsave: SaveProhibition %d: the game refused the write\n", on);
    return ok;
}

// Why we can't save / load at this moment ("" = we can).
static const char *hs_busy(uint64_t gsm, uint64_t ksm) {
    if (!in_guest(gsm) || !in_guest(ksm)) return "no save manager";
    if (LD32(HS_SCENE_STATE)) return "a stage is loading";
    if (!local_in_world()) return "not in the world";
    if (framepace_in_event()) return "an event runs";
    if (LD32(gsm + HS_GSM_STATE) || LD32(ksm + HS_KSM_BUSY)) return "the game is saving / loading";
    if (lw_link_life() <= 0) return "Link has no hearts";
    return "";
}

// The guest's slot for the host's id: the one recorded with it; else the newest save (GSM last saved / loaded slot).
static int hs_pick_slot(uint64_t gsm, uint32_t id, const char **why) {
    if (id)
        for (int s = 0; s < HS_SLOTS; s++)
            if (hs_slot_id(s) == id) { *why = "its save with the host's id"; return s; }
    int last = in_guest(gsm) ? (int)LD32(gsm + HS_GSM_LAST_SLOT) : -1;
    if (last >= 0 && last < 6 && hs_save_time(last)) { *why = id ? "no save with the host's id here: the newest" : "the host's save is not a co-op one: the newest"; return last; }
    int best = -1;
    int64_t bt = 0;
    for (int s = 0; s < 6; s++) {
        int64_t t = hs_save_time(s);
        if (t > bt) bt = t, best = s;
    }
    *why = "no save with the host's id here: the newest file";
    return best;
}

static void hs_guest_frame(Cpu *c, uint64_t gsm, uint64_t ksm, uint64_t now) {
    bool on = hostsave_guest();
    // SaveProhibition: ours while the option is on (a load puts the save's value back: set again)
    if (on && !hsv.saving && !(hsv.req_kind && hsv.req_kind != COOP_HOSTSAVE_LOAD && hsv.req_step == 1) && local_in_world() &&
        !LD32(HS_SCENE_STATE) && now >= hsv.prohib_ns) {
        hsv.prohib_ns = now + 500000000ull;
        int v = gdt_get_bool("SaveProhibition");
        if (v == 0 && hs_prohib_set(c, true)) {
            LOG("[coop] hostsave: SaveProhibition set (%s): only the host saves\n", hsv.we_set ? "again, after a load" : "the host's option is on");
            hsv.we_set = true;
        }
    } else if (!on && hsv.we_set) {
        if (gdt_get_bool("SaveProhibition") == 1) hs_prohib_set(c, false);
        hsv.we_set = false;
        LOG("[coop] hostsave: SaveProhibition cleared (the host's option is off, or no host)\n");
    }
    if (!on) hsv.req_kind = 0, hsv.saving = false;

    // our save call runs until the GSM is idle again
    if (hsv.saving && now - hsv.saving_ns > 300000000ull && LD32(gsm + HS_GSM_STATE) == 0 && LD32(ksm + HS_KSM_BUSY) == 0) {
        hsv.saving = false;
        hsv.prohib_ns = 0;  // (set again at once)
        if (hsv.kind && hsv.cur_id) {  // (the GSM went idle with nothing written: seen when the game's own autosave
                                       // after a warp ran just before; tried again within the 60 s)
            LOG("[coop] hostsave: our %s for id %u ended with nothing written: trying again\n", hs_kind_name(hsv.kind), hsv.cur_id);
            hsv.req_kind = hsv.kind, hsv.req_id = hsv.cur_id, hsv.req_step = 0, hsv.retry_ns = now + 1000000000ull;
            hsv.kind = 0, hsv.cur_id = 0;
        }
    } else if (hsv.saving && now - hsv.saving_ns > 30000000000ull) {
        hsv.saving = false;
        LOG("[coop] hostsave: our save did not finish in 30 s\n");
    }

    // the host's save / load to do here
    if (hsv.req_kind && !hsv.saving) {
        if (now - hsv.req_ns > HS_WAIT_NS) {
            LOG("[coop] hostsave: gave up the host's %s (id %u): no good moment in 60 s (%s)\n", hs_kind_name(hsv.req_kind),
                hsv.req_id, hs_busy(gsm, ksm));
            hsv.req_kind = 0;
        } else if (now >= hsv.retry_ns) {
            const char *busy = hs_busy(gsm, ksm);
            if (busy[0]) {
                static uint64_t said_ns;
                if (now - said_ns > 5000000000ull) said_ns = now, LOG("[coop] hostsave: the host's %s waits: %s\n", hs_kind_name(hsv.req_kind), busy);
            } else if (hsv.req_kind == COOP_HOSTSAVE_LOAD) {
                const char *why = "";
                int slot = hs_pick_slot(gsm, hsv.req_id, &why);
                if (slot < 0 || slot >= HS_SLOTS) {
                    LOG("[coop] hostsave: the host loads (id %u) but there is no save here to load\n", hsv.req_id);
                } else {
                    LOG("[coop] hostsave: the host loads (id %u): loading slot %d (%s)\n", hsv.req_id, slot, why);
                    reload_guard_start("the host loads a save");
                    Cpu saved = *c;
                    c->x[0] = (uint64_t)(uint32_t)slot, c->x[1] = 1;
                    guest_call(c, SV_FN_LOAD_REQ);
                    *c = saved;
                }
                hsv.req_kind = 0;
            } else if (hsv.req_step == 0) {
                if (hsv.we_set && gdt_get_bool("SaveProhibition") == 1) hs_prohib_set(c, false);
                else if (gdt_get_bool("SaveProhibition") == 1)
                    LOG("[coop] hostsave: SaveProhibition is the game's own here: the save will likely be refused\n");
                hsv.req_step = 1, hsv.step_ns = now;
            } else if (now > hsv.step_ns + 50000000ull) {  // (a few frames after the flag went 0)
                Cpu saved = *c;
                hs_after_load_off(gsm);
                c->x[0] = gsm, c->x[1] = 0;
                guest_call(c, hsv.req_kind == COOP_HOSTSAVE_MANUAL ? SV_FN_MANUAL_SAVE : SV_FN_AUTOSAVE);
                bool ok = (c->x[0] & 1) != 0;
                *c = saved;
                if (ok) {
                    LOG("[coop] hostsave: our %s started for the host's id %u\n", hs_kind_name(hsv.req_kind), hsv.req_id);
                    hsv.kind = hsv.req_kind, hsv.cur_id = hsv.req_id, hsv.kind_ns = now, hsv.wrote = false;
                    hsv.saving = true, hsv.saving_ns = now, hsv.req_kind = 0;
                } else {
                    static uint64_t said_ns;
                    if (now - said_ns > 2000000000ull) {
                        said_ns = now;
                        LOG("[coop] hostsave: the game refused our %s (SaveProhibition %d, state %u, flags %04x, worker %u): trying again\n",
                            hs_kind_name(hsv.req_kind), gdt_get_bool("SaveProhibition"), LD32(gsm + HS_GSM_STATE),
                            LD16(gsm + 0x1b68), LD32(ksm + HS_KSM_BUSY));
                    }
                    hsv.step_ns = now + 200000000ull;
                }
            }
        }
    }

    // the pause menu's Load screen: backed out (only the host loads)
    uint32_t act = g_site.pause_state ? LD32(g_site.pause_state) : 0;
    bool menu = (act & HS_PAUSE_MENU) != 0;
    if (on && menu && !hsv.menu_was && LD32(HS_SCREEN_MODE) == 1) ST32(HS_SCREEN_MODE, 3);  // (stale from before)
    if (on && menu && LD32(HS_SCREEN_MODE) == 1) {
        if (!hsv.backing) {
            hsv.backing = true, hsv.back_presses = 0, hsv.back_next_ns = 0;
            LOG("[coop] hostsave: the Load screen was opened: backing out (only the host loads)\n");
            rest_set_notice(now, "The host saves and loads for everyone");
        }
        if (now >= hsv.back_next_ns && !__atomic_load_n(&lw_close_until, __ATOMIC_ACQUIRE) && hsv.back_presses < 12) {
            lw_close_arm(0);
            hsv.back_presses++, hsv.back_next_ns = now + 450000000ull;
        }
    }
    static int block_c = -1;  // (HSLOADBLOCK, liveworld.inc) SAVAGEWIND_COOP_HSLOADBLOCK=0: A works on that screen
    __atomic_store_n(&hs_block_confirm, hsv.backing && sw_on_c(HSLOADBLOCK, &block_c), __ATOMIC_RELEASE);
    if (hsv.backing && !menu) {
        hsv.backing = false;
        __atomic_store_n(&hs_block_confirm, 0, __ATOMIC_RELEASE);
        ST32(HS_SCREEN_MODE, 3);
        LOG("[coop] hostsave: the pause menu is closed (%d Cancel presses)\n", hsv.back_presses);
    }
    hsv.menu_was = menu;
}

extern void kernel_dump_threads_try(void);  // runtime/kernel.c
// (#126, SAVEGUARD) True while BOTW's GameSaveMgr or SaveMgr worker is actively saving/loading (capped at 15 s so a
// genuinely wedged save never stalls co-op forever). Co-op defers out-of-band GameDataMgr writes during this window.
// SAVAGEWIND_COOP_SAVEGUARD=0: off.
static bool coop_save_busy(void) {
    static int on_c = -1;
    static uint64_t since_ns;
    if (!sw_on_c(SAVEGUARD, &on_c)) return false;
    uint64_t gsm = LD64(SV_GSM_PTR), ksm = LD64(SV_KSM_PTR);
    bool busy = (in_guest(gsm) && LD32(gsm + HS_GSM_STATE) != 0) ||
                (in_guest(ksm) && LD32(ksm + HS_KSM_BUSY) != 0);
    if (!busy) { since_ns = 0; return false; }
    uint64_t now = plat_now_ns();
    if (!since_ns) since_ns = now;
    return now - since_ns < 15000000000ull;
}

// (SAVESTUCK, GitHub #126: the host's "Saving..." stayed for hours and the Load screen was empty after a memory scene;
// not reproduced) the game's save manager (GSM +0x3c state, +0x1b68 flags) and save-file worker (KSM +0x38 busy):
// their last changes are kept, and when a save stays unfinished for 20 s they are logged once (what it waits on).
// The states that wait for the save-file worker to finish a write (RE 2026-12-22: the GSM's own update 0x7000d4b67c does
// nothing in 2, 11 and 13; the worker's end moves them on): manual save 2 / 3, autosave 11 - 13. A real autosave runs
// 8 9 10 11 28 29 12 0 (seen live), with the game data's save lock on from 10: 28 / 29 count while it is on. Not the
// others: 1 and 10 wait for the game data to be ready, 8 counts down, 20 and up include loads.
static bool hs_is_save_state(uint32_t st, uint32_t gdt_c18) {
    return st == 2 || st == 3 || (st >= 11 && st <= 13) || ((st == 28 || st == 29) && (gdt_c18 & 0x100000u));
}
#define SV_FN_SAVE_ICON 0x70013f6800ull  // void (int on): what the autosave turns on in state 9 and off at its end

static void hs_stuck_watch(Cpu *c, uint64_t gsm, uint64_t ksm, uint32_t st, uint32_t kb, uint32_t scene, uint64_t now) {
    static struct { uint64_t ns; uint32_t st, kb, scene; uint16_t fl; } h[12];
    static unsigned n;
    static uint64_t busy_ns, last_change_ns;
    static bool said;
    static int rec_c = -1;
    uint16_t fl = *(const uint16_t *)(uintptr_t)(gsm + 0x1b68);
    unsigned i = (n + 11) % 12;
    if (!n || h[i].st != st || h[i].kb != kb || h[i].scene != scene) last_change_ns = now;  // (the flags are no progress)
    if (!n || h[i].st != st || h[i].kb != kb || h[i].fl != fl || h[i].scene != scene)
        h[n % 12].ns = now, h[n % 12].st = st, h[n % 12].kb = kb, h[n % 12].fl = fl, h[n % 12].scene = scene, n++;
    if (st == 0 && kb == 0) { busy_ns = 0; if (said) said = false, LOG("[coop] savestuck: the game's save is idle again\n"); return; }
    if (!busy_ns) busy_ns = now;
    if (!said && now - busy_ns >= 20000000000ull) {
        said = true;
        char t[512];
        int k = 0;
        for (unsigned j = n > 12 ? n - 12 : 0; j < n && k < (int)sizeof t - 48; j++) {
            unsigned q = j % 12;
            k += snprintf(t + k, sizeof t - k, " [-%.1fs st %u ksm %u fl %04x sc %u]", (double)(now - h[q].ns) / 1e9,
                          h[q].st, h[q].kb, h[q].fl, h[q].scene);
        }
        uint64_t gdt = LD64(A_GDT_MGR);
        uint32_t gdt_c18 = in_guest(gdt) ? LD32(gdt + 0xc18) : 0;
        LOG("[coop] savestuck: the game's save has not finished for 20 s (state %u, save-file worker %u, slot %d / %d, "
            "flags %04x, gdt c18 %08x, saveProhib %d, event %d); last changes:%s\n", st, kb,
            (int)LD32(gsm + HS_GSM_SLOT), (int)LD32(ksm + HS_KSM_SLOT), fl, gdt_c18, gdt_get_bool("SaveProhibition"),
            (int)event_running(), t);
        kernel_dump_threads_try();
    }
    // (#126, SAVEREC) Auto-recover a wedged save state (e.g. state 11) when the save-file worker KSM is completely idle
    // (kb == 0, no disk I/O running) and GSM has made no progress for 25 s in-world. Without recovery, all subsequent
    // autosaves/manual saves are silently blocked and Game Over reloads freeze permanently. SAVAGEWIND_COOP_SAVEREC=0: off.
    uint64_t rec_gdt = LD64(A_GDT_MGR);
    uint32_t rec_c18 = in_guest(rec_gdt) ? LD32(rec_gdt + 0xc18) : 0;
    if (said && sw_on_c(SAVEREC, &rec_c) && kb == 0 && scene == 0 && hs_is_save_state(st, rec_c18) &&
        now - last_change_ns >= 25000000000ull) {
        uint64_t gdt = rec_gdt;
        uint32_t gdt_c18 = rec_c18;
        // (as the game's own "save failed" ends do, 0x7000d4bbb0 / 0x7000d4bd00: the icon off, the game data's save lock
        // 0x100000 off, the save's flags off, state 0)
        Cpu saved = *c;
        c->x[0] = 0;
        guest_call(c, SV_FN_SAVE_ICON);
        *c = saved;
        if (in_guest(gdt)) ST32(gdt + 0xc18, gdt_c18 & ~0x100000u);
        *(uint16_t *)(uintptr_t)(gsm + 0x1b68) = (uint16_t)(fl & 0xf87f);
        ST32(gsm + HS_GSM_STATE, 0);
        hsv.kind = 0, hsv.cur_id = 0, hsv.wrote = false, hsv.saving = false;
        busy_ns = 0, said = false;
        LOG("[coop] savestuck: auto-recovered wedged GSM state %u -> 0 (ksm 0, gdt c18 %08x) after %.1f s\n",
            st, gdt_c18, (double)(now - last_change_ns) / 1e9);
    }
}

// (ROOM) coop_room.c: save before leaving a room.
static _Atomic bool hs_ask;
static _Atomic uint64_t hs_done_ns;
void coop_save_ask(void) { hs_ask = true; }
uint64_t coop_save_done_ns(void) { return hs_done_ns; }
static _Atomic bool hs_unplayed;
bool coop_save_unplayed(void) { return hs_unplayed; }
static void hs_unplayed_frame(uint64_t now) {
    static uint64_t next_ns;
    if (!coop_room_saving()) { hs_unplayed = false, next_ns = 0; return; }
    if (now < next_ns) return;
    next_ns = now + 250000000ull;
    bool any = false;
    for (int s = 0; s < HS_SLOTS && !any; s++) any = hs_save_time(s) != 0;
    hs_unplayed = !any && (LD32(HS_SCENE_STATE) || !local_in_world() || framepace_in_event());
}
static void hs_ask_frame(Cpu *c, uint64_t gsm, uint64_t ksm, uint64_t now) {
    static uint64_t next_ns;
    if (!hs_ask || now < next_ns || hs_busy(gsm, ksm)[0]) return;
    if (!coop_net_is_host()) {
        hs_ask = false;
        if (hsv.req_kind || hsv.saving) return;
        hsv.req_kind = COOP_HOSTSAVE_AUTO, hsv.req_id = (uint32_t)time(NULL), hsv.req_ns = now, hsv.req_step = 0, hsv.retry_ns = 0;
        return;
    }
    Cpu saved = *c;
    hs_after_load_off(gsm);
    c->x[0] = gsm, c->x[1] = 0;
    guest_call(c, SV_FN_AUTOSAVE);
    if (c->x[0] & 1) hs_ask = false;
    else next_ns = now + 500000000ull;
    *c = saved;
}

// Every co-op frame (coop.c rt_coop_game_frame, `active`).
static void hostsave_frame(Cpu *c) {
    sv_dev_frame(c);
    uint64_t gsm = LD64(SV_GSM_PTR), ksm = LD64(SV_KSM_PTR), now = plat_now_ns();
    if (!in_guest(gsm) || !in_guest(ksm)) return;
    uint32_t st = LD32(gsm + HS_GSM_STATE), kb = LD32(ksm + HS_KSM_BUSY), scene = LD32(HS_SCENE_STATE);
    int kslot = (int)LD32(ksm + HS_KSM_SLOT);
    if (!hsv.have) hsv.have = true, hsv.gsm_st = st, hsv.ksm_st = kb, hsv.scene = scene;
    bool host = coop_net_is_host();
    hs_stuck_watch(c, gsm, ksm, st, kb, scene, now);
    hs_ask_frame(c, gsm, ksm, now);
    hs_unplayed_frame(now);

    // a save starts (manual: GSM 0 -> 1; autosave: 0 -> 8)
    if (st != hsv.gsm_st && hsv.gsm_st == 0 && (st == 1 || st == 8) && !hsv.kind) {
        hsv.kind = st == 1 ? COOP_HOSTSAVE_MANUAL : COOP_HOSTSAVE_AUTO, hsv.kind_ns = now, hsv.cur_id = 0, hsv.wrote = false;
        if (host && hostsave_on()) {
            hsv.cur_id = hs_new_id();
            hs_send(hsv.kind, hsv.cur_id);
        }
    }
    // a save is written, then the GSM is idle again: the slot (GSM +0x30) gets the save's id. (The KSM write can start
    // and end inside one frame, seen live: so the GSM's writing states 2 / 11 / 28 / 29 count too.)
    if (hsv.kind && (kb == 2 || st == 2 || st == 11 || st == 28 || st == 29)) hsv.wrote = true;
    if (hsv.kind && st == 0 && hsv.gsm_st != 0 && hsv.wrote) {
        int slot = (int)LD32(gsm + HS_GSM_SLOT);
        if (slot >= 0 && slot < HS_SLOTS) {
            hs_record(slot, hsv.cur_id);
            LOG("[coop] hostsave: %s written to slot %d (id %u%s)\n", hs_kind_name(hsv.kind), slot, hsv.cur_id,
                hsv.cur_id ? "" : ": not a co-op save");
        } else LOG("[coop] hostsave: %s written to an unknown slot %d\n", hs_kind_name(hsv.kind), slot);
        hsv.kind = 0, hsv.cur_id = 0, hsv.wrote = false;
        hs_done_ns = now;
    }
    if (hsv.kind && st == 0 && kb == 0 && now - hsv.kind_ns > 30000000000ull) hsv.kind = 0, hsv.cur_id = 0;  // (refused)
    if (hsv.stamp_slot >= 0 && now >= hsv.stamp_ns) {
        int s = hsv.stamp_slot;
        hsv.stamp_slot = -1;
        int64_t t = hs_save_time(s);
        if (t != hsv.slot_time[s]) hsv.slot_time[s] = t, hs_file_write();
    }
    // a save is loaded (a scene load whose save read is seen: GSM state 5, its slot at GSM +0x30)
    if (scene && !hsv.scene) hsv.load_seen = false;
    if (scene && !hsv.load_seen && st == 5) {
        hsv.load_seen = true;
        kslot = (int)LD32(gsm + HS_GSM_SLOT);
        uint32_t id = hs_slot_id(kslot);
        LOG("[coop] hostsave: this game loads slot %d (id %u)\n", kslot, id);
        if (kslot < 0 || kslot >= HS_SLOTS) LOG("[coop] hostsave: not a save slot: nothing sent\n");
        // (HSDEATH, GitHub #85) The Game Over reload after the host's own death is the host's alone, like a guest's
        // (otherwise every guest reloads whenever the host dies): the revive puts the host back next to the others. Only a load the host chose (pause menu Load) is sent.
        // SAVAGEWIND_COOP_HSDEATH=0: a Game Over load is sent too, as before.
        else if (host && hostsave_on() && coop_room_first_load()) {
            LOG("[coop] hostsave: the room's start: each player loads his own\n");
        } else if (host && hostsave_on()) {
            static int hsdeath_c = -1;
            bool death = revive.pending && now - revive.died_ns < 180000000000ull && coop_net_players(5.0) &&
                         sw_on_c(HSDEATH, &hsdeath_c);
            if (death) LOG("[coop] hostsave: the host's Game Over reload after a death: not sent (the host only)\n");
            else hs_send(COOP_HOSTSAVE_LOAD, id);
        }
    }
    hsv.gsm_st = st, hsv.ksm_st = kb, hsv.scene = scene;
    if (!host) hs_guest_frame(c, gsm, ksm, now);
}

// Every frame co-op is not running: a SaveProhibition we set is cleared (the player left co-op).
static void hostsave_idle(Cpu *c) {
    if (!hsv.we_set || !c || !code_matches()) return;
    hsv.we_set = false, hsv.req_kind = 0, hsv.saving = false;
    if (gdt_get_bool("SaveProhibition") == 1) hs_prohib_set(c, false);
    LOG("[coop] hostsave: co-op ended: SaveProhibition cleared\n");
}

// `coop hostsave [0|1]` (dev, tests): the host's option (the setting); the state to the reply.
static void hostsave_cmd(int argc, char **argv, ControlReply *r) {
    if (argc >= 3) g_settings.coop_hostsave = atoi(argv[2]) != 0;
    hs_file_read();
    control_field_int(r, "setting", g_settings.coop_hostsave);
    control_field_int(r, "hostsave", coop_net_hostsave());
    control_field_int(r, "guest_on", hostsave_guest());
    control_field_int(r, "we_set", hsv.we_set);
    control_field_int(r, "prohibition", gdt_get_bool("SaveProhibition"));
    control_field_int(r, "pending", hsv.req_kind);
    char buf[256];
    int n = 0;
    for (int s = 0; s < HS_SLOTS && n < (int)sizeof buf - 24; s++) n += snprintf(buf + n, sizeof buf - n, "%s%d:%u", s ? " " : "", s, hs_slot_id(s));
    control_field_str(r, "slots", buf);
}
