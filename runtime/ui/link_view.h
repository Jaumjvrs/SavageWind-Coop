// (LOBBYUI, user 2026-12-22) The player's Link for the co-op screen, as the inventory shows him: his body, hair and
// clothes from the player's own game files (Pack/TitleBG.pack, Model/Armor_*.sbfres), in the pause menu's pose
// (Player_PauseMenuWait: Nml_Wait), drawn by the CPU into a picture with a clear background. The game itself has no
// Link at its title screen, so it can't draw him there.
#pragma once
#include <stdint.h>
#include <vector>

struct LinkOutfit {
    char armor[3][40];  // head, upper, lower as the save has them (Armor_001_Head...); "" none
    int dye[3];         // the game's own dye, 0-15 (0: as made)
    float tint[4];      // colour over clothes the game can't dye, and how much of it (a 0: none)
    int look;           // the co-op look (0: Link), its files first
};
struct LinkCamera {
    float yaw;          // radians; 0 facing the viewer
    float y, height;    // metres: the middle of the picture, and what its height covers
};

// Draws on a thread of its own: the newest order wins, and an order as the one before changes nothing.
void link_view_want(const LinkOutfit &o, const LinkCamera &c, int w, int h, double seconds);
// The newest picture, once (RGBA, straight alpha). false: none since the last call
bool link_view_take(std::vector<uint8_t> *rgba, int *w, int *h);
bool link_view_failed(void);  // no model: the game's files aren't as expected
// Where the top of his head is in the last picture: 0-1 across and down
void link_view_head(float *x, float *y);
void link_view_rest(void);    // the screen is gone: its memory goes too
