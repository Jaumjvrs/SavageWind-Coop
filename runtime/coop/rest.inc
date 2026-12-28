// Part of runtime/coop.c (included there, same translation unit):
// (107, REST) Campfire / inn rest vote & shared clock advance.
// - Host option g_settings.coop_rest_mode: 0 = Vote (all players, default), 1 = Host only.
// - Kill switch: SAVAGEWIND_COOP_REST=0 disables rest vote / interception.
// - Detects Demo007_0 (campfire / bed) and Demo007_2 (inn) clock jumps, reverts unilateral clock jumps
//   while voting, opens a 15 s vote across all world players (Hold D-Pad Down 0.8 s to agree), and
//   commits on the Host's TimeMgr clock once all world players agree so everyone advances together.
#define REST_VOTE_NS     15000000000ull
#define REST_HOLD_NS     800000000ull
#define REST_NOTICE_NS   3500000000ull
#define REST_BTN_DOWN    (1ull << 15)  // BTN_DOWN (runtime/hle/input.c)

static uint64_t rst_watch_until_ns;  // (RESTFIX) keep looking for the rest's clock jump until then
static pthread_mutex_t rst_hud_lock = PTHREAD_MUTEX_INITIALIZER;
static CoopRestHud rst_hud_cur;

static struct {
    bool in_demo007;
    bool demo007_handled;
    float pre_rest_hour;
    int demo007_hint_hour;
    bool vote_active;
    uint8_t next_vote_id;
    uint8_t vote_id;
    uint8_t proposer;
    uint8_t target_hour;
    uint32_t accepted_mask;
    bool local_accepted;
    uint64_t vote_start_ns;
    uint64_t vote_end_ns;
    uint64_t hold_start_ns;
    uint64_t notice_until_ns;
    char notice_text[128];
    volatile int dev_propose_hour;
    volatile int dev_vote;  // 1 accept, -1 decline
    volatile int dev_cost;  // (RESTTP dev) `coop rest propose <h> <cost>`: pay this, as an inn would
    volatile int dev_mode;  // 0 vote, 1 host_only, -1 none
    int32_t rupee_calm;     // (RESTTP) our rupees the last frame no event ran (before an innkeeper's talk)
    int32_t refund;         // (RESTTP) what our inn stay cost, given back if the vote fails
    bool refund_due;
    int tp_to;              // (RESTTP) pid + 1 of the sleeper we go to after a passed vote (0: none)
    uint64_t tp_until;
} rst = {.pre_rest_hour = -1.0f, .dev_mode = -1};

// (RESTTP, 2026-12-03) A passed rest vote takes every other player to the
// sleeper (the teleport-to-partner jump, tpbuddy_frame), so nobody skips time from elsewhere; a failed or
// timed-out vote gives the sleeper back what the inn cost (the game's own scene already played and took it).
// SAVAGEWIND_COOP_RESTTP=0: off.
static bool resttp_on(void) {
    static int on = -1;
    return sw_on_c(RESTTP, &on);
}
static int rest_me(void) {
    int me = coop_net_my_id();
    return me < 0 || me >= COOP_MAX_PLAYERS ? (coop_net_is_host() ? 0 : 1) : me;
}
static void rest_committed(uint8_t proposer, uint64_t now) {
    rst.refund = 0, rst.refund_due = false;
    if (!resttp_on() || proposer >= COOP_MAX_PLAYERS || proposer == rest_me()) return;
    rst.tp_to = proposer + 1, rst.tp_until = now + 40000000000ull;
    LOG("[coop] rest: the vote passed: we go to the sleeper (player %u)\n", (unsigned)proposer);
}
static void rest_failed(uint8_t proposer) {
    if (resttp_on() && proposer == rest_me() && rst.refund > 0) rst.refund_due = true;
    else rst.refund = 0;
}

static bool rest_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(REST);
    return on != 0;
}

static int rest_mode_effective(void) {
    if (rst.dev_mode == COOP_REST_VOTE || rst.dev_mode == COOP_REST_HOST_ONLY) {
        g_settings.coop_rest_mode = rst.dev_mode;
        rst.dev_mode = -1;
    }
    coop_net_set_rest_mode(g_settings.coop_rest_mode);
    if (!coop_net_on()) return g_settings.coop_rest_mode == COOP_REST_HOST_ONLY ? COOP_REST_HOST_ONLY : COOP_REST_VOTE;
    int m = coop_net_rest_mode();
    return m == COOP_REST_HOST_ONLY ? COOP_REST_HOST_ONLY : COOP_REST_VOTE;
}

