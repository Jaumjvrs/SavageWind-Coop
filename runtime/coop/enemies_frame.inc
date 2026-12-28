// Part of runtime/coop.c (included there, same translation unit): per-frame work of the shared enemies (uses the world and gate code above).
// The bool flags that turned on since the last look: one of ours opens an acquisition.
// (FARQUEST) A scene can take Link out of "the world" for a few seconds: the baseline is dropped and a quest step that
// turns on then was never seen as new. True when only a few quest steps turned on since the last look and none turned
// off: a scene, not a save loading. Those steps are then shared as usual.
static bool world_flags_gap(uint32_t count, uint64_t ptrs, uint32_t last_n) {
    if (!shared_prog_on() || count != last_n || reload_guard()) return false;
    int on = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint64_t f = LD64(ptrs + 8ull * i);
        uint8_t v = in_guest(f) ? (LD8(f + 0xb) & 1) : 0;
        if (v == flag_val[i] || !in_guest(f) || !far_quest_crc(LD32(f + 0xc))) continue;
        if (!v || ++on > 6) return false;
    }
    return on > 0;
}
static void world_flags(uint64_t now, const float *me) {
    static uint32_t last_n;  // (how many flags flag_val holds, also after the baseline was dropped)
    uint64_t mgr = LD64(A_GDT_MGR), tp = in_guest(mgr) ? LD64(mgr + 0xc00) : 0;
    if (!in_guest(tp)) return;
    uint32_t count = LD32(tp + 0x08);
    uint64_t ptrs = LD64(tp + 0x10);
    if (!count || count > FLAG_MAX || !in_guest(ptrs)) return;
    bool baseline = (int)count != flag_n;
    bool gap = baseline && world_flags_gap(count, ptrs, last_n);
    for (uint32_t i = 0; i < count; i++) {
        uint64_t f = LD64(ptrs + 8ull * i);
        uint8_t v = in_guest(f) ? (LD8(f + 0xb) & 1) : 0;
        if ((!baseline || (gap && in_guest(f) && far_quest_crc(LD32(f + 0xc)))) && v && !flag_val[i] && !reload_guard()) {  // (RELOADGUARD: the save's flags)
            uint32_t crc = LD32(f + 0xc);
            bool ours = true;
            for (int k = 0; k < 64; k++)
                if (applied[k].crc == crc && now - applied[k].at_ns < 30000000000ull) ours = false;
            const struct Named *nm = NULL;
            for (int k = 0; k < named_n && !nm; k++)
                if (named[k].crc == crc) nm = &named[k];
            // (0.1.1 diagnosis: in a split-screen playtest player 2 opened a shrine and never told player 1)
            if (!ours || !nm) {
                char fname[24];
                for (int d = 0; d < 140; d++) {
                    snprintf(fname, sizeof fname, "Open_Dungeon%03d", d);
                    if (crc_of(fname) != crc) continue;
                    LOG("[coop] shrine: %s turned on here but not sent (ours %d, named %d of %d)\n", fname, ours,
                        nm != NULL, named_n);
                    break;
                }
            }
            if (ours && nm && crc == chest_early_sent_crc && now - chest_early_sent_ns < 300000000000ull) {
                LOG("[coop] share: %s turned on here (already shared when its item reached the pouch)\n", nm->name);
                chest_early_sent_crc = 0;
            } else if (ours && nm && !strncmp(nm->name, "Open_Dungeon", 12)) {
                shrine_door_send(nm->name, me);
            } else if (ours && nm && fruit_flag_send(nm->name, nm->hashid, me)) {
                // (trees.inc FRUITFALL: an apple dropped off its tree, sent at once)
            } else if (ours && nm) {
                world_flag_open_acq(nm->name, nm->hashid, now, me);
            }
        }
        flag_val[i] = v;
    }
    flag_n = (int)count, last_n = count;
}

#define ENEMY_HURT_FIRST_NS 5000000000ull  // enemies our player hurt this recently go first in the packet
#define ENEMY_KEEP_SLOTS 3                 // packet slots kept for unloaded enemies we hurt (their totals)

// One packet entry: our damage total; for a loaded one the LOADED flag (and the host's hand-off decision); for one
// we run, where its body is and its AS (the other side's copy follows it).
// ---- FARDEATH (2026-12-02, user report, paraphrased: enemies only respawn at blood moons, the enemies death should sync even if the
// other player is far). Each placed overworld enemy has a saved bool "MainField_<actor>_<HashId>" (gamedata
// revival_bool_data, ResetType 1: the blood moon clears it); on, the game does not place it again. When an enemy in
// our table dies here, its flag goes to every partner (EV_WORLD, no protocol change); world_event sets it there at any
// distance and in any area (an older partner keeps its distance rule). Placed enemies only: a flag must exist (random
// spawns have none); not Stal (they get up again at night). SAVAGEWIND_COOP_FARDEATH=0: off.
static void enemy_death_share(Cpu *c, struct Enemy *e) {
    (void)c;
    static uint32_t sent[64];
    static int sent_next;
    if (!fardeath_on() || !e->hash || !coop_net_on() || strstr(e->name, "Stal") || strncmp(e->name, "Enemy_", 6)) return;
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    if (strcmp(area, "MainField")) return;
    for (int k = 0; k < 64; k++) if (sent[k] == e->hash) return;
    EvWorld w;
    memset(&w, 0, sizeof w);
    snprintf(w.flag, sizeof w.flag, "MainField_%s_%u", e->name, e->hash);
    if (gdt_get_bool(w.flag) < 0) return;  // (no such flag: not a placed enemy)
    sk_record(w.flag, e->hash);  // (SESSIONKILLS, gate.inc: kept until the blood moon)
    if (in_guest(e->actor))
        w.pos[0] = LDF32(e->actor + ACTOR_MTX + 12), w.pos[1] = LDF32(e->actor + ACTOR_MTX + 28),
        w.pos[2] = LDF32(e->actor + ACTOR_MTX + 44);
    w.hashid = e->hash, w.area = here;
    if (!coop_net_send_event(EV_WORLD, &w, sizeof w)) return;
    sent[sent_next] = e->hash, sent_next = (sent_next + 1) % 64;
    LOG("[coop] enemy %s %u died here: its flag %s goes to the partners (any distance)\n", e->name, e->hash, w.flag);
}
static bool enemy_local_in_event(void) {
    return enemy_event_on() && (evcalm_held() || framepace_in_event());
}
static bool enemy_local_busy(void) {
    return enemy_local_in_event() || (enemy_event_on() && local_paused() && !lw.live);
}
static void enemy_entry(Cpu *c, struct Enemy *e, CoopEnemyDamage *o) {
    *o = (CoopEnemyDamage){.hash = e->hash, .damage = e->own};
    if (e->spawned && e->native) o->flags = COOP_ENEMY_SPAWNED;  // (also once gone: the peer removes its copy)
    // (58, host only, never on the wire) our copy of a guest's run-time enemy: whose it is; who runs it (below)
    int native_pid = e->spawned && !e->native ? coop_net_id_origin(e->hash) : -1;
    if (coop_net_is_host() && native_pid > 0) o->flags |= COOP_ENEMY_COPY | ((uint32_t)native_pid << COOP_ENEMY_OWNER_SHIFT);
    if (e->hk_send_ns && plat_now_ns() - e->hk_send_ns < 600000000ull)  // (HITKIND)
        o->flags |= COOP_ENEMY_HITKIND | ((uint32_t)e->hk_kind << COOP_ENEMY_HIT_KIND_SHIFT) |
                    ((uint32_t)e->hk_pow << COOP_ENEMY_HIT_POW_SHIFT);
    if (!e->actor) return;
    o->flags |= COOP_ENEMY_LOADED;
    o->flags |= e->elem_send;
    if (e->stalreset_ns && plat_now_ns() - e->stalreset_ns < 8000000000ull && !enemy_body(e->actor))
        o->flags |= COOP_ENEMY_STALRESET;  // (STALRESET: reset here, still buried)
    if (!coop_net_is_host() && enemy_noticed(e, plat_now_ns())) o->flags |= COOP_ENEMY_NOTICED;  // (NOTICE)
    if (!coop_net_is_host() && enemy_local_busy()) o->flags |= COOP_ENEMY_BUSY;  // (ENEMYEVENT)
    if (coop_net_is_host() && e->guest_runs) {
        o->flags |= COOP_ENEMY_GUEST_RUNS;
        if (native_pid <= 0 && e->owner_pid > 0) o->flags |= (uint32_t)(e->owner_pid & 7) << COOP_ENEMY_OWNER_SHIFT;
    }
    if (enemy_should_send_pos(e->mine, enemy_local_busy())) {
        uint64_t body = enemy_body(e->actor);
        if (body) {
            o->flags |= COOP_ENEMY_POS | enemy_look_flags(e->actor);
            memcpy(o->pos, (void *)(uintptr_t)(body + 0x1a0), 12);
            memcpy(o->rot, (void *)(uintptr_t)(body + 0x1d0), 16);
        } else if ((e->animal || (stalnight_on() && e->spawned && stal_body_name(e->name)) ||
                    (keesepos_on() && !strncmp(e->name, "Enemy_Keese", 11))) &&
                   mtxpos_on()) {
            // (2026-12-02, KEESEPOS; "bats aren't synced", probe_keese: 3 host Keese, 0 guest copies in 30 s) a
            // flying Keese's body is not found by enemy_body: no position went out, so the guest never copied it
            // (a copy needs a fresh position) and a copy made earlier got none to follow. SAVAGEWIND_COOP_KEESEPOS=0: off.
            // (MTXPOS: a small animal with no body found, or a run-time Stal body still rising - its matrix)
            const float *m = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
            o->flags |= COOP_ENEMY_POS | COOP_ENEMY_MTXPOS;
            o->pos[0] = m[3], o->pos[1] = m[7], o->pos[2] = m[11];
            mtx_quat(m, o->rot);
        }
        enemy_as_name(c, e->actor, o->as, sizeof o->as);  // (BODYSLOT: a layer-1 Move AS too, enemies.inc)
        // (STALSKULL2, 2026-12-03 split-screen test: a skull knocked off went back on here but stayed on the ground on
        // the other screen) A skull its body picked up again (Unite / CatchHead) keeps its last AS here (Wait), so the
        // other side kept its copy loose. Sent as Carried while a Stal body's StalHead link holds it (the other side
        // then links its copy back: stal_skull). SAVAGEWIND_COOP_STALSKULL=0: off with the rest of STALSKULL.
        static int sk2_c = -1;
        if (o->as[0] && strcmp(o->as, "Carried") && stal_head_name(e->name) &&
            sw_on_c(STALSKULL, &sk2_c) && stal_head_held(c, e->actor))
            snprintf(o->as, sizeof o->as, "Carried");
        bossbar_say(e->name, e->actor, o->as);  // (BOSSBAR)
        // (issue #5) the AS of a Stal body/head we run, logged on change: only the other side logged it before
        if (strstr(e->name, "_Bone") && strncmp(o->as, e->own_log_as, sizeof e->own_log_as - 1)) {
            float q[3];
            LOG("[coop] enemy %s %u runs here: AS %s (was %s), life %d, %.1f m from our Link\n", e->name, e->hash,
                o->as[0] ? o->as : "-", e->own_log_as[0] ? e->own_log_as : "-", (int32_t)LD32(e->actor + ENEMY_LIFE),
                actor_dist(e->actor, (const float *)(uintptr_t)(player_info_ptr() + 0x88), q));
            snprintf(e->own_log_as, sizeof e->own_log_as, "%s", o->as);
        }
        // (STALDEADWAIT, #31 Buzzina-dev's player 2 log, 2026-12-05) A Stal body passes through DeadCheckWait on its
        // way to Die (or back to Walk while its skull lives) within about a second in our logs; there it ignores
        // hits. Two night bodies that re-formed (Unite) after a skull swap stood in it for 60+ s, even after their
        // skull died, and neither player could kill them. A body we run that stays in it STALDEADWAIT_NS is killed
        // the game's way (run-time: removed, as STALHEADKILL does). SAVAGEWIND_COOP_STALDEADWAIT=0: off.
#define STALDEADWAIT_NS 8000000000ull
        static int deadwait_c = -1;
        if (e->mine && stal_body_name(e->name) && !strcmp(o->as, "DeadCheckWait") &&
            sw_on_c(STALDEADWAIT, &deadwait_c)) {
            uint64_t tnow = plat_now_ns();
            if (!e->deadwait_ns) e->deadwait_ns = tnow;
            else if (tnow - e->deadwait_ns > STALDEADWAIT_NS && enemy_alive(e)) {
                LOG("[coop] enemy %s %u: stuck in DeadCheckWait for %.0f s: %s (STALDEADWAIT)\n", e->name, e->hash,
                    (tnow - e->deadwait_ns) / 1e9, e->spawned ? "removed (run-time)" : "it dies the game's way");
                e->deadwait_ns = 0;
                if (e->spawned) {
                    enemy_ai(e, true);
                    despawn_now(c, e->actor, ACTOR_DELETE_REASON);
                    e->actor = 0, e->following = false, e->last = 0, e->dead = true;
                } else {
                    enemy_ai(e, true);
                    e->stalkill_ns = tnow;
                    ST32(e->actor + ENEMY_LIFE, 0);
                    e->last = 0;
                }
            }
        } else if (strcmp(o->as, "DeadCheckWait")) {
            e->deadwait_ns = 0;
        }
    }
}

// Copies of the peer's run-time enemies (twice a second): create one for each the peer reports loaded with a fresh
// position near our player; remove a copy the peer stopped reporting (gone or unloaded there) or that is far away.
// Also: which of our own run-time enemies' names to send (in turns, COOP_SPAWN_NAMES per packet).
#define SPAWN_NEAR 100.0f
#define ANIMAL_COPY_NEAR 45.0f  // (ANIMALNEAR) the other game's run-time animals: copies made this close
// (108) the receiver's list of the peer's run-time enemies: the network keeps up to REMOTE_ENEMIES (256) per link;
// 64 used to be cut off, so after ~45 min of play no new run-time enemy (Stalmoblins, Yiga) was copied any more.
#define SPAWN_LIST_MAX 256
#define SPAWN_DEDUP_R 30.0f                 // (SPAWNDEDUP) same kind this close = the same random spawn
#define YIGA_DEDUP_R 50.0f                  // (YIGASYNC) Yiga teleports 25-35 m on spawn: wider dedup radius
#define YIGA_HOST_R 100.0f                  // (108) YIGASYNC: guest suppresses duplicate native Yiga when host is near
#define SPAWN_DEDUP_GRACE 5000000000ull     // host: wait this long before copying a guest spawn with a twin here
#define KEESE_HOST_R 100.0f                 // (108) KEESEHOST: guest: the host this close spawns the Keese for both
#define SPAWN_DEDUP_SETTLE 3000000000ull   // host: ... and this long before copying any guest spawn
// (58) Is the player whose run-time enemy `id` is (the id names it; the partner when it names nobody) in our area?
static bool spawn_native_here(uint32_t id) {
    int pid = coop_net_id_origin(id);
    bool other = pid >= 0 && pid != coop_net_partner_id() && pid != coop_net_my_id();
    if (other) coop_net_view(pid);
    CoopState rs;
    double rage = 99;
    bool here = coop_net_get_remote(&rs, &rage) && rage < 1.0 && (rs.flags & COOP_FLAG_IN_WORLD) && rs.area == enemy_area;
    coop_net_view(-1);
    return here;
}

// 1.9.0 AutoPlacementMgr keeps the actor at the start of each of its 300
// lifetime records. A zero map hash alone also matches scripted spawns.
#define WILDLIFE_POOL_SIZE 300
static uint64_t wildlife_pool(void) { return LD64(0x7001e0c680ull); }
static uint64_t wildlife_slot(uint64_t mgr, int i) { return LD64(mgr + 0x58 + i * 0x38); }
static bool wildlife_ecosystem_actor(uint64_t actor) {
    uint64_t mgr = wildlife_pool();
    if (!in_guest(mgr)) return false;
    for (int i = 0; i < WILDLIFE_POOL_SIZE; i++)
        if (wildlife_slot(mgr, i) == actor) return true;
    return false;
}

