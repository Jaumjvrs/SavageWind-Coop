// runtime/coop_split_settings.h: players 2-4's settings file from player 1's. make test-split-settings
#include <stdio.h>

#include "coop_split_settings.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main() {
    using Lines = std::vector<std::string>;
    CHECK(split_ini_key("render_scale = 100") == "render_scale" && split_ini_key("  volume=0.5") == "volume");
    CHECK(split_ini_key("# a comment").empty() && split_ini_key("= 1").empty() && split_ini_key("").empty());
    CHECK(split_own_key("coop_name") && split_own_key("motion_source") && split_own_key("split_pad"));
    CHECK(!split_own_key("render_scale") && !split_own_key("coop_names") && !split_own_key("volumes"));
    for (const char *k : {"volume", "music_volume", "shrine_sensor_volume", "reverb", "movie_audio", "audio_output", "tilinkbeats_fm"})
        CHECK(split_own_key(k));  // (the Audio tab's)

    const Lines p1 = {"# Savage Wind settings", "settings_version = 5", "render_scale = 100", "coop_name = One", "motion_source = auto",
                      "split_layout = 1", "grass = 1"};
    const Lines own = {"settings_version = 5", "render_scale = 50", "coop_name = Two", "motion_source = controller", "grass = 0",
                       "volume = 0.4"};
    int shared = -1, kept = -1;
    // player 1's graphics; player 2's name, motion and sound, each in its place; nothing of player 1's own (split_layout)
    std::string out = split_merge_settings(p1, own, "\n", &shared, &kept);
    CHECK(out == "# Savage Wind settings\nsettings_version = 5\nrender_scale = 100\ncoop_name = Two\nmotion_source = controller\n"
                 "grass = 1\nvolume = 0.4\n");
    CHECK(shared == 3 && kept == 3);
    CHECK(split_merge_settings(p1, own, "\r\n", &shared, &kept).find("grass = 1\r\n") != std::string::npos);
    // buttons and keys set by hand, sticks: this player's; player 1's do not come instead of those left as they are
    out = split_merge_settings({"grass = 1", "act_schema = 2", "act_pad_2 = north", "rstick_rotation = off", "bind_pad_a = south"},
                               {"act_schema = 2", "bind_key_a = J", "rstick_rotation = 90", "shrine_stick_invert = both"}, "\n", &shared,
                               &kept);
    CHECK(out == "grass = 1\nact_schema = 2\nrstick_rotation = 90\nbind_key_a = J\nshrine_stick_invert = both\n" && kept == 4);
    out = split_merge_settings(p1, own, "\n", &shared, &kept);
    // the same again changes nothing
    Lines again;
    for (size_t a = 0, b; (b = out.find('\n', a)) != std::string::npos; a = b + 1) again.push_back(out.substr(a, b - a));
    CHECK(split_merge_settings(p1, again, "\n", &shared, &kept) == out);
    // a handheld's settings are taken once: not by the other players' games, over player 1's
    CHECK(split_merge_settings({"fps_limit = 30", "handheld_setup = 1"}, {"fps_limit = 60"}, "\n", &shared, &kept) ==
          "fps_limit = 30\nhandheld_setup = 1\n");
    // a player without a file of its own yet
    CHECK(split_merge_settings({"grass = 1", "coop_name = One"}, {}, "\n", &shared, &kept) == "grass = 1\n" && !kept);
    if (fails) return 1;
    printf("split settings: ok\n");
    return 0;
}
