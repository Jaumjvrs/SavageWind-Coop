// Part of runtime/coop.c (included from coop/avatar.inc after avatarfx.inc): the other player's sounds on the avatar,
// and the status effects (ice, electric shock) the player's code fires by key. (2026-11-14, user: the partner's Link
// makes no sounds: footsteps, sword swings, voice. )
//
// How the player's sounds work (RE 2026-11-14, SLink2DB / SoundInfo / Player .bas files, not yet seen in game):
// - Sounds are the XLink "SLink" half: the actor's XLink handle actor+0x568, +0x50 = the sound user instance (same
//   layout as the effect one at +0x48: property defs *(ui+0x30), values ui+0x70, dirty bits ui+0x68). The player's
//   sound user is "GameROMPlayer" (ActorInfo slink; ActorLink SlinkUser goes through SoundInfo.sbyml
//   SoundSettingUserName): 17 local properties, 1287 keys (voices PV000.., ElectricShock, Frozen, Frozen_End,
//   FrozenStart, Climb*, Swim*, Surf*, Parashawl*, EquipNoise_*...), 6 action slots (AS by name, like the effects).
// - Voices: the player's Voice* AS carry AS events TypeIndex 28 = an SLink key (Player_VoiceJump -> "PV405"). The
//   avatar already plays them (renamed CoopX<name>, same .bas, slot 3: coop/astree.inc), so with the sound set on the
//   avatar (Dm_CoopLinkS, Co-op/build_overlay.py) its voice and AS-driven action sounds should play by themselves.
//   9 of the 17 sound properties have the same names as effect properties already sent (protocol 39 fx[]: ground
//   material, water material, depth, speeds, altitude, waterfall, surf shield angle) and are written by name into the
//   avatar's sound set (snd_write). The other 8 (ragdoll speeds, acceleration, smoothed wind, wall-climb direction,
//   forward amount, shield material, riding state) are not sent. SAVAGEWIND_COOP_SOUNDS=0: no sound set (avatar
//   Dm_CoopLinkF), nothing in this file runs except the status effects.
// - Footsteps are NOT in GameROMPlayer: a separate user "PlayerFootStep" (keys PlayerFootStep, PlayerFootStepNaked,
//   PlayerLand, PlayerLadderStep, PlayerLandNaked; props スケールタイプ, スピード, リアクションサブタイプ, 勾配,
//   歩行前進度合, 深さ(Rea), 足の濡れ具合) driven by the player's foot-step code (XLinkInfo "Player"
//   FootStepProcTypeName). The avatar gets a model-less helper Dm_CoopStep (sound set PlayerFootStep only) that is
//   put on the foot that lands and fires "PlayerFootStep" (bare feet: "PlayerFootStepNaked"); a foot lands when its
//   ankle bone comes down near its lowest height after a lift. Landings fire "PlayerLand". Only within STEP_NEAR_M of
//   our Link. SAVAGEWIND_COOP_STEPS=0: off.
// - Sword swings: each weapon's own sound set (ActorInfo slink, e.g. Weapon_Sword_Metal / Twig) has
//   PlayerAttackNormal1/2/3, PlayerAttackJump, PlayerAttackFinish (fired by the player's weapon code on the attack
//   events). The weapon puppets Dm_CoopW_* now keep their real weapon's sound set (overlay) and fire the key when the
//   avatar starts a Cut* AS. SAVAGEWIND_COOP_SWINGSND=0: off.
// - Status effects: the player's code fires "ElectricShock" (both sets: sparks + sound) when shocked, "FrozenStart"
//   (sound) / "Frozen" (the ice, ELink) when frozen and "Frozen_End" when breaking out. The avatar fires them itself
//   when the other player's AS becomes DamageShock / Freeze / FreezeBreak. Friendly elemental arrows also carry the
//   native status flags. They show a tracked Chemical_Fire or Frozen effect while the status is active. For other
//   sources of ice, SAVAGEWIND_COOP_FROZENFX=1 enables the tracked Frozen effect. SAVAGEWIND_COOP_STATUSFX=0: off.
// Dev: `coop snd <key>` (sound key on the avatar), `coop snd both <key>`, `coop snd props`, `coop snd step`,
// `coop snd swing <key>` (on the weapon puppet).

// SAVAGEWIND_COOP_AVSTEPS=0: use legacy Dm_CoopStep + property set (off switch for partner footstep fix).
#define STEP_ACTOR "Dm_CoopStep"
#define STEP_ACTOR_VANILLA "PlayerFootStep"
#define STEP_NEAR_M 40.0f  // footsteps further from our Link than this are not played
#define RSUB_PL_FS_L 14
#define RSUB_PL_FS_R 15
#define RSUB_PL_LAND_FIRST 24
#define SCALE_TYPE_NORMAL 2
static bool avsteps_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(AVSTEPS);
    return on;
}
static struct { volatile int pending; int what; char key[64]; } snd_dev;  // `coop snd ...` (dev)
enum { SND_DEV_KEY, SND_DEV_BOTH, SND_DEV_PROPS, SND_DEV_STEP, SND_DEV_SWING, SND_DEV_GEAR, SND_DEV_REACT };
// (dev, 2026-11-18 sounds worker: which of the partner's actors makes the scraping sound) `coop snd mute <mask>`:
// 1 = the collision body parked, 2 = no footsteps, 4 = no swing sounds. Logged with the time (plat_now_ns) so a
// SAVAGEWIND_AUDIO_WAV recording can be cut into the phases.
static volatile unsigned snd_mute_dev, snd_mute_seq, snd_mute_said = ~0u;
static void snd_mute_log(void) {
    if (snd_mute_said == snd_mute_seq) return;
    snd_mute_said = snd_mute_seq;
    if (snd_mute_seq) LOG("[coop] snd: dev mute %u at %.3f s (command %u)\n", snd_mute_dev, plat_now_ns() / 1e9, snd_mute_seq);
}

static bool snd_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(SOUNDS);
    return on;
}
// Receiver: the sent effect properties whose names the avatar's sound set has too (each frame, and after the NPC's
// own update: astree_npc_hook).
// (2026-11-18: Link's walking sound on the partner sounded like a rock moving) The sent values are the
// sender's EFFECT set's (ELink). Its whole-number properties are enums, and the sound set (SLink) numbers the same
// names differently: seen live on grass, our player's sound set had マテリアル 9 / サブマテリアル 33 while the
// partner's effect set, on the same grass, sent 22 / 53 - written as they were, the avatar's sounds (and the step
// helper's, which got no material at all: 0) played another ground's sounds. So each whole-number value is turned
// into the sound set's number of the same thing, learned from our own player, whose two sets hold both numbers of
// the ground he stands on every frame (snd_learn). A value our player never had: the ground materials take our
// player's own (the partner is near: a footstep within STEP_NEAR_M), other enums are not written.
// SAVAGEWIND_COOP_SNDENUM=0: off (raw values, as before).
#define SND_ENUM_MAX 48
static struct { int n; int32_t e[SND_ENUM_MAX], s[SND_ENUM_MAX]; } snd_enum[COOP_FX_PROPS];
static struct FxMap snd_player_map, snd_step_map;
static bool snd_enum_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(SNDENUM), LOG("[coop] snd: effect -> sound enum values: %s\n", on ? "translated" : "raw");
    return on;
}
static bool snd_ground_prop(int i) {
    const char *n = coop_fx_prop_names[i];
    return !strcmp(n, "マテリアル") || !strcmp(n, "サブマテリアル") || !strcmp(n, "水マテリアル");
}
static void snd_learn(uint64_t pa) {
    if (!snd_enum_on() || !in_guest(pa) || !fx_map(pa, &fx_player_map, "player") ||
        !xl_map(xl_user(pa, XL_SLINK), &snd_player_map, "player sound"))
        return;
    uint64_t ev = LD64(fx_player_map.ui + 0x70), sv = LD64(snd_player_map.ui + 0x70);
    for (int i = 0; i < COOP_FX_PROPS; i++) {
        int ke = fx_player_map.idx[i], ks = snd_player_map.idx[i];
        if (ke < 0 || ks < 0 || fx_player_map.type[i] == XL_TYPE_FLOAT || snd_player_map.type[i] == XL_TYPE_FLOAT) continue;
        int32_t e = (int32_t)LD32(ev + (uint64_t)ke * 4), s = (int32_t)LD32(sv + (uint64_t)ks * 4);
        int j;
        for (j = 0; j < snd_enum[i].n && snd_enum[i].e[j] != e; j++) {}
        if (j < snd_enum[i].n) {
            if (snd_enum[i].s[j] != s) snd_enum[i].s[j] = s;  // (both sets update in the same frame: last pair wins)
            continue;
        }
        if (j >= SND_ENUM_MAX) continue;
        snd_enum[i].e[j] = e, snd_enum[i].s[j] = s, snd_enum[i].n++;
        static unsigned said;
        if (said++ < 40 || coop_look_log())
            LOG("[coop] snd: %s: effect value %d = sound value %d (learned from our player)\n", coop_fx_prop_names[i], e, s);
    }
}
// The tree's values as the sound set `m` numbers them (whole-number properties translated, see above).
static void snd_translate(const struct FxMap *m, const CoopAsTree *t, CoopAsTree *out) {
    *out = *t;
    if (!snd_enum_on()) return;
    uint64_t sv = in_guest(snd_player_map.ui) ? LD64(snd_player_map.ui + 0x70) : 0;
    if (!in_guest(sv)) sv = 0;
    for (int i = 0; i < COOP_FX_PROPS; i++) {
        if (m->idx[i] < 0 || !(t->fx_mask >> i & 1)) continue;
        bool sent_float = rp->fx_avatar_map.ui ? rp->fx_avatar_map.type[i] == XL_TYPE_FLOAT : m->type[i] == XL_TYPE_FLOAT;
        bool want_float = m->type[i] == XL_TYPE_FLOAT;
        if (sent_float && want_float) continue;
        if (sent_float != want_float) {  // (float in one set, whole number in the other)
            float f;
            if (sent_float) memcpy(&f, &t->fx[i], 4), out->fx[i] = (uint32_t)(int32_t)(isfinite(f) && fabsf(f) <= 1000000.0f ? f : 0);
            else f = (float)(int32_t)t->fx[i], memcpy(&out->fx[i], &f, 4);
            continue;
        }
        int32_t e = (int32_t)t->fx[i];
        int j;
        for (j = 0; j < snd_enum[i].n && snd_enum[i].e[j] != e; j++) {}
        if (j < snd_enum[i].n) out->fx[i] = (uint32_t)snd_enum[i].s[j];
        else if (snd_ground_prop(i) && sv && snd_player_map.idx[i] >= 0)
            out->fx[i] = LD32(sv + (uint64_t)snd_player_map.idx[i] * 4);
        else out->fx_mask &= ~(1u << i);
    }
}
static void snd_write(uint64_t actor, const CoopAsTree *t) {
    if (!snd_on() || !(t->flags & COOP_ASTREE_FX) || !xl_map(xl_user(actor, XL_SLINK), &rp->snd_avatar_map, "avatar sound"))
        return;
    CoopAsTree tt;
    snd_translate(&rp->snd_avatar_map, t, &tt);
    xl_write(&rp->snd_avatar_map, &tt);
}

