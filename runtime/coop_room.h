// (ROOM) Multiplayer rooms: a save of their own for co-op, a lobby where everyone says "ready" before the game starts,
// the host's world for the others, and each guest's save of it kept by the host.
//
//  - The host's room is played in a save profile of its own (runtime/services/save_profiles.h) that has a world id next
//    to it (coop_world.h). Such a profile is never the one a solo start plays in: coop_room_boot puts the solo one back.
//  - A guest who joins asks for the host's world (CoopRoomInfo, coop_net.c): the save the host keeps of him, else a copy
//    of the host's; it becomes a profile "World <host> <id>" here, and the game starts again in it.
//  - In a room the title menu starts nothing until the host's game says the room is open: two players or more, all ready.
//  - The guest's saves go to the host after each save (coop-guests/<world>/<key>.world there).
//  - The host leaves or is gone: the guests go back to their own title screen and save.
// Games started from the environment (SAVAGEWIND_COOP_PORT / _PEER) and split screen are no rooms: as before.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "coop_net.h"

#ifdef __cplusplus
extern "C" {
#endif

// The save the host's room is played in: an index into these (the menu's row)
#define COOP_ROOM_SAVES 16
// Another name for a multiplayer save, or away with it and what its guests have in it. NULL: done, else why not (a text
// for the player). `to` has only what a folder's name may have: coop_room_save_name makes one of what was typed.
const char *coop_room_save_rename(const char *name, const char *to);
const char *coop_room_save_delete(const char *name);
void coop_room_save_name(const char *typed, char *out, size_t cap);
int coop_room_saves(char names[COOP_ROOM_SAVES][40]);  // the multiplayer saves here (the host's own), their count

enum { COOP_ROOM_SAVE_COPY = -2, COOP_ROOM_SAVE_EMPTY = -1 };  // (a new one: a copy of the solo save, or from the start)
// The menu's Start. Host: the game starts again in the room's save, then the network. Join: the network at once, the
// host's world, then the game starts again in it. false: not started (coop_net_error says why)
// save_name: the save, or for a copy the solo slot it begins from ("" all)
bool coop_room_start(const CoopNetConfig *cfg, int save, const char *save_name);
void coop_room_leave(const char *notice);  // back to the solo title screen; notice (NULL none): shown there

void coop_room_leave_saved(void);  // the menu's Leave: saves first when in play (20 s at most); again: leaves at once
bool coop_room_saving(void);
bool coop_room_toast(char *out, size_t cap);  // (any thread) "Name is here." / "Name left the game." for a few seconds
bool coop_room_first_load(void);  // (once per start: true for the load that begins the room's play)

void coop_room_boot(void);   // (main.c, each game start, before sp_session_begin and with no save lock held)
void coop_room_booted(void); // (... and right after it)
bool coop_room_restarting(void);  // a restart into or out of a room was asked for and hasn't happened
void coop_room_frame(void);  // (game thread, each frame)

bool coop_room_active(void);   // this game is in a room, or on its way into one
bool coop_room_locked(void);   // ... and the title menu may start nothing yet
bool coop_room_in_save(void);  // this start plays in a room's save
bool coop_room_ready(void);
void coop_room_set_ready(bool on);
bool coop_room_open(void);
// What the lobby shows under the players ("" none)
const char *coop_room_status(char *out, size_t cap);
unsigned coop_room_notice_id(void);  // another one each time it is said again; 0 none
const char *coop_room_notice(void);  // why this game is back at the solo title screen ("" none)

#ifdef __cplusplus
}
#endif