static bool wildlife_host_ready(void);
static void wildlife_guest_population(Cpu *c, const float me[3], const float host[3]) {
    static int on = -1;
    if (on < 0) on = sw_on(WILDLIFE);
    if (!on || spawn_hold() || !wildlife_host_ready()) return;
    // Leave a margin inside the 100 m range where host followers are created.
    const float radius = 85.0f;
    float dx = me[0] - host[0], dy = me[1] - host[1], dz = me[2] - host[2];
    if (dx * dx + dy * dy + dz * dz > radius * radius) return;
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        if (!e->spawned || !e->native || !e->animal || !e->actor || e->own ||
            (strncmp(e->name, "Animal_Fox_", 11) && strncmp(e->name, "Animal_Deer_", 12) &&
             strncmp(e->name, "Animal_Doe_", 11) && strncmp(e->name, "Animal_Boar_", 12))) continue;
        float p[3];
        if (!enemy_alive(e) || (int32_t)LD32(e->actor + ENEMY_LIFE) < e->base) continue;
        float local_dist = actor_dist(e->actor, me, p);
        // A deer at Link's feet can be the one he is mounting or riding.
        if (local_dist < 5.0f && (!strncmp(e->name, "Animal_Deer_", 12) || !strncmp(e->name, "Animal_Doe_", 11)))
            continue;
        if (actor_dist(e->actor, host, p) > radius || local_dist > radius ||
            !wildlife_ecosystem_actor(e->actor) || coop_net_remote_damage(e->hash)) continue;
        if (despawn_now(c, e->actor, ACTOR_DELETE_REASON)) {
            LOG("[coop] wildlife: %s %08x at %.1f %.1f %.1f removed in host radius\n",
                e->name, e->hash, p[0], p[1], p[2]);
            e->actor = 0;
        }
    }
}
// (EXTRAENEMIES, 2026-12-05, GitHub #54 idea "enemy spawn multiplier", for balance with more players) The host's
// game makes N extra copies (SAVAGEWIND_COOP_EXTRAENEMIES=1..3, 0/unset: off) of each common placed enemy it loads
// alive in the overworld (Bokoblins, Moblins, Lizalfos, Chuchus, Keese), 2-3 m around it. They are run-time enemies:
// spawned_seen attaches them and the partners get copies as for any run-time enemy, so no protocol change. Made once
// per loaded actor (extra_for): a reload of the area makes them again while the placed one is alive; a placed enemy
// that died stays dead (its kill flag), so no new extras. Near a player, within EXTRAENEMY_HOST_R of the host.
// (2026-12-06) The host's Options > Co-op > Rules "Extra enemies" (g_settings.coop_extra_enemies); the env overrides it.
static int extraenemies_n(void) {
    const char *e = sw_text(EXTRAENEMIES);
    int n = e && *e ? atoi(e) : g_settings.coop_extra_enemies;
    return n < 0 ? 0 : n > 3 ? 3 : n;
}
static bool extraenemy_kind(const char *n) {
    static const char *const k[] = {"Enemy_Bokoblin", "Enemy_Moblin", "Enemy_Lizalfos", "Enemy_Chuchu", "Enemy_Keese"};
    if (strstr(n, "Boss") || strstr(n, "Dark") || strstr(n, "Guard")) return false;
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++)
        if (!strncmp(n, k[i], strlen(k[i]))) return true;
    return false;
}
#define EXTRAENEMY_R 80.0f  // (only placed enemies this close to a player get extras)
// (2026-12-06) also near a partner (their avatar), while the enemy is within EXTRAENEMY_HOST_R of the host: farther,
// the host's game refused to make them (probe 2026-12-05, ~250 m). SAVAGEWIND_COOP_EXTRANEARGUEST=0: near the host only.
#define EXTRAENEMY_HOST_R 150.0f
static bool extraenemy_near(uint64_t actor, const float *me, float *p) {
    float d = actor_dist(actor, me, p);
    if (d <= EXTRAENEMY_R) return true;
    static int nearguest_c = -1;
    if (d > EXTRAENEMY_HOST_R || !sw_on_c(EXTRANEARGUEST, &nearguest_c)) return false;
    for (int t = 0; t < rav_n; t++) {
        const struct RemoteAv *ra = &rav[t];
        if (!ra->actor || !ra->fresh || !(ra->rs.flags & COOP_FLAG_IN_WORLD) || ra->rs.area != enemy_area) continue;
        const float *am = (const float *)(uintptr_t)(ra->actor + ACTOR_MTX);
        float av[3] = {am[3], am[7], am[11]}, q[3];
        if (actor_dist(actor, av, q) <= EXTRAENEMY_R) return true;
    }
    return false;
}
// (EXTRAWEAPON, 2026-12-06: probe_extraweap.sh showed extras empty-handed; the game makes a placed enemy's weapons
// from its map EquipItem params, a run-time copy has none) 0.5 s after an extra is made, it gets what the placed one
// holds in slots 0-1 (enemyweapon.inc ew_give, the game's own create + equip); WEAPONSYNC then shows them in the
// partners' games (run-time enemies of these kinds included there). SAVAGEWIND_COOP_EXTRAWEAPON=0: empty-handed.
static uint64_t ew_weapon(uint64_t a, int k, char *name, size_t cap);
static bool ew_give(Cpu *c, uint64_t a, int k, const char *name, uint32_t taken);
static bool extraweapon_on(void) {
    static int c = -1;
    return sw_on_c(EXTRAWEAPON, &c);
}
static struct { uint64_t extra, src; uint64_t at_ns; int waits; } xw_pend[24];
static bool ew_ready(uint64_t a, char *why, size_t cap);
static void extraweapon_frame(Cpu *c, uint64_t now) {
    for (int i = 0; i < 24; i++) {
        if (!xw_pend[i].extra || now < xw_pend[i].at_ns) continue;
        uint64_t x = xw_pend[i].extra, src = xw_pend[i].src;
        xw_pend[i].extra = 0;
        bool src_ok = false, x_ok = false;
        for (int j = 0; j < enemy_count; j++) {  // (both still loaded and alive)
            if (enemies[j].actor == src && enemy_alive(&enemies[j])) src_ok = true;
            if (enemies[j].actor == x && enemy_alive(&enemies[j])) x_ok = true;
        }
        if (!src_ok || !x_ok) continue;
        if (!ew_ready(x, NULL, 0) && xw_pend[i].waits < 10) {  // (CAMPCRASH: not set up yet: again in 0.5 s, 5 s at most)
            xw_pend[i].extra = x, xw_pend[i].at_ns = now + 500000000ull, xw_pend[i].waits++;
            continue;
        }
        for (int k = 0; k < 2; k++) {
            char w[32], have[32];
            if (!ew_weapon(src, k, w, sizeof w) || ew_weapon(x, k, have, sizeof have)) continue;
            bool ok = ew_give(c, x, k, w, 0);
            LOG("[coop] extra enemies: copy %llx slot %d: %s %s (EXTRAWEAPON)\n", (unsigned long long)x, k, w,
                ok ? "given, as the placed one holds" : "NOT given");
        }
    }
}
static void extraenemies_frame(Cpu *c, uint64_t now) {
    int n = extraenemies_n();
    if (n && coop_net_on() && coop_net_is_host() && local_in_world() && !spawn_hold() && extraweapon_on())
        extraweapon_frame(c, now);
    static uint64_t next_ns;
    if (!n || now < next_ns || !coop_net_on() || !coop_net_is_host() || !local_in_world() || event_running()) return;
    next_ns = now + 300000000ull;
    char area[96];
    local_area(area, sizeof area);
    if (strcmp(area, "MainField")) return;
    uint64_t pi = player_info_ptr();
    if (!pi) return;
    const float *me = (const float *)(uintptr_t)(pi + 0x88);
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        if (e->spawned || e->animal || !e->actor || e->extra_for == e->actor || !extraenemy_kind(e->name) ||
            !enemy_alive(e) || (int32_t)LD32(e->actor + ENEMY_LIFE) <= 0)
            continue;
        float p[3];
        if (!extraenemy_near(e->actor, me, p)) continue;  // (probe: ~250 m away the game refused them)
        int made = 0;
        for (int j = 0; j < n; j++) {
            float a = (float)(e->hash % 360u) * 0.01745f + (float)j * 6.2832f / (float)n;
            float at[3] = {p[0] + 2.5f * sinf(a), p[1] + 0.5f, p[2] + 2.5f * cosf(a)};
            uint64_t x = spawn_now(c, e->name, at);
            if (!x) continue;
            made++;
            for (int q = 0; q < 24; q++)
                if (!xw_pend[q].extra) { xw_pend[q].extra = x, xw_pend[q].src = e->actor, xw_pend[q].at_ns = now + 500000000ull, xw_pend[q].waits = 0; break; }
        }
        if (made) e->extra_for = e->actor;
        else next_ns = now + 5000000000ull;  // (refused: try again later)
        LOG("[coop] extra enemies: %d of %d copies of %s %u made at %.1f %.1f %.1f (EXTRAENEMIES)\n", made, n, e->name,
            e->hash, p[0], p[1], p[2]);
        enemy_scan_ns = 0;  // (attach them as our run-time enemies at once)
        return;  // (one enemy per turn)
    }
}

static void spawned_frame(Cpu *c, uint64_t now) {
    static uint64_t next_ns;
    static int name_turn;
    if (!spawned_on() || now < next_ns || !local_in_world()) return;  // (never create copies during a load)
    next_ns = now + 500000000ull;
    const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
    CoopState rs;
    double rage = 99;
    bool peer_here = coop_net_get_remote(&rs, &rage) && rage < 1.0 && (rs.flags & COOP_FLAG_IN_WORLD) &&
                     rs.area == enemy_area;
    if (peer_here && !coop_net_is_host() && coop_net_partner_id() == 0)
        wildlife_guest_population(c, me, rs.pos);
    CoopSpawnName names[COOP_SPAWN_NAMES];
    // (ROADNPC, roadnpc.inc) the host's run-time road travellers' names take turns with the run-time enemies'
    static CoopSpawnName road_names[ROAD_MAX];
    int road_n = road_native_names(road_names, ROAD_MAX);
    int nn = 0, natives = road_n;
    for (int i = 0; i < enemy_count; i++)
        if (enemies[i].spawned && enemies[i].native && enemies[i].actor) natives++;
    for (int i = 0, j = 0; i < enemy_count + road_n && nn < COOP_SPAWN_NAMES; i++) {
        if (i < enemy_count) {
            const struct Enemy *e = &enemies[i];
            if (!(e->spawned && e->native && e->actor)) continue;
        }
        int turn = j++;
        if (natives > COOP_SPAWN_NAMES && (turn - name_turn + natives) % natives >= COOP_SPAWN_NAMES) continue;
        if (i < enemy_count) {
            names[nn] = (CoopSpawnName){.id = enemies[i].hash};
            snprintf(names[nn].name, sizeof names[nn].name, "%s", enemies[i].name);
        } else {
            names[nn] = road_names[i - enemy_count];
        }
        nn++;
    }
    name_turn = natives ? (name_turn + COOP_SPAWN_NAMES) % natives : 0;
    coop_net_set_spawn_names(names, nn);

    static CoopEnemyDamage rem[SPAWN_LIST_MAX];
    static double heard[SPAWN_LIST_MAX];
    int n = coop_net_remote_spawned(rem, heard, SPAWN_LIST_MAX);
    // (SPAWNDEDUP, see spawndedup_on) Guest: each run-time enemy of the host's replaces at most one of our own random
    // spawns of the same kind within SPAWN_DEDUP_R of it that neither player has hurt; ours is deleted (its entry then
    // goes out without LOADED: the host removes its copy) and the host's copy is created below as usual.
    static struct { uint32_t id; uint64_t ns; } twin[128];  // guest: host ids that replaced one of ours; host: first heard
    static int twin_n, twin_w;
    bool dedup = spawndedup_on() && peer_here;
    if (dedup && !coop_net_is_host()) {
        for (int i = 0; i < n; i++) {
            const CoopEnemyDamage *r = &rem[i];
            if (heard[i] >= 3.0 || !(r->flags & COOP_ENEMY_LOADED)) continue;
            bool used = false;
            for (int t = 0; t < twin_n && !used; t++) used = twin[t].id == r->hash;
            if (used) continue;
            float p[3], rot[4];
            double age = 99;
            char name[COOP_SPAWN_NAME_LEN];
            if (!coop_net_remote_enemy_pos(r->hash, p, rot, &age, NULL, 0) || age >= ENEMY_FOLLOW_MAX_AGE ||
                !coop_net_remote_spawn_name(r->hash, name, sizeof name))
                continue;
            int best = -1;
            float bd = (yigasync_on() && yiga_name(name)) ? YIGA_DEDUP_R : SPAWN_DEDUP_R;
            for (int k = 0; k < enemy_count; k++) {
                struct Enemy *o = &enemies[k];
                if (!(o->spawned && o->native && o->actor) || strcmp(o->name, name) || o->own ||
                    coop_net_remote_damage(o->hash) || !enemy_alive(o))
                    continue;
                // (YIGAREPLACE, #135/#136) not one still in the game's dormant first step or held by a traveller's
                // reveal action: deleting it then leaves that action a dead pointer
                if (yigarep_on() && (!enemy_set_up(o->actor) || yigarep_holds(o->actor))) continue;
                float q[3], d = actor_dist(o->actor, p, q);
                if (d < bd) bd = d, best = k;
            }
            if (best < 0) continue;
            struct Enemy *o = &enemies[best];
            LOG("[coop] run-time enemy %s %08x: ours, %.1f m from the host's %08x, removed (the host's is shown)\n",
                o->name, o->hash, bd, r->hash);
            despawn_now(c, o->actor, ACTOR_DELETE_REASON);
            o->actor = 0, o->following = false;
            twin[twin_w++ % 128] = (typeof(twin[0])){r->hash, now};  // (ring: the oldest is overwritten)
            if (twin_n < 128) twin_n++;
        }
    }
    // (2026-11-21, KEESEHOST; 11-20 play: "the bats are different for each of us") Keese swarms are spawned at run time
    // by each game's own spawner around its own player, at other spots than the host's (> SPAWN_DEDUP_R), so the twin
    // rule above rarely matched and each game showed its own swarm plus the other's. Guest, with the host within
    // KEESE_HOST_R: our own untouched run-time Keese are removed at once (before the host's 3 s wait copies them), and
    // only the host's swarms (copied below) fly for both. SAVAGEWIND_COOP_KEESEHOST=0: off.
    static int keese_c = -1;
    if (peer_here && !coop_net_is_host() && sw_on_c(KEESEHOST, &keese_c)) {
        float dx = rs.pos[0] - me[0], dy = rs.pos[1] - me[1], dz = rs.pos[2] - me[2];
        if (dx * dx + dy * dy + dz * dz < KEESE_HOST_R * KEESE_HOST_R)
            for (int k = 0; k < enemy_count; k++) {
                struct Enemy *o = &enemies[k];
                if (!(o->spawned && o->native && o->actor) || strncmp(o->name, "Enemy_Keese", 11) || o->own ||
                    coop_net_remote_damage(o->hash) || !enemy_alive(o))
                    continue;
                LOG("[coop] run-time enemy %s %08x: ours, the host is near: removed (the host's swarms are shown)\n",
                    o->name, o->hash);
                despawn_now(c, o->actor, ACTOR_DELETE_REASON);
                o->actor = 0, o->following = false;
            }
    }
    // (2026-11-28, STALNIGHT) Guest, with the host within STAL_HOST_R: remove our own untouched ambient run-time
    // Stal bodies (_Bone, not _Head, not Enemy_Giant_Bone* Stalnox) so both games don't spawn double night packs.
    if (peer_here && !coop_net_is_host() && stalnight_on()) {
        float dx = rs.pos[0] - me[0], dy = rs.pos[1] - me[1], dz = rs.pos[2] - me[2];
        if (dx * dx + dy * dy + dz * dz < STAL_HOST_R * STAL_HOST_R)
            for (int k = 0; k < enemy_count; k++) {
                struct Enemy *o = &enemies[k];
                if (!(o->spawned && o->native && o->actor) || !stal_body_name(o->name) ||
                    o->own || coop_net_remote_damage(o->hash) || !enemy_alive(o))
                    continue;
                LOG("[coop] run-time enemy %s %08x: ours, the host is near: removed (the host's night pack is shown)\n",
                    o->name, o->hash);
                despawn_now(c, o->actor, ACTOR_DELETE_REASON);
                o->actor = 0, o->following = false;
            }
    }
    // (YIGASYNC) Guest, with the host within YIGA_HOST_R and host having an Enemy_Assassin_* within 3 s:
    // remove our own untouched native Enemy_Assassin_* so disguised-traveler ambushes don't spawn two Yigas.
    // (YIGAKEEP, GitHub #117, 2026-12-13) OFF by default now: a guest crashed (read at 0x18 in a new actor's first AI
    // init, a disguised Yiga traveller's name in the registers) 25 s after this removal deleted its Yiga, which the
    // game had made from a disguised traveller of its roadside spawner. Not reproduced; two Yigas are better than a
    // crash. SAVAGEWIND_COOP_YIGADEDUP=1 turns the removal back on.
    static uint64_t host_yiga_ns;
    static int dedup_c = -1;
    if (dedup_c < 0) {
        const char *v = sw_text(YIGADEDUP);
        dedup_c = v && v[0] == '1';
    }
    if (!coop_net_is_host() && yigasync_on() && dedup_c) {
        for (int i = 0; i < n; i++) {
            if (heard[i] >= 3.0 || !(rem[i].flags & COOP_ENEMY_LOADED)) continue;
            char yname[COOP_SPAWN_NAME_LEN];
            if (coop_net_remote_spawn_name(rem[i].hash, yname, sizeof yname) && yiga_name(yname)) {
                host_yiga_ns = now;
                break;
            }
        }
        if (peer_here && host_yiga_ns && now - host_yiga_ns < 3000000000ull) {
            float dx = rs.pos[0] - me[0], dy = rs.pos[1] - me[1], dz = rs.pos[2] - me[2];
            if (dx * dx + dy * dy + dz * dz < YIGA_HOST_R * YIGA_HOST_R)
                for (int k = 0; k < enemy_count; k++) {
                    struct Enemy *o = &enemies[k];
                    if (!(o->spawned && o->native && o->actor) || !yiga_name(o->name) || o->own ||
                        coop_net_remote_damage(o->hash) || !enemy_alive(o))
                        continue;
                    if (yigarep_on() && (!enemy_set_up(o->actor) || yigarep_holds(o->actor))) continue;
                    LOG("[coop] run-time enemy %s %08x: ours, host Yiga active within %.0f m: removed (host's Yiga is shown)\n",
                        o->name, o->hash, YIGA_HOST_R);
                    despawn_now(c, o->actor, ACTOR_DELETE_REASON);
                    o->actor = 0, o->following = false;
                }
        }
    }
    // (2026-11-29, CHUCHU) Guest, with the host within CHUCHU_HOST_R: remove our own untouched ambient run-time
    // Chuchus (AutoPlacementNear_Enemy_Chuchu) so both games don't spawn duplicate packs (only the host's are copied).
    if (peer_here && !coop_net_is_host() && chuchu_on()) {
        float dx = rs.pos[0] - me[0], dy = rs.pos[1] - me[1], dz = rs.pos[2] - me[2];
        if (dx * dx + dy * dy + dz * dz < CHUCHU_HOST_R * CHUCHU_HOST_R)
            for (int k = 0; k < enemy_count; k++) {
                struct Enemy *o = &enemies[k];
                if (!(o->spawned && o->native && o->actor) || !chuchu_name(o->name) || o->own ||
                    coop_net_remote_damage(o->hash) || !enemy_alive(o))
                    continue;
                LOG("[coop] run-time enemy %s %08x: ours, the host is near: removed (the host's Chuchus are shown)\n",
                    o->name, o->hash);
                despawn_now(c, o->actor, ACTOR_DELETE_REASON);
                o->actor = 0, o->following = false;
            }
    }
    // Our copies whose enemy the peer no longer reports loaded (or at all for 3 s): remove them.
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        if (!e->spawned || e->native || !e->actor) continue;
        uint32_t fl = 0;
        double fage = 99;
        bool there = spawn_native_here(e->hash) && coop_net_remote_enemy_flags(e->hash, &fl, &fage) && fage < 3.0 &&
                     (fl & COOP_ENEMY_LOADED);
        float q[3];
        int32_t life = (int32_t)LD32(e->actor + ENEMY_LIFE);
        if (life > 0 && (!there || actor_dist(e->actor, me, q) > SPAWN_NEAR + 40.0f)) {
            LOG("[coop] run-time enemy %s %08x: copy removed (%s)\n", e->name, e->hash,
                there ? "far away" : "the other side no longer has it");
            if (e->following) enemy_ai(e, true);
            despawn_now(c, e->actor, ACTOR_DELETE_REASON);
            e->actor = 0, e->following = false;
            e->retry_ns = now + 2000000000ull;
            if (stalnight_on() && stal_body_name(e->name)) {
                uint32_t hid = stal_head_id(e->hash);
                for (int h = 0; h < enemy_count; h++) {
                    struct Enemy *he = &enemies[h];
                    if (he->hash == hid && he->actor && enemy_alive(he)) {
                        if (he->following) enemy_ai(he, true);
                        he->following = false;
                        despawn_now(c, he->actor, ACTOR_DELETE_REASON);
                        he->actor = 0, he->last = 0;
                    }
                }
            }
        }
    }
    for (int i = 0; i < n; i++) {
        const CoopEnemyDamage *r = &rem[i];
        int k = 0;
        while (k < enemy_count && enemies[k].hash != r->hash) k++;
        struct Enemy *e = k < enemy_count ? &enemies[k] : NULL;
        if (e && e->native) continue;  // (cannot happen: ids carry the side that made them)
        float p[3] = {0, 0, 0}, rot[4];
        double age = 99;
        bool fresh = coop_net_remote_enemy_pos(r->hash, p, rot, &age, NULL, 0) && age < ENEMY_FOLLOW_MAX_AGE;
        bool there = heard[i] < 3.0 && (r->flags & COOP_ENEMY_LOADED) && spawn_native_here(r->hash);
        float dx = p[0] - me[0], dy = p[1] - me[1], dz = p[2] - me[2];
        // (ANIMALNEAR, GitHub #31 2026-12-18: "the fox doesn't show for both players at once") A copy of the other game's
        // run-time animal (fox, goat) made far out was deleted by our game ~2 s later and tried again only after 30 s,
        // as the donkeys were (roadnpc.inc ROAD_ANIMAL_NEAR). Animals: copies within ANIMAL_COPY_NEAR only.
        // SAVAGEWIND_COOP_ANIMALNEAR=0: SPAWN_NEAR as before.
        static int animalnear_c = -1;
        char an[COOP_SPAWN_NAME_LEN];
        float nr = coop_net_remote_spawn_name(r->hash, an, sizeof an) && !strncmp(an, "Animal_", 7) &&
                   sw_on_c(ANIMALNEAR, &animalnear_c) ? ANIMAL_COPY_NEAR : SPAWN_NEAR;
        bool near = fresh && dx * dx + dy * dy + dz * dz < nr * nr;
        if (e && e->actor) continue;  // (our copy exists: kept or removed above)
        if (e && e->dead && there && near && sw_on(RTIDSEED)) {  // (RTIDSEED) an old id, a new kind:
            char nm[COOP_SPAWN_NAME_LEN];  // the other game restarted (an older build numbers from 1 again)
            if (coop_net_remote_spawn_name(r->hash, nm, sizeof nm) && strcmp(nm, e->name)) {
                LOG("[coop] run-time enemy %s %08x: a new enemy under the old id of a dead %s (the other game restarted)\n",
                    nm, r->hash, e->name);
                memset(e, 0, sizeof *e);
                e->hash = r->hash, e->seen_ns = now, e->spawned = true;
                snprintf(e->name, sizeof e->name, "%s", nm);
                e->animal = !strncmp(nm, "Animal_", 7);
            }
        }
        if (!there || !near || (e && (e->dead || now < e->retry_ns)) || spawn_hold()) continue;
        char name[COOP_SPAWN_NAME_LEN];
        if (!coop_net_remote_spawn_name(r->hash, name, sizeof name)) continue;  // (comes with a later packet)
        if (strncmp(name, "Enemy_", 6) && !(spawnanimals_on() && animal_name(name))) continue;  // (no birds/fish here)
        if (dedup && coop_net_is_host()) {  // (SPAWNDEDUP) a guest spawn with a twin of ours: give the guest time
            int t = 0;
            while (t < twin_n && twin[t].id != r->hash) t++;
            if (t == twin_n) {
                t = twin_w++ % 128;
                twin[t] = (typeof(twin[0])){r->hash, now};
                if (twin_n < 128) twin_n++;
            }
            bool has_twin = false;
            for (int k2 = 0; k2 < enemy_count && !has_twin; k2++) {
                const struct Enemy *o = &enemies[k2];
                float q[3];
                has_twin = o->spawned && o->native && o->actor && !strcmp(o->name, name) &&
                           actor_dist(o->actor, p, q) < ((yigasync_on() && yiga_name(name)) ? YIGA_DEDUP_R : SPAWN_DEDUP_R);
            }
            // (probe run 2: the guest's spawn arrived before our own twin was attached - our scan runs every 2 s -
            // so it was copied at once and removed 2 s later: every guest spawn waits SPAWN_DEDUP_SETTLE first)
            if (now - twin[t].ns < SPAWN_DEDUP_SETTLE) continue;
            if (has_twin && now - twin[t].ns < SPAWN_DEDUP_GRACE) continue;
            if (has_twin && now - twin[t].ns < SPAWN_DEDUP_GRACE + 600000000ull)
                LOG("[coop] run-time enemy %s %08x: the guest kept its own next to ours: copied\n", name, r->hash);
        }
        uint32_t pfl = 0;
        double pfage = 99;
        coop_net_remote_enemy_flags(r->hash, &pfl, &pfage);
        // (the position is the body's, ~1 m above the feet; with MTXPOS it is the feet; Chuchus are short so p[1] avoids clipping)
        float y_off = (pfl & COOP_ENEMY_MTXPOS) || (chuchu_on() && chuchu_name(name)) ? 0.0f : 1.0f;
        float at[3] = {p[0], p[1] - y_off, p[2]};
        uint64_t a = spawn_now(c, name, at);
        if (!e) {
            k = enemy_slot(r->hash, name);
            if (k < 0) {
                if (a) despawn_now(c, a, ACTOR_DELETE_REASON);
                continue;
            }
            e = &enemies[k];
            e->spawned = true;
        }
        if (!a) {
            e->retry_ns = now + 5000000000ull;
            LOG("[coop] run-time enemy %s %08x: the game did not create a copy\n", name, r->hash);
            continue;
        }
        e->actor = a, e->unit = LD64(a + PROC_UNIT), e->unit_id = LD32(a + PROC_ID);
        e->following = false, e->seen_ns = now, e->playing[0] = 0, e->born_ns = now;
        memcpy(e->born_pos, at, sizeof e->born_pos);
        if (stalnight_on() && stal_body_name(name)) enemy_scan_ns = 0;  // (pair its _Head before the body walks off)
        e->hp_pct = 0;  // (ENEMYHP) a new actor
        int32_t life = (int32_t)LD32(a + ENEMY_LIFE);
        if (life > e->base && life <= 100000) e->base = life;
        e->last = life;
        // (108, BUG #4) the owner's body is already headless/dismantled: show the copy the same way instead of rising
        if (stalnight_on() && stal_body_name(name)) {
            char oas[32] = "";
            double oage = 99;
            if (coop_net_remote_enemy_pos(r->hash, p, rot, &oage, oas, sizeof oas) && oage < ENEMY_FOLLOW_MAX_AGE &&
                oas[0] && stal_body_detached_as(oas) && strcmp(oas, "Die") && strcmp(oas, "DeadCheckWait")) {
                play_anim(c, a, "BlownOff", 0);
                LOG("[coop] run-time enemy %s %08x: spawned dismantled (owner's AS %s)\n", name, r->hash, oas);
            }
        }
        LOG("[coop] run-time enemy %s %08x: copy created at %.1f %.1f %.1f (life %d, their damage %u)\n", name,
            r->hash, at[0], at[1], at[2], life, coop_net_remote_damage(r->hash));
    }
}