// One property of a set by name: its index (-1: none) and type.
static int xl_prop(uint64_t ui, const char *name, int *type) {
    if (!ui) return -1;
    uint64_t tb = LD64(ui + 0x30), defs = in_guest(tb) ? LD64(tb + 0x48) : 0;
    unsigned n = in_guest(tb) ? LD32(tb + 0x44) & 0xffff : 0;
    for (unsigned j = 0; j < n && j < 64 && in_guest(defs); j++) {
        uint64_t d = LD64(defs + j * 8), nm = in_guest(d) ? LD64(d + 0x10) : 0;
        if (in_guest(nm) && !strcmp((const char *)(uintptr_t)nm, name)) {
            if (type) *type = (int)LD32(d + 0x60);
            return (int)j;
        }
    }
    return -1;
}
static void xl_set_raw(uint64_t ui, int k, uint32_t v) {
    if (!ui || k < 0) return;
    uint64_t vals = LD64(ui + 0x70);
    if (LD32(vals + (uint64_t)k * 4) == v) return;
    ST32(vals + (uint64_t)k * 4, v);
    ST64(ui + 0x68, LD64(ui + 0x68) | 1ull << (k & 63));
}
static void xl_set_float(uint64_t ui, const char *name, float f) {
    int type = -1, k = xl_prop(ui, name, &type);
    if (k < 0 || !isfinite(f)) return;
    uint32_t v;
    if (type == XL_TYPE_FLOAT) memcpy(&v, &f, 4);
    else v = (uint32_t)(int32_t)f;
    xl_set_raw(ui, k, v);
}
static void xl_set_int(uint64_t ui, const char *name, int32_t val) {
    int type = -1, k = xl_prop(ui, name, &type);
    if (k < 0) return;
    uint32_t v = (uint32_t)val;
    if (type == XL_TYPE_FLOAT) {
        float f = (float)val;
        memcpy(&v, &f, 4);
    }
    xl_set_raw(ui, k, v);
}
// The sent effect property `fx_name` as a float (false: not sent, or not a float on our side).
static bool rx_fx_float(const char *fx_name, float *out) {
    if (!rp->astree.active || !(rp->astree.rx.flags & COOP_ASTREE_FX)) return false;
    for (int i = 0; i < COOP_FX_PROPS; i++) {
        if (strcmp(coop_fx_prop_names[i], fx_name)) continue;
        if (!(rp->astree.rx.fx_mask >> i & 1) || rp->fx_avatar_map.idx[i] < 0 || rp->fx_avatar_map.type[i] != XL_TYPE_FLOAT) return false;
        memcpy(out, &rp->astree.rx.fx[i], 4);
        return isfinite(*out);
    }
    return false;
}
// The sent whole-number effect property `fx_name` translated to sound enum values when learned from our player.
static bool rx_fx_snd_enum(const char *fx_name, int32_t *out) {
    if (!rp->astree.active || !(rp->astree.rx.flags & COOP_ASTREE_FX)) return false;
    for (int i = 0; i < COOP_FX_PROPS; i++) {
        if (strcmp(coop_fx_prop_names[i], fx_name)) continue;
        if (!(rp->astree.rx.fx_mask >> i & 1) || rp->fx_avatar_map.idx[i] < 0 || rp->fx_avatar_map.type[i] == XL_TYPE_FLOAT) return false;
        int32_t e = (int32_t)rp->astree.rx.fx[i];
        if (!snd_enum_on()) { *out = e; return true; }
        for (int j = 0; j < snd_enum[i].n; j++)
            if (snd_enum[i].e[j] == e) { *out = snd_enum[i].s[j]; return true; }
        return false;
    }
    return false;
}

static void snd_dump(const char *tag, uint64_t ui) {
    if (!ui) { LOG("[coop] snd %s: no sound set\n", tag); return; }
    uint64_t tb = LD64(ui + 0x30), defs = LD64(tb + 0x48), vals = LD64(ui + 0x70);
    unsigned n = LD32(tb + 0x44) & 0xffff;
    LOG("[coop] snd %s: sound set %llx, %u properties\n", tag, (unsigned long long)ui, n);
    for (unsigned j = 0; j < n && j < 64 && in_guest(defs); j++) {
        uint64_t d = LD64(defs + j * 8), nm = in_guest(d) ? LD64(d + 0x10) : 0;
        uint32_t v = LD32(vals + j * 4);
        float f;
        memcpy(&f, &v, 4);
        LOG("[coop] snd %s:  %2u %s type %u = %g / %d\n", tag, j, in_guest(nm) ? (const char *)(uintptr_t)nm : "?",
            in_guest(d) ? LD32(d + 0x60) : 0, (double)f, (int)v);
    }
}

// The AS the avatar plays now in the body slot (tree mode), or "" (classified states: by COOP_ANIM_*).
static const char *snd_body_as(void) {
    return rp->astree.active && rp->astree.as[0] && rp->astree.as[0] < COOP_AS_NAME_COUNT ? coop_as_names[rp->astree.as[0]] : "";
}
static bool snd_feet_on_ground(const CoopState *rs) {
    const char *n = snd_body_as();
    if (n[0]) {
        static const char *const air[] = {"Swim", "Climb", "Ladder", "Parashawl", "Para", "Fall", "Jump", "Wall",
                                          "Surf", "Motorcycle", "Dead", "Die", "Freeze", "Ice", "Slipping", "Sand",
                                          "Wakeboard", "Tree", "Demo"};
        for (size_t i = 0; i < sizeof air / sizeof air[0]; i++)
            if (starts(n, air[i])) return false;
        return !strstr(n, "Horse") && !strstr(n, "ShieldRide") && !strstr(n, "Jump") && !strstr(n, "Fall");
    }
    int a = rs->anim;
    return a == COOP_ANIM_WALK || a == COOP_ANIM_RUN || a == COOP_ANIM_DASH || a == COOP_ANIM_SQUAT_MOVE ||
           a == COOP_ANIM_WAIT;
}
static float snd_dist_local(void) {
    if (!last_local.have) return 1e9f;
    float d2 = 0;
    for (int i = 0; i < 3; i++) d2 += (rp->avatar.pos[i] - last_local.pos[i]) * (rp->avatar.pos[i] - last_local.pos[i]);
    return sqrtf(d2);
}

