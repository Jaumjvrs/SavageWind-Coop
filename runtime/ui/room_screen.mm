// The black screen of a multiplayer room: see room_screen.h. Two ImGui contexts draw it: the overlay's, over the game,
// and the boot picture's, while the game starts again; each has its own texture of the logo.
#include "room_screen.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <string>
#include <vector>

#include "coop_lobby.h"
#include "game_pics.h"
#include "i18n.h"
#include "quick_hint_font.h"

extern "C" {
#include "../rt.h"
#include "../coop_room.h"
#include "../platform.h"
bool framepace_loading_ui(void);
bool framepace_loading_black(void);
bool framepace_title_ui(void);
#ifndef SW_METAL
uint64_t vk_imgui_texture_rgba(const void *rgba, int w, int h);
void vk_imgui_texture_free(uint64_t tex);
#endif
}

namespace {

std::atomic<const char *> g_line{nullptr};    // the restart's line (string literals, or the room's notice: kept there)
std::atomic<uint64_t> g_restart_ns{0};        // when the black began to come for it
std::atomic<bool> g_boot{false};              // the restart is under way
float g_alpha, g_words;                       // over the game: the black, the logo and line on it (0-1)
uint64_t g_last_ns, g_hold_ns, g_boot_ns;
bool g_seen_black;
std::atomic<bool> g_starting{false};          // from the title screen to the loading screen
std::atomic<bool> g_waiting{false};  // (a guest: the host is loading his world)
std::atomic<uint64_t> g_start_ns{0}, g_title_ns{0};
const char *g_said = "Loading the map...";
std::vector<uint8_t> g_px;                    // the logo, kept from the first time
int g_pw, g_ph;
uint64_t g_tex[2];                            // the overlay's, the boot picture's
ImFont *g_boot_font;

bool on(void) {
    static int v = -1;
    if (v < 0) v = !(getenv("SAVAGEWIND_COOP_ROOM_SCREEN") && !strcmp(getenv("SAVAGEWIND_COOP_ROOM_SCREEN"), "0"));
    return v == 1;
}

uint64_t logo(int ctx) {
#ifndef SW_METAL
    if (!g_tex[ctx]) {
        static bool tried;
        if (g_px.empty() && !tried && g_romfs_dir) {
            tried = true;
            const uint8_t *b;
            size_t n;
            if (uint8_t *arc = game_layout_bntx("Pack/Bootup.pack", "Layout/Common.sblarc", &b, &n)) room_screen_logo(b, n), free(arc);
        }
        if (!g_px.empty()) g_tex[ctx] = vk_imgui_texture_rgba(g_px.data(), g_pw, g_ph);
    }
#endif
    return g_tex[ctx];
}

ImU32 gold(float a) { return IM_COL32(255, 252, 198, (int)(255 * fmaxf(0, fminf(1, a)))); }

// a: the black, words: what is on it; t: seconds, for what moves
void paint(ImDrawList *dl, float W, float H, float a, float words, const char *line, double t, int ctx, ImFont *font) {
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, (int)(255 * fmaxf(0, fminf(1, a)))));
    if (words <= 0) return;
    float s = fminf(W / 1280, H / 720), cx = W / 2, top = H / 2 - 190 * s;
    if (uint64_t id = logo(ctx)) {  // dim, with a light passing over it from left to right
        const float w = 360 * s, h = w * g_ph / g_pw, x0 = cx - w / 2;
        const int n = 48;
        float at = (float)fmod(t / 2.6, 1.0) * 1.7f - .35f;
        for (int i = 0; i < n; i++) {
            float u0 = (float)i / n, u1 = (float)(i + 1) / n, d = ((u0 + u1) / 2 - at) / .16f;
            dl->AddImage((ImTextureID)id, ImVec2(x0 + w * u0, top), ImVec2(x0 + w * u1, top + h), ImVec2(u0, 0), ImVec2(u1, 1),
                         gold(words * (.34f + .62f * expf(-d * d))));
        }
    }
    float y = top + 257 * s + 52 * s;
    if (font && line && *line) {
        float fs = 27 * s;
        ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0, line), p(floorf(cx - ts.x / 2), floorf(y - ts.y / 2));
        int v0 = dl->VtxBuffer.Size;
        dl->AddText(font, fs, p, gold(words * .95f), line);
        for (int i = v0; i < dl->VtxBuffer.Size; i++) dl->VtxBuffer[i].pos.x += (y - dl->VtxBuffer[i].pos.y) * .18f;  // (the menus' slant)
    }
    for (int i = 0; i < 6; i++) {  // the dots, lit one after the other
        float d = (float)fmod(t * 5 - i + 60, 6.0), k = fmaxf(.16f, 1 - d / 3.2f);
        dl->AddCircleFilled(ImVec2(cx + (i - 2.5f) * 17 * s, y + 42 * s), 3.4f * s, gold(words * k), 16);
    }
}

}  // namespace

