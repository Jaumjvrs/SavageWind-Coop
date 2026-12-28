// (coop-steam, GitHub #29) Optional Steam transport for co-op: Steam's relay network (SDR) through the Steamworks flat
// C API, so nobody forwards a port. Off unless chosen (Options > Co-op > Online > Connection: Steam, settings coop_conn,
// or SAVAGEWIND_COOP_STEAM=1; SAVAGEWIND_COOP_STEAM=0 forces it off). Join with the peer "steam:<SteamID64>".
//
// Valve's library is never shipped: it is loaded at run time (steam_api64.dll / libsteam_api.so) from
// SAVAGEWIND_STEAM_DLL (a full path), the program's folder, or the Co-op folder two levels up (a source build in
// coop-dev\upstream\build). The co-op setup copies it from a Steam game the player already has. App ID 480 (Spacewar).
//
// Each Steam peer gets a fake IPv4 address 240.0.0.<n> (class E, never routed), port 1: coop_net.c keeps working with
// struct sockaddr_in, and coop_sendto / the receive loop hand those addresses to this file. Every datagram is one
// unreliable SteamNetworkingMessages message on channel 0 (the room-code tag still filters strangers).
// Logs never hold a SteamID or a persona name (only "steam peer #<n>" and a masked own id).
// Threads: every function takes this file's lock; init may run on the menu / game thread, the rest on the net thread
// (sends also from the voice thread).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COOP_STEAM_FAKE_NET 0xF0000000u  // 240.0.0.0/8 (host byte order)
#define COOP_STEAM_FAKE_PORT 1

// 1: Steam wanted by the environment, 0: forced off (SAVAGEWIND_COOP_STEAM=0), -1: not said (the settings decide)
int coop_steam_env(void);
// Starts Steam (SteamAppId 480) in a helper process and waits for it (coop_steam_proc.inc): only to host or join, as
// Steam shows the player in "Spacewar" while that process lives. false: err says why (for the menu / log).
bool coop_steam_init(char *err, size_t cap);
bool coop_steam_ready(void);
// "steam:<SteamID64>" -> the id (false: not that form or not a plausible individual account id)
bool coop_steam_parse_peer(const char *s, uint64_t *id);
// The fake address (host byte order) of a Steam peer (a new one is given out; 0: the table is full)
uint32_t coop_steam_addr_of(uint64_t id);
static inline bool coop_steam_is_fake(uint32_t ip_host_order) { return (ip_host_order & 0xFF000000u) == COOP_STEAM_FAKE_NET; }
// Send one datagram to the peer behind a fake address: len, or -1
int coop_steam_send(uint32_t ip_host_order, const void *buf, int len);
// One received datagram (channel 0): its full length (more than cap: cut to cap), and its sender's fake address;
// -1: none waiting
int coop_steam_recv(unsigned char *buf, int cap, uint32_t *from_ip_host_order);
// (net thread, often) Steam's callbacks: accepts session requests, logs failures and the relay network's state
void coop_steam_poll(void);
// Host: rich presence swcoop=host (+ status text) while hosting; false clears it
void coop_steam_set_hosting(bool on);
// The co-op session ended: sessions closed, the peer table forgotten, rich presence cleared, the helper ended
void coop_steam_session_end(void);
// (2026-12-04) a co-op session over Steam starts (coop_net); ends with coop_steam_session_end
void coop_steam_session_begin(void);
// (each frame) Steam started only for the co-op menu's host list and not asked for 20 s, no session: shut down
void coop_steam_idle(void);

// (menu) Steam friends whose rich presence says swcoop=host. Names are for the menu only, never logged.
typedef struct {
    uint64_t id;
    char name[64];
} CoopSteamFriend;
// Starts the helper when needed (coop_steam_idle ends it 10 s after the last call) and never waits for it.
int coop_steam_hosts(CoopSteamFriend *out, int max);
// main(): this process is the helper (--coop-steam-helper ...); returns its exit code
int coop_steam_helper_main(int argc, char **argv);

#ifdef __cplusplus
}
#endif
