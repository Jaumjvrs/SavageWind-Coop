// Part of runtime/coop.c (included there, same translation unit): (RELOADGUARD) loading a save sends nothing to the
// other game.
// Split test 2026-12-04 (00:17, ONEWORLD, both players loaded a save from the pause menu twice): a load runs the event
// Demo025_2 (the game puts the save's data back: flags, enemy life), then tears the world down, then the Link stands up
// again in Demo025_0. Player 1's modules took that for play: 4 crates "broke here (gone)" and were sent, 10 shared drops
// "vanished here: told the other game", enemy weapon slots "dropped (sent)", map flags of the save "gone: turned on
// here: sent". Player 2's game then deleted those crates (farbreak -> gone.inc) and items from its own world. A load
// rewinds only the loader's world, so from the start of Demo025_2 until the Link is back (a Demo025_0 over, or back in
// the world after the load, +3 s; at most 60 s) those sends are skipped: breaks and vanished drops are dropped, flags
// and weapon slots are taken as the new baseline. SAVAGEWIND_COOP_RELOADGUARD=0: off.
#define RELOAD_EVENT "Demo025_2"
#define RELOAD_GAMEOVER_EVENT "Demo006_0"
#define RELOAD_WAKE_EVENT "Demo025_0"
#define RELOAD_GSM_PTR 0x7001e166e8ull
#define RELOAD_GSM_STATE 0x3c
#define RELOAD_SCENE_ST 0x7001e11da4ull
#define RELOAD_SETTLE_NS 3000000000ull
#define RELOAD_MAX_NS 60000000000ull
static struct { bool on, woke; uint64_t since_ns, end_ns; } rguard;
static bool rguard_had_world;  // stays true across death (avatar.inc zeroes world_since_ns 3.5 s after death)
static void enemies_save_loaded(void);  // (enemies.inc, #80 SAVELOADHP)
static bool reload_guard(void) { return rguard.on; }
// (118, HOSTSAVE) a load our code asks for (hostsave.inc: the host loads, so we load too; `coop sv load`) runs no
// Demo025_2: the guard is switched on here as that event would.
static void reload_guard_start(const char *why) {
    static int on_c = -1;
    if (!sw_on_c(RELOADGUARD, &on_c)) return;
    if (!rguard.on) {
        LOG("[coop] reload: a save is loading (%s): nothing of the teardown is sent\n", why);
        enemies_save_loaded();
    }
    rguard.on = true, rguard.woke = false, rguard.since_ns = plat_now_ns(), rguard.end_ns = 0;
}
static void reload_guard_frame(uint64_t now) {
    static int on_c = -1;
    if (!sw_on_c(RELOADGUARD, &on_c)) return;
    bool ev = framepace_in_event();
    const char *nm = ev ? framepace_event_name() : "";
    if (ev && !strncmp(nm, RELOAD_EVENT, sizeof RELOAD_EVENT - 1)) {
        if (!rguard.on) {
            LOG("[coop] reload: a save is loading (%s): nothing of the teardown is sent\n", nm);
            enemies_save_loaded();
        }
        rguard.on = true, rguard.woke = false, rguard.since_ns = now, rguard.end_ns = 0;
        return;
    }
    if (local_in_world()) rguard_had_world = true;
    // Game Over Continue (Demo006_0) loads a save without Demo025_2. Only arm once a real scene load is underway
    // (scene != 0) with either Demo006_0 active or GameSaveMgr reading a save (state 5), so revive-window mode
    // (which briefly starts and aborts Demo006_0 in place with scene == 0) never trips the guard.
    if (!rguard.on && rguard_had_world) {
        uint32_t scene = LD32(RELOAD_SCENE_ST);
        if (scene) {
            uint64_t gsm = LD64(RELOAD_GSM_PTR);
            bool go_load = ev && !strncmp(nm, RELOAD_GAMEOVER_EVENT, sizeof RELOAD_GAMEOVER_EVENT - 1);
            bool gsm_load = in_guest(gsm) && LD32(gsm + RELOAD_GSM_STATE) == 5;
            if (go_load || gsm_load) {
                LOG("[coop] reload: a save is loading (%s): nothing of the teardown is sent\n",
                    go_load ? "Demo006_0 load" : "save load");
                enemies_save_loaded();
                rguard.on = true, rguard.woke = false, rguard.since_ns = now, rguard.end_ns = 0;
                return;
            }
        }
    }
    if (!rguard.on) return;
    if (ev && !strncmp(nm, RELOAD_WAKE_EVENT, sizeof RELOAD_WAKE_EVENT - 1)) rguard.woke = true;
    bool back = (rguard.woke && !ev) || (last_local.world_since_ns > rguard.since_ns && local_in_world());
    if (back && !rguard.end_ns) rguard.end_ns = now + RELOAD_SETTLE_NS;
    bool timeout = now - rguard.since_ns > RELOAD_MAX_NS;
    if ((rguard.end_ns && now >= rguard.end_ns) || timeout) {
        rguard.on = false;
        LOG("[coop] reload: over (%s)\n", timeout ? "timed out" : "our Link is back");
    }
}
