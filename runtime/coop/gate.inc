// Part of runtime/coop.c: tower proximity gate, shrine entrance and shared departure.
// SAVAGEWIND_COOP_GATE=0 turns off the gate features.
#define GATE_RADIUS 20.0f
#define GATE_MAX 8
#define EV_GATE_RIDE 3
#define EV_GATE_LEAVE 4  // (leave_watch: we left a shrine the other player is in)
typedef struct EvRide { float pos[3]; char event[32]; } EvRide;
static struct Gate {
    uint64_t actor, unit;
    uint32_t unit_id, hash;
    float pos[3];
    bool frozen, tower, activated;
} gates[GATE_MAX];
static int gate_n;
static CoopShrineRide shrine_boarded;
static struct { bool on; uint64_t until_ns; CoopShrineRide r; } shrine_ride_wait;  // (a partner's ride that came during our scene)
static uint64_t shrine_follow_ns;
static bool shrine_riding;
static bool gate_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(GATE);
    return on;
}
static bool shrine_door_on(void) {
    static int on = -1;
    return gate_on() && sw_on_c(SHRINEDOOR, &on);
}
static bool gate_actor_name(const char *n) { return !strncmp(n, "DgnObj_EntranceElevator", 23); }
// (2026-11-09) Sheikah Tower pedestals too: FldObj_DownloadTerminal_A_01 (the plateau tower's: one in the pit at
// -560 177.6 1695 that starts the tower, one on top). Locked while the other player is out of range.
static bool gate_tower_name(const char *n) { return !strcmp(n, "FldObj_DownloadTerminal_A_01"); }
static bool shared_prog_on(void);  // (106, Issue #9: sharedinv.inc)
static void dragon_ev(const void *data, int len);  // (129, DRAGONSYNC, #182: dragon.inc)
static void foodbuff_ev(const void *data, int len);  // (129, FOODBUFF, #192: foodbuff.inc)
static void worldlevel_ev(const uint8_t *data, int len);  // (129, WORLDLEVEL, Salon: worldlevel.inc)
static void sharedinv_upgrades_opt_ev(const void *data, int len);  // (129, SHAREUPGRADES, #193: sharedinv.inc)
// (TOWERSOLO, 2026-12-11, user: GitHub #110) With Shared progression a tower starts with the partner far away: they
// get MapTower_NN at any distance (the region and the travel point), without the scene. Not the Great Plateau's (both
// pedestals at -560 1695): it raises all the towers, a story moment for both. SAVAGEWIND_COOP_TOWERSOLO=0: off.
static bool tower_solo(const float p[3]) {
    static int on = -1;
    float dx = p[0] + 560.0f, dz = p[2] - 1695.0f;
    return sw_on_c(TOWERSOLO, &on) && shared_prog_on() && dx * dx + dz * dz > 60.0f * 60.0f;
}
static uint32_t tower_late;  // (a partner's towers that came while our world was loading: bit n = MapTower_<n>)
// (2026-11-12) A Divine Beast's terminals (their bool is the terminal's progress; named_seen keeps them only in a beast)
static bool beast_terminal_name(const char *n) { return !strcmp(n, "FldObj_Terminal_A_01"); }
// (2026-11-20) Korok puzzles and seeds. Every hidden Korok (Npc_HiddenKorokGround / Npc_HiddenKorokFly, 900 in the
// map) has a saved bool "MainField_<actor>_<HashId>" (map data); its puzzle's
// CopyWaitRevival tag reads it, so with the flag on the puzzle stays solved and the Korok does not come back. The
// Korok actor exists only once its puzzle is solved (a Create link), so we learn its flag name when it appears near
// us; when the flag turns on (its seed given) it goes out like a picked item: the normal share event + the seed
// (Obj_KorokNuts) that reached the pouch. A partner within the share radius gets the flag (their puzzle counts as
// solved; seen as solved from their next load of that place) and the same seed, once (not if their flag is already
// on). A far partner keeps their puzzle. No protocol change (EV_WORLD/EV_ITEM as for items).
// Default ON since 2026-11-20 (two-instance test with real input: the guest lifted the plateau rock -822.6 171.1
// 1546.9, talked to the Korok; the host 6 m away got the flag and the seed). SAVAGEWIND_COOP_KOROK=0 turns it off.
static bool korok_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(KOROK);
    return on;
}
static bool korok_actor_name(const char *n) { return !strncmp(n, "Npc_HiddenKorok", 15) && korok_on(); }
static bool world_actor_name(const char *n) {
    return share_actor_name(n) || gate_actor_name(n) || gate_tower_name(n) || beast_terminal_name(n) ||
           korok_actor_name(n);
}
struct NamedCtx { const char *prefix; uint64_t now; float me[3]; };
static void korok_seen(Cpu *c, uint64_t a, const char *name, uint32_t hid, const char *flag, const float p[3]);
// (SWORDOWN, sword.inc) the Master Sword in its pedestal: each player's own, never sent and not taken from an older version
static bool swordown_on(void) {
    static int on = -1;
    return sw_on_c(SWORDOWN, &on);
}
static bool sword_flag_own(const char *flag) { return !strncmp(flag, "MainField_Weapon_Sword_070_", 27) && swordown_on(); }
static bool sword_item_own(const char *item) { return !strcmp(item, "Weapon_Sword_070") && swordown_on(); }
static void named_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    struct NamedCtx *x = ctx;
    float p[3];
    if (actor_dist(a, x->me, p) > 60.0f) return;
    if (gate_actor_name(name) || gate_tower_name(name)) {
        int k = 0;
        while (k < gate_n && gates[k].actor != a) k++;
        if (k == gate_n && gate_n < GATE_MAX) {
            bool tower = gate_tower_name(name), act = tower && (LD32(a + 0x71c) & 1) != 0;
            gates[gate_n++] = (struct Gate){.actor = a, .unit = LD64(a + PROC_UNIT), .unit_id = LD32(a + PROC_ID),
                .hash = tower ? 0 : actor_hash(c, a), .pos = {p[0], p[1], p[2]}, .tower = tower, .activated = act};
            LOG("[coop] gate: %s %s at %.1f %.1f %.1f\n", tower ? "tower pedestal" : "shrine elevator", name, p[0], p[1],
                p[2]);
        }
        return;
    }
    if (beast_terminal_name(name) && (strcmp(x->prefix, "MainFieldDungeon") || !beast_on())) return;
    if (castle_flag_private(name)) return;  // (2026-11-14: each player's own Light Bow)
    uint32_t hid = actor_hash(c, a);
    if (!hid) return;
    char flag[96];
    snprintf(flag, sizeof flag, "%s_%s_%u", x->prefix, name, hid);
    if (sword_flag_own(flag)) return;
    named_add(flag, hid, x->now);
    if (korok_actor_name(name) && !strcmp(x->prefix, "MainField")) korok_seen(c, a, name, hid, flag, p);
}

static int pouch_read(struct PouchCount *out) {
    uint64_t mgr = LD64(A_POUCH_MGR);
    if (!in_guest(mgr)) return -1;
    uint64_t head = mgr + 0x68, node = LD64(head + 8);
    int n = 0;
    for (int step = 0; step < 1000 && in_guest(node) && node != head; step++, node = LD64(node + 8)) {
        uint64_t item = node - 8, np = LD64(item + 0x30);
        if (!in_guest(np)) continue;
        int32_t type = (int32_t)LD32(item + 0x18), value = (int32_t)LD32(item + 0x20);
        // Weapons, bows, shields, armor: one entry each (value is durability). Arrows, materials, food, key items:
        // the value is the count.
        int32_t count = (type == 2 || type >= 7) ? value : 1;
        char name[64];
        snprintf(name, sizeof name, "%.63s", (const char *)(uintptr_t)np);
        int k = 0;
        while (k < n && strcmp(out[k].name, name)) k++;
        if (k == n) {
            if (n == POUCH_MAX) continue;
            snprintf(out[n].name, sizeof out[n].name, "%s", name), out[n].count = 0, n++;
        }
        out[k].count += count;
    }
    return n;
}

static int32_t pouch_count_of(const char *name) {  // (as pouch_read counts it; -1: no pouch)
    static struct PouchCount all[POUCH_MAX];
    int n = pouch_read(all);
    if (n < 0) return -1;
    for (int i = 0; i < n; i++)
        if (!strcmp(all[i].name, name)) return all[i].count;
    return 0;
}

static uint64_t world_safestring(const char *text) {
    if (!world_mem) world_mem = (uint64_t)(uintptr_t)hle_alloc(0x100);
    if (!world_mem || strlen(text) >= 0xe0) return 0;
    ST64(world_mem, LD64(A_SAFESTRING_VT_SLOT) + 0x10);
    ST64(world_mem + 8, world_mem + 0x10);
    memcpy((void *)(uintptr_t)(world_mem + 0x10), text, strlen(text) + 1);
    return world_mem;
}
#include "weaponbonus.inc"  // (WEAPONBONUS, #176) a shared weapon keeps its bonus

// GameDataMgr::setBool internal helper (0x7000bc162c) with bypass_perm = 1 on mgr + 0xbb0, so flags with
// IsProgramWritable = False (MapTower_01..15 and all quest step flags) are written too without setting IsChangedByDebug.
#define A_GDT_SET_BOOL_EX 0x7000bc162cull
static bool gdt_get_s32(const char *name, int32_t *out);  // (coop/beast.inc)
static bool gdt_set_s32(Cpu *c, const char *name, int32_t val);
static bool coop_save_busy(void);  // (hostsave.inc: #126 defer co-op GDT writes while BOTW saves)
static bool gdtq_put(const char *name, bool s32, int32_t val);  // (coop/beast.inc)
static bool gdt_set_bool(Cpu *c, const char *name, bool val) {
    // (GDTQ, beast.inc: waits while the game saves; SaveProhibition is the save control itself)
    if (strcmp(name, "SaveProhibition") && gdt_get_bool(name) >= 0 && gdtq_put(name, false, val)) return true;
    uint64_t mgr = LD64(A_GDT_MGR), s = world_safestring(name);
    if (!in_guest(mgr) || !s) return false;
    Cpu saved = *c;
    c->x[0] = mgr + 0xbb0;
    c->x[1] = val ? 1 : 0;
    c->x[2] = s;
    c->x[3] = 1;
    c->x[4] = 1;
    guest_call(c, A_GDT_SET_BOOL_EX);
    bool ok = (c->x[0] & 1) != 0;
    *c = saved;
    return ok;
}

// (2026-11-29, RELOADSYNC) Session-wide record of world bool flags that became true during this co-op session
// (whether triggered locally or shared by a partner), plus high-water HiddenKorok_Number. When a player dies and
// reloads an older disk save, BOTW rolls those flags back to 0; reloadsync_apply() restores them after the reload
// without re-broadcasting them. SAVAGEWIND_COOP_RELOADSYNC=0 turns it off.
#define SESSION_FLAGS_MAX 4096
static struct {
    char flag[80];
    uint32_t crc;
    uint32_t hashid;
    uint32_t area;
} session_world_flags[SESSION_FLAGS_MAX];
static int session_world_flag_n;
static int32_t session_korok_max = -1;
static uint8_t session_beast_loc;  // (#114: bit b = Location_Remains<beast_tab[b]> restored on death reload)
static bool reloadsync_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(RELOADSYNC);
    return on;
}
static void session_flag_record(const char *flag, uint32_t hashid, uint32_t area) {
    if (!flag || !flag[0]) return;
    uint32_t crc = crc_of(flag);
    for (int i = 0; i < session_world_flag_n; i++) {
        if (session_world_flags[i].crc == crc && !strcmp(session_world_flags[i].flag, flag)) {
            if (hashid && !session_world_flags[i].hashid) session_world_flags[i].hashid = hashid;
            if (area && !session_world_flags[i].area) session_world_flags[i].area = area;
            return;
        }
    }
    if (session_world_flag_n >= SESSION_FLAGS_MAX) return;
    snprintf(session_world_flags[session_world_flag_n].flag, sizeof session_world_flags[session_world_flag_n].flag, "%s", flag);
    session_world_flags[session_world_flag_n].crc = crc;
    session_world_flags[session_world_flag_n].hashid = hashid;
    session_world_flags[session_world_flag_n].area = area;
    session_world_flag_n++;
}

static void korok_found(const char *flag, uint32_t hid, const float me[3]);  // (korok.inc, KOROKSTAND)
static void acq_send(void) {
    if (!acq.open) return;
    acq.open = false;
    session_flag_record(acq.w.flag, acq.w.hashid, acq.w.area);
    bool ok = coop_net_send_event(EV_WORLD, &acq.w, sizeof acq.w);
    for (int i = 0; i < acq.n && ok; i++) ok = coop_net_send_event(EV_ITEM, &acq.items[i], sizeof acq.items[i]);
    char list[256] = "";
    for (int i = 0; i < acq.n; i++)
        snprintf(list + strlen(list), sizeof list - strlen(list), " %s x%d", acq.items[i].name, acq.items[i].count);
    if (acq.rupees > 0) {  // (FOUNDRUPEES: in parts of at most 999, the receiver's item limit)
        for (int32_t left = acq.rupees; left > 0 && ok; left -= 999) {
            EvItem r = {left > 999 ? 999 : left, FOUND_RUPEE_NAME};
            ok = coop_net_send_event(EV_ITEM, &r, sizeof r);
        }
        snprintf(list + strlen(list), sizeof list - strlen(list), " rupees x%d", (int)acq.rupees);
    }
    if (acq.keys > 0 && ok) {  // (SMALLKEY)
        EvItem k = {acq.keys > 9 ? 9 : acq.keys, FOUND_KEY_NAME};
        ok = coop_net_send_event(EV_ITEM, &k, sizeof k);
        snprintf(list + strlen(list), sizeof list - strlen(list), " small keys x%d", (int)acq.keys);
    }
    LOG("[coop] share: %s at %.1f %.1f %.1f, items:%s%s\n", acq.w.flag, acq.w.pos[0], acq.w.pos[1], acq.w.pos[2],
        list[0] ? list : " none", ok ? "" : " (NOT sent: no peer or queue full)");
    korok_found(acq.w.flag, acq.w.hashid, acq.w.pos);
}

static void world_reset(void) {
    flag_n = 0, pouch_prev_n = -1, acq.open = false;
    rupee_prev = -1, rupee_buf_ns = 0, keys_prev = -1;
}

// Flag priority when multiple bool flags turn on in the same world_flags() scan: keep higher-priority
// reward flags in `acq` so a lower-priority milestone or quest-start flag scanned later in the GDT array
// cannot flush it empty and steal the pouch delta (e.g. Clear_DungeonNNN vs Dungeon_Clear_4 / FindDungeon_*).
static int world_flag_priority(const char *flag, uint32_t hashid) {
    if (!flag || !flag[0]) return 0;
    if (!strncmp(flag, "Clear_Dungeon", 13)) return 3;
    if (hashid) return 2;
    if (!strncmp(flag, "CompleteTreasure_Dungeon", 24) || !strncmp(flag, "Dungeon_Clear_", 14) ||
        !strncmp(flag, "FindDungeon_", 12))
        return 0;
    size_t len = strlen(flag);
    if ((len >= 6 && !strcmp(flag + len - 6, "_Ready")) ||
        (len >= 10 && !strcmp(flag + len - 10, "_Activated")))
        return 0;
    return 1;
}

// Spirit orbs (Obj_DungeonClearSeal) only ever come from clearing a shrine (Clear_DungeonNNN);
// never attach them to unrelated flags that happen to flip in the same scene.
static bool acq_allows_item(const char *flag, const char *item) {
    if (!strcmp(item, "Obj_DungeonClearSeal")) return flag && !strncmp(flag, "Clear_Dungeon", 13);
    return true;
}

static void world_flag_open_acq(const char *flag, uint32_t hashid, uint64_t now, const float *me) {
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    if (acq.open && acq.opened_ns == now &&
        world_flag_priority(flag, hashid) < world_flag_priority(acq.w.flag, acq.w.hashid)) {
        EvWorld w;
        memset(&w, 0, sizeof w);
        memcpy(w.pos, me, 12);
        w.hashid = hashid;
        w.area = here;
        snprintf(w.flag, sizeof w.flag, "%s", flag);
        session_flag_record(w.flag, w.hashid, w.area);
        bool ok = coop_net_send_event(EV_WORLD, &w, sizeof w);
        (void)ok;
        LOG("[coop] share: %s turned on here (same tick as %s: sent as flag only%s)\n",
            w.flag, acq.w.flag, ok ? "" : ", NOT sent");
        return;
    }
    acq_send();  // (one still open goes first)
    memset(&acq, 0, sizeof acq);
    acq.open = true, acq.opened_ns = now;
    memcpy(acq.w.pos, me, 12);
    acq.w.hashid = hashid;
    acq.w.area = here;
    snprintf(acq.w.flag, sizeof acq.w.flag, "%s", flag);
    LOG("[coop] share: %s turned on here\n", flag);
}

static void gate_follow_ev(Cpu *c, const uint8_t *data, int len);
static void shrine_ride_ev(Cpu *c, const uint8_t *data, int len);
static void shrine_door_ev(Cpu *c, const uint8_t *data, int len);
static void leave_ev(const uint8_t *data, int len);
static void switch_ev(const uint8_t *data, int len);
static void switch_hit_ev(const uint8_t *data, int len);
#define EV_SWITCH 5      // (switches_frame: a floor switch is pressed / released in the sender's game)
#define EV_SWITCH_HIT 6  // (sw_hit_frame: a hit switch lit up by a hit in the sender's game)
static void story_ev(const uint8_t *data, int len);  // (EV_STORY 7: a cutscene started in the sender's game)
static void story_ack_ev(const uint8_t *data, int len);  // (EV_STORY_ACK 13: the answer to it)
static void storyreq_ev(const uint8_t *data, int len);  // (COOP_EV_STORYREQ 51: its start matrix, before EV_STORY)
static void objects_ev(Cpu *c, const uint8_t *data, int len);  // (EV_OBJ 8: objects.inc)
static void pvp_areafx_ev(Cpu *c, const uint8_t *data, int len);  // (COOP_EV_AREAFX 9: pvp.inc)
static void drops_ev(Cpu *c, uint16_t type, const uint8_t *data, int len);  // (COOP_EV_DROP 10 / _GONE 11: drops.inc)
static bool drops_owns_gain(const char *name, uint64_t now);  // (drops.inc: a shared drop we picked up)
static void beast_rot_ev(const uint8_t *data, int len);  // (COOP_EV_BEAST_ROT 12: beast.inc)
static void gyro_ev(const uint8_t *data, int len);  // (COOP_EV_GYRO 15: gyro.inc)
static void ice_ev(Cpu *c, const uint8_t *data, int len);  // (COOP_EV_ICE 17: runes.inc)
static void tree_ev(Cpu *c, const uint8_t *data, int len);  // (COOP_EV_TREE 18: trees.inc)
static void tree_hit_ev(const uint8_t *data, int len);
static void tree_live_ev(const uint8_t *data, int len);
static void trunk_ev(Cpu *c, const uint8_t *data, int len);  // (COOP_EV_TRUNK 20: trees.inc)
static void critter_ev(Cpu *c, const uint8_t *data, int len);  // (COOP_EV_CRITTER 19: critters.inc)
static void fire_ev(Cpu *c, const uint8_t *data, int len);  // (COOP_EV_FIRE 27: fire.inc)
static void grassfire_ev(Cpu *c, const uint8_t *data, int len);  // (COOP_EV_GRASSFIRE 28: grassfire.inc)
static void lightning_ev(Cpu *c, const uint8_t *data, int len);  // weather.inc
static void swordbolt_ev(const uint8_t *data, int len);  // (COOP_EV_DROPBOLT 49: swordbolt.inc)
static void waterpuz_ev(const uint8_t *data, int len);  // (COOP_EV_WATERPUZ 29: water.inc)
static void beam_ev(Cpu *c, const uint8_t *data, int len);  // (COOP_EV_BEAM 33: beams.inc)
static void mapmark_ev(Cpu *c, const uint8_t *data, int len);  // (COOP_EV_MAPMARK 34: mapmark.inc)
static void ping_ev(Cpu *c, const uint8_t *data, int len, int origin);  // (COOP_EV_PING 50: ping.inc)
static bool fruit_flag_rx(Cpu *c, uint64_t a, const char *flag);  // (trees.inc FRUITFALL)
static bool fruit_flag_send(const char *flag, uint32_t hashid, const float *me);
static void fruit_ev(const uint8_t *data, int len);
static void downed_ev(const uint8_t *data, int len, int origin);  // (COOP_EV_REVIVE 39: downed.inc)
static void sharedinv_dish_ev(const uint8_t *data, int len, int origin);  // (108, COOP_EV_SHAREDINV_DISH 42)
static void gone_event(Cpu *c, const uint8_t *data, int len);    // (COOP_EV_GONE 46: gone.inc)
static void gone_quiet(const char *flag);  // (gone.inc: a flag set here for the partner is not sent back)
static void enemyweapon_event(const uint8_t *data, int len);  // (COOP_EV_ENEMY_WEAPON 47: enemyweapon.inc)
static void ewloose_event(const uint8_t *data, int len);  // (COOP_EV_ENEMY_WEAPON_REST 55: enemyweapon.inc)
static void beastwp_event(const uint8_t *data, int len);  // (COOP_EV_BEAST_WP 56: beastwp.inc)
static void hostsave_ev(const uint8_t *data, int len, int origin);  // (COOP_EV_HOSTSAVE 48: hostsave.inc)
static bool downed_active(void);
static bool downed_is_alive(void);
static int respawn_mode(void);
static bool shared_prog_on(void);  // (106, Issue #9: sharedinv.inc)
static void sinv_loc_peer(const char *flag);  // (SHARELOC: sharedinv.inc)
static bool sinv_travel_peer(const char *flag, const float pos[3], const float me[3]);  // (FARTRAVEL: sharedinv.inc)
static bool ownplayed_hold(const char *flag);  // (OWNPLAYED: below)
static bool questbusy_hold(const char *flag);  // (QUESTBUSY: below)
static int kor_hold_last = -1;  // (KOROKOWN, korok.inc: the held share the following EV_ITEMs belong to)
static bool korok_share_hold(Cpu *c, const EvWorld *w);
static bool korok_hold_item(const EvItem *it);
static void korok_note_shared(uint32_t hash);  // (korok.inc: #31 flag turned 0->1 by partner share this session)
static bool chest_is_ours_now(uint64_t a, uint32_t hid);  // (CHESTMINE, below)
static bool shared_inv_on(void);
static bool sharedinv_handles_name(const char *name);
static void quest_take_note(const char *flag);  // (QUESTTAKE, below)
static void sharedinv_note_applied(const char *name, int32_t delta);
static void sharedinv_ev(const uint8_t *data, int len, int origin);
static void rest_ev(const uint8_t *data, int len, int origin);  // (107, REST: rest.inc)
static void korok_ev(const uint8_t *data, int len, int origin);  // (110, KOROKAPPEAR: korok.inc)
static void prog_q_push(const char *flag, uint32_t area);  // (#198, PROGQUEUE)
static void bullet_ev(const uint8_t *data, int len, int origin);  // (113, BULLETTIME: bullet.inc)
static void party_ev(const uint8_t *data, int len, int origin);  // (114, PARTYHUD: party.inc)
static void arrow_fly_ev(const uint8_t *data, int len);  // (COOP_EV_ARROW_FLY 22: arrows.inc)
static void chest_shut_ev(Cpu *c, const uint8_t *data, int len);  // (COOP_EV_CHEST_SHUT 23: below)
static void gate_frame(Cpu *c, uint64_t now);
static void gate_release_all(void);
static void gate_pending_frame(Cpu *c, uint64_t now);
struct HashHit { uint32_t hid; uint64_t a; };
static void give_shared_item(Cpu *c, const char *name, int count);
static void give_shared_item_bonus(Cpu *c, const char *name, int count, const struct WBonus *b, int bn);
static bool sinv_rupee_now(int32_t *out);                       // (sharedinv.inc: our wallet)
static bool sinv_rupee_set(Cpu *c, int32_t target, int32_t *after);
static bool shared_rupees_on(void);
// (FOUNDRUPEES, GitHub #131) a chest's rupee / a quest's pay shared like a chest's item. SAVAGEWIND_COOP_FOUNDRUPEES=0: off.
static bool foundrupees_on(void) {
    static int c = -1;
    return sw_on_c(FOUNDRUPEES, &c) && !shared_rupees_on();
}
// (SMALLKEY) the game's own key counter of the current map (0x70012082f8: its name; 0x7000d39620 get(name, 0); 0x7000d39960
// add(name, delta, 0): +1 when a key is picked up, -1 when a KeyLockedShutter takes one). Only in a shrine or a beast.
// SAVAGEWIND_COOP_SMALLKEY=0: off.
#define A_MAP_NAME_NOW 0x70012082f8ull
#define A_SMALLKEY_GET 0x7000d39620ull
#define A_SMALLKEY_ADD 0x7000d39960ull
static bool smallkey_on(void) {
    static int c = -1;
    return sw_on_c(SMALLKEY, &c);
}
static bool smallkey_area(void) {
    char area[96];
    local_area(area, sizeof area);
    return !strncmp(area, "CDungeon/", 9) || !strncmp(area, "MainFieldDungeon/Remains", 24);
}
static bool smallkey_get(Cpu *c, int32_t *out) {
    if (!smallkey_on() || !smallkey_area()) return false;
    Cpu saved = *c;
    guest_call(c, A_MAP_NAME_NOW);
    uint64_t name = c->x[0];
    bool ok = in_guest(name + 16) && in_guest(LD64(name + 8));
    if (ok) {
        c->x[0] = name, c->x[1] = 0;
        guest_call(c, A_SMALLKEY_GET);
        *out = (int32_t)c->x[0];
    }
    *c = saved;
    return ok && *out >= 0 && *out < 1000;
}
static bool smallkey_add(Cpu *c, int32_t delta) {
    if (!smallkey_on() || !smallkey_area()) return false;
    Cpu saved = *c;
    guest_call(c, A_MAP_NAME_NOW);
    uint64_t name = c->x[0];
    bool ok = in_guest(name + 16) && in_guest(LD64(name + 8));
    if (ok) {
        c->x[0] = name, c->x[1] = (uint64_t)(uint32_t)delta, c->x[2] = 0;
        guest_call(c, A_SMALLKEY_ADD);
    }
    *c = saved;
    return ok;
}
static bool enemyloot_on(void);  // (enemyloot.inc: SAVAGEWIND_COOP_ONEWORLD)
static bool fruitzone_on(void);  // (trees.inc: SAVAGEWIND_COOP_FRUITZONE)
// (ONEWORLD FARPICK) a placed weapon in a live enemy's hand here (its equipment slot 0/1): not ours to remove.
// (review 2026-12-05: was "within 2.5 m of a live enemy", which also kept a weapon still on its stand with a Bokoblin
// standing by it - the partner took it, ours stayed: two of it.)
static uint64_t ew_weapon(uint64_t a, int k, char *name, size_t cap);  // (enemyweapon.inc)
static bool held_by_live_enemy(uint64_t a) {
    char n[32];
    for (int i = 0; i < enemy_count; i++) {
        uint64_t ea = enemies[i].actor;
        if (!ea || !enemies[i].unit_id || (int32_t)LD32(ea + ENEMY_LIFE) <= 0) continue;
        if (ew_weapon(ea, 0, n, sizeof n) == a || ew_weapon(ea, 1, n, sizeof n) == a) return true;
    }
    return false;
}
static bool event_running(void);
static bool beast_appear_from_partner(Cpu *c, const char *flag, uint32_t area, uint32_t hashid);
static void beast_again_ready(Cpu *c, const char *flow, const char *entry);  // (coop/beast.inc)
static bool event_start_args(Cpu *c, uint64_t actor, const char *flow, const char *entry, const char *sname,
                             const char *sval, const char *bname, bool bval);
