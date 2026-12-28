// (ROOM) Multiplayer rooms: see coop_room.h. The files are coop_world.c's, what goes between the games coop_net.c's.
#include "coop_room.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "coop_saves.h"
#include "coop_split.h"
#include "coop_world.h"
#include "hle.h"
#include "platform.h"
#include "services/save_profiles.h"
#include "settings.h"

extern void coop_save_ask(void);  // (coop/hostsave.inc)
extern uint64_t coop_save_done_ns(void);
extern bool coop_save_unplayed(void);
extern void rt_request_reboot(int kind);  // (runtime/main.c; 1: the game again, from its title screen)
extern bool framepace_title_ui(void);
extern void input_auto_continue_now(void);  // (runtime/hle/input.c)
extern bool menu_is_open(void);
extern void menu_open_page(int id);
#include "ui/room_screen.h"

extern void menu_close_soon(void);  // (runtime/ui/menu.mm)

#define TICK_NS 100000000ull
#define HOST_GONE_S 20.0            // a host not heard for this long is gone (loading and restarts are shorter)
#define HOST_LOAD_NS 120000000000ull // a guest waits this long for the host to be in the world, then loads anyway
#define ASK_AGAIN_NS 15000000000ull // a question the host never answered

enum { NEXT_NONE, NEXT_USE, NEXT_COPY, NEXT_EMPTY };

static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static struct {
    unsigned notice_id;                 // (counts them: the menu shows each once)
    int next;                           // what the next game start plays in
    char next_name[SP_NAME_MAX + 1];
    char next_slot[8];                  // NEXT_COPY: the solo slot it begins from ("": all of them)
    bool boot_ok;                       // the start before it left the room's save as the active one
    bool in_save;                       // this start plays in a room's save
    char world[WORLD_ID_CAP];           // ... its world
    bool asking;                        // a guest on its way: its host's world not here yet
    bool ready, open, page_shown, continued;
    bool leaving;                       // the restart out of the room was asked for
    bool worker;
    char status[160], notice[160];
    char key[WORLD_ID_CAP];             // this player's, the same in every room
    uint64_t title_ns, off_ns, open_ns;
    bool loaded;                        // the load that begins the play was seen
    uint64_t saving_ns;                 // leaving: the last save asked for
} R;

// ------------------------------------------------------------------ names and keys
static const char *player_key(void) {
    if (world_id_valid(R.key)) return R.key;
    FILE *f = fopen("coop_player_key.txt", "rb");
    memset(R.key, 0, sizeof R.key);
    if (f) {
        if (fread(R.key, 1, WORLD_ID_CAP - 1, f) != WORLD_ID_CAP - 1 || !world_id_valid(R.key)) R.key[0] = 0;
        fclose(f);
    }
    if (!world_id_valid(R.key)) {
        uint64_t v = plat_now_ns() ^ (uint64_t)time(NULL) << 24 ^ (uint64_t)(uintptr_t)&f;
        v = (v ^ v >> 29) * 0xbf58476d1ce4e5b9ull;
        snprintf(R.key, sizeof R.key, "%08x", (unsigned)(v >> 32));
        if ((f = fopen("coop_player_key.txt", "wb"))) fprintf(f, "%s\n", R.key), fclose(f);
    }
    return R.key;
}

static bool guest_profile(const char *name) { return !strncmp(name, "World ", 6) || !strncmp(name, "Old world ", 10); }

int coop_room_saves(char names[COOP_ROOM_SAVES][40]) {
    SpProfile *p = NULL;
    int n = sp_list(NULL, &p), k = 0;
    for (int i = 0; i < n && k < COOP_ROOM_SAVES; i++)
        if (!p[i].is_default && !guest_profile(p[i].name) && world_have(p[i].name)) snprintf(names[k++], 40, "%s", p[i].name);
    free(p);
    return k;
}

// ------------------------------------------------------------------ the game's starts
// A new room save's name: "Multi", "Multi 2", ...
static bool new_name(char out[SP_NAME_MAX + 1]) {
    for (int i = 1; i < 100; i++) {
        snprintf(out, SP_NAME_MAX + 1, i == 1 ? "Multi" : "Multi %d", i);
        char dir[1200];
        SpProfile *p = NULL;
        int n = sp_list(NULL, &p);
        bool taken = false;
        for (int k = 0; k < n; k++) taken |= !strcmp(p[k].name, out);
        free(p);
        if (!taken && sp_save_dir(NULL, out, dir, sizeof dir)) return true;
    }
    return false;
}

