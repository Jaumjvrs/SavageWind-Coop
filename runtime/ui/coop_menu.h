// Options > Co-op (runtime/ui/coop_menu.mm): the co-op setup page (mode, name, host address, port, room code, Start)
// and the lobby page (who is in the session, connected or waiting, ping, where). game_options.mm turns these rows into
// rows of the game's own Options screen and asks this file for their texts and what A does.
// SAVAGEWIND_COOP_MENU=0 leaves the page (and the title menu's Co-op button) out.
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// (coop-menu) SETUP / LOBBY are the two top levels; the others are their sub-menus (opened from a row, B comes back).
// Split and Options hold both the setup's rows and the lobby's own (coop_menu_shown keeps the ones that fit the state).
// (2026-12-02, MENUSPLIT) the long Co-op options page became four: OPTS = "Game rules" (host), PLAYER = "Your player",
// MARKS = "Partner markers" (names, arrow, outline), VOICE = "Voice chat".
enum { COOP_PAGE_SETUP, COOP_PAGE_LOBBY, COOP_PAGE_ONLINE, COOP_PAGE_SPLIT, COOP_PAGE_OPTS, COOP_PAGE_DISH, COOP_PAGE_PLAYER,
       COOP_PAGE_MARKS, COOP_PAGE_VOICE };
enum { COOP_ROW_TOGGLE = 0, COOP_ROW_CHOICE = 1, COOP_ROW_BUTTON = 2 };  // (game_options.mm KIND_*)

typedef struct {
    int id;      // COOP_R_* (coop_menu.mm)
    int page;    // COOP_PAGE_*
    int kind;    // COOP_ROW_*
    const char *title, *desc;  // English (tr() is applied when shown)
} CoopMenuRow;

// What A on a row asks of the Options screen
enum { COOP_PRESS_NONE, COOP_PRESS_REDRAW, COOP_PRESS_REOPEN, COOP_PRESS_LOBBY, COOP_PRESS_SETUP, COOP_PRESS_SUBMENU };

int coop_menu_rows(const CoopMenuRow **rows);     // every row of both pages, in page order
void coop_menu_setup(int max_choices);           // refresh the save list before building the setup page
bool coop_menu_shown(int id);                     // at the page's opening: this row is on it
int coop_menu_count(int id);                      // COOP_ROW_CHOICE: number of values
const char *coop_menu_label(int id, int v);       // a choice's value v; v = -1: a button's text
int coop_menu_get(int id);
void coop_menu_set(int id, int v);                // (the caller saves the settings)
const char *coop_menu_title(int id);              // a title made when shown (NULL: the row's own)
const char *coop_menu_desc(int id);               // a description made when shown (NULL: the row's own)
bool coop_menu_off(int id, int v);                // greyed: can't be used (button) / picked (choice value v)
int coop_menu_target(int id);                     // a COOP_PRESS_SUBMENU row: the COOP_PAGE_* it opens
int coop_menu_press(int id);                     // A on a button row: COOP_PRESS_*
bool coop_menu_lobby(void);                       // the network runs: Co-op shows the lobby
bool coop_menu_tick(void);                        // (lobby open, each frame) true: time to redraw its rows
const char *coop_menu_dish_notice(bool recent_only);
const char *coop_menu_tp_notice(bool recent_only);   // the teleport to the partner: what to tell now (NULL: nothing)
// (LOBBYUI) the multiplayer save the room is made with, picked in the co-op screen's list (coop_lobby.mm)
enum { COOP_PICK_SAVE, COOP_PICK_COPY, COOP_PICK_EMPTY };
int coop_menu_room_saves(char (**names)[40]);         // the ones there are, the last played first
void coop_menu_room_pick(int what, const char *name); // SAVE: its name; COPY: a new one from that solo slot; EMPTY: from the start
int coop_menu_room_picked(const char **name);         // COOP_PICK_*; -1: none yet (there is no save)
int coop_menu_room_row(void);                         // the row it is shown on
// (LOBBYUI) the co-op screen's tabs (coop_lobby.mm): the rows of each, in order, only those that apply now
enum { COOP_TAB_ROOM, COOP_TAB_NET, COOP_TAB_PLAYER, COOP_TAB_MARKS, COOP_TAB_RULES, COOP_TAB_VOICE, COOP_TAB_SPLIT, COOP_TAB_DISH };
typedef struct { int id, indent; } CoopTabRow;
int coop_menu_tab_rows(int tab, CoopTabRow *out, int max);
// (LOBBYUI) what a row changes, for the picture beside it. *elem: a HUD part (hud_scale.h HUD_ELEM_*; 0 all of it)
enum { COOP_PV_NONE, COOP_PV_LINK, COOP_PV_NAME, COOP_PV_HUD, COOP_PV_PARTY, COOP_PV_ARROW };
int coop_menu_preview(int id, int *elem);
void coop_menu_refresh(bool now);                 // (each frame the screen is up) players, dishes, sound devices
int coop_menu_text(int id, char *out, int cap);   // a row whose value is typed: its longest length (0: not one), its text
bool coop_menu_text_set(int id, const char *t);   // the typed text; false: refused (coop_menu_error_text)
bool coop_menu_steam(void);                       // the connection goes through Steam
void coop_menu_draw(float scale, bool in_game);   // (0.7.0 ImGui settings screen: menu.mm / launcher.mm)

#ifdef __cplusplus
}
#endif
