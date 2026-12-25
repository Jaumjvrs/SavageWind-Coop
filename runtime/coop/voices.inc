// (2026-12-01) Per-look voices: each character mod ships its own voice bank (Sound/Resource/PlayerVoice.bars, the
// same PV keys with that character's voice) and the look dir gets it as a loose file (build_overlay.py). The game's
// own voice user plays *this* instance's look bank for every figure, so a partner with another look sounds like our
// character. For the look figures the avatar's Voice AS files are left out (build_overlay.py, only when the mod has a
// bank), so the game plays no voice on them; here the partner's own look bank is decoded for the voice key
// (coop_voice_keys.txt: VoiceSlippingDownLand PV320) and played at the avatar's distance.
//
// Switch: SAVAGEWIND_COOP_LOOKVOICE=0 turns it off (the figures then stay voice-less if their Voice AS were left out).
//
// (2026-12-04, GitHub #30) Split screen: this stream is our own, outside the game's audio, so it ignored "Player 2
// sound". Player 2's game with its sound Off (SAVAGEWIND_NO_AUDIO, also players 3-4) or on shared speakers played
// player 1's character voice a second time on top of player 1's game (player 1's own voice is the game's, with the
// full set of clips; this table has 29), so the modded player sounded doubled and repetitive. Now: a silent game plays
// no look voice, player 2 on shared speakers leaves the voices to player 1's game, and player 2 on its own device
// plays them on that device. SAVAGEWIND_COOP_LOOKVOICESPLIT=0: as before.
// (2026-12-04, #30) A Link partner on a modded player's screen: the mods' bank replaces the game's for this whole
// game (runtime/services/fs.c coop_look), so the Link figure's own Voice AS spoke in OUR character's voice (a second
// Zelda voice for every jump of the partner). Its Voice AS is now not played (astree.inc) and the game's own Link bank
// (<romfs>/Sound/Resource/PlayerVoice.bars) is played here instead. SAVAGEWIND_COOP_LINKVOICE=0: as before.
// (2026-12-04: the partner's grunts were not heard.) The figure's Face* / Voice* AS are renamed CoopX<name>
// (astree.inc avatar_as_alias) and their AS events fire NO sound key on it: measured with SAVAGEWIND_AUDIO_WAV
// (local/probe_facevoice.sh + facevoice_scan.py: 6 partner sword swings, 0 grunts heard; our own 3 swings found at
// corr 0.5-0.9), while `coop snd PV000_00` fired on the figure plays (corr 0.99). So no partner grunt was heard
// when both players are Link (swings, hurt, jumps, climbing...). The table (coop_voice_keys.txt) now lists every key
// of the Face* AS too (FaceCut PV000_00..PV004_03, FaceDamageS/M/L PV300..PV303, FaceShieldGuard...), one line per
// key; one of an AS's keys is picked at random. A Link partner in a game that speaks with Link's voice: the key is
// fired on the figure's own sound set (the game's mixer: 3D position, volume settings; no stream of ours). Mod-look
// partners / a Link partner in a modded game: their bank, as before. SAVAGEWIND_COOP_FACEVOICE=0: as before (the
// Face* lines ignored, no key fired on a Link figure).
#include <SDL3/SDL.h>
#include "achievements.h"

#define LOOKVOICE_MAX 512
#define LOOKVOICE_LEVEL 0.48f  // (the game's own player voice level, measured: see lookvoice_play_key)
static float actor_dist(uint64_t a, const float me[3], float p[3]);  // (coop/enemies.inc, included later)
static struct { char as[40], key[12]; } lookvoice_keys[LOOKVOICE_MAX];
static int lookvoice_n = -1;  // -1: not read, 0: none (or the switch is off)
static SDL_AudioStream *lookvoice_stream;
static int lookvoice_rate;
static uint64_t lookvoice_ns;  // the last one played (throttle)

