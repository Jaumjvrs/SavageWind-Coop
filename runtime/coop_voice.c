// Proximity voice chat (protocol 105): portable SDL3 audio + statically linked Opus.
// - Off by default (g_settings.coop_voice == false); kill switch SAVAGEWIND_COOP_VOICE=0.
// - When off (or in split-screen guest processes), no capture or playback device is opened and no packets are sent.
// - 48 kHz mono, 20 ms frames (960 samples), 24 kbps VOIP with in-band FEC and PLC on missing frames.
#include "coop_voice.h"
#include "coop_net.h"
#include "rt.h"
#include "settings.h"
#include "split_audio.h"

#include <SDL3/SDL.h>
#include <opus/opus.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern bool input_coop_ptt_held(void);  // runtime/hle/input.c
extern bool control_enabled(void);      // runtime/control.c

#define VOICE_RATE 48000
#define VOICE_FRAME 960   // 20 ms at 48 kHz
#define VOICE_BITRATE 24000
#define VOICE_JBUF_SLOTS 8
#define VOICE_JBUF_MASK (VOICE_JBUF_SLOTS - 1)
#define VOICE_INNER_M 2.0f
#define VOICE_MAX_PAN 0.65f
#define VOICE_GATE_OPEN 0.015f
#define VOICE_GATE_CLOSE 0.010f
#define VOICE_PTT_HANG_FRAMES 8    // 160 ms
#define VOICE_OPEN_HANG_FRAMES 15  // 300 ms
#define VOICE_PLC_MAX 3            // 60 ms max consecutive PLC
// (107) Mic normalizer / compressor + soft-knee peak limiter
#define VOICE_AGC_NOISE_FLOOR 0.004f  // ~-48 dBFS: below this, never boost background room hiss
#define VOICE_AGC_TARGET_RMS  0.18f   // ~-15 dBFS speech target
#define VOICE_AGC_MIN_GAIN    0.25f
#define VOICE_AGC_MAX_GAIN    8.0f    // +18 dB max makeup gain
#define VOICE_AGC_ATTACK      0.65f   // fast attack (~1 frame / 10-20 ms) when loud
#define VOICE_AGC_RELEASE     0.12f   // smooth boost ramp (~160-300 ms) when quiet
#define VOICE_AGC_DECAY       0.05f   // slow return toward 1.0x (~400 ms) during pauses
#define VOICE_LIMIT_KNEE      0.75f
#define VOICE_LIMIT_CEIL      0.92f   // ~30146 int16 brickwall ceiling

typedef struct {
    bool valid;
    uint32_t seq;
    uint8_t flags, len;
    uint8_t data[COOP_VOICE_MAX_BYTES];
} JBufSlot;

typedef struct {
    OpusDecoder *dec;
    bool active, primed;
    uint32_t play_seq;
    int plc_run;
    uint64_t last_rx_ns;
    JBufSlot buf[VOICE_JBUF_SLOTS];
} PeerRx;

static pthread_mutex_t v_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t v_tid;
static bool v_thread_on;
static _Atomic bool v_stop_req;
static _Atomic bool v_local_talking;
static _Atomic uint64_t v_peer_talking_until[COOP_MAX_PLAYERS];

static struct {
    bool in_world;
    uint32_t area;
    float pos[3];
    float cam_right[3];
    bool p_valid[COOP_MAX_PLAYERS];
    uint32_t p_area[COOP_MAX_PLAYERS];
    float p_pos[COOP_MAX_PLAYERS][3];
} v_spatial;

static struct {
    char mic[128];
    int mode;
    int range;
    int volume;
    bool agc;
} v_cfg;

bool coop_voice_agc_env_allowed(void) {
    static int cached = -1;
    if (cached < 0) {
        const char *e = getenv("SAVAGEWIND_COOP_VOICE_AGC");
        cached = !(e && !strcmp(e, "0"));
    }
    return cached != 0;
}

static int voice_effective_range(void) {
    int r = g_settings.coop_voice_range;
    if (coop_net_on() && !coop_net_is_host()) {
        int hr = coop_net_voice_range();
        if (hr >= 0 && hr < COOP_VOICE_RANGE_COUNT) r = hr;
    }
    return r >= 0 && r < COOP_VOICE_RANGE_COUNT ? r : COOP_VOICE_RANGE_30;
}

static void voice_sync_cfg_locked(void) {
    // Bounded copy with forced NUL-terminator so concurrent UI edits to g_settings.coop_voice_mic
    // never leave the voice thread reading an unterminated or unlocked string.
    memcpy(v_cfg.mic, g_settings.coop_voice_mic, sizeof v_cfg.mic);
    v_cfg.mic[sizeof v_cfg.mic - 1] = '\0';
    v_cfg.mode = g_settings.coop_voice_mode;
    v_cfg.range = voice_effective_range();
    v_cfg.volume = g_settings.coop_voice_volume;
    v_cfg.agc = g_settings.coop_voice_agc && coop_voice_agc_env_allowed();
}

