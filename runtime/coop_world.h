// The host's world for the others (runtime/coop_room.c): his save, packed and sent to a player who joins it, who
// plays on a copy of his own of it (a save profile, runtime/services/save_profiles.h), never on his own save. Files and
// bytes only, no network and no state: runtime/coop_net.c sends and receives them.
//
// The pack: for each file of <save>/save_0 (the slots 0-7 and the tracker; not option.sav, each player's own settings):
// u8 the name's length, the name ("0/game_data.sav"), u32 size, the bytes; all of it deflated.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WORLD_ID_CAP 9             // 8 hex digits
#define WORLD_RAW_MAX (64u << 20)  // more than any save has: refused
#define WORLD_FILES_MAX 256

typedef struct { uint8_t *data; uint32_t n, raw, crc; } WorldPack;  // (crc: of the raw bytes)

// The world's id, kept in <save_dir>.world; made the first time. false: it can't be written
bool world_id(const char *save_dir, char id[WORLD_ID_CAP]);
bool world_id_valid(const char *id);
bool world_id_set(const char *save_dir, const char *id);  // (a world with no save of the host's yet)
// The save folder packed (free p->data). false: no save in it, or it can't be read; why: for the log
bool world_pack(const char *save_dir, WorldPack *p, char *why, size_t cap);
// The save folder's files as they are now: when the last one was written (time()), and a number that changes with them
uint64_t world_stamp(const char *save_dir, int64_t *newest);
// The profile a host's world is played in here: "World <his name> <id>" (his name's plain letters)
void world_profile(const char *host, const char *id, char *out, size_t cap);
bool world_have(const char *profile);  // that profile is here, whole
// The pack as that profile. One that is there is kept under another name first ("Old world ...": his Link in it);
// own_save: where this player's option.sav is copied from. false: nothing is left of it
bool world_unpack(const WorldPack *p, const char *profile, const char *id, const char *own_save, char *why, size_t cap);

// What the host keeps of each player in his world: that player's own save of it (what he carries, where he is, what he
// did), sent after each save of his game, given back when he joins again from any PC. A file for each player's key (8
// hex digits, runtime/coop_net.c) in coop-guests/<the world's id>, the one before it next to it (.old)
#define WORLD_GUEST_MAX (24u << 20)  // (packed; more is refused)
bool world_guest_save(const char *id, const char *key, const char *name, const WorldPack *p, char *why, size_t cap);
bool world_guest_load(const char *id, const char *key, WorldPack *p);  // (free p->data)
// And in that player's copy, the crc of the one the host has (0 none): another crc there, and it was played since
void world_guests_forget(const char *id);  // (the world was deleted: the guests' saves of it too)
uint32_t world_kept(const char *save_dir);
void world_set_kept(const char *save_dir, uint32_t crc);

#ifdef __cplusplus
}
#endif
