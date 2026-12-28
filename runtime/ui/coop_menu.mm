// Options > Co-op: set up and start a co-op session from inside the game (title menu: Co-op; pause menu: System >
// Options > Co-op), and the lobby once it runs. The rows are drawn by the game's own Options screen
// (game_options.mm); this file gives their texts and acts on A.
//
// (coop-upnp) Setup page: Open router port automatically (settings coop_upnp); lobby page, while hosting: Router port,
// the router's answer (runtime/coop_upnp.h) and A: copy the internet address.
// Setup page: save profiles, Mode (Solo / Host / Join), Your name, Host address (Join), Port, Room code, Start. Text rows open the
// on-screen keyboard (menu.mm menu_keyboard_run_titled). The choices are kept in the settings file (coop_* keys).
// Start runs coop_net_start (runtime/coop_net.c) and shows the lobby.
// Lobby page: the network's state, one row per player (name, connected / waiting, ping, where), Refresh, Leave.
// Leave stops the network and starts the game again at its title screen (rt_request_reboot(1)): every co-op figure
// and shared state goes with the game's own reset (coop.c coop_reset), which is how a language change restarts too.
//
// When the SAVAGEWIND_COOP_* environment started co-op (Co-op Host / Join .bat, test scripts) the page shows the lobby.
// Threads: everything here runs on the game's thread, inside the Options screen's functions.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include <chrono>
#include <string>
#include <vector>

#include "imgui.h"
#include "../coop_switch.h"

#include "coop_menu.h"
#include "i18n.h"
#include "option_rows.h"
#include "osk.h"
#include "ui_theme.h"
#include "saves_tab.h"

extern "C" {
#include "../coop_net.h"
#include "../coop_split.h"
#include "../coop_upnp.h"
#include "../coop_steam.h"
#include "../coop_dish.h"
#include "../coop_room.h"
#include "../coop_saves.h"
#include "../coop_world.h"
#include "../coop_tpbuddy.h"
#include "../coop_voice.h"
#include "../input_bind.h"
#include "../game_place.h"
#include "../items.h"
#include "../services/save_profiles.h"
#include "../settings.h"
#include "../split_audio.h"
#include "../split_player.h"
void rt_request_reboot(int kind);  // runtime/main.c (1: the game again, from its title screen)
int menu_keyboard_run_titled(const char *title, const char *initial, int max_len, char *out, int cap);  // menu.mm
}

