// Proximity voice chat (protocol 105): SDL3 audio capture/playback + static libopus.
// Off by default (g_settings.coop_voice == false); SAVAGEWIND_COOP_VOICE=0 forces off.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "coop_net.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { COOP_VOICE_PTT = 0, COOP_VOICE_OPEN = 1 };
enum { COOP_VOICE_RANGE_15 = 0, COOP_VOICE_RANGE_30 = 1, COOP_VOICE_RANGE_60 = 2, COOP_VOICE_RANGE_ALL = 3, COOP_VOICE_RANGE_COUNT = 4 };

typedef struct {
    bool enabled;
    bool env_allowed;
    bool capture_open;
    bool playback_open;
    bool local_talking;
    uint32_t tx_packets;
    uint32_t rx_packets;
    uint32_t rx_decoded;
    uint32_t rx_plc;
    uint32_t rx_dropped;
    uint32_t rec_frames;
    float last_gain;
    float last_dist;
    float mix_rms;
    float mix_peak;
    bool agc_enabled;
    int effective_range;
    float agc_gain;
    float tx_rms_in;
    float tx_rms_out;
} CoopVoiceStats;

bool coop_voice_env_allowed(void);
bool coop_voice_agc_env_allowed(void);
void coop_voice_update_spatial(bool in_world, uint32_t area, const float pos[3], const float cam_right[3],
                               const bool p_valid[COOP_MAX_PLAYERS], const uint32_t p_area[COOP_MAX_PLAYERS],
                               const float p_pos[COOP_MAX_PLAYERS][3]);
bool coop_voice_local_talking(void);
bool coop_voice_player_talking(int pid);
int coop_voice_mics(char (*names)[128], int max);
void coop_voice_shutdown(void);

// Developer / test helpers (driven by `coop voice ...` commands)
void coop_voice_get_stats(CoopVoiceStats *out);
bool coop_voice_inject_tone(float hz, int ms);
bool coop_voice_inject_tone_amp(float hz, int ms, float amp, bool run_agc);
bool coop_voice_inject_wav(const char *path);
bool coop_voice_record_start(const char *path);
void coop_voice_record_stop(void);

#ifdef __cplusplus
}
#endif