// (STALSKULLHIT, 2026-12-03; split-screen report "p2 can't kill the skeletons") Our copy of a loose Stalkoblin skull
// is put where the runner's lies by its matrix (STALSKULL): the game never threw it here, so it has no physics body
// and our sword went through it (probe_stalskull dev-1203-193525: 12 swings, every hit on the body). While our Link
// attacks, the blade of the sword in our hand (the weapon actor's matrix, blade along its y axis, swept from the last
// frame the way pvp.inc sweeps the enemies' blades) is tested against the skull copy (a short upright capsule over its
// origin); a touch is our hit: its life goes to 0 and the "hit here" path below counts it (sent: the runner's skull
// dies too) and removes our copy. One skull per swing. SAVAGEWIND_COOP_STALSKULLHIT=0: off.
#define SKULL_HIT_R 0.7f    // blade (with the game's hit margin) to the skull capsule's axis (2026-12-04: 0.55 missed real swings at 0.56-0.78 m in the user's split test)
#define SKULL_HIT_LO -0.1f  // capsule axis from origin + LO to origin + HI (the skull lies on the ground)
#define SKULL_HIT_HI 0.6f
static struct {
    bool have_prev, swing;  // swing: our Link attacks with a blade in hand this frame (segments bb-tt)
    uint8_t seq, seq_hit;   // our action counter (look_sent.anim_seq) and the swing that last broke a skull
    float base_prev[3], tip_prev[3], bb[8][3], tt[8][3];
    int n;
} ourblade;
static void our_blade_frame(void) {
    ourblade.swing = false;
    const struct Held *w = &held[COOP_GEAR_WEAPON];
    // (the Korok Leaf blows wind instead of cutting)
    if (!pvp_attack_anim(look_sent.anim) || !w->name[0] || !hand_bone(w->bone) || !held_alive(w) ||
        !strcmp(w->name, "Weapon_Lsword_056")) {
        ourblade.have_prev = false;
        return;
    }
    if (look_sent.anim_seq != ourblade.seq) ourblade.seq = look_sent.anim_seq, ourblade.have_prev = false;
    const float *m = (const float *)(uintptr_t)(w->actor + ACTOR_MTX);
    float reach = weapon_reach(w->name);
    float base[3] = {m[3], m[7], m[11]}, dn[3] = {m[1], m[5], m[9]}, dp[3];
    for (int q = 0; q < 3; q++) {
        if (!isfinite(base[q]) || !isfinite(dn[q])) { ourblade.have_prev = false; return; }
        dp[q] = ourblade.have_prev ? (ourblade.tip_prev[q] - ourblade.base_prev[q]) / reach : dn[q];
    }
    // (as the foe blades: two games on one PC run ~12-20 fps and the blade turns far between frames, so its direction
    // is turned from the old one to the new one around the moving grip, 8 steps)
    ourblade.n = ourblade.have_prev ? 8 : 1;
    for (int i = 1; i <= ourblade.n; i++) {
        float t = ourblade.have_prev ? i / 8.0f : 1.0f, dd[3];
        for (int q = 0; q < 3; q++) {
            ourblade.bb[i - 1][q] = ourblade.have_prev ? ourblade.base_prev[q] + (base[q] - ourblade.base_prev[q]) * t : base[q];
            dd[q] = dp[q] + (dn[q] - dp[q]) * t;
        }
        float len = sqrtf(dd[0] * dd[0] + dd[1] * dd[1] + dd[2] * dd[2]);
        if (len < 0.2f) len = 0.2f;
        for (int q = 0; q < 3; q++) ourblade.tt[i - 1][q] = ourblade.bb[i - 1][q] + dd[q] / len * reach;
    }
    for (int q = 0; q < 3; q++) ourblade.base_prev[q] = base[q], ourblade.tip_prev[q] = base[q] + dn[q] * reach;
    ourblade.have_prev = true, ourblade.swing = true;
}
// (STALHEADFALL, 2026-12-03, probe_stalapart dev-1203-214751) A loose Stal skull copy follows theirs by raw writes
// to its physics body (enemy_follow), and its physics keeps the fall speed it gathers meanwhile (theirs lifted by
// its body's pick-up). Handed to its own physics with that speed (the runner's AI went to this game while the skull
// lay loose), it went through the ground at once (~10 m/s) and on down under the field, and the other side's copy
// followed it there. So before its own physics runs: put the game's way (setPosition) where it lies, 0.1 m up, with
// no speed. A skull a body holds is left alone, and so is one at rest ("fixed": it does not fall).
// SAVAGEWIND_COOP_STALHEADFALL=0: off.
static void stal_head_settle(Cpu *c, struct Enemy *e, const char *why) {
    static int on_c = -1;
    if (!stal_head_name(e->name) || !in_guest(e->actor) || !sw_on_c(STALHEADFALL, &on_c)) return;
    if (stal_head_held(c, e->actor)) return;
    uint64_t body = enemy_body_kept(e);
    if (!in_guest(body) || LD64(body) != RIGID_BODY_VT) return;
    uint64_t rb = LD64(body + 0x18);
    if (!in_guest(rb) || LD64(rb + 0x78) != body || (LD32(rb + 0x68) & 0x80000)) return;
    if (!rb_mem) rb_mem = (uint64_t)(uintptr_t)hle_alloc(0x80);
    if (!rb_mem) return;
    float bp[3];
    memcpy(bp, (const void *)(uintptr_t)(body + 0x1a0), 12);
    if (!isfinite(bp[0] + bp[1] + bp[2])) return;
    bp[1] += 0.1f;
    memcpy((void *)(uintptr_t)(rb_mem + 0x50), bp, 12);
    Cpu saved = *c;
    c->x[0] = rb; c->x[1] = rb_mem + 0x50; c->x[2] = 1;
    guest_call(c, A_RB_SET_POSITION);
    *c = saved;
    static const float zero[3] = {0, 0, 0};
    rb_set_linvel(c, rb, zero);
    rb_set_angvel(c, rb, zero);
    LOG("[coop] enemy %s %u: loose skull put where it lies with no speed (%.1f %.1f %.1f) before its own physics runs "
        "(%s)\n", e->name, e->hash, bp[0], bp[1], bp[2], why);
}
static bool stal_skull_hit(Cpu *c, struct Enemy *e) {
    static int on_c = -1;
    if (!ourblade.swing || ourblade.seq == ourblade.seq_hit || !e->skull_off || e->mine || !stal_head_name(e->name) ||
        !in_guest(e->actor) || !sw_on_c(STALSKULLHIT, &on_c))
        return false;
    const float *am = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
    float lo[3] = {am[3], am[7] + SKULL_HIT_LO, am[11]}, hi[3] = {am[3], am[7] + SKULL_HIT_HI, am[11]};
    float best = 1e9f;
    for (int i = 0; i < ourblade.n; i++) {
        float d = seg_seg(ourblade.bb[i], ourblade.tt[i], lo, hi);
        if (d < best) best = d;
    }
    char as[64] = "";
    if (best > SKULL_HIT_R) {
        static unsigned said;
        if (best < 1.5f && said++ < 40)
            LOG("[coop] enemy %s %u: our swing (seq %u) passed %.2f m from our copy of the loose skull\n", e->name,
                e->hash, (unsigned)ourblade.seq, best);
        return false;
    }
    player_as_name(c, e->actor, as, sizeof as);
    ourblade.seq_hit = ourblade.seq;
    LOG("[coop] enemy %s %u: our sword went through our copy of the loose skull (%.2f m, swing %u, our %s, skull AS %s): "
        "our hit\n", e->name, e->hash, best, (unsigned)ourblade.seq,
        look_sent.anim < COOP_ANIM_COUNT ? coop_anim_as[look_sent.anim] : "?", as[0] ? as : "-");
    return true;
}