// (2026-11-15: show this screen to the other player too, so they see what was in the chest) Items from the
// other player's chest are shown with the game's own get-item window: resident flow GetDemo, entry
// ShowGetDemoDialogByName, argument CheckTargetActorName = the item (RE: only the window,
// the pouch is not touched). Shown one at a time while our Link is calm and no event runs; dropped after 60 s.
// The flow route (SAVAGEWIND_COOP_GETDEMO=flow) started and ended within a second with no window seen (2026-11-15
// probe). Direct route (=dialog, 2026-11-16): the window's own open call, 0x70013e942c(getDemoData = **0x7001d67960,
// SafeString *name) (RE: OpenGetDemoDialog::calc 0x7100709ba0 calls exactly this; window open? = 0x70013e8bcc, reads
// the screen manager *0x7001e374b8). Both kept as dev modes only; the DEFAULT is the pick-up panel (see below).
// SAVAGEWIND_COOP_GETDEMO=0: off. Dev: `coop getdemo <item> [panel|flow|dialog]`.
#define A_GETDEMO_DATA_SLOT 0x7001d67960ull
#define A_GETDEMO_OPEN 0x70013e942cull
#define A_GETDEMO_IS_OPEN 0x70013e8bccull
#define A_SCREEN_MGR 0x7001e374b8ull
#define GETDEMO_Q_MAX 24
static bool peer_world_chest;  // (the last EV_WORLD taken was a chest: its EV_ITEMs get the window)
static bool peer_world_map;    // (ONEWORLD) the last EV_WORLD taken was a map actor (chest / placed item)
static struct { char name[64]; uint64_t queued_ns; int mode; } getdemo_q[GETDEMO_Q_MAX];  // (mode 0 pick-up panel, 1 flow, 2 dialog)
static int getdemo_n;
static bool getdemo_mine;
static uint64_t getdemo_watch_until_ns;  // (diagnostic: window / pause / event changes logged for a few seconds)
static bool pickup_toast_on(void) {
    static int on = -1;
    return sw_on_c(PICKUP_TOAST, &on);
}
// (2026-11-16, a probe) Both routes to the big window fail the same way: the window's screen does not exist
// until the open call creates it, goes to its loading state (0xfe = 3) and is shut and freed within 2 frames (also when
// the open call is repeated every frame for 1.5 s). Cause not found (polish2, 2026-11-16, ~1.5 h: the window's show
// step 0x7000e2a30c shuts it (vt+0x30, -4) when the item name in getDemoData (**0x7001d67960 + 0x40, text at +0x48)
// is empty - its only early exit. Live (a probe GETDEMO=1): name set, window OPEN; one frame (17 ms) later
// name '' and window closed together. Putting the name back from the frame hook comes too late (the window is gone);
// the code that empties it was not found among the 48 readers of 0x7001d67960 - next step would be a write watch on
// gd+0x48's text). What works: the small pick-up panel the game shows
// when Link picks something up ("Pa_PickUpWin", icon + item name, left side, no pause): 0x7000e7aee0(SafeString *name)
// (the HUD's resident screen #40, type-checked by the function itself; also used by an event action 0x710070c63c).
#define A_PICKUP_WIN 0x7000e7aee0ull
static int getdemo_mode(void) {  // -1 off, 0 pick-up panel (default), 1 GetDemo flow, 2 the big window directly
    const char *e = sw_text(GETDEMO);
    if (e && !strcmp(e, "0")) return -1;
    if (e && !strcmp(e, "flow")) return 1;
    return e && !strcmp(e, "dialog") ? 2 : 0;
}
static uint64_t pickup_win_mem, getdemo_dlg_mem;
static bool pickup_win_show(Cpu *c, const char *name) {
    if (!pickup_win_mem) pickup_win_mem = (uint64_t)(uintptr_t)hle_alloc(0x100);
    uint64_t mem = pickup_win_mem;
    if (!mem || !in_guest(LD64(A_SCREEN_MGR)) || strlen(name) >= 0x60) return false;
    ST64(mem, LD64(A_SAFESTRING_VT_SLOT) + 0x10);
    ST64(mem + 8, mem + 0x20);
    memcpy((void *)(uintptr_t)(mem + 0x20), name, strlen(name) + 1);
    Cpu saved = *c;
    c->x[0] = mem;
    guest_call(c, A_PICKUP_WIN);
    bool ok = c->x[0] & 1;
    *c = saved;
    return ok;
}
static void getdemo_push_mode(const char *name, int mode) {
    if (!name || !name[0] || getdemo_n >= GETDEMO_Q_MAX) return;
    if (getdemo_n > 0 && !strcmp(getdemo_q[getdemo_n - 1].name, name)) return;
    snprintf(getdemo_q[getdemo_n].name, sizeof getdemo_q[0].name, "%s", name);
    getdemo_q[getdemo_n].mode = mode;
    getdemo_q[getdemo_n++].queued_ns = plat_now_ns();
}
static void getdemo_push(const char *name) { getdemo_push_mode(name, getdemo_mode() < 0 ? 0 : getdemo_mode()); }
static bool getdemo_is_open(Cpu *c) {
    if (!in_guest(LD64(A_SCREEN_MGR))) return false;
    Cpu saved = *c;
    guest_call(c, A_GETDEMO_IS_OPEN);
    bool open = c->x[0] & 1;
    *c = saved;
    return open;
}
static bool getdemo_open_direct(Cpu *c, const char *name) {
    if (!getdemo_dlg_mem) getdemo_dlg_mem = (uint64_t)(uintptr_t)hle_alloc(0x100);
    uint64_t mem = getdemo_dlg_mem;
    uint64_t slot = LD64(A_GETDEMO_DATA_SLOT), gd = in_guest(slot) ? LD64(slot) : 0;
    if (!mem || !in_guest(gd) || !in_guest(LD64(A_SCREEN_MGR)) || strlen(name) >= 0x60) return false;
    ST64(mem, LD64(A_SAFESTRING_VT_SLOT) + 0x10);
    ST64(mem + 8, mem + 0x20);
    memcpy((void *)(uintptr_t)(mem + 0x20), name, strlen(name) + 1);
    Cpu saved = *c;
    c->x[0] = gd; c->x[1] = mem;
    guest_call(c, A_GETDEMO_OPEN);
    *c = saved;
    return true;
}
static void getdemo_pop(void) {
    memmove(&getdemo_q[0], &getdemo_q[1], sizeof getdemo_q[0] * (size_t)(getdemo_n - 1));
    getdemo_n--;
}
static void getdemo_frame(Cpu *c) {
    static bool was_running;
    bool running = event_running();
    if (plat_now_ns() < getdemo_watch_until_ns) {  // (diagnostic after a start: what opens / closes when)
        static int w_open = -1, w_pause = -1, w_ev = -1;
        int o = getdemo_is_open(c), p = local_paused(), e = running;
        uint64_t sm = LD64(A_SCREEN_MGR), scr = 0;
        if (in_guest(sm)) scr = LD64(LD64(sm + 0x30) + (LD32(sm + 0x28) < 12 ? 0 : 0x58));
        static int w_fd = -1000, w_fe = -1000;
        int fd = in_guest(scr) ? (int)(int8_t)LD8(scr + 0xfd) : -99, fe = in_guest(scr) ? LD8(scr + 0xfe) : -99;
        // (polish2 RE: the window's show step 0x7000e2a30c closes it (vt+0x30, -4) when the item name in getDemoData
        // (**0x7001d67960 + 0x40, a SafeString: text at +0x48) is empty; log that name too)
        uint64_t gslot = LD64(A_GETDEMO_DATA_SLOT), gd = in_guest(gslot) ? LD64(gslot) : 0;
        uint64_t gname = in_guest(gd) ? LD64(gd + 0x48) : 0;
        char nm[40] = "?";
        if (in_guest(gname)) snprintf(nm, sizeof nm, "%.38s", (const char *)(uintptr_t)gname);
        static char w_nm[40];
        if (o != w_open || p != w_pause || e != w_ev || fd != w_fd || fe != w_fe || strcmp(nm, w_nm))
            LOG("[coop] get-item window watch: window %s, game %s, event %s, screen %llx fd/fe %d/%d name '%s' t=%llu ms\n",
                o ? "OPEN" : "closed", p ? "paused" : "running", e ? "running" : "none", (unsigned long long)scr,
                fd, fe, nm, (unsigned long long)((plat_now_ns() / 1000000ull) % 100000ull));
        snprintf(w_nm, sizeof w_nm, "%s", nm);
        w_fd = fd, w_fe = fe;
        w_open = o, w_pause = p, w_ev = e;
    }
    if (getdemo_mine && !running && was_running) {  // (our window closed: the flow's prohibitions back off, in case
        getdemo_mine = false;                       // it was cut short)
        gdt_set_bool(c, "CarryProhibition", false);
        gdt_set_bool(c, "TrashProhibition", false);
        gdt_set_bool(c, "PlayFlashbackDemoProhibition", false);
    }
    was_running = running;
    if (!getdemo_n || running || !local_in_world() || !player_info_ptr()) return;
    if (plat_now_ns() - getdemo_q[0].queued_ns > 60000000000ull) {
        LOG("[coop] get-item window for %s: dropped (no calm moment in 60 s)\n", getdemo_q[0].name);
        getdemo_pop();
        return;
    }
    static uint64_t next_ns;
    if (plat_now_ns() < next_ns) return;
    next_ns = plat_now_ns() + 500000000ull;
    int mode = getdemo_q[0].mode;
    if (mode == 0) {  // (the pick-up panel: no pause, no event: only not in a menu)
        if (local_paused()) return;
        bool shown = pickup_win_show(c, getdemo_q[0].name);
        LOG("[coop] shared item: %s in the pick-up panel: %s\n", getdemo_q[0].name,
            shown ? "shown" : "panel not ready, retried");
        if (shown) getdemo_pop();
        return;
    }
    if (local_chest_open_ns && plat_now_ns() - local_chest_open_ns < 8000000000ull) return;  // (our own chest scene)
    if (local_anim_now != COOP_ANIM_WAIT && local_anim_now != COOP_ANIM_WALK && local_anim_now != COOP_ANIM_RUN) return;
    uint64_t pa = LD64(player_info_ptr() + 0x60);
    if (!in_guest(pa)) return;
    if (local_paused() || getdemo_is_open(c)) return;  // (a menu / a window of the game's own is up)
    bool flow = mode == 1;
    bool ok = flow ? event_start_args(c, pa, "GetDemo", "ShowGetDemoDialogByName", "CheckTargetActorName",
                                      getdemo_q[0].name, "IsInvalidOpenPouch", false)
                   : getdemo_open_direct(c, getdemo_q[0].name);
    LOG("[coop] get-item window for %s (from the other player's chest, %s): %s\n", getdemo_q[0].name,
        flow ? "flow" : "direct", ok ? "shown" : "refused by the game, retried");
    getdemo_watch_until_ns = plat_now_ns() + 8000000000ull;
    if (ok) getdemo_mine = flow, getdemo_pop();
}
// (ORBOWN, GitHub #110: "another unexpected orb after a shrine") The partner's clear can arrive before our own game turns
// the shrine's flag on, though our own closing scene already gave our orb: "had" was read then, with our orb in it, and
// the shared one came on top (host log: 2 -> 3, twice). So the orbs we had when we entered this shrine are kept, and
// any gain since then counts as our own orb for this shrine. Another shrine's orb that arrives meanwhile is not
// mixed up with it (orb_wait.other: always given). SAVAGEWIND_COOP_ORBOWN=0: off.
static struct { uint32_t area; int32_t had; char name[16]; } orb_enter;
static char peer_clear_name[16];  // ("Dungeon047": the shrine of the last clear flag the partner sent)
static bool peer_clear_done_before;  // (#31: Clear_<peer_clear_name> was already 1 before CompleteTreasure arrived)
static int orbown_c = -1;
static struct { int count, other; int32_t had; uint64_t until_ns; } orb_wait;  // (shared spirit orb held in a shrine)
// (2026-11-29, GitHub #2, MENUSHARE) Shared items / Korok seeds arriving while the receiver has a pause / inventory
// menu open (local_paused()) or during spawn_hold() are queued and granted once back in normal gameplay, so an open
// PauseMenuDataMgr UI never drops or overwrites them. Distance is still checked when EV_WORLD arrives.
// SAVAGEWIND_COOP_MENUSHARE=0: off (grant immediately as before).
#define MENU_SHARE_MAX 32
#define MENU_SHARE_SETTLE_NS 250000000ull
#define MENU_SHARE_TTL_NS 300000000000ull
struct MenuShareEntry {
    char name[64];     // (a weapon: its bonus behind the name, wb_pack)
    int32_t count;
    int32_t had;       // local count when queued (-1 if unknown / not event-deduplicated)
    bool from_chest;
    bool dedup_event;  // non-map (story/quest) reward queued while an event/spawn_hold ran here
    uint64_t queued_ns;
};
static struct MenuShareEntry menu_share_q[MENU_SHARE_MAX];
static int menu_share_n;
static uint64_t menu_share_calm_ns;
static bool peer_ev_taken[8], peer_ev_chest[8], peer_ev_clear_done[8];
static char peer_ev_clear_name[8][16];
static bool menushare_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(MENUSHARE);
    return on;
}
static int32_t share_item_count(Cpu *c, const char *name) {
    if (!strcmp(name, FOUND_KEY_NAME)) {
        int32_t k = -1;
        return smallkey_get(c, &k) ? k : -1;
    }
    if (!strcmp(name, FOUND_RUPEE_NAME)) {
        int32_t r = -1;
        return sinv_rupee_now(&r) ? r : -1;
    }
    return pouch_count_of(name);
}
#include "orbcatch.inc"  // (ORBCATCH) the orbs of shrines caught up with Shared progression
static void share_boot_reset(void) {
    orbcatch_reset();
    memset(&orb_enter, 0, sizeof orb_enter);
    memset(&orb_wait, 0, sizeof orb_wait);
    peer_clear_name[0] = 0;
    peer_clear_done_before = false;
    menu_share_n = 0;
    menu_share_calm_ns = 0;
    memset(menu_share_q, 0, sizeof menu_share_q);
    memset(peer_ev_taken, 0, sizeof peer_ev_taken);
    memset(peer_ev_chest, 0, sizeof peer_ev_chest);
    memset(peer_ev_clear_done, 0, sizeof peer_ev_clear_done);
    memset(peer_ev_clear_name, 0, sizeof peer_ev_clear_name);
}
static void menu_share_push(const char *name, int32_t count, bool from_chest, bool dedup_event, int32_t had, uint64_t now,
                            const struct WBonus *b, int bn) {
    if (menu_share_n >= MENU_SHARE_MAX) {
        LOG("[coop] share from the other player: menu queue full, dropping %s x%d\n", name, count);
        return;
    }
    wb_name_set(menu_share_q[menu_share_n].name, sizeof menu_share_q[0].name, name);
    if (bn) wb_pack(menu_share_q[menu_share_n].name, sizeof menu_share_q[0].name, b, bn);
    menu_share_q[menu_share_n].count = count;
    menu_share_q[menu_share_n].had = had;
    menu_share_q[menu_share_n].from_chest = from_chest;
    menu_share_q[menu_share_n].dedup_event = dedup_event;
    menu_share_q[menu_share_n].queued_ns = now;
    menu_share_n++;
    LOG("[coop] share from the other player: %s x%d queued (%s): will grant after menu closes\n", name, count,
        local_paused() ? "menu open" : "busy");
}
static void menu_share_frame(Cpu *c, uint64_t now) {
    if (!menu_share_n) { menu_share_calm_ns = 0; return; }
    if (!local_in_world() || local_paused() || spawn_hold()) { menu_share_calm_ns = 0; return; }
    if (!menu_share_calm_ns) { menu_share_calm_ns = now; return; }
    if (now - menu_share_calm_ns < MENU_SHARE_SETTLE_NS) return;
    int n = menu_share_n;
    struct MenuShareEntry batch[MENU_SHARE_MAX];
    memcpy(batch, menu_share_q, sizeof batch[0] * (size_t)n);
    menu_share_n = 0;
    menu_share_calm_ns = 0;
    for (int i = 0; i < n; i++) {
        if (now - batch[i].queued_ns > MENU_SHARE_TTL_NS) {
            LOG("[coop] share from the other player: queued %s x%d expired\n", batch[i].name, batch[i].count);
            continue;
        }
        int32_t give = batch[i].count;
        int32_t cur = share_item_count(c, batch[i].name);
        if (batch[i].dedup_event && batch[i].had >= 0 && cur >= 0) {
            int32_t own_gain = cur > batch[i].had ? cur - batch[i].had : 0;
            if (own_gain > 0) {
                int32_t used = own_gain < give ? own_gain : give;
                give -= used;
                for (int j = i + 1; j < n; j++)
                    if (batch[j].dedup_event && batch[j].had >= 0 && !strcmp(batch[j].name, batch[i].name))
                        batch[j].had += used;
                if (give <= 0) {
                    LOG("[coop] share from the other player: queued %s x%d skipped (our own event gave %d meanwhile)\n",
                        batch[i].name, batch[i].count, (int)used);
                    continue;
                }
            }
        }
        int32_t had = pouch_count_of(batch[i].name);
        struct WBonus b[WB_MAX];
        int bn = wb_unpack(batch[i].name, sizeof batch[i].name, b);
        give_shared_item_bonus(c, batch[i].name, give, b, bn);
        int32_t after = share_item_count(c, batch[i].name);
        int32_t gained = (cur >= 0 && after > cur) ? after - cur : give;
        for (int j = i + 1; j < n; j++)
            if (batch[j].dedup_event && batch[j].had >= 0 && !strcmp(batch[j].name, batch[i].name))
                batch[j].had += gained;
        if ((pickup_toast_on() || batch[i].from_chest) && pouch_count_of(batch[i].name) > had &&
            getdemo_mode() >= 0)
            getdemo_push(batch[i].name);
    }
}
static bool chest_early_was(uint64_t a);  // (chest_early_frame) a chest we locked when another player began opening it
// (2026-11-16) The freeze bit (ENEMY_SKIP_AI) also stops the chest's model animation: an AS played on a frozen chest
// never moves the lid, and freezing holds the lid wherever it is (probes, one game:
// "Open" on a free chest lifts the lid in a few seconds; frozen first: stays shut). So the copy plays "Open", then
// "OpenWait" (the open pose) CHEST_LID_NS later, and is frozen a moment after that. While it is free our Link could
// open it too (the double-open softlock CHESTEARLY prevents): when our Link is within CHEST_LID_NEAR of it, it is
// frozen at once, lid shut (as before).
#define CHEST_LID_NS 6000000000ull
#define CHEST_LID_NEAR 4.0f
#define CHEST_LID_NEAR_NS 400000000ull
static struct { uint64_t a, at_ns; int stage; } chest_lid[4];  // (stage 2: closing again, chest_shut_ev)
static bool chest_lid_pending(uint64_t a) {
    for (int i = 0; i < 4; i++)
        if (chest_lid[i].a == a && chest_lid[i].stage != 2) return true;
    return false;
}
static void chest_freeze(uint64_t a) { ST8(a + ENEMY_FLAGS, (uint8_t)(LD8(a + ENEMY_FLAGS) | ENEMY_SKIP_AI)); }
static void chest_lid_open(Cpu *c, uint64_t a) {  // play the lid, freeze later (or now: CHESTOPEN=0, we are close, list full)
    if (chest_lid_pending(a)) return;
    for (int i = 0; i < 4; i++)
        if (chest_lid[i].a == a) chest_lid[i].a = 0;  // (it was closing again: opened anew)
    float me[3];
    memcpy(me, (const void *)(uintptr_t)(player_info_ptr() + 0x88), 12);
    float dx = LDF32(a + ACTOR_MTX + 12) - me[0], dz = LDF32(a + ACTOR_MTX + 44) - me[2];
    bool near = dx * dx + dz * dz < CHEST_LID_NEAR * CHEST_LID_NEAR;
    if (sw_on(CHESTOPEN) && !near) {
        for (int i = 0; i < 4; i++)
            if (!chest_lid[i].a) {
                play_anim(c, a, "Open", 0);
                chest_lid[i].a = a, chest_lid[i].at_ns = plat_now_ns() + CHEST_LID_NS, chest_lid[i].stage = 0;
                return;
            }
    }
    // (polish2, 2026-11-16: with our Link close the lid used to stay (nearly) shut - the usual case when playing
    // together. Now the open pose "OpenWait" is applied straight away and the chest frozen CHEST_LID_NEAR_NS later:
    // too short for our Link to open it meanwhile. SAVAGEWIND_COOP_CHESTLIDNEAR=0: locked at once, shut, as before.)
    static int near_on = -1;
    if (near_on < 0) near_on = sw_on(CHESTLIDNEAR);
    if (near && near_on && sw_on(CHESTOPEN)) {
        for (int i = 0; i < 4; i++)
            if (!chest_lid[i].a) {
                play_anim(c, a, "OpenWait", 0);
                chest_lid[i].a = a, chest_lid[i].at_ns = plat_now_ns() + CHEST_LID_NEAR_NS, chest_lid[i].stage = 1;
                LOG("[coop] chest %llx: our Link is close: open pose now, locked in a moment\n", (unsigned long long)a);
                return;
            }
    }
    if (near) LOG("[coop] chest %llx: our Link is close: locked at once, lid not played\n", (unsigned long long)a);
    chest_freeze(a);
}
static uint64_t chest_lid_find;
static void chest_lid_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)c; (void)name; (void)ctx;
    if (a == chest_lid_find) chest_lid_find |= 1;  // (marks "still loaded")
}
static bool local_paused(void);
static void chest_lid_frame(Cpu *c) {
    // (2026-11-18, a two-game test: the watchers' games stood in a tutorial pop-up - paused - while the other player
    // opened the chest: the lid's AS does not move while paused, and the freeze then held it shut. Paused time does
    // not count: each step waits for that much running time. SAVAGEWIND_COOP_CHESTPAUSE=0: wall-clock as before.)
    static uint64_t last_ns;
    static int pause_on = -1;
    if (pause_on < 0) pause_on = sw_on(CHESTPAUSE);
    uint64_t now_ns = plat_now_ns();
    if (pause_on && last_ns && local_paused())
        for (int i = 0; i < 4; i++)
            if (chest_lid[i].a) chest_lid[i].at_ns += now_ns - last_ns;
    last_ns = now_ns;
    // (CHESTWALKUP, 2026-12-03 real session: the partner opened a chest while our Link was > 4 m away; the lid
    // played free for 6 s, our player walked up and opened it too, then the freeze stopped the lid under our own
    // opening event = softlock, Demo000_0 never ended.) While the lid plays, our Link coming within CHEST_LID_NEAR
    // takes the near path at once (open pose, locked in a moment); and the freeze never lands while our own chest
    // event runs (that opening is left to finish). SAVAGEWIND_COOP_CHESTWALKUP=0: off.
    static int walkup_on = -1;
    if (walkup_on < 0) walkup_on = sw_on(CHESTWALKUP);
    if (walkup_on && local_in_world()) {
        float me[3];
        memcpy(me, (const void *)(uintptr_t)(player_info_ptr() + 0x88), 12);
        for (int i = 0; i < 4; i++) {
            uint64_t a = chest_lid[i].a;
            if (!a || chest_lid[i].stage != 0 || !in_guest(a)) continue;
            float dx = LDF32(a + ACTOR_MTX + 12) - me[0], dz = LDF32(a + ACTOR_MTX + 44) - me[2];
            if (dx * dx + dz * dz >= CHEST_LID_NEAR * CHEST_LID_NEAR || local_chest_opening(3000000000ull)) continue;
            play_anim(c, a, "OpenWait", 0);
            chest_lid[i].stage = 1, chest_lid[i].at_ns = now_ns + CHEST_LID_NEAR_NS;
            LOG("[coop] chest %llx: our Link came close while the lid played: open pose now, locked in a moment\n",
                (unsigned long long)a);
        }
    }
    for (int i = 0; i < 4; i++) {
        if (!chest_lid[i].a || plat_now_ns() < chest_lid[i].at_ns) continue;
        uint64_t a = chest_lid[i].a;
        if (walkup_on && chest_lid[i].stage == 1 && local_chest_opening(3000000000ull)) {
            static uint64_t said_ns;
            if (now_ns - said_ns > 2000000000ull) {
                said_ns = now_ns;
                LOG("[coop] chest %llx: our own chest opening runs: not frozen (it would hold our event)\n",
                    (unsigned long long)a);
            }
            chest_lid[i].at_ns = now_ns + 500000000ull;  // (tried again once our event is over)
            continue;
        }
        if (!local_in_world()) { chest_lid[i].a = 0; continue; }
        chest_lid_find = a;
        walk_actors(c, share_actor_name, chest_lid_seen, NULL);
        if (chest_lid_find != (a | 1)) { chest_lid[i].a = 0; continue; }  // (unloaded meanwhile: nothing to do)
        if (chest_lid[i].stage == 2) {  // (closed again: hold the closed pose, not frozen)
            chest_lid[i].a = 0;
            play_anim(c, a, "CloseWait", 0);
            continue;
        }
        if (chest_lid[i].stage == 0) {  // (the lid is up: hold the open pose, freeze once it is applied)
            play_anim(c, a, "OpenWait", 0);
            chest_lid[i].stage = 1, chest_lid[i].at_ns = plat_now_ns() + 2000000000ull;
            continue;
        }
        chest_lid[i].a = 0;
        chest_freeze(a);
        char all[300] = "";
        as_list(c, a, all, sizeof all);
        LOG("[coop] chest %llx: lid played, frozen now (AS: %s)\n", (unsigned long long)a, all);
    }
}
static bool fardeath_enemy_name(const char *n) { return !strncmp(n, "Enemy_", 6) && !strstr(n, "Stal"); }
static void find_hashid(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)name;
    struct HashHit *hit = ctx;
    if (!hit->a && actor_hash(c, a) == hit->hid) hit->a = a;
}