void room_screen_logo(const uint8_t *bntx, size_t n) {
    if (g_px.empty()) g_px = game_bntx_rgba(bntx, n, "Logo2D_00", &g_pw, &g_ph);
}

void room_screen_restart(const char *line) {
    if (!on()) return;
    g_line = line && *line ? line : "Loading...";
    g_restart_ns = plat_now_ns();
}
bool room_screen_restarting(void) { return g_restart_ns.load() != 0; }

void room_screen_rebooted(void) {
    g_boot = g_restart_ns.exchange(0) != 0;
    g_boot_ns = plat_now_ns();
    g_alpha = g_words = 0, g_seen_black = false, g_starting = false, g_waiting = false;
}
void room_screen_start(void) {
    if (!on()) return;
    g_start_ns = g_title_ns = plat_now_ns();
    g_starting = true, g_waiting = false;
}
void room_screen_wait(void) { if (on()) g_waiting = true; }
bool room_screen_starting(void) { return g_starting || g_waiting; }
bool room_screen_boot(void) { return g_boot; }
void room_screen_boot_closed(void) {
#ifndef SW_METAL
    if (g_tex[1]) vk_imgui_texture_free(g_tex[1]);
#endif
    g_tex[1] = 0, g_boot_font = nullptr, g_boot = false;
}

bool room_screen_pending(void) {
    if (!on()) return false;
    uint64_t now = plat_now_ns();
    float dt = g_last_ns ? fminf((float)((now - g_last_ns) / 1e9), .1f) : 0;
    g_last_ns = now;
    bool want = false, at_once = false;
    if (g_restart_ns.load()) {
        want = true, g_said = g_line.load();
    } else if (coop_room_saving()) {
        want = true, g_said = "Saving before you leave...";
    } else if (coop_room_in_save()) {
        // the game's black comes over its picture first (then ours is on at once: nothing of its loading screen
        // shows), and goes again at the end: ours goes with it
        bool ui = framepace_loading_ui(), black = framepace_loading_black();
        static int was = -1;
        if (int st = ui + 2 * black; st != was) {
            was = st;
            fprintf(stderr, "[room-screen] loading %d, covered %d (ours %.2f)\n", ui, black, g_alpha);
        }
        if (g_starting) {
            if (framepace_title_ui()) g_title_ns = now;
            // (a new game has no loading screen: its first scene begins; or the menus were not got through)
            if (ui || now - g_title_ns.load() > 1500000000ull || now - g_start_ns.load() > 20000000000ull) g_starting = false;
        }
        if (!ui) g_seen_black = false;
        else if (black) g_seen_black = true;
        want = ui && (black || !g_seen_black), at_once = black;
        if (g_starting || g_waiting) want = true;
        if (want) g_said = g_waiting ? "The host is loading the map..." : "Loading the map...";
    }
    if (want) g_hold_ns = now;
    else if (g_alpha > 0 && now - g_hold_ns < 150000000ull) want = true;  // (from one reason to the next: no flicker)
    float in = 1000.f / ROOM_SCREEN_FADE_MS * 1.25f;
    if (want) g_alpha = at_once ? 1 : fminf(1, g_alpha + dt * in), g_words = fminf(1, g_words + dt * (g_alpha > .5f ? 3.f : 1.5f));
    else g_alpha = fmaxf(0, g_alpha - dt / .7f), g_words = fmaxf(0, fminf(g_alpha, g_words - dt / .45f));
    return g_alpha > 0;
}

void room_screen_draw(ImDrawList *dl, float w, float h) {
    if (g_alpha <= 0) return;
    float a = g_alpha * g_alpha * (3 - 2 * g_alpha);
    paint(dl, w, h, a, fminf(g_words, a), tr(g_said), plat_now_ns() / 1e9, 0, coop_lobby_font() ? coop_lobby_font() : ImGui::GetFont());
}

void room_screen_boot_font(ImFontAtlas *atlas) {
    if (!g_boot || !g_romfs_dir) return;
    std::vector<unsigned> chars;
    for (unsigned c = 32; c < 127; c++) chars.push_back(c);
    for (unsigned c = 0xa0; c <= 0xff; c++) chars.push_back(c);
    for (unsigned c : {0x2019u, 0x2026u, 0x0152u, 0x0153u}) chars.push_back(c);
    static const char *const font[] = {"Normal_00.bffnt"};
    game_fonts_add(atlas, font, 1, chars.data(), (int)chars.size(), &g_boot_font);
    game_fonts_fill(atlas);
}

bool room_screen_boot_draw(ImDrawList *dl, float w, float h, ImFont *font) {
    if (!g_boot) return false;
    uint64_t now = plat_now_ns();
    paint(dl, w, h, 1, 1, tr(g_line.load()), now / 1e9, 1, g_boot_font ? g_boot_font : font);
    return true;
}
