// Part of runtime/coop.c (included there after multi.inc, same translation unit): (AVATARBOLT, GitHub #31, 2026-12-07)
// a storm strike on a player's own metal gear is seen in the partner's game too.
//
// #31 (split screen, 0.5.3): a bolt landed on one player in one half and the other half did not show it, then the
// reverse. Found with two games (SAVAGEWIND_COOP_BOLTWATCH=1, 2026-12-07):
// the partner's avatar is NOT a lightning target (its puppets have no element
// object: actor+0x6a8 = 0, and nothing near it is in the groups' lists). The one-sided bolt is each game's OWN Link:
// the lightning target groups (swordbolt.inc) choose a metal weapon or shield carried on our Link's back (its
// Weapon_* actor's target object, ~1 m from Link), warn it ~10 s (group flags 0x10, the sparks), then strike it
// (group flags 0x08 with that target chosen; next frame no target). That targeted strike is made by the object's own
// update, not by the strike request weather.inc shares (no "native impact" in the log), so only this game drew the
// bolt; the partner saw the avatar tumble (ragdoll sync) but no bolt.
// Now, in every game (host and guest), when a group strikes a target within AB_OWN_M of our own Link (our Link itself,
// the gear on its back or in its hands), the strike's place goes into weather.inc's impact queue, the same way as a
// shared strike of our sky: the host sends it to the near guests, a guest sends it to the host (GUESTBOLT), and the
// partner replays a bolt there (on our avatar). Shared drops are left to SWORDBOLT. SAVAGEWIND_COOP_AVATARBOLT=0: off.
// (dev) SAVAGEWIND_COOP_BOLTWATCH=1: each group's chosen target, flags and warn/strike bits logged with what it is
// (our Link, near our Link, near an avatar, other); every 2 s the new listed objects near an avatar with the actor
// that points at them; every 10 s the avatar's puppets and their element pointers.
static int avatarbolt_on_c = -1;
static bool avatarbolt_on(void) { return sw_on_c(AVATARBOLT, &avatarbolt_on_c); }

#define AB_OWN_M 3.0f                 // a struck target this near our Link is our Link's (it carries the gear ~1 m off)
#define AB_GAP_NS 1500000000ull       // one share per strike (flags 0x08 may be seen in two checks)
static uint64_t ab_last_obj, ab_last_ns;
static unsigned ab_shared;

// (BOLTWARN, #31-a) a group in its warning phase (flags 0x10) whose chosen target is at our Link (not a shared drop):
// boltwarn_ns = now, sent as COOP_AIM_BOLTWARN while fresh (avatar.inc). Any lightning mode: each game warns its own
// Link's gear by itself.
static void boltwarn_scan(Cpu *c) {
    if (!boltwarn_on() || !local_in_world()) return;
    uint64_t mgr = LD64(A_LTGT_MGR);
    int ng = in_guest(mgr + 0x78) ? (int)LD32(mgr + 0x68) : 0;
    uint64_t ga = ng > 0 ? LD64(mgr + 0x70) : 0;
    for (int g = 0; g < ng && g < 16 && in_guest(ga); g++) {
        uint64_t grp = LD64(ga + 8 * g);
        if (!in_guest(grp + 0x1b8) || !(LD32(grp + 0xc8) & 0x10)) continue;
        uint64_t o = LD64(grp + 0x1b0);
        float p[3];
        if (!in_guest(o + 0x200) || !ltgt_pos(c, o, p)) continue;
        float dx = p[0] - last_local.pos[0], dy = p[1] - last_local.pos[1], dz = p[2] - last_local.pos[2];
        if (dx * dx + dy * dy + dz * dz > AB_OWN_M * AB_OWN_M) continue;
        bool drop = false;
        for (int i = 0; i < drop_n && !drop; i++) drop = drops[i].actor && lt_target_of(drops[i].actor) == o;
        if (drop) continue;
        uint64_t now = plat_now_ns();
        if (!boltwarn_ns || now - boltwarn_ns > 2000000000ull)
            LOG("[coop] boltwarn: our storm warns our Link's gear at %.1f %.1f %.1f: telling the partner\n", p[0], p[1], p[2]);
        boltwarn_ns = now;
        return;
    }
}