// ---- SESSIONKILLS (2026-12-02, user report, paraphrased: when someone loads in, or dies and comes back, can't that bug out enemies?)
// Every enemy kill of the session (its revival flag MainField_Enemy_<name>_<hash>, ours and the partners') is kept
// here until the next blood moon (weather.inc clears it, as the game clears the flags):
// (1) a Game Over reload of an older save turned those flags off again, so those enemies came back in that game only
//     (the partners' games had them dead: an enemy only one player saw). Whenever our world becomes loaded, every
//     listed flag that is off is set again; a copy the game already placed dies once set up (enemies_frame.inc
//     sk_dead).
// (2) a player who joined later never heard of earlier kills. When another player appears, the list is sent again
//     (paced, SK_SEND_PER_FRAME) as the usual EV_WORLD kill marked SK_REPLAY in its area field (no layout change):
//     the receiver sets the flag even when it has that enemy alive (it is dead for the sender, not in a live fight).
// Off: SAVAGEWIND_COOP_SESSIONKILLS=0.
#define SK_MAX 2048
#define SK_SLOTS 4096  // (open addressing, power of 2)
#define SK_REPLAY 0x4b494c4cu
#define SK_SEND_PER_FRAME 6
static struct { uint32_t hash; char flag[80]; } sk_list[SK_MAX];
static int sk_n;
static uint32_t sk_slot[SK_SLOTS];  // hashes (0: empty)
static int sk_send_i = -1;          // next list entry to send (-1: nothing to send)
static int sk_on_c = -1;
static bool sk_on(void) { return fardeath_on() && sw_on_c(SESSIONKILLS, &sk_on_c); }
static bool sk_has(uint32_t h) {
    if (!h) return false;
    for (uint32_t i = h & (SK_SLOTS - 1), n = 0; n < SK_SLOTS; i = (i + 1) & (SK_SLOTS - 1), n++) {
        if (sk_slot[i] == h) return true;
        if (!sk_slot[i]) return false;
    }
    return false;
}
static void sk_record(const char *flag, uint32_t h) {
    if (!h || !flag || strncmp(flag, "MainField_Enemy_", 16) || strlen(flag) >= sizeof sk_list[0].flag || sk_has(h) ||
        sk_n >= SK_MAX || !sk_on())
        return;
    sk_list[sk_n].hash = h;
    snprintf(sk_list[sk_n].flag, sizeof sk_list[sk_n].flag, "%s", flag);
    sk_n++;
    uint32_t i = h & (SK_SLOTS - 1);
    while (sk_slot[i]) i = (i + 1) & (SK_SLOTS - 1);
    sk_slot[i] = h;
}
static void gs_clear(void);  // (GONESESSION, gone.inc)
static void loot_forget(void);  // (enemyloot.inc)
static void sk_clear(const char *why) {
    gs_clear();
    loot_forget();
    if (sk_n) LOG("[coop] session kills: %d forgotten (%s)\n", sk_n, why);
    sk_n = 0, sk_send_i = -1;
    memset(sk_slot, 0, sizeof sk_slot);
}
// (enemies_frame.inc) an enemy set up and alive here that the session knows is dead and whose flag is on: it dies
static bool sk_dead(uint32_t h) { return sk_on() && sk_has(h); }
static void sk_apply(Cpu *c, const char *why) {
    if (!sk_on() || !sk_n) return;
    int set = 0;
    for (int i = 0; i < sk_n; i++)
        if (gdt_get_bool(sk_list[i].flag) == 0 && gdt_set_bool(c, sk_list[i].flag, true)) {
            set++;
            gone_quiet(sk_list[i].flag);
        }
    LOG("[coop] session kills: %s: %d of %d enemy flags were off here, set again\n", why, set, sk_n);
}
static void sk_frame(Cpu *c) {
    static bool was_in;
    static uint32_t players_was;
    bool in = local_in_world();
    if (in && !was_in) {
        if (coop_save_busy()) return;
        sk_apply(c, "world loaded");
    }
    was_in = in;
    if (!sk_on() || !coop_net_on()) { players_was = 0; return; }
    uint32_t players = coop_net_players(3.0);
    if (players & ~players_was && sk_n) {
        sk_send_i = 0;
        LOG("[coop] session kills: another player appeared (players %x -> %x): sending our %d kills\n", players_was,
            players, sk_n);
    }
    players_was = players;
    for (int k = 0; k < SK_SEND_PER_FRAME && sk_send_i >= 0 && sk_send_i < sk_n; k++) {
        EvWorld w;
        memset(&w, 0, sizeof w);
        w.hashid = sk_list[sk_send_i].hash;
        w.area = SK_REPLAY;
        snprintf(w.flag, sizeof w.flag, "%s", sk_list[sk_send_i].flag);
        if (!coop_net_send_event(EV_WORLD, &w, sizeof w)) break;  // (queue full: again next frame)
        sk_send_i++;
    }
    if (sk_send_i >= sk_n) sk_send_i = -1;
}

