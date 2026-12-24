// Split screen: what player 1 chose for the players 2-4 (Options > Co-op > Split screen; slot 1 = player 2 .. 3 = player 4):
// their names (#172) and their sound, output device and music (#173). Read by coop_split.cpp / coop_split_linux.inc when
// a player's game starts, by split_audio_publish for changes while they play, and by the menu.
// Include after settings.h, coop_net.h and split_audio.h.
#pragma once
#include <stdlib.h>
#include <string.h>

enum { SPLIT_MUSIC_AUTO, SPLIT_MUSIC_ON, SPLIT_MUSIC_OFF, SPLIT_MUSIC_COUNT };  // auto: none on shared speakers
#define SPLIT_SLOTS 3

static inline bool split_slot_ok(int slot) { return slot >= 1 && slot <= SPLIT_SLOTS; }
// The settings' fields (player 2's two keep their old names)
static inline int *split_player_audio_field(int slot) {
    return slot == 1 ? &g_settings.split_audio : &g_settings.split_audio34[slot - 2];
}
static inline char *split_player_device_field(int slot) {  // (128 bytes)
    return slot == 1 ? g_settings.split_audio_device : g_settings.split_audio_device34[slot - 2];
}
// Shared speakers are player 2's only: two such games close together would play the same sounds twice
static inline int split_player_audio_modes(int slot) { return slot == 1 ? SPLIT_AUDIO_COUNT : SPLIT_AUDIO_SHARED; }
// SPLIT_AUDIO_*; SAVAGEWIND_COOP_SPLITAUDIO=0: always off; SAVAGEWIND_COOP_SPLITAUDIO34=0: players 3-4 silent, as before 0.7.4
static inline int split_player_audio(int slot) {
    const char *all = getenv("SAVAGEWIND_COOP_SPLITAUDIO"), *more = getenv("SAVAGEWIND_COOP_SPLITAUDIO34");
    if (!split_slot_ok(slot) || (all && !strcmp(all, "0")) || (slot > 1 && more && !strcmp(more, "0"))) return SPLIT_AUDIO_OFF;
    int mode = *split_player_audio_field(slot);
    return mode > SPLIT_AUDIO_OFF && mode < split_player_audio_modes(slot) ? mode : SPLIT_AUDIO_OFF;
}
static inline bool split_player_no_music(int slot) {
    int mode = split_player_audio(slot), music = split_slot_ok(slot) ? g_settings.split_music[slot - 1] : SPLIT_MUSIC_AUTO;
    return mode != SPLIT_AUDIO_OFF && (music == SPLIT_MUSIC_OFF || (music != SPLIT_MUSIC_ON && mode == SPLIT_AUDIO_SHARED));
}
// The name the others see; nothing chosen: the automatic one. SAVAGEWIND_COOP_SPLITNAMES=0: always the automatic one
static inline void split_player_name(int slot, char out[COOP_NAME_LEN]) {
    const char *on = getenv("SAVAGEWIND_COOP_SPLITNAMES");
    out[0] = 0;
    if (split_slot_ok(slot) && !(on && !strcmp(on, "0"))) coop_name_clean(g_settings.split_name[slot - 1], out);
    if (!out[0]) coop_net_split_name(slot + 1, out);
}
