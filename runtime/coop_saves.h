// (LOBBYUI, user 2026-12-22) What a save slot is, for the co-op screen's list of saves: its picture, place and date as
// the game's own Load list has them (caption.sav / caption.jpg next to game_data.sav).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char profile[40];      // the save profile it is in ("Default": the solo one)
    char slot[8];          // its folder: "0", "1"...
    char dir[1200];        // the slot's folder, whole path (caption.jpg is in it)
    char place[96];        // "" unknown; in the game's text language
    char region[96];       // the region round it, "" when it is the place itself
    int64_t saved;         // the date the game wrote in it: seconds, local time as if UTC (gmtime gives it back)
    bool autosave, hard;   // saved by the game itself; Master Mode
} CoopSaveInfo;

#define COOP_SAVE_SLOTS 16
int coop_saves_slots(const char *profile, CoopSaveInfo *out, int cap);  // the profile's slots, the newest first
int64_t coop_saves_play_seconds(const CoopSaveInfo *s);                 // -1: not known (reads game_data.sav, 1 MB)
// What his Link wears (Armor_001_Head...; "" nothing) with its dye 0-15, and his heart containers
typedef struct { char armor[3][40]; int dye[3], hearts; } CoopSaveOutfit;
bool coop_saves_outfit(const CoopSaveInfo *s, CoopSaveOutfit *out);
// The picture to show for it: its own, else the newest of the same place beside it (a guest's game saves with the
// host's, without a picture). false: none
bool coop_saves_picture(const CoopSaveInfo *s, char *path, size_t cap);
// Only this slot stays of a profile (a copy just made: a room that begins from one solo save). "": all stay
void coop_saves_keep_slot(const char *profile, const char *slot);

#ifdef __cplusplus
}
#endif
