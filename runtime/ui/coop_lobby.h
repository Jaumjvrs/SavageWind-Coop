// (LOBBYUI, user 2026-12-21) The co-op lobby as a screen of its own in the game's look ("Salon multijoueur"): the
// title menu's Co-op button and the room's lobby open it instead of the settings window's Co-op page. Pictures and
// letters are the game's own (Title.pack / Bootup.pack layouts, Font_EU), read from the player's files when shown.
#pragma once
#include <stdint.h>
#include "imgui.h"

extern "C" {

void coop_lobby_fonts(ImFontAtlas *atlas);  // (menu.mm, with the other game fonts: before the atlas is built)
ImFont *coop_lobby_font(void);              // the game's letters (NULL: not there)
void coop_lobby_opened(void);               // the screen comes up
// Draws the screen (the menu open in its lobby mode). kbd: the on-screen keyboard is up (no input here).
// 0: stays, 1: close the menu
int coop_lobby_draw(float w, float h, bool kbd);
uint64_t coop_heart_picture(void);         // the game's heart, white (an ImTextureID; 0: not there)
int coop_lobby_cursor(void);                // (test)
bool coop_lobby_scancode(int scancode);     // (any thread) a key pressed while it is up; true: it is one of the screen's
}