// A peer's event (game thread).
static void world_event(Cpu *c, uint16_t type, const uint8_t *data, int len) {
    float me[3];
    memcpy(me, (const void *)(uintptr_t)(player_info_ptr() + 0x88), 12);
    if (type == EV_WORLD && len == (int)sizeof(EvWorld)) {
        EvWorld w;
        memcpy(&w, data, sizeof w);
        w.flag[sizeof w.flag - 1] = 0;
        peer_world_chest = false, peer_world_map = false;
        peer_clear_name[0] = 0, peer_clear_done_before = false;
        kor_hold_last = -1;
        // (BEASTCATCHUP, beast.inc) the partner's boss fight is on: never set raw here, our own start is played
        if (beast_appear_from_partner(c, w.flag, w.area, w.hashid)) { peer_world_taken = false; return; }
        // (FARTRAVEL, sharedinv.inc) a travel point the partner unlocked, with Shared progression: ours too, anywhere
        if (sinv_travel_peer(w.flag, w.pos, me)) {
            peer_world_taken = false;
            return;
        }
        if (!strncmp(w.flag, "Open_Dungeon", 12) || !strncmp(w.flag, "Enter_Dungeon", 13)) {
            peer_world_taken = false;
            return;
        }
        if (!w.hashid && ownplayed_hold(w.flag)) {  // (OWNPLAYED: the partner's played flag of a scene each plays)
            // (OWNPLAYEDITEMS, 2026-12-17, test_all fast: the old man's trousers (Demo318_0) never reached the host) The
            // flag is held, but what the partner's scene gave still comes with it (the items right behind this event):
            // dropped here with taken = false. It only arrived before because another share landed in between. A close
            // partner (same area, the normal radius) gets them, as for any story flag. SAVAGEWIND_COOP_OWNPLAYEDITEMS=0:
            // dropped, as before.
            static int opi_c = -1;
            char oa[96];
            float ox = w.pos[0] - me[0], oz = w.pos[2] - me[2];
            peer_world_taken = sw_on_c(OWNPLAYEDITEMS, &opi_c) && local_in_world() &&
                               w.area == local_area(oa, sizeof oa) && sqrtf(ox * ox + oz * oz) < share_radius();
            return;
        }
        // (SHARELOC, sharedinv.inc) a shrine / tower the partner found: its map marker (an s32 counter, not a bool)
        if (!strncmp(w.flag, "Location_Dungeon", 16) || !strncmp(w.flag, "Location_MapTower", 17) ||
            !strncmp(w.flag, "Location_Remains", 16)) {
            peer_world_taken = false;
            sinv_loc_peer(w.flag);
            return;
        }
        // (TOWERSOLO) a tower started while we were loading: kept, set once we are in the world (tower_late_frame)
        if (!strncmp(w.flag, "MapTower_", 9) && shared_prog_on() && !local_in_world()) {
            char name[16];
            for (int t = 1; t <= 15; t++) {
                snprintf(name, sizeof name, "MapTower_%02d", t);
                if (!strcmp(w.flag, name)) tower_late |= 1u << t;
            }
            peer_world_taken = false;
            LOG("[coop] share from the other player: %s - we are loading: kept for later\n", w.flag);
            return;
        }
        if (sword_flag_own(w.flag)) {
            peer_world_taken = false;
            LOG("[coop] share from the other player: %s - each player has their own Master Sword (SWORDOWN)\n", w.flag);
            return;
        }
        // (FARDEATH, enemies_frame.inc) an enemy that died in the partner's game: its flag here at any distance, so
        // it is not placed again until the blood moon. One loaded here right now is left to the enemy sync.
        if (!strncmp(w.flag, "MainField_Enemy_", 16)) {
            peer_world_taken = false;
            bool replay = w.area == SK_REPLAY;  // (SESSIONKILLS: a partner's earlier kill, sent again)
            sk_record(w.flag, w.hashid);  // (also while loading: set when our world is loaded, sk_frame)
            if (!fardeath_on() || !local_in_world() || gdt_get_bool(w.flag) != 0) return;
            // (PEERKILL, GitHub #95 "dark enemy": the partner's hit killed their copy, but the damage totals left ours
            // at 1-3 life: dead there, alive and fighting here) An enemy that is set up and alive here, which the
            // partner hit in the last 5 s, dies here too (enemies_frame.inc: as a hit when we run it, else its life).
            // SAVAGEWIND_COOP_PEERKILL=0: off (left to the enemy sync, as before).
            static int peerkill_c = -1;
            for (int k = 0; k < enemy_count && !replay; k++) {
                struct Enemy *pk = &enemies[k];
                uint64_t pnow = plat_now_ns();
                if (pk->hash == w.hashid && pk->actor && enemy_alive(pk) && pk->last > 0 && pk->base > 1 &&
                    enemy_body(pk->actor) && !pk->erag_wait_ns && pk->peer_hit_ns && pnow - pk->peer_hit_ns < 5000000000ull &&
                    !strstr(pk->name, "Stal") && sw_on_c(PEERKILL, &peerkill_c)) {
                    pk->peer_dead_ns = pnow;
                    LOG("[coop] enemy flag %s from the partner: died there right after their hit, alive here (life %d, "
                        "%s): dies here too (PEERKILL)\n", w.flag, pk->last, pk->mine ? "we run it" : "we follow it");
                    return;
                }
            }
            for (int k = 0; k < enemy_count && !replay; k++)
                if (enemies[k].hash == w.hashid && enemies[k].actor && enemies[k].last > 1) {
                    LOG("[coop] enemy flag %s from the partner: it is set up and alive here: left to the enemy sync\n",
                        w.flag);
                    return;
                }
            bool ok = gdt_set_bool(c, w.flag, true);
            if (ok) gone_quiet(w.flag);  // (the partner's kill: not theirs to hear back)
            // (the game may already have created it here, far from us, not set up yet: the flag only stops the next
            // placing, and a removed copy was placed again; it dies the game's way once set up, enemies_frame.inc)
            struct HashHit hit = {w.hashid, 0};
            if (ok && w.hashid) walk_actors(c, fardeath_enemy_name, find_hashid, &hit);
            if (hit.a) fardead_add(w.hashid);
            LOG("[coop] enemy flag %s from the partner (died there): %s%s\n", w.flag, ok ? "set here" : "could not set",
                hit.a ? "; our copy waits to be set up, then dies" : "");
            return;
        }
        uint32_t bheart = beast_heart_hash(w.flag);
        if (bheart) {  // (BEASTHEART, world.inc)
            if (!shared_prog_on() || coop_net_share_upgrades() == 0 || gdt_get_bool(w.flag) != 0) return;
            bool ok = gdt_set_bool(c, w.flag, true);
            applied[applied_next].crc = crc_of(w.flag), applied[applied_next].at_ns = plat_now_ns();
            applied_next = (applied_next + 1) % 64;
            session_flag_record(w.flag, 0, w.area);
            struct HashHit hit = {bheart, 0};
            if (local_in_world()) walk_actors(c, beast_heart_name, find_hashid, &hit);
            LOG("[coop] beast: the boss's heart container was taken by the other player: ours is counted too%s%s\n",
                !hit.a ? "" : despawn_now(c, hit.a, ACTOR_DELETE_REASON) ? ", our copy removed" : ", our copy could NOT be removed",
                ok ? "" : " (flag refused)");
            return;
        }
        // (the area the flag turned on in, sent with it: the other player may have left it since, e.g. a shrine's
        // clear goes out once they ride back up, seen 2026-11-08)
        char area[96];
        bool same_area = w.area == local_area(area, sizeof area);
        float dx = w.pos[0] - me[0], dy = w.pos[1] - me[1], dz = w.pos[2] - me[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
        float d_xz = sqrtf(dx * dx + dz * dz);
        // A shrine's clear (spirit orb) and its treasure: for anyone inside the same shrine, at any distance (both
        // arrived at the same trial; shrines are often wider than the radius).
        // For story/tower/quest flags (!w.hashid), horizontal distance counts so a partner at the base of a 70 m
        // Sheikah Tower still gets the tower/quest flags that fire after the cutscene moves Link to the top.
        bool whole_shrine = same_area && !strncmp(area, "CDungeon", 8) &&
                            (!strncmp(w.flag, "Clear_Dungeon", 13) || !strncmp(w.flag, "CompleteTreasure_Dungeon", 24) ||
                             (w.hashid && !strncmp(w.flag, "CDungeon_TBox_", 14)) ||  // (a shrine's chests: as its treasure)
                             rune_flag(w.flag));  // (RUNESHARE, world.inc: a Plateau rune, anywhere in its shrine)
        // (2026-11-12) Inside a Divine Beast: everything from a partner in the same beast (they are 200 m long; the
        // terminals and the main control unit are progress for both).
        bool whole_beast = same_area && beast_on() && !strncmp(area, "MainFieldDungeon/Remains", 24);
        // (2026-11-14) In the Sanctum / Ganon's arena or the Dark Beast's field: story flags from a partner there too.
        bool whole_castle = same_area && !w.hashid && castle_whole(w.pos, me);
        float dist_check = (!w.hashid && fabsf(dy) < 120.0f) ? d_xz : d;
        bool global_prog = shared_prog_on() &&
                           (!strncmp(w.flag, "Clear_Dungeon", 13) || !strncmp(w.flag, "CompleteTreasure_Dungeon", 24) ||
                            !strncmp(w.flag, "MapTower_", 9) ||
                            !strncmp(w.flag, "Clear_Remains", 13) || rune_flag(w.flag) ||
                            !strcmp(w.flag, "IsGet_PlayerStole2") || !strcmp(w.flag, "IsGet_PlayerStole2_Vagrant") ||
                            (!w.hashid && far_quest_flag(w.flag)));  // (FARQUEST, world.inc)
        bool enemy_chest = w.hashid && strstr(w.flag, "TBox_Field_Enemy") != NULL;
        // (2026-12-05, GitHub #38: a partner did not get a Korok found together) Korok puzzles are spread out (balloons,
        // races, high rocks): a Korok counts for partners within 120 m, as an enemy camp's chest does.
        // SAVAGEWIND_COOP_KOROKRADIUS=0: the normal radius.
        static int kr_c = -1;
        bool korok = strstr(w.flag, "_Npc_HiddenKorok") != NULL && sw_on_c(KOROKRADIUS, &kr_c);
        float eff_radius = (enemy_chest || korok) && share_radius() < 120.0f ? 120.0f : share_radius();
        peer_world_taken = local_in_world() &&
                           (global_prog || (same_area && (dist_check < eff_radius || whole_shrine || whole_beast || whole_castle)));
        if (!peer_world_taken) {
            static int pq_c = -1;
            if (global_prog && !local_in_world() && !w.hashid && sw_on_c(PROGQUEUE, &pq_c)) {
                prog_q_push(w.flag, w.area);
                LOG("[coop] share from the other player: %s - loading/cutscene: queued until in world (PROGQUEUE)\n", w.flag);
                return;
            }
            // Leave far chests closed here when items are not given so the partner can still open them upon arrival.
            // (2026-11-17, play report: "the other players must not be able to open the chest once one player opened
            // it".) A chest opened by a player too far away for its items: still opened here (flag set, our copy
            // locked), its items not given. SAVAGEWIND_COOP_CHESTFAR=0: left closed here, as before. (0.3.5 leaves far
            // chests closed for the partner; with one world the chest is shared, so this stays for ONEWORLD only.)
            if (w.hashid && strstr(w.flag, "_TBox_") && same_area && local_in_world() &&
                enemyloot_on() && sw_on(CHESTFAR) && gdt_get_bool(w.flag) == 0) {
                gdt_set_bool(c, w.flag, true);
                applied[applied_next].crc = crc_of(w.flag), applied[applied_next].at_ns = plat_now_ns();
                applied_next = (applied_next + 1) % 64;
                struct HashHit hit = {w.hashid, 0};
                walk_actors(c, share_actor_name, find_hashid, &hit);
                if (hit.a && !chest_early_was(hit.a)) chest_lid_open(c, hit.a);
                LOG("[coop] share from the other player: %s - %.0f m away: chest opened here too%s, items not given\n",
                    w.flag, d, hit.a ? " (ours locked)" : "");
                return;
            }
            // (ONEWORLD FARPICK, split tests 2026-12-02: a camp's bow / clubs leaning on a log, taken in one game
            // 90 m from the other player, stayed in the other's world: two of them.) A placed item taken by a player
            // too far away: its flag is set here too and our loaded copy removed (not given: one world), as CHESTFAR
            // does for a chest. One in a live enemy's hand here is left alone.
            if (w.hashid && !strstr(w.flag, "_TBox_") && same_area && local_in_world() && enemyloot_on() &&
                gdt_get_bool(w.flag) == 0) {
                gdt_set_bool(c, w.flag, true);
                applied[applied_next].crc = crc_of(w.flag), applied[applied_next].at_ns = plat_now_ns();
                applied_next = (applied_next + 1) % 64;
                struct HashHit hit = {w.hashid, 0};
                walk_actors(c, share_actor_name, find_hashid, &hit);
                const char *what = !hit.a ? "not loaded here"
                                 : held_by_live_enemy(hit.a) ? "in a live enemy's hand here: left alone"
                                 : fruit_flag_rx(c, hit.a, w.flag) ? "a tree's fruit: drops here too"
                                 : despawn_now(c, hit.a, ACTOR_DELETE_REASON) ? "ours removed" : "ours could NOT be removed";
                LOG("[coop] share from the other player: %s - taken %.0f m away: gone here too (one world; %s)\n", w.flag,
                    d, what);
                return;
            }
            // (FRUITZONE; user's split test 2026-12-09, ONEWORLD off: an apple tree felled 176 m off, its apples'
            // flags not set here; P1 came in, its apples were made on their branches over the felled tree and floated
            // until ~10 m. Sims fb8/fb9: set once made, the game deleted 4 of 8 a minute later, and one stayed gone.)
            // A tree's fruit dropped or picked in another game, not loaded here: its flag here too, as in that game, so
            // it is made hidden on its branch (FRUITFAR then puts it where it lies there).
            if (w.hashid && !strncmp(w.flag, "MainField_Item_Fruit_", 21) && same_area && local_in_world() &&
                fruitzone_on() && gdt_get_bool(w.flag) == 0) {
                struct HashHit hit = {w.hashid, 0};
                walk_actors(c, share_actor_name, find_hashid, &hit);
                if (!hit.a) {
                    gdt_set_bool(c, w.flag, true);
                    applied[applied_next].crc = crc_of(w.flag), applied[applied_next].at_ns = plat_now_ns();
                    applied_next = (applied_next + 1) % 64;
                    LOG("[coop] share from the other player: %s - %.0f m away, a tree's fruit not loaded here: flag set "
                        "(made hidden)\n", w.flag, d);
                    return;
                }
            }
            LOG("[coop] share from the other player: %s - not here (%.0f m away%s)\n", w.flag, d,
                same_area ? "" : ", another area");
            return;
        }
        // (2026-11-15, first two-PC session: both players opened the same chest within a second; each game gave its
        // own item, then took the other's too: the pants twice.) Any world/quest/progress flag already on here was
        // already taken or completed here (by us, or shared earlier): its items are not given again, regardless of
        // whether hashid is set or Shared progression is on (e.g. Water_Relic_ArmorSend giving two Zora Armors).
        if (gdt_get_bool(w.flag) == 1) {
            peer_world_taken = false;
            LOG("[coop] share from the other player: %s - already %s here: items not given twice\n",
                w.flag, w.hashid ? "taken" : "done");
            return;
        }
        // (KOROKOWN, korok.inc) our own copy of this Korok is out with its found scene: that scene gives our seed
        if (w.hashid && korok_share_hold(c, &w)) {
            peer_world_taken = false;
            return;
        }
        // (QUESTBUSY, #118 bug 3) our own minigame of a quest runs (saving is off): its timer is only taken down by
        // our own Failed / Finish scene, so the partner's step waits until it has ended
        if (global_prog && !w.hashid && far_quest_flag(w.flag) && questbusy_hold(w.flag)) {
            peer_world_taken = false;  // (its reward is not given: we play the challenge ourselves)
            return;
        }
        // (2026-11-15, play report: while the other player's chest scene played, ours could still be opened, and
        // when their share arrived during OUR opening scene, freezing the chest mid-scene softlocked us - camera
        // only.) If our Link is opening a chest right now (its opening AS within the last 10 s) and this chest is
        // within 4 m of it, it is ours being opened: leave the chest alone and take none of their items (our own
        // scene gives ours; the other game skips ours since its flag is on). SAVAGEWIND_COOP_CHESTBOTH=0: off.
        struct HashHit chest = {w.hashid, 0};
        if (w.hashid && strstr(w.flag, "_TBox_") && sw_on(CHESTBOTH) &&
            local_chest_opening(10000000000ull) &&
            (walk_actors(c, share_actor_name, find_hashid, &chest), chest.a)) {
            float cx = LDF32(chest.a + ACTOR_MTX + 12) - me[0], cz = LDF32(chest.a + ACTOR_MTX + 44) - me[2];
            if (cx * cx + cz * cz < 16.0f && chest_is_ours_now(chest.a, w.hashid)) {
                peer_world_taken = false;
                LOG("[coop] share from the other player: %s - we are opening it ourselves right now: chest left "
                "alone, their items not given\n", w.flag);
                return;
            }
        }
        peer_world_chest = w.hashid && strstr(w.flag, "_TBox_");
        peer_world_map = w.hashid != 0;
        peer_clear_done_before = false;
        if (!strncmp(w.flag, "Clear_Dungeon", 13)) snprintf(peer_clear_name, sizeof peer_clear_name, "%.15s", w.flag + 6);
        // (ORBNAME, GitHub #31 2026-12-18: the partner got one orb too many after Kakariko's shrine) The orb can come with
        // CompleteTreasure_DungeonNNN, before Clear_DungeonNNN: the shrine's name is taken from that flag too, or the orb
        // was counted as another shrine's and given on top of our own. SAVAGEWIND_COOP_ORBNAME=0: off.
        static int orbname_c = -1;
        if (!strncmp(w.flag, "CompleteTreasure_Dungeon", 24) && sw_on_c(ORBNAME, &orbname_c)) {
            snprintf(peer_clear_name, sizeof peer_clear_name, "%.15s", w.flag + 17);
            char cf[32];
            snprintf(cf, sizeof cf, "Clear_%s", peer_clear_name);
            if (gdt_get_bool(cf) == 1) peer_clear_done_before = true;
        }
        gdt_set_bool(c, w.flag, true);
        if (w.hashid && strstr(w.flag, "_Npc_HiddenKorok")) korok_note_shared(w.hashid);
        if (global_prog) orbcatch_flag(w.flag, area, plat_now_ns());
        if (!w.hashid) quest_take_note(w.flag);  // (QUESTTAKE)
        session_flag_record(w.flag, w.hashid, w.area);
        applied[applied_next].crc = crc_of(w.flag), applied[applied_next].at_ns = plat_now_ns();
        applied_next = (applied_next + 1) % 64;
        // A placed item/weapon the other player picked up: gone here too (its actor; the flag keeps it gone).
        uint64_t gone = 0;
        bool locked = false;
        if (w.hashid && !strstr(w.flag, "_TBox_")) {
            struct HashHit hit = {w.hashid, 0};
            walk_actors(c, share_actor_name, find_hashid, &hit);
            // (WEAPONTAKE, split 2026-12-04) A placed weapon one of our enemies picked up is in its hand, not on the
            // ground: the partner's "taken" flag leaves it there.
            if (hit.a && sw_on(WEAPONTAKE) && held_by_live_enemy(hit.a)) {
                LOG("[coop] share from the other player: %s: ours is in a live enemy's hand here: left alone\n",
                    w.flag);
                hit.a = 0;
            }
            if (hit.a && fruit_flag_rx(c, hit.a, w.flag)) hit.a = 0;
            if (hit.a && despawn_now(c, hit.a, ACTOR_DELETE_REASON)) gone = hit.a;
        } else if (w.hashid) {
            // Our copy of the chest: the game read its flag when it loaded it, so it still shows closed, and opening
            // it gave the item a second time (seen 2026-11-08). Freeze it (the actor freeze bit): it cannot be opened
            // now and shows opened from the next load on.
            struct HashHit hit = {w.hashid, 0};
            walk_actors(c, share_actor_name, find_hashid, &hit);
            if (hit.a) {
                // (2026-11-15, play report: "no animation of the chest being opened by the other player") the lid
                // opens here too: the chest's own AS "Open" (TBox_Field ASList: Close CloseWait FrontOpen Open
                // OpenWait Wait). NOT yet seen in game: whether the frozen chest still plays it.
                // SAVAGEWIND_COOP_CHESTOPEN=0: off.
                if (!chest_early_was(hit.a)) chest_lid_open(c, hit.a);
                else if (!chest_lid_pending(hit.a)) chest_freeze(hit.a);
                locked = true;
                char all[300] = "";
                as_list(c, hit.a, all, sizeof all);
                LOG("[coop] share: chest %llx AS: %s\n", (unsigned long long)hit.a, all);
            }
        }
        // (2026-11-21) A Korok found together: our "Koroks found" total (HiddenKorok_Number, the album / map count)
        // goes up too. SAVAGEWIND_COOP_KOROKCOUNT=0: off.
        static int kc_c = -1;
        int32_t kn = 0;
        if (strstr(w.flag, "_Npc_HiddenKorok") && sw_on_c(KOROKCOUNT, &kc_c) &&
            gdt_get_s32("HiddenKorok_Number", &kn) && kn >= 0 && kn < 900) {
            bool ok = gdt_set_s32(c, "HiddenKorok_Number", kn + 1);  // (reads back the new value from the next frame)
            if (ok && kn + 1 > session_korok_max) session_korok_max = kn + 1;
            LOG("[coop] korok: Koroks found %d -> %d%s\n", kn, kn + 1, ok ? "" : " (set refused)");
        }
        LOG("[coop] share from the other player: %s (%.0f m away): flag set%s\n", w.flag, d,
            gone ? ", its actor removed here" : locked ? ", our chest locked" : "");
    } else if (type == COOP_EV_CHEST_SHUT) {  // (a chest closed again there, its item refused)
        chest_shut_ev(c, data, len);
    } else if (type == EV_GATE_RIDE) {
        gate_follow_ev(c, data, len);
    } else if (type == COOP_EV_SHRINE_RIDE) {
        shrine_ride_ev(c, data, len);
    } else if (type == COOP_EV_SHRINE_DOOR) {
        shrine_door_ev(c, data, len);
    } else if (type == EV_GATE_LEAVE) {
        leave_ev(data, len);
    } else if (type == EV_SWITCH) {
        switch_ev(data, len);
    } else if (type == EV_SWITCH_HIT) {
        switch_hit_ev(data, len);
    } else if (type == 7) {  // EV_STORY
        story_ev(data, len);
    } else if (type == 13) {  // EV_STORY_ACK (story.inc: the answer to our cutscene, after we stopped waiting)
        story_ack_ev(data, len);
    } else if (type == COOP_EV_STORYREQ) {  // (story.inc STORYSPOT: the start matrix of the other game's cutscene)
        storyreq_ev(data, len);
    } else if (type == 8) {  // EV_OBJ (objects.inc: a carried object let go / broken in the sender's game)
        objects_ev(c, data, len);
    } else if (type == COOP_EV_AREAFX) {  // (pvp.inc: the other player's arrow hit us / their bomb blew up)
        pvp_areafx_ev(c, data, len);
    } else if (type == COOP_EV_DROP || type == COOP_EV_DROP_GONE) {  // (drops.inc: an item dropped / picked up there)
        drops_ev(c, type, data, len);
    } else if (type == COOP_EV_BEAST_ROT) {  // (beast.inc: a Divine Beast's moving part turned there)
        beast_rot_ev(data, len);
    } else if (type == COOP_EV_GYRO) {  // (gyro.inc: a motion-control platform tilted there)
        gyro_ev(data, len);
    } else if (type == COOP_EV_ICE) {  // (runes.inc: a Cryonis block made / broken there)
        ice_ev(c, data, len);
    } else if (type == COOP_EV_TREE) {  // (trees.inc: a tree cut down there)
        tree_ev(c, data, len);
    } else if (type == COOP_EV_TREE_HIT) {
        tree_hit_ev(data, len);
    } else if (type == COOP_EV_TREE_LIVE) {  // (trees.inc: the trees still cut / damaged there)
        tree_live_ev(data, len);
    } else if (type == COOP_EV_FRUIT) {  // (trees.inc FRUITONE: a fallen fruit at rest / picked up there)
        fruit_ev(data, len);
    } else if (type == COOP_EV_TRUNK) {  // (trees.inc: a felled trunk's pose there)
        trunk_ev(c, data, len);
    } else if (type == COOP_EV_CRITTER) {  // (critters.inc: a placed bird / fish / insect caught or killed there)
        critter_ev(c, data, len);
    } else if (type == COOP_EV_FIRE) {  // (fire.inc: a campfire / cooking pot lit or put out there)
        fire_ev(c, data, len);
    } else if (type == COOP_EV_GRASSFIRE) {  // (grassfire.inc: grass set on fire there)
        grassfire_ev(c, data, len);
    } else if (type == COOP_EV_LIGHTNING) {
        lightning_ev(c, data, len);
    } else if (type == COOP_EV_DROPBOLT) {  // (swordbolt.inc: the host's storm warns / strikes a shared drop)
        swordbolt_ev(data, len);
    } else if (type == COOP_EV_WATERPUZ) {  // (water.inc: shrine water wheels, water levels, timed switches)
        waterpuz_ev(data, len);
    } else if (type == COOP_EV_BEAM) {  // (beams.inc: a Guardian's laser / beam there)
        beam_ev(c, data, len);
    } else if (type == COOP_EV_DRAGON) {  // (dragon.inc: a partner's active sky dragon)
        dragon_ev(data, len);
    } else if (type == COOP_EV_FOODBUFF) {  // (foodbuff.inc: host option + shared food/elixir status effects)
        foodbuff_ev(data, len);
    } else if (type == COOP_EV_UPGRADES_OPT) {  // (sharedinv.inc: host toggle for shared heart/stamina upgrades)
        sharedinv_upgrades_opt_ev(data, len);
    } else if (type == COOP_EV_WORLD_LEVEL) {  // (worldlevel.inc: host LevelSensor world points)
        worldlevel_ev(data, len);
    } else if (type == COOP_EV_MAPMARK) {  // (mapmark.inc: a map marker placed / removed there)
        mapmark_ev(c, data, len);
    } else if (type == COOP_EV_ARROW_FLY) {  // (arrows.inc, protocol 74: the other player's arrow in flight)
        arrow_fly_ev(data, len);
    } else if (type == EV_ITEM && len == (int)sizeof(EvItem)) {
        EvItem it;
        memcpy(&it, data, sizeof it);
        struct WBonus bonus[WB_MAX];
        int bonus_n = wb_unpack(it.name, sizeof it.name, bonus);  // (WEAPONBONUS)
        it.name[sizeof it.name - 1] = 0;
        if (korok_hold_item(&it)) return;  // (KOROKOWN: kept with its held flag)
        if (!peer_world_taken || it.count <= 0 || it.count > 999) return;
        if (!strcmp(it.name, FOUND_RUPEE_NAME) && !foundrupees_on()) {
            LOG("[coop] share from the other player: rupees x%d not added (%s)\n", it.count,
                shared_rupees_on() ? "Share rupees is on: one wallet" : "SAVAGEWIND_COOP_FOUNDRUPEES=0");
            return;
        }
        if (shared_inv_on() && sharedinv_handles_name(it.name)) return;  // (Issue #9: sharedinv syncs all pouch deltas)
        // (2026-11-15, play: "I have 2 spirit orbs, she has 1, she did the shrine's closing scene".) The orb came from
        // her clear, then the same closing scene, shared, ran here too and its own orb came on top. A shared orb that
        // arrives while we are in a shrine waits until we leave it (or 3 min): if our own scene gave us one meanwhile,
        // the shared one is not given. SAVAGEWIND_COOP_ORBWAIT=0: off.
        char area[96];
        local_area(area, sizeof area);
        if (!strcmp(it.name, "Obj_DungeonClearSeal")) orbcatch_orb(peer_clear_name);
        if (!strcmp(it.name, "Obj_DungeonClearSeal") && peer_clear_done_before) {
            LOG("[coop] share from the other player: spirit orb skipped (%s already cleared here)\n", peer_clear_name);
            return;
        }
        if (!strcmp(it.name, "Obj_DungeonClearSeal") && !strncmp(area, "CDungeon", 8) && sw_on(ORBWAIT)) {
            orb_wait.until_ns = plat_now_ns() + 180000000000ull;
            bool same_shrine = !peer_clear_name[0] || !strcmp(peer_clear_name, orb_enter.name);
            if (sw_on_c(ORBOWN, &orbown_c) && orb_enter.area == crc_of(area) && orb_enter.had >= 0) {
                orb_wait.had = orb_enter.had;
                if (!same_shrine) orb_wait.other += it.count;
                else if (orb_wait.count < 1) orb_wait.count = 1;
            } else {
                if (orb_wait.count < 1) orb_wait.count = 1;
                orb_wait.had = pouch_count_of(it.name);
            }
            LOG("[coop] share from the other player: spirit orb x%d waits until we leave the shrine (we have %d)\n",
                it.count, orb_wait.had);
            return;
        }
        // (ONEWORLD, 2026-12-02: one world for both players, whoever takes a thing has it) A chest's or a placed
        // item's weapons, armor, materials and rupees stay with the player who took them: the flag above still closes
        // the chest / removes the item here. Progress (spirit orbs, Korok seeds, key items: Obj_*) is still shared, and
        // so is what a story / quest flag gave (no map actor: the paraglider, a quest's reward): both players get it.
        if (enemyloot_on() && peer_world_map && (!strncmp(it.name, "Weapon_", 7) || !strncmp(it.name, "Armor_", 6) ||
                               !strncmp(it.name, "Item_", 5) || strstr(it.name, "Rupee"))) {
            LOG("[coop] share from the other player: %s x%d stays theirs (one world)\n", it.name, it.count);
            return;
        }
        if (menushare_on() && (local_paused() || spawn_hold())) {
            bool dedup_ev = !peer_world_map && (spawn_hold() || framepace_in_event());
            int32_t base = dedup_ev ? share_item_count(c, it.name) : -1;
            menu_share_push(it.name, it.count, peer_world_chest, dedup_ev, base, plat_now_ns(), bonus, bonus_n);
            return;
        }
        int32_t had = pouch_count_of(it.name);
        give_shared_item_bonus(c, it.name, it.count, bonus, bonus_n);
        if ((pickup_toast_on() || peer_world_chest) && pouch_count_of(it.name) > had && getdemo_mode() >= 0)
            getdemo_push(it.name);
    }
}

// (58) An event from player `origin` (with more than two players, events of every world player arrive; the host
// relays them with the sender's id). The handlers read "the other player" (coop_net_get_remote...) and the last
// share they took (peer_world_taken / _chest) as that player's, so the distance rules apply to the player that sent
// it. With two players origin is always the partner: as before.
static int world_ev_origin = -1;  // (59) while an event is handled: the player it comes from (objects.inc)
static void wildlife_event(Cpu *c, uint16_t type, const uint8_t *data, int len, int origin);
static void fauna_event(Cpu *c, const uint8_t *data, int len, int origin);  // (coop/fauna.inc)
static void dish_event(uint16_t type, const uint8_t *data, int len, int origin);
static void world_event_from(Cpu *c, uint16_t type, const uint8_t *data, int len, int origin) {
    if (type == COOP_EV_PING) {
        ping_ev(c, data, len, origin);
        return;
    }
    if (type == COOP_EV_DISH || type == COOP_EV_DISH_RESULT) {
        dish_event(type, data, len, origin);
        return;
    }
    if (type == COOP_EV_FAUNA_GONE) {
        fauna_event(c, data, len, origin);
        return;
    }
    if (type == COOP_EV_REVIVE) {
        downed_ev(data, len, origin);
        return;
    }
    if (type == COOP_EV_SHAREDINV) {
        sharedinv_ev(data, len, origin);
        return;
    }
    if (type == COOP_EV_SHAREDINV_DISH) {
        sharedinv_dish_ev(data, len, origin);
        return;
    }
    if (type == COOP_EV_REST) {
        rest_ev(data, len, origin);
        return;
    }
    if (type == COOP_EV_KOROK) {
        korok_ev(data, len, origin);
        return;
    }
    if (type == COOP_EV_GONE) {
        gone_event(c, data, len);
        return;
    }
    if (type == COOP_EV_ENEMY_WEAPON) {
        enemyweapon_event(data, len);
        return;
    }
    if (type == COOP_EV_ENEMY_WEAPON_REST) {  // (EWLOOSE, #111 bug 4)
        ewloose_event(data, len);
        return;
    }
    if (type == COOP_EV_BEAST_WP) {  // (BEASTWP, #159)
        beastwp_event(data, len);
        return;
    }
    if (type == COOP_EV_HOSTSAVE) {
        hostsave_ev(data, len, origin);
        return;
    }
    if (type == COOP_EV_BULLET) {
        bullet_ev(data, len, origin);
        return;
    }
    if (type == COOP_EV_VITALS) {
        party_ev(data, len, origin);
        return;
    }
    if (type == COOP_EV_WILD_POLL || type == COOP_EV_WILD_ROSTER) {
        wildlife_event(c, type, data, len, origin);
        return;
    }
    int o = origin & 7;
    bool other = origin >= 0 && origin != coop_net_partner_id();
    peer_world_taken = peer_ev_taken[o], peer_world_chest = peer_ev_chest[o], peer_clear_done_before = peer_ev_clear_done[o];
    memcpy(peer_clear_name, peer_ev_clear_name[o], sizeof peer_clear_name);
    if (other) coop_net_view(origin);
    world_ev_origin = origin;
    world_event(c, type, data, len);
    world_ev_origin = -1;
    if (other) coop_net_view(-1);
    peer_ev_taken[o] = peer_world_taken, peer_ev_chest[o] = peer_world_chest, peer_ev_clear_done[o] = peer_clear_done_before;
    memcpy(peer_ev_clear_name[o], peer_clear_name, sizeof peer_clear_name);
}

// An item shared by the other player into our pouch (the game's pouch add), kept out of our own pouch diff.
static void give_shared_item(Cpu *c, const char *name, int count) { give_shared_item_bonus(c, name, count, NULL, 0); }
static void give_shared_item_bonus(Cpu *c, const char *name, int count, const struct WBonus *b, int bn) {
    if (!strcmp(name, FOUND_KEY_NAME)) {  // (SMALLKEY) the map's key count, through the game's own counter
        int32_t before = -1, after = -1;
        if (count <= 0 || count > 9 || !smallkey_get(c, &before)) {
            LOG("[coop] share from the other player: small key x%d: we are not in a shrine / beast (or SMALLKEY off): "
                "not added\n", count);
            return;
        }
        smallkey_add(c, count);
        smallkey_get(c, &after);
        if (keys_prev >= 0 && after > before) keys_prev += after - before;  // (not ours to send back)
        LOG("[coop] share from the other player: got small key x%d (this map's keys %d -> %d)\n", count, (int)before,
            (int)after);
        return;
    }
    if (!strcmp(name, FOUND_RUPEE_NAME)) {  // (FOUNDRUPEES) into the wallet, not the pouch
        int32_t before = 0, after = -1;
        if (count <= 0 || !sinv_rupee_now(&before)) {
            LOG("[coop] share from the other player: rupees x%d: our wallet is not readable: not added\n", count);
            return;
        }
        sinv_rupee_set(c, before + count, &after);
        int32_t got = after > before ? after - before : 0;
        // (not ours to send back: into the "before" values, as a pouch item goes into pouch_prev)
        if (rupee_prev >= 0) rupee_prev += got;
        if (rupee_buf_ns) rupee_buf_base += got;
        LOG("[coop] share from the other player: got rupees x%d (wallet %d -> %d)\n", count, (int)before, (int)after);
        return;
    }
    {
        struct { char name[64]; int32_t count; } it;
        snprintf(it.name, sizeof it.name, "%s", name);
        it.count = count;
        if (!world_safestring(it.name)) return;
        int32_t had = pouch_count_of(it.name);
        wb_pouch_add(c, it.name, it.count, b, bn);
        wb_sync(it.name);
        int32_t now_has = pouch_count_of(it.name);
        // Our own pouch diff must not count it (2026-11-11, a two-game test): when an acquisition of ours is open at the
        // same time (both games turned FirstTower_Activated on in the chest's scene), it took the received armor as
        // ours and sent it back, and the other game's chest acquisition sent that one back again: Armor_001_Lower x2
        // in both games, and saved so. The item goes into the "before" snapshot (also the one held over a scene).
        int32_t gained = now_has > had ? now_has - had : it.count;
        if (pouch_prev_n >= 0) {
            int k = 0;
            while (k < pouch_prev_n && strcmp(pouch_prev[k].name, it.name)) k++;
            if (k == pouch_prev_n && pouch_prev_n < POUCH_MAX) {
                snprintf(pouch_prev[k].name, sizeof pouch_prev[k].name, "%s", it.name);
                pouch_prev[k].count = 0;
                pouch_prev_n++;
            }
            if (k < pouch_prev_n) pouch_prev[k].count += gained;
        }
        sharedinv_note_applied(it.name, gained);
        LOG("[coop] share from the other player: got %s x%d (pouch %d -> %d)\n", it.name, it.count, had, now_has);
        // (2026-11-21, 11-20 evening play: the host opened a chest, the partner's weapon pouch was full, she got
        // nothing.) A weapon / shield / bow that did not fit is put on the ground at our Link instead, as the game
        // does with a chest item that does not fit. SAVAGEWIND_COOP_FULLDROP=0: off.
        static int fulldrop_c = -1;
        if (now_has <= had && !strncmp(it.name, "Weapon_", 7) && sw_on_c(FULLDROP, &fulldrop_c)) {
            float p[3];
            if (player_pos(p)) {
                p[1] += 1.0f;
                uint64_t a = spawn_now(c, it.name, p);
                LOG("[coop] share from the other player: %s did not fit in the pouch: put on the ground here (%s)\n",
                    it.name, a ? "made" : "refused");
            }
        }
    }
}

// (2026-11-15, play report: while the other player's chest-opening scene played, the same chest could be opened here
// too, and that softlocked.) Their share (EV_WORLD) only comes when their scene ends and the chest's flag turns on. So
// as soon as the other player plays the chest-opening AS, the chest nearest their avatar (within 2.5 m) is locked
// here (the actor freeze bit, as for a shared chest) and its lid opens. Not when our Link is opening that one itself.
// No protocol change. SAVAGEWIND_COOP_CHESTEARLY=0: off.
static bool chest_name(const char *n) { return !strncmp(n, "TBox_", 5); }
struct ChestNear { float p[3], best; uint64_t a; };
static void chest_near_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)c; (void)name;
    struct ChestNear *k = ctx;
    float dx = LDF32(a + ACTOR_MTX + 12) - k->p[0], dy = LDF32(a + ACTOR_MTX + 28) - k->p[1],
          dz = LDF32(a + ACTOR_MTX + 44) - k->p[2];
    float d = dx * dx + dy * dy + dz * dz;
    if (d < k->best) k->best = d, k->a = a;
}
// (2026-11-17, 3-player play: not one "[coop] chest" line in two players' logs although partners opened chests.)
// Causes found in the logs: (1) only the world partner was watched (coop_net_get_remote): with 3+ players a chest
// opened by any other player was never locked; (2) only the Unlock AS counted, but big iron chests are only kicked
// (GetTreasurebox_Kick, no Unlock before it). Now every player whose world is shared with ours is watched, each with
// its own action counter, and Unlock or Kick starts the lock. SAVAGEWIND_COOP_CHESTALL=0: the partner only, Unlock
// only (as before).
static uint64_t chest_early_done[8];  // chests locked by chest_early_frame (any player), newest last
static int chest_early_next;
static bool chest_early_was(uint64_t a) {
    for (int i = 0; i < 8; i++)
        if (a && chest_early_done[i] == a) return true;
    return false;
}
static void chest_early_one(Cpu *c, int pid, uint8_t *seq_done, bool all) {
    CoopState rs;
    double age = 99;
    if (pid >= 0) coop_net_view(pid);
    bool ok = coop_net_get_remote(&rs, &age);
    if (pid >= 0) coop_net_view(-1);
    bool opening = rs.anim == COOP_ANIM_CHEST_OPEN || (all && rs.anim == COOP_ANIM_CHEST_KICK);
    if (!ok || age > 1.0 || !opening || rs.anim_seq == *seq_done) return;
    char area[96];
    if (rs.area != local_area(area, sizeof area) || !isfinite(rs.pos[0]) || !isfinite(rs.pos[1]) || !isfinite(rs.pos[2]))
        return;
    *seq_done = rs.anim_seq;
    struct ChestNear k = {{rs.pos[0], rs.pos[1], rs.pos[2]}, 2.5f * 2.5f, 0};
    walk_actors(c, chest_name, chest_near_seen, &k);
    if (!k.a) {
        LOG("[coop] chest: player %d plays a chest-opening AS but no chest is within 2.5 m of them here\n", pid);
        return;
    }
    if (chest_early_was(k.a) || chest_lid_pending(k.a)) return;  // (already locked: e.g. Unlock, then Kick)
    float me[3];
    memcpy(me, (const void *)(uintptr_t)(player_info_ptr() + 0x88), 12);
    float mx = LDF32(k.a + ACTOR_MTX + 12) - me[0], mz = LDF32(k.a + ACTOR_MTX + 44) - me[2];
    if (local_chest_opening(10000000000ull) && mx * mx + mz * mz < 16.0f && chest_is_ours_now(k.a, 0)) {
        LOG("[coop] chest: player %d opens the chest we are opening too: left alone\n", pid);
        return;
    }
    chest_lid_open(c, k.a);
    chest_early_done[chest_early_next] = k.a, chest_early_next = (chest_early_next + 1) % 8;
    LOG("[coop] chest: player %d opens a chest (%llx, %.1f m from them, %s): locked here, lid opening\n", pid,
        (unsigned long long)k.a, sqrtf(k.best), rs.anim == COOP_ANIM_CHEST_KICK ? "kick" : "unlock");
}
static void chest_early_frame(Cpu *c) {
    static int on = -1, all = -1;
    static uint8_t seq_done[9];
    if (on < 0) on = sw_on(CHESTEARLY), all = sw_on(CHESTALL);
    if (!local_in_world()) memset(chest_early_done, 0, sizeof chest_early_done);  // (addresses get reused after a load)
    if (!on || !local_in_world()) return;
    if (!all) {
        chest_early_one(c, -1, &seq_done[8], false);
        return;
    }
    int part = coop_net_partner_id();
    uint32_t w = coop_net_world_players(1.0) | (part >= 0 ? 1u << part : 0u);
    if (part < 0 && !w) {  // (no ids yet: plain two-player view)
        chest_early_one(c, -1, &seq_done[8], true);
        return;
    }
    for (int pid = 0; pid < 8; pid++)
        if (w >> pid & 1) chest_early_one(c, pid, &seq_done[pid], true);
}