static const char *rest_hour_name(int h) {
    if (h == 5) return "Morning";
    if (h == 12) return "Noon";
    return "Night";
}

static float rest_hour_diff(float a, float b) {
    float d = fabsf(a - b);
    return d > 12.0f ? 24.0f - d : d;
}

static int rest_snap_target(float h) {
    if (h < 0.0f) return 0;
    if (rest_hour_diff(h, 5.0f) < 1.2f) return 5;
    if (rest_hour_diff(h, 12.0f) < 1.2f) return 12;
    if (rest_hour_diff(h, 21.0f) < 1.2f) return 21;
    return 0;
}

static void rest_set_notice(uint64_t now, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(rst.notice_text, sizeof rst.notice_text, fmt, ap);
    va_end(ap);
    rst.notice_until_ns = now + REST_NOTICE_NS;
}

static void rest_send(uint8_t what, uint8_t proposer, uint8_t target_hour, uint8_t vote_id) {
    CoopRest e = {what, proposer, target_hour, vote_id};
    if (!coop_rest_ok(&e)) return;
    coop_net_send_event(COOP_EV_REST, &e, sizeof e);
}

static void rest_check_commit(uint64_t now) {
    if (!rst.vote_active || !coop_net_is_host()) return;
    uint32_t needed = coop_net_world_players(5.0) | 1u;  // host (bit 0) + all connected world guests
    if ((rst.accepted_mask & needed) != needed) return;
    uint8_t th = rst.target_hour, prop = rst.proposer, vid = rst.vote_id;
    test_warp_set_hour((float)th);
    coop_net_set_hour((float)th);
    rest_send(COOP_REST_EV_COMMIT, prop, th, vid);
    rst.vote_active = false;
    rst.hold_start_ns = 0;
    rest_set_notice(now, "Rested until %s (%02d:00)", rest_hour_name(th), (int)th);
    LOG("[coop] rest: all players agreed! Host clock -> %02d:00 (vote_id=%u)\n", (int)th, (unsigned)vid);
    rest_committed(prop, now);
}

static void rest_propose_local(uint64_t now, int target_hour, bool revert_clock, float hold_hour) {
    if (target_hour != 5 && target_hour != 12 && target_hour != 21) return;
    uint32_t others = coop_net_world_players(5.0);
    if (!others) {
        if (!revert_clock) {
            test_warp_set_hour((float)target_hour);
            coop_net_set_hour((float)target_hour);
        }
        return;
    }
    int mode = rest_mode_effective();
    if (mode == COOP_REST_HOST_ONLY) {
        if (!coop_net_is_host()) {
            if (revert_clock && hold_hour >= 0.0f) test_warp_set_hour(hold_hour);
            rest_set_notice(now, "Only the host can rest");
            LOG("[coop] rest: guest rest blocked (Host only mode)\n");
            return;
        }
        uint8_t vid = ++rst.next_vote_id;
        if (!vid) vid = ++rst.next_vote_id;
        test_warp_set_hour((float)target_hour);
        coop_net_set_hour((float)target_hour);
        rest_send(COOP_REST_EV_COMMIT, 0, (uint8_t)target_hour, vid);
        rest_set_notice(now, "Rested until %s (%02d:00)", rest_hour_name(target_hour), target_hour);
        LOG("[coop] rest: host rested until %s (%02d:00, Host only mode)\n", rest_hour_name(target_hour), target_hour);
        return;
    }
    // Vote mode: hold proposer's clock to host clock until everyone agrees
    rst.refund = 0, rst.refund_due = false;
    int32_t cur_rupee = 0;
    if (revert_clock && rst.rupee_calm > 0 && sinv_rupee_now(&cur_rupee) && rst.rupee_calm - cur_rupee > 0 &&
        rst.rupee_calm - cur_rupee <= 200) {
        rst.refund = rst.rupee_calm - cur_rupee;
        LOG("[coop] rest: the stay cost %d rupees (given back if the vote fails)\n", (int)rst.refund);
    }
    if (revert_clock && hold_hour >= 0.0f) {
        test_warp_set_hour(hold_hour);
        if (coop_net_is_host()) coop_net_set_hour(hold_hour);
    }
    uint8_t vid = ++rst.next_vote_id;
    if (!vid) vid = ++rst.next_vote_id;
    int me = coop_net_my_id();
    if (me < 0 || me >= COOP_MAX_PLAYERS) me = coop_net_is_host() ? 0 : 1;
    rst.vote_active = true;
    rst.vote_id = vid;
    rst.proposer = (uint8_t)me;
    rst.target_hour = (uint8_t)target_hour;
    rst.accepted_mask = 1u << me;
    rst.local_accepted = true;
    rst.hold_start_ns = 0;
    rst.vote_start_ns = now;
    rst.vote_end_ns = now + REST_VOTE_NS;
    rest_send(COOP_REST_EV_PROPOSE, (uint8_t)me, (uint8_t)target_hour, vid);
    LOG("[coop] rest: proposed rest until %s (%02d:00), vote_id=%u\n", rest_hour_name(target_hour), target_hour, (unsigned)vid);
}