static void enemies_frame(Cpu *c) {
    hpmax_publish();  // (HPGAUGE, GitHub #118 bug 7: last frame's scaled enemies for the health bar's max life)
    // (dev) `coop flinch <actor hex | 0>`: the partner-hit feedback on that enemy (0: the nearest shared enemy)
    if (flinch_dev_actor && local_in_world() && player_info_ptr()) {
        uint64_t a = flinch_dev_actor;
        flinch_dev_actor = 0;
        const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
        if (a == 1) {
            float best = 40;
            for (int i = 0; i < enemy_count; i++) {
                if (!enemies[i].actor || !enemy_alive(&enemies[i]) || enemies[i].animal) continue;
                const float *m = (const float *)(uintptr_t)(enemies[i].actor + ACTOR_MTX);
                float p[3] = {m[3], m[7], m[11]}, d = dist3(p, me);
                if (d < best) best = d, a = enemies[i].actor;
            }
        }
        if (in_guest(a) && a != 1) {
            if (in_guest(LD64(a + 0x568)) && in_guest(LD64(a + ENEMY_RECEIVER))) enemy_flinch(c, a, 1);
            bool ok = hit_spark_fx(c, a, me);
            LOG("[coop] flinch (dev): %llx '%s': sparks %s\n", (unsigned long long)a, (const char *)(uintptr_t)(a + 0x1c),
                ok ? "emitted" : "NOT emitted");
        } else LOG("[coop] flinch (dev): no enemy\n");
    }
    // (2026-11-20, coop/npc.inc) townspeople: owners and followers first; our entries go into this packet
    // (2026-12-04, coop/roadnpc.inc) the host's road travellers first, then the townspeople
    CoopEnemyDamage npc_out[ROAD_SEND_MAX + NPC_SEND_MAX];
    int npc_n = road_frame(c, plat_now_ns(), npc_out, ROAD_SEND_MAX);
    int road_keep = npc_n < 3 ? npc_n : 3;  // (packet slots kept for the nearest travellers, see below)
    npc_n += npc_frame(c, plat_now_ns(), npc_out + npc_n, NPC_SEND_MAX);
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    // Only a load or an area change drops the pointers (the totals stay). Not the avatar's settle timer: that once
    // made every enemy detach and re-attach every few seconds, and a hit in that gap would not have been counted.
    // A deleted enemy is caught by enemy_alive (the game's handle test) anyway.
    bool placed = last_local.placed_since_ns && plat_now_ns() - last_local.placed_since_ns > 3000000000ull;
    if (!placed || here != enemy_area) {
        for (int i = 0; i < enemy_count; i++) {
            if (enemies[i].ice_held && enemies[i].actor && enemy_alive(&enemies[i]))
                elemfoe_ice_look(c, &enemies[i], false, enemies[i].elem_native & COOP_ENEMY_FROZEN);
            if (enemies[i].following && enemies[i].actor && enemy_alive(&enemies[i])) enemy_ai(&enemies[i], true);
            enemies[i].following = false;
            enemies[i].actor = 0;
            if (elemfoe_on()) elemfoe_frame(c, &enemies[i], 0);
        }
        for (int k = 0; k < FOLLOW_MAX; k++) follow_actor[k] = 0;  // (stale pointers: their memory gets reused)
        chuchu_dead_clear();  // (108) a new area brings its own Chuchus
        enemy_area = here;
        if (!placed) return;
    }
    uint64_t now = plat_now_ns();
    {  // (108) a blood moon brings the night's Chuchus back
        static uint16_t bm_was;
        if (bloodmoon_serial != bm_was) {
            if (bm_was) chuchu_dead_clear();
            bm_was = bloodmoon_serial;
        }
    }
    uint64_t scan_ns = ENEMY_SCAN_NS;
    {  // (108) a close partner: look at the area 4 times as often, so its night pack is seen (and suppressed) at once
        CoopState prs;
        double page = 99;
        const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
        if (me && coop_net_get_remote(&prs, &page) && page < 1.0 && (prs.flags & COOP_FLAG_IN_WORLD)) {
            float dx = prs.pos[0] - me[0], dy = prs.pos[1] - me[1], dz = prs.pos[2] - me[2];
            if (dx * dx + dy * dy + dz * dz < 115.0f * 115.0f) scan_ns = 250000000ull;
        }
    }
    if (now >= enemy_scan_ns) {
        enemy_scan_ns = now + scan_ns;
        walk_actors(c, enemy_name, enemy_seen, NULL);
    }
    spawned_frame(c, now);
    extraenemies_frame(c, now);
    our_blade_frame();  // (STALSKULLHIT)
    bool elem = elemfoe_on() && local_in_world();
    unsigned elem_dev = elem ? elemfoe_dev.kind : 0;
    uint32_t elem_hash = elemfoe_dev.hash;
    if (elem_dev) elemfoe_dev.kind = 0;
    bool local_ev = enemy_local_in_event();
    bool local_busy = enemy_local_busy();
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        if (e->actor && !enemy_alive(e)) {
            LOG("[coop] enemy %s %u gone (own damage %u)\n", e->name, e->hash, e->own);
            // (issue #5, STALRESET; fight test sk_fate3: P1 killed one Stal body, which was wearing the OTHER body's
            // head there; the game removed both bodies and that head, and made both again buried at their spawn spots,
            // while P2's second body fought on, apart for 50 s. Also seen: a following body that fell apart, and a
            // runner's that dug in (GroundEscape) while the other side took it over, came back buried at the spawn
            // spot while the other side's fought on.) A Stal body gone while alive (not dying: that is STALFATE), the
            // other side's loaded: if it comes back within 3 s and over 6 m from where it went, it was reset;
            // enemy_entry tells the other side, whose copy then dies too. SAVAGEWIND_COOP_STALRESET=0: off.
            static int reset_c = -1;
            float rp[3], rr[4];
            double rage = 99, fage = 99;
            char ras[32] = "";
            uint32_t rfl = 0;
            bool rpos = coop_net_remote_enemy_pos(e->hash, rp, rr, &rage, ras, sizeof ras) && rage < ENEMY_FOLLOW_MAX_AGE;
            const char *fate = rpos ? ras : e->mine ? e->own_log_as : "";  // (the runner's AS: theirs, or ours)
            e->gone_ns = 0;
            if (stal_body_name(e->name) && e->last > 0 && !e->spawned &&
                coop_net_remote_enemy_flags(e->hash, &rfl, &fage) && fage < 3.0 && (rfl & COOP_ENEMY_LOADED) &&
                strcmp(fate, "Die") && strcmp(fate, "DeadCheckWait") && sw_on_c(STALRESET, &reset_c)) {
                float zero[3] = {0, 0, 0};
                actor_dist(e->actor, zero, e->gone_pos);
                e->gone_ns = now;
            }
            if (e->spawned && !e->native && e->last <= 0) e->dead = true;
            if (chuchu_on() && chuchu_name(e->name) && !e->spawned && e->last <= 0) chuchu_mark_dead(e->hash);
            // (probe w2b: a copy of a far squirrel was deleted by the game itself ~1 s after each creation and made
            // again at once, in a loop: a copy the game removes quickly waits 30 s before the next try, else 5 s)
            if (e->spawned && !e->native &&
                !(stalsync2_on() && stal_body_name(e->name)))  // (108, BUG #4) a dismantled follower Stal retries fast
                e->retry_ns = now + (now - e->born_ns < 10000000000ull ? 30000000000ull : 5000000000ull);
            else if (e->spawned && !e->native)
                e->retry_ns = now + 750000000ull;
            e->actor = 0;
            e->following = false;
        }
        if (e->actor) {
            if (stal_skull_hit(c, e)) ST32(e->actor + ENEMY_LIFE, 0);  // (STALSKULLHIT: counted just below)
            if (e->skulldie_ns && now - e->skulldie_ns > 1500000000ull) {  // (STALSKULLDIE, below: did it die?)
                char das[64] = "";
                player_as_name(c, e->actor, das, sizeof das);
                e->skulldie_ns = 0;
                if (strcmp(das, "Die")) {
                    LOG("[coop] enemy %s %u: the broken skull did not die here (AS %s, life %d): removed\n", e->name,
                        e->hash, das[0] ? das : "-", (int32_t)LD32(e->actor + ENEMY_LIFE));
                    stal_head_kill_body(c, e, now);
                    despawn_now(c, e->actor, ACTOR_DELETE_REASON);
                    e->actor = 0, e->following = false, e->last = 0, e->dead = true;
                    continue;
                }
                LOG("[coop] enemy %s %u: the broken skull dies here (AS Die)\n", e->name, e->hash);
            }
            if (e->stalgone_ns && now - e->stalgone_ns > 2500000000ull) {  // (STALSKULLDIE, STALFATE below)
                e->stalgone_ns = 0;
                LOG("[coop] enemy %s %u: removed (the other side's died for good; ours had no skull to die with)\n",
                    e->name, e->hash);
                despawn_now(c, e->actor, ACTOR_DELETE_REASON);
                e->actor = 0, e->following = false, e->last = 0, e->dead = true;
                continue;
            }
            int32_t life = (int32_t)LD32(e->actor + ENEMY_LIFE);
            // (STALPAD, enemies.inc stal_unpad) a padded Stal body: its real life; the real life goes back into the
            // game once the copy is ours or no longer follows (a hit that took it to 0 at that moment is dropped)
            if (stal_body_name(e->name) && e->last > 100000)  // (STALPAD: never a padded value as the last life)
                e->last = e->base > 0 && e->base <= 100000 ? e->base : 1;
            if (stal_body_name(e->name) && life > STAL_PAD / 2) {
                life = stal_unpad(life);
                if (e->mine || !e->following || !stalpad_on()) {
                    if (life <= 0) life = e->last > 0 ? e->last : 1;
                    ST32(e->actor + ENEMY_LIFE, (uint32_t)life);
                    LOG("[coop] enemy %s %u: back to its real life %d (%s)\n", e->name, e->hash, life,
                        e->mine ? "we run it now" : "no longer following");
                }
            }
            // (STALNOXEYE, 2026-12-05, GitHub #35: Hyrule Castle's Lockup Stalnox was missing on the guest's screen
            // and its Hylian Shield chest already there.) A Stalnox body's life mirrors its eye; while the eye is out
            // (AS DamageNoEye) the game holds the body at life 1 and gives it the eye's life back on CatchEye. The
            // runner counted each drop to 1 as its own damage (396 -> 1: "own damage 999" at the first eye-out), so
            // the partner's following copy got life 0 long before the real death: it died there, and its DeadUp link
            // made the chest. Life 1 with the eye out is "no change" here: the last real life is kept until the body
            // has a life again (the eye's damage then counts) or dies (1 -> 0 counts the rest), and no life is written
            // onto a copy whose eye is out. SAVAGEWIND_COOP_STALNOXEYE=0: off.
            static int snx_c = -1;
            bool snx_eyeout = false;
            if (stalnox_body_name(e->name) && life == 1 && e->base > 1 && e->last > 1 &&
                sw_on_c(STALNOXEYE, &snx_c)) {
                if (!e->snx_eyeout) LOG("[coop] enemy %s %u: its eye is out (life 1): its life %d is kept, no damage\n",
                                        e->name, e->hash, e->last);
                snx_eyeout = true;
                life = e->last;
            }
            e->snx_eyeout = snx_eyeout;
            // (FARDEATH, enemies.inc fardead_add) the partner killed it far away; now set up here: it dies here too
            // (only while its flag is still set: a blood moon clears it and the enemy lives again)
            char fdflag[96];
            if (life > 1 && !e->spawned && (fardead_take(e->hash) || sk_dead(e->hash)) &&
                snprintf(fdflag, sizeof fdflag, "MainField_%s_%u", e->name, e->hash) > 0 && gdt_get_bool(fdflag) == 1) {
                LOG("[coop] enemy %s %u: the partner killed it far away; set up here now (life %d): it dies here too\n",
                    e->name, e->hash, life);
                ST32(e->actor + ENEMY_LIFE, 0);
                continue;
            }
            if (chuchu_on() && chuchu_name(e->name) && !e->spawned && life <= 0) chuchu_mark_dead(e->hash);
            // A just-created enemy can still read life 1 until the game sets its real life: the full life is the
            // highest seen, so a late initialisation only raises it (it once cut a fresh Bokoblin from 13 to 1).
            if (life > e->base && life <= 100000) {
                if (e->base) LOG("[coop] enemy %s %u full life %d -> %d\n", e->name, e->hash, e->base, life);
                e->base = life;
                e->last = life;
                e->raw = life, e->hp_pct = 0;  // (ENEMYHP) the game's own full life: raise it again below
            }
            // (ENEMYHP) more life with more players (enemies.inc enemy_hp_scale); not while a new copy settles
            if (!(e->spawned && !e->native && now - e->born_ns < 1500000000ull)) enemy_hp_scale(e, &life);
            // (0.1.1, split-screen playtest 2026-11-26: enemies dead on one screen were still alive on the
            // other.) A Stalkoblin falls apart at life 0 and gets up again with its full life while its head lives;
            // the damage totals never go down, so every time it got up the partner's old damage was written again
            // (P2's log: "hit by the other player: life 1 -> 0" ~20 times) and it stayed in pieces there. Back from
            // 0 to life: a new life, both totals count from now. SAVAGEWIND_COOP_REVIVE=0: off.
            // (one world, split test 5 2026-12-02: a Bokoblin P1 killed far from P2 was alive again in P2's game:
            // P2 attached it, the partner's damage went in as a hit and set last = 0 before the game applied it, and
            // the next frame (life still full) read as "got up again", erasing that damage.) Only a life the game
            // itself showed at 0 can get up again.
            static int revive_c = -1;
            if (life <= 0) e->life0_seen = true;
            if (e->last == 0 && life > 0 && e->base > 0 && e->life0_seen && !e->apart_ns &&
                !(stalsync2_on() && stal_body_name(e->name) && e->inject_ns) &&
                sw_on_c(REVIVE, &revive_c)) {
                e->life0_seen = false;
                e->own_base = e->own, e->remote_base = coop_net_remote_damage(e->hash);
                if (stalsync2_on() && stal_body_name(e->name)) e->applied_remote = e->remote_base;
                e->last = life;
                LOG("[coop] enemy %s %u got up again: life %d (a new life: earlier damage no longer counts)\n",
                    e->name, e->hash, life);
            }
            int32_t prev_life = e->last;
            // (issue #5, STALFATE, 2026-11-28) A following Stal body has a frozen AI, so our own player's hit killed it
            // outright (no falling apart): it came back as a new buried copy at its spawn spot while the runner's
            // fought on. It keeps its life here; the hit still counts (sent), the runner's game gets it (STALHIT) and
            // decides: fall apart (this copy plays that) or die for good (shared below). SAVAGEWIND_COOP_STALFATE=0: off.
            static int stalfate_c = -1;
            bool stal_fate = stal_body_name(e->name) && sw_on_c(STALFATE, &stalfate_c);
            bool stal_keep = stal_fate && life <= 0 && prev_life > 0 && !e->mine && e->following;
            // (STALNIGHT) If the local copy's game forces life=0 every frame (e.g. its head died locally), don't
            // increment e->own or spam logs on consecutive frames; wait for >= 0.25 s of normal life > 0 between hits.
            bool stal_loop = stal_keep && stalnight_on() && e->stal_keep_last_ns &&
                             now - e->stal_keep_last_ns < 250000000ull;
            // (FIREONCE, 2026-12-02, probe_combatgap: two camp Bokoblins at 13 life died with no attack: both games
            // burned them, 7 each, and each counted the other's 7 on top: 14.) Burn damage on a copy that follows is
            // the runner's to count (its game burns it too, or gets the burn sent); our own hit (an attack or a shot
            // in the last 1.5 s) still counts. SAVAGEWIND_COOP_FIREONCE=0: off.
            static int fireonce_c = -1;
            static uint64_t our_attack_ns;
            if (pvp_attack_anim(look_sent.anim) || look_sent.anim == COOP_ANIM_BOW_SHOOT ||
                look_sent.anim_upper == COOP_ANIM_UPPER_BOW_SHOOT || look_sent.anim_upper == COOP_ANIM_UPPER_THROW)
                our_attack_ns = now;
            // (HITKIND) a hit our own player's attack leaves in the receiver of a copy the other game runs (it is
            // there for the one frame the game takes it): kept, sent with the damage it adds (enemy_entry)
            // (dev: SAVAGEWIND_COOP_HITKIND_ANY=1: also without an attack of ours, for a probe's injected hit)
            static int hk_any = -1;
            if (hk_any < 0) hk_any = sw_on(HITKIND_ANY);
            if (!e->mine && (hk_any || (our_attack_ns && now - our_attack_ns < 1500000000ull)) && hitkind_on()) {
                uint64_t hrcv = LD64(e->actor + ENEMY_RECEIVER);
                if (in_guest(hrcv) && (int32_t)LD32(hrcv + 0x44) > 0 && LD32(hrcv + 0x54) < 32) {
                    uint32_t pw = LD32(hrcv + 0x7c);
                    e->hk_kind = (uint8_t)LD32(hrcv + 0x54), e->hk_pow = (uint8_t)(pw > 31 ? 31 : pw);
                    e->hk_seen_ns = now;
                }
            }
            if (life < e->last && !e->mine && e->following && !stal_keep &&
                (now - our_attack_ns > 1500000000ull || !our_attack_ns) &&
                ((e->elem_native | e->elem_remote) & COOP_ENEMY_BURNING || fire_burning(fire_chem(c, e->actor))) &&
                sw_on_c(FIREONCE, &fireonce_c)) {
                LOG("[coop] enemy %s %u: burn damage on the following copy (life %d -> %d): the runner counts it\n",
                    e->name, e->hash, e->last, life);
                ST32(e->actor + ENEMY_LIFE, (uint32_t)e->last);
                life = e->last;
            }
            // (COPYBUMP, sims 2026-12-04, HITWATCH + FNPROF) The "ghost hit" that killed following copies with nobody
            // attacking (since 0.3.0) is the game's contact damage: the receiver's update
            // (f_7000b89c6c, call site 0x7000b8a140, kind 4 at +0x5c) asks f_7000b8b458, which reads the damage
            // from the contact record at actor+0x708 (+0 a link {proc unit, id} to the actor touching it). In every
            // ghost caught (s3: 400 frames) that actor was another following copy 1-2.5 m away: we place copies by
            // writing their body's position (enemy_reapply), so two of them get pushed into each other, which the game
            // counts as a hit (types 2, 0xf, 0x15, 0x1e: 4 to all their life). In the game that runs them the AI keeps
            // them apart. So a contact hit pending on a following copy from another enemy is reset before the game
            // applies it (as it leaves a consumed one); a contact hit from anything else (a boulder, a crate, Link) is
            // kept. SAVAGEWIND_COOP_COPYBUMP=0: off.
            static int copybump_c = -1;
            uint64_t brcv = LD64(e->actor + ENEMY_RECEIVER), brec = LD64(e->actor + ENEMY_CONTACT);
            if (!e->mine && e->following && in_guest(brcv) && LD32(brcv + 0x40) && LD32(brcv + 0x5c) == 4 &&
                in_guest(brec) && !stal_body_name(e->name) && !stal_head_name(e->name) &&
                sw_on_c(COPYBUMP, &copybump_c)) {
                uint64_t bu = LD64(brec), ba = in_guest(bu) && LD32(bu + UNIT_ID) == LD32(brec + 8) ? LD64(bu + UNIT_ACTOR) : 0;
                const struct Enemy *by = NULL;
                for (int k = 0; ba && ba != e->actor && k < enemy_count && !by; k++)
                    if (enemies[k].actor == ba) by = &enemies[k];
                if (by) {
                    static uint64_t log_ns;
                    if (now - log_ns > 1000000000ull)
                        LOG("[coop] enemy %s %u: a contact hit (%d) from %s %u pending on the following copy: dropped\n",
                            e->name, e->hash, (int32_t)LD32(brcv + 0x44), by->name, by->hash), log_ns = now;
                    ST32(brcv + 0x40, 0), ST32(brcv + 0x44, 0), ST32(brcv + 0x50, 0xffffffffu);
                    ST32(brcv + 0x54, 0xffffffffu), ST32(brcv + 0x5c, 0xffffffffu), ST32(brcv + 0x7c, 0);
                    ST32(brcv + 0x8c, 0);
                }
            }
            // (DOWNLIFE, GitHub #95 "dark enemy": a copied knock-down went in the same frame as the partner's damage
            // write, so the game's 1-damage knock took 1 from the written life: "apart here: life 3 -> 2", and the copy
            // stayed 1 below the owner for good; the kill here then sent 2 to an owner at 3.) On a copy knocked down
            // here, a drop that is not our player's hit (no attack of ours in 1.5 s) is the game's knock: the life is
            // given back (the owner's damage still comes as writes). Our player's hit while it lies there counts as
            // ours (sent). SAVAGEWIND_COOP_DOWNLIFE=0: off (not sent, not given back, as before).
            static int downlife_c = -1;
            bool downlife = false;
            if (life < e->last && e->apart_ns && !e->mine && e->down_copy && !stal_body_name(e->name) &&
                sw_on_c(DOWNLIFE, &downlife_c)) {
                downlife = true;
                bool ours = our_attack_ns && now - our_attack_ns < 1500000000ull;
                int32_t back = ours ? (e->down_plus_ns && (int64_t)(now - e->down_plus_ns) < 500000000ll ? 1 : 0) : e->last - life;
                if (back > e->last - life) back = e->last - life;
                e->down_plus_ns = 0;
                if (back > 0) {
                    ST32(e->actor + ENEMY_LIFE, (uint32_t)(life + back));
                    LOG("[coop] enemy %s %u: knocked down here: life %d -> %d is the game's knock, not a hit: %d given "
                        "back (DOWNLIFE)\n", e->name, e->hash, e->last, life, back);
                    life += back;
                }
            }
            if (life < e->last && e->apart_ns && !e->mine && (stal_body_name(e->name) || (e->down_copy && !downlife))) {
                // (STALAPART, below) the game's own knock-apart hit on a copy that falls apart here, not our player's:
                // not sent (it would knock the runner's again while it is in pieces)
                LOG("[coop] enemy %s %u: apart here: life %d -> %d (the knock-apart hit here: not sent)\n", e->name,
                    e->hash, e->last, life);
            } else if (life < e->last && !stal_loop) {
                e->own += (uint32_t)(e->last - life);
                e->hurt_ns = now;
                if (e->following) e->react_ns = now;  // (HITREACT, enemy_follow: the owner's reaction starts again)
                LOG("[coop] enemy %s %u hit here: life %d -> %d (own damage %u)\n", e->name, e->hash, e->last, life,
                    e->own);
                if (e->hk_seen_ns && now - e->hk_seen_ns < 150000000ull && hitkind_on()) {
                    e->hk_send_ns = now;
                    LOG("[coop] enemy %s %u: our hit was kind %u power %u: sent (HITKIND)\n", e->name, e->hash,
                        e->hk_kind, e->hk_pow);
                }
                if (life <= 0) e->erag_killed_ns = now;  // (ENEMYRAG: its real throw is here)
                // (KILLPASS, GitHub #95: our hit killed our copy, life 2 -> 0, but the totals left the owner's at 1:
                // dead here, alive and fighting there) A hit that kills our copy kills the enemy: our total grows by
                // what the shared totals still leave, so the other games reach 0 too. Not Stal (their life is not
                // their fate). SAVAGEWIND_COOP_KILLPASS=0: off.
                static int killpass_c = -1;
                if (life <= 0 && e->last > 0 && e->base > 1 && !strstr(e->name, "Stal") &&
                    sw_on_c(KILLPASS, &killpass_c)) {
                    uint32_t kr = coop_net_remote_damage(e->hash);
                    int64_t left = (int64_t)e->base - (e->own - e->own_base) -
                                   (kr - (kr >= e->remote_base ? e->remote_base : kr));
                    if (left > 0) {
                        e->own += (uint32_t)left;
                        LOG("[coop] enemy %s %u: our hit killed it here; the shared totals left it %lld: sent as ours too "
                            "(own damage %u, KILLPASS)\n", e->name, e->hash, (long long)left, e->own);
                    }
                }
                // (2026-12-01) our hit killed a Stal head we only follow: the game does not run its head death with
                // the AI off, so remove the copy here; the hit (own damage) goes to the side that runs it.
                if (stalsync2_on() && stal_head_name(e->name) && life <= 0 && !e->mine) {
                    LOG("[coop] enemy %s %u: our hit killed the followed head: removed here\n", e->name, e->hash);
                    e->skullbroke_ns = now;
                    stal_head_kill_body(c, e, now);
                    despawn_now(c, e->actor, ACTOR_DELETE_REASON);
                    e->actor = 0, e->following = false, e->last = 0, e->dead = true;
                    continue;
                }
            }
            if (life <= 0 && prev_life > 0 && !stal_keep) enemy_death_share(c, e);
            if (stal_keep) {
                ST32(e->actor + ENEMY_LIFE, (uint32_t)prev_life);
                life = prev_life;
                e->stal_keep_last_ns = now;
                if (!stal_loop)
                    LOG("[coop] enemy %s %u: our hit on the following copy goes to the side that runs it (kept at life %d)\n",
                        e->name, e->hash, life);
            }
            // (STALPAD) a set-up Stal body that follows holds STAL_PAD + its life, so our next hit never kills it here
            if (stal_fate && stalpad_on() && e->following && !e->mine && life > 0 && life <= 100000 &&
                enemy_body(e->actor) && (int32_t)LD32(e->actor + ENEMY_LIFE) != STAL_PAD + life) {
                static uint64_t said_pad_ns;
                if (now - said_pad_ns > 5000000000ull) {
                    said_pad_ns = now;
                    LOG("[coop] enemy %s %u: following copy padded (life %d + %d): our hits can't kill it here\n",
                        e->name, e->hash, life, STAL_PAD);
                }
                ST32(e->actor + ENEMY_LIFE, (uint32_t)(STAL_PAD + life));
            }
            e->last = life;
            // A copy we just created reads life 1 until the game sets its real life: with the peer's damage applied
            // to that it died at once (seen: "life 1 -> 0", then "full life 1 -> 13"). No life writes for 1.5 s
            // (it still follows). Also defer while a dormant underground Chuchu (life 1, no body) waits for chuchu_rise
            // and the other side still reports it alive.
            bool settling = e->spawned && !e->native && now - e->born_ns < 1500000000ull;
            if (!settling && chuchu_on() && chuchu_name(e->name) && !e->spawned && life == 1 && !enemy_body(e->actor)) {
                float cp[3], crot[4];
                double cage = 99;
                char cas[32] = "";
                if (coop_net_remote_enemy_pos(e->hash, cp, crot, &cage, cas, sizeof cas) && cage < ENEMY_FOLLOW_MAX_AGE &&
                    cas[0] && strcmp(cas, "Die"))
                    settling = true;
            }
            // (DORMANT, 2026-12-01, 3-player session) The game creates a far enemy in two steps: first an actor with
            // life 1 and no physics body, set up (life 13, body) only when a player comes near ("full life 1 -> 13";
            // many dev logs have Bokoblins that stayed at 1/1 because no one went near). Player 1 had two camp
            // Bokoblins stuck in that first step (attached during an event, never followed: no body) while the others
            // had 13/13: the partner's first hit of 3 then killed player 1's copy ("life 1 -> 0") while it lived on in
            // the other games. The real full life is not known here, so no life writes until the game sets it up
            // (then base rises and the totals apply). SAVAGEWIND_COOP_DORMANT=0: off.
            static int dormant_c = -1;
            if (!settling && !e->spawned && !e->animal && e->base <= 1 && life <= 1 && !chuchu_name(e->name) &&
                !stal_body_name(e->name) && !stal_head_name(e->name) &&
                sw_on_c(DORMANT, &dormant_c) && !enemy_body(e->actor)) {
                settling = true;
                uint32_t rd = coop_net_remote_damage(e->hash);
                // (DORMANTKILL, 2026-12-02, 3-player split playtest: player 3 killed a camp Bokoblin, 13 damage, that
                // the host and player 2 still had at this first step; their copies never got set up, so the kill
                // waited for ever and the Bokoblin lived on in their games.) The full life is known after all: the
                // enemy's own General.Life (coop_enemy_power.txt, third column) or the full life a set-up enemy of
                // the same kind has here, scaled like enemy_hp_scale. When the players' damage reaches it, the
                // enemy is dead in the game that ran it: the totals are applied below (life 0, the game's death).
                // A smaller damage still waits. SAVAGEWIND_COOP_DORMANTKILL=0: off.
                static int dkill_c = -1;
                int64_t dmg = (int64_t)(e->own - e->own_base) + (rd >= e->remote_base ? rd - e->remote_base : rd);
                if (dmg > 0 && sw_on_c(DORMANTKILL, &dkill_c)) {
                    int64_t full = enemy_table_life(e->name);
                    if (full <= 1)
                        for (int k = 0; k < enemy_count; k++)
                            if (k != i && enemies[k].raw > full && !strcmp(enemies[k].name, e->name)) full = enemies[k].raw;
                    if (full > 1) {
                        full = full * enemy_hp_pct() / 100;
                        if (full < 1) full = 1;
                        if (dmg >= full) {
                            settling = false;
                            e->base = (int32_t)(full > 100000 ? 100000 : full);
                            e->hp_pct = enemy_hp_pct();  // (enemy_hp_scale: this base is already scaled)
                            LOG("[coop] enemy %s %u: not set up here yet, but the damage %lld reached its full life %lld: "
                                "it dies here too\n", e->name, e->hash, (long long)dmg, (long long)full);
                        }
                    }
                }
                if (settling && rd > e->applied_remote && !e->dormant_said) {
                    e->dormant_said = true;
                    LOG("[coop] enemy %s %u: not set up here yet (life 1, no body): the other player's damage %u waits\n",
                        e->name, e->hash, rd);
                }
            }
            uint32_t remote = coop_net_remote_damage(e->hash);
            if (e->remote_known && remote > e->applied_remote) e->peer_hit_ns = now;  // (aggro: the peer hit it)
            if (e->remote_known && remote > e->applied_remote && e->following) e->react_ns = now;  // (HITREACT, enemy_follow)
            if (!e->remote_known) {
                e->hitfx_remote = remote;
                if (stalsync2_on() && stal_body_name(e->name)) e->applied_remote = remote;
            }
            e->remote_known = true;
            // Who runs it, decided before the life below (aggro, 2026-11-14): when the guest's hit hands the enemy to
            // the guest this frame, the host writes the life instead of injecting a hit (the guest's game plays the
            // reaction, enemy_kick), so the hit is not shown twice.
            if (e->spawned) e->mine = e->native;  // (the native side always runs a run-time enemy)
            else enemy_owner(c, e, now, local_busy);
            int64_t target = (int64_t)e->base - (e->own - e->own_base) - (remote - (remote >= e->remote_base ? e->remote_base : remote));
            if (target < 0) target = 0;
            // (PEERKILL, gate.inc world_event) the partner's game said it died there right after their hit: dead here too
            bool peer_kill = false;
            if (e->peer_dead_ns && target > 0 && life > 0 && !settling) {
                peer_kill = true;
                target = 0;
            }
            // (0.1.1, STALBODY) A Stal body's life is not its fate: it falls apart at 0 and gets up while its head
            // lives, and dies for good when the HEAD dies (playtest: a spin attack killed both heads, then both
            // bodies went 1 -> 0). The heads are shared enemies of their own, so the partner's body damage is not
            // copied: writing it re-killed a body whose head still lived here, and REVIVE alone then got up a body
            // the partner had really killed. Each game's body follows its own head. SAVAGEWIND_COOP_STALBODY=0: off.
            static int stalbody_c = -1;
            bool stal_body = stal_body_name(e->name) && sw_on_c(STALBODY, &stalbody_c);
            // (issue #5, STALHIT, probe_stalkill 2026-11-28) But the side that does not run a body kills its copy with
            // its own sword, and the runner's never fell: the killer's game got a new buried copy waiting for its head
            // (StalEnemyNoHeadWait) at the spawn spot while the runner's fought on. So the runner gets the partner's
            // new body damage as a received hit (never a life write): its game makes it fall apart itself, the other
            // side's copy plays that, and both pull together. SAVAGEWIND_COOP_STALHIT=0: off.
            // Only a body that is up (a buried one has no body to break).
            // (STALFATE) Death is shared: when the runner's body dies for good (AS Die; solo probe_stalsolokill: the
            // game then removes body + head and puts a new buried pair at the spawn spot, which stays down a long
            // time), ours dies too, the game's way (its own AI on, life 0), so both sides get that buried pair.
            float dp[3], drot[4];
            double dage = 99;
            char das[32];
            // (probe sk_head2: both sides ran the body after a fight hand-over; the killer's died (AS Die) and ours,
            // "ours" too, fought on 25 m apart: also when we run it - a side that sends its AS runs it as well.)
            if (stal_fate && life > 0 && !settling &&
                coop_net_remote_enemy_pos(e->hash, dp, drot, &dage, das, sizeof das) && dage < ENEMY_FOLLOW_MAX_AGE &&
                !strcmp(das, "Die") && (enemy_body(e->actor) || (stalnight_on() && e->spawned && !e->native)) &&
                (!stalnight_on() || now - e->stalkill_ns > 2000000000ull) && !e->stalgone_ns) {
                e->stalkill_ns = now;
                // (STALSKULLDIE, probe_stalskull dev-1203-203502: the runner's died with its broken skull; ours, in
                // pieces with no skull on it here, got life 0 with its AI on and simply got up again, twice, then
                // fought on headless.) A copy with no skull on it can't die by its life: it keeps following (it plays
                // their Die) and is removed 2.5 s later, as the game removes theirs. SAVAGEWIND_COOP_STALSKULLDIE=0: off.
                static int gone_c = -1;
                if (!stal_linked_head(c, e->actor) && sw_on_c(STALSKULLDIE, &gone_c)) {
                    e->stalgone_ns = now;
                    LOG("[coop] enemy %s %u: the other side's died for good (AS Die); ours has no skull here: it plays "
                        "that and goes in 2.5 s\n", e->name, e->hash);
                    continue;
                }
                enemy_ai(e, true);
                e->following = false;
                if (stalnight_on() && e->spawned && !e->native) {
                    // (STALNIGHT) Writing life=0 on a run-time copy loops ("dies too / got up again" every frame):
                    // despawn the copy (and its paired local head, if any) and mark it dead.
                    despawn_now(c, e->actor, ACTOR_DELETE_REASON);
                    e->actor = 0, e->dead = true, e->last = 0;
                    uint32_t hid = stal_head_id(e->hash);
                    for (int h = 0; h < enemy_count; h++) {
                        struct Enemy *he = &enemies[h];
                        if (he->hash == hid && he->actor && enemy_alive(he)) {
                            enemy_ai(he, true);
                            he->following = false;
                            despawn_now(c, he->actor, ACTOR_DELETE_REASON);
                            he->actor = 0, he->last = 0;
                        }
                    }
                    LOG("[coop] enemy %s %u: the other side's died for good (AS Die): run-time copy removed\n",
                        e->name, e->hash);
                    continue;
                }
                e->stalhit_ns = now;  // (enemy_follow leaves it alone a while)
                ST32(e->actor + ENEMY_LIFE, 0);
                e->last = 0;
                LOG("[coop] enemy %s %u: the other side's died for good (AS Die): ours dies too\n", e->name, e->hash);
            }
            // (STALRESET) the other side's copy was reset by the game (enemies_frame gone/attach) while ours is up:
            // ours dies too, the same way, so both get the buried pair at the spawn spot.
            uint32_t sfl = 0;
            double sage = 99;
            if (stal_fate && life > 0 && !settling && coop_net_remote_enemy_flags(e->hash, &sfl, &sage) && sage < 1.5 &&
                (sfl & COOP_ENEMY_STALRESET) && enemy_body(e->actor) && now - e->stalkill_ns > 15000000000ull &&
                !(e->stalreset_ns && now - e->stalreset_ns < 15000000000ull)) {
                e->stalkill_ns = now;
                if (!e->mine) {
                    enemy_ai(e, true);
                    e->following = false;
                    e->stalhit_ns = now;
                }
                ST32(e->actor + ENEMY_LIFE, 0);
                e->last = 0;
                LOG("[coop] enemy %s %u: the other side's was reset by the game: ours dies too (%s)\n", e->name, e->hash,
                    e->mine ? "we run it" : "the other side runs it");
            }
            // (STALAPART v2, 2026-12-03) The runner's body fell apart (AS BlownOff). A copy that follows only plays the
            // AS names it is sent, so ours stood frozen in the first BlownOff pose with its skull on (user's split-screen
            // shot 2026-12-03): the collapse, the skull throw and getting up again are the game's StalEnemyBlownOff
            // action, which only runs in the body's own AI. So ours gets its AI back and the same real knock-apart hit
            // the runner's got (STALKNOCK): the game collapses it here and throws its skull here too. Its skull runs on
            // its own AI for a moment (enemy_follow), then follows theirs; ours gets up on its own and follows again
            // once both are back together. The hit waits for the copy's damage receiver (made once its AI runs). Only
            // a body whose skull is on here (a hit on one in pieces kills it for good); the life it loses here is the
            // game's own hit, not sent (above). SAVAGEWIND_COOP_STALAPART=0: off.
            if (stal_body && e->apart_ns && (e->mine || !stalapart_on())) {
                e->apart_ns = 0, e->apart_pending = false, e->apart_took = false;
                LOG("[coop] enemy %s %u: apart here ends: we run it now\n", e->name, e->hash);
            }
            if (stal_body && !e->mine && !settling && e->actor && stalapart_on()) {
                float ap[3], arot[4];
                double aage = 99;
                char aas[32] = "", las[64] = "";
                bool afresh = coop_net_remote_enemy_pos(e->hash, ap, arot, &aage, aas, sizeof aas) &&
                              aage < ENEMY_FOLLOW_MAX_AGE;
                player_as_name(c, e->actor, las, sizeof las);
                if (e->following && !e->apart_ns) {  // (the link ours holds its skull by: kept, to put it back below)
                    uint64_t held = stal_linked_head(c, e->actor);
                    for (int h = 0; held && h < enemy_count; h++)
                        if (enemies[h].actor == held && stal_head_name(enemies[h].name)) {
                            if (stal_link_copy(c, e->actor, enemies[h].keep_link))
                                enemies[h].keep_body = e->actor, enemies[h].keep_ns = now;
                            break;
                        }
                }
                if (e->apart_ns) {
                    double t = (double)(now - e->apart_ns) / 1e9;
                    if (strncmp(e->apart_as, las, sizeof e->apart_as - 1)) {
                        LOG("[coop] enemy %s %u: apart here: own AS %s (was %s), theirs %s, %.1f s\n", e->name, e->hash,
                            las, e->apart_as[0] ? e->apart_as : "-", afresh ? aas : "-", t);
                        snprintf(e->apart_as, sizeof e->apart_as, "%s", las);
                    }
                    if (e->apart_pending && enemy_inject_knock(e->actor, 5)) {
                        e->apart_pending = false;
                        LOG("[coop] enemy %s %u: apart here: the knock-apart hit went in after %.2f s\n", e->name,
                            e->hash, t);
                    }
                    if (!e->apart_pending && stal_busy_as(las)) e->apart_took = true;
                    // (STALAPARTRETRY, 2026-12-04; user's split test 2026-12-03: twice the copy's own AS stayed
                    // DoubleAttack / Catch and the knock never took) Not taken yet: the same hit again every 0.25 s up
                    // to 1.2 s, never once the body is in pieces (a second knock on a pile kills it). The receiver
                    // words are logged per try (what the game left there). SAVAGEWIND_COOP_STALAPARTRETRY=0: off.
                    static int retry_c = -1;
                    if (!e->apart_pending && !e->apart_took && t < 1.2 && !stal_busy_as(las) && life > 0 &&
                        now - e->apart_try_ns > 250000000ull && sw_on_c(STALAPARTRETRY, &retry_c)) {
                        uint64_t rcv = LD64(e->actor + ENEMY_RECEIVER);
                        if (!e->apart_try_ns) {
                            e->apart_try_ns = now;  // (the first try was the hit itself: wait 0.25 s from here)
                        } else if (in_guest(rcv)) {
                            LOG("[coop] enemy %s %u: apart here: knock not taken after %.2f s (AS %s; receiver +44 %u "
                                "+48 %u +54 %#x +5c %u +7c %u +8c %#x): again\n", e->name, e->hash, t, las,
                                LD32(rcv + 0x44), LD32(rcv + 0x48), LD32(rcv + 0x54), LD32(rcv + 0x5c),
                                LD32(rcv + 0x7c), LD32(rcv + 0x8c));
                            enemy_inject_knock(e->actor, 5);
                            e->apart_try_ns = now;
                        }
                    }
                    const char *end = NULL;
                    if (life <= 0)
                        end = "its life is 0 here";
                    else if (e->apart_pending && t > 1.0)
                        end = "no damage receiver for the knock-apart hit";
                    else if (!e->apart_took && t > 1.5)
                        end = "the knock-apart hit did not take";
                    else if (t > 25.0)
                        end = "25 s";
                    else if (e->apart_took && t > 4.0 && !stal_busy_as(las) && !(afresh && stal_busy_as(aas)))
                        end = "back together";
                    if (end) {
                        if (!e->apart_took) e->apart_skip_ns = now;
                        LOG("[coop] enemy %s %u: apart here ends after %.1f s (%s; own AS %s, theirs %s, skull %s here): "
                            "following again\n", e->name, e->hash, t, end, las, afresh ? aas : "-",
                            stal_linked_head(c, e->actor) ? "on" : "off");
                        e->apart_ns = 0, e->apart_pending = false, e->apart_took = false;
                    }
                } else if (!local_ev && life > 0 && e->following && afresh && !strncmp(aas, "BlownOff", 8) && enemy_body(e->actor) &&
                           !(e->apart_skip_ns && now - e->apart_skip_ns < 10000000000ull)) {
                    // (the skull on ours here: linked; or taken off by hand this frame or the last one (stal_skull,
                    // STALSKULL); or knocked off here by our own player's hit a moment before (probe_stalapart
                    // 2026-12-03: the game here dropped it at once, so the runner's collapse then found ours headless
                    // and only the pose played). Then it is put back first, so that the game's own collapse throws it.)
                    uint64_t hd_actor = stal_linked_head(c, e->actor);
                    struct Enemy *hd = NULL, *kept = NULL;
                    for (int h = 0; h < enemy_count; h++) {
                        struct Enemy *o = &enemies[h];
                        if (!o->actor || !in_guest(o->actor) || !stal_head_name(o->name)) continue;
                        if (hd_actor ? (o->actor == hd_actor) : (o->skull_off && o->skull_body == e->actor)) hd = o;
                        if (!hd_actor && !o->skull_off && o->keep_body == e->actor && now - o->keep_ns < 3000000000ull &&
                            enemy_alive(o))
                            kept = o;
                    }
                    const char *how = "on";
                    if (!hd_actor && hd && stal_part(c, e->actor, false, hd->skull_link)) {
                        how = "put back on first: taken off by hand";
                        hd_actor = stal_linked_head(c, e->actor);
                    } else if (!hd_actor && !hd && kept && !stal_head_held(c, kept->actor) &&
                               stal_part(c, e->actor, false, kept->keep_link)) {
                        hd = kept;
                        how = "put back on first: it fell off here";
                        hd_actor = stal_linked_head(c, e->actor);
                    }
                    if (!hd_actor) {
                        e->apart_skip_ns = now;  // (no new try for 10 s)
                        LOG("[coop] enemy %s %u: the other side's fell apart, ours has no skull here (none on, none "
                            "kept): only the pose plays\n", e->name, e->hash);
                    } else {
                        if (hd && hd->actor == hd_actor) {
                            hd->skull_off = false, hd->skull_body = 0, hd->mtx_follow = false;
                            if (hd->following || (LD8(hd->actor + ENEMY_FLAGS) & ENEMY_SKIP_AI)) {
                                enemy_ai(hd, true);
                                hd->following = false;
                            }
                            hd->apart_ns = now;  // (enemy_follow leaves the thrown skull to the game for 2 s)
                        }
                        enemy_ai(e, true);  // (STALPAD: its real life back first)
                        e->following = false;
                        e->apart_ns = now, e->apart_took = false, e->apart_as[0] = 0, e->apart_try_ns = 0;
                        e->apart_pending = !enemy_inject_knock(e->actor, 5);
                        LOG("[coop] enemy %s %u: the other side's fell apart: the real knock-apart hit here too (%s; "
                            "skull %u %s)\n", e->name, e->hash, e->apart_pending ? "waits for its damage receiver" : "in",
                            hd ? hd->hash : 0, how);
                    }
                }
            }
            // (DOWNCOPY, 2026-12-08, GitHub #91 "enemy hit reactions not shown on the other screen": one player's hit
            // knocked a Bokoblin flat, the other screen showed it standing) A knock-down is AS BlownOff -> DownWait ->
            // DownRecover with the body thrown by the game's physics (probe_knockinj: receiver kind 22 does it). A copy
            // that follows only plays the AS names it is sent (and can miss them: from an idle Hide it stayed on Hide
            // through the runner's knock-down), never the throw. So, as STALAPART does for Stal bodies: when the
            // runner's copy goes BlownOff, ours gets its AI back and the same kind of hit (no damage kept: life +1,
            // a 1-damage knock; that hit is not sent), the game knocks it down here, it gets up on its own and follows
            // again. Not Stal bodies / heads (STALAPART), not animals. SAVAGEWIND_COOP_DOWNCOPY=0: off.
            static int downcopy_c = -1;
            // (DOWNCOPYLATE, 2026-12-12, user's 7:45 clip "pops upright while getting up") probe_fix95 logs: every jerky
            // get-up was a copy that never saw the runner's short BlownOff (packets jumped from QuickSearch to DownWait):
            // it only played the names it was sent, no knock-down of its own, and during DownRecover a pose job turned
            // it 100-150 deg off the runner's facing. The copies that did their own knock-down got up smoothly. So the
            // same knock-down also when the runner already lies in DownWait and ours is not down by itself (its AS is
            // only the one it was sent, or not a Down one). SAVAGEWIND_COOP_DOWNCOPYLATE=0: off.
            #define downcopy_late(their, mine) (downcopylate_on() && !strncmp((their), "DownWait", 8) && \
                (!strncmp((mine), "DownWait", 8) || !(!strncmp((mine), "BlownOff", 8) || !strncmp((mine), "Down", 4))))
            bool downer = !stal_body && !stal_body_name(e->name) && !stal_head_name(e->name) && !e->animal;
            if (e->down_copy && e->apart_ns && (e->mine || !downer)) {
                e->apart_ns = 0, e->apart_pending = false, e->apart_took = false, e->down_copy = false;
                LOG("[coop] enemy %s %u: knock-down here ends: we run it now\n", e->name, e->hash);
            }
            if (downer && !local_ev && !e->mine && !settling && e->actor && sw_on_c(DOWNCOPY, &downcopy_c)) {
                float dp[3], drot[4];
                double dage = 99;
                char das[32] = "", dlas[64] = "";
                bool dfresh = coop_net_remote_enemy_pos(e->hash, dp, drot, &dage, das, sizeof das) &&
                              dage < ENEMY_FOLLOW_MAX_AGE;
                player_as_name(c, e->actor, dlas, sizeof dlas);
                bool own_down = !strncmp(dlas, "BlownOff", 8) || !strncmp(dlas, "Down", 4);
                // (UPLOG, dev 2026-12-12: user video 17-20-01 1:03, the copy stood arms out ~1 s after getting up while the
                // runner's picked its club up) for 3 s after a copied knock-down: its AS and AS layer frames, every frame
                if (e->down_end_ns && now - e->down_end_ns < 3000000000ull) {
                    char fr[160];
                    int n = 0;
                    for (int l = 0; l < 4; l++) {
                        uint64_t rec = as_layer_rec(e->actor, 0, l), tm = rec ? as_layer_time(c, rec) : 0;
                        float f = 0;
                        if (tm) memcpy(&f, (const void *)(uintptr_t)(tm + 4), 4);
                        n += snprintf(fr + n, sizeof fr - n, " L%d %s%.1f", l, tm ? "" : "-", tm ? f : 0.0f);
                    }
                    LOG("[coop] uplog %s %u +%.2f s AS %s theirs %s%s\n", e->name, e->hash, (now - e->down_end_ns) / 1e9, dlas,
                        dfresh ? das : "-", fr);
                }
                if (e->down_copy && e->apart_ns) {
                    double t = (double)(now - e->apart_ns) / 1e9;
                    if (e->apart_pending && enemy_inject_down(e)) {
                        e->apart_pending = false;
                        LOG("[coop] enemy %s %u: knock-down here: the hit went in after %.2f s\n", e->name, e->hash, t);
                    }
                    if (!e->apart_pending && own_down) e->apart_took = true;
                    const char *end = NULL;
                    if (life <= 0)
                        end = "its life is 0 here";
                    else if (e->apart_pending && t > 1.0)
                        end = "no damage receiver for the hit";
                    else if (!e->apart_took && t > (getupfix_on() ? 0.45 : 1.5))
                        end = "the hit did not knock it down";
                    else if (t > 12.0)
                        end = "12 s";
                    // (DOWNBOTH, GitHub #95 "the get-up teleports": ours got up first and followed again while the
                    // owner's still lay there, so it played DownWait / DownRecover a second time and was pulled over)
                    // Up again here AND there. SAVAGEWIND_COOP_DOWNBOTH=0: ours alone, as before.
                    static int downboth_c = -1;
                    bool their_down = dfresh && (!strncmp(das, "BlownOff", 8) || !strncmp(das, "Down", 4));
                    if (!end && e->apart_took && t > 1.0 && !own_down &&
                        !(their_down && sw_on_c(DOWNBOTH, &downboth_c)))
                        end = "up again";
                    // (ERAGUPHOLD, coop/enemyrag.inc) ours holds its own get-up while it draws the runner's: the runner's
                    // is up, so ours is too
                    if (!end && e->apart_took && t > 1.0 && dfresh && !their_down && !strncmp(dlas, "DownRecover", 11) &&
                        eraguphold_on())
                        end = "the runner's is up (ours held its get-up)";
                    if (end) {
                        if (!e->apart_took) e->apart_skip_ns = now;
                        // (GETUPFIX, base1 case B / user video 17-38-46 1:22: the knock went in, life dropped, but the
                        // game kept it running (own AS Run) for 1.5 s with its AI on under the runner's lying pose: the
                        // fidget, then a lie-down 1 s late) after 0.45 s it follows again (AI off) and is drawn like a
                        // standing copy: its AS held, the runner's pose by the bones
                        if (!e->apart_took && getupfix_on()) erag_no_own(e->hash);
                        LOG("[coop] enemy %s %u: knock-down here ends after %.1f s (%s; own AS %s, theirs %s): following "
                            "again\n", e->name, e->hash, t, end, dlas, dfresh ? das : "-");
                        if (e->apart_took) e->down_end_ns = now;  // (DOWNEASE, enemy_follow)
                        if (e->apart_took && getupfix_on() && !strncmp(end, "the runner's is up", 18)) erag_cut(e->hash);
                        e->apart_ns = 0, e->apart_pending = false, e->apart_took = false, e->down_copy = false;
                        // (DOWNDEAD, Salon 2026-12-22) The knock killed our copy although the runner's lives on: it can't
                        // come back to life here, and its "gone" flag would make theirs vanish on its feet. One fate for
                        // both: the life they have left goes to them as damage, so theirs dies the game's way, now.
                        // SAVAGEWIND_COOP_DOWNDEAD=0: off.
                        static int downdead_c = -1;
                        uint32_t kr = coop_net_remote_damage(e->hash);
                        int64_t left = (int64_t)e->base - (e->own - e->own_base) -
                                       (kr - (kr >= e->remote_base ? e->remote_base : kr));
                        if (dfresh && strncmp(das, "Die", 3) && strncmp(das, "Dead", 4) && left > 0 && e->base > 1 &&
                            (life <= 0 || !strncmp(dlas, "Die", 3) || !strncmp(dlas, "Dead", 4)) &&
                            sw_on_c(DOWNDEAD, &downdead_c)) {
                            e->own += (uint32_t)left;
                            LOG("[coop] enemy %s %u: it died here of the copied knock-down, theirs has %lld left: sent, dead "
                                "for both (own damage %u, DOWNDEAD)\n", e->name, e->hash, (long long)left, e->own);
                            ST32(e->actor + ENEMY_LIFE, 0);
                            life = 0, e->last = 0;
                            enemy_death_share(c, e);
                        }
                    }
                } else if (!e->apart_ns && life > 0 && e->following && dfresh &&
                           (!strncmp(das, "BlownOff", 8) ? !own_down : downcopy_late(das, dlas)) &&
                           !(e->apart_skip_ns && now - e->apart_skip_ns < 5000000000ull)) {
                    enemy_ai(e, true);
                    e->following = false;
                    e->down_copy = true, e->apart_ns = now, e->apart_took = false, e->apart_as[0] = 0;
                    e->apart_pending = !enemy_inject_down(e);
                    LOG("[coop] enemy %s %u: the other side's was knocked down: the same knock here (%s)\n", e->name,
                        e->hash, e->apart_pending ? "waits for its damage receiver" : "in");
                }
            }
            static int stalhit_c = -1;
            bool advance_applied = true;
            // (STALPILEHIT, 2026-12-04, user's split test 2026-12-03 round 2) A partner's hit on a body we run that lies in
            // pieces, is getting up, dies, or still has a hit of the game's own waiting in its receiver (+0x44 is reset
            // by the game the frame after a hit), or whose skull broke a moment ago: no injected knock-apart hit. A swing
            // that broke a skull also struck its bone pile, and that injected hit replaced the game's own "skull died"
            // hit, so the body got up headless and fought on. A hit on a pile only hurries its getting up in the game
            // (STALPILE, removed), so it is dropped; a pending game hit is waited for (the next frame tries again).
            // SAVAGEWIND_COOP_STALPILEHIT=0: off.
            static int pilehit_c = -1;
            if (stal_body && e->mine && stalknock_on() && !settling && life > 0 && remote > e->applied_remote &&
                sw_on_c(STALPILEHIT, &pilehit_c)) {
                char pas[64] = "";
                player_as_name(c, e->actor, pas, sizeof pas);
                uint64_t rcv = LD64(e->actor + ENEMY_RECEIVER);
                bool pending = in_guest(rcv) && LD32(rcv + 0x44) != 0;
                bool broke = false;
                uint32_t hid = stal_head_id(e->hash);
                uint64_t held = stal_linked_head(c, e->actor);
                for (int h = 0; h < enemy_count; h++)
                    if (stal_head_name(enemies[h].name) && enemies[h].skullbroke_ns &&
                        now - enemies[h].skullbroke_ns < 3000000000ull &&
                        (enemies[h].hash == hid || (held && enemies[h].actor == held)))
                        broke = true;
                if (stal_busy_as(pas) || broke) {
                    LOG("[coop] enemy %s %u hit by the other player while %s (AS %s): not passed on (the game's own "
                        "rule)\n", e->name, e->hash, broke ? "its skull just broke" : "in pieces or busy", pas);
                    e->applied_remote = remote;
                } else if (pending) {
                    static uint64_t said;
                    if (now - said > 1000000000ull)
                        said = now, LOG("[coop] enemy %s %u hit by the other player: waits, the game's own hit is still "
                                        "pending\n", e->name, e->hash);
                    remote = e->applied_remote;  // (this frame: nothing new; the next one tries again)
                }
            }
            if (stal_body && e->mine) {
                if (!settling && life > 0 && e->last > 0 && remote > e->applied_remote &&
                    enemy_body(e->actor) && sw_on_c(STALHIT, &stalhit_c)) {
                    int dmg = (int)(remote - e->applied_remote);
                    // (STALKNOCK) the real knock-apart hit: the game keeps the life at 1 and the body falls apart
                    bool knock = stalknock_on() && enemy_inject_knock(e->actor, dmg);
                    // (a knock that could not go in, enemy_hit instead, takes the older check below)
                    e->knock_head = !knock || stal_linked_head(c, e->actor) != 0;
                    if (!knock) enemy_hit(e->actor, dmg);  // (2026-12-01) a Stal head/body whose receiver is missing still takes it
                    e->last = knock ? life : life > dmg ? life - dmg : 0;  // (the drop is the partner's hit, not ours)
                    e->inject_ns = stalsync2_on() || knock ? now : 0;
                    e->applied_remote = remote;
                    LOG("[coop] enemy %s %u hit by the other player: %d damage as a %s (Stal body we run)\n", e->name,
                        e->hash, dmg, knock ? "knock-apart hit" : "hit");
                } else if ((stalsync2_on() || stalknock_on()) && e->inject_ns) {
                    char kas[64] = "";
                    if (stalknock_on()) player_as_name(c, e->actor, kas, sizeof kas);
                    if (life <= 0) {
                        e->inject_ns = 0;
                    } else if (stalknock_on() && !e->knock_head) {
                        e->inject_ns = 0;
                        LOG("[coop] enemy %s %u hit by the other player while already in pieces (AS %s)\n", e->name,
                            e->hash, kas);
                    } else if (stalknock_on() && (!strncmp(kas, "BlownOff", 8) || !strncmp(kas, "PreUnite", 8) ||
                                                  !stal_linked_head(c, e->actor))) {
                        // (also: its skull came off; probe_stalhead_twice saw the AS go on to Search/Walk at once)
                        e->inject_ns = 0;
                        LOG("[coop] enemy %s %u: the other player's hit knocked it apart (AS %s)\n", e->name, e->hash, kas);
                    } else if (now - e->inject_ns < (stalknock_on() ? 500000000ull : 300000000ull)) {
                        if (!stalknock_on()) e->last = 0;  // (waiting for the game to apply the injected Stal hit)
                    } else if (stalknock_on()) {
                        // (no life write: a Stal body ignores life; that write only broke the next hits' bookkeeping)
                        e->inject_ns = 0;
                        LOG("[coop] enemy %s %u hit by the other player: the knock-apart hit was ignored (AS %s)\n",
                            e->name, e->hash, kas);
                    } else {
                        ST32(e->actor + ENEMY_LIFE, 0);
                        e->last = 0;
                        e->inject_ns = 0;
                        LOG("[coop] enemy %s %u hit by the other player: Stal body life %d -> 0 (the hit was ignored)\n",
                            e->name, e->hash, life);
                    }
                    if (remote > e->applied_remote) advance_applied = false;
                } else {
                    if (!stalsync2_on()) e->inject_ns = 0;
                    // (STALSYNC2) Never swallow remote damage on a Stal body we run before STALHIT actually delivers it.
                    if (stalsync2_on() && remote > e->applied_remote) advance_applied = false;
                }
            } else if (settling || stal_body || snx_eyeout) {  // (STALNOXEYE: no life written while the eye is out)
                if (stal_body) e->inject_ns = 0;
            } else if (life > target) {
                // (2026-12-01) A Stal head the partner killed: a life write does not run the game's head death, so the
                // figure stayed head-on while its body could not be told. Remove our copy the way the game does on a
                // real head kill; the runner's body then reads the shared body fate (STALFATE).
                if (stalsync2_on() && stal_head_name(e->name) && target <= 0 && remote > e->applied_remote) {
                    // (STALSKULLDIE, 2026-12-03, probe_stalskullnative dev-1203-202842: a loose skull broken by a real
                    // hit plays Die, and its body, wherever it is, falls apart and dies with it ~1 s later; removing
                    // the skull instead left the body walking on headless.) A loose skull we run: its life goes to 0
                    // so the game runs that death (checked 1.5 s later at the top of the loop: removed as below if it
                    // is not dying). SAVAGEWIND_COOP_STALSKULLDIE=0: removed at once, as before.
                    static int skdie_c = -1;
                    char has[64] = "";
                    player_as_name(c, e->actor, has, sizeof has);
                    if (e->mine && !e->following && has[0] && strcmp(has, "Carried") && !stal_head_held(c, e->actor) &&
                        sw_on_c(STALSKULLDIE, &skdie_c)) {
                        ST32(e->actor + ENEMY_LIFE, 0);
                        e->last = 0, e->skulldie_ns = now, e->skullbroke_ns = now, e->applied_remote = remote;
                        LOG("[coop] enemy %s %u: the other player broke this loose skull (AS %s): it dies here the "
                            "game's way\n", e->name, e->hash, has);
                        continue;
                    }
                    LOG("[coop] enemy %s %u: the other side's head died: head removed here too\n", e->name, e->hash);
                    e->skullbroke_ns = now;
                    stal_head_kill_body(c, e, now);
                    despawn_now(c, e->actor, ACTOR_DELETE_REASON);
                    e->actor = 0, e->following = false, e->last = 0, e->dead = true;
                    e->applied_remote = remote;
                    continue;
                }
                // The host's enemy is the real one: the other player's new damage arrives as a received hit
                // (enemy_inject), so the game applies it itself and the enemy reacts (flinch, wakes up, death the
                // game's way). The drop to `target` is then ours to expect, not our player's damage. If the game
                // has not applied it after 0.3 s (a state that ignores hits), the life is written directly.
                bool host = e->mine;  // (the side running the enemy's AI: its copy is the real one)
                if (target <= 0 && erag_holds_life(e, now)) {
                    // (ENEMYRAG) the partner's killing hit: the real throw is in their game (they send its ragdoll
                    // pose). Our copy, runner or not, keeps its life while that pose streams (a dead copy runs its own
                    // Havok ragdoll, which overrides it); it dies once their throw lies still.
                    advance_applied = false;
                } else if (host && peer_kill && !e->inject_ns) {
                    // (PEERKILL) ours runs it: the killing blow as a received hit, so the game plays its death
                    if (enemy_hit(e->actor, (int)life)) e->inject_ns = now;
                    e->last = 0;
                    LOG("[coop] enemy %s %u: the partner's game killed it after their hit: life %d -> 0 here as a hit "
                        "(PEERKILL)\n", e->name, e->hash, life);
                } else if (host && remote > e->applied_remote && flinch_on()) {
                    // (2026-12-01) enemy_hit: a class without a damage receiver at +0x840 (a Stal head among them)
                    // gets the life written instead; otherwise the game applies the hit itself.
                    // (HITKIND) the partner's game said what kind of hit it was: the same one here (a knock-down hit
                    // knocks it down, not only a flinch). SAVAGEWIND_COOP_HITKIND=0: the flinch hit as before.
                    uint32_t hkf = 0;
                    double hk_age = 9;
                    bool hk = hitkind_on() && coop_net_remote_enemy_flags(e->hash, &hkf, &hk_age) &&
                              (hkf & COOP_ENEMY_HITKIND) && hk_age < 1.0;
                    uint32_t hk_kind = (hkf & COOP_ENEMY_HIT_KIND_MASK) >> COOP_ENEMY_HIT_KIND_SHIFT;
                    uint32_t hk_pow = (hkf & COOP_ENEMY_HIT_POW_MASK) >> COOP_ENEMY_HIT_POW_SHIFT;
                    if (hk && enemy_inject(e->actor, (int)(life - target), (int)hk_kind)) {
                        ST32(LD64(e->actor + ENEMY_RECEIVER) + 0x7c, hk_pow);
                        e->inject_ns = now;
                    } else if (enemy_hit(e->actor, (int)(life - target)))
                        e->inject_ns = now;
                    else
                        e->inject_ns = 0;
                    e->last = (int32_t)target;
                    LOG("[coop] enemy %s %u hit by the other player: life %d -> %lld as a hit (their damage %u)%s\n",
                        e->name, e->hash, life, (long long)target, remote, hk ? " (their hit's kind: HITKIND)" : "");
                    if (hk) LOG("[coop] enemy %s %u: their hit replayed as kind %u power %u (HITKIND)\n", e->name, e->hash,
                                hk_kind, hk_pow);
                } else if (host && e->inject_ns && now - e->inject_ns < 300000000ull) {
                    e->last = (int32_t)target;  // (waiting for the game to apply the hit)
                } else {
                    e->erag_wait_ns = 0;
                    // (DOWNLIFE) the copied knock-down's 1-damage hit is still waiting in the receiver (+1 life given
                    // for it this frame): the write keeps that +1, so the game's knock lands on the partner's life
                    // (signed: the knock of this very frame is stamped after `now`; unsigned wrapped round)
                    uint64_t drcv = LD64(e->actor + ENEMY_RECEIVER);
                    int32_t plus = !host && target > 0 && e->down_copy && e->down_plus_ns &&
                                   (int64_t)(now - e->down_plus_ns) < 200000000ll &&
                                   in_guest(drcv) && LD32(drcv + 0x44) == 1 && sw_on_c(DOWNLIFE, &downlife_c);
                    if (plus) e->down_plus_ns = 0;
                    ST32(e->actor + ENEMY_LIFE, (uint32_t)(target + plus));
                    e->last = (int32_t)target;
                    LOG("[coop] enemy %s %u hit by the other player: life %d -> %lld (their damage %u)%s\n", e->name,
                        e->hash, life, (long long)target, remote, e->inject_ns ? " (the hit was ignored)" : "");
                    e->inject_ns = 0;
                }
            } else {
                e->inject_ns = 0;
            }
            if (advance_applied) e->applied_remote = remote;
            // (HITFX) Partner combat hit feedback: fire the game's XLink Damage sparks + hit sound once per remote
            // damage increase on both owner and follower (SAVAGEWIND_COOP_HITFX=0: off).
            if (remote > e->hitfx_remote) {
                int hdmg = (int)(remote - e->hitfx_remote);
                e->hitfx_remote = remote;
                // (issue #36) Allow hit sparks on lethal blows too (life <= 0 when prev_life > 0); keep flinch live-only.
                if (hitfx_on() && !e->animal && !settling && (life > 0 || prev_life > 0) && local_in_world() &&
                    now - e->hitfx_ns > 120000000ull &&
                    ((life > 0 && in_guest(LD64(e->actor + 0x568)) && in_guest(LD64(e->actor + ENEMY_RECEIVER))) || hitspark_on())) {
                    // (2026-12-02: the sparks below need neither; a follower has no receiver while its AI is off)
                    // (STALKNOCK) not on a Stal body: the game's flinch reaction there (SmallDamage) took the place of
                    // the knock-apart hit injected just above in the same frame; the sparks and sound still play
                    // (GETUPFIX) nor on a copy whose own knock-down was just injected (the flinch replaced it)
                    if (!local_ev && life > 0 && in_guest(LD64(e->actor + 0x568)) && in_guest(LD64(e->actor + ENEMY_RECEIVER)) &&
                        !(stal_body_name(e->name) && stalknock_on()) && !(e->down_copy && e->apart_ns && getupfix_on()))
                        enemy_flinch(c, e->actor, hdmg > 0 ? hdmg : 1);
                    e->hitfx_ns = now;
                    CoopState hrs;
                    double hage = 99;
                    bool hfrom = coop_net_get_remote(&hrs, &hage) && hage < 2 && isfinite(hrs.pos[0] + hrs.pos[2]);
                    bool spark = hit_spark_fx(c, e->actor, hfrom ? hrs.pos : NULL);
                    LOG("[coop] hitfx: %s %u partner hit (%d dmg, %s)%s\n", e->name, e->hash, hdmg,
                        e->mine ? "owner" : "follower", spark ? " + sparks" : "");
                }
            }
            if (e->last > 0) stal_rise(c, e, now);  // (STALRISE: a buried Stal body here, the other side's up)
            if (e->last > 0) chuchu_rise(c, e, now);  // (CHUCHU: a dormant underground Chuchu here, the other side's up)
            // (CARRYOWN, GitHub #118 bug 10) A copy our own player holds (a Cucco) must not follow the other game: the
            // follow pulled the held Cucco's body toward the runner's copy every frame (the carrier slowed, and in the
            // Cucco glide it went wrong). While held and 1.5 s after (throw, glide, put-down) our own AI runs it.
            // SAVAGEWIND_COOP_CARRYOWN=0: off.
            static int carryown_c = -1;
            if (e->animal && e->actor && sw_on_c(CARRYOWN, &carryown_c)) {
                uint64_t cpi = player_info_ptr(), cpa = cpi ? LD64(cpi + 0x60) : 0;
                if (in_guest(cpa) && LD64(cpa + 0x88) == e->actor) {
                    if (!e->held_ns || now - e->held_ns > 1500000000ull)
                        LOG("[coop] enemy %s %u: held by our player: our own AI runs it (CARRYOWN)\n", e->name, e->hash);
                    e->held_ns = now;
                }
            }
            bool carried_here = !e->mine && ((e->held_ns && now - e->held_ns < 1500000000ull) || beastgun_name(e->name));
            if (local_ev) {
                enemy_event_release(c, e);
            } else if (carried_here) {
                if (e->following) {
                    enemy_ai(e, true);
                    e->following = false;
                }
            } else if (!e->mine) {
                enemy_follow(c, e, e->last);
                if (e->following) enemy_look_follow(c, e);  // (whom its head looks at; also with no body found)
                if (e->following) enemy_face_log(c, e, plat_now_ns());  // (FACECHECK)
            } else if (e->following) {  // it became ours: our AI takes over where the other side had it
                // (softlock, 2026-11-14: WAKE_KICK) Taken over mid-fight - the copy showed the other side's battle
                // AS, or a player hit it within FIGHT_HIT_NS - our frozen AI is still in its pre-fight state (in the
                // play-test it stood idle until hit; a hit always woke it at once). So: a 0-damage received hit (the
                // same as enemy_kick) and our player as its target, then the wake check with idle counted as asleep.
                // This also covers the host taking an enemy back after the asleep fallback (the guest's hit is recent).
                char shown[64];
                player_as_name(c, e->actor, shown, sizeof shown);
                // (ALERTSWAP, split test 3 2026-12-03: a copy NOTICE handed over for a mere "?" - Notice, Doubt -
                // got this 0-damage hit, played SmallDamage and went on full alert: the "?" became a fight. An alert
                // alone is no fight here; its own AI, given back by enemy_wake, already notices our player.)
                bool battle = wake_kick_on() && e->last > 0 && !e->animal &&
                              ((battle_as(shown) && !(alertswap_on() && alert_as(shown))) || (e->hurt_ns && now - e->hurt_ns < FIGHT_HIT_NS) ||
                               (e->peer_hit_ns && now - e->peer_hit_ns < FIGHT_HIT_NS) ||
                               boss_on(e) ||  // (BOSSHOLD: a boss taken over is in a fight, whatever it shows)
                               lookout_rings_here(c, e));  // (LOOKOUT: its talk was not broken off - sim bB1)
                stal_head_settle(c, e, "this side runs it now");  // (STALHEADFALL: a loose skull, above)
                // (DIEWAKE, GitHub #95 "dark enemy": a copy that showed the other side's Die was taken over and
                // "kicked awake" out of it: it fought on, dark, on one screen only) The copy we take over shows a
                // death there: no wake, no kick; it dies here too (the killing blow as a hit, so the game plays it).
                // SAVAGEWIND_COOP_DIEWAKE=0: off.
                static int diewake_c = -1;
                if (!strncmp(shown, "Die", 3) && !strstr(e->name, "Stal") && !e->animal &&
                    sw_on_c(DIEWAKE, &diewake_c)) {
                    enemy_ai(e, true);
                    e->following = false;
                    int32_t dl = (int32_t)LD32(e->actor + ENEMY_LIFE);
                    if (dl > 0) {
                        if (!enemy_hit(e->actor, dl)) ST32(e->actor + ENEMY_LIFE, 0);
                        e->peer_dead_ns = now;  // (PEERKILL: no life back from the totals; 0.3 s on, written)
                        e->inject_ns = now;
                    }
                    e->last = 0;
                    LOG("[coop] enemy %s %u: this side runs it now, but it showed the other side's %s (life %d here): no "
                        "wake, it dies here too (DIEWAKE)\n", e->name, e->hash, shown, dl);
                    continue;
                }
                enemy_ai(e, true);
                e->following = false;
                bool local_hit = e->hurt_ns && now - e->hurt_ns < KICK_NS && e->last > 0 && !e->animal;
                bool kick = kick_on() && local_hit;
                // A real hit can enter SmallDamage while following. Mirroring Hide over its
                // one-shot leaves the reaction waiting for slot 0 to end (0x70005e3768).
                static int deafai_c = -1;
                if (local_hit && !coop_net_is_host() && !e->spawned && asleep_as(shown) &&
                    !strcmp(shown, e->playing) && sw_on_c(DEAFAI, &deafai_c)) {
                    stop_anim(c, e->actor, 0);
                    LOG("[coop] enemy %s %u released mirrored %s after local hit\n", e->name, e->hash, shown);
                } else {
                    enemy_wake(c, e);
                }
                LOG("[coop] enemy %s %u: this side runs it now (AI on)%s%s\n", e->name, e->hash,
                    kick ? ", our hit replayed" : "", !kick && battle ? ", mid-fight: kicked awake" : "");
                if (kick || battle) {
                    enemy_kick(e, now);
                    if (battle) enemy_set_target(c, e->actor, 0);  // (the player: 0x7000bcc230)
                    // (0.1.1, split-screen playtest 2026-11-26: handed to us because our Link is the nearer one, the
                    // target rule at once pointed it back at the far partner's avatar - the partner's hit a moment
                    // ago weighs THREAT_HIT - and it searched about. It changed hands for us: our Link it is, held for
                    // TGT_HOLD_NS, and the partner's earlier hit no longer counts. SAVAGEWIND_COOP_TAKEOVERTGT=0: off.)
                    static int tot_c = -1;
                    if (battle && sw_on_c(TAKEOVERTGT, &tot_c))
                        e->tgt_partner = false, e->tgt_ns = now, e->peer_hit_ns = 0;
                    if (wake_on() || battle) e->wake_ns = now, e->wake_tries = 0, e->wake_battle = battle;
                }
                enemy_stuck_start(c, e, now);
            } else if (e->wake_ns && e->last > 0) {
                enemy_wake_check(c, e, now);
            }
            if (!local_ev && e->mine && !e->following) enemy_stuck_check(c, e, now);
            else e->stuck_as[0] = 0;
            if (!local_ev && e->mine && !e->following && e->last > 0 && !e->animal) enemy_target_frame(c, e, now);  // (the partner as a target)
            else e->tgt_partner = false;
            if (e->last > 0 && !e->animal) enemy_look_diag(c, e, now);
        }
        if (elem) elemfoe_frame(c, e, elem_hash == e->hash ? elem_dev : 0);
        else e->elem_native = e->elem_send = e->elem_recent = 0;
        if (e->actor) e->seen_ns = now;
    }
    bossbar_frame(c, now);  // (BOSSBAR)
    // What goes into the packet (COOP_ENEMY_MAX entries), in this order:
    //  1. enemies our player hurt in the last 5 s (loaded or not: a kill must reach the other side even when the
    //     dead enemy is already gone here);
    //  2. the loaded enemies: active elemental status, then the ones we run, then nearest first -
    //     leaving ENEMY_KEEP_SLOTS free while there are unloaded hurt ones;
    //  3. in turns, enemies no longer loaded that our player hurt (so the peer still gets their totals: a dead enemy
    //     stays dead when the peer arrives later). Untouched unloaded enemies are not sent.
    // (Bug fixed 2026-11-08: with 16+ enemies loaded - the Pebblit/Chuchu field - steps 1 and 3 never got a slot: the
    // host's kill of a Pebblit the guest ran never reached the guest.)
    static int order[ENEMY_TABLE];
    static float dist[ENEMY_TABLE];
    static bool sent[ENEMY_TABLE];
    static int rotate;
    int n = 0, picked = 0;
    memset(sent, 0, sizeof sent);
    CoopEnemyDamage out[COOP_ENEMY_LOCAL_MAX];
    for (int i = 0; i < enemy_count && picked < COOP_ENEMY_MAX; i++)
        if (enemies[i].hurt_ns && now - enemies[i].hurt_ns < ENEMY_HURT_FIRST_NS) {
            enemy_entry(c, &enemies[i], &out[picked++]);
            sent[i] = true;
        }
    int unloaded_hurt = 0;
    for (int i = 0; i < enemy_count; i++)
        if (!enemies[i].actor && enemies[i].own && !sent[i]) unloaded_hurt++;
    // (2026-12-04) The unloaded hurt ones filled every slot the animals left: the travellers, last in line, got none.
    int slots = COOP_ENEMY_MAX - road_keep;
    int loaded_max = slots - (unloaded_hurt < ENEMY_KEEP_SLOTS ? unloaded_hurt : ENEMY_KEEP_SLOTS);
    const float *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
    for (int i = 0; i < enemy_count; i++)
        if (enemies[i].actor && !sent[i]) {
            float p[3];
            // Keep short status changes in the snapshot even on an enemy the other side runs.
            // (FIGHTFIRST, from PR #56 by ryanharbaoui24-svg, issue #33) An enemy we run that is fighting goes before
            // idle ones: in a big camp the nearer idle ones could push it out of the 16 slots, and its copy in the
            // partner's game then stood still or drifted. Fighting: a battle AS here (threat check, either side) or
            // the host's BATTLE_HOLD time. SAVAGEWIND_COOP_FIGHTFIRST=0: by distance only, as before.
            static int fightfirst_c = -1;
            const struct Enemy *fe = &enemies[i];
            bool in_fight = fe->mine && ((fe->fight_ns && now - fe->fight_ns < FIGHT_NS) ||
                                         (fe->tgt_battle_ns && now - fe->tgt_battle_ns < FIGHT_NS)) &&
                            sw_on_c(FIGHTFIRST, &fightfirst_c);
            dist[i] = actor_dist(enemies[i].actor, me, p) - (enemies[i].elem_native ? 200000.0f : 0.0f) -
                      (in_fight ? 50000.0f : 0.0f) +
                      (enemies[i].mine ? 0.0f : 100000.0f) +
                      (enemies[i].animal ? 1000.0f : 0.0f);  // (animals after the enemies)
            int k = n++;  // insertion sort by distance (a few dozen at most)
            while (k > 0 && dist[order[k - 1]] > dist[i]) order[k] = order[k - 1], k--;
            order[k] = i;
        }
    int animal_max = COOP_ENEMY_MAX - npc_n;  // (npc.inc: townspeople before wild animals, after real enemies)
    for (int j = 0; j < n && picked < loaded_max; j++) {
        if (enemies[order[j]].animal && picked >= animal_max) continue;
        enemy_entry(c, &enemies[order[j]], &out[picked++]);
        sent[order[j]] = true;
    }
    for (int j = 0; j < enemy_count && picked < slots; j++) {
        rotate = (rotate + 1) % enemy_count;
        struct Enemy *e = &enemies[rotate];
        if (e->actor || !e->own || sent[rotate]) continue;
        enemy_entry(c, e, &out[picked++]);
        sent[rotate] = true;
    }
    for (int j = 0; j < n && picked < slots; j++)  // (slots left over: more loaded ones)
        if (!sent[order[j]] && !(enemies[order[j]].animal && picked >= animal_max)) {
            enemy_entry(c, &enemies[order[j]], &out[picked++]);
            sent[order[j]] = true;
        }
    int npc_first = picked;
    for (int j = 0; j < npc_n && picked < COOP_ENEMY_MAX; j++) out[picked++] = npc_out[j];  // (npc.inc)
    if (npclog_on()) {  // (dev, a two-game test: what the packet holds - real enemies must come before townspeople)
        static uint64_t pk_ns;
        if (now - pk_ns > 5000000000ull) {
            pk_ns = now;
            int foes = 0, animals = 0, loaded_foes = 0, unsent_foes = 0;
            for (int j = 0; j < npc_first; j++) {
                int k = 0;
                while (k < enemy_count && enemies[k].hash != out[j].hash) k++;
                if (k < enemy_count && enemies[k].animal) animals++; else foes++;
            }
            for (int i = 0; i < enemy_count; i++)
                if (enemies[i].actor && !enemies[i].animal) { loaded_foes++; if (!sent[i]) unsent_foes++; }
            LOG("[coop] npc packet: %d entries = %d enemies + %d animals + %d npcs (%d npcs wanted); loaded enemies %d, "
                "left out %d\n", picked, foes, animals, picked - npc_first, npc_n, loaded_foes, unsent_foes);
        }
    }
    // (n6) The host: the first COOP_ENEMY_MAX entries as above (the partner's packet with two players), then the
    // loaded enemies that did not fit, nearest first, then unloaded hurt ones (coop_net picks each guest's 16 from
    // these when more than one guest shares the world).
    if (coop_net_is_host()) {
        for (int j = 0; j < n && picked < COOP_ENEMY_LOCAL_MAX; j++)
            if (!sent[order[j]]) {
                enemy_entry(c, &enemies[order[j]], &out[picked++]);
                sent[order[j]] = true;
            }
        for (int j = 0; j < enemy_count && picked < COOP_ENEMY_LOCAL_MAX; j++)
            if (!enemies[j].actor && enemies[j].own && !sent[j]) {
                enemy_entry(c, &enemies[j], &out[picked++]);
                sent[j] = true;
            }
    }
    coop_net_set_enemies(out, picked);
    // For the job threads (enemy_thawed): the actors of the copies that follow the host now.
    int f = 0;
    for (int i = 0; i < enemy_count && f < FOLLOW_MAX; i++)
        if (enemies[i].following && enemies[i].actor) follow_actor[f++] = enemies[i].actor;
    for (int k = f; k < FOLLOW_MAX; k++) follow_actor[k] = 0;
    // (ENEMYLOOK) the same for enemy_look_job, with what it checks; a copy that stopped following (unloaded, gone,
    // reattached, or now ours) drops its look target here and is no longer solved.
    int lf = 0;
    for (int i = 0; i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        if (!(e->following && e->actor)) {
            e->look_req = false, e->look_who = 0, e->look_vt = e->look_o = 0;
            continue;
        }
        if (lf >= FOLLOW_MAX || !e->look_vt || !e->look_o || LD64(e->actor) != e->look_vt ||
            enemy_look_obj(e->actor) != e->look_o)
            continue;
        look_pub_actor[lf] = 0;  // (the entry is invalid while it is rewritten)
        look_pub_vt[lf] = e->look_vt, look_pub_obj[lf] = e->look_o, look_pub_req[lf] = e->look_req;
        look_pub_actor[lf++] = e->actor;
    }
    for (int k = lf; k < FOLLOW_MAX; k++) look_pub_actor[k] = 0;
}