// ---- our own chest (2026-11-19, play report, shrine chest Dungeon007, host log play/savagewind.log ~13800-14047)
// (a) The partner's "got item" panel came only when the opener closed the item pop-up: the share went out when the
// chest's flag turned on, at the END of the opening scene. The item reaches our pouch when the pop-up appears
// (Demo_SetItemDataToPouch, then the window). Now, while our Link opens a chest, the first item
// that reaches the pouch sends the chest's flag and its items at once (acq.early); the flag turning on later sends
// nothing more. SAVAGEWIND_COOP_CHESTITEMEARLY=0: at the flag, as before.
// (b) A full pouch: the game shows the item, puts it back and closes the chest again; no item, no flag (log: the
// first try sent nothing). But the partners' copies had been locked open by CHESTEARLY when our opening AS began, and
// stayed open. Now when our opening scene ends without the chest's flag (and no item of it reached the pouch) we tell
// the others (COOP_EV_CHEST_SHUT): their copy closes and can be opened again. Items are only ever shared from a real
// pick-up (the pouch), so nothing is given for a refused chest. SAVAGEWIND_COOP_CHESTSHUT=0: off.
static struct {
    uint64_t a, start_ns, calm_ns;
    uint32_t hid;
    float pos[3];
    char flag[96];
    bool event_seen, early_sent;
} chest_mine;
static bool chest_item_early_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(CHESTITEMEARLY);
    return on;
}
static bool chest_shut_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(CHESTSHUT);
    return on;
}
static const char *chest_flag_of(uint32_t hid) {  // (the chest's flag name, from the placed actors we name)
    for (int k = 0; k < named_n; k++)
        if (named[k].hashid == hid && strstr(named[k].name, "_TBox_")) return named[k].name;
    return NULL;
}
// (CHESTMINE, GitHub #91: the shrine's two chests stand 2 m apart; the host opened one, and within 10 s the guest
// opened the other: the host took it for its own opening, kept the guest's share out and left that chest shut, so
// the host only got the item by opening it again) While we track the chest our Link opens (chest_mine), only THAT
// chest counts as ours. SAVAGEWIND_COOP_CHESTMINE=0: any chest within 4 m during our opening, as before.
static struct { uint64_t a; uint32_t hid; } chest_last;  // (the chest we opened last)
static bool chest_is_ours_now(uint64_t a, uint32_t hid) {
    static int c_ = -1;
    if (!sw_on_c(CHESTMINE, &c_) || (!chest_item_early_on() && !chest_shut_on())) return true;
    // (our chest's tracking ends once its flag is on, often mid-scene: the last one still counts as ours; with no
    // chest tracked at all, the old rule)
    if (!chest_mine.a && !chest_last.a) return true;
    return (chest_mine.a && (chest_mine.a == a || (hid && chest_mine.hid == hid))) ||
           (chest_last.a && (chest_last.a == a || (hid && chest_last.hid == hid)));
}
static void chest_mine_end(const char *why) {
    if (chest_mine.a)
        LOG("[coop] chest: our chest %s: %s\n", chest_mine.flag[0] ? chest_mine.flag : "(no flag name)", why);
    if (chest_mine.a) chest_last.a = chest_mine.a, chest_last.hid = chest_mine.hid;
    memset(&chest_mine, 0, sizeof chest_mine);
}
// Every 0.25 s (world_frame).
static void chest_mine_frame(Cpu *c, uint64_t now, const float me[3]) {
    static bool was_opening;
    bool opening = local_chest_open_ns && now - local_chest_open_ns < 400000000ull;
    bool started = opening && !was_opening;
    was_opening = opening;
    if (!local_in_world()) {
        memset(&chest_mine, 0, sizeof chest_mine), memset(&chest_last, 0, sizeof chest_last);
        return;
    }
    if (!chest_item_early_on() && !chest_shut_on()) return;
    if (started && !chest_mine.a) {
        struct ChestNear k = {{me[0], me[1], me[2]}, 2.5f * 2.5f, 0};
        walk_actors(c, chest_name, chest_near_seen, &k);
        uint32_t hid = k.a ? actor_hash(c, k.a) : 0;
        const char *flag = hid ? chest_flag_of(hid) : NULL;
        if (!k.a || !flag) {
            LOG("[coop] chest: our Link opens a chest, but %s\n", !k.a ? "none is within 2.5 m" : "its flag name is not known");
            return;
        }
        if (gdt_get_bool(flag) == 1) return;  // (opened before: nothing to share)
        chest_mine.a = k.a, chest_mine.hid = hid, chest_mine.start_ns = now;
        chest_mine.pos[0] = LDF32(k.a + ACTOR_MTX + 12), chest_mine.pos[1] = LDF32(k.a + ACTOR_MTX + 28),
        chest_mine.pos[2] = LDF32(k.a + ACTOR_MTX + 44);
        snprintf(chest_mine.flag, sizeof chest_mine.flag, "%s", flag);
        LOG("[coop] chest: our Link opens %s: its item is shared when it reaches the pouch\n", flag);
        return;
    }
    if (!chest_mine.a) return;
    bool in_ev = framepace_in_event();
    if (in_ev) chest_mine.event_seen = true, chest_mine.calm_ns = 0;
    if (gdt_get_bool(chest_mine.flag) == 1) { chest_mine_end("opened (its flag is on)"); return; }
    if (chest_mine.event_seen && !in_ev) {
        if (!chest_mine.calm_ns) chest_mine.calm_ns = now;
        else if (now - chest_mine.calm_ns > 2000000000ull) {
            if (chest_mine.early_sent) { chest_mine_end("scene over, item shared, flag still off"); return; }
            char area[96];
            CoopChestShut e = {chest_mine.hid, local_area(area, sizeof area), {chest_mine.pos[0], chest_mine.pos[1], chest_mine.pos[2]}, 0};
            bool sent = chest_shut_on() && coop_chest_shut_ok(&e) && coop_net_send_event(COOP_EV_CHEST_SHUT, &e, sizeof e);
            chest_mine_end(sent ? "closed again without its item (pouch full?): the other players' copies close too"
                                : "closed again without its item (pouch full?): nobody told");
            return;
        }
    }
    if (!chest_mine.event_seen && now - chest_mine.start_ns > 10000000000ull) { chest_mine_end("no opening scene: forgotten"); return; }
    if (now - chest_mine.start_ns > 120000000000ull) chest_mine_end("still not opened after 2 min: forgotten");
}
// While our chest opens: an item that reached the pouch opens its acquisition at once (world_frame, before the diff).
static void chest_mine_pouch(uint64_t now, const struct PouchCount *cur, int cn) {
    // (CHESTOWNFLAG, 2026-12-19, test_all fast) A story flag still open (hashid 0: a scene that just ended) took the chest's
    // item as its own. The partner had that flag already, so since PR #144 the item was dropped there. The story flag is
    // sent first now (acq_send below) and the item goes with its chest. SAVAGEWIND_COOP_CHESTOWNFLAG=0: as before.
    static int cof_c = -1;
    if (acq.open && (acq.w.hashid || !sw_on_c(CHESTOWNFLAG, &cof_c))) return;
    if (!chest_mine.a || chest_mine.early_sent || cn < 0 || pouch_prev_n < 0 || !chest_item_early_on()) return;
    bool gain = false;
    for (int i = 0; i < cn && !gain; i++) {
        int32_t before = 0;
        for (int j = 0; j < pouch_prev_n; j++)
            if (!strcmp(pouch_prev[j].name, cur[i].name)) before = pouch_prev[j].count;
        gain = cur[i].count > before && strncmp(cur[i].name, "Item_Cook_", 10) && !drops_owns_gain(cur[i].name, now) &&
               !castle_item_own(cur[i].name);
    }
    if (!gain) return;
    acq_send();
    memset(&acq, 0, sizeof acq);
    acq.open = true, acq.early = true, acq.opened_ns = now;
    float *me = (float *)(uintptr_t)(player_info_ptr() + 0x88);
    memcpy(acq.w.pos, me, 12);
    acq.w.hashid = chest_mine.hid;
    char area[96];
    acq.w.area = local_area(area, sizeof area);
    snprintf(acq.w.flag, sizeof acq.w.flag, "%s", chest_mine.flag);
    chest_mine.early_sent = true;
    chest_early_sent_crc = crc_of(chest_mine.flag), chest_early_sent_ns = now;
    LOG("[coop] share: %s - its item reached our pouch (the pop-up): shared now\n", chest_mine.flag);
}
// The other player's chest closed again with its item refused (COOP_EV_CHEST_SHUT): our copy, locked open by
// CHESTEARLY, closes and can be opened again.
static void chest_shut_ev(Cpu *c, const uint8_t *data, int len) {
    if (len != (int)sizeof(CoopChestShut) || !local_in_world()) return;
    CoopChestShut e;
    memcpy(&e, data, sizeof e);
    if (!coop_chest_shut_ok(&e)) { LOG("[coop] chest: bad chest-closed event dropped\n"); return; }
    if (!chest_shut_on()) return;
    char area[96];
    if (e.area != local_area(area, sizeof area)) return;
    struct HashHit hit = {e.hash, 0};
    walk_actors(c, share_actor_name, find_hashid, &hit);
    const char *flag = chest_flag_of(e.hash);
    if (!hit.a) { LOG("[coop] chest: the other player's chest %u closed again: not loaded here\n", e.hash); return; }
    if (flag && gdt_get_bool(flag) == 1) {
        LOG("[coop] chest: the other player's chest %s closed again, but it is opened here: left open\n", flag);
        return;
    }
    float me[3];
    memcpy(me, (const void *)(uintptr_t)(player_info_ptr() + 0x88), 12);
    float mx = LDF32(hit.a + ACTOR_MTX + 12) - me[0], mz = LDF32(hit.a + ACTOR_MTX + 44) - me[2];
    if (local_chest_opening(10000000000ull) && mx * mx + mz * mz < 16.0f && chest_is_ours_now(hit.a, e.hash)) {
        LOG("[coop] chest: the other player's chest %u closed again: we are opening it ourselves, left alone\n", e.hash);
        return;
    }
    for (int i = 0; i < 8; i++)
        if (chest_early_done[i] == hit.a) chest_early_done[i] = 0;
    for (int i = 0; i < 4; i++)
        if (chest_lid[i].a == hit.a) chest_lid[i].a = 0;
    ST8(hit.a + ENEMY_FLAGS, (uint8_t)(LD8(hit.a + ENEMY_FLAGS) & ~ENEMY_SKIP_AI));
    play_anim(c, hit.a, "Close", 0);
    for (int i = 0; i < 4; i++)  // (then the closed pose, held: stage 2 of the lid steps)
        if (!chest_lid[i].a) { chest_lid[i].a = hit.a, chest_lid[i].at_ns = plat_now_ns() + 2000000000ull, chest_lid[i].stage = 2; break; }
    LOG("[coop] chest: the other player's chest %s closed again (item refused there): ours closes, openable again\n",
        flag ? flag : "?");
}

static volatile int pouch_dump;  // `coop pouch [filter]` (dev)
static char pouch_dump_filter[64];
// (#198, PROGQUEUE) Global progression/quest flags (FindDungeon_Finish, Find_Impa_Activated, GanonQuest_Activated,
// IsGet_PlayerStole2, etc.) arriving while the partner is still finishing a shared cutscene/movie (!local_in_world())
// were dropped permanently. Queue up to 32 of them and apply once local_in_world() returns. SAVAGEWIND_COOP_PROGQUEUE=0: off.
#define PROG_Q_MAX 32
static struct { char flag[64]; uint32_t area; } prog_q[PROG_Q_MAX];
static int prog_q_n;
static void prog_q_push(const char *flag, uint32_t area) {
    if (!flag || !flag[0]) return;
    for (int i = 0; i < prog_q_n; i++)
        if (!strcmp(prog_q[i].flag, flag)) return;
    if (prog_q_n >= PROG_Q_MAX) return;
    snprintf(prog_q[prog_q_n].flag, sizeof prog_q[0].flag, "%s", flag);
    prog_q[prog_q_n].area = area;
    prog_q_n++;
}
static void prog_q_drain(Cpu *c) {
    if (!prog_q_n || !local_in_world()) return;
    char area[96];
    local_area(area, sizeof area);
    uint64_t now = plat_now_ns();
    for (int i = 0; i < prog_q_n; i++) {
        const char *f = prog_q[i].flag;
        if (gdt_get_bool(f) == 1) continue;
        gdt_set_bool(c, f, true);
        orbcatch_flag(f, area, now);
        quest_take_note(f);
        session_flag_record(f, 0, prog_q[i].area);
        applied[applied_next].crc = crc_of(f), applied[applied_next].at_ns = now;
        applied_next = (applied_next + 1) % 64;
        LOG("[coop] share from the other player: %s - applied from queue (PROGQUEUE)\n", f);
    }
    prog_q_n = 0;
}
static void world_flags(uint64_t now, const float *me);
static void world_frame(Cpu *c) {
    static uint64_t next_ns, named_ns;
    if (!coop_net_on()) prog_q_n = 0;
    else prog_q_drain(c);
    if (local_in_world()) wb_dev_frame(c);
    chest_early_frame(c);
    chest_lid_frame(c);
    getdemo_frame(c);
    if ((orb_wait.count || orb_wait.other) && local_in_world() && !(menushare_on() && (local_paused() || spawn_hold()))) {  // (a shared spirit orb held while we were in the shrine)
        char area[96];
        local_area(area, sizeof area);
        if (strncmp(area, "CDungeon", 8) || plat_now_ns() > orb_wait.until_ns) {
            int32_t now_has = pouch_count_of("Obj_DungeonClearSeal");
            int got_own = now_has > orb_wait.had ? now_has - orb_wait.had : 0;
            int give = (orb_wait.count > got_own ? orb_wait.count - got_own : 0) + orb_wait.other;
            LOG("[coop] shared spirit orb x%d: our own scene gave %d meanwhile: %d given now\n", orb_wait.count + orb_wait.other, got_own,
                give > 0 ? give : 0);
            if (give > 0) give_shared_item(c, "Obj_DungeonClearSeal", give);
            orb_wait.count = orb_wait.other = 0;
            orb_enter.area = 0;  // (read again below)
        }
    }
    if (pouch_dump) {
        pouch_dump = 0;
        static struct PouchCount all[POUCH_MAX];
        int n = pouch_read(all), shown = 0;
        for (int i = 0; i < n; i++)
            if (strstr(all[i].name, pouch_dump_filter)) LOG("[coop] pouch %s %d\n", all[i].name, all[i].count), shown++;
        LOG("[coop] pouch: %d kinds, %d shown\n", n, shown);
    }
    static uint32_t area_was;
    if (!share_on()) {
        uint16_t type;
        int len, origin;
        uint8_t data[COOP_EVENT_DATA];
        for (int i = 0; i < 8 && local_in_world() && coop_net_next_event_from(&type, data, &len, &origin); i++)
            if (type == COOP_EV_DISH || type == COOP_EV_DISH_RESULT) dish_event(type, data, len, origin);
            else if (type == COOP_EV_PING) ping_ev(c, data, len, origin);
        return;
    }
    // Peer events first (they wait in the queue while we are loading).
    uint64_t now = plat_now_ns();
    bool placed = last_local.placed_since_ns && now - last_local.placed_since_ns > 3000000000ull;
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    if (!placed || here != area_was) {
        // One still open goes out first (it carries its own area): a shrine's clear scene ends with the ride back
        // up, and that area change used to drop the clear (seen 2026-11-08).
        acq_send();
        world_reset();
        gate_release_all();
        named_n = 0;
        named_story();
        area_was = here;
        if (!placed) return;
    }
    if (local_in_world()) {  // (ORBOWN: seed shrine entry baseline before handling peer events, avoiding 250 ms race)
        if (strncmp(area, "CDungeon/", 9)) orb_enter.area = 0;
        else if (orb_enter.area != here) {
            int32_t orbs = pouch_count_of("Obj_DungeonClearSeal");
            if (orbs >= 0) {
                orb_enter.area = here, orb_enter.had = orbs;
                snprintf(orb_enter.name, sizeof orb_enter.name, "%.15s", area + 9);
            }
        }
    }
    menu_share_frame(c, now);
    {
        uint16_t type;
        int len;
        uint8_t data[COOP_EVENT_DATA];
        int origin = 0;
        for (int i = 0; i < 8 && local_in_world() && !coop_save_busy() && coop_net_next_event_from(&type, data, &len, &origin); i++)
            world_event_from(c, type, data, len, origin);  // (they wait in the queue while we load or save)
    }
    gate_frame(c, now);
    if (now < next_ns) return;
    next_ns = now + 250000000ull;
    const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
    if (now >= named_ns) {  // the placed things around us, by flag name
        named_ns = now + 1000000000ull;
        // (the flag prefix: "MainField", a shrine's "DungeonNNN", and inside a Divine Beast "MainFieldDungeon" - not
        // "RemainsWater", which matched no flag: chests and terminals in a beast were never shared, found 2026-11-12)
        // (2026-11-17: a shrine's chests and items are "CDungeon_<name>_<hash>" in the game data - 157 + 39 + 8
        // CDungeon_TBox_Dungeon_* flags, no "DungeonNNN_" actor flag at all - so shrine chests were never shared nor
        // locked: a partner could open the same shrine chest again. SAVAGEWIND_COOP_SHRINEFLAGS=0: "DungeonNNN" as before.)
        static int cdg = -1;
        if (cdg < 0) cdg = sw_on(SHRINEFLAGS);
        const char *prefix = !strcmp(area, "MainField")                ? "MainField"
                             : !strncmp(area, "MainFieldDungeon/", 17) ? "MainFieldDungeon"
                             : cdg && !strncmp(area, "CDungeon/", 9)   ? "CDungeon"
                                                                       : strchr(area, '/') + 1;
        struct NamedCtx x = {prefix, now, {me[0], me[1], me[2]}};
        walk_actors(c, world_actor_name, named_seen, &x);
    }
    chest_mine_frame(c, now, me);
    // (108) a load in progress (a manual System > Load included, which keeps PlayerInfo "placed"): drop the flag
    // baseline so the first look after the world is back records the save's pre-existing flags instead of sharing
    // them as newly earned.
    if (local_in_world()) world_flags(now, me);  // (first: an item picked up turns its flag on in the same frame it reaches the pouch)
    else flag_n = 0;
    if (local_in_world() && !framepace_in_event() && downed_is_alive() && !revive.pending) {
        int32_t kn = 0;
        if (gdt_get_s32("HiddenKorok_Number", &kn) && kn > session_korok_max && kn < 900)
            session_korok_max = kn;
    }
    // Pouch: what came in since the last look (only counted while an acquisition is open).
    // (GAINBUF, issue #40, from PR 61 by ryanharbaoui24-svg) A gain seen while no acquisition is open is kept for 1 s:
    // a ground weapon can reach the pouch one look before its flag turns on and opens the acquisition, which then had
    // no item. (Items a partner's share gave us are already in the "before" snapshot: never a gain here.)
    // SAVAGEWIND_COOP_GAINBUF=0: off.
    static int gainbuf_c = -1;
    bool gainbuf = sw_on_c(GAINBUF, &gainbuf_c);
    // (2026-12-05, GitHub #31: "the orbs kept increasing"; a split-screen log had one shrine's clear sent with spirit
    // orb x2, x1, x1.) During a scene the "before" snapshot is held (below), so the same gain was seen again every
    // frame and filled several slots. A gain measured from the same "before" now updates its slot (the newest total)
    // instead of adding one. SAVAGEWIND_COOP_GAINDEDUP=0: as before.
    static int gaindedup_c = -1;
    bool gaindedup = sw_on_c(GAINDEDUP, &gaindedup_c);
    static struct { char name[64]; int32_t count, before; uint64_t at_ns; } recent_gains[8];
    static int recent_next;
    static struct PouchCount cur[POUCH_MAX];
    int cn = pouch_read(cur);
    static struct WbSnap wb_cur;  // (WEAPONBONUS) the same moment's weapons with their bonuses
    if (cn >= 0) wb_snap_read(&wb_cur);
    chest_mine_pouch(now, cur, cn);
    if (cn >= 0 && local_in_world()) {  // (ORBOWN) the spirit orbs we came into this shrine with
        char oa[96];
        uint32_t here = local_area(oa, sizeof oa);
        int32_t orbs = 0;
        for (int i = 0; i < cn; i++)
            if (!strcmp(cur[i].name, "Obj_DungeonClearSeal")) orbs = cur[i].count;
        if (strncmp(oa, "CDungeon/", 9)) orb_enter.area = 0;
        else if (orb_enter.area != here || orbs < orb_enter.had) {  // (fewer: an older save was loaded)
            orb_enter.area = here, orb_enter.had = orbs;
            snprintf(orb_enter.name, sizeof orb_enter.name, "%.15s", oa + 9);
        }
    }
    if (cn >= 0 && pouch_prev_n >= 0 && !acq.open && gainbuf) {
        for (int i = 0; i < cn; i++) {
            int32_t before = 0;
            for (int j = 0; j < pouch_prev_n; j++)
                if (!strcmp(pouch_prev[j].name, cur[i].name)) before = pouch_prev[j].count;
            if (cur[i].count <= before || !strncmp(cur[i].name, "Item_Cook_", 10)) continue;
            int s = -1;
            for (int k = 0; gaindedup && k < 8 && s < 0; k++)
                if (recent_gains[k].at_ns && recent_gains[k].before == before && !strcmp(recent_gains[k].name, cur[i].name))
                    s = k;
            if (s < 0) s = recent_next, recent_next = (recent_next + 1) % 8;
            wb_name_set(recent_gains[s].name, sizeof recent_gains[s].name, cur[i].name);
            wb_note_gain(recent_gains[s].name, sizeof recent_gains[s].name, &wb_cur, &wb_gate, false);
            recent_gains[s].count = cur[i].count - before;
            recent_gains[s].before = before;
            recent_gains[s].at_ns = now;
        }
    }
    // (#31) the entries the buffer gave this frame: the check below measures them from the same "before" again
    bool from_buf[ACQ_ITEMS] = {0};
    if (acq.open && acq.n == 0 && !acq.early && gainbuf) {
        for (int i = 0; i < 8; i++) {
            if (!recent_gains[i].at_ns || now - recent_gains[i].at_ns > 1000000000ull || recent_gains[i].count <= 0)
                continue;
            if (!acq_allows_item(acq.w.flag, recent_gains[i].name)) continue;
            int k = 0;
            while (k < acq.n && strcmp(acq.items[k].name, recent_gains[i].name)) k++;
            if (k < acq.n && gaindedup) {  // (#31: the same item again, from another "before": add to its entry)
                acq.items[k].count += recent_gains[i].count;
                wb_append(acq.items[k].name, sizeof acq.items[k].name, recent_gains[i].name, sizeof recent_gains[i].name);
                from_buf[k] = true;
                LOG("[coop] share: %s x%d more just before the flag: counted\n", recent_gains[i].name, recent_gains[i].count);
            } else if (!drops_owns_gain(recent_gains[i].name, now) && !castle_item_own(recent_gains[i].name) &&
                       !sword_item_own(recent_gains[i].name) && acq.n < ACQ_ITEMS) {
                wb_name_set(acq.items[acq.n].name, sizeof acq.items[acq.n].name, recent_gains[i].name);
                wb_append(acq.items[acq.n].name, sizeof acq.items[acq.n].name, recent_gains[i].name, sizeof recent_gains[i].name);
                from_buf[acq.n] = gaindedup;
                acq.items[acq.n++].count = recent_gains[i].count;
                acq.last_item_ns = now;
                LOG("[coop] share: %s x%d came in just before the flag (kept 1 s): counted\n", recent_gains[i].name,
                    recent_gains[i].count);
            }
            recent_gains[i].at_ns = 0;
        }
    }
    bool preserve_orb = false;
    if (cn >= 0 && pouch_prev_n >= 0 && acq.open) {
        for (int i = 0; i < cn; i++) {
            int32_t before = 0;
            for (int j = 0; j < pouch_prev_n; j++)
                if (!strcmp(pouch_prev[j].name, cur[i].name)) before = pouch_prev[j].count;
            // (protocol 32: a shared dropped item we picked up is not an acquisition of ours to share again)
            if (cur[i].count <= before || !strncmp(cur[i].name, "Item_Cook_", 10) || drops_owns_gain(cur[i].name, now) ||
                castle_item_own(cur[i].name) || sword_item_own(cur[i].name))
                continue;
            if (!acq_allows_item(acq.w.flag, cur[i].name)) {
                if (!strcmp(cur[i].name, "Obj_DungeonClearSeal")) preserve_orb = true;
                continue;
            }
            int k = 0;
            while (k < acq.n && strcmp(acq.items[k].name, cur[i].name)) k++;
            if (k == acq.n) {
                if (acq.n == ACQ_ITEMS) continue;
                wb_name_set(acq.items[acq.n].name, sizeof acq.items[acq.n].name, cur[i].name);
                acq.items[acq.n++].count = 0;
            }
            wb_note_gain(acq.items[k].name, sizeof acq.items[k].name, &wb_cur, &wb_gate, !from_buf[k]);
            if (from_buf[k]) {  // (#31: the buffer's gain and this one are the same item: keep the larger)
                if (cur[i].count - before > acq.items[k].count) acq.items[k].count = cur[i].count - before;
            } else {
                acq.items[k].count += cur[i].count - before;
            }
            acq.last_item_ns = now;
        }
    }
    // (FOUNDRUPEES) the wallet, diffed like the pouch. A gain with no acquisition open is kept 2 s (a quest's pay can
    // come just before its Finish flag); the first look of an acquisition takes the gain since then (or since the
    // held "before"), later looks what came on top.
    int32_t wallet = -1;
    bool wallet_ok = foundrupees_on() && sinv_rupee_now(&wallet) && wallet >= 0;
    if (wallet_ok && rupee_prev >= 0) {
        if (!acq.open && wallet > rupee_prev) {
            if (!rupee_buf_ns || now - rupee_buf_ns > 2000000000ull) rupee_buf_base = rupee_prev;
            rupee_buf_ns = now;
        } else if (acq.open) {
            int32_t from = rupee_prev;
            if (!acq.rupee_seen && rupee_buf_ns && now - rupee_buf_ns <= 2000000000ull && rupee_buf_base >= 0 &&
                rupee_buf_base < from)
                from = rupee_buf_base;
            if (!acq.rupee_seen) rupee_buf_ns = 0;
            acq.rupee_seen = true;
            if (wallet > from && wallet - from <= 99999) {
                acq.rupees += wallet - from;
                acq.last_item_ns = now;
                LOG("[coop] share: %s: our wallet +%d (%d -> %d): shared with it\n", acq.w.flag, (int)(wallet - from),
                    (int)from, (int)wallet);
            }
        }
    }
    // A chest's item reaches the pouch during its opening scene, before the chest's flag turns on (seen twice: the
    // flag came with no item after it). So during a scene (and 2 s after it) the "before" snapshot stays the one from
    // before the scene: a flag turning on at the scene's end still gets the items the scene gave. The window also
    // stays open while a scene runs (at most 40 s) and closes 1 s after the scene or the last item.
    static uint64_t event_end_ns;
    if (framepace_in_event()) event_end_ns = now;
    bool scene_recent = now - event_end_ns < 2000000000ull;
    int32_t prev_orbs = -1;
    if (preserve_orb && pouch_prev_n >= 0) {
        prev_orbs = 0;
        for (int j = 0; j < pouch_prev_n; j++)
            if (!strcmp(pouch_prev[j].name, "Obj_DungeonClearSeal")) prev_orbs = pouch_prev[j].count;
    }
    if (cn >= 0 && (acq.open || !scene_recent || pouch_prev_n < 0)) {
        memcpy(pouch_prev, cur, sizeof *cur * (size_t)cn), pouch_prev_n = cn;
        wb_gate = wb_cur;
        if (preserve_orb && prev_orbs >= 0) {
            for (int j = 0; j < pouch_prev_n; j++)
                if (!strcmp(pouch_prev[j].name, "Obj_DungeonClearSeal")) pouch_prev[j].count = prev_orbs;
        }
    }
    if (!wallet_ok) rupee_prev = -1;
    else if (acq.open || !scene_recent || rupee_prev < 0 || wallet < rupee_prev) rupee_prev = wallet;  // (less: spent)
    {  // (SMALLKEY) our map's key count, diffed like the wallet (a chest's key comes in its opening scene)
        int32_t keys = -1;
        bool keys_ok = smallkey_get(c, &keys);
        if (keys_ok && keys_prev >= 0 && acq.open && keys > keys_prev && keys - keys_prev <= 9) {
            acq.keys += keys - keys_prev;
            acq.last_item_ns = now;
            LOG("[coop] share: %s: our small keys +%d (%d -> %d): shared with it\n", acq.w.flag, (int)(keys - keys_prev),
                (int)keys_prev, (int)keys);
        }
        if (!keys_ok) keys_prev = -1;
        else if (acq.open || !scene_recent || keys_prev < 0 || keys < keys_prev) keys_prev = keys;  // (less: used)
    }
    bool quiet = now - event_end_ns > ACQ_SETTLE_NS;
    // (2026-12-05, GitHub #40: ground weapons reached the partner seconds to a minute late) A placed item picked up
    // from the ground (a hashid, not a chest) brings its item in the same frame as its flag: send it 0.3 s after its
    // last item instead of waiting for a quiet second with no scene (the pick-up pop-up and menus count as scenes,
    // which held it up to the 40 s cap). SAVAGEWIND_COOP_FASTPICKUP=0: the old wait.
    static int fastpick_c = -1;
    bool placed_pick = acq.open && acq.w.hashid && !strstr(acq.w.flag, "_TBox_");
    if (acq.open && acq.early && acq.last_item_ns && now - acq.last_item_ns >= 200000000ull)
        acq_send();  // (our chest's item: at the pop-up, not after the scene)
    else if (placed_pick && acq.last_item_ns && now - acq.last_item_ns >= 300000000ull &&
             sw_on_c(FASTPICKUP, &fastpick_c))
        acq_send();
    else if (acq.open && quiet &&
        (now - acq.opened_ns > ACQ_WAIT_NS || (acq.last_item_ns && now - acq.last_item_ns > ACQ_SETTLE_NS)))
        acq_send();
    else if (acq.open && now - acq.opened_ns > 40000000000ull)
        acq_send();
}