static CoopVoiceStats v_stats;
static int16_t *v_inj_buf;
static int v_inj_len, v_inj_pos;
static bool v_inj_agc;
static FILE *v_rec_fp;
static uint32_t v_rec_data_bytes;
static bool v_logged_off;

bool coop_voice_env_allowed(void) {
    static int cached = -1;
    if (cached < 0) {
        const char *e = getenv("SAVAGEWIND_COOP_VOICE");
        cached = !(e && !strcmp(e, "0"));
    }
    return cached != 0;
}

static bool voice_should_run(void) {
    return coop_voice_env_allowed() && g_settings.coop_voice && coop_net_on() && !split_audio_child();
}

static bool audio_muted_env(void) {
    const char *e = getenv("SAVAGEWIND_NO_AUDIO");
    return e && strcmp(e, "0") != 0;
}

static SDL_AudioDeviceID find_recording_device(const char *want) {
    if (!want || !want[0]) return SDL_AUDIO_DEVICE_DEFAULT_RECORDING;
    int n = 0;
    SDL_AudioDeviceID *ids = SDL_GetAudioRecordingDevices(&n), got = 0;
    for (int i = 0; ids && i < n && !got; i++) {
        const char *name = SDL_GetAudioDeviceName(ids[i]);
        if (name && !strcmp(name, want)) got = ids[i];
    }
    SDL_free(ids);
    return got ? got : SDL_AUDIO_DEVICE_DEFAULT_RECORDING;
}

static SDL_AudioDeviceID find_playback_device(void) {
    const char *want = split_audio_device();
    if (!want || !want[0]) return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    int n = 0;
    SDL_AudioDeviceID *ids = SDL_GetAudioPlaybackDevices(&n), got = 0;
    for (int i = 0; ids && i < n && !got; i++) {
        const char *name = SDL_GetAudioDeviceName(ids[i]);
        if (name && !strcmp(name, want)) got = ids[i];
    }
    SDL_free(ids);
    return got ? got : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
}

int coop_voice_mics(char (*names)[128], int max) {
    if (!names || max <= 0) return 0;
    if (!SDL_WasInit(SDL_INIT_AUDIO)) {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return 0;
    }
    int n = 0, out = 0;
    SDL_AudioDeviceID *ids = SDL_GetAudioRecordingDevices(&n);
    for (int i = 0; ids && i < n && out < max; i++) {
        const char *name = SDL_GetAudioDeviceName(ids[i]);
        if (!name || !name[0]) continue;
        snprintf(names[out], 128, "%s", name);
        out++;
    }
    SDL_free(ids);
    return out;
}

static void write_wav_header(FILE *fp, uint32_t data_bytes) {
    uint8_t h[44];
    uint32_t riff_size = 36 + data_bytes;
    uint32_t byte_rate = VOICE_RATE * 2 * 2;
    uint16_t block_align = 4;
    memcpy(h + 0, "RIFF", 4);
    memcpy(h + 4, &riff_size, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    uint32_t fmt_size = 16;
    uint16_t fmt = 1, ch = 2, bits = 16;
    uint32_t sr = VOICE_RATE;
    memcpy(h + 16, &fmt_size, 4);
    memcpy(h + 20, &fmt, 2);
    memcpy(h + 22, &ch, 2);
    memcpy(h + 24, &sr, 4);
    memcpy(h + 28, &byte_rate, 4);
    memcpy(h + 32, &block_align, 2);
    memcpy(h + 34, &bits, 2);
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &data_bytes, 4);
    fseek(fp, 0, SEEK_SET);
    fwrite(h, 1, 44, fp);
}

static void rec_close_locked(void) {
    if (!v_rec_fp) return;
    write_wav_header(v_rec_fp, v_rec_data_bytes);
    fclose(v_rec_fp);
    v_rec_fp = NULL;
    v_rec_data_bytes = 0;
}

static float range_meters(int opt) {
    switch (opt) {
    case COOP_VOICE_RANGE_15: return 15.0f;
    case COOP_VOICE_RANGE_30: return 30.0f;
    case COOP_VOICE_RANGE_60: return 60.0f;
    default: return 0.0f;  // Everywhere
    }
}