static void rest_accept_local(uint64_t now) {
    if (!rst.vote_active || rst.local_accepted) return;
    int me = coop_net_my_id();
    if (me < 0 || me >= COOP_MAX_PLAYERS) me = coop_net_is_host() ? 0 : 1;
    rst.local_accepted = true;
    rst.hold_start_ns = 0;
    rst.accepted_mask |= 1u << me;
    LOG("[coop] rest: local player %d agreed (vote_id=%u)\n", me, (unsigned)rst.vote_id);
    if (coop_net_is_host()) {
        rest_check_commit(now);
    } else {
        rest_send(COOP_REST_EV_ACCEPT, rst.proposer, rst.target_hour, rst.vote_id);
    }
}

static void rest_decline_local(uint64_t now) {
    if (!rst.vote_active) return;
    uint8_t vid = rst.vote_id, prop = rst.proposer, th = rst.target_hour;
    rst.vote_active = false;
    rst.hold_start_ns = 0;
    rest_send(COOP_REST_EV_CANCEL, prop, th, vid);
    rest_set_notice(now, "Rest vote declined");
    LOG("[coop] rest: local player declined vote_id=%u\n", (unsigned)vid);
}

// (gate.inc world_event_from) COOP_EV_REST from player `origin`
static void rest_ev(const uint8_t *data, int len, int origin) {
    if (!rest_on() || len != (int)sizeof(CoopRest) || origin < 0 || origin >= COOP_MAX_PLAYERS) return;
    CoopRest e;
    memcpy(&e, data, sizeof e);
    if (!coop_rest_ok(&e)) {
        LOG("[coop] rest: dropped invalid rest event\n");
        return;
    }
    uint64_t now = plat_now_ns();
    if (e.what == COOP_REST_EV_PROPOSE) {
        if (rest_mode_effective() == COOP_REST_HOST_ONLY && origin != 0) return;
        rst.vote_active = true;
        rst.vote_id = e.vote_id;
        rst.proposer = (uint8_t)origin;
        rst.target_hour = e.target_hour;
        rst.accepted_mask = 1u << origin;
        rst.local_accepted = false;
        rst.hold_start_ns = 0;
        rst.vote_start_ns = now;
        rst.vote_end_ns = now + REST_VOTE_NS;
        LOG("[coop] rest: player %d proposed rest until %s (%02d:00), vote_id=%u\n",
            origin, rest_hour_name(e.target_hour), (int)e.target_hour, (unsigned)e.vote_id);
    } else if (e.what == COOP_REST_EV_ACCEPT) {
        if (!rst.vote_active || e.vote_id != rst.vote_id) return;
        rst.accepted_mask |= 1u << origin;
        LOG("[coop] rest: player %d agreed (vote_id=%u, mask=0x%x)\n", origin, (unsigned)e.vote_id, rst.accepted_mask);
        if (coop_net_is_host()) rest_check_commit(now);
    } else if (e.what == COOP_REST_EV_COMMIT) {
        if (origin != 0) return;  // only the host commits shared clock advances
        test_warp_set_hour((float)e.target_hour);
        rst.vote_active = false;
        rst.hold_start_ns = 0;
        rest_set_notice(now, "Rested until %s (%02d:00)", rest_hour_name(e.target_hour), (int)e.target_hour);
        LOG("[coop] rest: committed by host! Clock -> %02d:00 (vote_id=%u)\n", (int)e.target_hour, (unsigned)e.vote_id);
        rest_committed(e.proposer, now);
    } else if (e.what == COOP_REST_EV_CANCEL) {
        if (rst.vote_active && e.vote_id == rst.vote_id) {
            rst.vote_active = false;
            rst.hold_start_ns = 0;
            rest_set_notice(now, "Rest vote cancelled");
            LOG("[coop] rest: vote_id=%u cancelled by player %d\n", (unsigned)e.vote_id, origin);
            rest_failed(rst.proposer);
        }
    }
}