static bool gate_alive(const struct Gate *g) {
    return in_guest(g->actor) && in_guest(g->unit) && LD32(g->unit + UNIT_ID) == g->unit_id &&
           LD64(g->unit + UNIT_ACTOR) == g->actor && LD8(g->actor + PROC_STATE) != 3;
}
static void gate_freeze(struct Gate *g, bool on) {
    uint8_t f = LD8(g->actor + ENEMY_FLAGS);
    ST8(g->actor + ENEMY_FLAGS, on ? (uint8_t)(f | ENEMY_SKIP_AI) : (uint8_t)(f & ~ENEMY_SKIP_AI));
    g->frozen = on;
}
static void gate_release_all(void) {
    for (int i = 0; i < gate_n; i++)
        if (gates[i].frozen && gate_alive(&gates[i])) gate_freeze(&gates[i], false);
    gate_n = 0;  // (a load or area change: the actors are gone or found again)
    shrine_boarded.hash = 0;
    shrine_follow_ns = 0;
    shrine_riding = false;
    shrine_ride_wait.on = false;
}

// (58) More than two players sharing the world (SAVAGEWIND_COOP_MULTIWORLD): a gate waits for every world player in
// the same region (same area, within GATE_REGION m horizontally of it); players elsewhere (another region, a shrine,
// loading) do not hold it. Returns -1 with two players (the caller keeps the partner rule), else 1 open / 0 closed.
#define GATE_REGION 500.0f
static uint32_t world_others(void) {  // world players other than the partner (0: two-player play)
    int part = coop_net_partner_id();
    return coop_net_world_players(5.0) & ~(part >= 0 ? 1u << part : 0u);
}
static int gate_multi_open(const float pos[3], uint32_t area) {
    if (!world_others()) return -1;
    uint32_t w = coop_net_world_players(5.0);
    for (int pid = 0; pid < 8; pid++) {
        if (!(w & (1u << pid))) continue;
        CoopState rs;
        double age = 99;
        coop_net_view(pid);
        bool ok = coop_net_get_remote(&rs, &age) && age < 5.0 && (rs.flags & COOP_FLAG_IN_WORLD) && rs.area == area;
        coop_net_view(-1);
        if (!ok) continue;
        float dx = rs.pos[0] - pos[0], dy = rs.pos[1] - pos[1], dz = rs.pos[2] - pos[2];
        if (dx * dx + dz * dz > GATE_REGION * GATE_REGION) continue;  // (another region)
        if (dx * dx + dy * dy + dz * dz >= GATE_RADIUS * GATE_RADIUS) return 0;
    }
    return 1;
}

const char *framepace_event_name(void);
static bool event_start(Cpu *c, uint64_t actor, const char *flow, const char *entry);
static bool shrine_share_close(const float a[3], const float b[3]) {
    float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2], radius = share_radius();
    return dx * dx + dy * dy + dz * dz < radius * radius;
}

// Demo008_0 sets Open_DungeonNNN. The live map links react to this same flag, opening the
// shutter and activating the travel point without starting a second pedestal cutscene.
static uint64_t door_sent_ns[140];  // (shrine_door_watch: when each door was last sent)
static struct { int d; uint64_t until_ns; } door_retry;  // (a door opened while we were not in the world yet)
static int shrine_door_tell(const CoopShrineDoor *door, uint32_t here, const float me[3]);
static void shrine_door_send(const char *flag, const float me[3]) {
    if (!shrine_door_on()) return;
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    session_flag_record(flag, 0, here);
    if (!local_in_world() || strcmp(area, "MainField")) {
        // (split-screen playtest 2026-11-26: the flag turns on as the door scene ends, while our Link is not "in the
        // world" for 3 s (the scene let it go): it was dropped here. Kept and sent again from shrine_door_watch.)
        int d = atoi(flag + 12);
        if (d >= 0 && d < 140 && door_retry.until_ns < plat_now_ns()) {
            door_retry.d = d, door_retry.until_ns = plat_now_ns() + 20000000000ull;
            LOG("[coop] shrine: %s opened here; sent once we are back in the world (in world %d, area %s)\n", flag,
                local_in_world(), area);
        }
        return;
    }
    door_retry.until_ns = 0;
    CoopShrineDoor door = {(uint32_t)atoi(flag + 12), {me[0], me[1], me[2]}};
    int dn = atoi(flag + 12);
    if (dn >= 0 && dn < 140) door_sent_ns[dn] = plat_now_ns();
    LOG("[coop] shrine: %s opened here, told %d nearby partners\n", flag, shrine_door_tell(&door, here, me));
}

// (0.1.1, split-screen playtest 2026-11-26: the partner's cutscene only played after the first one ended, instead
// of at the same time.) The flag turns on only as the pedestal scene ends, so the partner's scene came
// after ours. Now the start of our own pedestal scene (Demo008_*, in MainField, not one a partner's event started
// here) is sent at once as a door with no number (COOP_SHRINE_DOOR_SCENE): a nearby free partner presses its pedestal
// near our spot (shrine_door_scene) and both scenes run together. The send with the number at the scene's end stays
// (it does nothing where the partner's door is already open). SAVAGEWIND_COOP_DOORSTART=0: only the send at the end.
// NOT HANDLED: a partner whose own door at this shrine was open already gets the scene again (the number is not known
// at the start: the map data does not name the shrine at its pedestal).
static uint64_t door_scene_from_partner_ns;  // (when a partner's door started our pedestal scene)
static void shrine_door_scene_started(const char *flow) {
    static int on = -1;
    if (!shrine_door_on() || !sw_on_c(DOORSTART, &on) ||
        (strcmp(flow, "Demo008_0") && strcmp(flow, "Demo008_9"))) return;
    uint64_t now = plat_now_ns();
    if (door_scene_from_partner_ns && now - door_scene_from_partner_ns < 15000000000ull) return;  // (theirs, not ours)
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    float me[3];
    if (strcmp(area, "MainField") || !player_pos(me)) return;
    CoopShrineDoor door = {COOP_SHRINE_DOOR_SCENE, {me[0], me[1], me[2]}};
    LOG("[coop] shrine: our door scene %s started: told %d nearby partners\n", flow, shrine_door_tell(&door, here, me));
}

static int shrine_door_tell(const CoopShrineDoor *door_in, uint32_t here, const float me[3]) {
    CoopShrineDoor door = *door_in;
    uint32_t peers = coop_net_world_players(1.0);
    int sent = 0;
    for (int pid = 0; pid < COOP_MAX_PLAYERS; pid++) {
        if (!(peers & (1u << pid))) continue;
        CoopState rs;
        double age;
        coop_net_view(pid);
        bool close = coop_net_get_remote(&rs, &age) && age < 1.0 && (rs.flags & COOP_FLAG_IN_WORLD) &&
                     rs.area == here && shrine_share_close(me, rs.pos);
        coop_net_view(-1);
        if (close && coop_net_send_event_to(pid, COOP_EV_SHRINE_DOOR, &door, sizeof door)) sent++;
    }
    return sent;
}

// (0.1.1, split-screen playtest 2026-11-26, twice: whoever pressed the pedestal FIRST never told the partner - no
// "opened here" line, the flag watch in world_flags never saw its flag turn on; the second presser's did.) A watch of
// the shrine-door flags alone: the 140 Open_DungeonNNN flag objects, found once by name crc, each checked every 250 ms.
// A flag that turns on here (not one a partner's event set: applied[]) is sent by shrine_door_send unless world_flags
// sent it already. Every change is logged with where we are, to see why the other watch missed it.
static struct { uint64_t obj[140]; uint32_t crc[140]; uint8_t val[140]; bool mapped, seeded; uint64_t next_ns; } doorw;
static void shrine_door_watch(uint64_t now) {
    if (!shrine_door_on() || now < doorw.next_ns) return;
    doorw.next_ns = now + 250000000ull;
    if (door_retry.until_ns) {  // (a door opened during its scene: send it once we are back in the world, 20 s max)
        if (now > door_retry.until_ns) {
            LOG("[coop] shrine: Open_Dungeon%03d never sent: not back in the world within 20 s\n", door_retry.d);
            door_retry.until_ns = 0;
        } else if (local_in_world() && player_info_ptr()) {
            char flag[24];
            snprintf(flag, sizeof flag, "Open_Dungeon%03d", door_retry.d);
            door_retry.until_ns = 0;
            shrine_door_send(flag, (const float *)(uintptr_t)(player_info_ptr() + 0x88));
        }
    }
    uint64_t mgr = LD64(A_GDT_MGR), tp = in_guest(mgr) ? LD64(mgr + 0xc00) : 0;
    if (!in_guest(tp)) return;
    uint32_t count = LD32(tp + 0x08);
    uint64_t ptrs = LD64(tp + 0x10);
    if (!count || count > FLAG_MAX || !in_guest(ptrs)) return;
    if (!doorw.mapped) {
        uint32_t *crcs = doorw.crc;
        char n[24];
        memset(doorw.obj, 0, sizeof doorw.obj);
        doorw.seeded = false;
        for (int d = 0; d < 140; d++) snprintf(n, sizeof n, "Open_Dungeon%03d", d), crcs[d] = crc_of(n);
        for (uint32_t i = 0; i < count; i++) {
            uint64_t f = LD64(ptrs + 8ull * i);
            if (!in_guest(f)) continue;
            uint32_t crc = LD32(f + 0xc);
            for (int d = 0; d < 140; d++)
                if (crcs[d] == crc) doorw.obj[d] = f;
        }
        doorw.mapped = true;
    }
    bool seed = !doorw.seeded;
    doorw.seeded = true;
    for (int d = 0; d < 140; d++) {
        uint64_t f = doorw.obj[d];
        if (!in_guest(f)) continue;
        if (LD32(f + 0xc) != doorw.crc[d]) {  // (the flag store was made again: a save load) find them again
            doorw.mapped = false;
            return;
        }
        uint8_t v = LD8(f + 0xb) & 1;
        if (!seed && v && !doorw.val[d]) {
            char flag[24], area[96];
            snprintf(flag, sizeof flag, "Open_Dungeon%03d", d);
            uint32_t crc = crc_of(flag);
            bool ours = true;
            for (int k = 0; k < 64; k++)
                if (applied[k].crc == crc && now - applied[k].at_ns < 30000000000ull) ours = false;
            local_area(area, sizeof area);
            const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
            LOG("[coop] shrine: watch: %s turned on here (ours %d, in world %d, area %s, sent by the flag watch %d)\n",
                flag, ours, local_in_world(), area, now - door_sent_ns[d] < 30000000000ull);
            if (ours && player_info_ptr() && now - door_sent_ns[d] >= 30000000000ull) shrine_door_send(flag, me);
        }
        doorw.val[d] = v;
    }
}

// (0.1.1, playtest 2026-11-26: the door opened and the cutscene played, but not for the one who did not press
// the button) A nearby partner who is free (no message, menu or scene) gets the door scene too: we send our own
// shrine pedestal's "pressed" signal (the same call the tower follow uses, A_SET_OUT_SIGNAL), so the game starts the
// pedestal's EventTag (Demo008_0, or Demo008_9 at the SP pedestals: map data, 93 + 25 EventTags with 4 links to
// shutter, warp point, entrance and pedestal) with its own map arguments, and the scene sets the flag. Busy partner,
// no pedestal found within 12 m of where the opener stood, or SAVAGEWIND_COOP_DOORSCENE=0: only the flag, as before.
static bool shrine_door_scene_on(void) {
    static int on = -1;
    return sw_on_c(DOORSCENE, &on);
}
static bool shrine_pedestal_name(const char *n) { return !strncmp(n, "DgnObj_EntranceTerminal", 23); }
static bool goal_exit_name(const char *n) { return !strcmp(n, "DgnObj_GoalExit"); }
static struct { uint32_t dungeon; uint64_t at_ns; } door_check;  // (the scene did not start: set the flag)
static void shrine_door_check_frame(Cpu *c, uint64_t now) {
    if (!door_check.at_ns || now < door_check.at_ns || framepace_in_event() || local_paused()) return;
    char flag[24];
    snprintf(flag, sizeof flag, "Open_Dungeon%03u", door_check.dungeon);
    door_check.at_ns = 0;
    if (gdt_get_bool(flag) == 0 && gdt_set_bool(c, flag, true))
        LOG("[coop] shrine: the door scene did not set %s; set it\n", flag);
}
struct PedestalCtx { float at[3]; float best; uint64_t actor; };
static void shrine_pedestal_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)c, (void)name;
    struct PedestalCtx *x = ctx;
    float p[3], d = actor_dist(a, x->at, p);
    if (d < x->best) x->best = d, x->actor = a;
}
static bool shrine_door_scene(Cpu *c, const CoopShrineDoor *door, const float me[3]) {
    if (!shrine_door_scene_on() || local_paused() || framepace_in_event()) return false;
    if (door->dungeon <= COOP_SHRINE_MAX) {
        char flag[24];
        snprintf(flag, sizeof flag, "Open_Dungeon%03u", door->dungeon);
        if (gdt_get_bool(flag) == 1) return false;
    }
    struct PedestalCtx x = {{door->pos[0], door->pos[1], door->pos[2]}, 12.0f, 0};
    walk_actors(c, shrine_pedestal_name, shrine_pedestal_seen, &x);
    if (!x.actor) {
        LOG("[coop] shrine: no pedestal near the partner's spot; only the door flag\n");
        return false;
    }
    uint64_t prec = as_layer_rec(x.actor, 0, 0);
    const char *pas = prec ? as_layer_name(prec) : "";
    if (!strcmp(pas, "OnWait") || !strcmp(pas, "On") || !strcmp(pas, "OpenWait")) {
        LOG("[coop] shrine: pedestal already active (AS %s); skipping door scene\n", pas);
        return false;
    }
    Cpu saved = *c;
    c->x[0] = x.actor; c->x[1] = 0; c->x[2] = 1;
    guest_call(c, 0x70015335d8ull);  // A_SET_OUT_SIGNAL (pedestal BasicSig -> EventTag Demo008_0)
    *c = saved;
    door_scene_from_partner_ns = plat_now_ns();
    if (door->dungeon <= COOP_SHRINE_MAX)  // (no number: the scene sets the flag itself, and the partner's end send)
        door_check.dungeon = door->dungeon, door_check.at_ns = plat_now_ns() + 6000000000ull;
    LOG("[coop] shrine: pedestal %.1f m from the partner's spot signalled (we are %.1f m away)\n", x.best,
        sqrtf((me[0] - door->pos[0]) * (me[0] - door->pos[0]) + (me[2] - door->pos[2]) * (me[2] - door->pos[2])));
    return true;
}

static void shrine_door_ev(Cpu *c, const uint8_t *data, int len) {
    if (len != (int)sizeof(CoopShrineDoor) || !shrine_door_on() || !local_in_world()) return;
    CoopShrineDoor door;
    memcpy(&door, data, sizeof door);
    if (!coop_shrine_door_ok(&door)) return;
    char area[96];
    float me[3];
    local_area(area, sizeof area);
    if (strcmp(area, "MainField") || !player_pos(me) || !shrine_share_close(me, door.pos)) return;
    if (door.dungeon == COOP_SHRINE_DOOR_SCENE) {  // (the partner's pedestal scene just started: ours with it)
        if (shrine_door_scene(c, &door, me)) LOG("[coop] shrine: the partner's door scene started: ours too\n");
        return;
    }
    char flag[24];
    snprintf(flag, sizeof flag, "Open_Dungeon%03u", door.dungeon);
    if (gdt_get_bool(flag) != 0) return;
    applied[applied_next].crc = crc_of(flag), applied[applied_next].at_ns = plat_now_ns();
    applied_next = (applied_next + 1) % 64;
    if (shrine_door_scene(c, &door, me)) {
        session_flag_record(flag, 0, local_area(area, sizeof area));
        LOG("[coop] shrine: %s opening here with the door scene, for a nearby partner\n", flag);
        return;
    }
    if (!gdt_set_bool(c, flag, true)) return;
    session_flag_record(flag, 0, local_area(area, sizeof area));
    LOG("[coop] shrine: %s opened here for a nearby partner\n", flag);
}

static bool shrine_ride_on(void) {
    static int on = -1;
    return gate_on() && sw_on_c(RIDETOGETHER, &on);
}

