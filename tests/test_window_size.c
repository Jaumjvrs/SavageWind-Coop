#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "settings.h"
#include "coop_split.h"
#include "window_size.h"

Settings g_settings;
static WinSize handheld;
bool settings_handheld_size(int *w, int *h) { return handheld.w > 0 && (*w = handheld.w, *h = handheld.h, true); }
void settings_fps_for_display(float hz) { (void)hz; }
bool coop_split_apply(SDL_Window *w) { (void)w; return false; }
const char *coop_split_host_half(void) { return NULL; }
uint64_t rt_log_bytes;  // (rt.h's LOG: runtime/dispatch.c)
void rt_log_capped(void) {}

static bool offered(int w, int h) {
    WinSize list[WINSIZE_MAX];
    for (int i = 0, n = winsize_list(list, false); i < n; i++)
        if (list[i].w == w && list[i].h == h) return true;
    return false;
}

int main(void) {
    const char *aspect = winsize_aspect(1600, 900);
    assert(aspect != NULL);
    assert(!strcmp(aspect, "16:9"));

    char name[64];
    winsize_name((WinSize){1600, 900}, NULL, name, sizeof name);
    assert(!strcmp(name, "1600 x 900  (16:9)"));

    WinSize list[WINSIZE_MAX];
    int n = winsize_list(list, false);
    assert(n > 0);

    bool found = false;
    for (int i = 0; i < n; i++) {
        if (list[i].w == 1600 && list[i].h == 900) {
            found = true;
            break;
        }
    }
    assert(found);

    const char *aspect329 = winsize_aspect(5120, 1440);
    assert(aspect329 != NULL);
    assert(!strcmp(aspect329, "32:9"));

    g_settings.window_w = 7680;
    g_settings.window_h = 1440;
    WinSize custom = winsize_effective(false);
    assert(custom.w == 7680 && custom.h == 1440);
    n = winsize_list(list, false);
    bool custom_found = false;
    for (int i = 0; i < n; i++) {
        if (list[i].w == 7680 && list[i].h == 1440) {
            custom_found = true;
            break;
        }
    }
    assert(custom_found);

    // Steam's Gaming Mode on a handheld: bigger sizes than the display Steam gives the game (here 1920x1080) are offered and
    // kept; the automatic size still fits that display
    g_settings.window_w = g_settings.window_h = 0;
    unsetenv("XDG_CURRENT_DESKTOP"), unsetenv("GAMESCOPE_WAYLAND_DISPLAY");
    handheld = (WinSize){2560, 1600};
    assert(!winsize_gaming_mode() && offered(1920, 1080) && !offered(2560, 1440));
    setenv("XDG_CURRENT_DESKTOP", "gamescope", 1);
    assert(winsize_gaming_mode() && offered(1920, 1200) && offered(2560, 1440) && offered(2560, 1600) && !offered(3840, 2160));
    WinSize automatic = winsize_default(false);
    assert(automatic.w == 1680 && automatic.h == 1050);
    g_settings.window_w = 2560, g_settings.window_h = 1440;
    WinSize set = winsize_effective(false);
    assert(set.w == 2560 && set.h == 1440);
    // the split-screen window: that size, or none set the display's; a bigger one picked on a 4K TV, in the same shape
    WinSize split = winsize_gaming_mode_size();
    assert(split.w == 2560 && split.h == 1440);
    g_settings.window_w = 3840, g_settings.window_h = 2160;
    split = winsize_gaming_mode_size();
    assert(split.w == 2560 && split.h == 1440);
    g_settings.window_w = 2560, g_settings.window_h = 1600;
    split = winsize_gaming_mode_size();
    assert(split.w == 2560 && split.h == 1600);
    g_settings.window_w = g_settings.window_h = 0;
    split = winsize_gaming_mode_size();
    assert(split.w == winsize_desktop().w && split.h == winsize_desktop().h);
    // the menus call the handheld's own screen native, not the display Steam gives the game
    winsize_name((WinSize){2560, 1600}, "native", name, sizeof name), assert(!strcmp(name, "2560 x 1600  (16:10, native)"));
    winsize_name((WinSize){1920, 1080}, "native", name, sizeof name), assert(!strcmp(name, "1920 x 1080  (16:9)"));
    handheld = (WinSize){1280, 800};  // (a Steam Deck: the 1920x1080 that Steam gives are a TV's)
    winsize_name((WinSize){1920, 1080}, "native", name, sizeof name), assert(!strcmp(name, "1920 x 1080  (16:9, native)"));
    winsize_name((WinSize){1280, 800}, "native", name, sizeof name), assert(!strcmp(name, "1280 x 800  (16:10)"));
    handheld = (WinSize){0, 0};  // (a desktop PC under gamescope: as before)
    assert(!winsize_gaming_mode());

    // Savage Wind Configuration's window (#1933): the player's size and maximized state are kept, the game's own
    // window size is left alone, and a size bigger than the display is cut to it
    int w, h, mw, mh;
    winsize_config_size(0, &w, &h, &mw, &mh);
    assert(w == 1280 && h == 800 && mw == 960 && mh == 600);
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    assert(SDL_Init(SDL_INIT_VIDEO));
    g_settings.window_w = 1280, g_settings.window_h = 720;
    winsize_refresh(NULL);
    SDL_Window *win = SDL_CreateWindow("test", 640, 480, SDL_WINDOW_RESIZABLE);
    assert(win);
    winsize_config_mode(true);
    winsize_apply(win);
    assert(!winsize_config_note(win, true));  // (not touched: nothing to keep)
    assert(!g_settings.config_w && !g_settings.config_max);
    SDL_SetWindowSize(win, 1000, 700);
    SDL_SyncWindow(win);
    assert(!winsize_config_note(win, false));  // (still moving)
    assert(winsize_config_note(win, true));
    assert(g_settings.config_w == 1000 && g_settings.config_h == 700);
    assert(!winsize_config_note(win, true));
    winsize_config_mode(false);
    winsize_apply(win);  // Play
    SDL_GetWindowSize(win, &w, &h);
    WinSize game = winsize_effective(false);
    assert(w == game.w && h == game.h && g_settings.window_w == 1280 && g_settings.window_h == 720);
    assert(!winsize_config_note(win, true));
    winsize_config_mode(true);
    winsize_apply(win);  // back from the game
    SDL_GetWindowSize(win, &w, &h);
    assert(w == 1000 && h == 700);
    g_settings.config_w = g_settings.config_h = 16000;
    winsize_config_size(SDL_GetDisplayForWindow(win), &w, &h, NULL, NULL);
    SDL_Rect u;
    assert(SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(win), &u) && w == u.w && h == u.h);
    SDL_DestroyWindow(win);
    SDL_Quit();

    printf("test_window_size: ok\n");
    return 0;
}