// Footsteps: the helper on the landing foot fires the footstep key.
static bool step_fire(Cpu *c, const float at[3], const char *key, float speed_ms, int subtype, float fwd) {
    if (!rp->step_pup.actor || rp->step_pup.frames < 2 || (snd_mute_dev & 2)) return false;
    float m[12];
    memcpy(m, (void *)(uintptr_t)(rp->avatar.actor + ACTOR_MTX), sizeof m);
    m[3] = at[0], m[7] = at[1], m[11] = at[2];
    memcpy((void *)(uintptr_t)(rp->step_pup.actor + ACTOR_MTX), m, sizeof m);
    memcpy((void *)(uintptr_t)(rp->step_pup.actor + ACTOR_MTX2), m, sizeof m);
    uint64_t ui = xl_user(rp->step_pup.actor, XL_SLINK);
    if (!ui) return false;
    bool fix = avsteps_on();
    float hs, v, depth = 0.0f;
    bool has_depth = rx_fx_float("深さ(Rea)", &depth);
    float spd30 = rx_fx_float("水平速度", &hs) ? hs : (fix ? speed_ms / 30.0f : speed_ms);
    // Speed thresholds in PlayerFootStep (0.07, 0.15, 0.22) are in metres/30Hz-frame; ELink "水平速度" already is.
    xl_set_float(ui, "スピード", spd30);
    if (has_depth) xl_set_float(ui, "深さ(Rea)", depth);
    if (rx_fx_float("濡れ具合", &v)) {
        xl_set_float(ui, "足の濡れ具合", v);
        if (fix) xl_set_float(ui, "濡れ具合", v);
    }
    if (fix) {
        xl_set_int(ui, "リアクションサブタイプ", subtype);
        xl_set_int(ui, "スケールタイプ", SCALE_TYPE_NORMAL);
        xl_set_float(ui, "歩行前進度合", fwd);
        xl_set_float(ui, "勾配", 0.0f);
    }
    // (2026-11-18) The ground under the partner's feet (the helper's set had 0 there: some other ground's steps).
    if (snd_enum_on() && rp->astree.active && (rp->astree.rx.flags & COOP_ASTREE_FX) && xl_map(ui, &snd_step_map, "step helper sound")) {
        CoopAsTree g;
        snd_translate(&snd_step_map, &rp->astree.rx, &g);
        uint32_t keep = 0;
        for (int i = 0; i < COOP_FX_PROPS; i++)
            if (snd_ground_prop(i)) keep |= 1u << i;
        g.fx_mask &= keep;
        xl_write(&snd_step_map, &g);
        static unsigned said;
        if (said++ < 6 || coop_look_log())
            for (int i = 0; i < COOP_FX_PROPS; i++)
                if (snd_ground_prop(i) && snd_step_map.idx[i] >= 0)
                    LOG("[coop] snd: step %s: sent %d -> written %d%s\n", coop_fx_prop_names[i], (int)rp->astree.rx.fx[i],
                        (int)LD32(LD64(ui + 0x70) + (uint64_t)snd_step_map.idx[i] * 4), g.fx_mask >> i & 1 ? "" : " (not written)");
    }
    bool step_ok = xl_event(c, rp->step_pup.actor, key, XL_EV_SLINK);
    // Vanilla Player (FUN_71011f5fd8 -> FUN_71011f87cc) also fires WaterTrack* on GameROMPlayer when wading;
    // PlayerFootStep produces 0 samples when マテリアル is Water (8). BOTW zeroes 深さ(Rea) on the avatar
    // between ticks, so set 深さ(Rea) and 速度 on the avatar sound set right before firing WaterTrack*.
    bool wok = false;
    if (!strcmp(key, "PlayerFootStep") || !strcmp(key, "PlayerFootStepNaked")) {
        int32_t smat = -1, swmat = -1;
        rx_fx_snd_enum("マテリアル", &smat);
        rx_fx_snd_enum("水マテリアル", &swmat);
        if ((has_depth && depth > 0.005f) || smat == 8 || swmat == 8 ||
            smat == 11 || swmat == 11 || smat == 12 || swmat == 12 || smat == 35 || swmat == 35) {
            uint64_t av_ui = rp->avatar.actor && avatar_alive() && rp->avatar.frames >= 30 ? xl_user(rp->avatar.actor, XL_SLINK) : 0;
            if (av_ui) {
                xl_set_float(av_ui, "深さ(Rea)", depth > 0.005f ? depth : 0.02f);
                xl_set_float(av_ui, "速度", spd30);
                const char *wt = (swmat == 35 || smat == 35) ? "WaterTrackGrudge"
                               : (swmat == 12 || smat == 12) ? "WaterTrackBog"
                               : (swmat == 11 || smat == 11) ? "WaterTrackLava"
                                                             : "WaterTrack";
                wok = xl_event(c, rp->avatar.actor, wt, XL_EV_SLINK);
                if (rp->steps.fired < 30 || coop_look_log())
                    LOG("[coop] snd: water step %s (depth %.2f, spd %.3f) -> %s\n", wt, depth, spd30,
                        wok ? "fired" : "no sound set");
            }
        }
    }
    return step_ok || wok;
}
static void steps_frame(Cpu *c, const CoopState *rs, bool have) {
    static int on = -1;
    const char *want = avsteps_on() ? STEP_ACTOR_VANILLA : STEP_ACTOR;
    if (on < 0) {
        on = snd_on() && sw_on(STEPS) && (avsteps_on() || pack_exists(STEP_ACTOR));
        LOG("[coop] snd: the other player's footsteps: %s (%s)\n", on ? "on" : "off (switched off, or no Dm_CoopStep in the overlay)",
            want);
    }
    bool av = rp->avatar.actor && avatar_alive() && rp->avatar.frames >= 30;
    bool near = av && have && snd_dist_local() < STEP_NEAR_M;
    if (!pup_need(c, &rp->step_pup, on && near ? want : "")) {
        rp->steps.prev_ns = 0;
        return;
    }
    rp->step_pup.frames++;
    uint64_t now = plat_now_ns();
    float speed = 0, fwd = 1.0f;  // avatar's horizontal speed (m/s) and forward alignment in [-1, 1]
    if (rp->steps.prev_ns && now > rp->steps.prev_ns) {
        float dx = rp->avatar.pos[0] - rp->steps.prev_pos[0], dz = rp->avatar.pos[2] - rp->steps.prev_pos[2];
        float d = sqrtf(dx * dx + dz * dz);
        speed = d / (float)((now - rp->steps.prev_ns) / 1e9);
        if (!isfinite(speed) || speed > 40) speed = 0;
        else if (d > 1e-4f) {
            const float *am = (const float *)(uintptr_t)(rp->avatar.actor + ACTOR_MTX);
            fwd = (dx * am[2] + dz * am[10]) / d;
            if (!isfinite(fwd)) fwd = 1.0f;
            else if (fwd < -1.0f) fwd = -1.0f;
            else if (fwd > 1.0f) fwd = 1.0f;
        }
    }
    memcpy(rp->steps.prev_pos, rp->avatar.pos, sizeof rp->steps.prev_pos);
    rp->steps.prev_ns = now;
    // Bare feet: no lower armor on the other player.
    bool naked = have && !rs->armor[2][0];
    // Landings (the body AS becomes a landing).
    // (coop-multi: static uint16_t was_as; -> per avatar, avl)
    // (coop-multi: static uint8_t was_seq; -> per avatar, avl)
    uint16_t as0 = rp->astree.active ? rp->astree.as[0] : 0;
    if (as0 && (as0 != rp->avl.st_was_as || rp->astree.seq[0] != rp->avl.st_was_seq)) {
        const char *n = coop_as_names[as0];
        if (!strcmp(n, "Land") || starts(n, "LandDamage") || !strcmp(n, "CutJumpLand") || !strcmp(n, "CutFallLand") ||
            !strcmp(n, "LadderLand")) {
            float at[3] = {rp->avatar.pos[0], rp->avatar.pos[1], rp->avatar.pos[2]};
            bool ok = step_fire(c, at, naked ? "PlayerLandNaked" : "PlayerLand", speed, RSUB_PL_LAND_FIRST, 1.0f);
            rp->steps.land_ns = now;
            if (rp->steps.fired++ < 30 || coop_look_log()) LOG("[coop] snd: the other player lands (%s): %s\n", n, ok ? "fired" : "no sound set");
        }
    }
    rp->avl.st_was_as = as0, rp->avl.st_was_seq = rp->astree.seq[0];
    if (!snd_feet_on_ground(rs) || speed < 0.4f) {
        rp->steps.up[0] = rp->steps.up[1] = false;
        return;
    }
    static const char *const ankle[2] = {"Ankle_L", "Ankle_R"};
    float root = ((const float *)(uintptr_t)(rp->avatar.actor + ACTOR_MTX))[7];
    for (int f = 0; f < 2; f++) {
        float b[12];
        if (!bone_matrix(c, rp->avatar.actor, ankle[f], b)) continue;
        float h = b[7] - root;
        if (!isfinite(h) || fabsf(h) > 3) continue;
        if (!rp->steps.floor[f] || h < rp->steps.floor[f]) rp->steps.floor[f] = h;
        else rp->steps.floor[f] += 0.002f;  // (slowly up again: slopes, stairs)
        if (h > rp->steps.floor[f] + 0.06f) rp->steps.up[f] = true;
        else if (rp->steps.up[f] && h < rp->steps.floor[f] + 0.025f && now - rp->steps.last_ns[f] > 180000000ull &&
                 now - rp->steps.land_ns > 300000000ull) {
            rp->steps.up[f] = false;
            rp->steps.last_ns[f] = now;
            float at[3] = {b[3], b[7], b[11]};
            bool ok = step_fire(c, at, naked ? "PlayerFootStepNaked" : "PlayerFootStep", speed,
                                f == 0 ? RSUB_PL_FS_L : RSUB_PL_FS_R, fwd);
            if (rp->steps.fired++ < 30 || coop_look_log())
                LOG("[coop] snd: footstep %s (%.1f m/s, %s) -> %s\n", ankle[f] + 6, speed, naked ? "bare" : "shod",
                    ok ? "fired" : "no sound set");
        }
    }
}