// On the platform: within SHRINE_DECK_R of its centre, feet at deck height. (2026-11-21 review: the attention cylinder
// is 1.1 m, but the host rode from 1.5 m off centre, and two players side by side cannot both stand within 1.1 m;
// 1.8 m covers the blue disc's edge plus a little lag in the partner's position.)
#define SHRINE_DECK_R 1.8f
static bool shrine_on_deck(const struct Gate *g, const float pos[3]) {
    float dx = pos[0] - g->pos[0], dz = pos[2] - g->pos[2];
    return dx * dx + dz * dz <= SHRINE_DECK_R * SHRINE_DECK_R && fabsf(pos[1] - g->pos[1]) <= 1.0f;
}

static bool shrine_peer_on_deck(const struct Gate *g, uint32_t area) {
    CoopState rs;
    double age;
    return coop_net_get_remote(&rs, &age) && age < 0.5 && (rs.flags & COOP_FLAG_IN_WORLD) &&
           rs.area == area && shrine_on_deck(g, rs.pos);
}

static void shrine_ride_frame(uint32_t area, const float me[3], uint64_t now) {
    bool riding = !strcmp(framepace_event_name(), "Demo008_1");
    if (riding && !shrine_riding) {
        for (int i = 0; i < gate_n; i++) {
            struct Gate *g = &gates[i];
            if (!shrine_boarded.hash || g->hash != shrine_boarded.hash || now < shrine_follow_ns) continue;
            int sent = 0;
            uint32_t peers = coop_net_world_players(0.5);
            for (int pid = 0; pid < COOP_MAX_PLAYERS; pid++) {
                if (!(peers & (1u << pid))) continue;
                coop_net_view(pid);
                bool aboard = shrine_peer_on_deck(g, area);
                coop_net_view(-1);
                if (aboard && coop_net_send_event_to(pid, COOP_EV_SHRINE_RIDE, &shrine_boarded, sizeof shrine_boarded)) sent++;
            }
            LOG("[coop] shrine: native ride started at elevator %u, %d partners aboard\n", g->hash, sent);
            break;
        }
    } else if (!riding) {
        shrine_boarded.hash = 0;
        for (int i = 0; i < gate_n; i++) {
            struct Gate *g = &gates[i];
            if (!g->tower && g->hash && shrine_on_deck(g, me)) {
                shrine_boarded.hash = g->hash;
                memcpy(shrine_boarded.pos, me, sizeof shrine_boarded.pos);
            }
        }
    }
    shrine_riding = riding;
}

// (2026-11-21 review) A ride request that arrives while a message/scene holds our Link (seen: the guest closing a
// message box on the deck when the host pressed A) waits up to SHRINE_RIDE_WAIT_NS and starts once our Link is free,
// if we are still on that elevator. By then the partner is already riding down (not on the deck any more), so the
// late start checks only the position they sent.
#define SHRINE_RIDE_WAIT_NS 10000000000ull
static void shrine_ride_try(Cpu *c, const CoopShrineRide *r, bool late);
static void shrine_ride_ev(Cpu *c, const uint8_t *data, int len) {
    uint64_t now = plat_now_ns();
    if (len != (int)sizeof(CoopShrineRide) || now < shrine_follow_ns || !shrine_ride_on() || !local_in_world()) return;
    CoopShrineRide ride;
    memcpy(&ride, data, sizeof ride);
    if (!coop_shrine_ride_ok(&ride)) return;
    if (local_paused() || framepace_in_event()) {
        shrine_ride_wait.on = true, shrine_ride_wait.until_ns = now + SHRINE_RIDE_WAIT_NS, shrine_ride_wait.r = ride;
        LOG("[coop] shrine: partner rides elevator %u; waiting for our message/scene to end\n", ride.hash);
        return;
    }
    shrine_ride_try(c, &ride, false);
}
static void shrine_ride_wait_frame(Cpu *c, uint64_t now) {
    if (!shrine_ride_wait.on) return;
    if (now > shrine_ride_wait.until_ns) {
        shrine_ride_wait.on = false;
        LOG("[coop] shrine: not riding with the partner (our message/scene lasted too long)\n");
        return;
    }
    if (local_paused() || framepace_in_event() || !local_in_world()) return;
    shrine_ride_wait.on = false;
    shrine_ride_try(c, &shrine_ride_wait.r, true);
}
static void shrine_ride_try(Cpu *c, const CoopShrineRide *r, bool late) {
    uint64_t now = plat_now_ns();
    CoopShrineRide ride = *r;
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    float me[3];
    if (strcmp(area, "MainField") || !player_pos(me)) return;
    for (int i = 0; i < gate_n; i++) {
        struct Gate *g = &gates[i];
        if (g->tower || g->hash != ride.hash || !gate_alive(g) || !shrine_on_deck(g, me) ||
            !shrine_on_deck(g, ride.pos) || (!late && !shrine_peer_on_deck(g, here))) continue;
        // Match RequestEventFromMapUnit: use the local elevator as the event actor so its map references resolve.
        if (event_start(c, g->actor, "Demo008_1", "Demo008_1")) {
            shrine_follow_ns = now + 2000000000ull;
            LOG("[coop] shrine: started native ride with partner on elevator %u\n", g->hash);
        }
        return;
    }
}

// (OWNPLAYED, 2026-12-11, GitHub #111 "Extra", FairoxSama split screen: the player who had the pause menu open never
// got the map tutorial with Zelda's voice) Demo318_0 is each player's own scene (story_own), started by the game's
// SignalFlowchart, but its IsPlayed_Demo318_0 is in the far-shared quest flags (the old man's talks read it). The
// partner's arrived first (log: "IsPlayed_Demo318_0 (237 m away): flag set"), so our game took it as played. Now a
// partner's IsPlayed_<flow> of a scene that is each player's own is held: our own scene plays when we are free; if it
// has not after OWNPLAYED_WAIT_NS of free play (in the world, no menu, no event), the flag is set as before.
// SAVAGEWIND_COOP_OWNPLAYED=0: set at once, as before. NOT tested in a game (written while games could not run).
static bool story_own(const char *flow);
#define OWNPLAYED_MAX 8
#define OWNPLAYED_WAIT_NS 90000000000ull
static struct { char flag[40]; uint64_t free_ns, last_ns; } ownplayed[OWNPLAYED_MAX];
static bool ownplayed_hold(const char *flag) {
    static int on = -1;
    if (strncmp(flag, "IsPlayed_Demo", 13) || !sw_on_c(OWNPLAYED, &on) || !story_own(flag + 9)) return false;
    if (gdt_get_bool(flag) != 0) return false;  // (ours already, or not a flag here: the normal path)
    int free_i = -1;
    for (int i = 0; i < OWNPLAYED_MAX; i++) {
        if (!strcmp(ownplayed[i].flag, flag)) return true;  // (held already)
        if (!ownplayed[i].flag[0] && free_i < 0) free_i = i;
    }
    if (free_i < 0) return false;
    snprintf(ownplayed[free_i].flag, sizeof ownplayed[free_i].flag, "%s", flag);
    ownplayed[free_i].free_ns = ownplayed[free_i].last_ns = 0;
    LOG("[coop] share from the other player: %s held: that scene is each player's own, ours plays when we are free\n",
        flag);
    return true;
}
static void ownplayed_frame(Cpu *c, uint64_t now) {
    bool free_now = local_in_world() && !local_paused() && !framepace_in_event();
    for (int i = 0; i < OWNPLAYED_MAX; i++) {
        if (!ownplayed[i].flag[0]) continue;
        const char *flag = ownplayed[i].flag;
        if (gdt_get_bool(flag) == 1) {
            LOG("[coop] share from the other player: %s: our own scene played\n", flag);
            ownplayed[i].flag[0] = 0;
            continue;
        }
        if (!free_now) { ownplayed[i].last_ns = 0; continue; }
        if (ownplayed[i].last_ns) ownplayed[i].free_ns += now - ownplayed[i].last_ns;
        ownplayed[i].last_ns = now;
        if (ownplayed[i].free_ns < OWNPLAYED_WAIT_NS) continue;
        bool ok = gdt_set_bool(c, flag, true);
        session_flag_record(flag, 0, 0);
        applied[applied_next].crc = crc_of(flag), applied[applied_next].at_ns = now;
        applied_next = (applied_next + 1) % 64;
        LOG("[coop] share from the other player: %s: our scene did not start in %.0f s of free play: flag set%s\n", flag,
            OWNPLAYED_WAIT_NS / 1e9, ok ? "" : " (refused)");
        ownplayed[i].flag[0] = 0;
    }
}

static void tower_late_frame(Cpu *c) {
    if (!tower_late || !local_in_world()) return;
    for (int t = 1; t <= 15; t++) {
        char flag[16];
        if (!(tower_late & (1u << t))) continue;
        snprintf(flag, sizeof flag, "MapTower_%02d", t);
        if (gdt_get_bool(flag) == 1 || !shared_prog_on()) continue;
        gdt_set_bool(c, flag, true);
        session_flag_record(flag, 0, 0);
        applied[applied_next].crc = crc_of(flag), applied[applied_next].at_ns = plat_now_ns();
        applied_next = (applied_next + 1) % 64;
        LOG("[coop] share from the other player: %s (kept while we were loading) set\n", flag);
    }
    tower_late = 0;
}
// (TOWERTERM, GitHub #118 bug 6) A Sheikah Tower's pedestal keeps its own saved bool
// MainField_FldObj_DownloadTerminal_A_01_<HashId> (gamedata revival_bool_data, IsSave), turned on when it is pressed.
// MapTower_NN does not drive the pedestal (map data: terminal -> Demo004_0 -> SaveFlag MapTower_NN -> body, wing,
// travel point). TOWERSOLO gave a far partner only MapTower_NN, so their pedestal loaded as never pressed and the tower
// scene played again. So: MapTower_NN on here and its pedestal's flag off -> the flag on (also repairs saves from
// 0.6.2/0.6.3). Great Plateau (07, two pedestals): left out. SAVAGEWIND_COOP_TOWERTERM=0: off.
static const uint32_t tower_term_hash[16] = {
    [1] = 3650282708u,  [2] = 3703935795u,  [3] = 1285797230u,  [4] = 2275687969u,  [5] = 1943274718u,
    [6] = 2879079867u,  [8] = 2934598095u,  [9] = 2751434839u,  [10] = 219123603u,  [11] = 1669567698u,
    [12] = 1475180658u, [13] = 4138911080u, [14] = 4111125397u, [15] = 1620889332u};
// (QUESTTAKE, GitHub #118 bug 4: the partner kept Hestu's Maracas) A quest step that consumes a key item in its own
// flow (OldKorok_Help: Demo_IncreasePorchItem Obj_Maracas -1, then OldKorok_Help_Maracus on) reaches the partner as
// the flag alone: their copy of the item (shared from the camp chest) stayed. Now the item goes with the step (taken in
// sharedinv.inc quest_take_frame, when no menu is open). SAVAGEWIND_COOP_QUESTTAKE=0: off.
static const struct { const char *flag, *item; int32_t count; } quest_take_tab[] = {
    {"OldKorok_Help_Maracus", "Obj_Maracas", 1},
};
static struct { const char *item; int32_t count; } quest_take_q[4];
static int quest_take_n;
static void quest_take_note(const char *flag) {
    static int on = -1;
    if (!sw_on_c(QUESTTAKE, &on)) return;
    for (size_t i = 0; i < sizeof quest_take_tab / sizeof *quest_take_tab; i++) {
        if (strcmp(flag, quest_take_tab[i].flag) || quest_take_n >= 4) continue;
        if (shared_inv_on() && sharedinv_handles_name(quest_take_tab[i].item)) continue;  // (sharedinv sends the -1)
        quest_take_q[quest_take_n].item = quest_take_tab[i].item;
        quest_take_q[quest_take_n++].count = quest_take_tab[i].count;
    }
}
static void towerterm_frame(Cpu *c, uint64_t now) {
    static uint64_t last_ns;
    static int on = -1;
    if (!sw_on_c(TOWERTERM, &on) || !local_in_world() || now - last_ns < 2000000000ull) return;
    last_ns = now;
    for (int t = 1; t <= 15; t++) {
        if (!tower_term_hash[t]) continue;
        char tf[16], pf[64];
        snprintf(tf, sizeof tf, "MapTower_%02d", t);
        if (gdt_get_bool(tf) != 1) continue;
        snprintf(pf, sizeof pf, "MainField_FldObj_DownloadTerminal_A_01_%u", tower_term_hash[t]);
        if (gdt_get_bool(pf) != 0) continue;  // (on already, or unknown)
        bool ok = gdt_set_bool(c, pf, true);
        if (ok) {
            session_flag_record(pf, tower_term_hash[t], 0);  // (RELOADSYNC: kept over a reload)
            applied[applied_next].crc = crc_of(pf), applied[applied_next].at_ns = plat_now_ns();
            applied_next = (applied_next + 1) % 64;
        }
        LOG("[coop] towerterm: %s is on here, its pedestal %u was not: %s\n", tf, tower_term_hash[t],
            ok ? "set (it loads as already used)" : "could NOT be set");
    }
}
// (QUESTBUSY, GitHub #118 bug 3: Rensa's "Wild Horses" timer stayed on screen for good) A timed quest's minigame
// (HutagoHatago_Ch_001 HorseGet: Demo_MiniGameTime with its UI, under Common/DisableSaveAndWarp) is ended only by the
// game's own Failed / Finish StepStart flow: Demo_EventDisableMiniGameTime, NowPlaying off, EnableSaveAndWarp. A
// partner's shared Finish completed our quest with neither: the timer stayed, saving and warping stayed off. Now a
// partner's quest step arriving while saving is off here (SaveProhibition) is held, and set once it is back on
// (2 s calm, no event) or after 10 min. SAVAGEWIND_COOP_QUESTBUSY=0: set at once, as before.
#define QUESTBUSY_MAX 8
#define QUESTBUSY_MAX_NS 600000000000ull
static struct { char flag[64]; uint64_t at_ns, calm_ns; } questbusy[QUESTBUSY_MAX];
static bool questbusy_hold(const char *flag) {
    static int on = -1;
    if (!sw_on_c(QUESTBUSY, &on) || gdt_get_bool(flag) != 0 || gdt_get_bool("SaveProhibition") != 1)
        return false;
    int free_i = -1;
    for (int i = 0; i < QUESTBUSY_MAX; i++) {
        if (!strcmp(questbusy[i].flag, flag)) return true;  // (held already)
        if (!questbusy[i].flag[0] && free_i < 0) free_i = i;
    }
    if (free_i < 0) return false;
    snprintf(questbusy[free_i].flag, sizeof questbusy[free_i].flag, "%s", flag);
    questbusy[free_i].at_ns = plat_now_ns(), questbusy[free_i].calm_ns = 0;
    LOG("[coop] share from the other player: %s held: a timed challenge runs here (saving off): set when it ends "
        "(QUESTBUSY)\n", flag);
    return true;
}
static void questbusy_frame(Cpu *c, uint64_t now) {
    for (int i = 0; i < QUESTBUSY_MAX; i++) {
        char *flag = questbusy[i].flag;
        if (!flag[0]) continue;
        if (gdt_get_bool(flag) == 1) {
            LOG("[coop] share from the other player: %s: done here ourselves (QUESTBUSY)\n", flag);
            flag[0] = 0;
            continue;
        }
        bool busy = gdt_get_bool("SaveProhibition") == 1 || !local_in_world() || local_paused() || event_running();
        bool late = now - questbusy[i].at_ns > QUESTBUSY_MAX_NS;
        if (busy && !late) { questbusy[i].calm_ns = 0; continue; }
        if (!questbusy[i].calm_ns) { questbusy[i].calm_ns = now; continue; }
        if (now - questbusy[i].calm_ns < 2000000000ull && !late) continue;
        bool ok = gdt_set_bool(c, flag, true);
        session_flag_record(flag, 0, 0);
        applied[applied_next].crc = crc_of(flag), applied[applied_next].at_ns = now;
        applied_next = (applied_next + 1) % 64;
        if (ok) quest_take_note(flag);  // (QUESTTAKE)
        LOG("[coop] share from the other player: %s (held while our challenge ran) set%s\n", flag, ok ? "" : " (refused)");
        flag[0] = 0;
    }
}
static void gate_frame(Cpu *c, uint64_t now) {
    static uint64_t said_ns;
    tower_late_frame(c);
    towerterm_frame(c, now);
    ownplayed_frame(c, now);
    questbusy_frame(c, now);
    if (!gate_on()) return;
    CoopState rs = {0};
    double rage = 99;
    char area[96];
    bool peer = coop_net_get_remote(&rs, &rage) && rage < 5.0;  // (connected: else no gate, playing alone)
    uint32_t here_id = local_area(area, sizeof area);
    bool peer_here = peer && (rs.flags & COOP_FLAG_IN_WORLD) && rs.area == here_id;
    // Entrance rides and tower pedestals are in MainField. Shrine departures use leave_watch.
    bool overworld = !strcmp(area, "MainField");
    gate_pending_frame(c, now);
    shrine_ride_wait_frame(c, now);
    shrine_door_check_frame(c, now);
    shrine_door_watch(now);
    for (int i = 0; i < gate_n && overworld; i++) {
        struct Gate *g = &gates[i];
        if (!gate_alive(g)) { gates[i--] = gates[--gate_n]; continue; }
        if (!g->tower) continue;
        float dx = rs.pos[0] - g->pos[0], dy = rs.pos[1] - g->pos[1], dz = rs.pos[2] - g->pos[2];
        int multi = gate_multi_open(g->pos, here_id);  // (58: more than two players)
        bool open = tower_solo(g->pos) ? true : multi >= 0 ? multi : !peer ||
                                     (peer_here && dx * dx + dy * dy + dz * dz < GATE_RADIUS * GATE_RADIUS);
        // (never freeze it mid-ride: our own ride's event is running)
        if (!open && !g->frozen && !framepace_in_event()) {
            gate_freeze(g, true);
            LOG("[coop] gate: %s at %.0f %.0f %.0f closed (the other player is not near it)\n",
                "tower pedestal", g->pos[0], g->pos[1], g->pos[2]);
        } else if (open && g->frozen) {
            gate_freeze(g, false);
            LOG("[coop] gate: tower pedestal at %.0f %.0f %.0f open\n", g->pos[0], g->pos[1], g->pos[2]);
        }
        if (g->tower && !g->activated && (LD32(g->actor + 0x71c) & 1)) {
            g->activated = true;
            EvRide r = {{g->pos[0], g->pos[1], g->pos[2]}, "Demo004_0"};
            bool sent = coop_net_send_event(EV_GATE_RIDE, &r, sizeof r);
            LOG("[coop] gate: our tower pedestal at %.1f %.1f %.1f activated%s\n", g->pos[0], g->pos[1], g->pos[2],
                sent ? ", the other player is told" : "");
        }
        const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
        float mx = me[0] - g->pos[0], mz = me[2] - g->pos[2];
        if (g->frozen && mx * mx + mz * mz < 9.0f && now - said_ns > 10000000000ull) {
            said_ns = now;
            LOG("[coop] gate: waiting for the other player to come to the tower\n");
        }
    }
    float me[3];
    if (overworld && shrine_ride_on() && local_in_world() && player_pos(me)) shrine_ride_frame(here_id, me, now);
}

// Follow a nearby tower activation once our own scene is over.
static struct { bool on; uint64_t until_ns; EvRide r; } gate_pending;
static void gate_follow(Cpu *c, const EvRide *r);
static void gate_pending_frame(Cpu *c, uint64_t now) {
    if (!gate_pending.on) return;
    if (now > gate_pending.until_ns) {
        gate_pending.on = false, gate_pending.until_ns = 0;
        LOG("[coop] gate: not following the tower activation (a scene kept running or pedestal not loaded)\n");
        return;
    }
    if (framepace_in_event()) return;
    gate_pending.on = false;
    gate_follow(c, &gate_pending.r);
}

