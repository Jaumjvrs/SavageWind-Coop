// (2026-12-01) Per-look voices: each character mod ships its own voice bank (Sound/Resource/PlayerVoice.bars, the
// same PV keys with that character's voice) and the look dir gets it as a loose file (build_overlay.py). The game's
// own voice user plays *this* instance's look bank for every figure, so a partner with another look sounds like our
// character. For the look figures the avatar's Voice AS files are left out (build_overlay.py, only when the mod has a
// bank), so the game plays no voice on them; here the partner's own look bank is decoded for the voice key
// (coop_voice_keys.txt: VoiceSlippingDownLand PV320) and played at the avatar's distance.
//
// Switch: SAVAGEWIND_COOP_LOOKVOICE=0 turns it off (the figures then stay voice-less if their Voice AS were left out).
#include <SDL3/SDL.h>
#include "achievements.h"

#define LOOKVOICE_MAX 64
static float actor_dist(uint64_t a, const float me[3], float p[3]);  // (coop/enemies.inc, included later)
static struct { char as[40], key[12]; } lookvoice_keys[LOOKVOICE_MAX];
static int lookvoice_n = -1;  // -1: not read, 0: none (or the switch is off)
static SDL_AudioStream *lookvoice_stream;
static int lookvoice_rate;
static uint64_t lookvoice_ns;  // the last one played (throttle)

static bool lookvoice_on(void) {
    static int on = -1;
    if (on < 0) on = !(getenv("SAVAGEWIND_COOP_LOOKVOICE") && !strcmp(getenv("SAVAGEWIND_COOP_LOOKVOICE"), "0"));
    return on;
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
// The partner's look bank: <overlay>/coop_look<n>/Sound/Resource/PlayerVoice.bars (look 1: coop_look/)
static bool lookvoice_bank(int look, char *out, size_t cap) {
    const char *dir = lookvoice_overlay();
    if (!dir || look <= 0) return false;
    if (look == 1) snprintf(out, cap, "%s/coop_look/Sound/Resource/PlayerVoice.bars", dir);
    else snprintf(out, cap, "%s/coop_look%d/Sound/Resource/PlayerVoice.bars", dir, look);
    struct stat sb;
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
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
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
    if (look_override <= 0) {
        const char *noa = getenv("SAVAGEWIND_NO_AUDIO");
        if (noa && noa[0] && noa[0] != '0') return false;
        if (split_audio_level() <= 0.001f || g_settings.volume <= 0.001f) return false;
    }
    lookvoice_read();
    int look = look_override > 0 ? look_override : lookvoice_partner_look();
    if (!lookvoice_bank_load(look)) return false;
    int rate = 0;
    size_t n = 0;
    // (2026-12-01) a bank names the voice variants PV403_00, _01... (the SLink key is just PV403): pick a random
    // variant instead of always decoding _00 (issue #30)
    static uint32_t rng = 0;
    if (!rng) rng = (uint32_t)(plat_now_ns() ^ 0x9e3779b9u);
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    int16_t *samples = NULL;
    char cand[16];
    int start = (int)(rng & 7u);
    for (int i = 0; i < 8 && !samples; i++) {
        snprintf(cand, sizeof cand, "%s_%02d", key, (start + i) & 7);
        samples = ach_bars_sound(lookvoice_bank_data, lookvoice_bank_size, cand, &rate, &n);
    }
    if (!samples) {
        snprintf(cand, sizeof cand, "%s", key);
        samples = ach_bars_sound(lookvoice_bank_data, lookvoice_bank_size, cand, &rate, &n);
    }
    if (!samples) return false;
    if (!(SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        free(samples);
        return false;
    }
    if (!lookvoice_stream || lookvoice_rate != rate) {
        if (lookvoice_stream) SDL_DestroyAudioStream(lookvoice_stream);
        SDL_AudioSpec spec = {SDL_AUDIO_S16, 1, rate};
        lookvoice_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        lookvoice_rate = rate;
        if (lookvoice_stream) SDL_ResumeAudioStreamDevice(lookvoice_stream);
    }
    if (!lookvoice_stream) {
        free(samples);
        return false;
    }
    float gain = dist < 5.0f ? 1.0f : dist > 25.0f ? 0.0f : 1.0f - (dist - 5.0f) / 20.0f;
    if (look_override <= 0) {
        gain *= g_settings.volume * split_audio_level();
        if (split_audio_shared()) gain *= SPLIT_SHARED_VOLUME;
    }
    if (gain <= 0.001f) {
        free(samples);
        return false;
    }
    SDL_SetAudioStreamGain(lookvoice_stream, gain);
    SDL_PutAudioStreamData(lookvoice_stream, samples, (int)(n * sizeof *samples));
    free(samples);
    static int said;
    if (said++ < 40)
        LOG("[coop] look voice: look %d %s from %s (%zu samples at %d Hz, %.1f m, gain %.2f)\n", look, key,
            lookvoice_bank_path, n, rate, dist, gain);
    return true;
}
// A voice AS name the player's AS tree asks the avatar for ("VoiceSlippingDownLand"): the key from the table, played
// from the partner's look bank at the avatar (once per VOICE_GAP_NS).
#define LOOKVOICE_GAP_NS 120000000ull
static void lookvoice_play_as(const char *as) {
    if (!lookvoice_on() || !avatar.actor || !local_in_world() || !player_info_ptr()) return;
    if (!lookvoice_partner_look()) return;  // (a Link partner: the game's own voice is right)
    uint64_t now = plat_now_ns();
    if (now - lookvoice_ns < LOOKVOICE_GAP_NS) return;
    lookvoice_read();
    for (int i = 0; i < lookvoice_n; i++)
        if (!strcmp(lookvoice_keys[i].as, as)) {
            // distance from our own Link (player_info + 0x88), not the world origin
            float q[3];
            float d = actor_dist(avatar.actor, (const float *)(uintptr_t)(player_info_ptr() + 0x88), q);
            if (lookvoice_play_key(lookvoice_keys[i].key, d, 0)) lookvoice_ns = now;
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