// Sword swings: the weapon puppet fires its weapon's attack sound when the avatar starts an attack AS.
static const char *swing_key(const char *as) {
    if (!strcmp(as, "CutS2")) return "PlayerAttackNormal2";
    if (!strcmp(as, "CutS3") || !strcmp(as, "CutS4")) return "PlayerAttackNormal3";
    if (!strcmp(as, "CutSF") || !strcmp(as, "CutJustFinish") || !strcmp(as, "CutRodeoFinish") || !strcmp(as, "CutChargeF") ||
        !strcmp(as, "CutChargeLswordSpin"))
        return "PlayerAttackFinish";
    if (!strcmp(as, "CutJumpSt") || !strcmp(as, "CutFall") || !strcmp(as, "CutJumpHorseRide")) return "PlayerAttackJump";
    if (!strcmp(as, "CutS1") || !strcmp(as, "CutDash") || !strcmp(as, "CutHorseRide") || !strcmp(as, "CutAfterJust") ||
        !strcmp(as, "CutJustRush") || !strcmp(as, "CutRodeoRush") || !strcmp(as, "CutNinja") || !strcmp(as, "CutReverse") ||
        !strcmp(as, "CutShieldRide") || !strcmp(as, "CutZoraRide") || !strcmp(as, "CutAfterJump"))
        return "PlayerAttackNormal1";
    return NULL;
}
static const char *swing_key_anim(int a) {
    switch (a) {
    case COOP_ANIM_CUT1: case COOP_ANIM_CUT_DASH: return "PlayerAttackNormal1";
    case COOP_ANIM_CUT2: return "PlayerAttackNormal2";
    case COOP_ANIM_CUT3: return "PlayerAttackNormal3";
    case COOP_ANIM_CUT_FINISH: case COOP_ANIM_CUT_SPIN: return "PlayerAttackFinish";
    case COOP_ANIM_CUT_JUMP_ST: return "PlayerAttackJump";
    default: return NULL;
    }
}
static bool swing_fire(Cpu *c, const char *key) {
    struct Pup *p = &rp->gear_pup[COOP_GEAR_WEAPON];
    if (!p->actor || !pup_alive(p) || strncmp(p->name, "Dm_CoopW_", 9) || (snd_mute_dev & 4)) return false;
    return xl_event(c, p->actor, key, XL_EV_SLINK);
}
static void swings_frame(Cpu *c, const CoopState *rs, bool have) {
    static int on = -1;
    if (on < 0) on = snd_on() && sw_on(SWINGSND),
                LOG("[coop] snd: sword swing sounds on the weapon puppet: %s\n", on ? "on" : "off");
    // (coop-multi: static uint16_t was[2]; -> per avatar, avl)
    // (coop-multi: static uint8_t was_seq[2]; -> per avatar, avl)
    // (coop-multi: static int was_anim = -1; -> per avatar, avl)
    // (coop-multi: static uint8_t was_anim_seq; -> per avatar, avl)
    static unsigned said;
    if (!on || !rp->avatar.actor || !avatar_alive() || !local_in_world() || !have) return;
    const char *key = NULL, *why = "";
    if (rp->astree.active) {
        static const int idx[2] = {0, 1 * COOP_AS_LAYERS};  // body slot 0.0, upper body 1.0
        // (the same AS starting in both slots in one frame is one swing: the first slot that starts one wins)
        for (int k = 0; k < 2; k++) {
            uint16_t a = rp->astree.as[idx[k]];
            uint8_t s = rp->astree.seq[idx[k]];
            if (!key && a && a < COOP_AS_NAME_COUNT && (a != rp->avl.sw_was[k] || s != rp->avl.sw_was_seq[k]))
                key = swing_key(coop_as_names[a]), why = coop_as_names[a];
            rp->avl.sw_was[k] = a, rp->avl.sw_was_seq[k] = s;
        }
        rp->avl.sw_was_anim = -1;
    } else {
        if (rs->anim != rp->avl.sw_was_anim || rs->anim_seq != rp->avl.sw_was_anim_seq) key = swing_key_anim(rs->anim), why = "classified";
        rp->avl.sw_was_anim = rs->anim, rp->avl.sw_was_anim_seq = rs->anim_seq;
    }
    if (!key) return;
    bool ok = swing_fire(c, key);
    if (said++ < 40 || coop_look_log()) LOG("[coop] snd: swing %s (%s) -> %s\n", key, why, ok ? "fired" : "no weapon puppet with sounds");
}

// (PARTNERSND, 2026-12-12, GitHub #112: "the partner's action sounds, not only voices") Bow and shield sounds are fired
// by the player's CODE on the gear's own sound set, not by AS events (the bow's .bas files and Player_Bow*.bas have
// none), so the avatar's AS never plays them:
// - bow draw: "Charge" (bow sets Weapon_Bow_Wood / _Metal / ..., container of Bow_Draw0..5), fired when the bow starts
//   its Charge AS (FUN_7100765f24); here when the partner's upper body starts BowCharge.
// - bow shot: "Release1" (Bow_Release1; Release2/3/5 for the multi-shot bows, ReleaseEmpty with no arrow), fired by
//   FUN_71007fe784 on the bow; here when the partner starts BowShoot.
// - shield block: the reaction code (FUN_71011f6eb4) fires "Guard_<attacker material>" (Metal / Wood / Bone) or
//   "Guard" on the guarding actor's set (Weapon_Shield_Wood: Guard_Metal_Wood_0..3 ...). Nothing sent says that the
//   partner blocked; their face AS FaceShieldGuard (the block grunt PV200) starts on a block, so "Guard" is fired on
//   the shield puppet then (the attacker's material is not known: the plain Guard_0..3).
// - parry (GuardJust): the reaction sound emitter's "GuardJust" (ReactionHit: Shield_JustGird), at the avatar.
// The gear puppets (Dm_CoopW_Bow_* / _Shield_*) already carry their weapon's sound set (build_overlay.py PUPPET_SLINK).
// Each fire takes a handle: "live" in the log = the game made a sound event for the key. SAVAGEWIND_COOP_GEARSND=0: off.
static bool reaction_sound(Cpu *c, const char *key, const float at[3]);  // (coop/pvp.inc)
static bool slink_live_sound(uint64_t h);                                 // (below)
// (dev check, SAVAGEWIND_COOP_SNDWATCH=1) How long each sound event we fire stays alive: a sound the mixer really
// plays lives about as long as its sample; one that is dropped dies at once. Logged when it ends.
#define SNDW_N 8
static struct { uint64_t ev, t0; uint32_t id; char key[24]; } sndw[SNDW_N];
static bool sndw_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(SNDWATCH);
    return on;
}
static void snd_watch_add(const char *key, uint64_t h) {
    if (!sndw_on() || !slink_live_sound(h)) return;
    for (int i = 0; i < SNDW_N; i++)
        if (!sndw[i].ev) {
            sndw[i].ev = LD64(h + 0x10), sndw[i].id = LD32(h + 0x18), sndw[i].t0 = plat_now_ns();
            snprintf(sndw[i].key, sizeof sndw[i].key, "%s", key);
            return;
        }
}
static void snd_watch_tick(void) {
    if (!sndw_on()) return;
    uint64_t now = plat_now_ns();
    for (int i = 0; i < SNDW_N; i++) {
        if (!sndw[i].ev) continue;
        bool alive = in_guest(sndw[i].ev + 0x24) && LD32(sndw[i].ev + 0x20) == sndw[i].id;
        if (alive && now - sndw[i].t0 < 10000000000ull) continue;
        LOG("[coop] snd: watch %s lived %.0f ms%s\n", sndw[i].key, (now - sndw[i].t0) / 1e6, alive ? " (still alive, dropped)" : "");
        sndw[i].ev = 0;
    }
}
static uint64_t gearsnd_h;
static bool gearsnd_on(void) {
    static int on = -1;
    if (on < 0) on = snd_on() && sw_on(GEARSND),
                LOG("[coop] snd: the partner's bow and shield sounds: %s\n", on ? "on" : "off");
    return on;
}
// `key` on the gear puppet `g` (its name must start with `prefix`); true = a live sound event.
static bool gear_snd_fire(Cpu *c, int g, const char *prefix, const char *key) {
    struct Pup *p = &rp->gear_pup[g];
    if (!p->actor || !pup_alive(p) || strncmp(p->name, prefix, strlen(prefix))) return false;
    if (!gearsnd_h) gearsnd_h = (uint64_t)(uintptr_t)hle_alloc(0x20);
    if (!gearsnd_h) return false;
    memset((void *)(uintptr_t)gearsnd_h, 0, 0x20);
    if (!xl_event_h(c, p->actor, key, XL_EV_SLINK, gearsnd_h) || !slink_live_sound(gearsnd_h)) return false;
    snd_watch_add(key, gearsnd_h);
    return true;
}
enum { GS_DRAW, GS_SHOOT, GS_GUARD, GS_PARRY };
static void gearsnd_frame(Cpu *c, const CoopState *rs, bool have) {
    if (!gearsnd_on() || !rp->avatar.actor || !avatar_alive() || rp->avatar.frames < 30 || !local_in_world() || !have) return;
    bool want[4] = {false, false, false, false};
    if (rp->astree.active) {
        for (int i = 0; i < COOP_AS_SLOTS * COOP_AS_LAYERS; i++) {
            uint16_t a = rp->astree.as[i];
            uint8_t s = rp->astree.seq[i];
            if (a && a < COOP_AS_NAME_COUNT && (a != rp->avl.gs_was[i] || s != rp->avl.gs_was_seq[i])) {
                const char *n = coop_as_names[a];
                if (starts(n, "BowCharge")) want[GS_DRAW] = true;
                else if (starts(n, "BowShoot")) want[GS_SHOOT] = true;
                else if (!strcmp(n, "FaceShieldGuard") || !strcmp(n, "GuardBreak")) want[GS_GUARD] = true;
                else if (!strcmp(n, "GuardJust")) want[GS_PARRY] = true;
            }
            rp->avl.gs_was[i] = a, rp->avl.gs_was_seq[i] = s;
        }
        rp->avl.gs_was_up = -1;
    } else {
        int u = rs->anim_upper;
        if (u != rp->avl.gs_was_up || rs->anim_upper_seq != rp->avl.gs_was_up_seq) {
            if (u == COOP_ANIM_UPPER_BOW && rp->avl.gs_was_up != COOP_ANIM_UPPER_BOW) want[GS_DRAW] = true;
            if (u == COOP_ANIM_UPPER_BOW_SHOOT) want[GS_SHOOT] = true;
            if (u == COOP_ANIM_UPPER_GUARD_JUST) want[GS_PARRY] = true;
        }
        rp->avl.gs_was_up = u, rp->avl.gs_was_up_seq = rs->anim_upper_seq;
    }
    static unsigned said;
    uint64_t now = plat_now_ns();
    for (int k = 0; k < 4; k++) {
        if (!want[k] || now - rp->avl.gs_ns[k] < 150000000ull) continue;  // (the same AS starting in two slots: one sound)
        rp->avl.gs_ns[k] = now;
        const char *key = k == GS_DRAW ? "Charge" : k == GS_SHOOT ? "Release1" : k == GS_GUARD ? "Guard" : "GuardJust";
        bool ok;
        if (k == GS_PARRY) {
            float at[3] = {rp->avatar.pos[0], rp->avatar.pos[1] + 1.0f, rp->avatar.pos[2]};
            ok = reaction_sound(c, key, at);
        } else ok = gear_snd_fire(c, k == GS_GUARD ? COOP_GEAR_SHIELD : COOP_GEAR_BOW, k == GS_GUARD ? "Dm_CoopW_Shield_" : "Dm_CoopW_Bow_", key);
        if (said++ < 60 || coop_look_log())
            LOG("[coop] snd: partner %s: %s -> %s at %.3f s\n", k == GS_DRAW ? "draws the bow" : k == GS_SHOOT ? "shoots" : k == GS_GUARD ? "blocks" : "parries",
                key, ok ? "live sound" : "no sound (no puppet / key)", now / 1e9);
    }
}