static void *voice_thread_main(void *arg) {
    (void)arg;
    int err = 0;
    OpusEncoder *enc = opus_encoder_create(VOICE_RATE, 1, OPUS_APPLICATION_VOIP, &err);
    if (!enc || err != OPUS_OK) {
        LOG("[coop] voice: opus_encoder_create failed (%d)\n", err);
        return NULL;
    }
    opus_encoder_ctl(enc, OPUS_SET_BITRATE(VOICE_BITRATE));
    opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(1));
    opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(5));
    opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));

    bool sdl_ok = SDL_WasInit(SDL_INIT_AUDIO) || SDL_InitSubSystem(SDL_INIT_AUDIO);
    SDL_AudioStream *cap_stream = NULL;
    SDL_AudioStream *play_stream = NULL;
    char cur_mic[128] = {0};
    bool cap_tried = false;

    if (sdl_ok && !audio_muted_env()) {
        SDL_AudioSpec play_spec = {SDL_AUDIO_F32, 2, VOICE_RATE};
        play_stream = SDL_OpenAudioDeviceStream(find_playback_device(), &play_spec, NULL, NULL);
        if (play_stream) {
            SDL_ResumeAudioStreamDevice(play_stream);
            LOG("[coop] voice: playback stream opened (48 kHz stereo)\n");
        } else {
            LOG("[coop] voice: playback open failed: %s\n", SDL_GetError());
        }
    }

    PeerRx rx[COOP_MAX_PLAYERS];
    memset(rx, 0, sizeof rx);

    uint32_t tx_seq = 0;
    bool was_tx = false, gate_open = false;
    int hang_frames = 0;
    float agc_gain = 1.0f;
    int idle_frames = 0;
    uint64_t next_tick_ns = plat_now_ns();

    pthread_mutex_lock(&v_lock);
    v_stats.playback_open = play_stream != NULL;
    v_stats.capture_open = false;
    v_stats.agc_gain = 1.0f;
    pthread_mutex_unlock(&v_lock);

    while (!atomic_load_explicit(&v_stop_req, memory_order_relaxed)) {
        // Snapshot mic name and voice settings under v_lock (never read g_settings unlocked on voice thread)
        char want_mic[128];
        int voice_mode, voice_range, voice_volume;
        bool voice_agc;
        pthread_mutex_lock(&v_lock);
        memcpy(want_mic, v_cfg.mic, sizeof want_mic);
        want_mic[sizeof want_mic - 1] = '\0';
        voice_mode = v_cfg.mode;
        voice_range = v_cfg.range;
        voice_volume = v_cfg.volume;
        voice_agc = v_cfg.agc;
        pthread_mutex_unlock(&v_lock);

        // Open or reopen capture device if mic setting changed
        if (sdl_ok && (!cap_tried || strcmp(want_mic, cur_mic) != 0)) {
            if (cap_stream) {
                SDL_DestroyAudioStream(cap_stream);
                cap_stream = NULL;
            }
            snprintf(cur_mic, sizeof cur_mic, "%s", want_mic);
            cap_tried = true;
            SDL_AudioSpec cap_spec = {SDL_AUDIO_S16, 1, VOICE_RATE};
            cap_stream = SDL_OpenAudioDeviceStream(find_recording_device(cur_mic), &cap_spec, NULL, NULL);
            if (cap_stream) {
                SDL_ResumeAudioStreamDevice(cap_stream);
                const char *dname = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(cap_stream));
                LOG("[coop] voice: capture opened (%s)\n", dname ? dname : "default");
            } else {
                LOG("[coop] voice: no capture device opened (%s)\n", SDL_GetError());
            }
            pthread_mutex_lock(&v_lock);
            v_stats.capture_open = cap_stream != NULL;
            pthread_mutex_unlock(&v_lock);
        }

        // ---- 1. Capture / dev-injection -> encode -> send
        int16_t cap_pcm[VOICE_FRAME];
        bool have_pcm = false, from_inject = false, inj_agc = false;

        pthread_mutex_lock(&v_lock);
        if (v_inj_buf && v_inj_pos < v_inj_len) {
            if (v_inj_pos == 0) agc_gain = 1.0f;  // fresh test injection starts at unity gain
            int avail = v_inj_len - v_inj_pos;
            int take = avail < VOICE_FRAME ? avail : VOICE_FRAME;
            memcpy(cap_pcm, v_inj_buf + v_inj_pos, (size_t)take * sizeof(int16_t));
            if (take < VOICE_FRAME) memset(cap_pcm + take, 0, (size_t)(VOICE_FRAME - take) * sizeof(int16_t));
            v_inj_pos += take;
            inj_agc = v_inj_agc;
            if (v_inj_pos >= v_inj_len) {
                free(v_inj_buf);
                v_inj_buf = NULL;
                v_inj_len = v_inj_pos = 0;
                v_inj_agc = false;
            }
            have_pcm = true;
            from_inject = true;
        }
        pthread_mutex_unlock(&v_lock);

        if (!have_pcm && cap_stream) {
            int avail_bytes = SDL_GetAudioStreamAvailable(cap_stream);
            int frame_bytes = VOICE_FRAME * (int)sizeof(int16_t);
            // Discard excess queued capture (> 120 ms) to keep latency low
            while (avail_bytes > frame_bytes * 6) {
                int16_t drop[VOICE_FRAME];
                int got = SDL_GetAudioStreamData(cap_stream, drop, frame_bytes);
                if (got <= 0) break;
                avail_bytes -= got;
            }
            if (avail_bytes >= frame_bytes) {
                if (SDL_GetAudioStreamData(cap_stream, cap_pcm, frame_bytes) == frame_bytes)
                    have_pcm = true;
            }
        }

        bool tx_now = false;
        if (from_inject) {
            tx_now = true;
        } else if (have_pcm) {
            if (voice_mode == COOP_VOICE_PTT) {
                if (input_coop_ptt_held()) {
                    tx_now = true;
                    hang_frames = VOICE_PTT_HANG_FRAMES;
                } else if (hang_frames > 0) {
                    tx_now = true;
                    hang_frames--;
                }
            } else {
                double sum2 = 0.0;
                for (int i = 0; i < VOICE_FRAME; i++) {
                    double s = cap_pcm[i] / 32768.0;
                    sum2 += s * s;
                }
                float rms = (float)sqrt(sum2 / VOICE_FRAME);
                if (rms >= VOICE_GATE_OPEN) {
                    gate_open = true;
                    hang_frames = VOICE_OPEN_HANG_FRAMES;
                } else if (gate_open && rms < VOICE_GATE_CLOSE) {
                    if (hang_frames > 0) hang_frames--;
                    else gate_open = false;
                }
                tx_now = gate_open;
            }
        } else if (was_tx && voice_mode == COOP_VOICE_PTT && !input_coop_ptt_held()) {
            tx_now = false;
        } else if (was_tx && !cap_stream) {
            // Dev injection just finished and no capture stream
            tx_now = false;
        }

        if (tx_now && have_pcm) {
            idle_frames = 0;
            double in_sum2 = 0.0;
            for (int i = 0; i < VOICE_FRAME; i++) {
                double s = cap_pcm[i] / 32768.0;
                in_sum2 += s * s;
            }
            float rms_in = (float)sqrt(in_sum2 / VOICE_FRAME);
            float rms_out = rms_in;
            if (voice_agc && (!from_inject || inj_agc)) {
                float prev_gain = agc_gain;
                float desired = 1.0f;
                float alpha = VOICE_AGC_DECAY;
                if (rms_in > VOICE_AGC_NOISE_FLOOR) {
                    desired = VOICE_AGC_TARGET_RMS / rms_in;
                    if (desired < VOICE_AGC_MIN_GAIN) desired = VOICE_AGC_MIN_GAIN;
                    if (desired > VOICE_AGC_MAX_GAIN) desired = VOICE_AGC_MAX_GAIN;
                    alpha = desired < agc_gain ? VOICE_AGC_ATTACK : VOICE_AGC_RELEASE;
                }
                agc_gain += alpha * (desired - agc_gain);
                double out_sum2 = 0.0;
                const float knee_span = VOICE_LIMIT_CEIL - VOICE_LIMIT_KNEE;
                for (int i = 0; i < VOICE_FRAME; i++) {
                    float t = (float)(i + 1) / (float)VOICE_FRAME;
                    float g = prev_gain + (agc_gain - prev_gain) * t;
                    float x = (cap_pcm[i] / 32768.0f) * g;
                    float ax = fabsf(x);
                    if (ax > VOICE_LIMIT_KNEE) {
                        float y = VOICE_LIMIT_KNEE + knee_span * tanhf((ax - VOICE_LIMIT_KNEE) / knee_span);
                        if (y > VOICE_LIMIT_CEIL) y = VOICE_LIMIT_CEIL;
                        x = x < 0.0f ? -y : y;
                    }
                    int32_t si = (int32_t)lrintf(x * 32767.0f);
                    if (si > 30146) si = 30146;
                    if (si < -30146) si = -30146;
                    cap_pcm[i] = (int16_t)si;
                    double so = cap_pcm[i] / 32768.0;
                    out_sum2 += so * so;
                }
                rms_out = (float)sqrt(out_sum2 / VOICE_FRAME);
            } else {
                agc_gain = 1.0f;
            }
            pthread_mutex_lock(&v_lock);
            v_stats.agc_gain = agc_gain;
            v_stats.tx_rms_in = rms_in;
            v_stats.tx_rms_out = rms_out;
            pthread_mutex_unlock(&v_lock);

            uint8_t opus_out[COOP_VOICE_MAX_BYTES];
            opus_int32 nb = opus_encode(enc, cap_pcm, VOICE_FRAME, opus_out, COOP_VOICE_MAX_BYTES);
            if (nb > 0 && nb <= COOP_VOICE_MAX_BYTES) {
                if (coop_net_send_voice(opus_out, (int)nb, ++tx_seq, 0)) {
                    pthread_mutex_lock(&v_lock);
                    v_stats.tx_packets++;
                    pthread_mutex_unlock(&v_lock);
                }
            }
            was_tx = true;
            atomic_store_explicit(&v_local_talking, true, memory_order_relaxed);
        } else {
            if (++idle_frames > 100) agc_gain = 1.0f;  // >2 s quiet: reset AGC toward unity
            if (was_tx && (!tx_now || (!have_pcm && !cap_stream))) {
                coop_net_send_voice(NULL, 0, ++tx_seq, COOP_VOICE_F_END);
                was_tx = false;
                atomic_store_explicit(&v_local_talking, false, memory_order_relaxed);
            }
        }

        // ---- 2. Drain received voice packets into per-sender jitter buffers
        uint64_t now = plat_now_ns();
        int orig = 0, rlen = 0;
        uint32_t rseq = 0;
        uint8_t rflags = 0;
        uint8_t rdata[COOP_VOICE_MAX_BYTES];
        while (coop_net_pop_voice(&orig, &rseq, &rflags, rdata, &rlen)) {
            if (orig < 0 || orig >= COOP_MAX_PLAYERS) continue;
            pthread_mutex_lock(&v_lock);
            v_stats.rx_packets++;
            pthread_mutex_unlock(&v_lock);
            PeerRx *pr = &rx[orig];
            if (!pr->active || (int32_t)(rseq - pr->play_seq) > 16 || (int32_t)(rseq - pr->play_seq) < -16) {
                memset(pr->buf, 0, sizeof pr->buf);
                pr->active = true;
                pr->primed = false;
                pr->play_seq = rseq;
                pr->plc_run = 0;
            }
            if ((int32_t)(rseq - pr->play_seq) >= 0) {
                JBufSlot *sl = &pr->buf[rseq & VOICE_JBUF_MASK];
                sl->valid = true;
                sl->seq = rseq;
                sl->flags = rflags;
                sl->len = (uint8_t)rlen;
                if (rlen > 0) memcpy(sl->data, rdata, (size_t)rlen);
            }
            pr->last_rx_ns = now;
        }

        // ---- 3. Decode, apply proximity attenuation + stereo pan, and mix
        float mix[VOICE_FRAME * 2];
        memset(mix, 0, sizeof mix);
        bool any_mixed = false;

        pthread_mutex_lock(&v_lock);
        typeof(v_spatial) sp = v_spatial;
        pthread_mutex_unlock(&v_lock);

        float max_dist = range_meters(voice_range);
        float vol = (float)voice_volume / 100.0f;
        if (vol < 0.0f) vol = 0.0f;
        if (vol > 2.0f) vol = 2.0f;

        for (int pid = 0; pid < COOP_MAX_PLAYERS; pid++) {
            PeerRx *pr = &rx[pid];
            if (!pr->active) continue;
            if (!pr->primed) {
                int avail = 0;
                bool has_end = false;
                for (int k = 0; k < VOICE_JBUF_SLOTS; k++) {
                    if (pr->buf[k].valid && (int32_t)(pr->buf[k].seq - pr->play_seq) >= 0) {
                        avail++;
                        if (pr->buf[k].flags & COOP_VOICE_F_END) has_end = true;
                    }
                }
                if (avail >= 2 || has_end || (now - pr->last_rx_ns) >= 40000000ull)
                    pr->primed = true;
                else
                    continue;
            }

            JBufSlot *sl = &pr->buf[pr->play_seq & VOICE_JBUF_MASK];
            int16_t dpcm[VOICE_FRAME];
            int ns = 0;
            if (sl->valid && sl->seq == pr->play_seq) {
                if ((sl->flags & COOP_VOICE_F_END) && sl->len == 0) {
                    sl->valid = false;
                    pr->active = false;
                    pr->primed = false;
                    atomic_store_explicit(&v_peer_talking_until[pid], 0, memory_order_relaxed);
                    continue;
                }
                if (!pr->dec) {
                    int derr = 0;
                    pr->dec = opus_decoder_create(VOICE_RATE, 1, &derr);
                    if (derr != OPUS_OK) pr->dec = NULL;
                }
                if (pr->dec && sl->len > 0)
                    ns = opus_decode(pr->dec, sl->data, sl->len, dpcm, VOICE_FRAME, 0);
                sl->valid = false;
                pr->play_seq++;
                pr->plc_run = 0;
                if (ns > 0) {
                    pthread_mutex_lock(&v_lock);
                    v_stats.rx_decoded++;
                    pthread_mutex_unlock(&v_lock);
                }
            } else {
                // Missing frame: use Opus PLC up to VOICE_PLC_MAX frames
                if (pr->plc_run < VOICE_PLC_MAX && pr->dec) {
                    ns = opus_decode(pr->dec, NULL, 0, dpcm, VOICE_FRAME, 0);
                    pr->plc_run++;
                    pr->play_seq++;
                    if (ns > 0) {
                        pthread_mutex_lock(&v_lock);
                        v_stats.rx_plc++;
                        pthread_mutex_unlock(&v_lock);
                    }
                } else {
                    pr->active = false;
                    pr->primed = false;
                    continue;
                }
            }

            if (ns <= 0) continue;

            // Compute distance, gain, and stereo pan
            float dist = 0.0f, gain = 0.0f, pan = 0.0f;
            if (sp.in_world && sp.p_valid[pid]) {
                float dx = sp.p_pos[pid][0] - sp.pos[0];
                float dy = sp.p_pos[pid][1] - sp.pos[1];
                float dz = sp.p_pos[pid][2] - sp.pos[2];
                dist = sqrtf(dx * dx + dy * dy + dz * dz);
                if (max_dist <= 0.0f) {
                    gain = 1.0f;
                } else if (sp.area == sp.p_area[pid] && dist < max_dist) {
                    if (dist <= VOICE_INNER_M) gain = 1.0f;
                    else gain = 1.0f - (dist - VOICE_INNER_M) / (max_dist - VOICE_INNER_M);
                }
                if (gain > 0.0f && dist > 0.5f) {
                    float dot = (dx * sp.cam_right[0] + dy * sp.cam_right[1] + dz * sp.cam_right[2]) / dist;
                    if (dot > 1.0f) dot = 1.0f;
                    if (dot < -1.0f) dot = -1.0f;
                    pan = dot * VOICE_MAX_PAN;
                }
            } else if (max_dist <= 0.0f) {
                gain = 1.0f;
            }

            pthread_mutex_lock(&v_lock);
            v_stats.last_gain = gain;
            v_stats.last_dist = dist;
            if (gain <= 0.001f) v_stats.rx_dropped++;
            pthread_mutex_unlock(&v_lock);

            if (gain > 0.001f && vol > 0.001f) {
                float gL = gain * vol * (1.0f - (pan > 0.0f ? pan : 0.0f));
                float gR = gain * vol * (1.0f + (pan < 0.0f ? pan : 0.0f));
                int cnt = ns < VOICE_FRAME ? ns : VOICE_FRAME;
                for (int i = 0; i < cnt; i++) {
                    float s = dpcm[i] / 32768.0f;
                    mix[2 * i] += s * gL;
                    mix[2 * i + 1] += s * gR;
                }
                atomic_store_explicit(&v_peer_talking_until[pid], now + 250000000ull, memory_order_relaxed);
                any_mixed = true;
            }
        }

        // Clamp and measure RMS/peak
        double sum2 = 0.0;
        float peak = 0.0f;
        for (int i = 0; i < VOICE_FRAME * 2; i++) {
            float v = mix[i];
            if (v > 1.0f) v = 1.0f;
            if (v < -1.0f) v = -1.0f;
            mix[i] = v;
            float av = fabsf(v);
            if (av > peak) peak = av;
            sum2 += (double)v * (double)v;
        }
        if (any_mixed) {
            float rms = (float)sqrt(sum2 / (VOICE_FRAME * 2));
            pthread_mutex_lock(&v_lock);
            v_stats.mix_rms = rms;
            v_stats.mix_peak = peak;
            pthread_mutex_unlock(&v_lock);
        }

        if (play_stream && any_mixed) {
            // Bound playback queue to avoid drift/latency buildup
            int queued = SDL_GetAudioStreamAvailable(play_stream);
            if (queued < (int)(sizeof(mix) * 8))
                SDL_PutAudioStreamData(play_stream, mix, (int)sizeof mix);
        }

        pthread_mutex_lock(&v_lock);
        if (v_rec_fp) {
            int16_t rec_s16[VOICE_FRAME * 2];
            for (int i = 0; i < VOICE_FRAME * 2; i++) {
                float v = mix[i] * 32767.0f;
                if (v > 32767.0f) v = 32767.0f;
                if (v < -32768.0f) v = -32768.0f;
                rec_s16[i] = (int16_t)v;
            }
            fwrite(rec_s16, sizeof(int16_t), VOICE_FRAME * 2, v_rec_fp);
            v_rec_data_bytes += (uint32_t)(sizeof(rec_s16));
            v_stats.rec_frames += VOICE_FRAME;
        }
        pthread_mutex_unlock(&v_lock);

        // Sleep until next 20 ms tick
        next_tick_ns += 20000000ull;
        uint64_t t = plat_now_ns();
        if (next_tick_ns > t) {
            uint64_t wait_ms = (next_tick_ns - t) / 1000000ull;
            if (wait_ms > 25) wait_ms = 25;
            if (wait_ms > 0) SDL_Delay((Uint32)wait_ms);
        } else if (t - next_tick_ns > 100000000ull) {
            next_tick_ns = t;
        }
    }

    if (was_tx) coop_net_send_voice(NULL, 0, ++tx_seq, COOP_VOICE_F_END);
    atomic_store_explicit(&v_local_talking, false, memory_order_relaxed);
    for (int i = 0; i < COOP_MAX_PLAYERS; i++) {
        atomic_store_explicit(&v_peer_talking_until[i], 0, memory_order_relaxed);
        if (rx[i].dec) opus_decoder_destroy(rx[i].dec);
    }
    if (cap_stream) SDL_DestroyAudioStream(cap_stream);
    if (play_stream) SDL_DestroyAudioStream(play_stream);
    opus_encoder_destroy(enc);

    pthread_mutex_lock(&v_lock);
    v_stats.capture_open = false;
    v_stats.playback_open = false;
    rec_close_locked();
    pthread_mutex_unlock(&v_lock);
    LOG("[coop] voice: stopped\n");
    return NULL;
}