static void gate_follow(Cpu *c, const EvRide *r) {
    const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
    float dx = r->pos[0] - me[0], dy = r->pos[1] - me[1], dz = r->pos[2] - me[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
    char area[96];
    local_area(area, sizeof area);
    bool overworld = !strcmp(area, "MainField");
    // (TOWERSOLO: no longer locked until we are near, so one climbing up further down is not pulled into the scene)
    if (!local_in_world() || !overworld || d > GATE_RADIUS + (tower_solo(r->pos) ? 0.0f : 15.0f)) {
        gate_pending.until_ns = 0;
        LOG("[coop] gate: the other player started a tower %.0f m away; not following%s\n",
            d, overworld ? "" : " (we are not in the overworld)");
        return;
    }
    {
        const char *ev = framepace_event_name();
        char my_as[32] = "";
        uint64_t pa = LD64(player_info_ptr() + 0x60);
        if (pa) player_as_name(c, pa, my_as, sizeof my_as);
        if (!strcmp(ev, "Demo004_0") || !strcmp(ev, "Demo164_0") || !strncmp(my_as, "Demo004_", 8)) {
            gate_pending.until_ns = 0;
            LOG("[coop] gate: tower cutscene already running here (%s)\n", ev[0] ? ev : my_as);
            return;
        }
    }
    if (framepace_in_event()) {
        if (!gate_pending.until_ns) {
            gate_pending.until_ns = plat_now_ns() + 15000000000ull;
            LOG("[coop] gate: the other player started a tower; following when the scene here ends\n");
        }
        gate_pending.on = true, gate_pending.r = *r;
        return;
    }
    {
        struct Gate *g = NULL;
        for (int i = 0; i < gate_n; i++) {
            float ex = gates[i].pos[0] - r->pos[0], ez = gates[i].pos[2] - r->pos[2];
            if (gates[i].actor && gates[i].tower && ex * ex + ez * ez < 25.0f && gate_alive(&gates[i])) g = &gates[i];
        }
        if (!g) {
            struct NamedCtx x = {"MainField", plat_now_ns(), {me[0], me[1], me[2]}};
            walk_actors(c, gate_tower_name, named_seen, &x);
            for (int i = 0; i < gate_n; i++) {
                float ex = gates[i].pos[0] - r->pos[0], ez = gates[i].pos[2] - r->pos[2];
                if (gates[i].actor && gates[i].tower && ex * ex + ez * ez < 25.0f && gate_alive(&gates[i])) g = &gates[i];
            }
        }
        if (!g) {
            uint64_t now = plat_now_ns();
            if (!gate_pending.until_ns || now > gate_pending.until_ns) gate_pending.until_ns = now + 15000000000ull;
            gate_pending.on = true, gate_pending.r = *r;
            return;
        }
        gate_pending.until_ns = 0;
        if (g->frozen) gate_freeze(g, false);
        g->activated = true;
        Cpu saved = *c;
        c->x[0] = g->actor; c->x[1] = 0; c->x[2] = 1;
        guest_call(c, 0x70015335d8ull);  // A_SET_OUT_SIGNAL (BasicSig -> LinkTagAnd -> EventTag Demo004_0)
        *c = saved;
        LOG("[coop] gate: activating tower pedestal at %.1f %.1f %.1f with the other player\n", g->pos[0], g->pos[1],
            g->pos[2]);
    }
}

static void gate_follow_ev(Cpu *c, const uint8_t *data, int len) {
    if (len != (int)sizeof(EvRide) || !gate_on()) return;
    EvRide r;
    memcpy(&r, data, sizeof r);
    if (memcmp(r.event, "Demo004_0", sizeof "Demo004_0")) return;
    for (int i = 0; i < 3; i++) if (!isfinite(r.pos[i]) || fabsf(r.pos[i]) > 100000) return;
    gate_follow(c, &r);
}

// ---- leaving a shrine together (2026-11-08). When our player leaves a shrine (any way: the exit
// elevator, the warp after the monk, fast travel) while the other player is still in it, they are told; there,
// their Link is put onto that shrine's exit elevator and pressing A rides it up.
// SAVAGEWIND_COOP_GATE=0 turns it off too.
typedef struct EvLeave { uint32_t area; char name[64]; } EvLeave;
static struct { bool on; uint64_t until_ns; EvLeave l; } leave_pending;
static void leave_watch(void) {  // (every frame, also while loading: the area name changes when the load starts)
    static uint32_t was;
    static char was_name[96];
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    if (here == was) return;
    // (2026-11-12: a Divine Beast too - MainFieldDungeon/Remains*)
    bool beast = beast_on() && !strncmp(was_name, "MainFieldDungeon/Remains", 24);
    if (was && (!strncmp(was_name, "CDungeon", 8) || beast) && gate_on()) {
        CoopState rs;
        double age = 99;
        bool peer_inside = coop_net_get_remote(&rs, &age) && age < 5.0 && rs.area == was;
        uint32_t others = world_others();  // (58: or any other world player still in it)
        for (int pid = 0; pid < 8 && !peer_inside; pid++) {
            if (!(others & (1u << pid))) continue;
            coop_net_view(pid);
            peer_inside = coop_net_get_remote(&rs, &age) && age < 5.0 && rs.area == was;
            coop_net_view(-1);
        }
        if (peer_inside) {
            EvLeave l = {was, ""};
            snprintf(l.name, sizeof l.name, "%s", was_name);
            bool sent = coop_net_send_event(EV_GATE_LEAVE, &l, sizeof l);
            LOG("[coop] gate: we left %s, the other player is still in it%s\n", was_name,
                sent ? ": told to come along" : " (NOT sent)");
        }
    }
    was = here;
    snprintf(was_name, sizeof was_name, "%s", area);
}
static bool monk_share_on(void);  // (coop/story.inc)
struct FindGate { uint64_t a; };
static void find_gate(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)c, (void)name;
    struct FindGate *f = ctx;
    if (!f->a) f->a = a;
}
static bool leave_fighting(Cpu *c, uint64_t now) {
    if (armor_boss_fight()) return true;  // (a Divine Beast's boss)
    float me[3] = {0}, p[3];
    uint64_t pi = player_info_ptr();
    if (pi) memcpy(me, (const void *)(uintptr_t)(pi + 0x88), 12);
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        if (!e->actor || e->last <= 0 || e->animal || !e->tgt_battle_ns || now - e->tgt_battle_ns > FIGHT_NS) continue;
        if (actor_dist(e->actor, me, p) < 60.0f) return true;
    }
    (void)c;
    return false;
}
static void leave_follow(Cpu *c) {
    if (!leave_pending.on) return;
    uint64_t now = plat_now_ns();
    if (now > leave_pending.until_ns) {
        leave_pending.on = false;
        LOG("[coop] gate: not following the other player out (a scene kept running here)\n");
        return;
    }
    if (!local_in_world() || framepace_in_event()) return;
    leave_pending.on = false;
    char area[96];
    if (local_area(area, sizeof area) != leave_pending.l.area) {
        LOG("[coop] gate: the other player left %s; we are not in it\n", leave_pending.l.name);
        return;
    }
    // (LEAVEFIGHT, Salon 2026-12-27, two-game test) in the middle of a fight we stay: a player who left Vah Ruta during
    // the boss fight took the other one out of the arena, to the entrance. SAVAGEWIND_COOP_LEAVEFIGHT=0: off.
    static int lf = -1;
    if (sw_on_c(LEAVEFIGHT, &lf) && leave_fighting(c, now)) {
        LOG("[coop] gate: the other player left %s: we are in a fight, we stay\n", area);
        return;
    }
    // A Divine Beast (2026-11-12): no elevator; Link goes to the spot where the beast is entered, next to its
    // entrance terminal, whose A asks to leave (the game's own leave scene, Demo005).
    if (!strncmp(area, "MainFieldDungeon/Remains", 24)) {
        static const struct { const char *n; float p[3]; } entr[] = {
            {"Water", {48.0f, 6.3f, 3.0f}}, {"Fire", {0.0f, 16.8f, 69.5f}},
            {"Wind", {0.0f, 3.4f, -77.7f}}, {"Electric", {0.0f, 71.9f, 0.0f}},
        };
        for (size_t i = 0; i < sizeof entr / sizeof entr[0]; i++) {
            if (strcmp(area + 24, entr[i].n)) continue;
            uint64_t pa = control_cell_addr(&control_cell_player_pos);
            bool ok = pa && control_mem_poke(pa, entr[i].p, sizeof entr[i].p);
            LOG("[coop] gate: the other player left %s: to its entrance at %.1f %.1f %.1f (A at the terminal "
                "leaves)%s\n", area, entr[i].p[0], entr[i].p[1], entr[i].p[2], ok ? "" : " (could not move Link)");
            return;
        }
        LOG("[coop] gate: the other player left %s (no entrance spot known)\n", area);
        return;
    }
    // (0.1.1, playtest 2026-11-26: after the partner's monk scene the waiting player got teleported back to the
    // beginning of the shrine and could not get out) A shrine that is cleared here: no ride down to the entrance. The
    // game's own exit platform at the monk (DgnObj_GoalExit) asks "leave?" by itself when Link stands on it (the
    // shared monk scene already puts Link there): we only move Link onto it when it is elsewhere. Starting its scene
    // ourselves (Demo033_1 / GoalExit) went wrong both ways: on our Link it crashed the next load (test_monk run 4,
    // read at 0x1f0); on the platform it never ended and held Link (split-screen playtest, same day).
    if (!strncmp(area, "CDungeon/Dungeon", 16) && monk_share_on()) {
        char clear[48];
        snprintf(clear, sizeof clear, "Clear_%s", area + 9);
        float me[3] = {0};
        uint64_t pi = player_info_ptr();
        if (pi) memcpy(me, (const void *)(uintptr_t)(pi + 0x88), 12);
        struct PedestalCtx x = {{me[0], me[1], me[2]}, 1e9f, 0};
        if (gdt_get_bool(clear) == 1) {
            walk_actors(c, goal_exit_name, shrine_pedestal_seen, &x);
            if (!x.actor) {
                LOG("[coop] gate: the other player left %s (cleared here): its exit platform is not loaded; stay\n", area);
                return;
            }
            if (x.best < 3.0f) {
                LOG("[coop] gate: the other player left %s (cleared here): we are on the exit platform (%.1f m)\n", area,
                    x.best);
                return;
            }
            float p[3], to[3];
            actor_dist(x.actor, me, p);
            to[0] = p[0], to[1] = p[1] + 0.5f, to[2] = p[2];
            uint64_t pa = control_cell_addr(&control_cell_player_pos);
            bool ok = pa && control_mem_poke(pa, to, sizeof to);
            LOG("[coop] gate: the other player left %s (cleared here): onto the exit platform at %.1f %.1f %.1f%s\n", area,
                to[0], to[1], to[2], ok ? "" : " (could not move Link)");
            return;
        }
    }
    struct FindGate f = {0};
    walk_actors(c, gate_actor_name, find_gate, &f);
    if (!f.a) {
        LOG("[coop] gate: the other player left %s, but its elevator is not loaded here\n", area);
        return;
    }
    float p[3], me[3] = {0, 0, 0};
    actor_dist(f.a, me, p);
    float to[3] = {p[0], p[1] + 1.5f, p[2]};
    uint64_t pa = control_cell_addr(&control_cell_player_pos);
    bool ok = pa && control_mem_poke(pa, to, sizeof to);
    LOG("[coop] gate: the other player left %s: onto its elevator at %.1f %.1f %.1f (A rides up)%s\n", area, to[0],
        to[1], to[2], ok ? "" : " (could not move Link)");
}
static void leave_ev(const uint8_t *data, int len) {
    if (len != (int)sizeof(EvLeave) || !gate_on()) return;
    memcpy(&leave_pending.l, data, sizeof leave_pending.l);
    leave_pending.l.name[sizeof leave_pending.l.name - 1] = 0;
    leave_pending.on = true, leave_pending.until_ns = plat_now_ns() + 30000000000ull;
}

static bool revive_ground_anim(int anim) {  // (standing, walking, fighting: on the ground)
    return anim >= 0 && (anim <= COOP_ANIM_DASH || coop_anim_is_cut(anim) || anim == COOP_ANIM_SQUAT_WAIT ||
           anim == COOP_ANIM_SQUAT_MOVE || anim == COOP_ANIM_GUARD || anim == COOP_ANIM_BOW ||
           anim == COOP_ANIM_GUARD_JUST || anim == COOP_ANIM_BOW_SHOOT || anim == COOP_ANIM_LAND ||
           // (2026-12-02) standing idles added after this list was written: idle fidgets, shivering / fanning in
           // cold or hot places, the lock-on stance, low-hearts stance, turning on the spot. Without them "teleport
           // to partner" said "busy" while Link stood shivering, and the respawn spot / partner checks skipped them.
           (anim >= COOP_ANIM_IDLE_SLEEPY && anim <= COOP_ANIM_HURT_WAIT) || anim == COOP_ANIM_TURN ||
           anim == COOP_ANIM_TURN_LOCKON);
}
static bool revive_ground(const CoopState *rs) { return revive_ground_anim(rs->anim); }

static void reloadsync_apply(Cpu *c, uint64_t now) {
    if (!reloadsync_on()) return;
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    int restored = 0, locked = 0, removed = 0;
    for (int i = 0; i < session_world_flag_n; i++) {
        const char *flag = session_world_flags[i].flag;
        if (gdt_get_bool(flag) != 0) continue;
        if (!gdt_set_bool(c, flag, true)) continue;
        restored++;
        applied[applied_next].crc = session_world_flags[i].crc, applied[applied_next].at_ns = now;
        applied_next = (applied_next + 1) % 64;
        uint32_t hid = session_world_flags[i].hashid;
        if (hid && (!session_world_flags[i].area || session_world_flags[i].area == here)) {
            struct HashHit hit = {hid, 0};
            walk_actors(c, share_actor_name, find_hashid, &hit);
            if (hit.a) {
                if (strstr(flag, "_TBox_")) {
                    if (!chest_early_was(hit.a)) chest_lid_open(c, hit.a);
                    locked++;
                } else if (despawn_now(c, hit.a, ACTOR_DELETE_REASON)) {
                    removed++;
                }
            }
        }
    }
    if (restored > 0) {
        flag_n = 0;  // re-baseline world_flags so restored flags are never re-broadcast
        LOG("[coop] reloadsync: restored %d of %d session flags after reload (%d chests locked, %d items removed)\n",
            restored, session_world_flag_n, locked, removed);
    }
    int32_t kn = 0;
    if (session_korok_max > 0 && gdt_get_s32("HiddenKorok_Number", &kn) && kn >= 0 && kn < session_korok_max) {
        bool ok = gdt_set_s32(c, "HiddenKorok_Number", session_korok_max);
        LOG("[coop] reloadsync: restored HiddenKorok_Number %d -> %d%s\n", kn, session_korok_max, ok ? "" : " (set refused)");
    }
    if (session_beast_loc) {  // (#114: keep Divine Beast map markers across death reloads)
        static const char *const bn[4] = {"Water", "Fire", "Wind", "Electric"};
        for (int b = 0; b < 4; b++) {
            if (!(session_beast_loc & (1u << b))) continue;
            char bf[32];
            snprintf(bf, sizeof bf, "Location_Remains%s", bn[b]);
            int32_t bv = 0;
            if (gdt_get_s32(bf, &bv) && bv <= 0) {
                bool ok = gdt_set_s32(c, bf, 1);
                LOG("[coop] reloadsync: restored %s 0 -> 1%s\n", bf, ok ? "" : " (set refused)");
            }
        }
    }
}

static bool looks_world_ray(Cpu *c, const float from[3], const float to[3], float hit_pos[3]);
static bool revive_safe_on(void) {
    static int on = -1;
    return sw_on_c(SAFE_RESPAWN, &on);
}
static bool revive_floor_at(Cpu *c, const float ref[3], float out[3]) {
    float dfrom[3] = {ref[0], ref[1] + 2.0f, ref[2]}, dto[3] = {ref[0], ref[1] - 2.0f, ref[2]};
    float hp[3] = {0, 0, 0};
    if (!looks_world_ray(c, dfrom, dto, hp) || fabsf(hp[1] - ref[1]) > 1.5f) return false;
    float ufrom[3] = {ref[0], hp[1] + 0.35f, ref[2]}, uto[3] = {ref[0], hp[1] + 2.0f, ref[2]}, uhp[3] = {0, 0, 0};
    if (looks_world_ray(c, ufrom, uto, uhp)) return false;
    out[0] = ref[0], out[1] = hp[1] + 0.35f, out[2] = ref[2];
    return true;
}
static bool revive_pick_safe_spot(Cpu *c, const float ref[3], float yaw_deg, float out[3]) {
    float yaw = yaw_deg * 3.14159265f / 180.0f;
    // Order: behind, left, right, behind-left, behind-right, front-left, front-right, front
    static const float offs[8] = {
        3.14159265f, -1.57079633f, 1.57079633f, -2.35619449f,
        2.35619449f, -0.78539816f, 0.78539816f, 0.0f,
    };
    const float r = 1.3f;
    float eye[3] = {ref[0], ref[1] + 1.0f, ref[2]};
    for (int i = 0; i < 8; i++) {
        float a = yaw + offs[i];
        float cx = ref[0] + r * sinf(a), cz = ref[2] + r * cosf(a);
        float hto[3] = {cx, ref[1] + 1.0f, cz};
        float hp[3] = {0, 0, 0};
        if (looks_world_ray(c, eye, hto, hp)) continue;
        float dfrom[3] = {cx, ref[1] + 2.5f, cz}, dto[3] = {cx, ref[1] - 2.0f, cz};
        if (!looks_world_ray(c, dfrom, dto, hp)) continue;
        if (fabsf(hp[1] - ref[1]) > 1.5f) continue;
        float ufrom[3] = {cx, hp[1] + 0.35f, cz}, uto[3] = {cx, hp[1] + 2.0f, cz}, uhp[3] = {0, 0, 0};
        if (looks_world_ray(c, ufrom, uto, uhp)) continue;
        out[0] = cx, out[1] = hp[1] + 0.35f, out[2] = cz;
        return true;
    }
    // (PR #48, issue #25) else straight down at the spot itself; still nothing: the old fallback (callers decide)
    if (revive_floor_at(c, ref, out)) return true;
    out[0] = ref[0], out[1] = ref[1] + 0.35f, out[2] = ref[2];
    return false;
}

// The death rule's second half (see revive_died): once back in the world after a death, restore rolled-back session
// world flags (RELOADSYNC) and put Link at the host-chosen respawn spot (0 partner, 1 death location, 2 last save).
static bool tp_in_trial(void);
static bool tp_stage_start(Cpu *c, uint64_t now, int pid, const CoopState *rs);
static bool revive_move(const float to[3], float d) {  // (Salon, 2026-12-23: a long way needs the held jump: the ground there is not loaded)
    if (d >= 300.0f) return control_tp_request(to[0], to[1], to[2]);
    uint64_t pa = control_cell_addr(&control_cell_player_pos);
    return pa && control_mem_poke(pa, to, sizeof(float) * 3);
}
static float last_safe_pos[3];
static uint32_t last_safe_area;
static bool last_safe_valid;
static void revive_frame(Cpu *c, uint64_t now) {
    uint64_t pi = player_info_ptr(), pa_act = pi ? LD64(pi + 0x60) : 0;
    bool alive_ready = downed_is_alive() && local_in_world() && !framepace_in_event() && !spawn_hold() &&
                       in_guest(pa_act) && (int)LD32(pa_act + 0x848) > 0;
    // Track last safe grounded spot for COOP_RESPAWN_DEATH (1), before death/reload happens.
    if (!revive.pending && alive_ready && revive_ground_anim(local_anim_now) && fabsf(last_local.vertical) < 1.5f) {
        char sarea[96];
        memcpy(last_safe_pos, (const void *)(uintptr_t)(pi + 0x88), 12);
        last_safe_area = local_area(sarea, sizeof sarea);
        last_safe_valid = true;
    }
    if (!revive.pending) return;
    if (!alive_ready) return;  // (wait until post-Game-Over reload finishes with life > 0 and DN_ALIVE)
    static bool reloadsync_done;
    if (!revive.since_ns) {
        revive.since_ns = now;
        reloadsync_done = false;
    }
    if (!reloadsync_done && !coop_save_busy()) {  // (all in one go: a poll of the flags follows it)
        reloadsync_done = true;
        reloadsync_apply(c, now);
    }
    if (!revive_on()) { revive.pending = false; return; }
    int rmode = respawn_mode();
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    bool in_shrine = !strncmp(area, "CDungeon/", 9);
    if (in_shrine && now > revive.since_ns && now - revive.since_ns < 400000000ull)
        return;  // (issue #25: let shrine floor/platform collision settle after reload before raycasting/poking)
    if (tp_in_trial()) {  // (the lost island holds our gear: leaving it by a jump would leave Link with nothing)
        revive.pending = false;
        LOG("[coop] revive: staying here (the lost island's trial holds our gear)\n");
        return;
    }
    if (rmode == COOP_RESPAWN_SAVE) {
        revive.pending = false;
        LOG("[coop] revive: staying at last save point (host respawn mode 2)\n");
        return;
    }
    if (rmode == COOP_RESPAWN_DEATH) {
        revive.pending = false;
        if (last_safe_valid && last_safe_area == here) {
            const float *me = (const float *)(uintptr_t)(pi + 0x88);
            float dx = last_safe_pos[0] - me[0], dy = last_safe_pos[1] - me[1], dz = last_safe_pos[2] - me[2];
            float d = sqrtf(dx * dx + dy * dy + dz * dz);
            float to[3] = {last_safe_pos[0], last_safe_pos[1] + 0.5f, last_safe_pos[2]};
            // (PR #48, issue #25; only in shrines: a far overworld death spot has no collision loaded to test)
            if (in_shrine && revive_safe_on() && !revive_floor_at(c, last_safe_pos, to) && !revive_pick_safe_spot(c, last_safe_pos, 0.0f, to)) {
                LOG("[coop] revive: staying at save point (no solid ground at death location %.1f %.1f %.1f)\n",
                    last_safe_pos[0], last_safe_pos[1], last_safe_pos[2]);
                return;
            }
            uint64_t pa = control_cell_addr(&control_cell_player_pos);
            bool ok = pa && control_mem_poke(pa, to, sizeof to);
            LOG("[coop] revive: back at death location (%.0f m from the save point) at %.1f %.1f %.1f%s (we were at %.0f %.0f %.0f)\n",
                d, to[0], to[1], to[2], ok ? "" : " (could not move Link)", me[0], me[1], me[2]);
        } else {
            LOG("[coop] revive: staying at save point (no safe death location in this area)\n");
        }
        return;
    }
    CoopState rs;
    double age = 99;
    // (58) more than two players: next to the nearest one alive and on the ground in our area (else the partner,
    // with the reasons below)
    int pick = -1;
    uint32_t others = world_others();
    if (others) {
        const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
        uint32_t w = coop_net_world_players(2.0);
        float bd = 1e30f;
        for (int pid = 0; pid < 8; pid++) {
            if (!(w & (1u << pid))) continue;
            coop_net_view(pid);
            bool ok = coop_net_get_remote(&rs, &age) && age < 2.0 && (rs.flags & COOP_FLAG_IN_WORLD) &&
                      rs.area == here && revive_ground(&rs);
            coop_net_view(-1);
            float dx = rs.pos[0] - me[0], dy = rs.pos[1] - me[1], dz = rs.pos[2] - me[2], d2 = dx * dx + dy * dy + dz * dz;
            if (ok && d2 < bd) bd = d2, pick = pid;
        }
    }
    if (pick >= 0) coop_net_view(pick);
    bool have = coop_net_get_remote(&rs, &age) && age < 2.0;
    coop_net_view(-1);
    const char *why = NULL;
    if (!have) why = "no other player";
    else if (!(rs.flags & COOP_FLAG_IN_WORLD)) why = "the other player is not in the world (loading or dead too)";
    else if (rs.area != here) why = "the other player is in another area";
    else if (!revive_ground(&rs)) why = "the other player is not on the ground";
    // (Salon, 2026-12-24, REVIVESTAGE) They are in a shrine or a Divine Beast and we came back outside (or the other way
    // round): go in there the way the "join" button does, then the rules above put us next to them. Tried once.
    static uint64_t stage_for;
    static int stage_c = -1;
    if (why && have && (rs.flags & COOP_FLAG_IN_WORLD) && rs.area != here && stage_for != revive.died_ns &&
        now > revive.since_ns && now - revive.since_ns > 2500000000ull && sw_on_c(REVIVESTAGE, &stage_c)) {
        stage_for = revive.died_ns;
        if (tp_stage_start(c, now, pick >= 0 ? pick : coop_net_partner_id(), &rs)) {
            LOG("[coop] revive: the other player is in another place: going there\n");
            revive.since_ns = now + 30000000000ull;  // (time for the loading, then the usual 30 s)
            return;
        }
    }
    if (why) {
        if (now > revive.since_ns && now - revive.since_ns > 30000000000ull) {
            revive.pending = false;
            LOG("[coop] revive: staying here (%s)\n", why);
        }
        return;
    }
    revive.pending = false;
    const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
    float dx = rs.pos[0] - me[0], dy = rs.pos[1] - me[1], dz = rs.pos[2] - me[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
    if (d <= REVIVE_MIN_M) {
        LOG("[coop] revive: the other player is %.0f m away; staying here\n", d);
        return;
    }
    float to[3];
    bool safe_used = revive_safe_on();
    bool clear = false;
    if (safe_used) {
        clear = revive_pick_safe_spot(c, rs.pos, rs.yaw, to);
        if (!clear && in_shrine) {
            LOG("[coop] revive: staying at save point (no solid ground around partner at %.1f %.1f %.1f)\n",
                rs.pos[0], rs.pos[1], rs.pos[2]);
            return;
        }
    } else {
        float yaw = rs.yaw * 3.14159265f / 180.0f;
        to[0] = rs.pos[0] - 1.5f * sinf(yaw);
        to[1] = rs.pos[1] + 1.0f;
        to[2] = rs.pos[2] - 1.5f * cosf(yaw);
    }
    bool ok = revive_move(to, d);
    LOG("[coop] revive: back next to the other player (%.0f m from the save point) at %.1f %.1f %.1f%s (%s, player %d; we were at %.0f %.0f %.0f)\n",
        d, to[0], to[1], to[2], ok ? "" : " (could not move Link)",
        !safe_used ? "legacy" : clear ? "safe-offset" : "safe-fallback",
        pick >= 0 ? pick : coop_net_partner_id(), me[0], me[1], me[2]);
}

// `coop bodies <actor>` (dev, RE): every rigid body (vtable RIGID_BODY_VT) reachable from the actor through at most
// three pointers found in the first 0x1000 bytes of each object, with its position, to the log. (Read-only.)
static void bodies_walk(uint64_t obj, int depth, uint32_t *path, uint64_t actor, int *found) {
    if (*found >= 24) return;
    for (uint32_t off = 0; off < 0x1000; off += 8) {
        uint64_t p = LD64(obj + off);
        if (!in_guest(p) || (p & 7)) continue;
        path[depth] = off;
        if (LD64(p) == RIGID_BODY_VT) {
            const float *bp = (const float *)(uintptr_t)(p + 0x1a0);
            const float *m = (const float *)(uintptr_t)(actor + ACTOR_MTX);
            char s[64] = "";
            for (int k = 0; k <= depth; k++) snprintf(s + strlen(s), sizeof s - strlen(s), "+0x%x%s", path[k], k < depth ? " ->" : "");
            LOG("[coop] bodies %llx: %s = %llx at %.2f %.2f %.2f (actor at %.2f %.2f %.2f)\n", (unsigned long long)actor, s,
                (unsigned long long)p, bp[0], bp[1], bp[2], m[3], m[7], m[11]);
            if (++*found >= 24) return;
            continue;
        }
        if (depth < 2 && in_guest(p + 0x1000)) bodies_walk(p, depth + 1, path, actor, found);
    }
}
// `coop aiobj <actor> [f32 value]` (dev, RE): objects reachable from the actor (2 pointers deep, first 0x1000 bytes)
// that point back to it at +8 (AI actions/roots do), with their vtable; "*" when one of their first 0x100 bytes
// is a pointer to a float equal to the value (an AI parameter, e.g. the pinwheel's SwRadTh 0.2618).
static void aiobj_walk(uint64_t obj, int depth, uint64_t actor, float want, int *found) {
    for (uint32_t off = 0; off < 0x1000 && *found < 40; off += 8) {
        uint64_t p = LD64(obj + off);
        if (!in_guest(p) || (p & 7) || !in_guest(p + 0x100)) continue;
        uint64_t vt = LD64(p);
        if (LD64(p + 8) == actor && vt >= 0x7000000000ull && vt < 0x7003000000ull) {
            bool has = false;
            for (uint32_t k = 0; k < 0x100 && !has; k += 8) {
                uint64_t q = LD64(p + k);
                if (in_guest(q) && !(q & 3)) {
                    float f;
                    memcpy(&f, (void *)(uintptr_t)q, 4);
                    has = fabsf(f - want) < 1e-5f;
                }
            }
            LOG("[coop] aiobj %llx (depth %d, +0x%x): vtable %llx%s\n", (unsigned long long)p, depth, off,
                (unsigned long long)vt, has ? " *" : "");
            ++*found;
        }
        if (depth < 1) aiobj_walk(p, depth + 1, actor, want, found);
    }
}
static void bodies_report(uint64_t a) {
    if (!in_guest(a) || !in_guest(a + 0x1000)) { LOG("[coop] bodies: bad actor\n"); return; }
    uint32_t path[3];
    int found = 0;
    bodies_walk(a, 0, path, a, &found);
    LOG("[coop] bodies %llx: %d found\n", (unsigned long long)a, found);
}