// (PARTNERSND2, 2026-12-13, GitHub #112 round 2: "the rest of the partner's sounds") Player sounds that the player's
// CODE fires by key on its own sound set (GameROMPlayer, which the avatar Dm_CoopLinkS has too), so the avatar playing
// the same AS stays silent. Found with local/xlink_dump.py (the set's AS triggers) and Ghidra:
// - climbing: each hand / foot that grips the wall is a reaction of kind 0x18 (FUN_71011f5fd8 case 0x18): the key is
//   "PlayerClimb" + Hard / Strong / Weak + FootL / FootR / HandL / HandR (FUN_71011f6abc on the player). The sets'
//   ClimbMove / ClimbWait have no AS trigger and the AS events are only voices. Here: while the avatar's body plays
//   ClimbMove, a wrist / ankle bone that moved and comes to rest (it grips) fires PlayerClimbStrong<limb>_, the
//   "moving forward" child of PlayerClimbStrong<limb> (that key switches on 壁登り方向, which the avatar's set never
//   gets: fired on the avatar it made no sound, probe 2026-12-13; the child did). The material arranges the sample.
// - paraglider: ParaEquipOn / ParaEquipOff have no trigger: "ParashawlEquip" / "ParashawlUnEquip" are code. The glide
//   loop "ParashawlGlideMove" belongs to the player's Act-slot action パラショール滑空 (an action state, never an AS of
//   the avatar): fired with a handle while the avatar plays ParashawlGlide and stopped when it ends.
// - item pickup: the AS Get has an empty trigger: "Get" (Pl_Get00..02) is code; fired when the avatar starts Get.
// Not here (round 2 report): swimming (AS triggers SwimMove / SwimWait / SwimDash ... already on the avatar),
// eating (the PauseMenuPlayer set's Eat_* triggers: no such set on the avatar), runes (their own actors' sets).
// SAVAGEWIND_COOP_ACTSND=0: off.
static uint64_t actsnd_h;
static void status_effect_stop(Cpu *c, uint64_t h);  // (below)
static bool actsnd_on(void) {
    static int on = -1;
    if (on < 0) on = snd_on() && sw_on(ACTSND),
                LOG("[coop] snd: the partner's climbing, paraglider and pickup sounds: %s\n", on ? "on" : "off");
    return on;
}
// `key` on the avatar's own sound set (the player's), with handle `h` (0x20 bytes); true = a live sound event.
static bool avatar_snd_live(Cpu *c, const char *key, uint64_t h) {
    if (!h || !rp->avatar.actor || !avatar_alive()) return false;
    memset((void *)(uintptr_t)h, 0, 0x20);
    if (!xl_event_h(c, rp->avatar.actor, key, XL_EV_SLINK, h) || !slink_live_sound(h)) return false;
    snd_watch_add(key, h);
    return true;
}
enum { AC_GET, AC_PARA_ON, AC_PARA_OFF, AC_N };
static void actsnd_frame(Cpu *c, const CoopState *rs, bool have) {
    bool near = have && last_local.have && dist3(last_local.pos, rs->pos) <= STEP_NEAR_M;
    bool on = actsnd_on() && rp->avatar.actor && avatar_alive() && rp->avatar.frames >= 30 && local_in_world() && near && rp->astree.active;
    if (!actsnd_h) actsnd_h = (uint64_t)(uintptr_t)hle_alloc(0x20);
    if (!rp->avl.glide_h) rp->avl.glide_h = (uint64_t)(uintptr_t)hle_alloc(0x20);
    // (GETSND, GitHub #196) Partner item pickup sound ("Get") is OFF by default: players heard a loud pickup chime
    // whenever their friend picked up items. SAVAGEWIND_COOP_GETSND=1: on.
    static int getsnd_c = -1;
    if (getsnd_c < 0) {
        const char *v = sw_text(GETSND);
        getsnd_c = v && !strcmp(v, "1");
    }
    static unsigned said;
    uint64_t now = plat_now_ns();
    bool glide = false, want[AC_N] = {false, false, false};
    if (on) {
        for (int i = 0; i < COOP_AS_SLOTS * COOP_AS_LAYERS; i++) {
            uint16_t a = rp->astree.as[i];
            uint8_t s = rp->astree.seq[i];
            const char *n = a && a < COOP_AS_NAME_COUNT ? coop_as_names[a] : "";
            if (!strcmp(n, "ParashawlGlide")) glide = true;
            if (n[0] && (a != rp->avl.ac_was[i] || s != rp->avl.ac_was_seq[i])) {
                if (!strcmp(n, "Get") && getsnd_c) want[AC_GET] = true;
                else if (!strcmp(n, "ParaEquipOn")) want[AC_PARA_ON] = true;
                else if (!strcmp(n, "ParaEquipOff")) want[AC_PARA_OFF] = true;
            }
            rp->avl.ac_was[i] = a, rp->avl.ac_was_seq[i] = s;
        }
        for (int k = 0; k < AC_N; k++) {
            if (!want[k] || now - rp->avl.as_ns[k] < 300000000ull) continue;
            rp->avl.as_ns[k] = now;
            const char *key = k == AC_GET ? "Get" : k == AC_PARA_ON ? "ParashawlEquip" : "ParashawlUnEquip";
            bool ok = avatar_snd_live(c, key, actsnd_h);
            if (said++ < 60 || coop_look_log())
                LOG("[coop] snd: partner %s: %s -> %s at %.3f s\n", k == AC_GET ? "picks up" : k == AC_PARA_ON ? "opens the paraglider" : "closes the paraglider",
                    key, ok ? "live sound" : "no sound", now / 1e9);
        }
    }
    // The glide loop. (GLIDELOOP, GitHub #118 bug 8, 2026-12-13) OFF by default: players heard it "extremely loud" on
    // the other screen since 0.6.3 (the loop's volume follows our own Link's wind and speed values, which the partner's
    // figure does not have). Open / close sounds stay. SAVAGEWIND_COOP_GLIDELOOP=1: on.
    static int gl_c = -1;
    if (gl_c < 0) {
        const char *v = sw_text(GLIDELOOP);
        gl_c = v && v[0] == '1';
    }
    if (!gl_c) glide = false;
    if (glide && !rp->avl.gliding) {
        uint64_t ui = xl_user(rp->avatar.actor, XL_SLINK);
        if (ui) xl_set_float(ui, "水平前進度合", 1.0f);  // (not sent; the forward-flying variant)
        bool ok = avatar_snd_live(c, "ParashawlGlideMove", rp->avl.glide_h);
        if (said++ < 60 || coop_look_log()) LOG("[coop] snd: partner glides: ParashawlGlideMove -> %s at %.3f s\n", ok ? "live sound" : "no sound", now / 1e9);
    } else if (!glide && rp->avl.gliding) {
        bool was = slink_live_sound(rp->avl.glide_h);
        status_effect_stop(c, rp->avl.glide_h);
        if (said++ < 60 || coop_look_log()) LOG("[coop] snd: partner stops gliding: loop %s at %.3f s\n", was ? "stopped" : "was not live", now / 1e9);
    }
    rp->avl.gliding = glide;
    // Climbing: a limb that moved and now rests on the wall grips.
    bool climb = on && !strcmp(snd_body_as(), "ClimbMove") && snd_dist_local() < STEP_NEAR_M;
    if (!climb) {
        rp->avl.cl_have = false;
        memset(rp->avl.cl_peak, 0, sizeof rp->avl.cl_peak);
        return;
    }
    static const char *const bone[4] = {"Wrist_L", "Wrist_R", "Ankle_L", "Ankle_R"};
    static const char *const key[4] = {"PlayerClimbStrongHandL_", "PlayerClimbStrongHandR_", "PlayerClimbStrongFootL_", "PlayerClimbStrongFootR_"};
    float dt = rp->avl.cl_have && now > rp->avl.cl_prev_ns ? (float)((now - rp->avl.cl_prev_ns) / 1e9) : 0.0f;
    for (int l = 0; l < 4; l++) {
        float b[12];
        if (!bone_matrix(c, rp->avatar.actor, bone[l], b)) continue;
        float p[3] = {b[3], b[7], b[11]};
        if (dt > 0.004f && dt < 0.25f) {
            float d2 = 0;
            for (int i = 0; i < 3; i++) d2 += (p[i] - rp->avl.cl_prev[l][i]) * (p[i] - rp->avl.cl_prev[l][i]);
            float v = sqrtf(d2) / dt;
            if (isfinite(v) && v < 20.0f) {
                if (v > rp->avl.cl_peak[l]) rp->avl.cl_peak[l] = v;
                if (rp->avl.cl_peak[l] > 0.6f && v < 0.15f && now - rp->avl.cl_ns[l] > 200000000ull) {
                    rp->avl.cl_peak[l] = 0;
                    rp->avl.cl_ns[l] = now;
                    bool ok = avatar_snd_live(c, key[l], actsnd_h);
                    if (said++ < 60 || coop_look_log())
                        LOG("[coop] snd: partner climbs: %s -> %s at %.3f s\n", key[l], ok ? "live sound" : "no sound", now / 1e9);
                }
            }
        }
        memcpy(rp->avl.cl_prev[l], p, sizeof p);
    }
    rp->avl.cl_prev_ns = now;
    rp->avl.cl_have = true;
}