static void voice_start(void) {
    if (v_thread_on) return;
    static bool atexit_reg;
    if (!atexit_reg) { atexit_reg = true; atexit(coop_voice_shutdown); }
    pthread_mutex_lock(&v_lock);
    voice_sync_cfg_locked();
    pthread_mutex_unlock(&v_lock);
    atomic_store_explicit(&v_stop_req, false, memory_order_relaxed);
    if (pthread_create(&v_tid, NULL, voice_thread_main, NULL) == 0) {
        v_thread_on = true;
        LOG("[coop] voice: started (mode=%s, range=%d, vol=%d%%)\n",
            g_settings.coop_voice_mode == COOP_VOICE_OPEN ? "open" : "ptt",
            g_settings.coop_voice_range, g_settings.coop_voice_volume);
    }
}

void coop_voice_shutdown(void) {
    if (!v_thread_on) return;
    atomic_store_explicit(&v_stop_req, true, memory_order_relaxed);
    pthread_join(v_tid, NULL);
    v_thread_on = false;
    pthread_mutex_lock(&v_lock);
    free(v_inj_buf);
    v_inj_buf = NULL;
    v_inj_len = v_inj_pos = 0;
    rec_close_locked();
    pthread_mutex_unlock(&v_lock);
}

void coop_voice_update_spatial(bool in_world, uint32_t area, const float pos[3], const float cam_right[3],
                               const bool p_valid[COOP_MAX_PLAYERS], const uint32_t p_area[COOP_MAX_PLAYERS],
                               const float p_pos[COOP_MAX_PLAYERS][3]) {
    // Always publish host's configured voice_range so guests stay in sync even if host's voice is off.
    coop_net_set_voice_range(g_settings.coop_voice_range);
    if (!voice_should_run()) {
        if (v_thread_on) coop_voice_shutdown();
        if (coop_net_on()) {
            if (!v_logged_off) {
                v_logged_off = true;
                LOG("[coop] voice: off (no capture device opened)\n");
            }
            // Drop any incoming voice packets while voice is off
            while (coop_net_pop_voice(NULL, NULL, NULL, NULL, NULL)) {}
        }
        return;
    }
    v_logged_off = false;
    pthread_mutex_lock(&v_lock);
    voice_sync_cfg_locked();
    v_spatial.in_world = in_world;
    v_spatial.area = area;
    memcpy(v_spatial.pos, pos, sizeof v_spatial.pos);
    memcpy(v_spatial.cam_right, cam_right, sizeof v_spatial.cam_right);
    memcpy(v_spatial.p_valid, p_valid, sizeof v_spatial.p_valid);
    memcpy(v_spatial.p_area, p_area, sizeof v_spatial.p_area);
    memcpy(v_spatial.p_pos, p_pos, sizeof v_spatial.p_pos);
    pthread_mutex_unlock(&v_lock);

    if (!v_thread_on) voice_start();
}