// (swordbolt_elem_frame after the groups ran, and avatarbolt_frame) a group striking a target at our Link now
static void avatarbolt_after_groups(Cpu *c) {
    boltwarn_scan(c);
    if (!avatarbolt_on() || !lightning_shock_orig) return;
    int mode = __atomic_load_n(&lightning_mode, __ATOMIC_ACQUIRE);
    if (mode == LIGHTNING_NATIVE || !local_in_world()) return;
    uint64_t mgr = LD64(A_LTGT_MGR);
    int ng = in_guest(mgr + 0x78) ? (int)LD32(mgr + 0x68) : 0;
    uint64_t ga = ng > 0 ? LD64(mgr + 0x70) : 0;
    for (int g = 0; g < ng && g < 16 && in_guest(ga); g++) {
        uint64_t grp = LD64(ga + 8 * g);
        if (!in_guest(grp + 0x1b8) || !(LD32(grp + 0xc8) & 0x08)) continue;
        uint64_t o = LD64(grp + 0x1b0);
        uint64_t now = plat_now_ns();
        if (!in_guest(o + 0x200) || (o == ab_last_obj && now - ab_last_ns < AB_GAP_NS)) continue;
        float p[3];
        if (!ltgt_pos(c, o, p)) continue;
        float dx = p[0] - last_local.pos[0], dy = p[1] - last_local.pos[1], dz = p[2] - last_local.pos[2];
        if (dx * dx + dy * dy + dz * dz > AB_OWN_M * AB_OWN_M) continue;
        bool drop = false;  // (a shared drop lying at our feet: SWORDBOLT shares its strike)
        for (int i = 0; i < drop_n && !drop; i++) drop = drops[i].actor && lt_target_of(drops[i].actor) == o;
        if (drop) continue;
        ab_last_obj = o, ab_last_ns = now;
        CoopLightning impact = {0};
        impact.at_ns = mode == LIGHTNING_HOST ? now : coop_net_host_clock_ns();  // (a guest: the host's clock)
        memcpy(impact.pos, p, sizeof impact.pos);
        pthread_mutex_lock(&lightning_lock);
        bool queued = lightning_count < sizeof lightning_impacts / sizeof lightning_impacts[0];
        if (queued) lightning_impacts[lightning_count++] = impact;
        pthread_mutex_unlock(&lightning_lock);
        ab_shared++;
        LOG("[coop] avatarbolt: our storm struck our Link's gear at %.1f %.1f %.1f (Link %.1f %.1f %.1f): %s\n", p[0], p[1],
            p[2], last_local.pos[0], last_local.pos[1], last_local.pos[2], queued ? "shared with the partner" : "queue full");
    }
}

// ---- (dev) BOLTWATCH
#define AB_MAX 256
static uint64_t ab_actor[AB_MAX];       // the remote players' avatar and puppet actors (for the log)
static int ab_n;
static float ab_av_pos[COOP_MAX_PLAYERS][3];
static int ab_av_n;
static void ab_add(uint64_t a) {
    if (!in_guest(a) || ab_n >= AB_MAX) return;
    for (int i = 0; i < ab_n; i++) if (ab_actor[i] == a) return;
    ab_actor[ab_n++] = a;
}
static void ab_add_pup(const struct Pup *p) { if (p->actor && pup_alive(p)) ab_add(p->actor); }
#define AB_ADD_CTX(av, gear, armor, held, glide, step, body, hbody)                                              \
    do {                                                                                                         \
        ab_add((av).actor);                                                                                      \
        if (ab_av_n < COOP_MAX_PLAYERS) memcpy(ab_av_pos[ab_av_n++], (av).pos, sizeof ab_av_pos[0]);            \
        for (int k_ = 0; k_ < COOP_GEAR_COUNT; k_++) ab_add_pup(&(gear)[k_]);                                    \
        for (int k_ = 0; k_ < COOP_ARMOR_SLOTS; k_++) ab_add_pup(&(armor)[k_]);                                  \
        for (int k_ = 0; k_ < COOP_HELD_ITEMS; k_++) ab_add_pup(&(held)[k_]);                                    \
        ab_add_pup(&(glide)), ab_add_pup(&(step)), ab_add_pup(&(body)), ab_add_pup(&(hbody));                    \
    } while (0)