static void rest_hud_publish(uint64_t now) {
    CoopRestHud h = {0};
    if (rst.vote_active && now < rst.vote_end_ns) {
        double rem = (double)(rst.vote_end_ns - now) / 1e9;
        int secs = (int)ceil(rem);
        if (secs < 1) secs = 1;
        h.secs = secs;
        h.target_hour = rst.target_hour;
        const char *tname = rest_hour_name(rst.target_hour);
        if (!rst.local_accepted) {
            char pname[COOP_NAME_LEN] = "";
            if (!coop_net_player_name(rst.proposer, pname, sizeof pname) || !pname[0])
                snprintf(pname, sizeof pname, rst.proposer == 0 ? "Host" : "Player %d", (int)rst.proposer + 1);
            h.kind = 1;
            if (rst.hold_start_ns && now > rst.hold_start_ns) {
                float f = (float)(now - rst.hold_start_ns) / (float)REST_HOLD_NS;
                h.hold_frac = f > 1.0f ? 1.0f : f;
            }
            snprintf(h.text, sizeof h.text, "%s wants to rest until %s - Hold D-Pad Down to agree (%ds)",
                     pname, tname, secs);
        } else {
            h.kind = 2;
            snprintf(h.text, sizeof h.text, "Waiting for others to rest until %s (%ds)...", tname, secs);
        }
    } else if (now < rst.notice_until_ns && rst.notice_text[0]) {
        h.kind = 3;
        snprintf(h.text, sizeof h.text, "%s", rst.notice_text);
    }
    pthread_mutex_lock(&rst_hud_lock);
    rst_hud_cur = h;
    pthread_mutex_unlock(&rst_hud_lock);
}

bool coop_rest_hud(CoopRestHud *out) {
    if (coop_room_saving()) {
        if (out) {
            extern const char *rt_tr(const char *en);
            memset(out, 0, sizeof *out);
            out->kind = 3;
            snprintf(out->text, sizeof out->text, "%s", rt_tr("Saving before you leave..."));
        }
        return true;
    }
    if (story_waiting) {  // (story.inc) one of two at a cutscene both see
        if (out) {
            memset(out, 0, sizeof *out);
            out->kind = 3;
            char who[COOP_NAME_LEN] = "";
            int p = coop_net_partner_id();
            extern const char *rt_tr(const char *en);
            if (p < 0 || !coop_net_player_name(p, who, sizeof who) || !who[0]) snprintf(who, sizeof who, "%s", rt_tr("the other player"));
            snprintf(out->text, sizeof out->text, rt_tr("1/2 - waiting for %s to start the scene"), who);
        }
        return true;
    }
    pthread_mutex_lock(&rst_hud_lock);
    CoopRestHud h = rst_hud_cur;
    pthread_mutex_unlock(&rst_hud_lock);
    if (h.kind <= 0 && coop_room_toast(h.text, sizeof h.text)) h.kind = 3;
    if (h.kind <= 0) return false;
    if (out) *out = h;
    return true;
}