static void report_enemies(Cpu *c) {
    for (int i = 0; i < enemy_count; i++) {
        const struct Enemy *e = &enemies[i];
        float p[3] = {0, 0, 0}, rot[4];
        double age = -1;
        char as[32] = "", mine[64] = "";
        if (!coop_net_remote_enemy_pos(e->hash, p, rot, &age, as, sizeof as)) age = -1;
        char all[400] = "";
        if (e->actor && c) player_as_name(c, e->actor, mine, sizeof mine), as_list(c, e->actor, all, sizeof all);
        LOG("[coop] enemy %-28s hash %10u  life %d/%d  own %u  theirs %u  %s%s  AS %s  their pos %.1f %.1f %.1f "
            "AS %s age %.2f s  all AS: %s\n",
            e->name, e->hash, e->actor ? (int)LD32(e->actor + ENEMY_LIFE) : 0, e->base, e->own,
            coop_net_remote_damage(e->hash), e->actor ? "loaded" : "not loaded", e->following ? ", following" : "",
            mine[0] ? mine : "-", p[0], p[1], p[2], as[0] ? as : "-", age, all[0] ? all : "-");
        uint32_t fl = 0;
        double fage = -1;
        if (!coop_net_remote_enemy_flags(e->hash, &fl, &fage)) fage = -1;
        float here[3] = {0, 0, 0};  // (the copy's own position, same frame as "their pos" above)
        if (e->actor) {
            const float *m = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
            here[0] = m[3], here[1] = m[7], here[2] = m[11];
        }
        uint64_t now = plat_now_ns();
        uint64_t tgt = e->actor && enemy_alive(e) ? enemy_target_actor(e->actor) : 0;
        LOG("[coop]   ... runs here %d, guest runs %d, their flags %x (age %.2f s), actor %llx at %.1f %.1f %.1f, "
            "our hit %.1f s ago, theirs %.1f s ago, target %.40s%s, body %llx\n",
            e->mine, e->guest_runs, fl, fage, (unsigned long long)e->actor, here[0], here[1], here[2],
            e->hurt_ns ? (now - e->hurt_ns) / 1e9 : -1.0, e->peer_hit_ns ? (now - e->peer_hit_ns) / 1e9 : -1.0,
            tgt ? (const char *)(uintptr_t)(tgt + 0x1c) : "-", e->tgt_partner ? " (steered to the avatar)" : "",
            (unsigned long long)(e->actor && enemy_alive(e) ? enemy_body_kept(e) : 0));
        if (e->actor && enemy_alive(e) && !enemy_body_kept(e)) {  // (no body found: the candidates enemy_body tries)
            uint64_t a = e->actor, p1 = LD64(a + 0x578), q1 = in_guest(p1) ? LD64(p1 + 0x80) : 0,
                     b1 = in_guest(q1) ? LD64(q1 + 0x410) : 0, p2 = LD64(a + 0x198),
                     b2 = in_guest(p2) ? LD64(p2 + 0x920) : 0, p3 = LD64(a + 0x190), b3 = in_guest(p3) ? LD64(p3 + 0x78) : 0;
            LOG("[coop]   ... no body: +578 %llx ->80 %llx ->410 %llx (vt %llx); +198 %llx ->920 %llx (vt %llx); "
                "+190 %llx ->78 %llx (vt %llx); actor vt %llx\n", (unsigned long long)p1, (unsigned long long)q1,
                (unsigned long long)b1, (unsigned long long)(in_guest(b1) ? LD64(b1) : 0), (unsigned long long)p2,
                (unsigned long long)b2, (unsigned long long)(in_guest(b2) ? LD64(b2) : 0), (unsigned long long)p3,
                (unsigned long long)b3, (unsigned long long)(in_guest(b3) ? LD64(b3) : 0), (unsigned long long)LD64(a));
        }
        uint64_t lo =e->actor && enemy_alive(e) ? enemy_look_obj(e->actor) : 0;
        if (lo) {  // (ENEMYLOOK diagnosis: where its head looks, vs our Link and the avatar; first node's yaw/pitch)
            const float *t = (const float *)(uintptr_t)(lo + 0x18), *me = (const float *)(uintptr_t)(player_info_ptr() + 0x88);
            float dav = -1;
            if (rp->avatar.actor && avatar_alive()) {
                const float *am = (const float *)(uintptr_t)(rp->avatar.actor + ACTOR_MTX);
                float ap[3] = {am[3], am[7], am[11]};
                dav = look_dist(t, ap);
            }
            uint64_t nodes = LD64(lo + 0x30);
            float yaw = 0, pitch = 0;
            if (LD32(lo + 0x28) && in_guest(nodes)) memcpy(&yaw, (void *)(uintptr_t)(nodes + 0x134), 4),
                                                    memcpy(&pitch, (void *)(uintptr_t)(nodes + 0x138), 4);
            LOG("[coop]   ... look-at %.1f %.1f %.1f (%.1f m from our Link, %.1f m from the avatar) request %x battle %x "
                "nodes %u yaw %.2f pitch %.2f, sends %x, their flags look %x\n",
                t[0], t[1], t[2], look_dist(t, me), dav, LD32(lo + 0xe4), LD16(lo + 0x9c), LD32(lo + 0x28), yaw, pitch,
                e->mine ? enemy_look_flags(e->actor) : 0, fl & (COOP_ENEMY_LOOK | COOP_ENEMY_LOOK_PARTNER | COOP_ENEMY_LOOK_BATTLE));
        }
    }
    LOG("[coop] enemies: %d tracked\n", enemy_count);
    static CoopEnemyDamage rem[SPAWN_LIST_MAX];
    static double heard[SPAWN_LIST_MAX];
    int rn = coop_net_remote_spawned(rem, heard, SPAWN_LIST_MAX);
    for (int i = 0; i < rn; i++) {
        float p[3] = {0, 0, 0}, rot[4];
        double age = -1;
        char name[COOP_SPAWN_NAME_LEN] = "?";
        bool pos = coop_net_remote_enemy_pos(rem[i].hash, p, rot, &age, NULL, 0);
        coop_net_remote_spawn_name(rem[i].hash, name, sizeof name);
        LOG("[coop] their run-time %08x %s: flags %x heard %.2f s ago, pos %d %.1f %.1f %.1f (age %.2f s)\n",
            rem[i].hash, name, rem[i].flags, heard[i], pos, p[0], p[1], p[2], age);
    }
}