static bool room_profile(const char *name) { return strcmp(name, SP_DEFAULT_NAME) && world_have(name); }

// A typed name as a folder's: the accents off their letters, no other sign than those a profile's name may have
void coop_room_save_name(const char *typed, char *out, size_t cap) {
    static const char fold[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo-ouuuuyty";  // (U+00C0..U+00FF)
    size_t n = 0;
    if (cap > SP_NAME_MAX + 1) cap = SP_NAME_MAX + 1;
    for (const unsigned char *s = (const unsigned char *)typed; *s && n + 1 < cap; s++) {
        char c = 0;
        if (*s == 0xc3 && s[1] >= 0x80 && s[1] < 0xc0) c = fold[*++s - 0x80];
        else if (*s == 0xc5 && (s[1] == 0x92 || s[1] == 0x93)) {  // (the oe letter)
            if (n + 2 < cap) out[n++] = *++s == 0x92 ? 'O' : 'o';
            else s++;
            c = 'e';
        } else if (*s >= 0x80) continue;
        else if ((*s >= '0' && *s <= '9') || (*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || strchr("-_.()", *s)) c = (char)*s;
        else if (n && out[n - 1] != ' ') c = ' ';  // (an apostrophe, a slash...)
        if (c) out[n++] = c;
    }
    while (n && (out[n - 1] == ' ' || out[n - 1] == '.')) n--;
    out[n] = 0;
    size_t k = strspn(out, " .");
    if (k) memmove(out, out + k, n - k + 1);
}

static const char *save_refused(const char *what, const char *name, SpCode c) {
    LOG("[room] the multiplayer save \"%s\" was not %s (%d): %s\n", name, what, (int)c, sp_detail());
    return c == SP_EXISTS ? "Another save has this name."
         : c == SP_IN_USE || c == SP_IS_ACTIVE ? "This save is in use."
         : c == SP_NAME_EMPTY || c == SP_NAME_LONG || c == SP_NAME_CHARS || c == SP_NAME_RESERVED ? "This name can't be used."
         : "This save couldn't be changed.";
}
const char *coop_room_save_rename(const char *name, const char *to) {
    if (!room_profile(name) || guest_profile(name)) return save_refused("renamed", name, SP_NOT_FOUND);
    if (!strcmp(name, to)) return NULL;
    // ("World ..." is what the worlds of others are called here: it would leave the list)
    SpCode c = guest_profile(to) ? SP_NAME_RESERVED : sp_rename(NULL, name, to);
    if (c != SP_OK) return save_refused("renamed", name, c);
    LOG("[room] the multiplayer save \"%s\" is \"%s\" now\n", name, to);
    return NULL;
}
const char *coop_room_save_delete(const char *name) {
    char dir[1200], id[WORLD_ID_CAP] = "";
    if (!room_profile(name) || guest_profile(name)) return save_refused("deleted", name, SP_NOT_FOUND);
    if (!sp_save_dir(NULL, name, dir, sizeof dir) || !world_id(dir, id)) id[0] = 0;
    SpCode c = sp_delete(NULL, name);
    if (c != SP_OK) return save_refused("deleted", name, c);
    world_guests_forget(id);
    LOG("[room] the multiplayer save \"%s\" (world %s) is deleted\n", name, id);
    return NULL;
}

void coop_room_boot(void) {
    if (sp_override_active()) { R.next = NEXT_NONE; return; }
    char now[SP_NAME_MAX + 1], dir[1200], id[WORLD_ID_CAP];
    sp_active(NULL, now, sizeof now);
    int next = R.next;
    R.next = NEXT_NONE, R.boot_ok = false;
    if (next == NEXT_COPY || next == NEXT_EMPTY) {
        SpCode c = new_name(R.next_name) ? SP_OK : SP_EXISTS;
        if (c == SP_OK) c = next == NEXT_COPY ? sp_copy(NULL, now, R.next_name, NULL) : sp_create(NULL, R.next_name);
        if (c == SP_OK && next == NEXT_COPY) coop_saves_keep_slot(R.next_name, R.next_slot);
        if (c == SP_OK && (!sp_save_dir(NULL, R.next_name, dir, sizeof dir) || !world_id(dir, id))) c = SP_IO;
        if (c != SP_OK) {
            LOG("[room] no new multiplayer save (%d): %s\n", (int)c, sp_detail());
            snprintf(R.notice, sizeof R.notice, "The multiplayer save couldn't be made."), R.notice_id++;
            next = NEXT_NONE;
        } else {
            LOG("[room] new multiplayer save \"%s\" (%s)\n", R.next_name, next == NEXT_COPY ? "a copy of the solo save" : "empty");
        }
    }
    if (next != NEXT_NONE) {
        SpCode c = sp_set_active(NULL, R.next_name);
        if (c == SP_OK) { R.boot_ok = true; return; }
        LOG("[room] can't open the save \"%s\" (%d): %s\n", R.next_name, (int)c, sp_detail());
        snprintf(R.notice, sizeof R.notice, "The multiplayer save couldn't be opened."), R.notice_id++;
    } else if (R.in_save && !R.leaving && (coop_net_on() || coop_net_resume_pending())) {
        R.boot_ok = true;  // (started again for something else, a new look or language: the room goes on)
        return;
    }
    // solo: never in a room's save
    if (coop_net_resume_pending()) coop_net_resume_cancel();
    if (room_profile(now)) sp_set_active(NULL, SP_DEFAULT_NAME);
}

void coop_room_booted(void) {
    room_screen_rebooted();
    pthread_mutex_lock(&m);
    R.in_save = false, R.asking = false, R.ready = R.open = R.page_shown = R.continued = R.leaving = false;
    R.title_ns = R.off_ns = R.open_ns = R.saving_ns = 0, R.status[0] = 0, R.loaded = false;
    memset(R.world, 0, sizeof R.world);
    if (R.boot_ok && world_id(sp_session_save_dir(), R.world)) {
        R.in_save = true, R.notice[0] = 0;
        LOG("[room] in the room's save, world %s\n", R.world);
    }
    pthread_mutex_unlock(&m);
}

// ------------------------------------------------------------------ what the menu asks
bool coop_room_restarting(void) { return R.leaving || R.next != NEXT_NONE; }
bool coop_room_in_save(void) { return R.in_save; }
bool coop_room_active(void) { return (R.in_save || R.asking) && !R.leaving; }
bool coop_room_open(void) { return R.open; }
bool coop_room_locked(void) { return R.leaving || (coop_room_active() && !R.open); }
bool coop_room_ready(void) { return R.ready; }
void coop_room_set_ready(bool on) {
    if (!R.in_save || R.open) return;
    R.ready = on;
    coop_net_set_ready(on);
    LOG("[room] %s\n", on ? "ready" : "not ready");
}
const char *coop_room_notice(void) { return R.notice; }
unsigned coop_room_notice_id(void) { return R.notice[0] ? R.notice_id : 0; }
const char *coop_room_status(char *out, size_t cap) {
    pthread_mutex_lock(&m);
    snprintf(out, cap, "%s", R.status);
    pthread_mutex_unlock(&m);
    return out;
}
static void set_status(const char *s) {
    pthread_mutex_lock(&m);
    if (strcmp(R.status, s)) snprintf(R.status, sizeof R.status, "%s", s);
    pthread_mutex_unlock(&m);
}

// The game starts again once the room's black screen covers it (ui/room_screen.mm)
static void *restart_run(void *arg) {
    (void)arg;
    plat_sleep_until_ns(plat_now_ns() + (ROOM_SCREEN_FADE_MS + 80) * 1000000ull);
    rt_request_reboot(1);
    return NULL;
}
static void restart_behind(const char *line) {
    pthread_t t;
    room_screen_restart(line);
    if (room_screen_restarting() && !pthread_create(&t, NULL, restart_run, NULL)) pthread_detach(t);
    else rt_request_reboot(1);
}

bool coop_room_start(const CoopNetConfig *cfg, int save, const char *save_name) {
    if (coop_net_on() || coop_net_resume_pending() || sp_override_active()) return coop_net_start(cfg);
    R.notice[0] = 0;
    if (cfg->mode == COOP_MODE_JOIN) {
        if (!coop_net_start(cfg)) return false;
        R.asking = true;
        set_status("Connecting to the host...");
        LOG("[room] joining: the host's world first\n");
        return true;
    }
    if (save == COOP_ROOM_SAVE_COPY || save == COOP_ROOM_SAVE_EMPTY) {
        R.next = save == COOP_ROOM_SAVE_COPY ? NEXT_COPY : NEXT_EMPTY;
        snprintf(R.next_slot, sizeof R.next_slot, "%s", save_name ? save_name : "");
    } else {
        R.next = NEXT_USE;
        snprintf(R.next_name, sizeof R.next_name, "%s", save_name);
    }
    coop_net_resume_with(cfg);
    LOG("[room] hosting: the game starts again in the room's save\n");
    restart_behind("Creating the room...");
    return true;
}

void coop_room_leave(const char *notice) {
    if (R.leaving) return;
    R.leaving = true, R.next = NEXT_NONE;
    snprintf(R.notice, sizeof R.notice, "%s", notice ? notice : "");
    LOG("[room] leaving%s%s\n", notice ? ": " : "", notice ? notice : "");
    if (R.notice[0]) R.notice_id++;
    bool restart = R.in_save;
    coop_net_room_bye();
    coop_net_resume_cancel();
    coop_net_stop();
    R.asking = false;
    if (restart) restart_behind(R.notice[0] ? R.notice : "Leaving the room...");
    else R.leaving = false;  // (joining failed before any save changed: this title screen is the solo one)
}

// ------------------------------------------------------------------ the host's side (worker thread)
static struct HostGuest {
    uint16_t ask;       // the question answered last
    uint8_t answer;
    char key[WORLD_ID_CAP];
    uint32_t kept, fetching;
    uint64_t kept_ns;
} hg[COOP_MAX_PLAYERS];

static void host_answer(int g, struct HostGuest *h, const CoopRoomInfo *in, CoopRoomInfo *out, uint8_t **data) {
    char name[COOP_NAME_LEN] = "", why[300] = "";
    coop_net_player_name(g, name, sizeof name);
    WorldPack p = {0};
    h->ask = in->ask;
    bool kept = world_guest_load(R.world, in->key, &p);
    h->kept = kept ? p.crc : 0;
    if ((in->flags & COOP_ROOM_HAVE) && (!kept || p.crc == in->kept)) {
        h->answer = COOP_ROOM_A_SAME;
        free(p.data);
        LOG("[room] player %d goes on with his Link of this world\n", g);
        return;
    }
    if (!kept && !world_pack(sp_session_save_dir(), &p, why, sizeof why)) {
        h->answer = COOP_ROOM_A_EMPTY;
        LOG("[room] player %d starts this world from the beginning (%s)\n", g, why);
        return;
    }
    h->answer = kept ? COOP_ROOM_A_KEPT : COOP_ROOM_A_WORLD;
    out->crc = p.crc, out->n = p.n, out->raw = p.raw;
    *data = p.data;
    LOG("[room] this world for player %d, %s: %u KB (%u KB packed)\n", g, kept ? "his Link kept here" : "our save", p.raw >> 10, p.n >> 10);
}

static void host_tick(void) {
    for (int g = 1; g < COOP_MAX_PLAYERS; g++) {
        struct HostGuest *h = &hg[g];
        CoopRoomInfo in, out = {0};
        double age = 99;
        if (!coop_net_room_get(g, &in, &age) || age > 10.0) {
            if (h->ask || h->key[0]) coop_net_room_fetch_end(g), memset(h, 0, sizeof *h);
            // (the host speaks first: which world this is; it only goes out while a player has that id)
            out.flags = COOP_ROOM_IN | (R.open ? COOP_ROOM_OPEN : 0);
            memcpy(out.world, R.world, sizeof out.world);
            coop_net_room_set(g, &out, NULL, false);
            continue;
        }
        if (!world_id_valid(in.key)) continue;
        uint8_t *data = NULL;
        bool offer = false;
        if (strcmp(h->key, in.key)) {
            memset(h, 0, sizeof *h);
            memcpy(h->key, in.key, sizeof h->key);
            WorldPack p = {0};
            if (world_guest_load(R.world, h->key, &p)) h->kept = p.crc, free(p.data);
        }
        if (in.ask && in.ask != h->ask) host_answer(g, h, &in, &out, &data), offer = true;
        // his save of this world, each time it changed: kept here
        if ((in.flags & COOP_ROOM_IN) && !strcmp(in.world, R.world) && in.n && in.crc != h->kept) {
            if (h->fetching != in.crc) {
                h->fetching = in.crc;
                if (!coop_net_room_fetch(g, &in, true)) h->fetching = 0;
            }
            WorldPack p = {.crc = in.crc, .n = in.n, .raw = in.raw};
            if (h->fetching && coop_net_room_fetched(g, &p.data) == 100 && p.data) {
                char name[COOP_NAME_LEN] = "", why[300] = "";
                coop_net_player_name(g, name, sizeof name);
                bool ok = world_guest_save(R.world, h->key, name, &p, why, sizeof why);
                LOG("[room] player %d's save of this world: %s%s\n", g, ok ? "kept" : "not kept: ", ok ? "" : why);
                h->kept = p.crc, h->fetching = 0, h->kept_ns = plat_now_ns();  // (not kept: not asked for again either, until his next one)
                free(p.data);
            }
        }
        out.flags = COOP_ROOM_IN | (R.open ? COOP_ROOM_OPEN : 0);
        out.answer = h->answer, out.ask = h->ask, out.kept = h->kept;
        memcpy(out.world, R.world, sizeof out.world);
        coop_net_room_set(g, &out, offer ? data : NULL, offer);
    }
}

// ------------------------------------------------------------------ a guest's side (worker thread)
static struct {
    uint16_t ask;
    uint64_t ask_ns, since;  // (since: when the host was last heard, or we began)
    bool fetching;
    CoopRoomInfo offer;  // our save as offered to the host
    uint64_t stamp, next_look;
    uint64_t kept_ns;  // the host said he keeps our last save
} gs;

static void guest_go(const char *profile) {
    snprintf(R.next_name, sizeof R.next_name, "%s", profile);
    R.next = NEXT_USE;
    if (!coop_net_resume_arm()) { R.next = NEXT_NONE; return; }
    LOG("[room] the host's world is here: the game starts again in it (\"%s\")\n", profile);
    set_status("Opening the host's world...");
    coop_net_stop();
    restart_behind("Joining the room...");
}

static void guest_join_tick(uint64_t now) {  // the host's world is not here yet
    CoopRoomInfo in, out = {0};
    double age = 99;
    if (!gs.since) gs.since = now;
    if (!coop_net_room_get(0, &in, &age) || age > 10.0) {
        if (now - gs.since > 10000000000ull) set_status("No answer: check the host's address and the room code.");
        return;
    }
    gs.since = now;
    if (!(in.flags & COOP_ROOM_IN) || !world_id_valid(in.world)) return;
    char host[COOP_NAME_LEN] = "", profile[SP_NAME_MAX + 1], dir[1200], why[400] = "";
    coop_net_player_name(0, host, sizeof host);
    world_profile(host, in.world, profile, sizeof profile);
    // (the host may have another name by now: the world is known by its id)
    SpProfile *list = NULL;
    int n = sp_list(NULL, &list);
    for (int i = 0; i < n; i++) {
        size_t l = strlen(list[i].name);
        if (!strncmp(list[i].name, "World ", 6) && l > 8 && !strcmp(list[i].name + l - 8, in.world) && world_have(list[i].name))
            snprintf(profile, sizeof profile, "%s", list[i].name);
    }
    free(list);
    bool here = world_have(profile) && sp_save_dir(NULL, profile, dir, sizeof dir);
    if (!gs.ask || (in.ask != gs.ask && now - gs.ask_ns > ASK_AGAIN_NS)) {
        uint16_t a = (uint16_t)(now >> 20 ^ now >> 4);
        gs.ask = a && a != gs.ask ? a : (uint16_t)(gs.ask + 1 ? gs.ask + 1 : 1), gs.ask_ns = now, gs.fetching = false;
        set_status("Asking for the host's world...");
    }
    out.flags = here ? COOP_ROOM_HAVE : 0;
    out.ask = gs.ask, out.kept = here ? world_kept(dir) : 0;
    memcpy(out.key, player_key(), sizeof out.key);
    coop_net_room_set(0, &out, NULL, false);
    if (in.ask != gs.ask) return;
    if (in.answer == COOP_ROOM_A_SAME && here) { guest_go(profile); return; }
    if (in.answer == COOP_ROOM_A_EMPTY) {
        SpCode c = here ? SP_OK : sp_create(NULL, profile);
        if ((c == SP_OK || c == SP_EXISTS) && sp_save_dir(NULL, profile, dir, sizeof dir) && world_id_set(dir, in.world)) guest_go(profile);
        else coop_room_leave("The host's world couldn't be saved here.");
        return;
    }
    if (in.answer != COOP_ROOM_A_KEPT && in.answer != COOP_ROOM_A_WORLD) return;
    if (!gs.fetching) gs.fetching = coop_net_room_fetch(0, &in, false);
    WorldPack p = {.crc = in.crc, .n = in.n, .raw = in.raw};
    int pc = coop_net_room_fetched(0, &p.data);
    char t[80];
    snprintf(t, sizeof t, "Getting the host's world: %d%%", pc < 0 ? 0 : pc);
    set_status(t);
    if (pc < 100 || !p.data) return;
    bool ok = world_unpack(&p, profile, in.world, sp_session_save_dir(), why, sizeof why);
    free(p.data);
    if (!ok) {
        LOG("[room] the host's world: %s\n", why);
        coop_room_leave("The host's world couldn't be saved here.");
        return;
    }
    if (in.answer == COOP_ROOM_A_KEPT && sp_save_dir(NULL, profile, dir, sizeof dir)) world_set_kept(dir, in.crc);
    guest_go(profile);
}

static void guest_room_tick(uint64_t now) {  // in the host's world: our saves to him, whether the room is open
    CoopRoomInfo in, out = {0};
    double age = 99;
    bool heard = coop_net_room_get(0, &in, &age);
    if (heard && (in.flags & COOP_ROOM_BYE)) { coop_room_leave("The host left the game."); return; }
    if (heard && strcmp(in.world, R.world) && (in.flags & COOP_ROOM_IN)) { coop_room_leave("The host opened another world."); return; }
    if (heard) R.open = R.open || (R.ready && (in.flags & COOP_ROOM_OPEN));
    uint8_t *data = NULL;
    bool offer = false;
    const char *dir = sp_session_save_dir();
    if (gs.offer.n && heard && in.kept == gs.offer.crc) {  // (he has it)
        world_set_kept(dir, in.kept);
        LOG("[room] the host keeps our save of his world (%u KB)\n", gs.offer.n >> 10);
        memset(&gs.offer, 0, sizeof gs.offer), offer = true, gs.kept_ns = now;
    }
    uint64_t saved = coop_save_done_ns();
    bool hurry = R.saving_ns && saved > R.saving_ns && now - saved > 600000000ull && gs.kept_ns < saved;  // (leaving)
    if (now >= gs.next_look || (hurry && !gs.offer.n)) {
        gs.next_look = now + 2000000000ull;
        int64_t newest;
        uint64_t st = world_stamp(dir, &newest);
        int64_t old = (int64_t)time(NULL) - newest;
        if (newest && st != gs.stamp && (hurry || !(old >= 0 && old < 3))) {  // (its files left alone for 3 s: whole)
            WorldPack p = {0};
            char why[300] = "";
            gs.stamp = st;
            if (!world_pack(dir, &p, why, sizeof why)) LOG("[room] our save for the host: %s\n", why);
            else if (p.crc == world_kept(dir) || p.n > WORLD_GUEST_MAX) free(p.data);
            else gs.offer = (CoopRoomInfo){.crc = p.crc, .n = p.n, .raw = p.raw}, data = p.data, offer = true;
        }
    }
    out = gs.offer;
    out.flags = COOP_ROOM_IN;
    out.kept = world_kept(dir);
    memcpy(out.world, R.world, sizeof out.world);
    memcpy(out.key, player_key(), sizeof out.key);
    coop_net_room_set(0, &out, data, offer);
}

// ------------------------------------------------------------------ both
static void players_tick(void) {  // the lobby's line, and (host) whether the room opens
    CoopLobbyEntry e[COOP_MAX_PLAYERS];
    int n = coop_net_lobby(e, COOP_MAX_PLAYERS), here = 0, ready = 0;
    for (int i = 0; i < n; i++) {
        if (!e[i].me && (e[i].age_s < 0 || e[i].age_s > 5)) continue;
        here++, ready += e[i].me ? R.ready : e[i].ready;
    }
    if (coop_net_is_host() && !R.open && here >= 2 && ready == here) {
        R.open = true;
        LOG("[room] everyone is ready (%d players): the room is open\n", here);
    }
    char t[160];
    if (R.open) snprintf(t, sizeof t, "Everyone is ready: here we go!");
    else if (here < 2) snprintf(t, sizeof t, coop_net_is_host() ? "Waiting for a player to join..." : "Waiting for the host...");
    else snprintf(t, sizeof t, "Ready: %d / %d", ready, here);
    set_status(t);
}

// Someone came into the world or went: a line on screen (coop/rest.inc's), once the room is open.
static struct { bool in[COOP_MAX_PLAYERS]; char name[COOP_MAX_PLAYERS][COOP_NAME_LEN]; bool left; char who[COOP_NAME_LEN]; uint64_t until_ns; } ts;
static pthread_mutex_t ts_m = PTHREAD_MUTEX_INITIALIZER;
static void toast_tick(uint64_t now) {
    if (!R.open || !R.in_save) { memset(ts.in, 0, sizeof ts.in); return; }
    CoopLobbyEntry e[COOP_MAX_PLAYERS];
    int n = coop_net_lobby(e, COOP_MAX_PLAYERS);
    bool heard[COOP_MAX_PLAYERS] = {0}, world[COOP_MAX_PLAYERS] = {0};
    for (int i = 0; i < n; i++) {
        int p = e[i].pid;
        if (e[i].me || p < 0 || p >= COOP_MAX_PLAYERS || e[i].age_s < 0 || e[i].age_s > 8) continue;
        heard[p] = true, world[p] = e[i].in_world;
        if (e[i].name[0]) snprintf(ts.name[p], sizeof ts.name[p], "%s", e[i].name);
    }
    for (int p = 0; p < COOP_MAX_PLAYERS; p++) {
        bool came = !ts.in[p] && world[p], went = ts.in[p] && !heard[p];  // (a loading screen is not leaving)
        if (!came && !went) continue;
        ts.in[p] = came;
        pthread_mutex_lock(&ts_m);
        ts.left = went, ts.until_ns = now + 6000000000ull;
        snprintf(ts.who, sizeof ts.who, "%s", ts.name[p]);
        pthread_mutex_unlock(&ts_m);
        LOG("[room] player %d %s\n", p, went ? "left" : "is in the world");
    }
}
bool coop_room_toast(char *out, size_t cap) {
    if (plat_now_ns() >= ts.until_ns) return false;
    extern const char *rt_tr(const char *en);
    pthread_mutex_lock(&ts_m);
    if (out) snprintf(out, cap, rt_tr(ts.left ? "%s left the game." : "%s is in the game."), ts.who[0] ? ts.who : rt_tr("the other player"));
    pthread_mutex_unlock(&ts_m);
    return true;
}

static void *worker(void *arg) {
    (void)arg;
    for (;;) {
        plat_sleep_until_ns(plat_now_ns() + TICK_NS);
        uint64_t now = plat_now_ns();
        if (R.leaving || R.next != NEXT_NONE || !coop_net_on()) continue;
        toast_tick(now);
        if (R.asking) guest_join_tick(now);
        else if (R.in_save && coop_net_is_host()) players_tick(), host_tick();
        else if (R.in_save) players_tick(), guest_room_tick(now);
    }
    return NULL;
}

// ------------------------------------------------------------------ leaving with everything saved
bool coop_room_first_load(void) {
    bool first = R.in_save && !R.loaded;
    R.loaded = true;
    return first;
}
bool coop_room_saving(void) { return R.saving_ns && !R.leaving; }
void coop_room_leave_saved(void) {
    // (not only once the room is open: a new adventure begins behind the lobby, and its host may play on alone)
    if (!R.in_save || R.saving_ns || R.leaving || !coop_net_on() || framepace_title_ui()) { coop_room_leave(NULL); return; }
    LOG("[room] leaving: saving first\n");
    R.saving_ns = plat_now_ns();
    coop_save_ask();
    menu_close_soon();
}
static void leave_tick(uint64_t now) {
    uint64_t done = coop_save_done_ns();
    bool ok = done > R.saving_ns;
    if (coop_net_is_host()) {
        for (int g = 1; g < COOP_MAX_PLAYERS && ok && R.open; g++) {
            CoopRoomInfo in;
            double age = 99;
            if (hg[g].key[0] && coop_net_room_get(g, &in, &age) && age < 5.0) ok = hg[g].kept_ns > R.saving_ns;
        }
        if (ok && now - done < 500000000ull) ok = false;
    } else ok = ok && gs.kept_ns > done;
    bool none = !ok && now - R.saving_ns > 1500000000ull && coop_save_unplayed();
    if (!ok && !none && now - R.saving_ns < 25000000000ull) return;
    if (none) LOG("[room] the opening scene is on: nothing to save yet\n");
    LOG("[room] %s after %.1f s\n", ok ? "everything is saved" : "not everything was saved", (now - R.saving_ns) / 1e9);
    coop_room_leave(NULL);
}

static bool host_in_world(void) {
    CoopLobbyEntry e[COOP_MAX_PLAYERS];
    int n = coop_net_lobby(e, COOP_MAX_PLAYERS);
    for (int i = 0; i < n; i++)
        if (e[i].pid == 0 && !e[i].me) return e[i].in_world && e[i].age_s >= 0 && e[i].age_s < 5;
    return false;
}

void coop_room_frame(void) {
    static bool notice_shown;  // (back at the solo title screen: the co-op page once, with the reason at its top)
    if (!R.notice[0] || coop_room_active()) notice_shown = false;
    else if (!notice_shown && !R.leaving && R.next == NEXT_NONE && framepace_title_ui()) {
        uint64_t t = plat_now_ns();
        if (!R.title_ns) R.title_ns = t;
        if (t - R.title_ns > 1500000000ull) {
            notice_shown = true, R.title_ns = 0;
            if (!menu_is_open()) menu_open_page(18);
        }
    }
    if (R.leaving || R.next != NEXT_NONE || !coop_room_active()) return;
    uint64_t now = plat_now_ns();
    if (!R.worker) {
        pthread_t t;
        R.worker = !pthread_create(&t, NULL, worker, NULL);
        if (R.worker) pthread_detach(t);
    }
    if (!coop_net_on()) {  // (its port stays taken, or the network is down: not alone in a room's save)
        if (coop_net_resume_pending()) { R.off_ns = 0; return; }
        if (!R.off_ns) R.off_ns = now;
        if (now - R.off_ns > 5000000000ull) coop_room_leave("The connection couldn't be started.");
        return;
    }
    R.off_ns = 0;
    if (R.saving_ns) { leave_tick(now); if (R.leaving) return; }
    if (!coop_net_is_host()) {
        double age;
        if (coop_net_host_silent(&age) && age > HOST_GONE_S) { coop_room_leave("The host is gone."); return; }
    }
    if (!framepace_title_ui()) {  // (an empty save has no title screen: the game begins at once. The lobby goes when all are ready)
        if (R.open && !R.open_ns) R.open_ns = now, menu_close_soon();
        return;
    }
    if (!R.title_ns) R.title_ns = now;
    if (R.in_save && !R.open && !R.page_shown && now - R.title_ns > 1500000000ull) {
        R.page_shown = true;
        if (!menu_is_open()) menu_open_page(18);  // (the co-op page: the lobby)
    }
    if (R.open && !R.continued) {
        // (user, 2026-12-22) it is the host's world: a guest loads it once the host is in it
        if (!R.open_ns) {
            R.open_ns = now;
            menu_close_soon();
            if (!coop_net_is_host()) room_screen_wait(), LOG("[room] waiting for the host to be in the world\n");
        }
        if (!coop_net_is_host() && !host_in_world() && now - R.open_ns < HOST_LOAD_NS) return;
        if (!coop_net_is_host()) LOG("[room] the host is in the world: ours loads (%.1f s)\n", (now - R.open_ns) / 1e9);
        R.continued = true;
        room_screen_start();
        menu_close_soon();
        input_auto_continue_now();
    }
}

RT_ON_RESET(coop_room_reset) { memset(hg, 0, sizeof hg), memset(&gs, 0, sizeof gs); }