// (PARTNERSND3, 2026-12-13, GitHub #112 round 3) Rune and eating sounds of the partner.
// - Magnesis: the grab / moving / release sounds are the reaction sound set's (ReactionHit: MagneCatchCatch =
//   SE_MagneCatch_Catch, MagneCatchMoving = SE_MagneCatch_Moving, MagneCatchRelease = SE_MagneCatch_Disappear), placed
//   at the held object like the game's; the Slate's hold hum is the Magnesis glove's set (Item_Magnetglove: "Launch" =
//   SE_MagneCatch_Hold), carried here by the model-less helper Dm_CoopMagneSnd at the avatar's left hand (overlay).
//   Driven by the sent COOP_FLAG_MAGBEAM / magbeam_tip (the partner holds something). SAVAGEWIND_COOP_MAGNESND=0: off.
// - Eating / drinking from the menu: the pause-menu Link's set (PauseMenuPlayer) fires them from its clips' triggers
//   (Eat_Normal: Eating_L at frame 12, EatDrinkL at 64; ...: local/xlink_dump.py). The avatar has no such set: the
//   helper Dm_CoopEatSnd (overlay, that set only) at the avatar's head plays the same keys at the same frames when the
//   avatar starts eating (coop/eat.inc). SAVAGEWIND_COOP_EATSND=0: off.
// - Remote bombs: coop/pvp.inc bombsnd_frame (the helper Dm_CoopBombSnd with the bomb's set).
static bool reaction_sound_h(Cpu *c, const char *key, const float at[3], uint64_t h);  // (coop/pvp.inc)
static void reaction_sound_move(uint64_t h, const float at[3]);                          // (coop/pvp.inc)
// A model-less sound helper at `at` (no rotation).
static void snd_helper_place(struct Pup *p, const float at[3]) {
    if (!p->actor || !pup_alive(p)) return;
    float m[12] = {1, 0, 0, at[0], 0, 1, 0, at[1], 0, 0, 1, at[2]};
    memcpy((void *)(uintptr_t)(p->actor + ACTOR_MTX), m, sizeof m);
    memcpy((void *)(uintptr_t)(p->actor + ACTOR_MTX2), m, sizeof m);
    p->frames++;
}
// `key` on the helper's own sound set with handle h (0: none); true = a live sound event (h given) / fired.
static bool snd_helper_fire(Cpu *c, struct Pup *p, const char *key, uint64_t h) {
    if (!p->actor || !pup_alive(p) || p->frames < 2) return false;
    if (!h) return xl_event(c, p->actor, key, XL_EV_SLINK);
    memset((void *)(uintptr_t)h, 0, 0x20);
    if (!xl_event_h(c, p->actor, key, XL_EV_SLINK, h) || !slink_live_sound(h)) return false;
    snd_watch_add(key, h);
    return true;
}
static void magne_snd_frame(Cpu *c, const CoopState *rs, bool have) {
    static int on = -1, helper = -1;
    if (on < 0) {
        on = snd_on() && sw_on(MAGNESND);
        helper = pack_exists("Dm_CoopMagneSnd");
        LOG("[coop] snd: the partner's Magnesis sounds: %s (hold hum helper %s)\n", on ? "on" : "off", helper ? "in the overlay" : "missing: old overlay");
    }
    static unsigned said;
    if (!rp->avl.mg_h) rp->avl.mg_h = (uint64_t)(uintptr_t)hle_alloc(0x20), rp->avl.mg_move_h = (uint64_t)(uintptr_t)hle_alloc(0x20);
    bool av = on && have && rp->avatar.actor && avatar_alive() && rp->avatar.frames >= 30 && local_in_world();
    bool hold = av && (rs->flags & COOP_FLAG_MAGBEAM) && isfinite(rs->magbeam_tip[0] + rs->magbeam_tip[1] + rs->magbeam_tip[2]);
    uint64_t now = plat_now_ns();
    float hand[3] = {rp->avatar.pos[0], rp->avatar.pos[1] + 1.2f, rp->avatar.pos[2]}, b[12];
    if (av && bone_matrix(c, rp->avatar.actor, "Weapon_L", b)) hand[0] = b[3], hand[1] = b[7], hand[2] = b[11];
    // the helper: only while holding (its hum is fired once it exists)
    if (helper && pup_need(c, &rp->magne_snd_pup, hold ? "Dm_CoopMagneSnd" : "")) {
        snd_helper_place(&rp->magne_snd_pup, hand);
        if (!slink_live_sound(rp->avl.mg_h) && rp->magne_snd_pup.frames == 3) {
            bool ok = snd_helper_fire(c, &rp->magne_snd_pup, "Launch", rp->avl.mg_h);
            if (said++ < 40 || coop_look_log()) LOG("[coop] snd: partner's Magnesis hold hum: Launch -> %s at %.3f s\n", ok ? "live sound" : "no sound", now / 1e9);
        }
    }
    if (hold && !rp->avl.mg_on) {
        memcpy(rp->avl.mg_tip, rs->magbeam_tip, 12);
        bool ok = reaction_sound_h(c, "MagneCatchCatch", rp->avl.mg_tip, 0);
        rp->avl.mg_moving = false, rp->avl.mg_ns = now, rp->avl.mg_still_ns = now;
        if (said++ < 40 || coop_look_log()) LOG("[coop] snd: partner's Magnesis grabs: MagneCatchCatch -> %s at %.3f s\n", ok ? "live sound" : "no sound", now / 1e9);
    } else if (hold) {  // the moving loop while the held object moves (over 0.6 m/s; stopped after 0.3 s under 0.25 m/s)
        double dt = (now - rp->avl.mg_ns) / 1e9;
        float d2 = 0;
        for (int i = 0; i < 3; i++) d2 += (rs->magbeam_tip[i] - rp->avl.mg_tip[i]) * (rs->magbeam_tip[i] - rp->avl.mg_tip[i]);
        float v = dt > 0.001 ? sqrtf(d2) / (float)dt : 0.0f;
        memcpy(rp->avl.mg_tip, rs->magbeam_tip, 12);
        rp->avl.mg_ns = now;
        if (v > 0.25f) rp->avl.mg_still_ns = now;
        if (!rp->avl.mg_moving && v > 0.6f && v < 60.0f) {
            rp->avl.mg_moving = reaction_sound_h(c, "MagneCatchMoving", rp->avl.mg_tip, rp->avl.mg_move_h);
            if (said++ < 40 || coop_look_log()) LOG("[coop] snd: partner's Magnesis moves it: MagneCatchMoving -> %s at %.3f s\n", rp->avl.mg_moving ? "live sound" : "no sound", now / 1e9);
        } else if (rp->avl.mg_moving && now - rp->avl.mg_still_ns > 300000000ull) {
            status_effect_stop(c, rp->avl.mg_move_h);
            rp->avl.mg_moving = false;
        } else if (rp->avl.mg_moving) reaction_sound_move(rp->avl.mg_move_h, rp->avl.mg_tip);
    } else if (rp->avl.mg_on) {
        status_effect_stop(c, rp->avl.mg_move_h);
        status_effect_stop(c, rp->avl.mg_h);
        rp->avl.mg_moving = false;
        bool ok = av && reaction_sound_h(c, "MagneCatchRelease", rp->avl.mg_tip, 0);
        if (said++ < 40 || coop_look_log()) LOG("[coop] snd: partner's Magnesis lets go: MagneCatchRelease -> %s at %.3f s\n", ok ? "live sound" : "no sound", now / 1e9);
    }
    rp->avl.mg_on = hold;
}
// The pause-menu Link's eat clips' sound triggers (frame at 30 fps, key), per COOP_EAT_* case (Food and Fairy: none in
// their clips Eat_OneHand_R / Eat_Fairy; the fairy's EatingFairy is fired here at once).
static const struct { int frame; const char *key; } eat_snd_keys[COOP_EAT_MAX + 1][6] = {
    [COOP_EAT_DISH] = {{12, "Eating_L"}, {64, "EatDrinkL"}},
    [COOP_EAT_SKEWER] = {{12, "Eating_BBQ"}, {66, "EatDrinkL"}, {90, "Eatind_L_End"}},
    [COOP_EAT_BIZARRE] = {{27, "Eating_S_Hard"}, {28, "Eating_L"}, {90, "Eatind_L_End"}},
    [COOP_EAT_HARD] = {{10, "Eating_S_Hard"}, {18, "Eating_L"}, {29, "Eating_S"}, {64, "EatDrinkL"}, {90, "Eatind_L_End"}},
    [COOP_EAT_DRINK] = {{26, "EatDrink"}, {46, "EatSwallow"}},
    [COOP_EAT_FAIRY] = {{10, "EatingFairy"}},
};
static void eat_snd_frame(Cpu *c) {
    static int on = -1;
    if (on < 0) {
        on = snd_on() && sw_on(EATSND) && pack_exists("Dm_CoopEatSnd");
        LOG("[coop] snd: the partner's eating sounds: %s\n", on ? "on" : "off (switched off, or no Dm_CoopEatSnd in the overlay)");
    }
    static unsigned said;
    uint64_t now = plat_now_ns();
    bool av = on && rp->avatar.actor && avatar_alive() && rp->avatar.frames >= 30 && local_in_world();
    if (av && rp->astree.eat.active && (!rp->avl.es_had || rp->astree.eat.seq != rp->avl.es_seq)) {
        rp->avl.es_had = true, rp->avl.es_seq = rp->astree.eat.seq, rp->avl.es_kind = rp->astree.eat.kind;
        rp->avl.es_start_ns = rp->astree.eat.start_ns, rp->avl.es_next = 0, rp->avl.es_end_ns = now + 5000000000ull;
    }
    bool want = av && now < rp->avl.es_end_ns;
    if (!pup_need(c, &rp->eat_snd_pup, want ? "Dm_CoopEatSnd" : "")) return;
    float at[3] = {rp->avatar.pos[0], rp->avatar.pos[1] + 1.5f, rp->avatar.pos[2]}, b[12];
    if (bone_matrix(c, rp->avatar.actor, "Head", b)) at[0] = b[3], at[1] = b[7], at[2] = b[11];
    snd_helper_place(&rp->eat_snd_pup, at);
    if (rp->avl.es_kind > COOP_EAT_MAX || rp->eat_snd_pup.frames < 2) return;
    for (; rp->avl.es_next < 6 && eat_snd_keys[rp->avl.es_kind][rp->avl.es_next].key; rp->avl.es_next++) {
        uint64_t t = rp->avl.es_start_ns + (uint64_t)eat_snd_keys[rp->avl.es_kind][rp->avl.es_next].frame * 1000000000ull / 30;
        if (now < t) break;
        const char *key = eat_snd_keys[rp->avl.es_kind][rp->avl.es_next].key;
        bool ok = snd_helper_fire(c, &rp->eat_snd_pup, key, actsnd_h);
        if (said++ < 60 || coop_look_log()) LOG("[coop] snd: partner eats (%s): %s -> %s at %.3f s\n", eat_case[rp->avl.es_kind], key, ok ? "live sound" : "no sound", now / 1e9);
    }
}

