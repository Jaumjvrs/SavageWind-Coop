// Part of runtime/coop.c (included there, same translation unit):
// (2026-12-05, PARTYHUD, protocol 114, GitHub #42) A small panel with every partner's hearts and stamina. Each game
// sends its own (COOP_EV_VITALS) when they change (at most 5 times a second) and every second; the overlay
// (ui/menu.mm coop_party_draw) draws one row per partner heard from in the last 4 s. Memory as in splithud.inc: life =
// player actor +0x848 (s32, quarter hearts), PlayerInfo +0xa0 max life (float quarters), +0xa4 / +0xa8 stamina / max
// (floats, 1000 a wheel). Downed comes from downed.inc. Options > Co-op "Party panel" (coop_party_hud) shows or hides
// it; the vitals are always sent. SAVAGEWIND_COOP_PARTYHUD=0: neither sent nor shown.
#define PARTY_MIN_NS 200000000ull
#define PARTY_REFRESH_NS 1000000000ull
#define PARTY_STALE_NS 4000000000ull
static struct {
    CoopVitals sent;
    bool sent_any;
    uint64_t sent_ns;
    struct { CoopVitals v; uint64_t ns; } from[COOP_MAX_PLAYERS];
    int seq;  // (rows: odd while written)
    int n;
    CoopPartyRow rows[COOP_MAX_PLAYERS];
} party;
static bool party_on(void) {
    static int on = -1;
    return sw_on_c(PARTYHUD, &on);
}
static void party_ev(const uint8_t *data, int len, int origin) {
    CoopVitals e;
    if (!party_on() || len != (int)sizeof e || origin < 0 || origin >= COOP_MAX_PLAYERS) return;
    memcpy(&e, data, sizeof e);
    if (!coop_vitals_ok(&e)) return;
    if (!party.from[origin].ns) LOG("[coop] party: player %d %d/%d quarter hearts, stamina %u/%u\n", origin, e.life, e.life_max, e.stamina, e.stamina_max);
    party.from[origin].v = e, party.from[origin].ns = plat_now_ns();
}
// Our own vitals; false: not readable now (loading, menus)
static bool party_read(CoopVitals *v) {
    uint64_t pinfo = player_info_ptr(), pa = pinfo ? LD64(pinfo + 0x60) : 0;
    if (!pinfo || !in_guest(pa) || !local_in_world()) return false;
    float life = (float)(int32_t)LD32(pa + HUD_LIFE), lmax = LDF32(pinfo + HUD_PI_LIFE_MAX);
    float st = LDF32(pinfo + HUD_PI_STAMINA), smax = LDF32(pinfo + HUD_PI_STAMINA_MAX);
    if (!isfinite(life) || !isfinite(lmax) || !isfinite(st) || !isfinite(smax)) return false;
    memset(v, 0, sizeof *v);
    v->life = (int16_t)(life < 0 ? 0 : life > 200 ? 200 : life);
    v->life_max = (int16_t)(lmax < 1 ? 1 : lmax > 200 ? 200 : lmax);
    v->stamina = (uint16_t)(st < 0 ? 0 : st > 6000 ? 6000 : st + 0.5f);
    v->stamina_max = (uint16_t)(smax < 1 ? 1 : smax > 6000 ? 6000 : smax + 0.5f);
    return coop_vitals_ok(v);
}
// (dev) coop party life <quarters>: sets our life (a raw write, for tests); coop party show: the rows
static volatile int party_dev_life = -1, party_dev_stamina = -1;
static void party_cmd(int argc, char **argv, ControlReply *r) {
    if (argc == 4 && !strcmp(argv[2], "life")) {
        party_dev_life = atoi(argv[3]);
        control_field_int(r, "life", party_dev_life);
        return;
    }
    if (argc == 4 && !strcmp(argv[2], "stamina")) {
        party_dev_stamina = atoi(argv[3]);
        control_field_int(r, "stamina", party_dev_stamina);
        return;
    }
    if (!strcmp(argv[2], "show")) {
        CoopPartyRow rows[COOP_MAX_PLAYERS];
        int n = party.n < COOP_MAX_PLAYERS ? party.n : COOP_MAX_PLAYERS;
        memcpy(rows, party.rows, sizeof rows);
        char s[512];
        int k = snprintf(s, sizeof s, "party: %d row(s), panel %s, sent %d/%d", n, g_settings.coop_party_hud ? "on" : "off",
                         party.sent.life, party.sent.life_max);
        for (int i = 0; i < n && k < (int)sizeof s - 80; i++)
            k += snprintf(s + k, sizeof s - k, "; pid %d life %.0f/%.0f stamina %.0f/%.0f%s", rows[i].pid, rows[i].life,
                          rows[i].life_max, rows[i].stamina, rows[i].stamina_max, rows[i].downed ? " downed" : "");
        control_text(r, "%s", s);
        return;
    }
    control_fail(r, "Usage: coop party life <quarter hearts>|stamina <0..3000>|show");
}
static void party_frame(Cpu *c) {
    (void)c;
    if (!party_on()) return;
    uint64_t now = plat_now_ns();
    if (party_dev_life >= 0) {
        uint64_t pinfo = player_info_ptr(), pa = pinfo ? LD64(pinfo + 0x60) : 0;
        if (in_guest(pa) && local_in_world()) {
            ST32(pa + HUD_LIFE, party_dev_life);
            LOG("[coop] party: (dev) our life set to %d quarter hearts\n", party_dev_life);
        }
        party_dev_life = -1;
    }
    if (party_dev_stamina >= 0) {
        uint64_t pinfo = player_info_ptr();
        if (pinfo && local_in_world()) {
            float f = (float)party_dev_stamina;
            memcpy((void *)(uintptr_t)(pinfo + HUD_PI_STAMINA), &f, 4);
            LOG("[coop] party: (dev) our stamina set to %d\n", party_dev_stamina);
        }
        party_dev_stamina = -1;
    }
    CoopVitals v;
    if (coop_net_on() && party_read(&v)) {
        // (stamina: a change under 2% of a wheel is not worth a send by itself)
        bool changed = !party.sent_any || v.life != party.sent.life || v.life_max != party.sent.life_max ||
                       v.stamina_max != party.sent.stamina_max || abs((int)v.stamina - (int)party.sent.stamina) >= 20 ||
                       (v.stamina == v.stamina_max) != (party.sent.stamina == party.sent.stamina_max);
        if ((changed && now - party.sent_ns >= PARTY_MIN_NS) || now - party.sent_ns >= PARTY_REFRESH_NS) {
            v.seq = (uint8_t)(party.sent.seq + 1);
            if (coop_net_send_event(COOP_EV_VITALS, &v, sizeof v)) {
                if (!party.sent_any) LOG("[coop] party: sending our vitals (%d/%d quarter hearts)\n", v.life, v.life_max);
                party.sent = v, party.sent_any = true, party.sent_ns = now;
            }
        }
    }
    // the rows for the overlay
    CoopPartyRow rows[COOP_MAX_PLAYERS];
    int n = 0;
    bool show = local_in_world();  // (none while loading)
    for (int i = 0; i < COOP_MAX_PLAYERS && show; i++) {
        if (!party.from[i].ns || now - party.from[i].ns > PARTY_STALE_NS) continue;
        CoopPartyRow *r = &rows[n];
        memset(r, 0, sizeof *r);
        const CoopVitals *e = &party.from[i].v;
        r->pid = i, r->tint = coop_net_player_tint(i);
        r->life = e->life, r->life_max = e->life_max, r->stamina = e->stamina, r->stamina_max = e->stamina_max;
        r->downed = downed_partner_down_ns(i, NULL);
        if (!coop_net_player_name(i, r->name, sizeof r->name) || !r->name[0]) snprintf(r->name, sizeof r->name, "Player %d", i + 1);
        n++;
    }
    if (!n && !party.n) return;
    __atomic_add_fetch(&party.seq, 1, __ATOMIC_SEQ_CST);
    if (n) memcpy(party.rows, rows, sizeof(CoopPartyRow) * (size_t)n);
    party.n = n;
    __atomic_add_fetch(&party.seq, 1, __ATOMIC_SEQ_CST);
}
// When Party HUD is enabled, our own hearts match the partners' style (ui/menu.mm coop_own_draw).
// When Party HUD is OFF (the default), this returns false so the game's native heart gauge is untouched.
static struct { _Atomic uint64_t pane_ns, ready_ns; _Atomic int life, max, alpha, menu; } own_hearts;
bool coop_own_hearts_pane(uint64_t pane, bool menu) {
    static int on = -1;
    uint64_t now = plat_now_ns(), ready = own_hearts.ready_ns;
    if (!g_settings.coop_party_hud || !coop_sw_cached("SAVAGEWIND_OWN_HEARTS", true, &on) || g_settings.dynamic_hud || !ready || now - ready > 1000000000ull) return false;
    uint64_t pinfo = player_info_ptr(), pa = pinfo ? LD64(pinfo + 0x60) : 0;
    if (!pinfo || !in_guest(pa)) return false;
    int life = (int32_t)LD32(pa + HUD_LIFE);
    float lmax = LDF32(pinfo + HUD_PI_LIFE_MAX);
    if (!isfinite(lmax) || lmax < 4 || lmax > 200 || life < 0 || life > 400) return false;
    own_hearts.life = life, own_hearts.max = (int)lmax;
    own_hearts.alpha = LD8(pane + 0x58) & 1 ? LD8(pane + 0x5a) : 0;
    own_hearts.menu = menu;
    own_hearts.pane_ns = now;
    return true;
}
bool coop_own_hearts(int *life, int *max, int *alpha, bool *menu) {
    if (!g_settings.coop_party_hud) return false;
    uint64_t now = plat_now_ns(), at = own_hearts.pane_ns;
    own_hearts.ready_ns = now;
    *life = own_hearts.life, *max = own_hearts.max, *alpha = own_hearts.alpha, *menu = own_hearts.menu;
    static uint64_t fade_ns, won_ns;
    static int max_was;
    static float fade = 1;
    if (max_was && *max > max_was) won_ns = now;
    max_was = *max;
    bool away = !*menu && (framepace_in_event() || framepace_dialogue_ui()) && (!won_ns || now - won_ns > 4000000000ull);
    float step = fade_ns && now > fade_ns ? (float)((now - fade_ns) * 1e-9) * 6 : 1;
    fade_ns = now;
    fade = away ? fmaxf(fade - step, 0) : fminf(fade + step, 1);
    *alpha = (int)(*alpha * fade);
    return at && (now < at || now - at < 120000000ull) && *alpha > 2;
}
int coop_party_own_rows(void) {
    int q = party.sent.life > party.sent.life_max ? party.sent.life : party.sent.life_max;
    int hearts = (q + 3) / 4;
    return hearts > 15 ? (hearts + 14) / 15 : 1;
}
static bool party_covered(void) {
    return framepace_title_ui() || framepace_map_ui() || framepace_menu_ui() || framepace_loading_ui() || framepace_in_event() || framepace_dialogue_ui();
}
// (any thread: the overlay) out NULL: only how many; 0 while the panel is off
int coop_party_rows(CoopPartyRow *out, int max) {
    if (!g_settings.coop_party_hud || party_covered()) return 0;
    for (int tries = 0; tries < 4; tries++) {
        int s0 = __atomic_load_n(&party.seq, __ATOMIC_SEQ_CST);
        if (s0 & 1) continue;
        int n = party.n;
        if (n > max && out) n = max;
        if (out && n > 0) memcpy(out, party.rows, sizeof(CoopPartyRow) * (size_t)n);
        if (__atomic_load_n(&party.seq, __ATOMIC_SEQ_CST) == s0) return n;
    }
    return 0;
}