extern "C" bool coop_overlay_here(void);  // (ui/launcher.mm)
extern "C" void menu_open_coop_lobby(void);  // (ui/menu.mm)
extern "C" bool menu_coop_lobby_up(void);  // (ui/menu.mm)
namespace {

enum {
    R_SAVE, R_USE_SAVE, R_NEW_SAVE,
    R_MODE, R_NAME, R_NAMES, R_PARTY, R_TINT, R_LOOK, R_LOOK_APPLY, R_MARKS, R_EHP, R_REVIVE, R_RESPAWN, R_REVIVE_HUD, R_PARTNER_ARROW, R_NAME_SIZE, R_ARROW_SIZE, R_ARROW_OUTLINE, R_ARROW_DIST, R_ARROW_HEAD, R_TPBUDDY, R_OUTLINE, R_OUTLINE_W, R_REST, R_SHARE_PROG, R_SHARE_UPGRADES, R_SHARE_INV, R_SHARE_RUPEES, R_SHARE_BUFFS, R_STORY, R_LIVEWORLD, R_LWHITS, R_HOSTSAVE, R_EXTRA, R_PVP, R_HOST, R_PORT, R_UPNP, R_CODE, R_START,
    R_STATUS, R_ROUTER, R_LAN, R_CODE_L, R_PLAYER0, R_PLAYER_LAST = R_PLAYER0 + COOP_MAX_PLAYERS - 1,
    R_DISH_PICK, R_DISH_GIVE, R_NAMES_L, R_PARTY_L, R_TINT_L, R_LOOK_L, R_LOOK_APPLY_L, R_MARKS_L, R_EHP_L, R_REVIVE_L, R_RESPAWN_L, R_REVIVE_HUD_L, R_PARTNER_ARROW_L, R_NAME_SIZE_L, R_ARROW_SIZE_L, R_ARROW_OUTLINE_L, R_ARROW_DIST_L, R_ARROW_HEAD_L, R_TPBUDDY_L, R_OUTLINE_L, R_OUTLINE_W_L, R_REST_L, R_SHARE_PROG_L, R_SHARE_UPGRADES_L, R_SHARE_INV_L, R_SHARE_RUPEES_L, R_SHARE_BUFFS_L, R_STORY_L, R_LIVEWORLD_L, R_LWHITS_L, R_HOSTSAVE_L, R_EXTRA_L, R_PVP_L, R_REFRESH, R_LEAVE,
    R_VOICE, R_VOICE_MODE, R_VOICE_RANGE, R_VOICE_VOL, R_VOICE_AGC, R_VOICE_MIC,
    R_SPLIT_LAYOUT, R_SPLIT_WINDOWS, R_SPLIT_PAD1, R_SPLIT_PAD, R_SPLIT_AUDIO, R_SPLIT_DEVICE, R_SPLIT, R_SPLIT_DROP, R_SPLIT_MAP, R_SPLIT_JOIN, R_SPLIT_SHARE,
    R_SPLIT_LAYOUT_L, R_SPLIT_WINDOWS_L, R_SPLIT_PAD1_L, R_SPLIT_PAD_L, R_SPLIT_AUDIO_L, R_SPLIT_DEVICE_L, R_SPLIT_L, R_SPLIT_DROP_L, R_SPLIT_MAP_L, R_SPLIT_JOIN_L, R_SPLIT_SHARE_L,
    // (coop-menu) the sub-menu buttons of the two top pages (their rows: COOP_PAGE_ONLINE / SPLIT / OPTS / DISH)
    R_SUB_ONLINE, R_SUB_SPLIT, R_SUB_OPTS, R_SUB_DISH, R_SUB_SPLIT_L, R_SUB_OPTS_L,
    // (MENUSPLIT, 2026-12-02) R_SUB_OPTS is now "Game rules"; these open the other three option pages
    R_SUB_PLAYER, R_SUB_MARKS, R_SUB_VOICE, R_SUB_PLAYER_L, R_SUB_MARKS_L, R_SUB_VOICE_L,
    R_TP_GO,
    // (HUDCOOP, GitHub #10) the game's HUD size rows, also on the Your player page (one row for setup and lobby)
    R_HUD_SIZE, R_HUD_HEARTS, R_HUD_STAMINA, R_HUD_MINIMAP, R_HUD_DPAD, R_HUD_SENSORS, R_HUD_PROMPTS,
    // (coop-steam, GitHub #29) Online page: Connection (Direct / Steam) and, with Steam, the Steam host to join
    R_CONN, R_STEAM_HOST,
    // (ROOM, coop_room.h) the multiplayer save the host plays in; "ready" in the lobby
    R_ROOM_SAVE, R_READY,
    // (#172, #173) the split-screen players 2-4: name, sound, sound device (player 2's: R_SPLIT_AUDIO / R_SPLIT_DEVICE), music;
    // one row for setup and lobby
    R_SPLIT_NAME2, R_SPLIT_NAME3, R_SPLIT_NAME4, R_SPLIT_AUDIO3, R_SPLIT_AUDIO4, R_SPLIT_DEVICE3, R_SPLIT_DEVICE4,
    R_SPLIT_MUSIC2, R_SPLIT_MUSIC3, R_SPLIT_MUSIC4,
    R_COUNT
};

// (coop-menu) The order of this table is the order of the rows on their page (ids need not follow it). Top level of
// the setup page: save, mode, name, the sub-menus, Start. Top level of the lobby: state, players, the sub-menus, Refresh,
// Leave. The sub-menus hold the rest.
const CoopMenuRow k_rows[] = {
    {R_SAVE, COOP_PAGE_SETUP, COOP_ROW_CHOICE, "Save", ""},
    {R_USE_SAVE, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "Use this save",
     "Restarts at the title screen. Unsaved progress is lost."},
    {R_NEW_SAVE, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "New save",
     "Creates an empty save. Select it, then choose New Game at the title screen."},
    {R_MODE, COOP_PAGE_SETUP, COOP_ROW_CHOICE, "Mode",
     "Solo: play alone. Host: others join you. Join: play in a host's game."},
    {R_ROOM_SAVE, COOP_PAGE_SETUP, COOP_ROW_CHOICE, "Multiplayer save",
     "The world you host, apart from your solo saves. Your friends play in it, and their items are kept with it."},
    {R_NAME, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "Your name", "The name the other players see. A: type it."},
    {R_SUB_ONLINE, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "Online",
     "Host address, port, router port, room code."},
    {R_SUB_PLAYER, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "Your player",
     "Your tunic colour and look, the teleport to a partner, and your HUD size."},
    {R_SUB_MARKS, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "Partner markers",
     "Names above players, the partner arrow, outlines, map markers."},
    {R_SUB_OPTS, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "Game rules",
     "Host: enemy life, deaths and respawn, rest, sharing, cutscenes, player damage."},
    {R_SUB_VOICE, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "Voice chat",
     "Talk with nearby players: on/off, talk mode, range, volume, microphone."},
    {R_SUB_SPLIT, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "Split screen",
     "Play on this PC: layout, controllers, sound."},
    {R_START, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "Start", "Starts co-op with these settings."},

    {R_CONN, COOP_PAGE_ONLINE, COOP_ROW_CHOICE, "Connection",
     "Direct: by IP address and port (the host may need an open port). Steam: through Steam's network, no port to open; "
     "both players need Steam running and to be Steam friends. Steam is experimental: not yet tested between two PCs; "
     "use Direct to play."},
    {R_STEAM_HOST, COOP_PAGE_ONLINE, COOP_ROW_CHOICE, "Steam host",
     "Join: your Steam friends hosting Savage Wind co-op now. Left / right: pick one."},
    {R_HOST, COOP_PAGE_ONLINE, COOP_ROW_BUTTON, "Host address",
     "Join: the host's IP address or network name, no port. A: type it."},
    {R_PORT, COOP_PAGE_ONLINE, COOP_ROW_BUTTON, "Port",
     "UDP port. Host: the one others use. Join: the host's. A: type it."},
    {R_UPNP, COOP_PAGE_ONLINE, COOP_ROW_TOGGLE, "Open router port automatically",
     "Host: your router (UPnP) forwards this port to this PC while you host."},
    {R_CODE, COOP_PAGE_ONLINE, COOP_ROW_BUTTON, "Room code",
     "Same word for every player; other codes can't join. A: type it."},

    {R_TINT, COOP_PAGE_PLAYER, COOP_ROW_CHOICE, "Your tunic colour", "The colour the other players see your Link in."},
    {R_LOOK, COOP_PAGE_PLAYER, COOP_ROW_CHOICE, "Your look",
     "Link, or the look your SWMM mods give Link (e.g. Linkle). The others see it if they have the same mods. Apply look below restarts the game with it."},
    {R_LOOK_APPLY, COOP_PAGE_PLAYER, COOP_ROW_BUTTON, "Apply look",
     "Restarts the game with the look picked above, at the title screen (pick Continue or Load there). Unsaved progress is lost. In co-op you leave and come back by yourself."},
    {R_TPBUDDY, COOP_PAGE_PLAYER, COOP_ROW_TOGGLE, "Teleport to partner",
     "Allows the teleport button (and choosing a partner on the map with A) to take you next to a co-op partner."},
    {R_TINT_L, COOP_PAGE_PLAYER, COOP_ROW_CHOICE, "Your tunic colour", "The colour the other players see your Link in."},
    {R_LOOK_L, COOP_PAGE_PLAYER, COOP_ROW_CHOICE, "Your look",
     "Link, or the look your SWMM mods give Link (e.g. Linkle). The others see it if they have the same mods. Apply look below restarts the game with it."},
    {R_LOOK_APPLY_L, COOP_PAGE_PLAYER, COOP_ROW_BUTTON, "Apply look",
     "Restarts the game with the look picked above, at the title screen (pick Continue or Load there). Unsaved progress is lost. In co-op you leave and come back by yourself."},
    {R_TPBUDDY_L, COOP_PAGE_PLAYER, COOP_ROW_TOGGLE, "Teleport to partner",
     "Allows the teleport button (and choosing a partner on the map with A) to take you next to a co-op partner."},
    {R_HUD_SIZE, COOP_PAGE_PLAYER, COOP_ROW_CHOICE, "HUD size",
     "How big your hearts, stamina, minimap and the rest of the HUD are. Each player in split screen sets their own."},
    {R_HUD_HEARTS, COOP_PAGE_PLAYER, COOP_ROW_CHOICE, "Hearts size", "The size of your hearts, and of your partners' under them (multiplies HUD size)."},
    {R_HUD_STAMINA, COOP_PAGE_PLAYER, COOP_ROW_CHOICE, "Stamina size", "Relative scale of the stamina wheel (multiplies HUD size)."},
    {R_HUD_MINIMAP, COOP_PAGE_PLAYER, COOP_ROW_CHOICE, "Minimap size", "Relative scale of the minimap during play (multiplies HUD size)."},
    {R_HUD_DPAD, COOP_PAGE_PLAYER, COOP_ROW_CHOICE, "D-pad & abilities size",
     "Relative scale of the quick-status D-pad and champion abilities (multiplies HUD size)."},
    {R_HUD_SENSORS, COOP_PAGE_PLAYER, COOP_ROW_CHOICE, "Sensors & weather size",
     "Relative scale of the Sheikah Sensor, sound, temperature, weather, clock and rupees (multiplies HUD size)."},
    {R_HUD_PROMPTS, COOP_PAGE_PLAYER, COOP_ROW_CHOICE, "Action prompts size",
     "Relative scale of the on-screen button prompts (multiplies HUD size)."},

    {R_NAMES, COOP_PAGE_MARKS, COOP_ROW_TOGGLE, "Names above players", "Shows the other players' names above their heads."},
    {R_PARTY, COOP_PAGE_MARKS, COOP_ROW_TOGGLE, "Partners' hearts", "Shows the other players' names, hearts and stamina under your own hearts."},
    {R_NAME_SIZE, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Name size",
     "Text size of the other players' nameplates above their heads."},
    {R_PARTNER_ARROW, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Partner arrow",
     "Shows a directional edge arrow pointing toward off-screen or distant partners."},
    {R_ARROW_SIZE, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Arrow size",
     "Size of the partner arrow and its distance label."},
    {R_ARROW_OUTLINE, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Arrow outline",
     "Outline colour of the partner arrow (the fill stays the player's colour)."},
    {R_ARROW_DIST, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Arrow distance",
     "How far from the screen centre the partner arrow sits."},
    {R_ARROW_HEAD, COOP_PAGE_MARKS, COOP_ROW_TOGGLE, "Arrow over head",
     "Shows a small arrow above a partner's head while they are on screen."},
    {R_OUTLINE, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Player outline",
     "Draws a coloured outline around the other players, also through walls and terrain (When hidden: only the hidden part)."},
    {R_OUTLINE_W, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Outline thickness",
     "How thick the player outline is."},
    {R_REVIVE_HUD, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Revive countdown",
     "Shows a corner countdown timer when you or a partner is downed."},
    {R_MARKS, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Shared map markers",
     "Which markers you place on the map the others get too. Pins only: pins are shared, stamps stay yours."},
    {R_NAMES_L, COOP_PAGE_MARKS, COOP_ROW_TOGGLE, "Names above players", "Shows the other players' names above their heads."},
    {R_PARTY_L, COOP_PAGE_MARKS, COOP_ROW_TOGGLE, "Partners' hearts", "Shows the other players' names, hearts and stamina under your own hearts."},
    {R_NAME_SIZE_L, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Name size",
     "Text size of the other players' nameplates above their heads."},
    {R_PARTNER_ARROW_L, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Partner arrow",
     "Shows a directional edge arrow pointing toward off-screen or distant partners."},
    {R_ARROW_SIZE_L, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Arrow size",
     "Size of the partner arrow and its distance label."},
    {R_ARROW_OUTLINE_L, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Arrow outline",
     "Outline colour of the partner arrow (the fill stays the player's colour)."},
    {R_ARROW_DIST_L, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Arrow distance",
     "How far from the screen centre the partner arrow sits."},
    {R_ARROW_HEAD_L, COOP_PAGE_MARKS, COOP_ROW_TOGGLE, "Arrow over head",
     "Shows a small arrow above a partner's head while they are on screen."},
    {R_OUTLINE_L, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Player outline",
     "Draws a coloured outline around the other players, also through walls and terrain (When hidden: only the hidden part)."},
    {R_OUTLINE_W_L, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Outline thickness",
     "How thick the player outline is."},
    {R_REVIVE_HUD_L, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Revive countdown",
     "Shows a corner countdown timer when you or a partner is downed."},
    {R_MARKS_L, COOP_PAGE_MARKS, COOP_ROW_CHOICE, "Shared map markers",
     "Which markers you place on the map the others get too. Pins only: pins are shared, stamps stay yours."},

    {R_EHP, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Enemy life",
     "Host: enemies get this much more life for each extra player. Everyone uses the host's choice."},
    {R_REVIVE, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "When a player dies",
     "Host: Game Over as usual; 30 s revive window (all die or solo Game Over on timeout); or everyone dies together."},
    {R_RESPAWN, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Respawn after Game Over",
     "Host: where a player spawns after reloading from Game Over (partner's location, last safe ground before death, or last save point)."},
    {R_REST, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Campfire / bed rest",
     "Host: Vote asks all players before advancing time; Host only lets only the host rest."},
    {R_SHARE_PROG, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Shared progression",
     "Host: share shrines, towers, quest steps, and (optionally) heart/stamina upgrades with all players regardless of distance."},
    {R_SHARE_UPGRADES, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Share heart & stamina upgrades",
     "Host: share heart containers and stamina vessel upgrades with all players (needs Shared progression; off lets each player choose their own)."},
    {R_SHARE_INV, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Shared inventory",
     "Host: all players share the same inventory. Picking up or using items applies to everyone."},
    {R_SHARE_RUPEES, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Share rupees",
     "Host: rupees picked up or spent apply to everyone (needs Shared inventory)."},
    {R_SHARE_BUFFS, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Share food effects",
     "Host: timed food and elixir status effects (cold/heat/fireproof/shock resistance, attack, defense, speed, stealth) apply to everyone (needs Shared inventory)."},
    {R_STORY, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Shared cutscenes",
     "Host: story cutscenes play for every player nearby at once. Off: each player sees their own."},
    {R_LIVEWORLD, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Live world in menus",
     "Host: every player's game keeps running while their pause menu, map or weapon wheel is open: enemies keep moving and can hit them, so pausing is no escape in a fight. Off: menus freeze that player's world as usual."},
    {R_LWHITS, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Hits in menus",
     "Host: with Live world in menus on, an enemy's hit closes the player's menu and they take it. Off: nobody can be hurt while their menu is open."},
    {R_HOSTSAVE, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Host saves for everyone",
     "Host: only the host saves and loads. When the host saves, every player's game saves too; when the host loads a save, every player loads the save made at the same moment. The others can't save or load themselves."},
    {R_EXTRA, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Extra enemies",
     "Host: Bokoblins, Moblins, Lizalfos, Chuchus and Keese near the host come with copies of their kind: x2 doubles each group, x3 triples it, x4 makes it four times as big. For a harder fight with more players. Experimental."},
    {R_PVP, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Player damage",
     "Host: players can hurt each other with weapons, arrows and bombs (never down to 0 hearts)."},
    {R_EHP_L, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Enemy life",
     "Host: enemies get this much more life for each extra player. Everyone uses the host's choice."},
    {R_REVIVE_L, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "When a player dies",
     "Host: Game Over as usual; 30 s revive window (all die or solo Game Over on timeout); or everyone dies together."},
    {R_RESPAWN_L, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Respawn after Game Over",
     "Host: where a player spawns after reloading from Game Over (partner's location, last safe ground before death, or last save point)."},
    {R_REST_L, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Campfire / bed rest",
     "Host: Vote asks all players before advancing time; Host only lets only the host rest."},
    {R_SHARE_PROG_L, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Shared progression",
     "Host: share shrines, towers, quest steps, and (optionally) heart/stamina upgrades with all players regardless of distance."},
    {R_SHARE_UPGRADES_L, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Share heart & stamina upgrades",
     "Host: share heart containers and stamina vessel upgrades with all players (needs Shared progression; off lets each player choose their own)."},
    {R_SHARE_INV_L, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Shared inventory",
     "Host: all players share the same inventory. Picking up or using items applies to everyone."},
    {R_SHARE_RUPEES_L, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Share rupees",
     "Host: rupees picked up or spent apply to everyone (needs Shared inventory)."},
    {R_SHARE_BUFFS_L, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Share food effects",
     "Host: timed food and elixir status effects (cold/heat/fireproof/shock resistance, attack, defense, speed, stealth) apply to everyone (needs Shared inventory)."},
    {R_STORY_L, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Shared cutscenes",
     "Host: story cutscenes play for every player nearby at once. Off: each player sees their own."},
    {R_LIVEWORLD_L, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Live world in menus",
     "Host: every player's game keeps running while their pause menu, map or weapon wheel is open: enemies keep moving and can hit them, so pausing is no escape in a fight. Off: menus freeze that player's world as usual."},
    {R_LWHITS_L, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Hits in menus",
     "Host: with Live world in menus on, an enemy's hit closes the player's menu and they take it. Off: nobody can be hurt while their menu is open."},
    {R_HOSTSAVE_L, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Host saves for everyone",
     "Host: only the host saves and loads. When the host saves, every player's game saves too; when the host loads a save, every player loads the save made at the same moment. The others can't save or load themselves."},
    {R_EXTRA_L, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Extra enemies",
     "Host: Bokoblins, Moblins, Lizalfos, Chuchus and Keese near the host come with copies of their kind: x2 doubles each group, x3 triples it, x4 makes it four times as big. For a harder fight with more players. Experimental."},
    {R_PVP_L, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Player damage",
     "Host: players can hurt each other with weapons, arrows and bombs (never down to 0 hearts)."},

    {R_VOICE, COOP_PAGE_VOICE, COOP_ROW_TOGGLE, "Voice chat",
     "Talk with nearby co-op players. Off by default; no microphone is opened while off."},
    {R_VOICE_MODE, COOP_PAGE_VOICE, COOP_ROW_CHOICE, "Talk mode", ""},
    {R_VOICE_RANGE, COOP_PAGE_VOICE, COOP_ROW_CHOICE, "Voice range",
     "Host: how far away partners can be heard. Everyone uses the host's choice."},
    {R_VOICE_VOL, COOP_PAGE_VOICE, COOP_ROW_CHOICE, "Voice volume",
     "Volume of other players' voices."},
    {R_VOICE_AGC, COOP_PAGE_VOICE, COOP_ROW_TOGGLE, "Normalize quiet mics",
     "Automatically boosts quiet microphones while avoiding background room noise."},
    {R_VOICE_MIC, COOP_PAGE_VOICE, COOP_ROW_CHOICE, "Microphone",
     "Recording device used for voice chat."},

    {R_SPLIT_LAYOUT, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Split-screen layout", ""},
    {R_SPLIT_WINDOWS, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Split-screen windows",
     "One window: everyone in player 1's window. Two windows: each player in their own window, side by side (try it if split screen stutters). Two screens: each player on their own monitor. Two windows and two screens are for two players."},
    {R_SPLIT_PAD1, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 1 controller",
     "Which controller player 1 uses. Auto: the one in use when player 2 joins, unless it is player 2's."},
    {R_SPLIT_PAD, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 2 controller", ""},
    {R_SPLIT_AUDIO, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 2 sound", ""},
    {R_SPLIT_DEVICE, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 2 sound device", ""},
    {R_SPLIT, COOP_PAGE_SPLIT, COOP_ROW_BUTTON, "Split screen", ""},
    {R_SPLIT_DROP, COOP_PAGE_SPLIT, COOP_ROW_BUTTON, "Remove a player", "Ends the game of the last player added."},
    {R_SPLIT_MAP, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Map zoom (3 players)",
     "With three players the empty quarter shows a map of everyone. It zooms out as you spread out; this sets how close."},
    {R_SPLIT_JOIN, COOP_PAGE_SPLIT, COOP_ROW_TOGGLE, "Join with a controller",
     "Hold L and R for a second on a controller nobody uses: the next player joins with it, and player 1 keeps theirs. On a handheld PC, player 2 only."},
    {R_SPLIT_SHARE, COOP_PAGE_SPLIT, COOP_ROW_TOGGLE, "Same settings for all players",
     "Players 2-4 get player 1's settings (graphics, display, HUD, game rules) each time split screen starts. Each player keeps their own name, look, controls and sound."},
    {R_SPLIT_LAYOUT_L, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Split-screen layout", ""},
    {R_SPLIT_WINDOWS_L, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Split-screen windows",
     "One window: everyone in player 1's window. Two windows: each player in their own window, side by side (try it if split screen stutters). Two screens: each player on their own monitor. Two windows and two screens are for two players."},
    {R_SPLIT_PAD1_L, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 1 controller",
     "Which controller player 1 uses. Auto: the one in use when player 2 joins, unless it is player 2's."},
    {R_SPLIT_PAD_L, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 2 controller", ""},
    {R_SPLIT_AUDIO_L, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 2 sound", ""},
    {R_SPLIT_DEVICE_L, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 2 sound device", ""},
    {R_SPLIT_L, COOP_PAGE_SPLIT, COOP_ROW_BUTTON, "Split screen", ""},
    {R_SPLIT_DROP_L, COOP_PAGE_SPLIT, COOP_ROW_BUTTON, "Remove a player", "Ends the game of the last player added."},
    {R_SPLIT_MAP_L, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Map zoom (3 players)",
     "With three players the empty quarter shows a map of everyone. It zooms out as you spread out; this sets how close."},
    {R_SPLIT_JOIN_L, COOP_PAGE_SPLIT, COOP_ROW_TOGGLE, "Join with a controller",
     "Hold L and R for a second on a controller nobody uses: the next player joins with it, and player 1 keeps theirs. On a handheld PC, player 2 only."},
    {R_SPLIT_SHARE_L, COOP_PAGE_SPLIT, COOP_ROW_TOGGLE, "Same settings for all players",
     "Players 2-4 get player 1's settings (graphics, display, HUD, game rules) each time split screen starts. Each player keeps their own name, look, controls and sound."},

    {R_DISH_PICK, COOP_PAGE_DISH, COOP_ROW_CHOICE, "Cooked dish", ""},
    {R_SPLIT_NAME2, COOP_PAGE_SPLIT, COOP_ROW_BUTTON, "Player 2 name", ""},
    {R_SPLIT_MUSIC2, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 2 music", ""},
    {R_SPLIT_NAME3, COOP_PAGE_SPLIT, COOP_ROW_BUTTON, "Player 3 name", ""},
    {R_SPLIT_AUDIO3, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 3 sound", ""},
    {R_SPLIT_DEVICE3, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 3 sound device", ""},
    {R_SPLIT_MUSIC3, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 3 music", ""},
    {R_SPLIT_NAME4, COOP_PAGE_SPLIT, COOP_ROW_BUTTON, "Player 4 name", ""},
    {R_SPLIT_AUDIO4, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 4 sound", ""},
    {R_SPLIT_DEVICE4, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 4 sound device", ""},
    {R_SPLIT_MUSIC4, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 4 music", ""},
    {R_DISH_GIVE, COOP_PAGE_DISH, COOP_ROW_BUTTON, "Give a dish", "Close the pause menu to hand the dish over."},

    {R_READY, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Ready", ""},
    {R_STATUS, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Co-op", ""},
    {R_ROUTER, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Router port", ""},
    {R_LAN, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Same Wi-Fi address",
     "Friends on your Wi-Fi join with this, not the internet address. A: copy."},
    {R_CODE_L, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Room code",
     "Same word for every player; other codes can't join. A: copy."},
    {R_PLAYER0 + 0, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_PLAYER0 + 1, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_PLAYER0 + 2, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_PLAYER0 + 3, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_PLAYER0 + 4, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_PLAYER0 + 5, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_PLAYER0 + 6, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_PLAYER0 + 7, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_SUB_DISH, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Give a dish", "Hand a cooked dish to your partner."},
    {R_TP_GO, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Teleport to partner",
     "Takes you next to the nearest co-op partner. Close the pause menu to go. Also: on the map, put the cursor on a partner and press A."},
    {R_SUB_PLAYER_L, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Your player",
     "Your tunic colour and look, the teleport to a partner, and your HUD size."},
    {R_SUB_MARKS_L, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Partner markers",
     "Names above players, the partner arrow, outlines, map markers."},
    {R_SUB_OPTS_L, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Game rules",
     "Host: enemy life, deaths and respawn, rest, sharing, cutscenes, player damage."},
    {R_SUB_VOICE_L, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Voice chat",
     "Talk with nearby players: on/off, talk mode, range, volume, microphone."},
    {R_SUB_SPLIT_L, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Split screen",
     "Play on this PC: layout, controllers, sound."},
    {R_REFRESH, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Refresh", "Updates the names here (they do not change by themselves)."},
    {R_LEAVE, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Leave co-op",
     "Leaves and restarts at the title screen (unsaved progress is lost)."},
};
static_assert(sizeof k_rows / sizeof k_rows[0] == R_COUNT, "one row per id");

bool split_action(int id) { return id == R_SPLIT || id == R_SPLIT_L; }
bool split_drop(int id) { return id == R_SPLIT_DROP || id == R_SPLIT_DROP_L; }  // (4-player split screen)
bool split_full() { return coop_split_count() >= coop_split_max(); }
bool split_layout(int id) { return id == R_SPLIT_LAYOUT || id == R_SPLIT_LAYOUT_L; }
bool split_map(int id) { return id == R_SPLIT_MAP || id == R_SPLIT_MAP_L; }  // (split map: SPLIT_ZOOM_*)
bool split_share(int id) { return id == R_SPLIT_SHARE || id == R_SPLIT_SHARE_L; }  // (#100)
bool split_join(int id) { return id == R_SPLIT_JOIN || id == R_SPLIT_JOIN_L; }
const char *const k_split_zoom[3] = {"Near", "Normal", "Far"};
bool split_pad(int id) { return id == R_SPLIT_PAD || id == R_SPLIT_PAD_L; }
// (#120) player 1's own controller: g_settings.split_pad1, 0 Auto (the one in use), 1..4 controller n
bool split_pad1(int id) { return id == R_SPLIT_PAD1 || id == R_SPLIT_PAD1_L; }
// (#121/#123) g_settings.split_windows (runtime/coop_split.cpp split_windows)
bool split_windows_row(int id) { return id == R_SPLIT_WINDOWS || id == R_SPLIT_WINDOWS_L; }
const char *const k_split_windows[3] = {"One window", "Two windows", "Two screens"};
bool split_audio_row(int id) { return id == R_SPLIT_AUDIO || id == R_SPLIT_AUDIO_L || id == R_SPLIT_AUDIO3 || id == R_SPLIT_AUDIO4; }
bool split_device_row(int id) { return id == R_SPLIT_DEVICE || id == R_SPLIT_DEVICE_L || id == R_SPLIT_DEVICE3 || id == R_SPLIT_DEVICE4; }
bool split_music_row(int id) { return id >= R_SPLIT_MUSIC2 && id <= R_SPLIT_MUSIC4; }
bool split_name_row(int id) { return id >= R_SPLIT_NAME2 && id <= R_SPLIT_NAME4; }
bool split_player_row(int id) { return id >= R_SPLIT_NAME2 && id <= R_SPLIT_MUSIC4; }  // (#172, #173: the new rows)
int split_row_slot(int id) {  // whose row: 1 = player 2 .. 3 = player 4
    if (split_name_row(id)) return id - R_SPLIT_NAME2 + 1;
    if (split_music_row(id)) return id - R_SPLIT_MUSIC2 + 1;
    if (id == R_SPLIT_AUDIO3 || id == R_SPLIT_DEVICE3) return 2;
    return id == R_SPLIT_AUDIO4 || id == R_SPLIT_DEVICE4 ? 3 : 1;
}
const char *const k_split_music[SPLIT_MUSIC_COUNT] = {"Auto", "On", "Off"};
// (2026-12-04) Player 2 sound applies at once to a player 2 who plays (runtime/split_audio.h) unless switched off
bool split_audio_not_live() {
    const char *v = sw_text(SPLITAUDIOLIVE);
    return v && !strcmp(v, "0");
}
// (split layout and player 2's controller: g_settings.split_layout / split_pad, saved since 0.1.1)
// (coop-splitaudio) Player 2 sound (runtime/split_audio.h) and its device: the playback devices as the page opened
const char *const k_split_audio[SPLIT_AUDIO_COUNT] = {"Off", "Own device", "Shared speakers"};
char g_devices[24][128];
int g_ndevices;
char g_default_device[128];
char g_mics[24][128];
int g_nmics;
const char *const k_voice_ranges[COOP_VOICE_RANGE_COUNT] = {"15 m", "30 m", "60 m", "Everywhere"};
const int k_voice_vols[] = {0, 20, 40, 60, 80, 100, 120, 150, 200};
const int VOICE_VOL_COUNT = (int)(sizeof k_voice_vols / sizeof k_voice_vols[0]);
bool voice_row(int id) { return id >= R_VOICE && id <= R_VOICE_MIC; }
int voice_vol_index(int v) {
    int best = 5;
    for (int i = 0; i < VOICE_VOL_COUNT; i++)
        if (abs(k_voice_vols[i] - v) < abs(k_voice_vols[best] - v)) best = i;
    return best;
}
int mic_index(void) {
    if (!g_settings.coop_voice_mic[0]) return 0;  // Default
    for (int i = 0; i < g_nmics; i++)
        if (!strcmp(g_mics[i], g_settings.coop_voice_mic)) return i + 1;
    return -1;
}
int mic_count(void) {
    return 1 + g_nmics + (g_settings.coop_voice_mic[0] && mic_index() < 0 ? 1 : 0);
}
bool split_audio_allowed(void) {
    const char *v = sw_text(SPLITAUDIO);
    return !(v && !strcmp(v, "0"));
}
void devices_update(void) {
    g_ndevices = split_audio_devices(g_devices, 24);
    if (!split_audio_default_name(g_default_device, sizeof g_default_device)) g_default_device[0] = 0;
    g_nmics = coop_voice_mics(g_mics, 24);
}
// (2026-11-21 review) Windows names are "<kind> (<product>)": "Fones de ouvido (USB Headset)", "Alto-falantes
// (Realtek(R) Audio)", "LG ULTRAGEAR (HD Audio Driver for Display Audio)". The full name did not fit the row; show the
// product in the parentheses, or the part before them when that is a driver description, capped at 20 characters.
const char *device_short(const char *full, std::string &o) {
    std::string s = full, inner, outer = s;
    size_t open = s.find(" ("), close = s.rfind(')');
    if (open != std::string::npos && close != std::string::npos && close > open + 2) {
        inner = s.substr(open + 2, close - open - 2);
        outer = s.substr(0, open);
    }
    o = inner.empty() || inner.find("Driver") != std::string::npos || inner.find("driver") != std::string::npos ? outer : inner;
    if (o.empty()) o = s;
    size_t chars = 0, cut = std::string::npos;
    for (size_t i = 0; i < o.size(); i++) {
        if (((unsigned char)o[i] & 0xC0) == 0x80) continue;  // (UTF-8 continuation byte)
        if (++chars == 20) { cut = i; break; }
    }
    if (cut != std::string::npos) o = o.substr(0, cut) + "\xE2\x80\xA6";  // (…)
    return o.c_str();
}
int device_index(int slot) {  // the player's chosen device in g_devices (-1: none of them)
    for (int i = 0; i < g_ndevices; i++)
        if (!strcmp(g_devices[i], split_player_device_field(slot))) return i;
    return -1;
}
int device_count(int slot) {  // the devices, and the saved one when it is not connected now (shown last)
    int n = g_ndevices + (split_player_device_field(slot)[0] && device_index(slot) < 0 ? 1 : 0);
    return n > 0 ? n : 1;
}

const char *const k_modes[] = {"Solo", "Host", "Join"};
// (coop-looks) COOP_TINT_* order (coop_net.h)
// (coop-mapmark) settings coop_sharemarks
const char *const k_marks[3] = {"Off", "Pins only", "All"};
// (ENEMYHP) "Enemy life": percent more per extra player (settings coop_enemyhp; the host's is sent to the guests)
const int k_ehp[] = {0, 25, 50, 75, 100, 150, 200};
const int EHP_COUNT = (int)(sizeof k_ehp / sizeof k_ehp[0]);
bool ehp_row(int id) { return id == R_EHP || id == R_EHP_L; }
bool ehp_guest(void) { return coop_net_on() && !coop_net_is_host(); }  // (shows the host's, can't change it)
int ehp_index(int per) {  // the nearest choice
    int best = 0;
    for (int i = 1; i < EHP_COUNT; i++)
        if (abs(k_ehp[i] - per) < abs(k_ehp[best] - per)) best = i;
    return best;
}
// (REVIVE) "When a player dies": settings coop_revive = COOP_REVIVE_* (the host's is sent to the guests)
const char *const k_revive[COOP_REVIVE_MODES] = {"Game Over", "Revive window (all die)", "Shared fate", "Revive window (solo)"};
bool revive_row(int id) { return id == R_REVIVE || id == R_REVIVE_L; }
const char *const k_respawn[COOP_RESPAWN_MODES] = {"Partner's location", "Death location", "Last save point"};
bool respawn_row(int id) { return id == R_RESPAWN || id == R_RESPAWN_L; }
const char *const k_revive_hud[3] = {"Off", "Top right", "Top left"};
bool revive_hud_row(int id) { return id == R_REVIVE_HUD || id == R_REVIVE_HUD_L; }
const char *const k_partner_arrow[3] = {"Off", "When downed", "Always"};
bool partner_arrow_row(int id) { return id == R_PARTNER_ARROW || id == R_PARTNER_ARROW_L; }
const char *const k_size[3] = {"Small", "Normal", "Large"};
bool name_size_row(int id) { return id == R_NAME_SIZE || id == R_NAME_SIZE_L; }
bool arrow_size_row(int id) { return id == R_ARROW_SIZE || id == R_ARROW_SIZE_L; }
const char *const k_arrow_outline[4] = {"Black", "White", "Yellow", "Cyan"};
const char *const k_arrow_dist[3] = {"Near", "Normal", "Far"};
bool arrow_outline_row(int id) { return id == R_ARROW_OUTLINE || id == R_ARROW_OUTLINE_L; }
bool arrow_dist_row(int id) { return id == R_ARROW_DIST || id == R_ARROW_DIST_L; }
bool arrow_head_row(int id) { return id == R_ARROW_HEAD || id == R_ARROW_HEAD_L; }
bool tpbuddy_row(int id) { return id == R_TPBUDDY || id == R_TPBUDDY_L; }
bool liveworld_row(int id) { return id == R_LIVEWORLD || id == R_LIVEWORLD_L; }
bool lwhits_row(int id) { return id == R_LWHITS || id == R_LWHITS_L; }
bool hostsave_row(int id) { return id == R_HOSTSAVE || id == R_HOSTSAVE_L; }
bool extra_row(int id) { return id == R_EXTRA || id == R_EXTRA_L; }
const char *const k_extra[4] = {"Off", "x2", "x3", "x4"};
const char *const k_outline[3] = {"Off", "When hidden", "Always"};
const char *const k_outline_w[4] = {"Thin", "Normal", "Thick", "Extra thick"};
bool outline_row(int id) { return id == R_OUTLINE || id == R_OUTLINE_L; }
bool outline_w_row(int id) { return id == R_OUTLINE_W || id == R_OUTLINE_W_L; }
const char *const k_rest_mode[COOP_REST_MODES] = {"Vote (all players)", "Host only"};
bool rest_row(int id) { return id == R_REST || id == R_REST_L; }
bool share_prog_row(int id) { return id == R_SHARE_PROG || id == R_SHARE_PROG_L; }
bool share_upgrades_row(int id) { return id == R_SHARE_UPGRADES || id == R_SHARE_UPGRADES_L; }
bool share_inv_row(int id) { return id == R_SHARE_INV || id == R_SHARE_INV_L; }
bool share_rupees_row(int id) { return id == R_SHARE_RUPEES || id == R_SHARE_RUPEES_L; }
bool share_buffs_row(int id) { return id == R_SHARE_BUFFS || id == R_SHARE_BUFFS_L; }
bool story_row(int id) { return id == R_STORY || id == R_STORY_L; }  // (111) "Shared cutscenes"
bool pvp_row(int id) { return id == R_PVP || id == R_PVP_L; }  // (111) "Player damage"
// (2026-11-28, LOOK; 109 LOOKS) "Your look": settings coop_look (0 Link, 1..15 the overlay's look <n>), read by
// fs.c at the start; the overlay lists its looks in coop_looks.txt (e.g. Linkle, Zelda's Ballad).
extern "C" bool fs_coop_look_available(void);
extern "C" int fs_coop_look_count(void);
extern "C" int fs_coop_look_index(void);
extern "C" const char *fs_coop_look_name(int index);
static int look_count(void) { int n = fs_coop_look_count(); return 1 + (n > 0 ? n : 0); }  // (Link + the overlay's)
static const char *look_label(int v, std::string &o) {
    if (v <= 0) return tr("Link");
    const char *n = fs_coop_look_name(v);
    if (n && *n) return n;
    o = "Look " + std::to_string(v);
    return o.c_str();
}
bool look_row(int id) { return id == R_LOOK || id == R_LOOK_L; }
// (2026-12-01, LOOKAPPLY) "Apply look": restarts the game in place with the picked look (coop/lookapply.inc); A twice
// (the first arms it for 5 s, as Leave). SAVAGEWIND_COOP_LOOKAPPLY=0: no button (the look applies at the next start).
extern "C" void coop_lookapply_restart(void);
bool look_apply_row(int id) { return id == R_LOOK_APPLY || id == R_LOOK_APPLY_L; }
bool lookapply_on(void) {
    const char *v = sw_text(LOOKAPPLY);
    return !(v && !strcmp(v, "0")) && fs_coop_look_count() > 0;
}
bool look_pending(void) { return g_settings.coop_look != fs_coop_look_index(); }  // (picked, not the one loaded)
std::chrono::steady_clock::time_point g_lookapply_armed;
bool lookapply_armed(void) { return std::chrono::steady_clock::now() < g_lookapply_armed; }
const char *const k_tints[COOP_TINT_COUNT] = {"Default", "Red", "Blue", "Green", "Yellow", "Purple", "Black", "White"};
const int DEFAULT_PORT = 47000;

char g_error[160];  // why the last Start / entry failed ("": none)
// (coop-steam) the Steam friends hosting now (listed when the Steam host row is shown; names for this menu only)
CoopSteamFriend g_steam_hosts[32];
int g_nsteam_hosts;
// Steam chosen (Connection row), unless SAVAGEWIND_COOP_STEAM=0 forces it off
bool steam_mode(void) { return coop_steam_env() != 0 && g_settings.coop_conn == 1; }
void steam_hosts_update(void) {
    static std::chrono::steady_clock::time_point next;  // (the page asks each frame on some screens: every 2 s)
    auto now = std::chrono::steady_clock::now();
    if (now < next) return;
    next = now + std::chrono::seconds(2);
    g_nsteam_hosts = 0;
    // (2026-12-04, user: Spacewar showed as the game opened) Only to join: hosting needs no list, and starts Steam itself.
    if (steam_mode() && g_settings.coop_mode == COOP_MODE_JOIN && !coop_net_on())
        g_nsteam_hosts = coop_steam_hosts(g_steam_hosts, (int)(sizeof g_steam_hosts / sizeof g_steam_hosts[0]));
}
int steam_host_index(void) {
    for (int i = 0; i < g_nsteam_hosts; i++) {
        char id[24];
        snprintf(id, sizeof id, "%llu", (unsigned long long)g_steam_hosts[i].id);
        if (!strcmp(id, g_settings.coop_steam_host)) return i;
    }
    return -1;
}
std::chrono::steady_clock::time_point g_leave_armed;  // Leave was pressed once: a second press within 5 s leaves
std::chrono::steady_clock::time_point g_next_redraw;
std::chrono::steady_clock::time_point g_copied_until;  // (coop-upnp) "Copy address" was pressed: shown for a while
std::chrono::steady_clock::time_point g_lan_copied_until;  // (0.1.1) the same for the Same Wi-Fi address
std::chrono::steady_clock::time_point g_code_copied_until;  // (Issue #12) "Room code" copy feedback (3 s)
std::chrono::steady_clock::time_point g_status_copied_until;  // (Issue #12) "Co-op" status row copy feedback (3 s)
bool copycode_on(void) {
    const char *v = sw_text(COPYCODE);
    return !(v && !strcmp(v, "0"));
}
CoopLobbyEntry g_lobby[COOP_MAX_PLAYERS];
int g_nlobby;
CoopDish g_dishes[COOP_DISH_MAX];
int g_ndishes, g_dish;
std::vector<SpProfile> g_saves;
int g_selected_save;
char g_active_save[SP_NAME_MAX + 1];
char g_new_save[SP_NAME_MAX + 1];  // select this name when the page reopens after creation
std::string g_save_error;
int g_save_error_row;

// (ROOM) the host's multiplayer saves, then the two ways to a new one
char g_room_saves[COOP_ROOM_SAVES][40];
int g_nroom_saves, g_room_save;
bool g_room_kept;         // (LOBBYUI) a save was picked by hand: it stays; else the last played one is offered
int g_room_new = -1;      // (LOBBYUI) COOP_PICK_COPY / _EMPTY: a new save was picked; -1: no
char g_room_slot[8];      // ... the solo slot it begins from ("" all)
bool rooms_on(void) { return (coop_room_active() || menu_coop_lobby_up()) && !sp_override_active() && !coop_net_split_room(); }

bool saves_on(void) {
    const char *v = sw_text(SAVES);
    return !sp_override_active() && (!v || strcmp(v, "0"));
}

const char *save_label(const char *name) {
    if (strcmp(name, SP_DEFAULT_NAME)) return name;
    return tr("Main");
}

int save_failure(int id, SpCode code) {
    std::string hint;
    profile_failure_text(code, &g_save_error, &hint);
    if (!hint.empty()) g_save_error += ". " + hint;
    g_save_error_row = id;
    return COOP_PRESS_REDRAW;
}

int port(void) { return g_settings.coop_port > 0 && g_settings.coop_port < 65536 ? g_settings.coop_port : DEFAULT_PORT; }

void lobby_update(void) { g_nlobby = coop_net_lobby(g_lobby, COOP_MAX_PLAYERS); }

std::string &buf(void) {  // (a few texts are asked for in one go: a ring of them)
    static std::string ring[8];
    static int k;
    return ring[k++ & 7];
}

bool leave_armed(void) { return std::chrono::steady_clock::now() < g_leave_armed; }

// (0.1.1) Nobody has connected yet (no player's data ever arrived): Leave only stops the network and goes back to the
// setup page (another address, Host <-> Join), with no restart: nothing was shared, so there is nothing to undo.
// (The split-screen room does the same when player 2 never started: coop_split.cpp.) SAVAGEWIND_COOP_MENUSTOP=0: off.
// (LEAVEKEEP, 2026-12-06: as host, Leave co-op restarted the game to the title screen; there was no way to
// just stop hosting) The host stops the network and keeps playing in its own world (the
// guests see the host gone, as when a host's game closes); the co-op figures go with the partners' leave paths.
// Guests still restart (their world was the host's). SAVAGEWIND_COOP_LEAVEKEEP=0: the host restarts too.
static bool leavekeep(void) {
    const char *v = sw_text(LEAVEKEEP);
    return !(v && !strcmp(v, "0")) && coop_net_on() && coop_net_is_host() && !coop_net_split_room();
}

bool stop_only(void) {
    const char *v = sw_text(MENUSTOP);
    if ((v && !strcmp(v, "0")) || !coop_net_on() || coop_net_split_room()) return false;
    uint32_t s = 0, r = 0;
    bool known = false;
    coop_net_stats(&s, &r, &known);
    return r == 0;
}

// A text row: the keyboard over the screen; true: a new text in out
bool ask(const char *title, const char *initial, int max_len, char *out, int cap) {
    char t[96] = "";
    if (!menu_keyboard_run_titled(tr(title), initial, max_len, t, sizeof t)) return false;
    // (leading / trailing blanks: a stray space would make an address or a code differ)
    char *s = t;
    while (*s == ' ') s++;
    size_t n = strlen(s);
    while (n && s[n - 1] == ' ') s[--n] = 0;
    snprintf(out, cap, "%s", s);
    return true;
}

}  // namespace

extern "C" int coop_menu_rows(const CoopMenuRow **rows) {
    *rows = k_rows;
    return (int)(sizeof k_rows / sizeof k_rows[0]);
}

extern "C" bool coop_menu_lobby(void) { return coop_net_on(); }

extern "C" void coop_menu_setup(int max_choices) {
    g_saves.clear();
    g_selected_save = 0;
    g_save_error.clear();
    if (saves_on()) {
        SpProfile *profiles = nullptr;
        int n = sp_list(NULL, &profiles);
        sp_active(NULL, g_active_save, sizeof g_active_save);
        const char *selected = g_new_save[0] ? g_new_save : g_active_save;
        for (int i = 0; i < n; i++) {
            if (!profiles[i].is_default && world_have(profiles[i].name)) continue;  // (ROOM: a multiplayer save)
            bool pick = !strcmp(profiles[i].name, selected);
            if ((int)g_saves.size() == max_choices) {
                if (pick) g_saves.back() = profiles[i], g_selected_save = max_choices - 1;
                continue;
            }
            if (pick) g_selected_save = (int)g_saves.size();
            g_saves.push_back(profiles[i]);
        }
        free(profiles);
    }
    g_new_save[0] = 0;
    char was[40] = "";
    if (g_room_kept && g_room_save < g_nroom_saves) snprintf(was, sizeof was, "%s", g_room_saves[g_room_save]);
    g_nroom_saves = rooms_on() ? coop_room_saves(g_room_saves) : 0;
    int64_t when[COOP_ROOM_SAVES];  // (the last played first)
    for (int i = 0; i < g_nroom_saves; i++) {
        char name[40];
        snprintf(name, sizeof name, "%s", g_room_saves[i]);
        static CoopSaveInfo si[COOP_SAVE_SLOTS];
        int64_t w = coop_saves_slots(name, si, COOP_SAVE_SLOTS) ? si[0].saved : 0;
        int k = i;
        for (; k > 0 && when[k - 1] < w; k--) when[k] = when[k - 1], memcpy(g_room_saves[k], g_room_saves[k - 1], sizeof name);
        when[k] = w, memcpy(g_room_saves[k], name, sizeof name);
    }
    g_room_save = 0;
    for (int i = 0; i < g_nroom_saves; i++)
        if (was[0] && !strcmp(was, g_room_saves[i])) g_room_save = i;
    if (g_room_new >= 0) g_room_save = g_nroom_saves + (g_room_new == COOP_PICK_EMPTY);
}

// (coop-menu) the Options and Split-screen sub-menus hold both the setup's rows and the lobby's: each shows its own
static bool setup_variant(int id) { return (id >= R_NAMES && id <= R_PVP) || (id >= R_SPLIT_LAYOUT && id <= R_SPLIT_SHARE); }
static bool lobby_variant(int id) {
    return (id >= R_NAMES_L && id <= R_PVP_L) || (id >= R_SPLIT_LAYOUT_L && id <= R_SPLIT_SHARE_L);
}
// (SPLITJOIN) the running session takes another player of this PC: our own room, or one we joined (not over Steam)
static bool split_can_add(void) {
    char peer[64], code[64];
    return coop_net_split_peer(peer, sizeof peer, code, sizeof code);
}
static bool split_menu_available(void) {
    const char *enabled = sw_text(SPLITMENU);
    return (!enabled || strcmp(enabled, "0")) && coop_split_available() && (!coop_net_on() || coop_net_is_host() || split_can_add());
}

extern "C" int coop_menu_target(int id) {
    switch (id) {
    case R_SUB_ONLINE: return COOP_PAGE_ONLINE;
    case R_SUB_SPLIT: case R_SUB_SPLIT_L: return COOP_PAGE_SPLIT;
    case R_SUB_OPTS: case R_SUB_OPTS_L: return COOP_PAGE_OPTS;
    case R_SUB_PLAYER: case R_SUB_PLAYER_L: return COOP_PAGE_PLAYER;
    case R_SUB_MARKS: case R_SUB_MARKS_L: return COOP_PAGE_MARKS;
    case R_SUB_VOICE: case R_SUB_VOICE_L: return COOP_PAGE_VOICE;
    case R_SUB_DISH: return COOP_PAGE_DISH;
    }
    return COOP_PAGE_SETUP;
}

extern "C" bool coop_menu_shown(int id) {
    if (id == R_ROOM_SAVE) return rooms_on() && !coop_menu_lobby() && g_settings.coop_mode == COOP_MODE_HOST;
    if (id == R_READY) return coop_room_active();
    if (id == R_CONN) return coop_steam_env() != 0;  // (SAVAGEWIND_COOP_STEAM=0: Direct only, no row)
    if (id == R_STEAM_HOST) {
        if (!steam_mode()) return false;
        steam_hosts_update();  // (the list as the page opens)
        return true;
    }
    if (id == R_HOST || id == R_PORT || id == R_UPNP) return !steam_mode();
    if (id == R_SUB_SPLIT || id == R_SUB_SPLIT_L) return split_menu_available();
    if (id == R_SUB_DISH) return coop_dish_enabled() && g_ndishes > 0;  // (listed when the lobby opened)
    if (id == R_TP_GO) return coop_menu_lobby() && coop_tpbuddy_enabled();
    if (split_player_row(id))
        return split_menu_available() && coop_split_max() >= split_row_slot(id) && (split_name_row(id) || split_audio_allowed());
    if (id >= R_SUB_ONLINE) return true;
    if (setup_variant(id) && coop_menu_lobby()) return false;
    if (lobby_variant(id) && !coop_menu_lobby()) return false;
    if (look_apply_row(id)) {
        g_lookapply_armed = {};
        return lookapply_on();
    }
    if (split_audio_row(id)) devices_update();
    if ((split_audio_row(id) || split_device_row(id)) && !split_audio_allowed()) return false;
    if (split_drop(id) && coop_split_max() < 2) return false;  // (SAVAGEWIND_COOP_SPLIT4=0: one button, as before)
    if (split_map(id) && coop_split_max() < 2) return false;
    if (id >= R_SPLIT_LAYOUT) return split_menu_available();
    if (id >= R_SAVE && id <= R_NEW_SAVE) return !rooms_on() && saves_on() && !g_saves.empty();  // (rooms: a save of their own)
    if (id == R_ROUTER) {  // (coop-upnp) a host reachable from the internet: the router's answer
        CoopUpnpStatus st;
        coop_upnp_status(&st);
        return coop_net_on() && coop_net_is_host() && !coop_net_split_room() && st.state != COOP_UPNP_IDLE;
    }
    if (id == R_LAN) {  // (0.1.1) any host, router port or not: friends on the same Wi-Fi need this one
        char a[48];
        return coop_net_on() && coop_net_is_host() && !coop_net_split_room() && coop_lan_address(a, sizeof a);
    }
    if (id == R_CODE_L) {  // (Issue #12) clickable room code copy row in lobby (host and guest)
        return copycode_on() && coop_menu_lobby() && !coop_net_split_room() && *coop_net_room_code();
    }
    if (id == R_STATUS) {
        lobby_update();  // the list as the page opens
        g_ndishes = coop_dish_list(g_dishes);
        g_dish = 0;
    }
    if (id == R_DISH_PICK || id == R_DISH_GIVE) return coop_dish_enabled() && g_ndishes > 0;
    if (id >= R_PLAYER0 && id <= R_PLAYER_LAST) return id - R_PLAYER0 < g_nlobby;
    if (id == R_STATUS) g_leave_armed = {}, g_next_redraw = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    return true;
}

// (HUDCOOP) the HUD size rows: the same settings as Options > Gameplay > HUD size / HUD elements
static const int k_hud_sizes[] = HUD_SIZE_CHOICES;
static const int k_hud_elems[] = HUD_ELEM_SIZE_CHOICES;
enum { HUD_SIZES_N = sizeof k_hud_sizes / sizeof k_hud_sizes[0], HUD_ELEMS_N = sizeof k_hud_elems / sizeof k_hud_elems[0] };
static int *hud_field(int id) {
    switch (id) {
    case R_HUD_SIZE: return &g_settings.hud_size;
    case R_HUD_HEARTS: return &g_settings.hud_size_hearts;
    case R_HUD_STAMINA: return &g_settings.hud_size_stamina;
    case R_HUD_MINIMAP: return &g_settings.hud_size_minimap;
    case R_HUD_DPAD: return &g_settings.hud_size_dpad;
    case R_HUD_SENSORS: return &g_settings.hud_size_sensors;
    case R_HUD_PROMPTS: return &g_settings.hud_size_prompts;
    }
    return nullptr;
}
static int hud_index(const int *list, int n, int value) {  // (the nearest choice, like the Options rows)
    int best = 0;
    for (int i = 1; i < n; i++)
        if (abs(list[i] - value) < abs(list[best] - value)) best = i;
    return best;
}

extern "C" int coop_menu_count(int id) {
    if (id == R_ROOM_SAVE) return g_nroom_saves + 2;
    if (id == R_CONN) return 2;
    if (id == R_STEAM_HOST) return g_nsteam_hosts > 0 ? g_nsteam_hosts : 1;
    if (hud_field(id)) return id == R_HUD_SIZE ? HUD_SIZES_N : HUD_ELEMS_N;
    if (split_layout(id)) return 4;
    if (split_map(id)) return 3;
    if (split_share(id) || split_join(id)) return 2;
    if (split_pad(id)) return 4;
    if (split_pad1(id)) return 5;
    if (split_windows_row(id)) return 3;
    if (split_audio_row(id)) return split_player_audio_modes(split_row_slot(id));
    if (split_device_row(id)) return device_count(split_row_slot(id));
    if (split_music_row(id)) return SPLIT_MUSIC_COUNT;
    if (id == R_DISH_PICK) return g_ndishes > 0 ? g_ndishes : 1;
    if (id == R_SAVE && !g_saves.empty()) return (int)g_saves.size();
    if (id == R_TINT || id == R_TINT_L) return COOP_TINT_COUNT;
    if (id == R_NAMES || id == R_NAMES_L || id == R_PARTY || id == R_PARTY_L || id == R_UPNP || tpbuddy_row(id) || liveworld_row(id) || lwhits_row(id) || hostsave_row(id)) return 2;
    if (id == R_MARKS || id == R_MARKS_L) return 3;
    if (ehp_row(id)) return EHP_COUNT;
    if (revive_row(id)) return COOP_REVIVE_MODES;
    if (respawn_row(id)) return COOP_RESPAWN_MODES;
    if (revive_hud_row(id) || partner_arrow_row(id) || arrow_dist_row(id)) return 3;
    if (arrow_outline_row(id) || extra_row(id)) return 4;
    if (arrow_head_row(id)) return 2;
    if (revive_hud_row(id) || partner_arrow_row(id)) return 3;
    if (name_size_row(id) || arrow_size_row(id) || outline_row(id)) return 3;
    if (outline_w_row(id)) return 4;
    if (rest_row(id)) return COOP_REST_MODES;
    if (share_prog_row(id) || share_upgrades_row(id) || share_inv_row(id) || share_rupees_row(id) || share_buffs_row(id) || story_row(id) || pvp_row(id)) return 2;
    if (look_row(id)) return look_count();
    if (id == R_VOICE || id == R_VOICE_MODE || id == R_VOICE_AGC) return 2;
    if (id == R_VOICE_RANGE) return COOP_VOICE_RANGE_COUNT;
    if (id == R_VOICE_VOL) return VOICE_VOL_COUNT;
    if (id == R_VOICE_MIC) return mic_count();
    return id == R_MODE ? 3 : 1;
}

extern "C" int coop_menu_get(int id) {
    if (id == R_ROOM_SAVE) return g_room_save;
    if (id == R_CONN) return g_settings.coop_conn == 1 ? 1 : 0;
    if (id == R_STEAM_HOST) return steam_host_index() >= 0 ? steam_host_index() : 0;
    if (int *f = hud_field(id))
        return id == R_HUD_SIZE ? hud_index(k_hud_sizes, HUD_SIZES_N, *f) : hud_index(k_hud_elems, HUD_ELEMS_N, *f);
    if (split_layout(id)) return g_settings.split_layout >= 0 && g_settings.split_layout <= 3 ? g_settings.split_layout : 0;
    if (split_share(id)) return g_settings.split_share_settings ? 1 : 0;
    if (split_join(id)) return g_settings.split_join ? 1 : 0;
    if (split_map(id)) return g_settings.split_map_zoom >= 0 && g_settings.split_map_zoom <= 2 ? g_settings.split_map_zoom : 1;
    if (split_pad(id)) return g_settings.split_pad >= 0 && g_settings.split_pad < 4 ? g_settings.split_pad : 1;
    if (split_pad1(id)) return g_settings.split_pad1 >= 0 && g_settings.split_pad1 <= 4 ? g_settings.split_pad1 : 0;
    if (split_windows_row(id)) return g_settings.split_windows >= 0 && g_settings.split_windows <= 2 ? g_settings.split_windows : 0;
    if (split_audio_row(id)) {
        int slot = split_row_slot(id), mode = *split_player_audio_field(slot);
        return mode >= 0 && mode < split_player_audio_modes(slot) ? mode : 0;
    }
    if (split_device_row(id)) {
        int slot = split_row_slot(id), i = device_index(slot);
        return i >= 0 ? i : device_count(slot) - 1;
    }
    if (split_music_row(id)) {
        int m = g_settings.split_music[split_row_slot(id) - 1];
        return m >= 0 && m < SPLIT_MUSIC_COUNT ? m : SPLIT_MUSIC_AUTO;
    }
    if (id == R_DISH_PICK) return g_dish;
    if (id == R_SAVE) return g_selected_save;
    if (id == R_MODE) return g_settings.coop_mode >= 0 && g_settings.coop_mode <= 2 ? g_settings.coop_mode : 0;
    if (id == R_NAMES || id == R_NAMES_L) return g_settings.coop_names ? 1 : 0;
    if (id == R_PARTY || id == R_PARTY_L) return g_settings.coop_party_hud ? 1 : 0;
    if (tpbuddy_row(id)) return g_settings.coop_tpbuddy ? 1 : 0;
    if (extra_row(id)) return g_settings.coop_extra_enemies >= 0 && g_settings.coop_extra_enemies <= 3 ? g_settings.coop_extra_enemies : 0;
    if (lwhits_row(id)) {
        int v = ehp_guest() && coop_net_lwhits() >= 0 ? coop_net_lwhits() : (g_settings.coop_lwhits ? 1 : 0);
        return v ? 1 : 0;
    }
    if (liveworld_row(id)) {
        int v = ehp_guest() && coop_net_liveworld() >= 0 ? coop_net_liveworld() : (g_settings.coop_liveworld ? 1 : 0);
        return v ? 1 : 0;
    }
    if (hostsave_row(id)) {
        int v = ehp_guest() && coop_net_hostsave() >= 0 ? coop_net_hostsave() : (g_settings.coop_hostsave ? 1 : 0);
        return v ? 1 : 0;
    }
    if (id == R_UPNP) return g_settings.coop_upnp ? 1 : 0;
    if (id == R_MARKS || id == R_MARKS_L) return g_settings.coop_sharemarks >= 0 && g_settings.coop_sharemarks <= 2 ? g_settings.coop_sharemarks : 1;
    if (id == R_TINT || id == R_TINT_L) return g_settings.coop_tint >= 0 && g_settings.coop_tint < COOP_TINT_COUNT ? g_settings.coop_tint : 0;
    if (ehp_row(id)) return ehp_index(ehp_guest() && coop_net_enemy_hp() >= 0 ? coop_net_enemy_hp() : g_settings.coop_enemyhp);
    if (look_row(id)) return g_settings.coop_look >= 0 && g_settings.coop_look < look_count() ? g_settings.coop_look : 0;
    if (revive_row(id)) {
        int v = ehp_guest() && coop_net_revive() >= 0 ? coop_net_revive() : g_settings.coop_revive;
        return v >= 0 && v < COOP_REVIVE_MODES ? v : 0;
    }
    if (respawn_row(id)) {
        int v = ehp_guest() && coop_net_respawn() >= 0 ? coop_net_respawn() : g_settings.coop_respawn;
        return v >= 0 && v < COOP_RESPAWN_MODES ? v : 0;
    }
    if (revive_hud_row(id)) return g_settings.coop_revive_hud >= 0 && g_settings.coop_revive_hud <= 2 ? g_settings.coop_revive_hud : 1;
    if (partner_arrow_row(id)) return g_settings.coop_partner_arrow >= 0 && g_settings.coop_partner_arrow <= 2 ? g_settings.coop_partner_arrow : 0;
    if (name_size_row(id)) return g_settings.coop_name_size >= 0 && g_settings.coop_name_size <= 2 ? g_settings.coop_name_size : 1;
    if (arrow_size_row(id)) return g_settings.coop_arrow_size >= 0 && g_settings.coop_arrow_size <= 2 ? g_settings.coop_arrow_size : 1;
    if (arrow_outline_row(id)) return g_settings.coop_arrow_outline >= 0 && g_settings.coop_arrow_outline <= 3 ? g_settings.coop_arrow_outline : 0;
    if (arrow_dist_row(id)) return g_settings.coop_arrow_dist >= 0 && g_settings.coop_arrow_dist <= 2 ? g_settings.coop_arrow_dist : 1;
    if (arrow_head_row(id)) return g_settings.coop_arrow_head ? 1 : 0;
    if (outline_row(id)) return g_settings.coop_outline >= 0 && g_settings.coop_outline <= 2 ? g_settings.coop_outline : 0;
    if (outline_w_row(id)) return g_settings.coop_outline_width >= 0 && g_settings.coop_outline_width <= 3 ? g_settings.coop_outline_width : 1;
    if (rest_row(id)) {
        int v = ehp_guest() && coop_net_rest_mode() >= 0 ? coop_net_rest_mode() : g_settings.coop_rest_mode;
        return v >= 0 && v < COOP_REST_MODES ? v : 0;
    }
    if (share_prog_row(id)) {
        int v = ehp_guest() && coop_net_share_prog() >= 0 ? coop_net_share_prog() : (g_settings.coop_share_prog ? 1 : 0);
        return v ? 1 : 0;
    }
    if (share_upgrades_row(id)) {
        int v = ehp_guest() && coop_net_share_upgrades() >= 0 ? coop_net_share_upgrades() : (g_settings.coop_share_upgrades ? 1 : 0);
        return v ? 1 : 0;
    }
    if (share_inv_row(id)) {
        int v = ehp_guest() && coop_net_share_inv() >= 0 ? coop_net_share_inv() : (g_settings.coop_share_inv ? 1 : 0);
        return v ? 1 : 0;
    }
    if (share_rupees_row(id)) {
        int v = ehp_guest() && coop_net_share_rupees() >= 0 ? coop_net_share_rupees() : (g_settings.coop_share_rupees ? 1 : 0);
        return v ? 1 : 0;
    }
    if (share_buffs_row(id)) {
        int v = ehp_guest() && coop_net_share_buffs() >= 0 ? coop_net_share_buffs() : (g_settings.coop_share_buffs ? 1 : 0);
        return v ? 1 : 0;
    }
    if (story_row(id)) {
        int v = ehp_guest() && coop_net_shared_story() >= 0 ? coop_net_shared_story() : (g_settings.coop_shared_story ? 1 : 0);
        return v ? 1 : 0;
    }
    if (pvp_row(id)) {
        int v = ehp_guest() && coop_net_player_damage() >= 0 ? coop_net_player_damage() : (g_settings.coop_player_damage ? 1 : 0);
        return v ? 1 : 0;
    }
    if (id == R_VOICE) return g_settings.coop_voice ? 1 : 0;
    if (id == R_VOICE_MODE) return g_settings.coop_voice_mode == COOP_VOICE_OPEN ? 1 : 0;
    if (id == R_VOICE_RANGE) {
        int v = ehp_guest() && coop_net_voice_range() >= 0 ? coop_net_voice_range() : g_settings.coop_voice_range;
        return v >= 0 && v < COOP_VOICE_RANGE_COUNT ? v : 1;
    }
    if (id == R_VOICE_VOL) return voice_vol_index(g_settings.coop_voice_volume);
    if (id == R_VOICE_AGC) return g_settings.coop_voice_agc ? 1 : 0;
    if (id == R_VOICE_MIC) { int k = mic_index(); return k >= 0 ? k : mic_count() - 1; }
    return 0;
}

extern "C" void coop_menu_set(int id, int v) {
    if (id == R_ROOM_SAVE) {
        if (v >= 0 && v < g_nroom_saves + 2) {
            g_room_save = v, g_room_slot[0] = 0, g_room_kept = true;
            g_room_new = v < g_nroom_saves ? -1 : v == g_nroom_saves ? COOP_PICK_COPY : COOP_PICK_EMPTY;
        }
        return;
    }
    if (int *f = hud_field(id)) {
        int n = id == R_HUD_SIZE ? HUD_SIZES_N : HUD_ELEMS_N;
        if (v >= 0 && v < n) *f = id == R_HUD_SIZE ? k_hud_sizes[v] : k_hud_elems[v];
        return;
    }
    if (split_layout(id) && v >= 0 && v < 4 && v != g_settings.split_layout) g_settings.split_layout = v, settings_save();
    if (split_map(id) && v >= 0 && v <= 2 && v != g_settings.split_map_zoom) g_settings.split_map_zoom = v, settings_save();
    if (split_share(id) && (v != 0) != (g_settings.split_share_settings != 0)) g_settings.split_share_settings = v != 0, settings_save();
    if (split_join(id) && (v != 0) != (g_settings.split_join != 0)) g_settings.split_join = v != 0, settings_save();
    if (split_pad(id) && v >= 0 && v < 4 && v != g_settings.split_pad) g_settings.split_pad = v, settings_save();
    if (split_pad1(id) && v >= 0 && v <= 4 && v != g_settings.split_pad1) g_settings.split_pad1 = v, settings_save();
    if (split_windows_row(id) && v >= 0 && v <= 2 && v != g_settings.split_windows) g_settings.split_windows = v, settings_save();
    if (split_audio_row(id) || split_device_row(id) || split_music_row(id)) {
        int slot = split_row_slot(id);
        char *device = split_player_device_field(slot);
        const size_t cap = sizeof g_settings.split_audio_device;
        if (v < 0 || v >= (split_device_row(id) ? g_ndevices : coop_menu_count(id))) return;
        if (split_audio_row(id)) {
            *split_player_audio_field(slot) = v;
            // (Own device with nothing chosen yet: the first device that is not the default one, as headphones would be,
            // nor another player's; all taken: the first that is not the default one)
            for (int pass = 0; v == SPLIT_AUDIO_DEVICE && pass < 2 && !device[0]; pass++)
                for (int i = 0; i < g_ndevices && !device[0]; i++) {
                    bool taken = g_ndevices > 1 && !strcmp(g_devices[i], g_default_device);
                    for (int s = 1; !pass && s <= SPLIT_SLOTS; s++)
                        taken |= s != slot && split_player_audio(s) == SPLIT_AUDIO_DEVICE && !strcmp(g_devices[i], split_player_device_field(s));
                    if (!taken) snprintf(device, cap, "%s", g_devices[i]);
                }
        } else if (split_device_row(id)) {
            snprintf(device, cap, "%s", g_devices[v]);
        } else {
            g_settings.split_music[slot - 1] = v;
        }
        settings_save();
        // (2026-12-04) a player who plays now hears the change at once (runtime/split_audio.h), not at its next start
        split_audio_publish(slot);
        return;
    }
    if (id == R_DISH_PICK && v >= 0 && v < g_ndishes) g_dish = v;
    if (id == R_SAVE && v >= 0 && v < (int)g_saves.size()) {
        g_selected_save = v;
        g_save_error.clear();
    }
    if (id == R_MODE && v >= 0 && v <= 2) g_settings.coop_mode = v, g_error[0] = 0;
    if (id == R_CONN && (v == 0 || v == 1)) {
        g_settings.coop_conn = v, g_error[0] = 0;
    }
    if (id == R_STEAM_HOST && v >= 0 && v < g_nsteam_hosts) {
        snprintf(g_settings.coop_steam_host, sizeof g_settings.coop_steam_host, "%llu", (unsigned long long)g_steam_hosts[v].id);
        g_error[0] = 0;
    }
    if (id == R_NAMES || id == R_NAMES_L) g_settings.coop_names = v ? 1 : 0;
    if (id == R_PARTY || id == R_PARTY_L) g_settings.coop_party_hud = v ? 1 : 0;
    if (tpbuddy_row(id)) g_settings.coop_tpbuddy = v ? 1 : 0;
    if (liveworld_row(id) && !ehp_guest()) g_settings.coop_liveworld = v ? 1 : 0, coop_net_set_liveworld(v != 0);
    if (lwhits_row(id) && !ehp_guest()) g_settings.coop_lwhits = v ? 1 : 0, coop_net_set_lwhits(v != 0);
    if (hostsave_row(id) && !ehp_guest()) g_settings.coop_hostsave = v ? 1 : 0, coop_net_set_hostsave(v != 0);
    if (extra_row(id) && v >= 0 && v <= 3) g_settings.coop_extra_enemies = v;
    if (id == R_UPNP) g_settings.coop_upnp = v ? 1 : 0;
    if ((id == R_MARKS || id == R_MARKS_L) && v >= 0 && v <= 2) g_settings.coop_sharemarks = v;
    if ((id == R_TINT || id == R_TINT_L) && v >= 0 && v < COOP_TINT_COUNT) g_settings.coop_tint = v, coop_net_set_tint(v);
    if (ehp_row(id) && v >= 0 && v < EHP_COUNT && !ehp_guest()) g_settings.coop_enemyhp = k_ehp[v];
    if (revive_row(id) && v >= 0 && v < COOP_REVIVE_MODES && !ehp_guest()) g_settings.coop_revive = v, coop_net_set_revive(v);
    if (respawn_row(id) && v >= 0 && v < COOP_RESPAWN_MODES && !ehp_guest()) g_settings.coop_respawn = v, coop_net_set_respawn(v);
    if (revive_hud_row(id) && v >= 0 && v <= 2) g_settings.coop_revive_hud = v;
    if (partner_arrow_row(id) && v >= 0 && v <= 2) g_settings.coop_partner_arrow = v;
    if (name_size_row(id) && v >= 0 && v <= 2) g_settings.coop_name_size = v;
    if (arrow_size_row(id) && v >= 0 && v <= 2) g_settings.coop_arrow_size = v;
    if (arrow_outline_row(id) && v >= 0 && v <= 3) g_settings.coop_arrow_outline = v;
    if (arrow_dist_row(id) && v >= 0 && v <= 2) g_settings.coop_arrow_dist = v;
    if (arrow_head_row(id)) g_settings.coop_arrow_head = v != 0;
    if (outline_row(id) && v >= 0 && v <= 2) g_settings.coop_outline = v;
    if (outline_w_row(id) && v >= 0 && v <= 3) g_settings.coop_outline_width = v;
    if (rest_row(id) && v >= 0 && v < COOP_REST_MODES && !ehp_guest()) g_settings.coop_rest_mode = v, coop_net_set_rest_mode(v);
    if (share_prog_row(id) && !ehp_guest()) g_settings.coop_share_prog = v != 0, coop_net_set_share_prog(v != 0);
    if (share_upgrades_row(id) && !ehp_guest()) g_settings.coop_share_upgrades = v != 0, coop_net_set_share_upgrades(v != 0);
    if (share_inv_row(id) && !ehp_guest()) g_settings.coop_share_inv = v != 0, coop_net_set_share_inv(v != 0);
    if (share_rupees_row(id) && !ehp_guest()) g_settings.coop_share_rupees = v != 0, coop_net_set_share_rupees(v != 0);
    if (share_buffs_row(id) && !ehp_guest()) g_settings.coop_share_buffs = v != 0, coop_net_set_share_buffs(v != 0);
    if (story_row(id) && !ehp_guest()) g_settings.coop_shared_story = v != 0, coop_net_set_shared_story(v != 0);
    if (pvp_row(id) && !ehp_guest()) g_settings.coop_player_damage = v != 0, coop_net_set_player_damage(v != 0);
    if (look_row(id) && v >= 0 && v < look_count() && v != g_settings.coop_look) g_settings.coop_look = v, settings_save();
    if (id == R_VOICE) g_settings.coop_voice = v != 0;
    if (id == R_VOICE_MODE && (v == 0 || v == 1)) g_settings.coop_voice_mode = v;
    if (id == R_VOICE_RANGE && v >= 0 && v < COOP_VOICE_RANGE_COUNT && !ehp_guest())
        g_settings.coop_voice_range = v, coop_net_set_voice_range(v);
    if (id == R_VOICE_VOL && v >= 0 && v < VOICE_VOL_COUNT) g_settings.coop_voice_volume = k_voice_vols[v];
    if (id == R_VOICE_AGC) g_settings.coop_voice_agc = v != 0;
    if (id == R_VOICE_MIC) {
        if (v == 0) g_settings.coop_voice_mic[0] = 0;
        else if (v > 0 && v - 1 < g_nmics)
            snprintf(g_settings.coop_voice_mic, sizeof g_settings.coop_voice_mic, "%s", g_mics[v - 1]);
    }
}

extern "C" bool coop_menu_off(int id, int) {
    if (id == R_READY) return !coop_room_in_save() || coop_room_open();
    if (split_action(id) && coop_split_max() == 1 && coop_split_count()) return coop_split_pending();  // (Remove)
    if (split_action(id))
        return coop_split_pending() || split_full() || (coop_net_on() && !split_can_add());
    if (split_drop(id)) return coop_split_pending() || !coop_split_count();
    if (split_layout(id)) return coop_split_pending() || coop_split_count();
    if (split_pad(id)) return coop_split_pending() || split_full();
    if (split_windows_row(id)) return coop_split_pending() || coop_split_count();
    if (split_pad1(id)) return coop_split_pending() || coop_split_count() || getenv("SAVAGEWIND_PAD");  // (set when the first player joins)
    if (split_audio_row(id)) return coop_split_pending();
    if (split_device_row(id)) return coop_split_pending() || split_player_audio(split_row_slot(id)) != SPLIT_AUDIO_DEVICE || !g_ndevices;
    if (split_music_row(id)) return coop_split_pending() || split_player_audio(split_row_slot(id)) == SPLIT_AUDIO_OFF;
    if (id == R_DISH_GIVE) return !g_ndishes || !coop_dish_can_give();
    if (id == R_TP_GO) return !coop_tpbuddy_can_request();
    if (id == R_USE_SAVE)
        return g_saves.empty() || !strcmp(g_saves[g_selected_save].name, g_active_save);
    if (id == R_HOST) return g_settings.coop_mode != COOP_MODE_JOIN;
    if (id == R_STEAM_HOST) return g_nsteam_hosts <= 0;
    if (ehp_row(id)) return ehp_guest() || (id == R_EHP && g_settings.coop_mode == COOP_MODE_JOIN);
    if (revive_row(id)) return ehp_guest() || (id == R_REVIVE && g_settings.coop_mode == COOP_MODE_JOIN);
    if (respawn_row(id)) return ehp_guest() || (id == R_RESPAWN && g_settings.coop_mode == COOP_MODE_JOIN);
    if (rest_row(id)) return ehp_guest() || (id == R_REST && g_settings.coop_mode == COOP_MODE_JOIN);
    if (share_prog_row(id)) return ehp_guest() || (id == R_SHARE_PROG && g_settings.coop_mode == COOP_MODE_JOIN);
    if (share_upgrades_row(id)) {
        int pr = ehp_guest() && coop_net_share_prog() >= 0 ? coop_net_share_prog() : (g_settings.coop_share_prog ? 1 : 0);
        return ehp_guest() || (id == R_SHARE_UPGRADES && g_settings.coop_mode == COOP_MODE_JOIN) || !pr;
    }
    if (share_inv_row(id)) return ehp_guest() || (id == R_SHARE_INV && g_settings.coop_mode == COOP_MODE_JOIN);
    if (story_row(id)) return ehp_guest() || (id == R_STORY && g_settings.coop_mode == COOP_MODE_JOIN);
    if (pvp_row(id)) return ehp_guest() || (id == R_PVP && g_settings.coop_mode == COOP_MODE_JOIN);
    if (extra_row(id)) return ehp_guest() || (id == R_EXTRA && g_settings.coop_mode == COOP_MODE_JOIN);  // (only the host's game makes them)
    if (liveworld_row(id)) return ehp_guest() || (id == R_LIVEWORLD && g_settings.coop_mode == COOP_MODE_JOIN);
    if (hostsave_row(id)) return ehp_guest() || (id == R_HOSTSAVE && g_settings.coop_mode == COOP_MODE_JOIN);
    if (lwhits_row(id)) {  // (only with Live world in menus on)
        int lw = ehp_guest() && coop_net_liveworld() >= 0 ? coop_net_liveworld() : (g_settings.coop_liveworld ? 1 : 0);
        return ehp_guest() || (id == R_LWHITS && g_settings.coop_mode == COOP_MODE_JOIN) || !lw;
    }
    if (share_rupees_row(id)) {
        int inv = ehp_guest() && coop_net_share_inv() >= 0 ? coop_net_share_inv() : (g_settings.coop_share_inv ? 1 : 0);
        return ehp_guest() || (id == R_SHARE_RUPEES && g_settings.coop_mode == COOP_MODE_JOIN) || !inv;
    }
    if (share_buffs_row(id)) {
        int inv = ehp_guest() && coop_net_share_inv() >= 0 ? coop_net_share_inv() : (g_settings.coop_share_inv ? 1 : 0);
        return ehp_guest() || (id == R_SHARE_BUFFS && g_settings.coop_mode == COOP_MODE_JOIN) || !inv;
    }
    if (look_row(id)) return fs_coop_look_count() <= 0 && g_settings.coop_look != 0;  // (no look: nothing to pick)
    if (look_apply_row(id)) return !look_pending() || coop_split_pending();
    if (id == R_VOICE) return !coop_voice_env_allowed() || split_audio_child();
    if (id == R_VOICE_RANGE)
        return ehp_guest() || !coop_voice_env_allowed() || split_audio_child() || !g_settings.coop_voice;
    if (id == R_VOICE_AGC)
        return !coop_voice_env_allowed() || !coop_voice_agc_env_allowed() || split_audio_child() || !g_settings.coop_voice;
    if (id >= R_VOICE_MODE && id <= R_VOICE_MIC) return !coop_voice_env_allowed() || split_audio_child() || !g_settings.coop_voice;
    if (id == R_ROUTER) {  // (Copy address: only once the router told it)
        CoopUpnpStatus st;
        coop_upnp_status(&st);
        return st.state != COOP_UPNP_OPEN || !st.external[0];
    }
    if (id == R_START) return g_settings.coop_mode == COOP_MODE_SOLO || coop_net_on() || coop_split_pending();
    if (id == R_LEAVE) return coop_split_pending();
    return false;
}

extern "C" const char *coop_menu_label(int id, int v) {
    std::string &o = buf();
    if (hud_field(id)) {
        int n = id == R_HUD_SIZE ? HUD_SIZES_N : HUD_ELEMS_N;
        int pct = (id == R_HUD_SIZE ? k_hud_sizes : k_hud_elems)[v >= 0 && v < n ? v : 0];
        if (id == R_HUD_SIZE && pct == 0) return tr("Off");
        char t[16];
        snprintf(t, sizeof t, "%d%%", pct);
        o = t;
        return o.c_str();
    }
    if (split_layout(id)) {
        static const char *const names[4] = {"Top / bottom", "Left / right", "Bottom / top", "Right / left"};
        return tr(names[v >= 0 && v < 4 ? v : 0]);
    }
    if (split_map(id)) return tr(k_split_zoom[v >= 0 && v <= 2 ? v : 1]);
    if (split_pad(id)) { o = std::to_string(v + 1); return o.c_str(); }
    if (split_windows_row(id)) return tr(k_split_windows[v >= 0 && v <= 2 ? v : 0]);
    if (split_pad1(id)) { if (v <= 0) return tr("Auto"); o = std::to_string(v); return o.c_str(); }
    if (split_audio_row(id)) return tr(k_split_audio[v >= 0 && v < SPLIT_AUDIO_COUNT ? v : 0]);
    if (split_device_row(id)) {
        if (v >= 0 && v < g_ndevices) return device_short(g_devices[v], o);
        const char *saved = split_player_device_field(split_row_slot(id));
        if (saved[0]) return device_short(saved, o);  // (saved, not connected now)
        return tr("(no devices found)");
    }
    if (split_music_row(id)) return tr(k_split_music[v >= 0 && v < SPLIT_MUSIC_COUNT ? v : 0]);
    if (split_name_row(id)) {
        const char *name = g_settings.split_name[split_row_slot(id) - 1];
        return name[0] ? name : tr("(automatic)");
    }
    if (split_action(id)) {
        // (4-player split screen) "Add player 2" keeps its translations; 3 and 4 use the numbered text
        int n = coop_split_next_player();
        if (coop_split_max() == 1 && coop_split_count()) return tr("Remove player 2");
        if (split_full()) return tr("Add a player");
        if (n == 2) return tr("Add player 2");
        char t[64];
        snprintf(t, sizeof t, tr("Add player %d"), n);
        o = t;
        return o.c_str();
    }
    if (split_drop(id)) {
        int n = coop_split_last_player();
        if (n <= 2) return tr("Remove player 2");
        char t[64];
        snprintf(t, sizeof t, tr("Remove player %d"), n);
        o = t;
        return o.c_str();
    }
    switch (id) {
    case R_DISH_PICK: return v >= 0 && v < g_ndishes ? items_dish_name(g_dishes[v].name) : "";
    case R_SUB_ONLINE: case R_SUB_SPLIT: case R_SUB_OPTS: case R_SUB_DISH: case R_SUB_SPLIT_L: case R_SUB_OPTS_L:
    case R_SUB_PLAYER: case R_SUB_MARKS: case R_SUB_VOICE: case R_SUB_PLAYER_L: case R_SUB_MARKS_L: case R_SUB_VOICE_L:
        return tr("Open");
    case R_DISH_GIVE: return tr("Give");
    case R_TP_GO: return tr("Go");
    case R_SAVE: return v >= 0 && v < (int)g_saves.size() ? save_label(g_saves[v].name) : "";
    case R_ROOM_SAVE:
        if (v >= 0 && v < g_nroom_saves) return g_room_saves[v];
        return tr(v == g_nroom_saves ? "New: a copy of my solo save" : "New: from the beginning");
    case R_READY: return tr(coop_room_open() ? "Starting" : coop_room_ready() ? "Yes" : "No");
    case R_USE_SAVE: return tr("Use");
    case R_NEW_SAVE: return tr("Create");
    case R_MODE: return tr(k_modes[v >= 0 && v < 3 ? v : 0]);
    case R_CONN: return v == 1 ? tr("Steam (experimental)") : tr("Direct");
    case R_STEAM_HOST:
        steam_hosts_update();  // (the list fills in while the page is open)
        if (g_nsteam_hosts <= 0) return tr("(no friend is hosting)");
        return g_steam_hosts[v >= 0 && v < g_nsteam_hosts ? v : 0].name;
    case R_MARKS: case R_MARKS_L: return tr(k_marks[v >= 0 && v <= 2 ? v : 1]);
    case R_EHP: case R_EHP_L: {
        if (ehp_guest() && coop_net_enemy_hp() < 0) return tr("(the host's)");
        int per = ehp_guest() ? coop_net_enemy_hp() : k_ehp[v >= 0 && v < EHP_COUNT ? v : 0];
        if (!per) return tr("Normal");
        char t[64];
        snprintf(t, sizeof t, tr("+%d%% per extra player"), per);
        o = t;
        return o.c_str();
    }
    case R_REVIVE: case R_REVIVE_L:
        if (ehp_guest() && coop_net_revive() < 0) return tr("(the host's)");
        return tr(k_revive[v >= 0 && v < COOP_REVIVE_MODES ? v : 0]);
    case R_RESPAWN: case R_RESPAWN_L:
        if (ehp_guest() && coop_net_respawn() < 0) return tr("(the host's)");
        return tr(k_respawn[v >= 0 && v < COOP_RESPAWN_MODES ? v : 0]);
    case R_REVIVE_HUD: case R_REVIVE_HUD_L:
        return tr(k_revive_hud[v >= 0 && v <= 2 ? v : 1]);
    case R_PARTNER_ARROW: case R_PARTNER_ARROW_L:
        return tr(k_partner_arrow[v >= 0 && v <= 2 ? v : 0]);
    case R_NAME_SIZE: case R_NAME_SIZE_L:
        return tr(k_size[v >= 0 && v <= 2 ? v : 1]);
    case R_ARROW_SIZE: case R_ARROW_SIZE_L:
        return tr(k_size[v >= 0 && v <= 2 ? v : 1]);
    case R_ARROW_OUTLINE: case R_ARROW_OUTLINE_L:
        return tr(k_arrow_outline[v >= 0 && v <= 3 ? v : 0]);
    case R_ARROW_DIST: case R_ARROW_DIST_L:
        return tr(k_arrow_dist[v >= 0 && v <= 2 ? v : 1]);
    case R_EXTRA: case R_EXTRA_L:
        if (ehp_guest()) return tr("(the host's)");  // (not sent to guests: only the host's game makes them)
        return tr(k_extra[v >= 0 && v <= 3 ? v : 0]);
    case R_OUTLINE: case R_OUTLINE_L:
        return tr(k_outline[v >= 0 && v <= 2 ? v : 0]);
    case R_OUTLINE_W: case R_OUTLINE_W_L:
        return tr(k_outline_w[v >= 0 && v <= 3 ? v : 1]);
    case R_REST: case R_REST_L:
        if (ehp_guest() && coop_net_rest_mode() < 0) return tr("(the host's)");
        return tr(k_rest_mode[v >= 0 && v < COOP_REST_MODES ? v : 0]);
    case R_VOICE_MODE: {
        if (v == COOP_VOICE_OPEN) return tr("Open mic");
        const char *pad_btn = bind_pad_label(SDL_GAMEPAD_BUTTON_MISC1, bind_label_family());
        char t[96];
        snprintf(t, sizeof t, "%s (V / %s)", tr("Push to talk"), pad_btn);
        o = t;
        return o.c_str();
    }
    case R_VOICE_RANGE:
        if (ehp_guest() && coop_net_voice_range() < 0) return tr("(the host's)");
        return tr(k_voice_ranges[v >= 0 && v < COOP_VOICE_RANGE_COUNT ? v : 1]);
    case R_VOICE_VOL: {
        char t[32];
        snprintf(t, sizeof t, "%d%%", k_voice_vols[v >= 0 && v < VOICE_VOL_COUNT ? v : 5]);
        o = t;
        return o.c_str();
    }
    case R_VOICE_MIC:
        if (v == 0) return tr("Default");
        if (v > 0 && v - 1 < g_nmics) return device_short(g_mics[v - 1], o);
        if (g_settings.coop_voice_mic[0]) return device_short(g_settings.coop_voice_mic, o);
        return tr("Default");
    case R_TINT: case R_TINT_L: return tr(k_tints[v >= 0 && v < COOP_TINT_COUNT ? v : 0]);
    case R_LOOK_APPLY: case R_LOOK_APPLY_L:
        return tr(!look_pending() ? "In use" : lookapply_armed() ? "Press A again" : "Restart");
    case R_LOOK: case R_LOOK_L: {
        const char *label = look_label(v, o);
        if (v != fs_coop_look_index()) {  // (it applies at the next start)
            char t[96];
            snprintf(t, sizeof t, "%s %s", label, tr("(next start)"));
            o = t;
            return o.c_str();
        }
        return label;
    }
    case R_NAME: return g_settings.coop_name[0] ? g_settings.coop_name : tr("(not set)");
    case R_HOST: return g_settings.coop_host[0] ? g_settings.coop_host : tr("(not set)");
    case R_PORT: o = std::to_string(port()); return o.c_str();
    case R_CODE: return g_settings.coop_code[0] ? g_settings.coop_code : tr("(none)");
    case R_START: return tr(g_settings.coop_mode == COOP_MODE_JOIN ? "Join" : g_settings.coop_mode == COOP_MODE_HOST ? "Host" : "Start");
    case R_STATUS: {
        if (coop_room_active()) {  // (ROOM) "Ready: 1 / 2", "Waiting for a player to join...", "Getting the host's world: 40%"
            o = coop_menu_desc(R_READY);
            size_t dot = o.find(". ");
            if (dot != std::string::npos) o.resize(dot);  // (the row has room for the first sentence)
            return o.c_str();
        }
        if (!coop_net_on()) return tr("Off");
        if (copycode_on() && !coop_net_split_room() && *coop_net_room_code() &&
            std::chrono::steady_clock::now() < g_status_copied_until)
            return tr("Room code copied");
        int others = g_nlobby > 0 ? g_nlobby - 1 : 0;
        char t[96];
        if (coop_net_is_host()) snprintf(t, sizeof t, tr("Hosting, %d joined"), others);
        else snprintf(t, sizeof t, "%s", coop_net_my_id() >= 0 ? tr("Joined") : tr("Connecting..."));
        o = t;  // (0.2.0: the room code moved to the row's description line: with it the text ran out of the box)
        return o.c_str();
    }
    case R_ROUTER: {
        CoopUpnpStatus st;
        coop_upnp_status(&st);
        if (st.external[0] && std::chrono::steady_clock::now() < g_copied_until) return tr("Address copied");
        return tr(coop_upnp_status_short(&st));
    }
    case R_LAN: {
        char a[48];
        if (!coop_lan_address(a, sizeof a)) return "-";
        if (std::chrono::steady_clock::now() < g_lan_copied_until) return tr("Address copied");
        o = a;
        return o.c_str();
    }
    case R_CODE_L: {
        const char *code = coop_net_room_code();
        if (!*code) return "-";
        if (std::chrono::steady_clock::now() < g_code_copied_until) return tr("Room code copied");
        return code;
    }
    case R_REFRESH: return tr("Refresh");
    case R_LEAVE: return tr(coop_room_active() ? (leave_armed() ? "Press A again" : "Leave") : stop_only() ? "Stop" : leave_armed() ? "Press A again" : leavekeep() ? "Stop" : "Leave");
    }
    if (id >= R_PLAYER0 && id <= R_PLAYER_LAST) {
        int k = id - R_PLAYER0;
        if (k >= g_nlobby) return "-";
        const CoopLobbyEntry &e = g_lobby[k];
        char t[96];
        if (e.me) snprintf(t, sizeof t, "%s", tr("You"));
        else if (e.age_s < 0 || e.age_s > 5) snprintf(t, sizeof t, "%s", tr("Waiting"));
        else if (e.ping_ms >= 0) snprintf(t, sizeof t, tr("Connected, %d ms"), e.ping_ms);
        else snprintf(t, sizeof t, "%s", tr("Connected"));
        o = t;
        if (coop_room_active() && (e.me ? coop_room_ready() : e.ready)) o += std::string(" - ") + tr("Ready");  // (ROOM)
        return o.c_str();
    }
    return "";
}

extern "C" const char *coop_menu_title(int id) {
    if (split_pad1(id)) {  // (#120: the translated "Player %d controller")
        char t[64];
        snprintf(t, sizeof t, tr("Player %d controller"), 1);
        return (buf() = t).c_str();
    }
    if (split_pad(id) && coop_split_count() && !split_full()) {  // (4-player split screen) the next player's
        char t[64];
        snprintf(t, sizeof t, tr("Player %d controller"), coop_split_next_player());
        return (buf() = t).c_str();
    }
    if (id == R_LEAVE && coop_room_active()) return tr("Leave the room");
    if (split_player_row(id)) {  // (#172, #173)
        char t[96];
        snprintf(t, sizeof t, tr(split_name_row(id) ? "Player %d name" : split_music_row(id) ? "Player %d music"
                                 : split_audio_row(id) ? "Player %d sound" : "Player %d sound device"), split_row_slot(id) + 1);
        return (buf() = t).c_str();
    }
    if (id == R_LEAVE && (stop_only() || leavekeep())) return tr(coop_net_is_host() ? "Stop hosting" : "Stop joining");
    if (look_apply_row(id) && look_pending()) return tr("Apply (restarts the game)");
    if (id == R_SAVE) {
        const char *title = tr("Save profile");
        return strcmp(title, "Save profile") ? title : "Save";
    }
    if (id < R_PLAYER0 || id > R_PLAYER_LAST) return nullptr;
    int k = id - R_PLAYER0;
    std::string &o = buf();
    if (k >= g_nlobby) return "-";
    const CoopLobbyEntry &e = g_lobby[k];
    char t[96];
    if (e.name[0]) snprintf(t, sizeof t, "%s", e.name);
    else if (e.host) snprintf(t, sizeof t, "%s", tr("The host"));
    else snprintf(t, sizeof t, tr("Player %d"), e.pid >= 0 ? e.pid + 1 : 0);
    o = t;
    return o.c_str();
}

extern "C" const char *coop_menu_desc(int id) {
    if (id == R_READY && !coop_room_active()) id = R_START;  // (left the room with the pointer on that row)
    if (id == R_READY) {  // (ROOM) "Ready: 1 / 2", "Waiting for a player to join...", "Getting the host's world: 40%"
        char s[160];
        int a = 0, b = 0;
        std::string &d = buf();
        coop_room_status(s, sizeof s);
        if (sscanf(s, "Ready: %d / %d", &a, &b) == 2) {
            char u[160];
            snprintf(u, sizeof u, tr("Ready: %d / %d. The game starts when everyone is ready."), a, b);
            d = u;
        } else if (sscanf(s, "Getting the host's world: %d%%", &a) == 1) {
            char u[160];
            snprintf(u, sizeof u, tr("Getting the host's world: %d%%"), a);
            d = u;
        } else {
            d = tr(s);
        }
        return d.c_str();
    }
    if (id == R_START && !g_error[0] && coop_room_notice()[0]) return tr(coop_room_notice());
    if (id == R_LEAVE && coop_room_active()) return tr("Saves, then leaves the room: back to the title screen and your solo save.");
    if (split_action(id) && coop_split_failed()) return tr("Could not start split screen. See the game log.");
    if (split_action(id) && coop_split_max() > 1)
        return tr("Up to four players on one PC, each with their own controller. With three or four, each gets a "
                  "quarter of the window.");
    if (id == R_LEAVE && stop_only())
        return tr("Nobody has connected yet: back to the setup page to change the address or the mode. No restart.");
    if (id == R_LEAVE && leavekeep())
        return tr("Ends the co-op game for everyone; you keep playing in your world. No restart.");
    if (look_row(id) && !lookapply_on())
        return tr("Link, or the look your SWMM mods give Link (e.g. Linkle). The others see it if they have the same mods. Applies at the next start.");
    if (look_apply_row(id)) {
        if (!look_pending()) return tr("The look picked above is the one in use. Pick another one to apply it.");
        if (lookapply_armed()) return tr("Press again to restart (unsaved progress is lost).");
        if (coop_split_count())
            return tr("Restarts the game with the new look and loads your latest save. Unsaved progress is lost. The "
                      "other split-screen players restart too and come back by themselves.");
    }
    std::string &o = buf();
    char t[256];
    if (split_name_row(id)) {
        int slot = split_row_slot(id);
        char name[COOP_NAME_LEN];
        coop_net_split_name(slot + 1, name);
        snprintf(t, sizeof t, tr("The name the others see. Empty: \"%s\"."), name);
        o = t;
        if (coop_split_count() >= slot) o = o + " " + tr("Applies the next time this player is added.");
        return o.c_str();
    }
    if (split_music_row(id)) {
        int slot = split_row_slot(id), mode = split_player_audio(slot);
        if (mode == SPLIT_AUDIO_OFF) return tr("This player's game makes no sound: turn their sound on first.");
        o = tr(slot > 1 ? "Whether this player's game plays the music. Auto: on."
                        : "Whether this player's game plays the music. Auto: on with their own device, off on shared speakers.");
        if (coop_split_count() >= slot && split_audio_not_live()) o = o + " " + tr("Applies the next time this player is added.");
        return o.c_str();
    }
    if (int slot = split_row_slot(id); slot > 1 && split_audio_row(id)) {
        o = tr(split_player_audio(slot) == SPLIT_AUDIO_DEVICE ? "This player's sound on another output, such as headphones."
                                                              : "This player's game makes no sound.");
        if (coop_split_count() >= slot && split_audio_not_live()) o = o + " " + tr("Applies the next time this player is added.");
        return o.c_str();
    }
    if (int slot = split_row_slot(id); slot > 1 && split_device_row(id)) {
        if (split_player_audio(slot) != SPLIT_AUDIO_DEVICE) return tr("Pick Own device under this player's sound first.");
        if (!g_ndevices) return tr("No sound output devices were found.");
        int k = device_index(slot);
        if (k < 0) o = tr("This device is not connected now: the default device is used.");
        else if (g_ndevices == 1) o = tr("This is the only device: the same as player 1's.");
        else if (!strcmp(g_devices[k], g_default_device)) o = tr("The same device as player 1's (the default device).");
        else o = tr("The output device this player's sound plays on.");
        if (coop_split_count() >= slot && split_audio_not_live()) o = o + " " + tr("Applies the next time this player is added.");
        return o.c_str();
    }
    if (split_audio_row(id)) {
        o = tr(g_settings.split_audio == SPLIT_AUDIO_DEVICE ? "Player 2's full sound, music too, on another output such as headphones."
               : g_settings.split_audio == SPLIT_AUDIO_SHARED ? "Player 2's game on the same speakers: quieter, no music, silent while you are close together."
               : "Only player 1's game makes sound.");
        if (coop_split_pid() && split_audio_not_live()) o = o + " " + tr("Applies the next time player 2 is added.");
        return o.c_str();
    }
    if (split_device_row(id)) {
        if (g_settings.split_audio != SPLIT_AUDIO_DEVICE) return tr("Pick Own device under Player 2 sound first.");
        if (!g_ndevices) return tr("No sound output devices were found.");
        int k = device_index(1);
        if (k < 0) o = tr("This device is not connected now: player 2 uses the default device.");
        else if (g_ndevices == 1) o = tr("This is the only device: the same as player 1's.");
        else if (!strcmp(g_devices[k], g_default_device)) o = tr("The same device as player 1's (the default device).");
        else o = tr("The output device player 2's sound plays on.");
        if (coop_split_pid() && split_audio_not_live()) o = o + " " + tr("Applies the next time player 2 is added.");
        return o.c_str();
    }
    if (id == R_VOICE_MODE) {
        if (g_settings.coop_voice_mode == COOP_VOICE_OPEN)
            return tr("Sends automatically while you speak (quiet background noise is gated out).");
        const char *pad_btn = bind_pad_label(SDL_GAMEPAD_BUTTON_MISC1, bind_label_family());
        snprintf(t, sizeof t, tr("Hold V on keyboard, or %s (or L3 + Minus) on controller to talk."), pad_btn);
        o = t;
        return o.c_str();
    }
    if (id == R_DISH_PICK && g_ndishes) {
        const CoopDish &dish = g_dishes[g_dish];
        snprintf(t, sizeof t, tr("%g hearts · %d:%02d · Effect strength %g"),
                 dish.hearts / 4.0, dish.seconds / 60, dish.seconds % 60, (double)dish.level);
        o = t;
        return o.c_str();
    }
    if (id == R_TP_GO) {
        if (const char *notice = coop_menu_tp_notice(true)) return notice;
    }
    if (id == R_DISH_GIVE) {
        const char *notice = coop_menu_dish_notice(true);
        if (notice) return notice;
        if (!coop_dish_can_give()) return tr("Move within 10 m of your co-op partner.");
    }
    if (!g_save_error.empty() && id == g_save_error_row) return g_save_error.c_str();
    if (id == R_SAVE) {
        snprintf(t, sizeof t, tr("Active save: %s"), save_label(g_active_save));
        o = t;
        return o.c_str();
    }
    if (id == R_START) {
        if (g_error[0]) {
            snprintf(t, sizeof t, tr("Could not start: %s"), g_error);
            o = t;
            return o.c_str();
        }
        if (g_settings.coop_mode == COOP_MODE_SOLO) return tr("Pick Host or Join under Mode first.");
        if (coop_net_on()) return tr("Co-op is already running.");
        return nullptr;
    }
    if ((id == R_NAME || id == R_HOST || id == R_PORT || id == R_CODE || id == R_CONN || id == R_STEAM_HOST) && g_error[0]) {
        o = g_error;
        return o.c_str();
    }
    if (id == R_STATUS) {
        if (!coop_net_on()) return "";
        if (coop_net_split_room()) return tr("Local split-screen room.");
        if (!coop_net_is_host()) snprintf(t, sizeof t, "%s", tr("In a host's game. Leave ends it for you."));
        else if (coop_net_env_driven())  // (started by the launcher: its port, not this page's)
            snprintf(t, sizeof t, "%s", tr("Hosting. The others join with your IP address and port."));
        else if (steam_mode())
            snprintf(t, sizeof t, "%s", tr("Hosting over Steam. Your Steam friends pick you under Online > Steam host."));
        else snprintf(t, sizeof t, tr("Hosting on UDP port %d. Others join with your IP and this port."), port());
        const char *code = coop_net_room_code();
        if (*code) {  // (the friends need the code too — host and guest can both copy/share it)
            if (coop_net_is_host()) {
                if (coop_net_env_driven()) snprintf(t, sizeof t, tr("Room code %s. Others join with your IP, port and this code."), code);
                else snprintf(t, sizeof t, tr("Room code %s. Others join with your IP, port %d and this code."), code, port());
            } else {
                snprintf(t, sizeof t, tr("Room code %s. In a host's game. Leave ends it for you."), code);
            }
        }
        o = t;
        if (*code && copycode_on()) o = o + " " + tr("A: copy room code.");
        return o.c_str();
    }
    if (id == R_ROUTER) {
        CoopUpnpStatus st;
        coop_upnp_status(&st);
        char line[320];
        o = coop_upnp_status_text(&st, tr, line, sizeof line);
        return o.c_str();
    }
    if (id >= R_PLAYER0 && id <= R_PLAYER_LAST) {
        int k = id - R_PLAYER0;
        if (k >= g_nlobby) return "";
        const CoopLobbyEntry &e = g_lobby[k];
        const char *role = e.host ? tr("The host") : e.partner ? tr("World partner") : tr("Guest");
        const char *place = e.in_world ? game_place_name(e.pos[0], e.pos[2]) : nullptr;
        if (place && *place) snprintf(t, sizeof t, "%s. %s", role, place);
        else if (e.in_world) snprintf(t, sizeof t, tr("%s. At %.0f, %.0f."), role, e.pos[0], e.pos[2]);
        else snprintf(t, sizeof t, tr("%s. Not in the world yet."), role);
        o = t;
        return o.c_str();
    }
    return nullptr;
}

extern "C" int coop_menu_press(int id) {
    if (split_action(id) || split_drop(id)) {
        if (!coop_menu_off(id, 0)) {
            bool add = split_action(id) && !(coop_split_max() == 1 && coop_split_count());
            if (coop_split_request(add, g_settings.split_layout, coop_menu_get(R_SPLIT_PAD) + 1))
                fprintf(stderr, "[split] menu requested %s\n", add ? "add" : "remove");
        }
        return COOP_PRESS_REDRAW;
    }
    char t[96];
    if (split_name_row(id)) {  // (#172)
        char *name = g_settings.split_name[split_row_slot(id) - 1];
        if (!ask("Player name", name, COOP_NAME_LEN - 1, t, sizeof t)) return COOP_PRESS_NONE;
        snprintf(name, sizeof g_settings.split_name[0], "%s", t);
        settings_save();
        return COOP_PRESS_REDRAW;
    }
    switch (id) {
    case R_SUB_ONLINE: case R_SUB_SPLIT: case R_SUB_OPTS: case R_SUB_DISH: case R_SUB_SPLIT_L: case R_SUB_OPTS_L:
    case R_SUB_PLAYER: case R_SUB_MARKS: case R_SUB_VOICE: case R_SUB_PLAYER_L: case R_SUB_MARKS_L: case R_SUB_VOICE_L:
        return COOP_PRESS_SUBMENU;
    case R_DISH_GIVE:
        if (g_ndishes) coop_dish_request(&g_dishes[g_dish]);
        return COOP_PRESS_REDRAW;
    case R_TP_GO:
        if (!coop_menu_off(id, 0)) coop_tpbuddy_request(-1);
        return COOP_PRESS_REDRAW;
    case R_USE_SAVE: {
        if (!saves_on() || coop_net_on() || coop_menu_off(id, 0)) return COOP_PRESS_NONE;
        SpCode code = sp_set_active(NULL, g_saves[g_selected_save].name);
        if (code != SP_OK) return save_failure(id, code);
        settings_save();
        rt_request_reboot(1);
        return COOP_PRESS_NONE;
    }
    case R_NEW_SAVE: {
        if (!saves_on() || coop_net_on()) return COOP_PRESS_NONE;
        if (!ask("New save", "", SP_NAME_MAX, t, sizeof t)) return COOP_PRESS_NONE;
        SpCode code = sp_validate_name(t);
        if (code == SP_OK) code = sp_create(NULL, t);
        if (code != SP_OK) return save_failure(id, code);
        snprintf(g_new_save, sizeof g_new_save, "%s", t);
        return COOP_PRESS_REOPEN;
    }
    case R_NAME:
        if (!ask("Your name", g_settings.coop_name, COOP_NAME_LEN - 1, t, sizeof t)) return COOP_PRESS_NONE;
        snprintf(g_settings.coop_name, sizeof g_settings.coop_name, "%s", t);
        settings_save();
        if (coop_net_on()) coop_net_set_name(g_settings.coop_name);
        g_error[0] = 0;
        return COOP_PRESS_REDRAW;
    case R_HOST:
        if (g_settings.coop_mode != COOP_MODE_JOIN) return COOP_PRESS_NONE;
        if (!ask("Host address", g_settings.coop_host, 23, t, sizeof t)) return COOP_PRESS_NONE;
        if (strchr(t, ':')) *strchr(t, ':') = 0;  // (the port has its own row)
        snprintf(g_settings.coop_host, sizeof g_settings.coop_host, "%s", t);
        settings_save();
        g_error[0] = 0;
        return COOP_PRESS_REDRAW;
    case R_PORT: {
        char cur[16];
        snprintf(cur, sizeof cur, "%d", port());
        if (!ask("Port", cur, 5, t, sizeof t)) return COOP_PRESS_NONE;
        char *end = nullptr;
        long p = strtol(t, &end, 10);
        if (!*t || (end && *end) || p < 1 || p > 65535) {
            snprintf(g_error, sizeof g_error, tr("\"%s\" is not a port (a number from 1 to 65535)."), t);
            return COOP_PRESS_REDRAW;
        }
        g_settings.coop_port = (int)p;
        settings_save();
        g_error[0] = 0;
        return COOP_PRESS_REDRAW;
    }
    case R_CODE:
        if (!ask("Room code", g_settings.coop_code, 23, t, sizeof t)) return COOP_PRESS_NONE;
        snprintf(g_settings.coop_code, sizeof g_settings.coop_code, "%s", t);
        settings_save();
        g_error[0] = 0;
        return COOP_PRESS_REDRAW;
    case R_START: {
        if (coop_menu_off(id, 0)) return COOP_PRESS_NONE;
        CoopNetConfig c = {};
        c.mode = g_settings.coop_mode;
        c.steam = steam_mode();
        if (!coop_overlay_here()) {  // (without them the others can't be shown)
            snprintf(g_error, sizeof g_error, "%s", tr("The co-op files are missing. Close the game and start it with PLAY CO-OP.bat."));
            return COOP_PRESS_REDRAW;
        }
        if (c.mode == COOP_MODE_JOIN && c.steam) {
            // (coop-steam) the friend picked on the Steam host row (shown hosting when the page opened)
            if (steam_host_index() < 0 && g_nsteam_hosts > 0)
                snprintf(g_settings.coop_steam_host, sizeof g_settings.coop_steam_host, "%llu", (unsigned long long)g_steam_hosts[0].id);
            if (!g_settings.coop_steam_host[0]) {
                snprintf(g_error, sizeof g_error, "%s", tr("pick a Steam host first (a Steam friend who is hosting)."));
                return COOP_PRESS_REDRAW;
            }
            snprintf(c.peer, sizeof c.peer, "steam:%s", g_settings.coop_steam_host);
        } else if (c.mode == COOP_MODE_JOIN) {
            if (!g_settings.coop_host[0]) {
                snprintf(g_error, sizeof g_error, "%s", tr("type the host's address first."));
                return COOP_PRESS_REDRAW;
            }
            c.port = 0;  // (any free port here; the host's is in the address)
            if (strchr(g_settings.coop_host, ':')) snprintf(c.peer, sizeof c.peer, "%s", g_settings.coop_host);  // (LOBBYUI: with its port)
            else snprintf(c.peer, sizeof c.peer, "%s:%d", g_settings.coop_host, port());
        } else {
            c.port = port();
        }
        snprintf(c.code, sizeof c.code, "%s", g_settings.coop_code);
        snprintf(c.name, sizeof c.name, "%s", g_settings.coop_name[0] ? g_settings.coop_name : (c.mode == COOP_MODE_HOST ? "Host" : "Player"));
        settings_save();
        // (ROOM) the host's game starts again in the multiplayer save; a guest gets the host's world first
        bool new_copy = g_room_save == g_nroom_saves;
        int save = g_room_save < g_nroom_saves ? g_room_save : new_copy ? COOP_ROOM_SAVE_COPY : COOP_ROOM_SAVE_EMPTY;
        if (rooms_on() ? !coop_room_start(&c, save, save >= 0 ? g_room_saves[save] : new_copy ? g_room_slot : "") : !coop_net_start(&c)) {
            snprintf(g_error, sizeof g_error, "%s", coop_net_error());
            fprintf(stderr, "[coop] menu: start failed: %s\n", g_error);
            return COOP_PRESS_REDRAW;
        }
        g_error[0] = 0;
        if (c.mode == COOP_MODE_HOST) g_room_new = -1, g_room_slot[0] = 0, g_room_kept = false;  // (it is one of the list from now on)
        fprintf(stderr, "[coop] menu: started as %s\n", c.mode == COOP_MODE_HOST ? "host" : "guest");
        return COOP_PRESS_LOBBY;
    }
    case R_READY:
        if (coop_menu_off(id, 0)) return COOP_PRESS_NONE;
        coop_room_set_ready(!coop_room_ready());
        return COOP_PRESS_REDRAW;
    case R_STATUS: {  // (Issue #12) Copy the room code when set
        if (!copycode_on() || coop_net_split_room()) return COOP_PRESS_NONE;
        const char *code = coop_net_room_code();
        if (!*code) return COOP_PRESS_NONE;
        if (SDL_SetClipboardText(code)) {
            g_status_copied_until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            fprintf(stderr, "[coop] menu: the room code was copied to the clipboard\n");
        }
        return COOP_PRESS_REDRAW;
    }
    case R_ROUTER: {  // (coop-upnp) Copy address
        CoopUpnpStatus st;
        coop_upnp_status(&st);
        if (st.state != COOP_UPNP_OPEN || !st.external[0]) return COOP_PRESS_NONE;
        if (SDL_SetClipboardText(st.external)) {
            g_copied_until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            fprintf(stderr, "[coop] upnp: the internet address was copied to the clipboard\n");
        }
        return COOP_PRESS_REDRAW;
    }
    case R_LAN: {  // (0.1.1) Copy the Same Wi-Fi address
        char a[48];
        if (!coop_lan_address(a, sizeof a)) return COOP_PRESS_NONE;
        if (SDL_SetClipboardText(a)) {
            g_lan_copied_until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            fprintf(stderr, "[coop] menu: the same Wi-Fi address was copied to the clipboard\n");
        }
        return COOP_PRESS_REDRAW;
    }
    case R_CODE_L: {  // (Issue #12) Copy the room code from the dedicated lobby row
        if (!copycode_on() || coop_net_split_room()) return COOP_PRESS_NONE;
        const char *code = coop_net_room_code();
        if (!*code) return COOP_PRESS_NONE;
        if (SDL_SetClipboardText(code)) {
            g_code_copied_until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            fprintf(stderr, "[coop] menu: the room code was copied to the clipboard\n");
        }
        return COOP_PRESS_REDRAW;
    }
    case R_REFRESH:
        return COOP_PRESS_REOPEN;
    case R_LOOK_APPLY: case R_LOOK_APPLY_L:
        if (!lookapply_on() || coop_menu_off(id, 0)) return COOP_PRESS_NONE;
        if (!lookapply_armed()) {
            g_lookapply_armed = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            return COOP_PRESS_REDRAW;
        }
        g_lookapply_armed = {};
        fprintf(stderr, "[coop] menu: applying the look, the game starts again\n");
        settings_save();
        coop_lookapply_restart();
        return COOP_PRESS_NONE;
    case R_LEAVE:
        if (coop_menu_off(id, 0)) return COOP_PRESS_NONE;
        if (coop_room_active()) {  // (ROOM)
            if (!leave_armed()) {
                g_leave_armed = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                return COOP_PRESS_REDRAW;
            }
            g_leave_armed = {};
            settings_save();
            coop_room_leave_saved();
            return COOP_PRESS_SETUP;
        }
        if (stop_only()) {  // (0.1.1) nobody connected yet: back to the setup page, no restart
            g_leave_armed = {};
            fprintf(stderr, "[coop] menu: stopped before anyone connected: back to the setup page\n");
            coop_net_stop();
            settings_save();
            return COOP_PRESS_SETUP;
        }
        if (!leave_armed()) {
            g_leave_armed = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            return COOP_PRESS_REDRAW;
        }
        g_leave_armed = {};
        if (leavekeep()) {
            fprintf(stderr, "[coop] menu: stopped hosting, the game goes on (LEAVEKEEP)\n");
            coop_net_stop();
            settings_save();
            return COOP_PRESS_SETUP;
        }
        fprintf(stderr, "[coop] menu: leaving co-op, the game starts again\n");
        coop_net_stop();
        settings_save();
        rt_request_reboot(1);
        return COOP_PRESS_NONE;
    }
    return COOP_PRESS_NONE;
}

extern "C" bool coop_menu_tick(void) {
    auto now = std::chrono::steady_clock::now();
    if (now < g_next_redraw) return false;
    g_next_redraw = now + std::chrono::seconds(1);
    lobby_update();
    return true;
}

extern "C" const char *coop_menu_tp_notice(bool recent_only) {
    switch (coop_tpbuddy_status(recent_only)) {
    case TP_QUEUED: return tr("Close the pause menu to teleport.");
    case TP_GOING: return tr("Teleporting to your partner...");
    case TP_DONE: return tr("Teleported next to your partner.");
    case TP_NO_PARTNER: return tr("No other player to teleport to.");
    case TP_LOADING: return tr("Your partner is still loading.");
    case TP_ELSEWHERE: return tr("Your partner is in another area.");
    case TP_NOT_GROUND: return tr("Your partner is not on solid ground.");
    case TP_TOO_CLOSE: return tr("You are already next to your partner.");
    case TP_COOLDOWN: return tr("Wait a few seconds before teleporting again.");
    case TP_BUSY: return tr("Not possible right now (cutscene, loading, riding or downed).");
    case TP_FAILED: return tr("The teleport failed.");
    case TP_TRIAL: return tr("Leave the island's trial first: your gear is still held there.");
    case TP_LASTFIGHT: return tr("Not possible during the fight against Ganon.");
    default: return nullptr;
    }
}

extern "C" const char *coop_menu_dish_notice(bool recent_only) {
    switch (coop_dish_status(recent_only)) {
    case DISH_QUEUED: return tr("Close the pause menu to hand the dish over.");
    case DISH_SENDING: return tr("Waiting for your partner to receive the dish.");
    case DISH_SENT: return tr("Dish given to your partner.");
    case DISH_RECEIVED: return tr("Your partner gave you a dish.");
    case DISH_RETURNING: return tr("Waiting for room to return your dish.");
    case DISH_RETURNED: return tr("Your partner could not receive the dish. It was returned.");
    case DISH_TOO_FAR: return tr("Move within 10 m of your co-op partner.");
    case DISH_CHANGED: return tr("That dish is no longer in your pouch.");
    default: return nullptr;
    }
}

// ------------------------------------------------------------------ 0.7.0 ImGui settings page (menu.mm / launcher.mm)
static const CoopMenuRow *find_coop_row(int id) {
    for (const CoopMenuRow &r : k_rows)
        if (r.id == id) return &r;
    return nullptr;
}

static void draw_coop_row(int id, bool &need_setup) {
    const CoopMenuRow *r = find_coop_row(id);
    if (!r) return;
    const char *title = coop_menu_title(id);
    if (!title) title = r->title;
    const char *desc = coop_menu_desc(id);
    if (!desc) desc = r->desc;
    ImGui::PushID(id);
    if (id == R_NAME) {
        if (opt_text(title, g_settings.coop_name, COOP_NAME_LEN, "(not set)", desc)) {
            settings_save();
            if (coop_net_on()) coop_net_set_name(g_settings.coop_name);
            g_error[0] = 0;
        }
        ImGui::PopID();
        return;
    }
    if (split_name_row(id)) {  // (#172)
        if (opt_text(title, g_settings.split_name[split_row_slot(id) - 1], COOP_NAME_LEN, "(automatic)", desc)) settings_save();
        ImGui::PopID();
        return;
    }
    if (id == R_HOST) {
        if (g_settings.coop_mode != COOP_MODE_JOIN) opt_disable_next();
        if (opt_text(title, g_settings.coop_host, 24, "(not set)", desc)) {
            if (char *colon = strchr(g_settings.coop_host, ':')) *colon = 0;
            settings_save();
            g_error[0] = 0;
        }
        ImGui::PopID();
        return;
    }
    if (id == R_PORT) {
        static char port_buf[16];
        if (!opt_text_editing(title)) snprintf(port_buf, sizeof port_buf, "%d", port());
        if (opt_text(title, port_buf, 6, "47000", desc)) {
            char *end = nullptr;
            long p = strtol(port_buf, &end, 10);
            if (!port_buf[0] || (end && *end) || p < 1 || p > 65535) {
                snprintf(g_error, sizeof g_error, tr("\"%s\" is not a port (a number from 1 to 65535)."), port_buf);
            } else {
                g_settings.coop_port = (int)p;
                settings_save();
                g_error[0] = 0;
            }
        }
        ImGui::PopID();
        return;
    }
    if (id == R_CODE) {
        if (opt_text(title, g_settings.coop_code, 24, "(none)", desc)) {
            settings_save();
            g_error[0] = 0;
        }
        ImGui::PopID();
        return;
    }
    if (id == R_NEW_SAVE) {
        static char new_save_buf[SP_NAME_MAX + 1];
        if (opt_text(title, new_save_buf, sizeof new_save_buf, "Type a name", desc)) {
            SpCode code = sp_validate_name(new_save_buf);
            if (code == SP_OK) code = sp_create(NULL, new_save_buf);
            if (code != SP_OK) {
                save_failure(id, code);
            } else {
                snprintf(g_new_save, sizeof g_new_save, "%s", new_save_buf);
                new_save_buf[0] = 0;
                need_setup = true;
            }
        }
        ImGui::PopID();
        return;
    }
    if (r->kind == COOP_ROW_TOGGLE) {
        bool v = coop_menu_get(id) != 0;
        if (coop_menu_off(id, 0)) opt_disable_next();
        if (opt_toggle(title, &v, false, desc)) {
            coop_menu_set(id, v ? 1 : 0);
            settings_save();
        }
    } else if (r->kind == COOP_ROW_CHOICE) {
        int n = coop_menu_count(id);
        if (n > 64) n = 64;
        if (n > 0) {
            std::string storage[64];
            const char *cnames[64];
            bool avail[64];
            bool any_off = false, any_on = false;
            for (int i = 0; i < n; i++) {
                const char *lbl = coop_menu_label(id, i);
                storage[i] = lbl ? lbl : "";
                cnames[i] = storage[i].c_str();
                avail[i] = !coop_menu_off(id, i);
                any_off |= !avail[i];
                any_on |= avail[i];
            }
            int cur = coop_menu_get(id);
            if (cur < 0 || cur >= n) cur = 0;
            bool changed = false;
            if (!any_on || n <= 1) {
                opt_disable_next();
                opt_choice_item(title, &cur, cnames, n, 0, desc, true, false);
            } else if (any_off) {
                static int shown[R_COUNT];
                static bool shown_init = false;
                if (!shown_init) {
                    for (int i = 0; i < R_COUNT; i++) shown[i] = -1;
                    shown_init = true;
                }
                changed = opt_choice_avail(title, &cur, &shown[id], cnames, avail, n, 0, desc, true);
            } else {
                changed = opt_choice_item(title, &cur, cnames, n, 0, desc, true, false);
            }
            if (changed) {
                coop_menu_set(id, cur);
                settings_save();
            }
        }
    } else {  // COOP_ROW_BUTTON
        const char *val = coop_menu_label(id, -1);
        if (coop_menu_off(id, 0)) opt_disable_next();
        bool pressed = (val && val[0]) ? opt_action(title, val, desc, false) : opt_button(title, desc);
        if (pressed) {
            int res = coop_menu_press(id);
            if (res == COOP_PRESS_REOPEN) need_setup = true;
        }
    }
    ImGui::PopID();
}

// ---- (COOPTABS, user 2026-12-05) The Co-op page's tabs: one section at a time. ZL / ZR (keyboard Z / C) or a click
// switch them; L / R still go through the menu's pages. The tab is kept while the game runs.
enum { CT_PLAY, CT_SPLIT, CT_PLAYER, CT_RULES, CT_MARKS, CT_VOICE, CT_COUNT };  // (the user's order)
static const char *const k_coop_tabs[CT_COUNT] = {"Play", "Split screen", "Player", "Rules", "Markers", "Voice"};
static int g_coop_tab;
static bool g_hud_more;  // (Player tab: the HUD's parts shown)
static bool coop_tab_on(int t) { return t >= 0 && t < CT_COUNT && (t != CT_SPLIT || split_menu_available()); }
// Draws the tab bar at the top of the page; true when ZL / ZR (or Z / C) changed the tab this frame.
static bool coop_tabs_bar(float scale) {
    bool by_pad = false;
    if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) && !ui_text_busy()) {
        int step = ImGui::IsKeyPressed(ImGuiKey_GamepadR2, false) || ImGui::IsKeyPressed(ImGuiKey_C, false)   ? 1
                 : ImGui::IsKeyPressed(ImGuiKey_GamepadL2, false) || ImGui::IsKeyPressed(ImGuiKey_Z, false) ? -1
                                                                                                             : 0;
        if (step) {
            int t = g_coop_tab;
            for (int k = 0; k < CT_COUNT; k++) {
                t = (t + step + CT_COUNT) % CT_COUNT;
                if (coop_tab_on(t)) break;
            }
            if (t != g_coop_tab) g_coop_tab = t, by_pad = true;
        }
    }
    if (!coop_tab_on(g_coop_tab)) g_coop_tab = CT_PLAY;
    float u = scale * 2;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    float avail = ImGui::GetContentRegionAvail().x, h = ImGui::GetFontSize() * 2.1f, x = p0.x, y = p0.y;
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);  // (the controller uses ZL / ZR; Up / Down stay in the rows)
    for (int t = 0; t < CT_COUNT; t++) {
        if (!coop_tab_on(t)) continue;
        const char *label = tr(k_coop_tabs[t]);
        ImVec2 ts = ImGui::CalcTextSize(label);
        float w = ts.x + 26 * u;
        if (x > p0.x && x + w > p0.x + avail) x = p0.x, y += h + 4 * u;  // (a narrow window: a second line)
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        ImGui::PushID(t);
        bool click = ImGui::InvisibleButton("##tab", ImVec2(w, h));
        bool hot = ImGui::IsItemHovered();
        ImGui::PopID();
        if (click) g_coop_tab = t;
        bool sel = t == g_coop_tab;
        if (sel || hot) dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), sel ? UI_RAISED : UI_HOVER, 6 * u);
        dl->AddText(ImVec2(x + 13 * u, y + (h - ts.y) * 0.5f), sel ? UI_TEXT : UI_TEXT_DIM, label);
        if (sel) dl->AddRectFilled(ImVec2(x + 9 * u, y + h - 3 * u), ImVec2(x + w - 9 * u, y + h - 1 * u), UI_ACCENT_LIGHT, u);
        x += w + 4 * u;
    }
    ImGui::PopItemFlag();
    ImGui::SetCursorScreenPos(ImVec2(p0.x, y + h));
    ImGui::Dummy(ImVec2(1, 8 * u));
    return by_pad;
}

extern "C" void coop_menu_draw(float scale, bool in_game) {
    static bool was_lobby = false;
    static bool did_setup = false;
    static std::chrono::steady_clock::time_point last_audio_scan;
    bool lobby = in_game && coop_menu_lobby();
    bool need_setup = !did_setup || (was_lobby != lobby);
    if (was_lobby != lobby) g_coop_tab = CT_PLAY;  // (ROOM: into a room or out of it: ready / why we are back are there)
    was_lobby = lobby;
    if (lobby) {
        if (need_setup) {
            lobby_update();
            g_ndishes = coop_dish_list(g_dishes);
            g_dish = 0;
            g_next_redraw = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            did_setup = true;
            need_setup = false;
        } else if (coop_menu_tick()) {
            g_ndishes = coop_dish_list(g_dishes);
            if (g_dish >= g_ndishes) g_dish = 0;
        }
    } else if (need_setup) {
        if (in_game) coop_menu_setup(64);
        did_setup = true;
        need_setup = false;
    }
    auto now = std::chrono::steady_clock::now();
    if (now - last_audio_scan >= std::chrono::seconds(2)) {
        devices_update();
        last_audio_scan = now;
    }

    // (COOPTABS, 2026-12-05) One tab at a time instead of every section
    // in one scroll; rows that do not apply now are hidden instead of greyed.
    if (coop_tabs_bar(scale)) opt_focus_first(true);  // (switched with ZL / ZR: the cursor goes to the tab's first row)
    char page_id[16];
    snprintf(page_id, sizeof page_id, "##coop%d", g_coop_tab);
    opt_begin(page_id, scale);
    auto row2 = [&](int setup_id, int lobby_id) { draw_coop_row(lobby ? lobby_id : setup_id, need_setup); };
    switch (g_coop_tab) {
    case CT_PLAY:
        if (lobby) {
            opt_section("Co-op");
            if (coop_menu_shown(R_READY)) draw_coop_row(R_READY, need_setup);
            draw_coop_row(R_STATUS, need_setup);
            {
                CoopUpnpStatus st;
                coop_upnp_status(&st);
                if (coop_net_is_host() && !coop_net_split_room() && st.state != COOP_UPNP_IDLE)
                    draw_coop_row(R_ROUTER, need_setup);
            }
            {
                char lan[48];
                if (coop_net_is_host() && !coop_net_split_room() && coop_lan_address(lan, sizeof lan))
                    draw_coop_row(R_LAN, need_setup);
            }
            if (copycode_on() && !coop_net_split_room() && *coop_net_room_code())
                draw_coop_row(R_CODE_L, need_setup);
            for (int i = 0; i < g_nlobby && i < COOP_MAX_PLAYERS; i++)
                draw_coop_row(R_PLAYER0 + i, need_setup);
            draw_coop_row(R_REFRESH, need_setup);
            draw_coop_row(R_LEAVE, need_setup);
            if (coop_dish_enabled() && g_ndishes > 0) {
                opt_section("Give a dish");
                draw_coop_row(R_DISH_PICK, need_setup);
                draw_coop_row(R_DISH_GIVE, need_setup);
            }
            if (coop_tpbuddy_enabled()) {
                opt_section("Teleport to partner");
                draw_coop_row(R_TP_GO, need_setup);
            }
        } else {
            opt_section(coop_room_notice()[0] ? coop_room_notice() : "Co-op");  // (ROOM: why we are back here)
            if (in_game) {
                if (opt_toggle("Zelda-style Co-op menu", &g_settings.coop_lobby_ui, false,
                               "Open the Zelda-style Co-op screen (with multiplayer rooms and live previews) from the title and pause menus. F1 Co-op always stays available."))
                    settings_save();
                if (opt_button("Open Zelda-style Co-op screen",
                               "Switch to the full-screen Zelda-style Co-op lobby with room saves and live previews."))
                    menu_open_coop_lobby();
            }
            if (in_game && !rooms_on() && saves_on() && !g_saves.empty()) {
                draw_coop_row(R_SAVE, need_setup);
                draw_coop_row(R_USE_SAVE, need_setup);
                draw_coop_row(R_NEW_SAVE, need_setup);
            }
            draw_coop_row(R_MODE, need_setup);
            if (in_game && coop_menu_shown(R_ROOM_SAVE)) draw_coop_row(R_ROOM_SAVE, need_setup);
            draw_coop_row(R_NAME, need_setup);
            if (in_game) draw_coop_row(R_START, need_setup);
            if (g_settings.coop_mode != COOP_MODE_SOLO) {  // (Solo: nothing online to set)
                bool join = g_settings.coop_mode == COOP_MODE_JOIN;
                opt_section("Online");
                if (coop_menu_shown(R_CONN)) draw_coop_row(R_CONN, need_setup);
                if (steam_mode()) {
                    if (join && coop_menu_shown(R_STEAM_HOST)) draw_coop_row(R_STEAM_HOST, need_setup);
                } else {
                    if (join) draw_coop_row(R_HOST, need_setup);
                    draw_coop_row(R_PORT, need_setup);
                    if (!join) draw_coop_row(R_UPNP, need_setup);
                }
                draw_coop_row(R_CODE, need_setup);
            }
        }
        break;
    case CT_PLAYER:
        opt_section("Your player");
        row2(R_TINT, R_TINT_L);
        row2(R_LOOK, R_LOOK_L);
        if (lookapply_on()) row2(R_LOOK_APPLY, R_LOOK_APPLY_L);
        row2(R_TPBUDDY, R_TPBUDDY_L);
        opt_section("HUD");
        draw_coop_row(R_HUD_SIZE, need_setup);
        if (opt_toggle("D-pad & abilities above minimap", &g_settings.hud_dpad_corner, false,
                       "Moves the D-pad guide and Champion abilities above the minimap to leave room under the hearts for the Party panel."))
            settings_save();
        if (opt_action("HUD details", g_hud_more ? tr("Hide") : tr("Show"),
                       "The size of each part of the HUD on its own: hearts, stamina, minimap, D-pad, sensors, button prompts."))
            g_hud_more = !g_hud_more;
        if (g_hud_more) {
            opt_indent(1);
            for (int h = R_HUD_HEARTS; h <= R_HUD_PROMPTS; h++) draw_coop_row(h, need_setup);
            opt_indent(-1);
        }
        break;
    case CT_MARKS:
        opt_section("Partner markers");
        row2(R_NAMES, R_NAMES_L);
        if (g_settings.coop_names) {
            opt_indent(1);
            row2(R_NAME_SIZE, R_NAME_SIZE_L);
            opt_indent(-1);
        }
        row2(R_PARTY, R_PARTY_L);
        row2(R_PARTNER_ARROW, R_PARTNER_ARROW_L);
        if (g_settings.coop_partner_arrow) {
            opt_indent(1);
            row2(R_ARROW_SIZE, R_ARROW_SIZE_L);
            row2(R_ARROW_OUTLINE, R_ARROW_OUTLINE_L);
            row2(R_ARROW_DIST, R_ARROW_DIST_L);
            row2(R_ARROW_HEAD, R_ARROW_HEAD_L);
            opt_indent(-1);
        }
        row2(R_OUTLINE, R_OUTLINE_L);
        if (g_settings.coop_outline) {
            opt_indent(1);
            row2(R_OUTLINE_W, R_OUTLINE_W_L);
            opt_indent(-1);
        }
        row2(R_REVIVE_HUD, R_REVIVE_HUD_L);
        row2(R_MARKS, R_MARKS_L);
        break;
    case CT_RULES:
        opt_section("Game rules");
        row2(R_EHP, R_EHP_L);
        row2(R_REVIVE, R_REVIVE_L);
        row2(R_RESPAWN, R_RESPAWN_L);
        row2(R_REST, R_REST_L);
        row2(R_SHARE_PROG, R_SHARE_PROG_L);
        row2(R_SHARE_UPGRADES, R_SHARE_UPGRADES_L);
        row2(R_SHARE_INV, R_SHARE_INV_L);
        row2(R_SHARE_RUPEES, R_SHARE_RUPEES_L);
        row2(R_SHARE_BUFFS, R_SHARE_BUFFS_L);
        row2(R_STORY, R_STORY_L);
        row2(R_LIVEWORLD, R_LIVEWORLD_L);
        row2(R_LWHITS, R_LWHITS_L);
        row2(R_HOSTSAVE, R_HOSTSAVE_L);
        row2(R_EXTRA, R_EXTRA_L);
        row2(R_PVP, R_PVP_L);
        break;
    case CT_VOICE:
        opt_section("Voice chat");
        draw_coop_row(R_VOICE, need_setup);
        if (g_settings.coop_voice) {  // (off: nothing else to set)
            draw_coop_row(R_VOICE_MODE, need_setup);
            draw_coop_row(R_VOICE_RANGE, need_setup);
            draw_coop_row(R_VOICE_VOL, need_setup);
            draw_coop_row(R_VOICE_AGC, need_setup);
            draw_coop_row(R_VOICE_MIC, need_setup);
        }
        break;
    case CT_SPLIT:
        opt_section("Split screen");
        if (lobby) {
            draw_coop_row(R_SPLIT_LAYOUT_L, need_setup);
            draw_coop_row(R_SPLIT_WINDOWS_L, need_setup);
            draw_coop_row(R_SPLIT_PAD1_L, need_setup);
            draw_coop_row(R_SPLIT_PAD_L, need_setup);
            draw_coop_row(R_SPLIT_JOIN_L, need_setup);
            draw_coop_row(R_SPLIT_SHARE_L, need_setup);
            draw_coop_row(R_SPLIT_L, need_setup);
            if (coop_split_max() >= 2) {
                draw_coop_row(R_SPLIT_DROP_L, need_setup);
                draw_coop_row(R_SPLIT_MAP_L, need_setup);
            }
        } else {
            draw_coop_row(R_SPLIT_LAYOUT, need_setup);
            draw_coop_row(R_SPLIT_WINDOWS, need_setup);
            draw_coop_row(R_SPLIT_PAD1, need_setup);
            draw_coop_row(R_SPLIT_PAD, need_setup);
            draw_coop_row(R_SPLIT_JOIN, need_setup);
            draw_coop_row(R_SPLIT_SHARE, need_setup);
            if (in_game) draw_coop_row(R_SPLIT, need_setup);
            if (coop_split_max() >= 2) {
                if (in_game) draw_coop_row(R_SPLIT_DROP, need_setup);
                draw_coop_row(R_SPLIT_MAP, need_setup);
            }
        }
        for (int slot = 1; slot <= SPLIT_SLOTS && slot <= coop_split_max(); slot++) {  // (#172, #173) each added player
            char head[64];
            snprintf(head, sizeof head, tr("Player %d"), slot + 1);
            opt_section(head);
            draw_coop_row(R_SPLIT_NAME2 + slot - 1, need_setup);
            if (!split_audio_allowed()) continue;
            draw_coop_row(slot > 1 ? R_SPLIT_AUDIO3 + slot - 2 : lobby ? R_SPLIT_AUDIO_L : R_SPLIT_AUDIO, need_setup);
            draw_coop_row(slot > 1 ? R_SPLIT_DEVICE3 + slot - 2 : lobby ? R_SPLIT_DEVICE_L : R_SPLIT_DEVICE, need_setup);
            draw_coop_row(R_SPLIT_MUSIC2 + slot - 1, need_setup);
        }
        break;
    }
    if (need_setup) did_setup = false;
    opt_end();
}

extern "C" int coop_menu_dev_press(const char *which) {
    if (!which) return COOP_PRESS_NONE;
    if (!strcmp(which, "status")) return coop_menu_press(R_STATUS);
    if (!strcmp(which, "code")) return coop_menu_press(R_CODE_L);
    if (!strncmp(which, "tab=", 4)) {  // (COOPTABS test) show tab <n>; "hud" shows / hides the HUD's parts
        g_coop_tab = atoi(which + 4);
        return COOP_PRESS_REDRAW;
    }
    if (!strcmp(which, "hud")) return g_hud_more = !g_hud_more, COOP_PRESS_REDRAW;
    if (!strncmp(which, "look=", 5)) {  // (LOOKAPPLY test) pick "Your look" <n>, as the choice row does
        coop_menu_set(R_LOOK_L, atoi(which + 5));
        return COOP_PRESS_REDRAW;
    }
    if (!strcmp(which, "lookapply")) return coop_menu_press(coop_menu_lobby() ? R_LOOK_APPLY_L : R_LOOK_APPLY);
    // (2026-12-02, REJOIN test, GitHub #22) "leave": Leave co-op pressed twice (arm + confirm), as a player does;
    // "join=<address>:<port>": Mode Join with that host, then Start (as the setup page does)
    if (!strcmp(which, "leave")) {
        int r = coop_menu_press(R_LEAVE);
        return r == COOP_PRESS_REDRAW && leave_armed() ? coop_menu_press(R_LEAVE) : r;
    }
    if (!strncmp(which, "join=", 5)) {
        char h[64];
        snprintf(h, sizeof h, "%s", which + 5);
        char *colon = strrchr(h, ':');
        if (!colon) return COOP_PRESS_NONE;
        *colon = 0;
        g_settings.coop_mode = COOP_MODE_JOIN;
        g_settings.coop_port = atoi(colon + 1);
        snprintf(g_settings.coop_host, sizeof g_settings.coop_host, "%s", h);
        return coop_menu_press(R_START);
    }
    if (!strcmp(which, "ready")) return coop_menu_press(R_READY);  // (ROOM test)
    if (!strncmp(which, "roomsave=", 9)) {
        coop_menu_setup(64);
        const char *w = which + 9;
        coop_menu_set(R_ROOM_SAVE, !strcmp(w, "copy") ? g_nroom_saves : !strcmp(w, "empty") ? g_nroom_saves + 1 : atoi(w));
        return COOP_PRESS_REDRAW;
    }
    // (#172, #173 test) "splitset=<player 2-4>,<a sound | d device | m music>,<choice>": as the choice row does
    if (!strncmp(which, "splitset=", 9)) {
        int p = 0, v = 0;
        char what = 0;
        if (sscanf(which + 9, "%d,%c,%d", &p, &what, &v) != 3 || !split_slot_ok(p - 1)) return COOP_PRESS_NONE;
        int id = what == 'm' ? R_SPLIT_MUSIC2 + p - 2 : what == 'a' ? (p == 2 ? R_SPLIT_AUDIO : R_SPLIT_AUDIO3 + p - 3)
                                                      : p == 2 ? R_SPLIT_DEVICE : R_SPLIT_DEVICE3 + p - 3;
        devices_update();
        coop_menu_set(id, v);
        return COOP_PRESS_REDRAW;
    }
    // (LEAVEKEEP test) "host=<port>": Mode Host on that port, then Start
    if (!strncmp(which, "host=", 5)) {
        g_settings.coop_mode = COOP_MODE_HOST;
        g_settings.coop_port = atoi(which + 5);
        return coop_menu_press(R_START);
    }
    return COOP_PRESS_NONE;
}

// (LOBBYUI, user 2026-12-21) the multiplayer lobby screen (coop_lobby.mm) uses these rows by name
extern "C" bool coop_menu_steam(void) { return steam_mode(); }

extern "C" int coop_menu_room_saves(char (**names)[40]) {
    *names = g_room_saves;
    return g_nroom_saves;
}
extern "C" void coop_menu_room_pick(int what, const char *name) {
    g_room_slot[0] = 0;
    if (what == COOP_PICK_SAVE) {
        g_room_new = -1, g_room_kept = true;
        for (int i = 0; i < g_nroom_saves; i++)
            if (!strcmp(g_room_saves[i], name)) g_room_save = i;
        return;
    }
    g_room_new = what;
    g_room_save = g_nroom_saves + (what == COOP_PICK_EMPTY);
    if (what == COOP_PICK_COPY) snprintf(g_room_slot, sizeof g_room_slot, "%s", name ? name : "");
}
extern "C" int coop_menu_room_picked(const char **name) {
    *name = g_room_new == COOP_PICK_COPY ? g_room_slot : g_room_new < 0 && g_room_save < g_nroom_saves ? g_room_saves[g_room_save] : "";
    return g_room_new >= 0 ? g_room_new : g_nroom_saves ? COOP_PICK_SAVE : -1;
}
extern "C" int coop_menu_room_row(void) { return R_ROOM_SAVE; }

extern "C" void coop_menu_refresh(bool now) {
    static std::chrono::steady_clock::time_point scan;
    auto t = std::chrono::steady_clock::now();
    if (coop_menu_lobby() && (coop_menu_tick() || now)) {
        if (now) lobby_update(), g_dish = 0;
        g_ndishes = coop_dish_list(g_dishes);
        if (g_dish >= g_ndishes) g_dish = 0;
    }
    if (now || t - scan >= std::chrono::seconds(2)) devices_update(), scan = t;
}

extern "C" int coop_menu_preview(int id, int *elem) {
    *elem = 0;
    if (id == R_TINT || id == R_TINT_L || look_row(id) || id == R_LOOK_APPLY || id == R_LOOK_APPLY_L) return COOP_PV_LINK;
    if (id == R_NAME || id == R_NAMES || id == R_NAMES_L || name_size_row(id)) return COOP_PV_NAME;
    if (id == R_PARTY || id == R_PARTY_L) return COOP_PV_PARTY;
    if (arrow_head_row(id)) *elem = 1;  // (the one over a partner in sight)
    if (partner_arrow_row(id) || arrow_size_row(id) || arrow_outline_row(id) || arrow_dist_row(id) || arrow_head_row(id)) return COOP_PV_ARROW;
    if (!hud_field(id)) return COOP_PV_NONE;
    *elem = id == R_HUD_HEARTS ? 1 : id == R_HUD_STAMINA ? 2 : id == R_HUD_MINIMAP ? 3 : id == R_HUD_DPAD ? 4 : id == R_HUD_SENSORS ? 5 : id == R_HUD_PROMPTS ? 6 : 0;
    return COOP_PV_HUD;
}

extern "C" int coop_menu_tab_rows(int tab, CoopTabRow *out, int max) {
    int n = 0;
    bool lobby = coop_menu_lobby();
    auto add = [&](int id, int indent = 0) { if (n < max) out[n++] = {id, indent}; };
    auto row2 = [&](int setup_id, int lobby_id, int indent = 0) { add(lobby ? lobby_id : setup_id, indent); };
    switch (tab) {
    case COOP_TAB_ROOM:
        if (!lobby) {
            if (rooms_on()) add(R_ROOM_SAVE);
            add(R_NAME);
            add(R_CODE);
        } else {
            for (int id : {R_CODE_L, R_ROUTER, R_LAN}) if (coop_menu_shown(id)) add(id);
            if (coop_menu_shown(R_TP_GO) && (!coop_room_active() || coop_room_open())) add(R_TP_GO);
        }
        break;
    case COOP_TAB_NET:
        if (lobby) break;
        if (coop_menu_shown(R_CONN)) add(R_CONN);
        if (steam_mode()) { add(R_STEAM_HOST); break; }
        add(R_PORT);
        add(R_UPNP);
        break;
    case COOP_TAB_PLAYER:
        row2(R_TINT, R_TINT_L);
        row2(R_LOOK, R_LOOK_L);
        if (lookapply_on() && look_pending()) row2(R_LOOK_APPLY, R_LOOK_APPLY_L, 1);
        row2(R_TPBUDDY, R_TPBUDDY_L);
        for (int h = R_HUD_SIZE; h <= R_HUD_PROMPTS; h++) add(h, h != R_HUD_SIZE);
        break;
    case COOP_TAB_MARKS:
        row2(R_NAMES, R_NAMES_L);
        if (g_settings.coop_names) row2(R_NAME_SIZE, R_NAME_SIZE_L, 1);
        row2(R_PARTY, R_PARTY_L);
        row2(R_PARTNER_ARROW, R_PARTNER_ARROW_L);
        if (g_settings.coop_partner_arrow) {
            row2(R_ARROW_SIZE, R_ARROW_SIZE_L, 1);
            row2(R_ARROW_OUTLINE, R_ARROW_OUTLINE_L, 1);
            row2(R_ARROW_DIST, R_ARROW_DIST_L, 1);
            row2(R_ARROW_HEAD, R_ARROW_HEAD_L, 1);
        }
        row2(R_OUTLINE, R_OUTLINE_L);
        if (g_settings.coop_outline) row2(R_OUTLINE_W, R_OUTLINE_W_L, 1);
        row2(R_REVIVE_HUD, R_REVIVE_HUD_L);
        row2(R_MARKS, R_MARKS_L);
        break;
    case COOP_TAB_RULES:
        row2(R_EHP, R_EHP_L);
        row2(R_EXTRA, R_EXTRA_L);
        row2(R_PVP, R_PVP_L);
        row2(R_REVIVE, R_REVIVE_L);
        row2(R_RESPAWN, R_RESPAWN_L);
        row2(R_REST, R_REST_L);
        row2(R_SHARE_PROG, R_SHARE_PROG_L);
        row2(R_SHARE_UPGRADES, R_SHARE_UPGRADES_L, 1);
        row2(R_SHARE_INV, R_SHARE_INV_L);
        row2(R_SHARE_RUPEES, R_SHARE_RUPEES_L, 1);
        row2(R_SHARE_BUFFS, R_SHARE_BUFFS_L, 1);
        row2(R_STORY, R_STORY_L);
        row2(R_LIVEWORLD, R_LIVEWORLD_L);
        row2(R_LWHITS, R_LWHITS_L, 1);
        row2(R_HOSTSAVE, R_HOSTSAVE_L);
        break;
    case COOP_TAB_VOICE:
        add(R_VOICE);
        if (g_settings.coop_voice)
            for (int id : {R_VOICE_MODE, R_VOICE_RANGE, R_VOICE_VOL, R_VOICE_AGC, R_VOICE_MIC}) add(id, 1);
        break;
    case COOP_TAB_SPLIT:
        if (!split_menu_available()) break;
        row2(R_SPLIT, R_SPLIT_L);
        if (coop_split_max() >= 2 && coop_split_count()) row2(R_SPLIT_DROP, R_SPLIT_DROP_L);
        row2(R_SPLIT_LAYOUT, R_SPLIT_LAYOUT_L);
        row2(R_SPLIT_WINDOWS, R_SPLIT_WINDOWS_L);
        row2(R_SPLIT_PAD1, R_SPLIT_PAD1_L);
        row2(R_SPLIT_PAD, R_SPLIT_PAD_L);
        if (split_audio_allowed()) row2(R_SPLIT_AUDIO, R_SPLIT_AUDIO_L), row2(R_SPLIT_DEVICE, R_SPLIT_DEVICE_L, 1);
        if (coop_split_max() >= 2) row2(R_SPLIT_MAP, R_SPLIT_MAP_L);
        row2(R_SPLIT_SHARE, R_SPLIT_SHARE_L);
        break;
    case COOP_TAB_DISH:
        if (lobby && coop_dish_enabled() && g_ndishes > 0) add(R_DISH_PICK), add(R_DISH_GIVE);
        break;
    }
    return n;
}

extern "C" int coop_menu_text(int id, char *out, int cap) {
    switch (id) {
    case R_NAME: snprintf(out, cap, "%s", g_settings.coop_name); return COOP_NAME_LEN - 1;
    case R_CODE: snprintf(out, cap, "%s", g_settings.coop_code); return 23;
    case R_PORT: snprintf(out, cap, "%d", port()); return 5;
    }
    return 0;
}
extern "C" bool coop_menu_text_set(int id, const char *t) {
    if (id == R_NAME) {
        if (!*t) return false;
        snprintf(g_settings.coop_name, sizeof g_settings.coop_name, "%s", t);
        if (coop_net_on()) coop_net_set_name(g_settings.coop_name);
    } else if (id == R_CODE) {
        snprintf(g_settings.coop_code, sizeof g_settings.coop_code, "%s", t);
    } else if (id == R_PORT) {
        char *end = nullptr;
        long p = strtol(t, &end, 10);
        if (!*t || (end && *end) || p < 1 || p > 65535) {
            snprintf(g_error, sizeof g_error, tr("\"%s\" is not a port (a number from 1 to 65535)."), t);
            return false;
        }
        g_settings.coop_port = (int)p;
    } else {
        return false;
    }
    g_error[0] = 0;
    settings_save();
    return true;
}

extern "C" int coop_menu_row_id(const char *key) {
    static const struct { const char *k; int id; } m[] = {{"start", R_START}, {"ready", R_READY}, {"leave", R_LEAVE},
                                                          {"status", R_STATUS}, {"roomsave", R_ROOM_SAVE}, {"mode", R_MODE}};
    for (const auto &e : m)
        if (key && !strcmp(key, e.k)) return e.id;
    return -1;
}
extern "C" const char *coop_menu_error_text(void) {
    char host[104], c = 0;
    if (sscanf(g_error, "\"%100[^\"]\" is not an addres%c", host, &c) == 2 && c == 's') {  // (coop_net.c, English)
        char t[200];
        snprintf(t, sizeof t, tr("\"%s\" is not an address"), host);
        return (buf() = t).c_str();
    }
    int p = 0;
    if (sscanf(g_error, "UDP port %d is in us%c", &p, &c) == 2 && c == 'e') {
        char t[160];
        snprintf(t, sizeof t, tr("UDP port %d is in use"), p);
        return (buf() = t).c_str();
    }
    return tr(g_error);
}