bool coop_voice_local_talking(void) {
    return v_thread_on && atomic_load_explicit(&v_local_talking, memory_order_relaxed);
}

bool coop_voice_player_talking(int pid) {
    if (!v_thread_on || pid < 0 || pid >= COOP_MAX_PLAYERS) return false;
    uint64_t until = atomic_load_explicit(&v_peer_talking_until[pid], memory_order_relaxed);
    return until != 0 && plat_now_ns() < until;
}

void coop_voice_get_stats(CoopVoiceStats *out) {
    if (!out) return;
    pthread_mutex_lock(&v_lock);
    *out = v_stats;
    pthread_mutex_unlock(&v_lock);
    out->enabled = voice_should_run();
    out->env_allowed = coop_voice_env_allowed();
    out->local_talking = coop_voice_local_talking();
    out->agc_enabled = g_settings.coop_voice_agc && coop_voice_agc_env_allowed();
    out->effective_range = voice_effective_range();
}

bool coop_voice_inject_tone_amp(float hz, int ms, float amp, bool run_agc) {
    if (!voice_should_run()) return false;
    if (hz < 50.0f || hz > 8000.0f || ms <= 0 || ms > 15000 || !isfinite(amp) || amp <= 0.0f || amp > 1.0f) return false;
    int n = (int)((int64_t)VOICE_RATE * ms / 1000);
    int16_t *buf = (int16_t *)malloc((size_t)n * sizeof(int16_t));
    if (!buf) return false;
    const double two_pi = 6.28318530717958647692;
    for (int i = 0; i < n; i++) {
        double s = sin(two_pi * hz * i / VOICE_RATE) * (double)amp;
        buf[i] = (int16_t)(s * 32767.0);
    }
    pthread_mutex_lock(&v_lock);
    free(v_inj_buf);
    v_inj_buf = buf;
    v_inj_len = n;
    v_inj_pos = 0;
    v_inj_agc = run_agc;
    pthread_mutex_unlock(&v_lock);
    LOG("[coop] voice: dev inject tone %.1f Hz, %d ms, amp=%.4f, agc=%d (%d samples)\n", hz, ms, amp, run_agc ? 1 : 0, n);
    return true;
}

