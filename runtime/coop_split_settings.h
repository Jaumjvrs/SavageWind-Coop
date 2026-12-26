// Split screen's "Same settings for all players": players 2-4's settings file made again from player 1's at each start.
// Used by coop_split.cpp (Windows) and coop_split_linux.inc. Tests: make test-split-settings.
//
// (SPLITSETTINGS, 2026-12-09, GitHub #100 "each option has to be changed on both players") Player 2-4's settings file
// was copied from player 1's only the first time. With "Same settings for all players" (split_share_settings, on by
// default) it is player 1's again at each start, but each player keeps their own keys: name, look, colour, voice chat,
// connection, save folder, controls, sound and the split rows (player 1's). SAVAGEWIND_COOP_SPLITSETTINGS=0: off.
// (handheld_setup is player 1's: without it a handheld takes its own graphics settings, over player 1's)
#pragma once
#include <string.h>

#include <string>
#include <utility>
#include <vector>

static inline bool split_own_key(const std::string &k) {
    static const char *const exact[] = {
        "coop_name", "coop_look", "coop_tint", "coop_code", "coop_mode", "coop_host", "coop_port", "coop_connection",
        "coop_steam_host", "coop_upnp", "save_dir", "volume", "music_volume", "audio_output", "mute_unfocused",
        "shrine_sensor_volume", "reverb", "movie_audio",
        "button_layout", "button_icons", "dpad_move", "freecam_sticks", "quick_drop", "quick_replace", "quick_sort",
        "mouse_bow", "pc_cursor", "pc_gyro", "gyro_scene", "menu_tip_seen", "menu_remember_pos",
        "toggle_sprint", "toggle_zl", "toggle_zr", "free_sprint", "guard_crouch", "guard_scope", "camera_keep_stealth",
        "rstick_rotation", "menu_stick_debounce", "menu_wrap", "menu_xbox_ab", "prompts_follow", "guide_menu_button",
        "controller_unfocused", "disable_keyboard", "custom_cursor", "quick_replace_chests", "quick_replace_ground"};
    // (bind_ and act_: the buttons and keys set by hand, hle/bindings.c)
    static const char *const prefix[] = {"coop_voice", "mouse_", "motion_", "stick_camera_", "rumble", "left_stick_",
                                         "right_stick_", "split_", "bind_", "act_", "shrine_stick_", "tilinkbeats_"};
    for (const char *e : exact)
        if (k == e) return true;
    for (const char *p : prefix)
        if (!k.compare(0, strlen(p), p)) return true;
    return false;
}
static inline std::string split_ini_key(const std::string &line) {
    size_t eq = line.find('=');
    if (eq == std::string::npos) return "";
    size_t a = line.find_first_not_of(" \t"), b = line.find_last_not_of(" \t", eq ? eq - 1 : 0);
    if (a == std::string::npos || b == std::string::npos || b < a || a >= eq) return "";
    return line.substr(a, b - a + 1);
}

// Player 1's lines (p1), with this player's own keys (own: its file's lines) in their places. shared: player 1's keys
// taken; kept: its own.
static inline std::string split_merge_settings(const std::vector<std::string> &p1, const std::vector<std::string> &own,
                                               const char *eol, int *shared, int *kept) {
    std::vector<std::pair<std::string, std::string>> keep;  // (this player's own keys and lines)
    for (const auto &l : own) {
        std::string k = split_ini_key(l);
        if (!k.empty() && split_own_key(k)) keep.emplace_back(k, l);
    }
    std::string out;
    std::vector<bool> used(keep.size());
    *shared = 0, *kept = (int)keep.size();
    for (const auto &l : p1) {
        std::string k = split_ini_key(l);
        if (!k.empty() && split_own_key(k)) {
            for (size_t i = 0; i < keep.size(); i++)
                if (!used[i] && keep[i].first == k) { out += keep[i].second + eol, used[i] = true; break; }
            continue;  // (player 1's own value: not copied)
        }
        if (!k.empty()) ++*shared;
        out += l + eol;
    }
    for (size_t i = 0; i < keep.size(); i++)
        if (!used[i]) out += keep[i].second + eol;
    return out;
}
