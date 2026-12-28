// Pictures out of the player's own game files, for screens drawn in the game's look (coop_lobby.mm, link_view.mm,
// room_screen.mm). Nothing of the game is shipped.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

std::vector<uint8_t> game_read_file(const char *path);
// The texture called name (its name up to the '^' the layouts add) of a BNTX as RGBA: RGBA8, R8, R8G8, BC1, BC3, BC4,
// BC5; R8 and BC4 (the game's masks, which it colours) are white with the value as alpha, R8G8 and BC5 grey and alpha. Empty: not there, or another format
std::vector<uint8_t> game_bntx_rgba(const uint8_t *d, size_t n, const char *name, int *w, int *h);
// A layout archive's textures (pack: under the romfs; arc: in the pack): the BNTX in *bntx, inside the return value
// (free it; NULL: not there)
uint8_t *game_layout_bntx(const char *pack, const char *arc, const uint8_t **bntx, size_t *bn);