static bool lookvoice_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(LOOKVOICE);
    return on;
}
// (#30) Does this game play look voices at all? Off: a game with no sound, or split player 2 on shared speakers.
static bool lookvoice_audible(void) {
    static int on = -1, gen;
    if (on < 0 || gen != split_audio_generation()) {  // (Player 2 sound changed live: runtime/split_audio.h)
        gen = split_audio_generation();
        const char *sw = sw_text(LOOKVOICESPLIT);
        const char *na = getenv("SAVAGEWIND_NO_AUDIO");
        bool silent = na && *na && strcmp(na, "0");
        on = (sw && !strcmp(sw, "0")) || !(silent || split_audio_shared());
        if (!on)
            LOG("[coop] look voice: off in this game (%s)\n",
                silent ? "its sound is off" : "split screen player 2 on shared speakers: player 1's game plays them");
    }
    return on;
}
// (LVPAUSE, 2026-12-12, GitHub #116 FairoxSama: "the extra player isn't muted" in the pause menu / map / weapon wheel)
// The game mutes its own world sounds while a menu is open (also with Live World on), but the partner's look voice is
// our own SDL stream, outside the game's mixer: it went on. While this game has any pause bit set, no partner voice
// starts and one already playing is cut (lookvoice_pause_frame, every game frame). SAVAGEWIND_COOP_LVPAUSE=0: off.
static bool lookvoice_paused(void) {
    static int on = -1;
    if (on < 0) on = sw_on(LVPAUSE);
    return on && g_site.pause_state && LD32(g_site.pause_state) != 0;
}
static void lookvoice_pause_frame(void) {
    static bool was;
    bool now = lookvoice_paused();
    if (now && !was && lookvoice_stream) {
        SDL_ClearAudioStream(lookvoice_stream);
        LOG("[coop] look voice: menu open here: the partner's voice is cut (LVPAUSE)\n");
    }
    was = now;
}
// (#30) The device: split player 2 on its own device plays them there (as runtime/services/audio.c output_device)
static SDL_AudioDeviceID lookvoice_device(void) {
    const char *sw = sw_text(LOOKVOICESPLIT);
    const char *want = sw && !strcmp(sw, "0") ? NULL : split_audio_device();
    if (!want || !*want) return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    int n = 0;
    SDL_AudioDeviceID *ids = SDL_GetAudioPlaybackDevices(&n), got = 0;
    for (int i = 0; ids && i < n && !got; i++) {
        const char *name = SDL_GetAudioDeviceName(ids[i]);
        if (name && !strcmp(name, want)) got = ids[i];
    }
    SDL_free(ids);
    LOG("[coop] look voice: on %s\n", got ? "player 2's own sound device" : "the default device (player 2's not found)");
    return got ? got : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
}
static const char *lookvoice_overlay(void) {
    const char *e = getenv("SAVAGEWIND_ROMFS_OVERLAY");
    return e && *e ? e : NULL;
}
static void lookvoice_read(void) {
    if (lookvoice_n >= 0) return;
    lookvoice_n = 0;
    const char *dir = lookvoice_overlay();
    if (!dir || !lookvoice_on()) return;
    char p[1200];
    snprintf(p, sizeof p, "%s/coop_voice_keys.txt", dir);
    FILE *f = fopen(p, "rb");
    if (!f) return;
    char line[96];
    while (fgets(line, sizeof line, f) && lookvoice_n < LOOKVOICE_MAX) {
        char as[40], key[12];
        if (sscanf(line, "%39s %11s", as, key) != 2 || strncmp(key, "PV", 2)) continue;
        snprintf(lookvoice_keys[lookvoice_n].as, sizeof lookvoice_keys[lookvoice_n].as, "%s", as);
        snprintf(lookvoice_keys[lookvoice_n].key, sizeof lookvoice_keys[lookvoice_n].key, "%s", key);
        lookvoice_n++;
    }
    fclose(f);
    if (lookvoice_n) LOG("[coop] look voice: %d voice keys (the overlay's coop_voice_keys.txt)\n", lookvoice_n);
}
// The partner's look bank: <overlay>/coop_look<n>/Sound/Resource/PlayerVoice.bars (look 1: coop_look/); look
// LOOKVOICE_GAME: the game's own (Link's) bank, Sound/Resource/PlayerVoice.bars inside <romfs>/Pack/TitleBG.pack
#define LOOKVOICE_GAME 1000
#define LOOKVOICE_GAME_NAME "Sound/Resource/PlayerVoice.bars"
extern const char *g_romfs_dir;  // (runtime/main.c)
static bool lookvoice_bank(int look, char *out, size_t cap) {
    struct stat sb;
    if (look == LOOKVOICE_GAME) {
        if (!g_romfs_dir) return false;
        snprintf(out, cap, "%s/Pack/TitleBG.pack", g_romfs_dir);
        return stat(out, &sb) == 0;
    }
    const char *dir = lookvoice_overlay();
    if (!dir || look <= 0) return false;
    if (look == 1) snprintf(out, cap, "%s/coop_look/Sound/Resource/PlayerVoice.bars", dir);
    else snprintf(out, cap, "%s/coop_look%d/Sound/Resource/PlayerVoice.bars", dir, look);
    return stat(out, &sb) == 0;
}
static int lookvoice_partner_look(void) {
    int pid = multi_in_pid();  // (the player whose avatar is being updated, as partner_look() does)
    if (pid < 0) pid = coop_net_partner_id();
    if (pid < 0) return 0;
    extern int fs_coop_look_count(void);
    int look = coop_net_player_look(pid);
    return look > 0 && look <= fs_coop_look_count() ? look : 0;  // (a look this overlay has a bank for)
}
// (#30) The partner being updated has Link's look while this game speaks with its mod look's own bank: the game would
// voice the Link figure with our character's voice, so its Voice AS is skipped (astree.inc) and Link's bank played.
static bool lookvoice_link_partner(void) {
    static int on = -1;
    if (on < 0) on = sw_on(LINKVOICE);
    if (!on || !lookvoice_on()) return false;
    int pid = multi_in_pid();
    if (pid < 0) pid = coop_net_partner_id();
    if (pid < 0 || coop_net_player_look(pid) != 0) return false;
    extern int fs_coop_look_index(void);
    static int ours = -2;  // (our bank: 1 there, 0 not; the look is fixed for the run)
    if (ours == -2) {
        char p[1300];
        int lk = fs_coop_look_index();
        ours = lk > 0 && lookvoice_bank(lk, p, sizeof p);
        if (ours) LOG("[coop] look voice: our look %d speaks with its own bank: Link partners get the game's Link voice\n", lk);
    }
    return ours;
}
// The partner's look bank, read once and kept (3.4 MB; a voice is played many times a minute)
static int lookvoice_bank_look;
static uint8_t *lookvoice_bank_data;
static size_t lookvoice_bank_size;
static char lookvoice_bank_path[1300];
static bool lookvoice_bank_load(int look) {
    if (lookvoice_bank_look == look && lookvoice_bank_data) return true;
    free(lookvoice_bank_data), lookvoice_bank_data = NULL, lookvoice_bank_size = 0, lookvoice_bank_look = 0;
    lookvoice_bank_path[0] = 0;
    if (!lookvoice_bank(look, lookvoice_bank_path, sizeof lookvoice_bank_path)) return false;
    FILE *f = fopen(lookvoice_bank_path, "rb");
    if (!f) return false;
    long sz = 0, at = 0;
    if (look == LOOKVOICE_GAME) {  // (one file out of the pack: its SARC table, then that file's bytes only)
        uint8_t h[0x20];
        uint32_t doff = 0;
        bool hok = fread(h, 1, sizeof h, f) == sizeof h && !memcmp(h, "SARC", 4) && h[6] == 0xFF && h[7] == 0xFE;
        if (hok) memcpy(&doff, h + 0xC, 4);
        uint8_t *t = hok && doff > 0x20 && doff < (4u << 20) ? malloc(doff) : NULL;
        if (t && !fseek(f, 0, SEEK_SET) && fread(t, 1, doff, f) == doff && !memcmp(t + 0x14, "SFAT", 4)) {
            uint32_t cnt = t[0x1A] | t[0x1B] << 8;
            size_t names = 0x20 + (size_t)cnt * 16 + 8;
            for (uint32_t i = 0; names <= doff && i < cnt; i++) {
                uint32_t attr, s0, e0;
                memcpy(&attr, t + 0x20 + i * 16 + 4, 4);
                memcpy(&s0, t + 0x20 + i * 16 + 8, 4);
                memcpy(&e0, t + 0x20 + i * 16 + 12, 4);
                size_t nat = names + (size_t)(attr & 0xFFFFFF) * 4;
                if (!(attr >> 24) || nat >= doff) continue;
                const char *nm = (const char *)t + nat;
                if (*nm == '/') nm++;
                if (strncmp(nm, LOOKVOICE_GAME_NAME, doff - nat) || s0 > e0) continue;
                at = (long)doff + (long)s0, sz = (long)(e0 - s0);
                break;
            }
        }
        free(t);
        if (!sz) LOG("[coop] look voice: no %s in %s\n", LOOKVOICE_GAME_NAME, lookvoice_bank_path);
    } else {
        fseek(f, 0, SEEK_END);
        sz = ftell(f);
    }
    fseek(f, at, SEEK_SET);
    uint8_t *b = sz > 0 && sz < (64l << 20) ? malloc((size_t)sz) : NULL;
    bool ok = b && fread(b, 1, (size_t)sz, f) == (size_t)sz;
    fclose(f);
    if (!ok) {
        free(b);
        lookvoice_bank_path[0] = 0;
        return false;
    }
    lookvoice_bank_data = b, lookvoice_bank_size = (size_t)sz, lookvoice_bank_look = look;
    return true;
}
// Play one key from a look's bank, at the avatar's distance (mono; the game's audio path is not touched). look_override
// <= 0: the partner's look; else that look (dev command).
static bool lookvoice_play_key(const char *key, float dist, int look_override) {
    lookvoice_read();
    if ((look_override <= 0 || look_override == LOOKVOICE_GAME) && !lookvoice_audible()) return false;
    if (look_override <= 0 && lookvoice_paused()) return false;  // (LVPAUSE, #116: a menu is open here)
    int look = look_override > 0 ? look_override : lookvoice_partner_look();
    if (!lookvoice_bank_load(look)) return false;
    int rate = 0;
    size_t n = 0;
    // (2026-12-01) a bank names the voice variants PV403_00, _01... (the SLink key is just PV403): first that decodes
    // (2026-12-04) a Face* key names its variant already (PV000_03): that one, else the first variant the bank has
    // (2026-12-05, GitHub #62) The game picks one of a key's variants at random each time (a push makes several
    // different grunts); we always played the first one, so a modded partner pushing a crate repeated the same moan the
    // whole time. Now: which variants the bank has (cached per look and key), then a random one, not the last one
    // played for that key unless it is the only one. A Face* key that names its variant (PV000_03) still plays that one.
    int16_t *samples = NULL;
    char cand[16], base[12];
    snprintf(base, sizeof base, "%.5s", key);
    bool named = strlen(key) > 5 && key[5] == '_';
    static struct { int look; char key[12]; uint16_t mask; int8_t last; } vc[48];
    static int vc_n;
    int ci = -1;
    for (int i = 0; i < vc_n; i++)
        if (vc[i].look == look && !strcmp(vc[i].key, base)) ci = i;
    if (ci < 0) {
        uint16_t mask = 0;
        for (int v = 0; v < 10; v++) {
            snprintf(cand, sizeof cand, "%s_%02d", base, v);
            int r2 = 0;
            size_t n2 = 0;
            int16_t *s2 = ach_bars_sound(lookvoice_bank_data, lookvoice_bank_size, cand, &r2, &n2);
            if (s2) mask |= (uint16_t)(1u << v), free(s2);
        }
        ci = vc_n < 48 ? vc_n++ : (int)(plat_now_ns() % 48);
        vc[ci].look = look, vc[ci].mask = mask, vc[ci].last = -1;
        snprintf(vc[ci].key, sizeof vc[ci].key, "%s", base);
        static int said_v;
        if (said_v++ < 20) LOG("[coop] look voice: look %d %s has variants mask %03x\n", look, base, mask);
    }
    int pick = -1;
    if (!named && vc[ci].mask) {
        int cnt = __builtin_popcount(vc[ci].mask);
        static uint32_t rnd = 0x2545f491u;
        rnd ^= (uint32_t)plat_now_ns(), rnd ^= rnd << 13, rnd ^= rnd >> 17, rnd ^= rnd << 5;
        if (!rnd) rnd = 0x2545f491u;
        for (int tries = 0; tries < 4; tries++) {
            int k = (int)(rnd % (uint32_t)cnt);
            for (int v = 0; v < 10; v++)
                if (vc[ci].mask & (1u << v) && k-- == 0) pick = v;
            if (pick != vc[ci].last || cnt == 1) break;
            rnd ^= rnd << 13, rnd ^= rnd >> 17, rnd ^= rnd << 5;
        }
    }
    if (pick >= 0) {
        snprintf(cand, sizeof cand, "%s_%02d", base, pick);
        samples = ach_bars_sound(lookvoice_bank_data, lookvoice_bank_size, cand, &rate, &n);
        if (samples) vc[ci].last = (int8_t)pick;
    }
    for (int v = -1; v < 6 && !samples; v++) {
        if (v < 0) snprintf(cand, sizeof cand, "%s", key);
        else snprintf(cand, sizeof cand, "%s_%02d", base, v);
        samples = ach_bars_sound(lookvoice_bank_data, lookvoice_bank_size, cand, &rate, &n);
    }
    if (!samples) return false;
    if (!(SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        free(samples);
        return false;
    }
    static int gen;
    if (gen != split_audio_generation()) {  // (Player 2 sound changed live: another device, opened again below)
        gen = split_audio_generation();
        if (lookvoice_stream) SDL_DestroyAudioStream(lookvoice_stream);
        lookvoice_stream = NULL;
    }
    if (!lookvoice_stream || lookvoice_rate != rate) {
        if (lookvoice_stream) SDL_DestroyAudioStream(lookvoice_stream);
        SDL_AudioSpec spec = {SDL_AUDIO_S16, 1, rate};
        lookvoice_stream = SDL_OpenAudioDeviceStream(lookvoice_device(), &spec, NULL, NULL);
        lookvoice_rate = rate;
        if (lookvoice_stream) SDL_ResumeAudioStreamDevice(lookvoice_stream);
    }
    if (!lookvoice_stream) {
        free(samples);
        return false;
    }
    // (2026-12-04: a look voice was louder than the game's own) as loud as the game's own voices: measured in a recording
    // (SAVAGEWIND_AUDIO_WAV, local/facevoice_scan.py), the game plays our own Link's grunts at 0.48 of the samples and
    // the partner figure's at 0.35 from 3 m, while this stream played them at 1.0 and outside the volume setting (and
    // split player 2's fade). Now LOOKVOICE_LEVEL, a game-like falloff (0.73 at 3 m, silent past 30 m) and the
    // game's output gain (volume setting, muted unfocused, split player 2's fade near player 1).
    float fall = 1.0f / (1.0f + dist / 8.0f);
    if (dist > 20.0f) fall *= dist > 30.0f ? 0.0f : (30.0f - dist) / 10.0f;
    float gain = LOOKVOICE_LEVEL * fall * audio_output_gain();
    SDL_SetAudioStreamGain(lookvoice_stream, gain);
    SDL_PutAudioStreamData(lookvoice_stream, samples, (int)(n * sizeof *samples));
    free(samples);
    static int said;
    if (said++ < 40)
        LOG("[coop] look voice: look %d %s from %s (%zu samples at %d Hz, %.1f m, gain %.2f)\n", look, cand,
            lookvoice_bank_path, n, rate, dist, gain);
    return true;
}
// A voice AS name the player's AS tree asks the avatar for ("VoiceSlippingDownLand"): the key from the table, played
// from the partner's look bank at the avatar (once per VOICE_GAP_NS).
#define LOOKVOICE_GAP_NS 120000000ull
static bool facevoice_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(FACEVOICE);
    return on;
}
static void lookvoice_play_as(Cpu *c, const char *as) {
    if (!lookvoice_on() || !rp->avatar.actor || !local_in_world() || !player_info_ptr()) return;
    bool face = !strncmp(as, "Face", 4);
    if (face && !facevoice_on()) return;
    // (their key is conditional in the AS - a breath on some runs, a grunt on hard landings - and they start often)
    if (!strcmp(as, "FaceMove") || !strcmp(as, "FaceLand")) return;
    bool link = lookvoice_link_partner();  // (#30: a Link partner while we speak with a mod's bank)
    bool game = !link && !lookvoice_partner_look();  // (a Link partner in a Link-voiced game: the game's own voice)
    if (game && !facevoice_on()) return;
    uint64_t now = plat_now_ns();
    if (now - lookvoice_ns < LOOKVOICE_GAP_NS) return;
    lookvoice_read();
    int cnt = 0;
    for (int i = 0; i < lookvoice_n; i++) cnt += !strcmp(lookvoice_keys[i].as, as);
    if (!cnt) return;
    static uint32_t rnd = 0x9e3779b9u;
    rnd ^= (uint32_t)now ^ (uint32_t)(now >> 32);  // (xorshift32, stirred with the time)
    rnd ^= rnd << 13, rnd ^= rnd >> 17, rnd ^= rnd << 5;
    if (!rnd) rnd = 0x9e3779b9u;
    int pick = (int)(rnd % (uint32_t)cnt);
    for (int i = 0; i < lookvoice_n; i++)
        if (!strcmp(lookvoice_keys[i].as, as) && pick-- == 0) {
            const char *key = lookvoice_keys[i].key;
            bool ok;
            if (game) {
                ok = xl_event(c, rp->avatar.actor, key, XL_EV_SLINK);
                static int said;
                if (said++ < 20) LOG("[coop] look voice: %s -> %s on the Link figure's own sound set: %s\n", as, key, ok ? "fired" : "no sound set");
            } else {
                // distance from our own Link (player_info + 0x88), not the world origin
                float q[3];
                float d = actor_dist(rp->avatar.actor, (const float *)(uintptr_t)(player_info_ptr() + 0x88), q);
                ok = lookvoice_play_key(key, d, link ? LOOKVOICE_GAME : 0);
            }
            if (ok) lookvoice_ns = now;
            return;
        }
}
// (dev) `coop lookvoice <PVxxx>`: play a key from our own look's bank, to check the bank/decoder/audio path
extern int fs_coop_look_index(void);  // (runtime/services/fs.c)
static bool lookvoice_dev_play(const char *key) {
    int look = fs_coop_look_index();
    if (look <= 0) look = 1;
    return lookvoice_play_key(key, 0, look);
}