static void rest_frame(Cpu *c) {
    uint64_t now = plat_now_ns();
    (void)rest_mode_effective();  // keep host's coop_rest_mode synced every frame
    if (!rest_on()) {
        rst.vote_active = false;
        rst.notice_until_ns = 0;
        rest_hud_publish(now);
        return;
    }

    // Dev commands
    int dp = rst.dev_propose_hour;
    if (dp) {
        rst.dev_propose_hour = 0;
        rest_propose_local(now, dp, false, -1.0f);
        int32_t cur = 0, cost = rst.dev_cost;
        rst.dev_cost = 0;
        if (cost > 0 && resttp_on() && rst.vote_active && sinv_rupee_now(&cur)) {
            if (cur < cost) sinv_rupee_set(c, cost, NULL), cur = cost;  // (dev: a test save may hold none)
            sinv_rupee_set(c, cur - cost, NULL);
            rst.refund = cost;
            LOG("[coop] rest: (dev) paid %d rupees for the stay (%d -> %d)\n", (int)cost, (int)cur, (int)(cur - cost));
        }
    }
    int dv = rst.dev_vote;
    if (dv) {
        rst.dev_vote = 0;
        if (dv > 0) rest_accept_local(now);
        else rest_decline_local(now);
    }
    // (RESTTP) rupees before any talk / scene; the refund of a failed vote once we are out of the scene
    if (resttp_on() && local_in_world() && !framepace_in_event()) {
        int32_t r = 0;
        if (rst.refund_due && sinv_rupee_now(&r)) {
            sinv_rupee_set(c, r + rst.refund, NULL);
            LOG("[coop] rest: the vote failed: the stay's %d rupees given back (%d -> %d)\n", (int)rst.refund, (int)r,
                (int)(r + rst.refund));
            rst.refund = 0, rst.refund_due = false;
        }
        if (sinv_rupee_now(&r)) rst.rupee_calm = r;
    }

    // Watch active Demo007_* (campfire / bed / inn) event for local clock jump
    uint64_t mgr = g_site.event_mgr ? LD64(g_site.event_mgr) : 0;
    uint64_t ev = in_guest(mgr) ? LD64(mgr + 0x1d2b8) : 0;
    char flow[64] = "", entry[64] = "";
    if (in_guest(ev)) {
        text_at(LD64(ev + 0x68), flow, sizeof flow);
        text_at(LD64(ev + 0xc0), entry, sizeof entry);
        // (2026-12-02, user report at Kakariko's inn, paraphrased: the voting to sleep still isn't working) an inn's sleep is called from
        // inside the innkeeper's talk (Npc_Kakariko011 -> Demo007_2 / INN_Night): the running event keeps the talk's
        // name, so look at the called cutscene too (story.inc). SAVAGEWIND_COOP_RESTCALL=0: as before.
        static int restcall = -1;
        char cf[48], ce[48];
        if (!starts(flow, "Demo007_") && sw_on_c(RESTCALL, &restcall) && calldemo_current(ev, cf, ce) &&
            starts(cf, "Demo007_")) {
            snprintf(flow, sizeof flow, "%s", cf);
            snprintf(entry, sizeof entry, "%s", ce);
        }
    }
    // (2026-12-02, RESTFIX) the guest's clock is not pulled to the host's during the rest scene (world.inc
    // time_hold_until_ns), and the jump is still looked for 4 s after the scene ends (in case the game sets the hour
    // as it closes). SAVAGEWIND_COOP_RESTFIX=0: as before.
    static int restfix = -1;
    bool fix = sw_on_c(RESTFIX, &restfix);
    bool in_rest = starts(flow, "Demo007_");
    if (in_rest && fix) time_hold_until_ns = now + 4000000000ull, rst_watch_until_ns = now + 4000000000ull;
    if (in_rest || (fix && rst.in_demo007 && now < rst_watch_until_ns)) {
        if (!rst.in_demo007) {
            rst.in_demo007 = true;
            rst.demo007_handled = false;
            rst.pre_rest_hour = test_warp_hour(NULL);
            rst.demo007_hint_hour = strstr(entry, "Morning") ? 5 : strstr(entry, "Noon") ? 12 : strstr(entry, "Night") ? 21 : 0;
            LOG("[coop] rest: entered %s / %s (hour=%.2f)\n", flow, entry, rst.pre_rest_hour);
        }
        if (!rst.demo007_handled) {
            float cur_h = test_warp_hour(NULL);
            if (rst.pre_rest_hour >= 0.0f && cur_h >= 0.0f && rest_hour_diff(cur_h, rst.pre_rest_hour) > 0.5f) {
                int th = rest_snap_target(cur_h);
                if (!th) th = rst.demo007_hint_hour;
                if (th) {
                    rst.demo007_handled = true;
                    float hold_h = rst.pre_rest_hour;
                    if (!coop_net_is_host()) {
                        float hh = -1.0f;
                        double age = 99.0;
                        if (coop_net_remote_hour(&hh, &age) && age < 5.0 && hh >= 0.0f) hold_h = hh;
                    }
                    rest_propose_local(now, th, true, hold_h);
                }
            }
        }
    } else if (rst.in_demo007) {
        if (!rst.demo007_handled)
            LOG("[coop] rest: rest scene over, no clock jump seen (hour %.2f -> %.2f)\n", rst.pre_rest_hour,
                test_warp_hour(NULL));
        rst.in_demo007 = false;
        rst.demo007_handled = false;
    }

    // Active vote timer and Hold D-Pad Down to agree
    if (rst.vote_active) {
        if (now >= rst.vote_end_ns) {
            uint8_t vid = rst.vote_id, prop = rst.proposer, th = rst.target_hour;
            rst.vote_active = false;
            rst.hold_start_ns = 0;
            if (coop_net_is_host()) rest_send(COOP_REST_EV_CANCEL, prop, th, vid);
            rest_set_notice(now, "Rest vote timed out");
            LOG("[coop] rest: vote_id=%u timed out\n", (unsigned)vid);
            rest_failed(prop);
        } else {
            if (!rst.local_accepted && local_in_world()) {
                if (input_buttons_now() & REST_BTN_DOWN) {
                    if (!rst.hold_start_ns) rst.hold_start_ns = now;
                    else if (now - rst.hold_start_ns >= REST_HOLD_NS) rest_accept_local(now);
                } else {
                    rst.hold_start_ns = 0;
                }
            }
            if (coop_net_is_host() && rst.vote_active) rest_check_commit(now);
        }
    }

    rest_hud_publish(now);
}