static bool ab_is_puppet(uint64_t a) {
    for (int i = 0; i < ab_n; i++) if (ab_actor[i] == a) return true;
    return false;
}
static const char *ab_name(uint64_t a) { return a ? (const char *)(uintptr_t)(a + 0x1c) : "-"; }
static const char *ab_class(Cpu *c, uint64_t o, uint64_t *who, float *d_link, float *d_av) {
    uint64_t pinfo = player_info_ptr(), la = pinfo ? LD64(pinfo + 0x60) : 0;
    float p[3];
    *who = 0, *d_link = *d_av = -1;
    if (ltgt_pos(c, o, p)) {
        float dx = p[0] - last_local.pos[0], dy = p[1] - last_local.pos[1], dz = p[2] - last_local.pos[2];
        *d_link = sqrtf(dx * dx + dy * dy + dz * dz);
        *d_av = 1e9f;
        for (int i = 0; i < ab_av_n; i++) {
            dx = p[0] - ab_av_pos[i][0], dy = p[1] - ab_av_pos[i][1], dz = p[2] - ab_av_pos[i][2];
            float d = sqrtf(dx * dx + dy * dy + dz * dz);
            if (d < *d_av) *d_av = d;
        }
    }
    if (in_guest(la) && o == lt_target_of(la)) return *who = la, "our Link";
    if (*d_link >= 0 && *d_link < AB_OWN_M) return "near our Link";
    if (*d_av >= 0 && *d_av < 2.5f) return "near an avatar";
    return "other";
}
// (which actor points near a target object: every live actor's first 0x1000 bytes)
static uint64_t ab_owner_obj;
static int ab_owner_hits;
static void ab_owner_scan(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)c, (void)ctx;
    uint64_t o = ab_owner_obj;
    if (ab_owner_hits >= 6 || !in_guest(a + 0x1000)) return;
    for (uint32_t off = 0; off < 0x1000; off += 8) {
        uint64_t q = LD64(a + off);
        if (q && q >= o - 0x200 && q <= o + 0x200) {
            ab_owner_hits++;
            LOG("[coop] boltwatch:     owner? %.40s %llx%s +0x%x = %llx (object %+lld)\n", name, (unsigned long long)a,
                ab_is_puppet(a) ? " (puppet)" : "", off, (unsigned long long)q, (long long)(q - o));
            return;
        }
    }
}
static void ab_watch(Cpu *c) {
    static int on = -1;
    if (on < 0) on = sw_num(BOLTWATCH, 0) > 0;
    if (!on || !local_in_world()) return;
    ab_n = 0, ab_av_n = 0;
    if (avatar_alive()) AB_ADD_CTX(rp->avatar, rp->gear_pup, rp->armor_pup, rp->held_pup, rp->glidefx_pup, rp->step_pup, rp->body_pup, rp->hbody_pup);
    if (avatar_alive()) ab_add_pup(&rp->pouch.p[0]), ab_add_pup(&rp->pouch.p[1]);
    for (int p = 0; p < COOP_MAX_PLAYERS; p++) {
        PlayerState *m = multi_ctx[p];
        if (m && multi_av_alive(m))
            AB_ADD_CTX(m->avatar, m->gear_pup, m->armor_pup, m->held_pup, m->glidefx_pup, m->step_pup, m->body_pup,
                       m->hbody_pup);
        if (m && multi_av_alive(m)) ab_add_pup(&m->pouch.p[0]), ab_add_pup(&m->pouch.p[1]);
    }
    static uint64_t chosen[16], t0;
    static uint32_t key_seen[16];
    if (!t0) t0 = plat_now_ns();
    uint64_t mgr = LD64(A_LTGT_MGR);
    int ng = in_guest(mgr + 0x78) ? (int)LD32(mgr + 0x68) : 0;
    uint64_t ga = ng > 0 ? LD64(mgr + 0x70) : 0;
    for (int g = 0; g < ng && g < 16 && in_guest(ga); g++) {
        uint64_t grp = LD64(ga + 8 * g);
        if (!in_guest(grp + 0x1b8)) continue;
        uint64_t o = LD64(grp + 0x1b0);
        bool ok = in_guest(o + 0x200);
        uint16_t bc = ok ? LD16(o + LT_FLAGS) : 0;
        uint32_t key = bc | (LD32(grp + 0xc8) & 0xff) << 16;
        static unsigned lines;
        if ((o != chosen[g] || key != key_seen[g]) && lines++ < 3000) {
            float dl = 0, dv = 0;
            uint64_t who = 0;
            const char *what = ok ? ab_class(c, o, &who, &dl, &dv) : "-";
            LOG("[coop] boltwatch: t %.1f group %d flags %08x targets %u chosen %llx actor %.40s (%s) bc %04x %.1f m from our Link, %.1f m from an avatar\n",
                (plat_now_ns() - t0) / 1e9, g, LD32(grp + 0xc8), LD32(grp + 0xd8), (unsigned long long)o,
                ab_name(who), what, bc, dl, dv);
            chosen[g] = o, key_seen[g] = key;
        }
    }
    static uint64_t list_ns, sum_ns, seen_o[64];
    static int seen_n;
    if (plat_now_ns() - list_ns < 2000000000ull) return;
    list_ns = plat_now_ns();
    if (plat_now_ns() - sum_ns > 10000000000ull) {
        sum_ns = plat_now_ns();
        LOG("[coop] boltwatch: %d puppets, %d avatars; our Link %llx avatar actor %llx; shared strikes on our gear %u\n",
            ab_n, ab_av_n, (unsigned long long)(player_info_ptr() ? LD64(player_info_ptr() + 0x60) : 0),
            (unsigned long long)(ab_av_n ? rp->avatar.actor : 0), ab_shared);
        for (int i = 0; i < ab_n; i++)
            LOG("[coop] boltwatch:   puppet %.40s %llx elem %llx\n", ab_name(ab_actor[i]), (unsigned long long)ab_actor[i],
                (unsigned long long)LD64(ab_actor[i] + LT_ACTOR_ELEM));
    }
    for (int g = 0; g < ng && g < 16 && in_guest(ga); g++) {
        uint64_t grp = LD64(ga + 8 * g), ta = in_guest(grp + 0x1b8) ? LD64(grp + 0xe0) : 0;
        int nt = ta ? (int)LD32(grp + 0xd8) : 0;
        for (int t = 0; t < nt && t < 512 && in_guest(ta + 8 * t + 8); t++) {
            uint64_t o = LD64(ta + 8 * t), who;
            if (!in_guest(o + 0x200)) continue;
            bool old = false;
            for (int i = 0; i < seen_n; i++) if (seen_o[i] == o) old = true;
            if (old) continue;
            float dl, dv;
            const char *what = ab_class(c, o, &who, &dl, &dv);
            if (!strcmp(what, "our Link") || dv < 0 || dv > 4.0f) continue;
            if (seen_n < 64) seen_o[seen_n++] = o;
            LOG("[coop] boltwatch:   in g%d %llx (%s) %.1f m from our Link / %.1f m from an avatar, bc %04x\n", g,
                (unsigned long long)o, what, dl, dv, LD16(o + LT_FLAGS));
            ab_owner_obj = o, ab_owner_hits = 0;
            walk_actors(c, NULL, ab_owner_scan, NULL);
        }
    }
}

// (game thread, rt_coop_game_frame) a strike seen between two element steps; the dev log
static void avatarbolt_frame(Cpu *c) {
    if (multi_in) return;
    avatarbolt_after_groups(c);
    ab_watch(c);
}