bool coop_voice_inject_tone(float hz, int ms) {
    return coop_voice_inject_tone_amp(hz, ms, 0.5f, false);
}

bool coop_voice_inject_wav(const char *path) {
    if (!voice_should_run() || !path || !path[0]) return false;
    SDL_AudioSpec src_spec;
    Uint8 *src_buf = NULL;
    Uint32 src_len = 0;
    if (!SDL_LoadWAV(path, &src_spec, &src_buf, &src_len)) {
        LOG("[coop] voice: inject wav failed (%s): %s\n", path, SDL_GetError());
        return false;
    }
    SDL_AudioSpec dst_spec = {SDL_AUDIO_S16, 1, VOICE_RATE};
    Uint8 *dst_buf = NULL;
    int dst_len = 0;
    bool ok = SDL_ConvertAudioSamples(&src_spec, src_buf, (int)src_len, &dst_spec, &dst_buf, &dst_len);
    SDL_free(src_buf);
    if (!ok || !dst_buf || dst_len <= 0) {
        if (dst_buf) SDL_free(dst_buf);
        return false;
    }
    int n = dst_len / 2;
    int16_t *copy = (int16_t *)malloc((size_t)n * sizeof(int16_t));
    if (!copy) { SDL_free(dst_buf); return false; }
    memcpy(copy, dst_buf, (size_t)n * sizeof(int16_t));
    SDL_free(dst_buf);
    pthread_mutex_lock(&v_lock);
    free(v_inj_buf);
    v_inj_buf = copy;
    v_inj_len = n;
    v_inj_pos = 0;
    pthread_mutex_unlock(&v_lock);
    LOG("[coop] voice: dev inject wav %s (%d samples)\n", path, n);
    return true;
}

bool coop_voice_record_start(const char *path) {
    if (!control_enabled() || !path || !path[0]) return false;
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        LOG("[coop] voice: record open failed: %s\n", path);
        return false;
    }
    write_wav_header(fp, 0);
    pthread_mutex_lock(&v_lock);
    rec_close_locked();
    v_rec_fp = fp;
    v_rec_data_bytes = 0;
    v_stats.rec_frames = 0;
    pthread_mutex_unlock(&v_lock);
    LOG("[coop] voice: dev recording mixed output to %s\n", path);
    return true;
}

void coop_voice_record_stop(void) {
    pthread_mutex_lock(&v_lock);
    uint32_t frames = v_stats.rec_frames;
    rec_close_locked();
    pthread_mutex_unlock(&v_lock);
    LOG("[coop] voice: dev recording stopped (%u frames)\n", frames);
}