static void rest_reset(void) {
    memset(&rst, 0, sizeof rst);
    rst.pre_rest_hour = -1.0f;
    rst.dev_mode = -1;
    pthread_mutex_lock(&rst_hud_lock);
    memset(&rst_hud_cur, 0, sizeof rst_hud_cur);
    pthread_mutex_unlock(&rst_hud_lock);
}

static void rest_cmd(int argc, char **argv, ControlReply *r) {
    if (argc >= 4 && !strcmp(argv[2], "propose")) {
        int h = atoi(argv[3]);
        if (h != 5 && h != 12 && h != 21) {
            control_fail(r, "Usage: coop rest propose <5|12|21>");
            return;
        }
        rst.dev_cost = argc >= 5 ? atoi(argv[4]) : 0;
        rst.dev_propose_hour = h;
        control_field_int(r, "propose", h);
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "vote")) {
        int v = atoi(argv[3]);
        rst.dev_vote = v ? 1 : -1;
        control_field_bool(r, "accept", v != 0);
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "mode")) {
        int m = atoi(argv[3]);
        if (m != 0 && m != 1) {
            control_fail(r, "Usage: coop rest mode <0|1>");
            return;
        }
        rst.dev_mode = m;
        control_field_int(r, "mode", m);
        return;
    }
    if (argc >= 3 && !strcmp(argv[2], "status")) {
        float h = test_warp_hour(NULL);
        control_field_int(r, "mode", coop_net_rest_mode());
        control_field_bool(r, "vote_active", rst.vote_active);
        control_field_int(r, "target_hour", (int)rst.target_hour);
        control_field_int(r, "proposer", (int)rst.proposer);
        control_field_int(r, "vote_id", (int)rst.vote_id);
        control_field_bool(r, "local_accepted", rst.local_accepted);
        control_field_num(r, "hour", h);
        CoopRestHud hud = {0};
        bool has_hud = coop_rest_hud(&hud);
        control_field_int(r, "hud_kind", has_hud ? hud.kind : 0);
        control_field_str(r, "hud_text", has_hud ? hud.text : "");
        return;
    }
    control_fail(r, "Usage: coop rest propose <5|12|21> | vote <1|0> | mode <0|1> | status");
}
