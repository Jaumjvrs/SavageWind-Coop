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

#include "coop_menu.h"
#include "i18n.h"
#include "option_rows.h"
#include "saves_tab.h"

extern "C" {
#include "../coop_net.h"
#include "../coop_split.h"
#include "../coop_upnp.h"
#include "../coop_dish.h"
#include "../coop_voice.h"
#include "../input_bind.h"
#include "../game_place.h"
#include "../items.h"
#include "../services/save_profiles.h"
#include "../settings.h"
#include "../split_audio.h"
void rt_request_reboot(int kind);  // runtime/main.c (1: the game again, from its title screen)
int menu_keyboard_run_titled(const char *title, const char *initial, int max_len, char *out, int cap);  // menu.mm
}

namespace {

enum {
    R_SAVE, R_USE_SAVE, R_NEW_SAVE,
    R_MODE, R_NAME, R_NAMES, R_TINT, R_LOOK, R_MARKS, R_EHP, R_REVIVE, R_HOST, R_PORT, R_UPNP, R_CODE, R_START,
    R_STATUS, R_ROUTER, R_LAN, R_PLAYER0, R_PLAYER_LAST = R_PLAYER0 + COOP_MAX_PLAYERS - 1,
    R_DISH_PICK, R_DISH_GIVE, R_NAMES_L, R_TINT_L, R_LOOK_L, R_MARKS_L, R_EHP_L, R_REVIVE_L, R_REFRESH, R_LEAVE,
    R_VOICE, R_VOICE_MODE, R_VOICE_RANGE, R_VOICE_VOL, R_VOICE_MIC,
    R_SPLIT_LAYOUT, R_SPLIT_PAD, R_SPLIT_AUDIO, R_SPLIT_DEVICE, R_SPLIT, R_SPLIT_DROP, R_SPLIT_MAP,
    R_SPLIT_LAYOUT_L, R_SPLIT_PAD_L, R_SPLIT_AUDIO_L, R_SPLIT_DEVICE_L, R_SPLIT_L, R_SPLIT_DROP_L, R_SPLIT_MAP_L,
    // (coop-menu) the sub-menu buttons of the two top pages (their rows: COOP_PAGE_ONLINE / SPLIT / OPTS / DISH)
    R_SUB_ONLINE, R_SUB_SPLIT, R_SUB_OPTS, R_SUB_DISH, R_SUB_SPLIT_L, R_SUB_OPTS_L,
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
    {R_NAME, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "Your name", "The name the other players see. A: type it."},
    {R_SUB_ONLINE, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "Online",
     "Host address, port, router port, room code."},
    {R_SUB_SPLIT, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "Split screen",
     "Play on this PC: layout, controllers, sound."},
    {R_SUB_OPTS, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "Co-op options",
     "Names, tunic colour, map markers, enemy life."},
    {R_START, COOP_PAGE_SETUP, COOP_ROW_BUTTON, "Start", "Starts co-op with these settings."},

    {R_HOST, COOP_PAGE_ONLINE, COOP_ROW_BUTTON, "Host address",
     "Join: the host's IP address or network name, no port. A: type it."},
    {R_PORT, COOP_PAGE_ONLINE, COOP_ROW_BUTTON, "Port",
     "UDP port. Host: the one others use. Join: the host's. A: type it."},
    {R_UPNP, COOP_PAGE_ONLINE, COOP_ROW_TOGGLE, "Open router port automatically",
     "Host: your router (UPnP) forwards this port to this PC while you host."},
    {R_CODE, COOP_PAGE_ONLINE, COOP_ROW_BUTTON, "Room code",
     "Same word for every player; other codes can't join. A: type it."},

