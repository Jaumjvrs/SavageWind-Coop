#pragma once
#include <stdbool.h>

// "Teleport to partner" (co-op issue #21, runtime/coop/tpbuddy.inc). The menu (render thread) only hands a request
// over and reads the status; everything that touches the game runs on the game thread.
#ifdef __cplusplus
extern "C" {
#endif

enum {
    TP_IDLE, TP_QUEUED, TP_GOING, TP_DONE, TP_NO_PARTNER, TP_LOADING, TP_ELSEWHERE, TP_NOT_GROUND, TP_TOO_CLOSE,
    TP_COOLDOWN, TP_BUSY, TP_FAILED, TP_TRIAL, TP_LASTFIGHT,
};

bool coop_tpbuddy_enabled(void);                  // the feature is on (env + setting + a matching game version)
bool coop_tpbuddy_can_request(void);              // enabled, co-op running, nothing queued or running
bool coop_tpbuddy_request(int pid);               // pid -1: the nearest player (else that player id)
int coop_tpbuddy_maptp_hover(void);              // the player id under the full map's cursor (-1: none; the pad poll hides A then)
int coop_tpbuddy_status(bool recent_only);        // TP_*; recent_only: the finished ones expire after a few seconds
float coop_tpbuddy_cover(void);                  // 0..1: how dark the screen is during a far jump (TPCOVER)

#ifdef __cplusplus
}
#endif
