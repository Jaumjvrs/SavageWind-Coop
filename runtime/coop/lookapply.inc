// Part of runtime/coop.c (included there, same translation unit).
// (2026-12-01, LOOKAPPLY) Options > Co-op "Apply look": "Your look" is read once per game start (services/fs.c: the
// look's files replace Link's models when the RomFS opens, its sizes go into the resource table, and Link's body is
// loaded and kept from the first frames), so a new look needs the game to start again. This restarts it in place
// (rt_request_reboot, the same restart as Leave / a language change: this process, its window, its environment,
// its split-screen pane and controller stay), stops at the title screen (the player picks Continue or Load), and brings co-op back:
//   - the network is stopped (the others see this player leave) and started again after the restart with the same
//     mode, address, port, room code and name (coop_net_resume_*); the others see the player come back with the look;
//   - player 1 of a split screen: the restart ends the other players' games (coop_split_reboot), so they are added
//     again, with the same controllers and layout, once player 1 is back in the world.
// SAVAGEWIND_COOP_LOOKAPPLY=0 hides the button (coop_menu.mm).
static int lookapply_pads[4], lookapply_n, lookapply_at, lookapply_layout, lookapply_fail, lookapply_host;
static bool lookapply_wait_boot;  // (set until the restart has happened: nothing starts again before it)

void coop_lookapply_restart(void) {
    extern void input_auto_continue_once(void);   // (runtime/hle/input.c)
    extern void rt_request_reboot(int kind);       // (runtime/main.c; 1: the game again)
    lookapply_n = coop_split_players(lookapply_pads, 4, &lookapply_layout);
    lookapply_host = coop_split_host_pad();
    lookapply_at = lookapply_fail = 0;
    lookapply_wait_boot = true;
    bool net = coop_net_resume_arm();
    LOG("[coop] look apply: restarting the game for look %d (co-op %s, %d split-screen player%s to add again)\n",
        g_settings.coop_look, net ? "comes back by itself" : "off", lookapply_n, lookapply_n == 1 ? "" : "s");
    if (net) coop_net_stop();
    // (2026-12-02, user report, paraphrased: it automatically clicked continue and loaded my last save) the restart now stops at the
    // title screen, so the player picks Continue or Load; SAVAGEWIND_COOP_LOOKAPPLY_CONTINUE=1 brings the old Continue back
    { const char *e = sw_text(LOOKAPPLY_CONTINUE); if (e && *e == '1') input_auto_continue_once(); }
    rt_request_reboot(1);
}

RT_ON_RESET(coop_lookapply_reset) { lookapply_wait_boot = false; }

static void lookapply_frame(void) {  // (game thread, each frame)
    if (lookapply_wait_boot || coop_room_restarting()) return;
    coop_net_resume_poll();
    if (lookapply_at >= lookapply_n) return;
    if (coop_net_resume_pending() || !local_in_world() || coop_split_pending()) return;
    if (coop_split_count() >= lookapply_n) { lookapply_at = lookapply_n; return; }  // (back by themselves: Join with a controller)
    if (coop_split_join(lookapply_host, lookapply_layout, lookapply_pads[lookapply_at])) {
        LOG("[coop] look apply: adding split-screen player %d again (controller %d)\n", lookapply_at + 2,
            lookapply_pads[lookapply_at]);
        lookapply_at++;
    } else if (++lookapply_fail > 600) {
        LOG("[coop] look apply: could not add the split-screen players again (Split screen > Add a player)\n");
        lookapply_at = lookapply_n;
    }
}
