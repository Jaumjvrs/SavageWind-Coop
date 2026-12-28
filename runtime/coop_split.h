#pragma once
#include <stdbool.h>

typedef struct SDL_Window SDL_Window;
typedef union SDL_Event SDL_Event;

#ifdef __cplusplus
extern "C" {
#endif

// Split screen layout: 0 = P1 top / P2 bottom, 1 = P1 left / P2 right, 2 = P1 bottom / P2 top, 3 = P1 right / P2 left
enum { COOP_SPLIT_TOP, COOP_SPLIT_LEFT, COOP_SPLIT_BOTTOM, COOP_SPLIT_RIGHT };

bool coop_split_available(void);
bool coop_split_request(bool add, int layout, int pad);  // guest pad 1..4
bool coop_split_join(int host_pad, int layout, int pad);  // the same, and player 1 keeps controller host_pad (-1: keyboard)
int coop_split_pid(void);  // 0 when off or still launching
// (4-player split screen) players this game started (0..3), how many it may start, the number the next one gets,
// the highest number playing (0: none; Remove ends that one)
int coop_split_count(void);
int coop_split_max(void);
int coop_split_next_player(void);
int coop_split_last_player(void);
bool coop_split_pending(void);
bool coop_split_failed(void);
int coop_split_host_pad(void);  // -2: usual input settings, -1: keyboard only, 1..4: controller
void coop_split_host_pad_set(int pad);  // player 1 turned out to use controller 1..4 (Join with a controller)
int coop_split_players(int *pads, int max, int *layout);  // (LOOKAPPLY) the started players' controllers, in slot order

void coop_split_startup(void);
void coop_split_game_path(const char *path);
void *coop_split_guest_window(void);  // native child window, before SDL creates its Vulkan surface
bool coop_split_apply(SDL_Window *window);  // handles size/fullscreen for embedded windows
bool coop_split_minimized(void);
bool coop_split_window_focus(SDL_Window *window);
bool coop_split_mouse(SDL_Window *window, bool relative);  // native camera input when embedded
const char *coop_split_host_half(void);  // legacy two-window fallback, host's half
void coop_split_poll(SDL_Window *window);
bool coop_split_event(SDL_Window *window, const SDL_Event *event);
void coop_split_reboot(SDL_Window *window);
void coop_split_shutdown(void);

#ifdef __APPLE__
// (MACFULL, runtime/ui/coop_mac.mm) split screen over the whole display, menu bar and Dock hidden
bool coop_mac_full_on(void);
int coop_mac_notch(void);
void coop_mac_bars_hide(bool on, bool strip);
void coop_mac_window_flat(void *nswindow, bool flat);  // no window shadow
#endif

#ifdef __cplusplus
}
#endif
