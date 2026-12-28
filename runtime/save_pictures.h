// (LOBBYUI, user 2026-12-22) Large pictures of the saves. The game's own (caption.jpg) are 256x144, too coarse for the
// co-op screen: the renderer makes that target 1920x1080 (vulkan/textures.c RS_PIC), hands the large one here as the game
// reads the small one back, and once the game writes caption.jpg the large one is kept beside the saves, in
// <data root>/save-pictures/<hash of caption.jpg>.jpg. Named by the small one's content, a copied, moved or restored save
// still finds its picture, and nothing is added to the save itself.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SAVE_PIC_W 1920
#define SAVE_PIC_H 1080
bool save_pictures_on(void);                                       // SAVAGEWIND_SAVE_PICTURES=0: off
void save_picture_taken(const uint8_t *rgba);                      // SAVE_PIC_W x SAVE_PIC_H, rows from the top (render thread)
void save_picture_wrote(const char *caption_path);                 // the game wrote this caption.jpg (any thread)
bool save_picture_find(const char *caption_path, char *out, size_t cap);  // the large picture of this caption.jpg

#ifdef __cplusplus
}
#endif