// (polish2, 2026-11-20) The ice block while frozen: "Frozen" (ELink, looping) fired WITH a handle so it can be
// stopped (A_FX_KILL, avatarfx.inc) on the break / when the state ends. SAVAGEWIND_COOP_FROZENFX=1 turns it on.
// An XLink handle (0x20 bytes) has two halves, like the game's (FUN_710159f9a0): +0 the ELink effect and its
// generation at +8, +0x10 the SLink sound and its generation at +0x18.
static bool slink_live_sound(uint64_t h) {
    uint64_t s = h ? LD64(h + 0x10) : 0;
    return in_guest(s) && in_guest(s + 0x24) && LD32(s + 0x20) == LD32(h + 0x18);
}
static bool xl_handle_live(uint64_t h) { return elink_live_effect(h) || slink_live_sound(h); }
#define A_SND_KILL 0x700056cc8cull  // (the SLink half of the game's handle stop FUN_710159f9e4: (handle+0x10, -1))
static void status_effect_stop(Cpu *c, uint64_t h) {
    if (h && elink_live_effect(h)) {
        Cpu saved = *c;
        c->x[0] = h;
        guest_call(c, A_FX_KILL);  // (checks the id itself)
        *c = saved;
    }
    if (h && slink_live_sound(h)) {
        Cpu saved = *c;
        c->x[0] = h + 0x10, c->x[1] = 0xffffffffull;
        guest_call(c, A_SND_KILL);
        *c = saved;
    }
    if (h) memset((void *)(uintptr_t)h, 0, 0x20);
}
static void actor_ice_material(Cpu *c, uint64_t actor, bool show);

