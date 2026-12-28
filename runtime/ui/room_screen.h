// (LOBBYUI, user 2026-12-22) The black screen of a multiplayer room, in place of the boot picture and of the game's own
// loading screen: it fades in, says what is going on ("Loading the map...") under the game's loading logo, and fades
// out. Solo play keeps the usual screens. SAVAGEWIND_COOP_ROOM_SCREEN=0: off.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#include "imgui.h"
extern "C" {
void room_screen_draw(ImDrawList *dl, float w, float h);                  // over the game (menu.mm)
void room_screen_logo(const uint8_t *bntx, size_t n);                     // Common.sblarc's pictures are at hand
void room_screen_boot_font(ImFontAtlas *atlas);                           // the boot picture's context is being made
bool room_screen_boot_draw(ImDrawList *dl, float w, float h, ImFont *font);  // false: not ours, the usual picture
#endif

#define ROOM_SCREEN_FADE_MS 450
// (any thread) The game starts again in ROOM_SCREEN_FADE_MS: the black comes, with this line (English; tr() when shown)
void room_screen_restart(const char *line);
bool room_screen_restarting(void);  // ... and until it has: nothing else takes the player's presses
void room_screen_rebooted(void);    // (main thread) the restart is under way: the boot picture goes on with it
bool room_screen_boot(void);        // the boot picture is this screen
void room_screen_boot_closed(void); // the boot picture's context is going
// (game thread) Everyone is ready: covered from the title screen until the world is there. The menus on the way are gone
// through by hle/input.c on its own; the player's presses don't reach them meanwhile (room_screen_starting)
void room_screen_start(void);
void room_screen_wait(void);        // (a guest) ... covered already while the host loads his world
bool room_screen_starting(void);
bool room_screen_pending(void);     // (each frame, presenting thread) there is something of it to draw

#ifdef __cplusplus
}
#endif