    {R_NAMES, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Names above players", "Shows the other players' names above their heads."},
    {R_TINT, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Your tunic colour", "The colour the other players see your Link in."},
    {R_LOOK, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Your look",
     "Link, or the look your SWMM mods give Link (e.g. Linkle). The others see it if they have the same mods. Applies at the next start."},
    {R_MARKS, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Shared map markers",
     "Which markers you place on the map the others get too. Pins only: pins are shared, stamps stay yours."},
    {R_EHP, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Enemy life",
     "Host: enemies get this much more life for each extra player. Everyone uses the host's choice."},
    {R_REVIVE, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "When a player dies",
     "Host: Game Over as usual; a 30 s window where a partner holds A next to them to revive them (else everyone dies); or everyone dies together."},
    {R_NAMES_L, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Names above players", "Shows the other players' names above their heads."},
    {R_TINT_L, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Your tunic colour", "The colour the other players see your Link in."},
    {R_LOOK_L, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Your look",
     "Link, or the look your SWMM mods give Link (e.g. Linkle). The others see it if they have the same mods. Applies at the next start."},
    {R_MARKS_L, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Shared map markers",
     "Which markers you place on the map the others get too. Pins only: pins are shared, stamps stay yours."},
    {R_EHP_L, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Enemy life",
     "Host: enemies get this much more life for each extra player. Everyone uses the host's choice."},
    {R_REVIVE_L, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "When a player dies",
     "Host: Game Over as usual; a 30 s window where a partner holds A next to them to revive them (else everyone dies); or everyone dies together."},

    {R_VOICE, COOP_PAGE_OPTS, COOP_ROW_TOGGLE, "Voice chat",
     "Talk with nearby co-op players. Off by default; no microphone is opened while off."},
    {R_VOICE_MODE, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Talk mode", ""},
    {R_VOICE_RANGE, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Voice range",
     "How far away partners can be heard. Voices fade with distance and are silent past this range."},
    {R_VOICE_VOL, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Voice volume",
     "Volume of other players' voices."},
    {R_VOICE_MIC, COOP_PAGE_OPTS, COOP_ROW_CHOICE, "Microphone",
     "Recording device used for voice chat."},

    {R_SPLIT_LAYOUT, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Split-screen layout", ""},
    {R_SPLIT_PAD, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 2 controller", ""},
    {R_SPLIT_AUDIO, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 2 sound", ""},
    {R_SPLIT_DEVICE, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 2 sound device", ""},
    {R_SPLIT, COOP_PAGE_SPLIT, COOP_ROW_BUTTON, "Split screen", ""},
    {R_SPLIT_DROP, COOP_PAGE_SPLIT, COOP_ROW_BUTTON, "Remove a player", "Ends the game of the last player added."},
    {R_SPLIT_MAP, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Map zoom (3 players)",
     "With three players the empty quarter shows a map of everyone. It zooms out as you spread out; this sets how close."},
    {R_SPLIT_LAYOUT_L, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Split-screen layout", ""},
    {R_SPLIT_PAD_L, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 2 controller", ""},
    {R_SPLIT_AUDIO_L, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 2 sound", ""},
    {R_SPLIT_DEVICE_L, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Player 2 sound device", ""},
    {R_SPLIT_L, COOP_PAGE_SPLIT, COOP_ROW_BUTTON, "Split screen", ""},
    {R_SPLIT_DROP_L, COOP_PAGE_SPLIT, COOP_ROW_BUTTON, "Remove a player", "Ends the game of the last player added."},
    {R_SPLIT_MAP_L, COOP_PAGE_SPLIT, COOP_ROW_CHOICE, "Map zoom (3 players)",
     "With three players the empty quarter shows a map of everyone. It zooms out as you spread out; this sets how close."},

    {R_DISH_PICK, COOP_PAGE_DISH, COOP_ROW_CHOICE, "Cooked dish", ""},
    {R_DISH_GIVE, COOP_PAGE_DISH, COOP_ROW_BUTTON, "Give a dish", "Close the pause menu to hand the dish over."},

    {R_STATUS, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Co-op", ""},
    {R_ROUTER, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Router port", ""},
    {R_LAN, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Same Wi-Fi address",
     "Friends on your Wi-Fi join with this, not the internet address. A: copy."},
    {R_PLAYER0 + 0, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_PLAYER0 + 1, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_PLAYER0 + 2, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_PLAYER0 + 3, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_PLAYER0 + 4, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_PLAYER0 + 5, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_PLAYER0 + 6, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_PLAYER0 + 7, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Player", ""},
    {R_SUB_DISH, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Give a dish", "Hand a cooked dish to your partner."},
    {R_SUB_SPLIT_L, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Split screen",
     "Play on this PC: layout, controllers, sound."},
    {R_SUB_OPTS_L, COOP_PAGE_LOBBY, COOP_ROW_BUTTON, "Co-op options",
     "Names, tunic colour, map markers, enemy life."},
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
const char *const k_split_zoom[3] = {"Near", "Normal", "Far"};
bool split_pad(int id) { return id == R_SPLIT_PAD || id == R_SPLIT_PAD_L; }
bool split_audio_row(int id) { return id == R_SPLIT_AUDIO || id == R_SPLIT_AUDIO_L; }
bool split_device_row(int id) { return id == R_SPLIT_DEVICE || id == R_SPLIT_DEVICE_L; }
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
    const char *v = getenv("SAVAGEWIND_COOP_SPLITAUDIO");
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
int device_index(void) {  // the chosen device in g_devices (-1: none of them)
    for (int i = 0; i < g_ndevices; i++)
        if (!strcmp(g_devices[i], g_settings.split_audio_device)) return i;
    return -1;
}
int device_count(void) {  // the devices, and the saved one when it is not connected now (shown last)
    int n = g_ndevices + (g_settings.split_audio_device[0] && device_index() < 0 ? 1 : 0);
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
const char *const k_revive[3] = {"Game Over", "Revive window", "Shared fate"};
bool revive_row(int id) { return id == R_REVIVE || id == R_REVIVE_L; }
// (2026-11-28, LOOK) "Your look": settings coop_look (0 Link, 1 the mods' look); read by fs.c at the start
extern "C" bool fs_coop_look_active(void);
extern "C" bool fs_coop_look_available(void);
const char *const k_looks[2] = {"Link", "Mod look"};
bool look_row(int id) { return id == R_LOOK || id == R_LOOK_L; }
const char *const k_tints[COOP_TINT_COUNT] = {"Default", "Red", "Blue", "Green", "Yellow", "Purple", "Black", "White"};
const int DEFAULT_PORT = 47000;

char g_error[160];  // why the last Start / entry failed ("": none)
std::chrono::steady_clock::time_point g_leave_armed;  // Leave was pressed once: a second press within 5 s leaves
std::chrono::steady_clock::time_point g_next_redraw;
std::chrono::steady_clock::time_point g_copied_until;  // (coop-upnp) "Copy address" was pressed: shown for a while
std::chrono::steady_clock::time_point g_lan_copied_until;  // (0.1.1) the same for the Same Wi-Fi address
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

bool saves_on(void) {
    const char *v = getenv("SAVAGEWIND_COOP_SAVES");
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
bool stop_only(void) {
    const char *v = getenv("SAVAGEWIND_COOP_MENUSTOP");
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
}

// (coop-menu) the Options and Split-screen sub-menus hold both the setup's rows and the lobby's: each shows its own
static bool setup_variant(int id) { return (id >= R_NAMES && id <= R_REVIVE) || (id >= R_SPLIT_LAYOUT && id <= R_SPLIT_MAP); }
static bool lobby_variant(int id) {
    return (id >= R_NAMES_L && id <= R_REVIVE_L) || (id >= R_SPLIT_LAYOUT_L && id <= R_SPLIT_MAP_L);
}
static bool split_menu_available(void) {
    const char *enabled = getenv("SAVAGEWIND_COOP_SPLITMENU");
    return (!enabled || strcmp(enabled, "0")) && coop_split_available() && (!coop_net_on() || coop_net_is_host());
}

extern "C" int coop_menu_target(int id) {
    switch (id) {
    case R_SUB_ONLINE: return COOP_PAGE_ONLINE;
    case R_SUB_SPLIT: case R_SUB_SPLIT_L: return COOP_PAGE_SPLIT;
    case R_SUB_OPTS: case R_SUB_OPTS_L: return COOP_PAGE_OPTS;
    case R_SUB_DISH: return COOP_PAGE_DISH;
    }
    return COOP_PAGE_SETUP;
}

extern "C" bool coop_menu_shown(int id) {
    if (id == R_SUB_SPLIT || id == R_SUB_SPLIT_L) return split_menu_available();
    if (id == R_SUB_DISH) return coop_dish_enabled() && g_ndishes > 0;  // (listed when the lobby opened)
    if (id >= R_SUB_ONLINE) return true;
    if (setup_variant(id) && coop_menu_lobby()) return false;
    if (lobby_variant(id) && !coop_menu_lobby()) return false;
    if (split_audio_row(id)) devices_update();
    if ((split_audio_row(id) || split_device_row(id)) && !split_audio_allowed()) return false;
    if (split_drop(id) && coop_split_max() < 2) return false;  // (SAVAGEWIND_COOP_SPLIT4=0: one button, as before)
    if (split_map(id) && coop_split_max() < 2) return false;
    if (id >= R_SPLIT_LAYOUT) return split_menu_available();
    if (id >= R_SAVE && id <= R_NEW_SAVE) return saves_on() && !g_saves.empty();
    if (id == R_ROUTER) {  // (coop-upnp) a host reachable from the internet: the router's answer
        CoopUpnpStatus st;
        coop_upnp_status(&st);
        return coop_net_on() && coop_net_is_host() && !coop_net_split_room() && st.state != COOP_UPNP_IDLE;
    }
    if (id == R_LAN) {  // (0.1.1) any host, router port or not: friends on the same Wi-Fi need this one
        char a[48];
        return coop_net_on() && coop_net_is_host() && !coop_net_split_room() && coop_lan_address(a, sizeof a);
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

extern "C" int coop_menu_count(int id) {
    if (split_layout(id)) return 2;
    if (split_map(id)) return 3;
    if (split_pad(id)) return 4;
    if (split_audio_row(id)) return SPLIT_AUDIO_COUNT;
    if (split_device_row(id)) return device_count();
    if (id == R_DISH_PICK) return g_ndishes > 0 ? g_ndishes : 1;
    if (id == R_SAVE && !g_saves.empty()) return (int)g_saves.size();
    if (id == R_TINT || id == R_TINT_L) return COOP_TINT_COUNT;
    if (id == R_NAMES || id == R_NAMES_L || id == R_UPNP) return 2;
    if (id == R_MARKS || id == R_MARKS_L) return 3;
    if (ehp_row(id)) return EHP_COUNT;
    if (revive_row(id)) return 3;
    if (look_row(id)) return 2;
    if (id == R_VOICE || id == R_VOICE_MODE) return 2;
    if (id == R_VOICE_RANGE) return COOP_VOICE_RANGE_COUNT;
    if (id == R_VOICE_VOL) return VOICE_VOL_COUNT;
    if (id == R_VOICE_MIC) return mic_count();
    return id == R_MODE ? 3 : 1;
}

extern "C" int coop_menu_get(int id) {
    if (split_layout(id)) return g_settings.split_layout == 1;
    if (split_map(id)) return g_settings.split_map_zoom >= 0 && g_settings.split_map_zoom <= 2 ? g_settings.split_map_zoom : 1;
    if (split_pad(id)) return g_settings.split_pad >= 0 && g_settings.split_pad < 4 ? g_settings.split_pad : 1;
    if (split_audio_row(id)) return g_settings.split_audio >= 0 && g_settings.split_audio < SPLIT_AUDIO_COUNT ? g_settings.split_audio : 0;
    if (split_device_row(id)) return device_index() >= 0 ? device_index() : device_count() - 1;
    if (id == R_DISH_PICK) return g_dish;
    if (id == R_SAVE) return g_selected_save;
    if (id == R_MODE) return g_settings.coop_mode >= 0 && g_settings.coop_mode <= 2 ? g_settings.coop_mode : 0;
    if (id == R_NAMES || id == R_NAMES_L) return g_settings.coop_names ? 1 : 0;
    if (id == R_UPNP) return g_settings.coop_upnp ? 1 : 0;
    if (id == R_MARKS || id == R_MARKS_L) return g_settings.coop_sharemarks >= 0 && g_settings.coop_sharemarks <= 2 ? g_settings.coop_sharemarks : 1;
    if (id == R_TINT || id == R_TINT_L) return g_settings.coop_tint >= 0 && g_settings.coop_tint < COOP_TINT_COUNT ? g_settings.coop_tint : 0;
    if (ehp_row(id)) return ehp_index(ehp_guest() && coop_net_enemy_hp() >= 0 ? coop_net_enemy_hp() : g_settings.coop_enemyhp);
    if (look_row(id)) return g_settings.coop_look == 1;
    if (revive_row(id)) {
        int v = ehp_guest() && coop_net_revive() >= 0 ? coop_net_revive() : g_settings.coop_revive;
        return v >= 0 && v <= 2 ? v : 0;
    }
    if (id == R_VOICE) return g_settings.coop_voice ? 1 : 0;
    if (id == R_VOICE_MODE) return g_settings.coop_voice_mode == COOP_VOICE_OPEN ? 1 : 0;
    if (id == R_VOICE_RANGE) return g_settings.coop_voice_range >= 0 && g_settings.coop_voice_range < COOP_VOICE_RANGE_COUNT ? g_settings.coop_voice_range : 1;
    if (id == R_VOICE_VOL) return voice_vol_index(g_settings.coop_voice_volume);
    if (id == R_VOICE_MIC) { int k = mic_index(); return k >= 0 ? k : mic_count() - 1; }
    return 0;
}

extern "C" void coop_menu_set(int id, int v) {
    if (split_layout(id) && v >= 0 && v < 2 && v != g_settings.split_layout) g_settings.split_layout = v, settings_save();
    if (split_map(id) && v >= 0 && v <= 2 && v != g_settings.split_map_zoom) g_settings.split_map_zoom = v, settings_save();
    if (split_pad(id) && v >= 0 && v < 4 && v != g_settings.split_pad) g_settings.split_pad = v, settings_save();
    if (split_audio_row(id) && v >= 0 && v < SPLIT_AUDIO_COUNT) {
        g_settings.split_audio = v;
        // (Own device with nothing chosen yet: the first device that is not the default one, as headphones would be)
        if (v == SPLIT_AUDIO_DEVICE && !g_settings.split_audio_device[0])
            for (int i = 0; i < g_ndevices && !g_settings.split_audio_device[0]; i++)
                if (strcmp(g_devices[i], g_default_device) || g_ndevices == 1)
                    snprintf(g_settings.split_audio_device, sizeof g_settings.split_audio_device, "%s", g_devices[i]);
    }
    if (split_device_row(id) && v >= 0 && v < g_ndevices)
        snprintf(g_settings.split_audio_device, sizeof g_settings.split_audio_device, "%s", g_devices[v]);
    if (id == R_DISH_PICK && v >= 0 && v < g_ndishes) g_dish = v;
    if (id == R_SAVE && v >= 0 && v < (int)g_saves.size()) {
        g_selected_save = v;
        g_save_error.clear();
    }
    if (id == R_MODE && v >= 0 && v <= 2) g_settings.coop_mode = v, g_error[0] = 0;
    if (id == R_NAMES || id == R_NAMES_L) g_settings.coop_names = v ? 1 : 0;
    if (id == R_UPNP) g_settings.coop_upnp = v ? 1 : 0;
    if ((id == R_MARKS || id == R_MARKS_L) && v >= 0 && v <= 2) g_settings.coop_sharemarks = v;
    if ((id == R_TINT || id == R_TINT_L) && v >= 0 && v < COOP_TINT_COUNT) g_settings.coop_tint = v, coop_net_set_tint(v);
    if (ehp_row(id) && v >= 0 && v < EHP_COUNT && !ehp_guest()) g_settings.coop_enemyhp = k_ehp[v];
    if (revive_row(id) && v >= 0 && v <= 2 && !ehp_guest()) g_settings.coop_revive = v, coop_net_set_revive(v);
    if (look_row(id) && (v == 0 || v == 1) && v != g_settings.coop_look) g_settings.coop_look = v, settings_save();
    if (id == R_VOICE) g_settings.coop_voice = v != 0;
    if (id == R_VOICE_MODE && (v == 0 || v == 1)) g_settings.coop_voice_mode = v;
    if (id == R_VOICE_RANGE && v >= 0 && v < COOP_VOICE_RANGE_COUNT) g_settings.coop_voice_range = v;
    if (id == R_VOICE_VOL && v >= 0 && v < VOICE_VOL_COUNT) g_settings.coop_voice_volume = k_voice_vols[v];
    if (id == R_VOICE_MIC) {
        if (v == 0) g_settings.coop_voice_mic[0] = 0;
        else if (v > 0 && v - 1 < g_nmics)
            snprintf(g_settings.coop_voice_mic, sizeof g_settings.coop_voice_mic, "%s", g_mics[v - 1]);
    }
}

extern "C" bool coop_menu_off(int id, int) {
    if (split_action(id) && coop_split_max() == 1 && coop_split_count()) return coop_split_pending();  // (Remove)
    if (split_action(id))
        return coop_split_pending() || split_full() || (coop_net_on() && !coop_net_local_join_port());
    if (split_drop(id)) return coop_split_pending() || !coop_split_count();
    if (split_layout(id)) return coop_split_pending() || coop_split_count();
    if (split_pad(id)) return coop_split_pending() || split_full();
    if (split_audio_row(id)) return coop_split_pending();
    if (split_device_row(id)) return coop_split_pending() || g_settings.split_audio != SPLIT_AUDIO_DEVICE || !g_ndevices;
    if (id == R_DISH_GIVE) return !g_ndishes || !coop_dish_can_give();
    if (id == R_USE_SAVE)
        return g_saves.empty() || !strcmp(g_saves[g_selected_save].name, g_active_save);
    if (id == R_HOST) return g_settings.coop_mode != COOP_MODE_JOIN;
    if (ehp_row(id)) return ehp_guest() || (id == R_EHP && g_settings.coop_mode == COOP_MODE_JOIN);
    if (revive_row(id)) return ehp_guest() || (id == R_REVIVE && g_settings.coop_mode == COOP_MODE_JOIN);
    if (look_row(id)) return !fs_coop_look_available() && g_settings.coop_look != 1;  // (no mod look: nothing to pick)
    if (id == R_VOICE) return !coop_voice_env_allowed() || split_audio_child();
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
    if (split_layout(id)) return v == COOP_SPLIT_LEFT ? tr("Left / right") : tr("Top / bottom");
    if (split_map(id)) return tr(k_split_zoom[v >= 0 && v <= 2 ? v : 1]);
    if (split_pad(id)) { o = std::to_string(v + 1); return o.c_str(); }
    if (split_audio_row(id)) return tr(k_split_audio[v >= 0 && v < SPLIT_AUDIO_COUNT ? v : 0]);
    if (split_device_row(id)) {
        if (v >= 0 && v < g_ndevices) return device_short(g_devices[v], o);
        if (g_settings.split_audio_device[0]) return device_short(g_settings.split_audio_device, o);  // (saved, not connected now)
        return tr("(no devices found)");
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
        return tr("Open");
    case R_DISH_GIVE: return tr("Give");
    case R_SAVE: return v >= 0 && v < (int)g_saves.size() ? save_label(g_saves[v].name) : "";
    case R_USE_SAVE: return tr("Use");
    case R_NEW_SAVE: return tr("Create");
    case R_MODE: return tr(k_modes[v >= 0 && v < 3 ? v : 0]);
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
        return tr(k_revive[v >= 0 && v <= 2 ? v : 0]);
    case R_VOICE_MODE: {
        if (v == COOP_VOICE_OPEN) return tr("Open mic");
        const char *pad_btn = bind_pad_label(SDL_GAMEPAD_BUTTON_MISC1, bind_label_family());
        char t[96];
        snprintf(t, sizeof t, "%s (V / %s)", tr("Push to talk"), pad_btn);
        o = t;
        return o.c_str();
    }
    case R_VOICE_RANGE:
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
    case R_LOOK: case R_LOOK_L:
        if ((v == 1) != fs_coop_look_active()) {  // (it applies at the next start)
            char t[96];
            snprintf(t, sizeof t, "%s %s", tr(k_looks[v == 1]), tr("(next start)"));
            o = t;
            return o.c_str();
        }
        return tr(k_looks[v == 1]);
    case R_NAME: return g_settings.coop_name[0] ? g_settings.coop_name : tr("(not set)");
    case R_HOST: return g_settings.coop_host[0] ? g_settings.coop_host : tr("(not set)");
    case R_PORT: o = std::to_string(port()); return o.c_str();
    case R_CODE: return g_settings.coop_code[0] ? g_settings.coop_code : tr("(none)");
    case R_START: return tr(g_settings.coop_mode == COOP_MODE_JOIN ? "Join" : g_settings.coop_mode == COOP_MODE_HOST ? "Host" : "Start");
    case R_STATUS: {
        if (!coop_net_on()) return tr("Off");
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
    case R_REFRESH: return tr("Refresh");
    case R_LEAVE: return tr(stop_only() ? "Stop" : leave_armed() ? "Press A again" : "Leave");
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
        return o.c_str();
    }
    return "";
}

extern "C" const char *coop_menu_title(int id) {
    if (split_pad(id) && coop_split_count() && !split_full()) {  // (4-player split screen) the next player's
        char t[64];
        snprintf(t, sizeof t, tr("Player %d controller"), coop_split_next_player());
        return (buf() = t).c_str();
    }
    if (id == R_LEAVE && stop_only()) return tr(coop_net_is_host() ? "Stop hosting" : "Stop joining");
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
    if (split_action(id) && coop_split_failed()) return tr("Could not start split screen. See the game log.");
    if (split_action(id) && coop_split_max() > 1)
        return tr("Up to four players on one PC, each with their own controller. With three or four, each gets a "
                  "quarter of the window; players 3 and 4 play without sound.");
    if (id == R_LEAVE && stop_only())
        return tr("Nobody has connected yet: back to the setup page to change the address or the mode. No restart.");
    std::string &o = buf();
    char t[256];
    if (split_audio_row(id)) {
        o = tr(g_settings.split_audio == SPLIT_AUDIO_DEVICE ? "Player 2's full sound, music too, on another output such as headphones."
               : g_settings.split_audio == SPLIT_AUDIO_SHARED ? "Player 2's game on the same speakers: quieter, no music, silent while you are close together."
               : "Only player 1's game makes sound.");
        if (coop_split_pid()) o = o + " " + tr("Applies the next time player 2 is added.");
        return o.c_str();
    }
    if (split_device_row(id)) {
        if (g_settings.split_audio != SPLIT_AUDIO_DEVICE) return tr("Pick Own device under Player 2 sound first.");
        if (!g_ndevices) return tr("No sound output devices were found.");
        int k = device_index();
        if (k < 0) o = tr("This device is not connected now: player 2 uses the default device.");
        else if (g_ndevices == 1) o = tr("This is the only device: the same as player 1's.");
        else if (!strcmp(g_devices[k], g_default_device)) o = tr("The same device as player 1's (the default device).");
        else o = tr("The output device player 2's sound plays on.");
        if (coop_split_pid()) o = o + " " + tr("Applies the next time player 2 is added.");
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
    if ((id == R_NAME || id == R_HOST || id == R_PORT || id == R_CODE) && g_error[0]) {
        o = g_error;
        return o.c_str();
    }
    if (id == R_STATUS) {
        if (!coop_net_on()) return "";
        if (coop_net_split_room()) return tr("Local split-screen room.");
        if (!coop_net_is_host()) snprintf(t, sizeof t, "%s", tr("In a host's game. Leave ends it for you."));
        else if (coop_net_env_driven())  // (started by the launcher: its port, not this page's)
            snprintf(t, sizeof t, "%s", tr("Hosting. The others join with your IP address and port."));
        else snprintf(t, sizeof t, tr("Hosting on UDP port %d. Others join with your IP and this port."), port());
        const char *code = coop_net_room_code();
        if (*code && coop_net_is_host()) {  // (the friends need the code too)
            if (coop_net_env_driven()) snprintf(t, sizeof t, tr("Room code %s. Others join with your IP, port and this code."), code);
            else snprintf(t, sizeof t, tr("Room code %s. Others join with your IP, port %d and this code."), code, port());
        }
        o = t;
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
            if (coop_split_request(add, g_settings.split_layout == 1, coop_menu_get(R_SPLIT_PAD) + 1))
                fprintf(stderr, "[split] menu requested %s\n", add ? "add" : "remove");
        }
        return COOP_PRESS_REDRAW;
    }
    char t[96];
    switch (id) {
    case R_SUB_ONLINE: case R_SUB_SPLIT: case R_SUB_OPTS: case R_SUB_DISH: case R_SUB_SPLIT_L: case R_SUB_OPTS_L:
        return COOP_PRESS_SUBMENU;
    case R_DISH_GIVE:
        if (g_ndishes) coop_dish_request(&g_dishes[g_dish]);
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
        if (c.mode == COOP_MODE_JOIN) {
            if (!g_settings.coop_host[0]) {
                snprintf(g_error, sizeof g_error, "%s", tr("type the host's address first."));
                return COOP_PRESS_REDRAW;
            }
            c.port = 0;  // (any free port here; the host's is in the address)
            snprintf(c.peer, sizeof c.peer, "%s:%d", g_settings.coop_host, port());
        } else {
            c.port = port();
        }
        snprintf(c.code, sizeof c.code, "%s", g_settings.coop_code);
        snprintf(c.name, sizeof c.name, "%s", g_settings.coop_name[0] ? g_settings.coop_name : (c.mode == COOP_MODE_HOST ? "Host" : "Player"));
        settings_save();
        if (!coop_net_start(&c)) {
            snprintf(g_error, sizeof g_error, "%s", coop_net_error());
            fprintf(stderr, "[coop] menu: start failed: %s\n", g_error);
            return COOP_PRESS_REDRAW;
        }
        g_error[0] = 0;
        fprintf(stderr, "[coop] menu: started as %s\n", c.mode == COOP_MODE_HOST ? "host" : "guest");
        return COOP_PRESS_LOBBY;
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
    case R_REFRESH:
        return COOP_PRESS_REOPEN;
    case R_LEAVE:
        if (coop_menu_off(id, 0)) return COOP_PRESS_NONE;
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

extern "C" void coop_menu_draw(float scale, bool in_game) {
    static bool was_lobby = false;
    static bool did_setup = false;
    static std::chrono::steady_clock::time_point last_audio_scan;
    bool lobby = in_game && coop_menu_lobby();
    bool need_setup = !did_setup || (was_lobby != lobby);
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

    opt_begin("##coop", scale);
    if (lobby) {
        opt_section("Co-op");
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
        for (int i = 0; i < g_nlobby && i < COOP_MAX_PLAYERS; i++)
            draw_coop_row(R_PLAYER0 + i, need_setup);
        draw_coop_row(R_REFRESH, need_setup);
        draw_coop_row(R_LEAVE, need_setup);

        if (coop_dish_enabled() && g_ndishes > 0) {
            opt_section("Give a dish");
            draw_coop_row(R_DISH_PICK, need_setup);
            draw_coop_row(R_DISH_GIVE, need_setup);
        }

        opt_section("Voice chat");
        draw_coop_row(R_VOICE, need_setup);
        draw_coop_row(R_VOICE_MODE, need_setup);
        draw_coop_row(R_VOICE_RANGE, need_setup);
        draw_coop_row(R_VOICE_VOL, need_setup);
        draw_coop_row(R_VOICE_MIC, need_setup);

        opt_section("Co-op options");
        draw_coop_row(R_NAMES_L, need_setup);
        draw_coop_row(R_TINT_L, need_setup);
        draw_coop_row(R_LOOK_L, need_setup);
        draw_coop_row(R_MARKS_L, need_setup);
        draw_coop_row(R_EHP_L, need_setup);
        draw_coop_row(R_REVIVE_L, need_setup);

        if (split_menu_available()) {
            opt_section("Split screen");
            draw_coop_row(R_SPLIT_LAYOUT_L, need_setup);
            draw_coop_row(R_SPLIT_PAD_L, need_setup);
            if (split_audio_allowed()) {
                draw_coop_row(R_SPLIT_AUDIO_L, need_setup);
                draw_coop_row(R_SPLIT_DEVICE_L, need_setup);
            }
            draw_coop_row(R_SPLIT_L, need_setup);
            if (coop_split_max() >= 2) {
                draw_coop_row(R_SPLIT_DROP_L, need_setup);
                draw_coop_row(R_SPLIT_MAP_L, need_setup);
            }
        }
    } else {
        opt_section("Co-op");
        if (in_game && saves_on() && !g_saves.empty()) {
            draw_coop_row(R_SAVE, need_setup);
            draw_coop_row(R_USE_SAVE, need_setup);
            draw_coop_row(R_NEW_SAVE, need_setup);
        }
        draw_coop_row(R_MODE, need_setup);
        draw_coop_row(R_NAME, need_setup);
        if (in_game) draw_coop_row(R_START, need_setup);

        opt_section("Online");
        draw_coop_row(R_HOST, need_setup);
        draw_coop_row(R_PORT, need_setup);
        draw_coop_row(R_UPNP, need_setup);
        draw_coop_row(R_CODE, need_setup);

        opt_section("Voice chat");
        draw_coop_row(R_VOICE, need_setup);
        draw_coop_row(R_VOICE_MODE, need_setup);
        draw_coop_row(R_VOICE_RANGE, need_setup);
        draw_coop_row(R_VOICE_VOL, need_setup);
        draw_coop_row(R_VOICE_MIC, need_setup);

        opt_section("Co-op options");
        draw_coop_row(R_NAMES, need_setup);
        draw_coop_row(R_TINT, need_setup);
        draw_coop_row(R_LOOK, need_setup);
        draw_coop_row(R_MARKS, need_setup);
        draw_coop_row(R_EHP, need_setup);
        draw_coop_row(R_REVIVE, need_setup);

        if (split_menu_available()) {
            opt_section("Split screen");
            draw_coop_row(R_SPLIT_LAYOUT, need_setup);
            draw_coop_row(R_SPLIT_PAD, need_setup);
            if (split_audio_allowed()) {
                draw_coop_row(R_SPLIT_AUDIO, need_setup);
                draw_coop_row(R_SPLIT_DEVICE, need_setup);
            }
            if (in_game) draw_coop_row(R_SPLIT, need_setup);
            if (coop_split_max() >= 2) {
                if (in_game) draw_coop_row(R_SPLIT_DROP, need_setup);
                draw_coop_row(R_SPLIT_MAP, need_setup);
            }
        }
    }
    if (need_setup) did_setup = false;
    opt_end();
}