#define SHOCK_FX_MAX_NS 3000000000ull
// Status effects on the avatar: shock sparks, freezing, breaking out of the ice.
static void status_frame(Cpu *c, const CoopState *rs, bool have) {
    static int on = -1, frozen_fx = -1;
    if (on < 0) {
        on = sw_on(STATUSFX);
        frozen_fx = sw_on(FROZENFX);
        LOG("[coop] snd: status effects on the avatar (shock, ice break): %s; ice effect while frozen: %s\n",
            on ? "on" : "off", frozen_fx ? "on" : "off");
    }
    static unsigned said;
    bool in_world = local_in_world();
    uint32_t unit = on && in_world && have && rp->avatar.actor && rp->avatar.frames >= 30 && avatar_alive() ? rp->avatar.unit_id : 0;
    if (unit != rp->avl.status_unit) {
        if (in_world) {
            if (rp->avl.ice_shown && rp->avatar.unit_id == rp->avl.status_unit && avatar_alive())
                actor_ice_material(c, rp->avatar.actor, false);
            status_effect_stop(c, rp->avl.ice_h);
            status_effect_stop(c, rp->avl.fire_h);
            status_effect_stop(c, rp->avl.shock_h);
        }
        rp->avl.shock_end_ns = 0;
        rp->avl.ss_was = 0;
        rp->avl.fire_shown = rp->avl.ice_shown = false;
        rp->avl.status_unit = unit;
    }
    if (!unit) return;
    uint8_t elem = elemarrow_on() ? rs->flags & COOP_FLAG_LINK_ELEM : 0;
    bool fire = elem & COOP_FLAG_LINK_FIRE;
    if (fire != rp->avl.fire_shown) {
        status_effect_stop(c, rp->avl.fire_h);
        if (fire) {
            if (!rp->avl.fire_h) rp->avl.fire_h = (uint64_t)(uintptr_t)hle_alloc(0x20);
            bool ok = xl_event_h(c, rp->avatar.actor, "Chemical_Fire", XL_EV_ELINK, rp->avl.fire_h);
            LOG("[coop] elemarrow: avatar burning %s\n", ok && elink_live_effect(rp->avl.fire_h) ? "started" : "no live effect");
        }
        rp->avl.fire_shown = fire;
    }
    int now = 0;
    const char *n = snd_body_as();
    if (n[0]) now = !strcmp(n, "DamageShock") ? 1 : !strcmp(n, "Freeze") ? 2 : !strcmp(n, "FreezeBreak") ? 3 : 0;
    else now = rs->anim == COOP_ANIM_FREEZE ? 2 : rs->anim == COOP_ANIM_FREEZE_BREAK ? 3 : 0;
    if (!now && (elem & COOP_FLAG_LINK_ICE)) now = 2;
    if (!now && (elem & COOP_FLAG_LINK_SHOCK)) now = 1;
    bool ice = now == 2 && (frozen_fx || (elem & COOP_FLAG_LINK_ICE));
    if (ice || rp->avl.ice_shown) actor_ice_material(c, rp->avatar.actor, ice);
    if (ice != rp->avl.ice_shown) {
        status_effect_stop(c, rp->avl.ice_h);
        if (ice) {
            if (!rp->avl.ice_h) rp->avl.ice_h = (uint64_t)(uintptr_t)hle_alloc(0x20);
            if (elem & COOP_FLAG_LINK_ICE) fx_emit(c, rp->avatar.actor, "Frozen_Start");
            bool ok = xl_event_h(c, rp->avatar.actor, "Frozen", XL_EV_ELINK, rp->avl.ice_h);
            LOG("[coop] snd: status Frozen on the avatar -> %s\n", ok && elink_live_effect(rp->avl.ice_h) ? "started" : "no live effect");
        }
        rp->avl.ice_shown = ice;
    }
    // (#31) The shock sparks loop until stopped (the game stops them on its own Link when the shock ends): fired with
    // a handle and stopped when the partner's shock ends, at the latest SHOCK_FX_MAX_NS after it began. Before, the
    // avatar kept sparking long after one shock. SAVAGEWIND_COOP_SHOCKSTOP=0: the old one-shot event.
    static int shock_stop_c = -1;
    bool shock_stop = sw_on_c(SHOCKSTOP, &shock_stop_c);
    uint64_t tnow = plat_now_ns();
    if (rp->avl.shock_end_ns && (now != 1 || tnow >= rp->avl.shock_end_ns)) {
        bool snd_was = slink_live_sound(rp->avl.shock_h);
        status_effect_stop(c, rp->avl.shock_h);
        rp->avl.shock_end_ns = 0;
        if (said++ < 40 || coop_look_log())
            LOG("[coop] snd: status ElectricShock on the avatar -> stopped (%s; sound %s)\n", now != 1 ? "shock over" : "time cap",
                snd_was ? "was live, stopped" : "not live");
    }
    if (now == rp->avl.ss_was) return;
    bool ok = true;
    const char *what = "";
    if (now == 1 && shock_stop) {
        what = "ElectricShock";
        status_effect_stop(c, rp->avl.shock_h);
        if (!rp->avl.shock_h) rp->avl.shock_h = (uint64_t)(uintptr_t)hle_alloc(0x20);
        // (SHOCKSND, GitHub #31: the partner's shock sound never stopped) The shock sound loops too. It was fired without a handle, so nothing could stop it. Now sparks and sound are
        // fired together with one handle, as the game does for its own Link (mode 2 with a handle, FUN_71009f8b4c),
        // and status_effect_stop ends both halves. SAVAGEWIND_COOP_SHOCKSND=0: the sound fired on its own, as before.
        static int shock_snd_c = -1;
        if (sw_on_c(SHOCKSND, &shock_snd_c)) {
            ok = xl_event_h(c, rp->avatar.actor, "ElectricShock", XL_EV_BOTH, rp->avl.shock_h);
        } else {
            ok = xl_event_h(c, rp->avatar.actor, "ElectricShock", XL_EV_ELINK, rp->avl.shock_h);
            xl_event(c, rp->avatar.actor, "ElectricShock", XL_EV_SLINK);
        }
        if (xl_handle_live(rp->avl.shock_h)) rp->avl.shock_end_ns = tnow + SHOCK_FX_MAX_NS;
        if (said < 40 || coop_look_log())
            LOG("[coop] snd: ElectricShock handle: sparks %s, sound %s\n", elink_live_effect(rp->avl.shock_h) ? "live" : "none",
                slink_live_sound(rp->avl.shock_h) ? "live" : "none");
    } else if (now == 1) what = "ElectricShock", ok = xl_event(c, rp->avatar.actor, "ElectricShock", XL_EV_BOTH);
    if (now == 2) what = "FrozenStart", ok = xl_event(c, rp->avatar.actor, "FrozenStart", XL_EV_SLINK);
    if (now == 3 || (rp->avl.ss_was == 2 && now == 0)) what = "Frozen_End", ok = xl_event(c, rp->avatar.actor, "Frozen_End", XL_EV_BOTH);
    if (what[0] && (said++ < 40 || coop_look_log())) LOG("[coop] snd: status %s on the avatar -> %s\n", what, ok ? "fired" : "failed");
    rp->avl.ss_was = now;
}

// Each frame (game thread, coop.c after the gear puppets are placed).
static void avatarsnd_frame(Cpu *c, const CoopState *rs, bool have) {
    snd_mute_log();
    snd_watch_tick();
    if (snd_dev.pending) {
        snd_dev.pending = 0;
        uint64_t a = rp->avatar.actor && avatar_alive() ? rp->avatar.actor : 0;
        switch (snd_dev.what) {
        case SND_DEV_PROPS: {
            snd_dump("avatar", a ? xl_user(a, XL_SLINK) : 0);
            uint64_t pinfo = g_site.player_info ? LD64(g_site.player_info) : 0, pa = in_guest(pinfo) ? LD64(pinfo + 0x60) : 0;
            snd_dump("player", in_guest(pa) ? xl_user(pa, XL_SLINK) : 0);
            snd_dump("step helper", rp->step_pup.actor ? xl_user(rp->step_pup.actor, XL_SLINK) : 0);
            snd_dump("weapon puppet", rp->gear_pup[COOP_GEAR_WEAPON].actor ? xl_user(rp->gear_pup[COOP_GEAR_WEAPON].actor, XL_SLINK) : 0);
            break;
        }
        case SND_DEV_STEP: {
            float at[3] = {rp->avatar.pos[0], rp->avatar.pos[1], rp->avatar.pos[2]};
            LOG("[coop] snd: dev footstep -> %s\n",
                a && step_fire(c, at, "PlayerFootStep", 3.0f, RSUB_PL_FS_L, 1.0f) ? "fired" : "no step helper (avatar near?)");
            break;
        }
        case SND_DEV_SWING:
            LOG("[coop] snd: dev swing %s -> %s\n", snd_dev.key, swing_fire(c, snd_dev.key) ? "fired" : "no weapon puppet with sounds");
            break;
        case SND_DEV_GEAR: {  // (PARTNERSND) a key on the partner's bow puppet, else on their shield puppet
            bool ok = gear_snd_fire(c, COOP_GEAR_BOW, "Dm_CoopW_Bow_", snd_dev.key) ||
                      gear_snd_fire(c, COOP_GEAR_SHIELD, "Dm_CoopW_Shield_", snd_dev.key);
            LOG("[coop] snd: dev gear %s (bow %s, shield %s) -> %s at %.3f s\n", snd_dev.key, rp->gear_pup[COOP_GEAR_BOW].name,
                rp->gear_pup[COOP_GEAR_SHIELD].name, ok ? "live sound" : "no sound", plat_now_ns() / 1e9);
            break;
        }
        case SND_DEV_REACT: {  // (PARTNERSND) a key on the reaction sound emitter, at the avatar (else 3 m from our Link)
            uint64_t pinfo = g_site.player_info ? LD64(g_site.player_info) : 0, pa = in_guest(pinfo) ? LD64(pinfo + 0x60) : 0;
            float at[3] = {rp->avatar.pos[0], rp->avatar.pos[1] + 1.0f, rp->avatar.pos[2]};
            if (!a && in_guest(pa)) {
                const float *m = (const float *)(uintptr_t)(pa + ACTOR_MTX);
                at[0] = m[3] + 3 * m[2], at[1] = m[7] + 1.0f, at[2] = m[11] + 3 * m[10];
            }
            bool ok = reaction_sound(c, snd_dev.key, at);
            LOG("[coop] snd: dev reaction %s at %.1f %.1f %.1f -> %s at %.3f s\n", snd_dev.key, at[0], at[1], at[2],
                ok ? "live sound" : "no sound", plat_now_ns() / 1e9);
            break;
        }
        default:
            if (snd_dev.what == SND_DEV_KEY) {  // (PARTNERSND2: with a handle, so the log says whether it made a sound)
                if (!actsnd_h) actsnd_h = (uint64_t)(uintptr_t)hle_alloc(0x20);
                LOG("[coop] snd: dev key %s on the avatar -> %s at %.3f s\n", snd_dev.key,
                    a && avatar_snd_live(c, snd_dev.key, actsnd_h) ? "live sound" : "no sound", plat_now_ns() / 1e9);
                break;
            }
            LOG("[coop] snd: dev key %s (%s) on the avatar -> %s\n", snd_dev.key, snd_dev.what == SND_DEV_BOTH ? "both sets" : "sound",
                a && xl_event(c, a, snd_dev.key, snd_dev.what == SND_DEV_BOTH ? XL_EV_BOTH : XL_EV_SLINK) ? "fired" : "no sound set");
        }
    }
    {
        uint64_t pinfo = local_in_world() && g_site.player_info ? LD64(g_site.player_info) : 0;
        uint64_t pa = in_guest(pinfo) ? LD64(pinfo + 0x60) : 0;
        if (in_guest(pa)) snd_learn(pa);
        else snd_player_map.ui = 0;
    }
    if (local_in_world() && rp->avatar.actor && avatar_alive() && rp->avatar.frames >= 30 && rp->astree.active) snd_write(rp->avatar.actor, &rp->astree.rx);
    steps_frame(c, rs, have);
    swings_frame(c, rs, have);
    gearsnd_frame(c, rs, have);
    actsnd_frame(c, rs, have);
    magne_snd_frame(c, rs, have);
    eat_snd_frame(c);
    status_frame(c, rs, have);
}
