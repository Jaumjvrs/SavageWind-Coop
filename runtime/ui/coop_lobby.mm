// (LOBBYUI, user 2026-12-21; tabs 2026-12-22) The co-op screen, in the game's own menus' look: everything co-op is
// here (the settings window has no Co-op page any more). The pause menu's parts are used as its layouts have them -
// Layout/Common.sblarc PauseMenuInfo_00 (the header with its neighbours and L / R), PaCategoryBtnS_00 (the icons),
// PaOptionSlideBtn_00 / PaOptionBtn*_00 (the option lines), PaCommonBtnThin_00 (the large buttons), PaBoxedCursor_00
// and Nt_CursorS_00 (the cursor), PaGuideKeyNormal_00 (the hints) - on its 1280x720 plane. What the lines are and do
// comes from the co-op rows (coop_menu.mm).
//
// The pictures come from the player's own game files when the screen first shows (nothing of the game is shipped):
// Pack/Title.pack > Layout/Title.sblarc and Pack/Bootup.pack > Layout/Common.sblarc, timg/__Combined.bntx (Switch
// block-linear textures: RGBA8, R8, BC1, BC3, BC4). The letters are the game's Normal_00, the buttons its External_00.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <atomic>
#include <string>
#include <vector>

#include <SDL3/SDL_scancode.h>

#include "imgui.h"
#include "imgui_internal.h"  // (ImTextCharFromUtf8)
#include "coop_lobby.h"
#include "coop_menu.h"
#include "game_pics.h"
#include "i18n.h"
#include "link_view.h"
#include "quick_hint_font.h"
#include "room_screen.h"

extern "C" {
#include "../rt.h"  // (g_romfs_dir)
#include "../settings.h"
#include "../coop_net.h"
#include "../coop_room.h"
#include "../coop_saves.h"
#include "../imageload.h"
#include "../save_pictures.h"
#include "../services/save_profiles.h"
#include "../coop_upnp.h"
#include "../input_bind.h"
#include "../services/archive.h"
#include "../nvn/tegra.h"
#ifndef SW_METAL
uint64_t vk_imgui_texture_rgba(const void *rgba, int w, int h);  // runtime/nvn/vulkan/imgui_glue.cpp
void vk_imgui_texture_free(uint64_t tex);
bool vk_imgui_texture_update(uint64_t tex, const void *rgba, int w, int h);
#endif
int coop_menu_row_id(const char *key);  // coop_menu.mm (LOBBYUI)
const char *coop_menu_error_text(void);
void menu_keyboard_begin(const char *title, const char *initial, int max_len);  // menu.mm
int menu_keyboard_poll(char *out, int cap);
bool framepace_title_ui(void);
}
void coop_party_paint(ImDrawList *dl, const CoopPartyRow *rows, int n, float ix, float iy, float px, int own_rows);  // menu.mm
ImFont *coop_name_font(const char *text);

namespace {

// ---- the game's pictures --------------------------------------------------------------------------------------
struct Tex {
    ImTextureID id = 0;
    int w = 0, h = 0;
};
enum { T_BLUR, T_EYE, T_EYE_GLOW, T_GLOW, T_BOX, T_BOX_LINE, T_CURSOR, T_ARROW, T_ARROW_GLOW, T_CHEVRON, T_TRI, T_FRAME, T_CHECK, T_CLOCK,
       T_I_ROOM, T_I_NET, T_I_PLAYER, T_I_MARKS, T_I_RULES, T_I_VOICE, T_I_SPLIT, T_I_DISH, T_HEART, T_TEMP, T_FOVY, T_VIEW, T_COUNT };
Tex g_tex[T_COUNT];
bool g_tex_tried;

// The title screen's landscape with Link over it, out of focus (the Options screen's way with what is behind it)
void blur_background(const uint8_t *b, size_t bn) {
    int w = 0, h = 0, w2 = 0, h2 = 0;
    std::vector<uint8_t> land = game_bntx_rgba(b, bn, "TitleBGMainA_00", &w, &h), link = game_bntx_rgba(b, bn, "TitleBGMainB_01", &w2, &h2);
    if (land.empty()) return;
    const int bw = 160, bh = 90;
    std::vector<float> a((size_t)bw * bh * 3), t = a;
    for (int y = 0; y < bh; y++)
        for (int x = 0; x < bw; x++) {
            float sum[3] = {0, 0, 0};
            int k = 0;
            for (int j = y * h / bh; j < (y + 1) * h / bh; j += 3)
                for (int i = x * w / bw; i < (x + 1) * w / bw; i += 3, k++) {
                    const uint8_t *p = &land[((size_t)j * w + i) * 4];
                    const uint8_t *q = w2 == w && h2 == h ? &link[((size_t)j * w + i) * 4] : nullptr;
                    float al = q ? q[3] / 255.f : 0;
                    for (int c = 0; c < 3; c++) sum[c] += p[c] * (1 - al) + (q ? q[c] : 0) * al;
                }
            for (int c = 0; c < 3; c++) a[((size_t)y * bw + x) * 3 + c] = sum[c] / (k ? k : 1);
        }
    for (int pass = 0; pass < 6; pass++) {  // (box blurs, across then down)
        bool across = !(pass & 1);
        for (int y = 0; y < bh; y++)
            for (int x = 0; x < bw; x++)
                for (int c = 0; c < 3; c++) {
                    float m = 0;
                    for (int d = -3; d <= 3; d++) {
                        int i = across ? x + d : x, j = across ? y : y + d;
                        i = i < 0 ? 0 : i >= bw ? bw - 1 : i, j = j < 0 ? 0 : j >= bh ? bh - 1 : j;
                        m += a[((size_t)j * bw + i) * 3 + c];
                    }
                    t[((size_t)y * bw + x) * 3 + c] = m / 7;
                }
        a.swap(t);
    }
    std::vector<uint8_t> px((size_t)bw * bh * 4, 255);
    for (int i = 0; i < bw * bh; i++)
        for (int c = 0; c < 3; c++) px[(size_t)i * 4 + c] = (uint8_t)a[(size_t)i * 3 + c];
#ifndef SW_METAL
    g_tex[T_BLUR].id = (ImTextureID)vk_imgui_texture_rgba(px.data(), bw, bh);
    g_tex[T_BLUR].w = bw, g_tex[T_BLUR].h = bh;
#endif
}

void load_textures(void) {
    g_tex_tried = true;
#ifndef SW_METAL
    if (!g_romfs_dir) return;
    static const struct { int slot; const char *name; } want[] = {
        {T_EYE, "IconSheikah_21CSlim"}, {T_EYE_GLOW, "IconSheikah_22CSlim"}, {T_GLOW, "Mask_Glow"},
        {T_BOX, "CornerR3_00"}, {T_BOX_LINE, "CornerLineR2_00"}, {T_CURSOR, "Nt_CursorS_00"}, {T_ARROW, "Nt_ArrowS_02"},
        {T_ARROW_GLOW, "Nt_ArrowSGlow_02"}, {T_CHEVRON, "Nt_Arrow_00"}, {T_TRI, "Nt_Arrow24_00"}, {T_FRAME, "Nt_MsgDecoL_01"},
        {T_CHECK, "Nt_PauseIconCh_03"}, {T_CLOCK, "Nt_ClockIcon_00"},
        {T_I_ROOM, "Nt_PauseIconChL_01"}, {T_I_NET, "Nt_SeekSensorIcon_04"}, {T_I_PLAYER, "Nt_PauseIconL_03"},
        {T_I_MARKS, "Sd_MoveIconDLC_0002"}, {T_I_RULES, "Nt_PauseIconL_00"}, {T_I_VOICE, "Nt_PauseIconChL_04"},
        {T_I_SPLIT, "Nt_ControllerIcon_03"}, {T_I_DISH, "Nt_PauseIconL_05"},
        {T_HEART, "Nt_HeartNew_00"}, {T_TEMP, "Nt_TempCursor_00"}, {T_FOVY, "Nt_MapFovy_00"}};
    int got = 0, all = (int)(sizeof want / sizeof want[0]) + 1;
    const uint8_t *b = nullptr;
    size_t bn = 0;
    if (uint8_t *arc = game_layout_bntx("Pack/Title.pack", "Layout/Title.sblarc", &b, &bn)) {
        blur_background(b, bn);
        got += g_tex[T_BLUR].id != 0;
        free(arc);
    }
    if (uint8_t *arc = game_layout_bntx("Pack/Bootup.pack", "Layout/Common.sblarc", &b, &bn)) {
        room_screen_logo(b, bn);  // (the loading screen's, while the file is open)
        for (const auto &t : want) {
            int w = 0, h = 0;
            std::vector<uint8_t> px = game_bntx_rgba(b, bn, t.name, &w, &h);
            if (px.empty()) {
                fprintf(stderr, "[lobby] picture %s: not found\n", t.name);
                continue;
            }
            g_tex[t.slot].id = (ImTextureID)vk_imgui_texture_rgba(px.data(), w, h);
            g_tex[t.slot].w = w, g_tex[t.slot].h = h;
            got++;
        }
        free(arc);
    }
    fprintf(stderr, "[lobby] %d of %d pictures from the game's files\n", got, all);
#endif
}

// ---- the game's letters ---------------------------------------------------------------------------------------
ImFont *g_font, *g_icons;  // Normal_00; External_00 (the buttons, as the game shows them for the device in use)

// ---- the screen ------------------------------------------------------------------------------------------------
// The tabs: coop_menu.h COOP_TAB_*. Their icons are the pause menu's and the Sheikah Slate's own.
struct TabDef { int tab; const char *name; int icon; };
const TabDef k_tabs[] = {{COOP_TAB_ROOM, "Room", T_I_ROOM},       {COOP_TAB_NET, "Connection", T_I_NET},
                         {COOP_TAB_PLAYER, "Your player", T_I_PLAYER}, {COOP_TAB_MARKS, "Partners", T_I_MARKS},
                         {COOP_TAB_RULES, "Game rules", T_I_RULES}, {COOP_TAB_VOICE, "Voice chat", T_I_VOICE},
                         {COOP_TAB_SPLIT, "Split screen", T_I_SPLIT}, {COOP_TAB_DISH, "Dishes", T_I_DISH}};
constexpr int NTABS = sizeof k_tabs / sizeof k_tabs[0];

enum { A_ROW, A_HOST, A_JOIN, A_READY, A_LEAVE, A_WORLD };
struct Item {
    int act;      // A_ROW: the co-op row `id`; else a large button of this screen
    int id, kind, indent;
    std::string label, value, desc;
    bool off;
};
int g_tab;              // index in k_tabs
int g_sel[NTABS];       // the picked line of each tab
int g_key[NTABS];       // what it is (item_key), to keep it when lines come and go; 0: none yet
bool g_had_ready;
float g_scroll, g_slide;  // the list's scroll (lines), the page's slide when the tab changes (-1..1, going to 0)
int g_kbd_for = -1;     // the row (or A_JOIN | 0x10000) whose text the keyboard is taking
int g_quiet_until;      // (frame) no input: the keyboard's last press isn't ours
ImVec2 g_last_mouse;
std::atomic<unsigned> g_keys{0};  // presses of the player's own keys (coop_lobby_scancode), K_* bits
enum { K_A = 1, K_B = 2, K_L = 4, K_R = 8, K_UP = 16, K_DOWN = 32, K_LEFT = 64, K_RIGHT = 128, K_X = 256, K_Y = 512 };

// Colours: the layouts' - (255, 252, 198) for letters, lines and icons, (0, 72..178, 255) for the Sheikah blue
const ImU32 C_TEXT = IM_COL32(255, 252, 198, 255), C_DIM = IM_COL32(255, 252, 198, 150),
            C_BLUE = IM_COL32(60, 178, 255, 255), C_BAR = IM_COL32(0, 110, 255, 255),
            C_GREEN = IM_COL32(150, 235, 130, 255), C_ORANGE = IM_COL32(255, 178, 0, 255),
            C_RED = IM_COL32(255, 105, 90, 255), C_WHITE = IM_COL32(255, 255, 255, 255);

ImU32 alpha(ImU32 c, float a) {
    int al = (int)(((c >> IM_COL32_A_SHIFT) & 0xff) * a);
    return (c & ~IM_COL32_A_MASK) | ((ImU32)(al < 0 ? 0 : al > 255 ? 255 : al) << IM_COL32_A_SHIFT);
}

struct View {
    ImDrawList *dl;
    float s, ox, oy;  // the game's 1280x720 layout -> the window: x * s + ox
    ImVec2 p(float x, float y) const { return ImVec2(ox + x * s, oy + y * s); }
};

float text_w(const View &v, float size, const char *t) {
    ImFont *f = g_font ? g_font : ImGui::GetFont();
    return f->CalcTextSizeA(size * v.s, FLT_MAX, 0, t).x / v.s;
}
// A text whose middle is at height y; align 0 left, .5 middle, 1 right. True: it was too long for max_w ("...")
bool text(const View &v, float x, float y, float size, ImU32 c, const char *t, float align = 0, float max_w = 0, float tilt = 0) {
    ImFont *f = g_font ? g_font : ImGui::GetFont();
    float fs = size * v.s;
    std::string cut;
    bool was_cut = false;
    if (max_w > 0 && text_w(v, size, t) > max_w) {
        cut = t;
        while (!cut.empty() && text_w(v, size, (cut + "...").c_str()) > max_w) {
            while (!cut.empty() && ((unsigned char)cut.back() & 0xc0) == 0x80) cut.pop_back();
            if (!cut.empty()) cut.pop_back();
        }
        cut += "...";
        t = cut.c_str();
        was_cut = true;
    }
    ImVec2 ts = f->CalcTextSizeA(fs, FLT_MAX, 0, t), at = v.p(x, y);
    at.x = floorf(at.x - ts.x * align), at.y = floorf(at.y - ts.y * .5f);
    int v0 = v.dl->VtxBuffer.Size;
    v.dl->AddText(f, fs, ImVec2(at.x + 1.2f * v.s, at.y + 1.2f * v.s), IM_COL32(0, 0, 0, (int)(150 * ((c >> 24) / 255.f))), t);
    v.dl->AddText(f, fs, at, c, t);
    if (tilt != 0)
        for (int i = v0; i < v.dl->VtxBuffer.Size; i++) {
            ImVec2 &q = v.dl->VtxBuffer[i].pos;
            q.x += (at.y + ts.y * .5f - q.y) * tilt;
        }
    return was_cut;
}
// The slanted letters of the pause menu: its titles, buttons, line names and key guides (.18 in the layouts'
// txt1 panes); the values in the boxes and the paragraphs are upright there too
bool itext(const View &v, float x, float y, float size, ImU32 c, const char *t, float align = 0, float max_w = 0) {
    return text(v, x, y, size, c, t, align, max_w, .18f);
}
// A paragraph from its top, its height
float para(const View &v, float x, float y, float w, float size, ImU32 c, const char *t) {
    ImFont *f = g_font ? g_font : ImGui::GetFont();
    v.dl->AddText(f, size * v.s, v.p(x, y), c, t, nullptr, w * v.s);
    return f->CalcTextSizeA(size * v.s, FLT_MAX, w * v.s, t).y / v.s;
}

// A picture centred on (cx, cy), flipped by a negative width
void image(const View &v, int t, float cx, float cy, float w, float h, ImU32 tint) {
    if (!g_tex[t].id) return;
    bool flip = w < 0;
    w = fabsf(w);
    v.dl->AddImage(g_tex[t].id, v.p(cx - w / 2, cy - h / 2), v.p(cx + w / 2, cy + h / 2), ImVec2(flip ? 1 : 0, 0), ImVec2(flip ? 0 : 1, 1), tint);
}
// ... turned by deg (the layouts' rotation, counter-clockwise)
void image_rot(const View &v, int t, float cx, float cy, float w, float h, float deg, ImU32 tint) {
    if (!g_tex[t].id) return;
    float a = -deg * IM_PI / 180, c = cosf(a), s = sinf(a);
    ImVec2 q[4];
    const float px[4] = {-w / 2, w / 2, w / 2, -w / 2}, py[4] = {-h / 2, -h / 2, h / 2, h / 2};
    for (int i = 0; i < 4; i++) q[i] = v.p(cx + px[i] * c - py[i] * s, cy + px[i] * s + py[i] * c);
    v.dl->AddImageQuad(g_tex[t].id, q[0], q[1], q[2], q[3], ImVec2(0, 0), ImVec2(1, 0), ImVec2(1, 1), ImVec2(0, 1), tint);
}
// A window of the layouts (wnd1): one corner picture, f wide, mirrored to the four corners, its last column and row
// drawn out along the sides; fill: the middle too
void window(const View &v, int t, float x0, float y0, float x1, float y1, float f, ImU32 tint, bool fill = false) {
    if (!g_tex[t].id || (tint >> IM_COL32_A_SHIFT) == 0) return;
    ImTextureID id = g_tex[t].id;
    float eu = 1 - .5f / g_tex[t].w, ev = 1 - .5f / g_tex[t].h;
    auto q = [&](float ax, float ay, float bx, float by, float u0, float v0, float u1, float v1) {
        v.dl->AddImage(id, v.p(ax, ay), v.p(bx, by), ImVec2(u0, v0), ImVec2(u1, v1), tint);
    };
    q(x0, y0, x0 + f, y0 + f, 0, 0, eu, ev), q(x1 - f, y0, x1, y0 + f, eu, 0, 0, ev);
    q(x0, y1 - f, x0 + f, y1, 0, ev, eu, 0), q(x1 - f, y1 - f, x1, y1, eu, ev, 0, 0);
    if (x1 - x0 > 2 * f) q(x0 + f, y0, x1 - f, y0 + f, eu, 0, eu, ev), q(x0 + f, y1 - f, x1 - f, y1, eu, ev, eu, 0);
    if (y1 - y0 > 2 * f) q(x0, y0 + f, x0 + f, y1 - f, 0, ev, eu, ev), q(x1 - f, y0 + f, x1, y1 - f, eu, ev, 0, ev);
    if (fill && x1 - x0 > 2 * f && y1 - y0 > 2 * f) q(x0 + f, y0 + f, x1 - f, y1 - f, eu, ev, eu, ev);
}

// The game's button box (PaOptionBtn_00, PaCommonBtnThin_00): black, a thin line; picked: the glow round it
// (Nt_CursorS_00) and the four corner arrows of the cursor (PaBoxedCursor_00)
void box(const View &v, float x0, float y0, float x1, float y1, bool sel, bool off, float pulse, float a) {
    window(v, T_BOX, x0, y0, x1, y1, 8, alpha(off ? IM_COL32(10, 10, 10, 120) : IM_COL32(0, 0, 0, 200), a), true);
    window(v, T_BOX_LINE, x0, y0, x1, y1, 8, alpha(C_TEXT, (off ? .07f : sel ? .9f : .20f) * a));
    if (!sel) return;
    window(v, T_CURSOR, x0 - 28, y0 - 28, x1 + 28, y1 + 28, 48, alpha(C_TEXT, (.55f + .35f * pulse) * a));
    float d = 1.5f * pulse;
    const struct { float x, y, r; } k[4] = {{x0 + 3 - d, y0 + 3 - d, -135}, {x1 - 3 + d, y0 + 3 - d, -225}, {x0 + 3 - d, y1 - 3 + d, -45}, {x1 - 3 + d, y1 - 3 + d, 45}};
    for (const auto &c : k) {
        image_rot(v, T_ARROW_GLOW, c.x, c.y, 27, 27, c.r, alpha(C_TEXT, .25f * a));
        image_rot(v, T_ARROW, c.x, c.y, 15, 15, c.r, alpha(C_TEXT, a));
    }
}
// The information panel (the pause menu's, right of the pouch): black, the blue bar at its left
void info_panel(const View &v, float x0, float y0, float x1, float y1) {
    v.dl->AddRectFilledMultiColor(v.p(x0, y0), v.p(x1, y1), IM_COL32(0, 0, 0, 190), IM_COL32(0, 0, 0, 120), IM_COL32(0, 0, 0, 120), IM_COL32(0, 0, 0, 190));
    v.dl->AddRectFilled(v.p(x0, y0), v.p(x0 + 3.5f, y1), C_BAR);
    v.dl->AddRectFilledMultiColor(v.p(x0 + 3.5f, y0), v.p(x0 + 26, y1), IM_COL32(0, 90, 255, 70), IM_COL32(0, 90, 255, 0), IM_COL32(0, 90, 255, 0), IM_COL32(0, 90, 255, 70));
}
void hline(const View &v, float x0, float x1, float y, ImU32 c) { v.dl->AddLine(v.p(x0, y), v.p(x1, y), c, fmaxf(1, v.s)); }

// A button's icon as the game draws it (External_00: letters, or the player's own keys), its width; 0xe040 A, e041 B, e042 X, e043 Y, e044 L, e045 R
float key_icon(const View &v, float cx, float cy, float h, unsigned code, ImU32 c = C_TEXT) {
    char t[5] = "";
    ImTextCharToUtf8(t, code);
    if (g_icons && g_icons->FindGlyphNoFallback((ImWchar)code)) {
        ImVec2 ts = g_icons->CalcTextSizeA(h * v.s, FLT_MAX, 0, t), at = v.p(cx, cy);
        v.dl->AddText(g_icons, h * v.s, ImVec2(floorf(at.x - ts.x / 2), floorf(at.y - ts.y / 2)), c, t);
        return ts.x / v.s;
    }
    const char *l = code == 0xe040 ? "A" : code == 0xe041 ? "B" : code == 0xe042 ? "X" : code == 0xe043 ? "Y" : code == 0xe044 ? "L" : "R";
    v.dl->AddCircleFilled(v.p(cx, cy), h * .42f * v.s, c);
    text(v, cx, cy, h * .6f, IM_COL32(20, 20, 20, 255), l, .5f);
    return h;
}

// The title's landscape out of focus, black over it, the pause menu's frame
void backdrop(const View &v, float W, float H) {
    ImDrawList *dl = v.dl;
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(12, 14, 14, 255));
    if (g_tex[T_BLUR].id) {
        float k = fmaxf(W / g_tex[T_BLUR].w, H / g_tex[T_BLUR].h), bw = g_tex[T_BLUR].w * k, bh = g_tex[T_BLUR].h * k;
        dl->AddImage(g_tex[T_BLUR].id, ImVec2((W - bw) * .5f, (H - bh) * .5f), ImVec2((W + bw) * .5f, (H + bh) * .5f));
    }
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 165));
    float fx0 = 48, fx1 = 1232;
    dl->AddRectFilled(v.p(fx0, 92), v.p(fx1, 652), IM_COL32(0, 0, 0, 60));
    window(v, T_FRAME, fx0, 92, fx1, 652, 48, alpha(C_TEXT, .55f));
}
// A word and its button at the foot (PaGuideKeyNormal_00), from the right; *x moves on to the next
void foot_guide(const View &v, float *x, const char *word, unsigned code) {
    key_icon(v, *x - 15, 680, 30, code);
    *x -= 36;
    itext(v, *x, 680, 19, C_TEXT, word, 1);
    *x -= text_w(v, 19, word) + 30;
}

// ... with a key that is the same for everyone (the game has no icon of it)
void foot_guide_key(const View &v, float *x, const char *word, const char *key) {
    float w = fmaxf(30, text_w(v, 15, key) + 14);
    v.dl->AddRectFilled(v.p(*x - w, 668), v.p(*x, 692), C_TEXT, 4 * v.s);
    text(v, *x - w / 2, 680, 15, IM_COL32(20, 20, 20, 255), key, .5f);
    *x -= w + 6;
    itext(v, *x, 680, 19, C_TEXT, word, 1);
    *x -= text_w(v, 19, word) + 30;
}

const CoopMenuRow *row_of(int id) {
    const CoopMenuRow *rows;
    int n = coop_menu_rows(&rows);
    for (int i = 0; i < n; i++)
        if (rows[i].id == id) return &rows[i];
    return nullptr;
}

// A guest on the way in: the host hasn't answered, or his world isn't here yet (then the game starts again in it)
bool connecting(void) { return coop_menu_lobby() && coop_room_active() && !coop_room_in_save(); }
bool away(const CoopLobbyEntry &e) { return !e.me && (e.age_s < 0 || e.age_s > 5); }

// The host's address as typed: his port stays with it ("host:port"), our own room's port is another matter
std::string host_shown(void) {
    std::string h = g_settings.coop_host;
    if (h.empty()) return h;
    if (h.find(':') == std::string::npos && g_settings.coop_port) h += ":" + std::to_string(g_settings.coop_port);
    const std::string def = ":47000";
    if (h.size() > def.size() && !h.compare(h.size() - def.size(), def.size(), def)) h.resize(h.size() - def.size());
    return h;
}

// ---- the multiplayer saves ------------------------------------------------------------------------------------
// (user 2026-12-22) The save is picked in a list like the game's own Load screen (PaDataFileBtn_00: the picture, the
// date over the place): the multiplayer saves, and "New save", which lists what it can begin from - the solo saves, or
// nothing at all.
enum { PICK_OFF, PICK_LIST, PICK_NEW };
enum { P_SAVE, P_NEW, P_SLOT, P_EMPTY };
struct PickItem {
    int kind;
    CoopSaveInfo info;       // P_SAVE: its newest slot; P_SLOT
    std::string name;        // P_SAVE: the profile
    bool has = false, played = false;  // info is there; play is read
    int64_t play = -1;
};
int g_pick = PICK_OFF, g_pick_sel;
bool g_pick_host;            // "Create a room" opened it: the room starts with what is picked
float g_pick_scroll;
bool g_ask;                  // "Delete this save?" is up, its cursor on Cancel or Delete
int g_ask_sel;
float g_ask_in;
std::string g_pick_msg;      // why the last change didn't happen, until the cursor moves
enum { KBD_RENAME = 0x20000 };
std::vector<PickItem> g_picks;
struct Shot { std::string dir; int64_t saved; Tex tex; bool fine; };
std::vector<Shot> g_shots;   // the pictures of the slots, for the list: read one a frame
Shot g_big;                  // the picked one, large

// w x h resampled (Lanczos, 3 lobes), then its edges a little stronger: the game's own small picture, shown large
std::vector<uint8_t> enlarge(const uint8_t *px, int w, int h, int ow, int oh) {
    auto lanczos = [](float x) {
        x = fabsf(x);
        if (x < 1e-4f) return 1.f;
        if (x >= 3) return 0.f;
        float a = IM_PI * x;
        return 3 * sinf(a) * sinf(a / 3) / (a * a);
    };
    auto pass = [&](const std::vector<float> &in, int iw, int ih, int on, bool across) {
        int n = across ? iw : ih, other = across ? ih : iw;
        std::vector<float> out((size_t)on * other * 3);
        for (int o = 0; o < on; o++) {
            float c = (o + .5f) * n / on - .5f, k[6], sum = 0;
            int first = (int)floorf(c) - 2, at[6];
            for (int i = 0; i < 6; i++) k[i] = lanczos(c - (first + i)), sum += k[i], at[i] = first + i < 0 ? 0 : first + i >= n ? n - 1 : first + i;
            for (int j = 0; j < other; j++)
                for (int ch = 0; ch < 3; ch++) {
                    float t = 0;
                    for (int i = 0; i < 6; i++) t += k[i] * in[(across ? (size_t)j * iw + at[i] : (size_t)at[i] * iw + j) * 3 + ch];
                    out[(across ? (size_t)j * on + o : (size_t)o * other + j) * 3 + ch] = t / sum;
                }
        }
        return out;
    };
    std::vector<float> f((size_t)w * h * 3);
    for (int i = 0; i < w * h; i++)
        for (int c = 0; c < 3; c++) f[(size_t)i * 3 + c] = px[i * 4 + c];
    f = pass(pass(f, w, h, ow, true), ow, h, oh, false);
    std::vector<uint8_t> out((size_t)ow * oh * 4, 255);
    int r = ow / w > 1 ? ow / w / 2 : 1;
    for (int y = 0; y < oh; y++)
        for (int x = 0; x < ow; x++)
            for (int c = 0; c < 3; c++) {
                auto at = [&](int i, int j) { return f[((size_t)(j < 0 ? 0 : j >= oh ? oh - 1 : j) * ow + (i < 0 ? 0 : i >= ow ? ow - 1 : i)) * 3 + c]; };
                float m = at(x, y), b = (at(x - r, y) + at(x + r, y) + at(x, y - r) + at(x, y + r)) / 4, t = m + .55f * (m - b);
                out[((size_t)y * ow + x) * 4 + c] = (uint8_t)(t < 0 ? 0 : t > 255 ? 255 : t + .5f);
            }
    return out;
}

// A slot's picture: the large one kept when it was saved (save_pictures.h), else the game's own 256x144
void view_load(void) {  // a view of the game's album, for a world with no picture
#ifndef SW_METAL
    if (!g_tex[T_VIEW].id && !g_tex[T_VIEW].w && g_romfs_dir) {  // (no sharp one yet: a view of the game's album)
        std::string path = std::string(g_romfs_dir) + "/UI/Album/pict_005.jpg";
        int w = 0, h = 0;
        unsigned char *px = rt_image_rgba(path.c_str(), &w, &h);
        if (px) g_tex[T_VIEW].id = (ImTextureID)vk_imgui_texture_rgba(px, w, h), rt_image_free(px);
        g_tex[T_VIEW].w = px ? w : 1, g_tex[T_VIEW].h = h;
    }
#endif
}
void shot_load(Shot *p, const CoopSaveInfo &s, bool big) {
#ifndef SW_METAL
    char pic[1300];
    if (!coop_saves_picture(&s, pic, sizeof pic)) return;
    std::string path = pic;
    char fine[1400];
    int w = 0, h = 0;
    p->fine = save_picture_find(path.c_str(), fine, sizeof fine) && rt_image_info(fine, &w, &h) && w <= 4096 && h <= 4096;
    if (!p->fine && !(rt_image_info(path.c_str(), &w, &h) && w > 0 && h > 0 && w <= 2048 && h <= 2048)) return;
    unsigned char *px = rt_image_rgba(p->fine ? fine : path.c_str(), &w, &h);
    if (!px) return;
    int q = big ? 1 : w / 480;  // (the list's: small ones, each texel the mean of what it covers)
    if (big && w < 640) {
        std::vector<uint8_t> o = enlarge(px, w, h, w * 4, h * 4);
        p->tex.id = (ImTextureID)vk_imgui_texture_rgba(o.data(), w * 4, h * 4), p->tex.w = w * 4, p->tex.h = h * 4;
    } else if (q > 1) {
        int ow = w / q, oh = h / q;
        std::vector<uint8_t> o((size_t)ow * oh * 4, 255);
        for (int y = 0; y < oh; y++)
            for (int x = 0; x < ow; x++)
                for (int c = 0; c < 3; c++) {
                    unsigned t = 0;
                    for (int j = 0; j < q; j++)
                        for (int i = 0; i < q; i++) t += px[((size_t)(y * q + j) * w + x * q + i) * 4 + c];
                    o[((size_t)y * ow + x) * 4 + c] = (uint8_t)(t / (q * q));
                }
        p->tex.id = (ImTextureID)vk_imgui_texture_rgba(o.data(), ow, oh), p->tex.w = ow, p->tex.h = oh;
    } else {
        p->tex.id = (ImTextureID)vk_imgui_texture_rgba(px, w, h), p->tex.w = w, p->tex.h = h;
    }
    rt_image_free(px);
#endif
}
void big_drop(void) {
#ifndef SW_METAL
    if (g_big.tex.id) vk_imgui_texture_free((uint64_t)g_big.tex.id);
#endif
    g_big = Shot{};
}
const Tex *big_shot(const CoopSaveInfo &s, bool *fine = nullptr) {
    if (g_big.saved != s.saved || g_big.dir != s.dir) {
        big_drop();
        g_big.dir = s.dir, g_big.saved = s.saved;
        shot_load(&g_big, s, true);
    }
    if (fine) *fine = g_big.fine;
    return g_big.tex.id ? &g_big.tex : nullptr;
}

const Tex *shot_of(const CoopSaveInfo &s, bool *may_load) {
    for (const Shot &p : g_shots)
        if (p.saved == s.saved && p.dir == s.dir) return p.tex.id ? &p.tex : nullptr;
    if (!*may_load) return nullptr;
    *may_load = false;
    Shot p{s.dir, s.saved, {}, false};
    shot_load(&p, s, false);
    g_shots.push_back(p);
    return g_shots.back().tex.id ? &g_shots.back().tex : nullptr;
}

void pick_close(void) {
#ifndef SW_METAL
    for (Shot &p : g_shots)
        if (p.tex.id) vk_imgui_texture_free((uint64_t)p.tex.id);
#endif
    big_drop();
    g_shots.clear(), g_picks.clear();
    g_pick = PICK_OFF;
    g_quiet_until = ImGui::GetFrameCount() + 1;
}

void pick_open(int page, bool host) {
    static CoopSaveInfo s[COOP_SAVE_SLOTS];
    g_pick = page, g_pick_host = host, g_pick_sel = 0, g_pick_scroll = 0, g_ask = false;
    g_picks.clear();
    const char *now = "";
    int what = coop_menu_room_picked(&now);
    if (page == PICK_LIST) {
        char (*names)[40];
        int n = coop_menu_room_saves(&names);
        for (int i = 0; i < n; i++) {
            PickItem p{P_SAVE, {}, names[i]};
            if (coop_saves_slots(names[i], s, COOP_SAVE_SLOTS) > 0) p.info = s[0], p.has = true;
            if (what == COOP_PICK_SAVE && p.name == now) g_pick_sel = (int)g_picks.size();
            g_picks.push_back(p);
        }
        if (what > COOP_PICK_SAVE) g_pick_sel = n;
        g_picks.push_back({P_NEW, {}, ""});
    } else {
        char solo[SP_NAME_MAX + 1];
        sp_active(NULL, solo, sizeof solo);
        int n = coop_saves_slots(solo, s, COOP_SAVE_SLOTS);
        for (int i = 0; i < n; i++) {
            PickItem p{P_SLOT, s[i], ""};
            p.has = true;
            if (what == COOP_PICK_COPY && !strcmp(s[i].slot, now)) g_pick_sel = i;
            g_picks.push_back(p);
        }
        if (what == COOP_PICK_EMPTY) g_pick_sel = n;
        g_picks.push_back({P_EMPTY, {}, ""});
    }
}

// The list again after a change, the cursor on that save (or the line it was on)
void pick_again(const std::string &name, int line) {
    char (*names)[40];
    coop_menu_setup(64);
    pick_open(coop_menu_room_saves(&names) > 0 ? PICK_LIST : PICK_NEW, g_pick_host);
    int n = (int)g_picks.size();
    g_pick_sel = line < 0 ? 0 : line >= n ? n - 1 : line;
    for (int i = 0; i < n && !name.empty(); i++)
        if (g_picks[i].kind == P_SAVE && g_picks[i].name == name) g_pick_sel = i;
    g_quiet_until = ImGui::GetFrameCount() + 2;
}
void pick_rename(const char *typed) {
    if (!g_pick || g_pick_sel >= (int)g_picks.size() || g_picks[g_pick_sel].kind != P_SAVE) return;
    const std::string old = g_picks[g_pick_sel].name;
    char to[40];
    const char *now = "";
    bool picked = coop_menu_room_picked(&now) == COOP_PICK_SAVE && old == now;
    coop_room_save_name(typed, to, sizeof to);
    const char *no = coop_room_save_rename(old.c_str(), to);
    if (!no) {
        pick_again(to, g_pick_sel);
        if (picked) coop_menu_room_pick(COOP_PICK_SAVE, to);
    }
    g_pick_msg = no ? no : "";
}
void pick_delete(void) {
    const std::string name = g_picks[g_pick_sel].name;
    const char *no = coop_room_save_delete(name.c_str());
    if (!no) pick_again("", g_pick_sel);
    g_pick_msg = no ? no : "";
}

void start_room(void) {
    g_settings.coop_mode = COOP_MODE_HOST;
    settings_save();
    coop_menu_press(coop_menu_row_id("start"));
}

void pick_take(void) {
    const PickItem p = g_picks[g_pick_sel];
    if (p.kind == P_NEW) {
        pick_open(PICK_NEW, g_pick_host);
        return;
    }
    if (p.kind == P_SAVE) coop_menu_room_pick(COOP_PICK_SAVE, p.name.c_str());
    else coop_menu_room_pick(p.kind == P_SLOT ? COOP_PICK_COPY : COOP_PICK_EMPTY, p.kind == P_SLOT ? p.info.slot : "");
    bool go = g_pick_host;
    pick_close();
    if (go) start_room();
}
void pick_back(void) {
    char (*names)[40];
    if (g_pick == PICK_NEW && coop_menu_room_saves(&names) > 0) {
        pick_open(PICK_LIST, g_pick_host);
        for (int i = 0; i < (int)g_picks.size(); i++)
            if (g_picks[i].kind == P_NEW) g_pick_sel = i;
    } else {
        pick_close();
    }
}

std::string date_of(int64_t t) {  // (the Load list's: day, month, year, time)
    time_t tt = (time_t)t;
    struct tm *g = gmtime(&tt);  // (the save has the console's local time)
    char b[48] = "";
    if (t > 0 && g) strftime(b, sizeof b, "%d/%m/%Y  %H:%M", g);
    return b;
}
std::string place_of(const PickItem &p) { return p.info.place[0] ? p.info.place : tr("Hyrule"); }

// What the save row says on the Room tab
void save_row(Item &it) {
    static CoopSaveInfo s[COOP_SAVE_SLOTS];
    static std::string key, value, desc;
    const char *now = "";
    int what = coop_menu_room_picked(&now);
    std::string k = std::to_string(what) + ":" + now + ":" + tr("New save");
    static int seen;
    if (k != key || ImGui::GetFrameCount() - seen > 60) {  // (each frame the screen is up: read when it changed)
        char solo[SP_NAME_MAX + 1];
        sp_active(NULL, solo, sizeof solo);
        int n = what == COOP_PICK_SAVE || what == COOP_PICK_COPY ? coop_saves_slots(what == COOP_PICK_SAVE ? now : solo, s, COOP_SAVE_SLOTS) : 0;
        const CoopSaveInfo *f = nullptr;
        for (int i = 0; i < n && !f; i++)
            if (what == COOP_PICK_SAVE || !*now || !strcmp(s[i].slot, now)) f = &s[i];
        std::string at = f && f->place[0] ? f->place : "";
        if (what == COOP_PICK_SAVE) {
            value = !at.empty() ? at : now;
            desc = std::string(now) + (f ? "  -  " + date_of(f->saved) : "");
        } else {
            value = what < 0 ? tr("Pick") : tr("New save");
            desc = what == COOP_PICK_EMPTY ? tr("From the beginning") : !at.empty() ? std::string(tr("From my solo save")) + " : " + at : "";
        }
        if (!desc.empty()) desc += "\n";
        desc += tr("Opens the list of multiplayer saves: pick one, or make a new one.");
        key = k;
    }
    seen = ImGui::GetFrameCount();
    it.kind = COOP_ROW_BUTTON, it.off = false, it.value = value, it.desc = desc;
}

Item row_item(int id, int indent) {
    const CoopMenuRow *r = row_of(id);
    Item it{A_ROW, id, r ? r->kind : COOP_ROW_BUTTON, indent, "", "", "", false};
    if (!r) return it;
    const char *t = coop_menu_title(id);
    it.label = t ? t : tr(r->title);
    const char *d = coop_menu_desc(id);
    it.desc = d ? d : tr(r->desc);
    char typed[128];
    if (coop_menu_text(id, typed, sizeof typed)) {
        it.value = *typed ? typed : tr("None");
    } else if (r->kind == COOP_ROW_CHOICE) {
        int cur = coop_menu_get(id);
        const char *l = coop_menu_label(id, cur < 0 ? 0 : cur);
        it.value = l ? l : "";
        it.off = coop_menu_count(id) <= 1 || coop_menu_off(id, cur < 0 ? 0 : cur);
    } else {
        const char *l = r->kind == COOP_ROW_BUTTON ? coop_menu_label(id, -1) : nullptr;
        it.value = l ? l : "";
        it.off = coop_menu_off(id, 0);
    }
    if (id == coop_menu_room_row()) save_row(it);
    return it;
}

Item world_item(void);  // (lobby_preview.inc)

int item_key(const Item &it) { return (it.act + 1) << 16 | (it.id & 0xffff); }

std::vector<Item> items(int tab, bool lobby) {
    std::vector<Item> b;
    if (tab == COOP_TAB_ROOM) {
        if (!lobby) {
            b.push_back({A_HOST, -1, COOP_ROW_BUTTON, 0, tr("Create a room"), "", tr("Host your multiplayer save: your friends join it."), false});
            std::string h = host_shown(), d = tr("Type the host's address (IP or name), then join their game.");
            if (!h.empty() && !coop_menu_steam()) d += std::string("\n") + tr("Last address") + " : " + h;
            b.push_back({A_JOIN, -1, COOP_ROW_BUTTON, 0, tr("Join a room"), "", d, false});
        } else if (coop_room_active() && !coop_room_open() && !connecting()) {  // (once the room is open, everyone plays)
            b.push_back({A_READY, -1, COOP_ROW_BUTTON, 0, coop_room_ready() ? tr("I'm not ready any more") : tr("I'm ready"), "",
                         tr("When everyone is ready, the game starts."), false});
        }
    }
    CoopTabRow rows[48];
    int n = coop_menu_tab_rows(tab, rows, 48);
    if (tab == COOP_TAB_ROOM && lobby && coop_room_active()) b.push_back(world_item());
    for (int i = 0; i < n; i++) b.push_back(row_item(rows[i].id, rows[i].indent));
    if (tab == COOP_TAB_ROOM && lobby) {
        int id = coop_menu_row_id("leave");
        const char *t = coop_menu_title(id), *val = coop_menu_label(id, -1);
        std::string l = t ? t : tr("Leave the room"), vs = val ? val : "";
        if (!vs.empty() && vs == tr("Press A again")) l = tr("Press again to leave");  // (whatever the button is here)
        else if (!vs.empty() && vs != l && vs != tr("Leave") && vs != tr("Stop")) l = vs;
        const CoopMenuRow *r = row_of(id);
        const char *d = coop_menu_desc(id);
        b.push_back({A_LEAVE, id, COOP_ROW_BUTTON, 0, l, "", d ? d : r ? tr(r->desc) : "", coop_menu_off(id, 0)});
    }
    return b;
}

bool tab_on(int i, bool lobby) {
    CoopTabRow r[48];
    return k_tabs[i].tab == COOP_TAB_ROOM || (coop_menu_tab_rows(k_tabs[i].tab, r, 48) > 0 && (k_tabs[i].tab != COOP_TAB_NET || !lobby));
}
int next_tab(int from, int d, bool lobby) {
    for (int k = 0; k < NTABS; k++) {
        from = (from + d + NTABS) % NTABS;
        if (tab_on(from, lobby)) break;
    }
    return from;
}

void step(const Item &it, int d) {  // a choice's next value / a switch
    if (it.act != A_ROW || it.off) return;
    if (it.kind == COOP_ROW_TOGGLE) {
        int want = d == 0 ? !coop_menu_get(it.id) : d < 0;  // ("Yes" is the left one)
        if (want == (coop_menu_get(it.id) != 0)) return;
        coop_menu_set(it.id, want);
    } else if (it.kind == COOP_ROW_CHOICE) {
        int n = coop_menu_count(it.id), was = coop_menu_get(it.id), c = was < 0 ? 0 : was;
        if (n <= 1) return;
        for (int i = 0; i < n; i++) {
            c = (c + (d < 0 ? -1 : 1) + n) % n;
            if (!coop_menu_off(it.id, c)) break;
        }
        if (c == was) return;
        coop_menu_set(it.id, c);
    } else {
        return;
    }
    settings_save();
}

void activate(const Item &it) {
    if (it.off) return;
    char t[128];
    switch (it.act) {
    case A_HOST: {
        const char *name;
        if (coop_menu_room_picked(&name) < 0) pick_open(PICK_NEW, true);  // (no save yet: which one it begins from)
        else start_room();
        return;
    }
    case A_JOIN:
        if (coop_menu_steam()) {  // (the friend picked under Connection)
            g_settings.coop_mode = COOP_MODE_JOIN;
            coop_menu_press(coop_menu_row_id("start"));
            return;
        }
        snprintf(t, sizeof t, "%s", host_shown().c_str());
        menu_keyboard_begin(tr("Host address"), t, 40);
        g_kbd_for = A_JOIN | 0x10000;
        return;
    case A_READY: coop_menu_press(coop_menu_row_id("ready")); return;
    case A_LEAVE: coop_menu_press(it.id); return;
    case A_WORLD: return;  // (made with the room: only shown)
    }
    if (it.id == coop_menu_room_row()) {
        char (*names)[40];
        pick_open(coop_menu_room_saves(&names) > 0 ? PICK_LIST : PICK_NEW, false);
        return;
    }
    if (int max = coop_menu_text(it.id, t, sizeof t)) {
        menu_keyboard_begin(it.label.c_str(), t, max);
        g_kbd_for = it.id;
    } else if (it.kind == COOP_ROW_BUTTON) {
        if (coop_menu_press(it.id) == COOP_PRESS_REOPEN) coop_menu_setup(64);
    } else {
        step(it, it.kind == COOP_ROW_TOGGLE ? 0 : 1);
    }
}

// The keyboard's text, once it is closed
void keyboard_done(void) {
    char t[96];
    int r = menu_keyboard_poll(t, sizeof t);
    if (r == 0) return;
    int act = g_kbd_for;
    g_kbd_for = -1;
    g_quiet_until = ImGui::GetFrameCount() + 3;
    if (r < 0) return;
    char *s = t;
    while (*s == ' ') s++;
    size_t n = strlen(s);
    while (n && s[n - 1] == ' ') s[--n] = 0;
    if (act == KBD_RENAME) {
        if (*s) pick_rename(s);
        return;
    }
    if (act != (A_JOIN | 0x10000)) {
        coop_menu_text_set(act, s);
        return;
    }
    if (!*s) return;
    int port = 47000;
    char *colon = strrchr(s, ':');
    if (colon && strchr(s, ':') == colon) {  // (an IPv4 or a name with its port)
        port = atoi(colon + 1);
        if (port < 1 || port > 65535) port = 47000;
        *colon = 0;
    }
    snprintf(g_settings.coop_host, sizeof g_settings.coop_host, "%s:%d", s, port);
    g_settings.coop_mode = COOP_MODE_JOIN;
    settings_save();
    coop_menu_press(coop_menu_row_id("start"));
}

bool key(ImGuiKey a, ImGuiKey b = ImGuiKey_None, ImGuiKey c = ImGuiKey_None) {
    return ImGui::IsKeyPressed(a, true) || (b != ImGuiKey_None && ImGui::IsKeyPressed(b, true)) ||
           (c != ImGuiKey_None && ImGui::IsKeyPressed(c, true));
}

// The list of saves: 5 of them, the picked one's picture and what it is at the right
// "Delete this save?", as the game's own questions: Cancel first, it can't be taken back
void ask_draw(const View &v, float W, float H, bool input, unsigned ks, bool mouse_moved, float pulse, float dt) {
    g_ask_in = fminf(1, g_ask_in + dt * 5);
    const float a = g_ask_in * g_ask_in * (3 - 2 * g_ask_in), x0 = 360, x1 = 920, y0 = 244 + 10 * (1 - a), y1 = y0 + 236;
    ImDrawList *dl = v.dl;
    const PickItem &p = g_picks[g_pick_sel];
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, (int)(160 * a)));
    dl->AddRectFilled(v.p(x0, y0), v.p(x1, y1), IM_COL32(0, 0, 0, (int)(232 * a)));
    window(v, T_FRAME, x0, y0, x1, y1, 48, alpha(C_TEXT, .8f * a));
    itext(v, 640, y0 + 50, 27, alpha(C_TEXT, a), tr("Delete this save?"), .5f, x1 - x0 - 40);
    hline(v, x0 + 60, x1 - 60, y0 + 76, alpha(C_TEXT, .3f * a));
    std::string what = p.name + (p.has ? "  -  " + place_of(p) : "");
    text(v, 640, y0 + 100, 19, alpha(C_BLUE, a), what.c_str(), .5f, x1 - x0 - 60);
    text(v, 640, y0 + 128, 17, alpha(C_TEXT, .85f * a), tr("Your friends' items in this world go with it."), .5f, x1 - x0 - 60);
    text(v, 640, y0 + 150, 17, alpha(C_TEXT, .85f * a), tr("This can't be undone."), .5f, x1 - x0 - 60);
    const float by0 = y1 - 62, by1 = y1 - 22, bx[2] = {400, 660}, bw = 220;
    const float mx = (ImGui::GetIO().MousePos.x - v.ox) / v.s, my = (ImGui::GetIO().MousePos.y - v.oy) / v.s;
    int hover = -1;
    for (int i = 0; i < 2; i++) {
        if (mx >= bx[i] && mx < bx[i] + bw && my >= by0 && my < by1) hover = i;
        box(v, bx[i], by0, bx[i] + bw, by1, g_ask_sel == i, false, pulse, a);
        itext(v, bx[i] + bw / 2, (by0 + by1) / 2, 21, alpha(i ? C_RED : C_TEXT, a), tr(i ? "Delete" : "Cancel"), .5f, bw - 16);
    }
    if (!input || g_ask_in < .5f) return;
    if (hover >= 0 && mouse_moved) g_ask_sel = hover;
    if ((ks & (K_LEFT | K_RIGHT)) || key(ImGuiKey_GamepadDpadLeft, ImGuiKey_LeftArrow, ImGuiKey_GamepadLStickLeft) ||
        key(ImGuiKey_GamepadDpadRight, ImGuiKey_RightArrow, ImGuiKey_GamepadLStickRight)) g_ask_sel ^= 1;
    bool yes = (ks & K_A) || (hover >= 0 && ImGui::IsMouseClicked(0)) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) ||
               ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) || ImGui::IsKeyPressed(ImGuiKey_Space, false);
    bool no = (ks & K_B) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsMouseClicked(1);
    if (hover >= 0 && ImGui::IsMouseClicked(0)) g_ask_sel = hover;
    if (!yes && !no) return;
    g_ask = false, g_quiet_until = ImGui::GetFrameCount() + 1;
    if (yes && g_ask_sel == 1) pick_delete();
}

void pick_draw(const View &v, float W, float H, bool input, unsigned ks, bool mouse_moved, float pulse, float dt) {
    static float change_x[2][2];  // (the words Rename and Delete at the foot: a click on them does it too)
    const bool asking = g_ask, ask_input = input;
    if (asking) input = false;
    ImDrawList *dl = v.dl;
    ImGuiIO &io = ImGui::GetIO();
    const float lx = 92, lw = 566, ly = 112, lp = 104, bh = 94;
    const int vis = 5;
    float mx = (io.MousePos.x - v.ox) / v.s, my = (io.MousePos.y - v.oy) / v.s;
    if (input) {
        int n = (int)g_picks.size(), &cur = g_pick_sel, hover = -1;
        if (mx >= lx && mx < lx + lw && my >= ly && my < ly + vis * lp) hover = (int)floorf((my - ly) / lp + g_pick_scroll);
        if (hover >= n) hover = -1;
        if (hover >= 0 && mouse_moved) cur = hover;
        if ((ks & K_UP) || key(ImGuiKey_GamepadDpadUp, ImGuiKey_UpArrow, ImGuiKey_GamepadLStickUp)) cur = (cur + n - 1) % n;
        if ((ks & K_DOWN) || key(ImGuiKey_GamepadDpadDown, ImGuiKey_DownArrow, ImGuiKey_GamepadLStickDown)) cur = (cur + 1) % n;
        if (io.MouseWheel != 0) cur = cur - (int)(io.MouseWheel > 0 ? ceilf(io.MouseWheel) : floorf(io.MouseWheel)), cur = cur < 0 ? 0 : cur >= n ? n - 1 : cur;
        bool a = (ks & K_A) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                 ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) || ImGui::IsKeyPressed(ImGuiKey_Space, false);
        bool b = (ks & K_B) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsMouseClicked(1);
        static int msg_at;
        if (g_pick_msg.empty()) msg_at = cur;
        else if (cur != msg_at) g_pick_msg.clear();
        const bool own = g_picks[cur].kind == P_SAVE, foot = ImGui::IsMouseClicked(0) && my >= 662 && my < 700;
        if (own && ((ks & K_X) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false) ||
                    (foot && mx >= change_x[0][0] && mx < change_x[0][1]))) {
            g_pick_msg.clear();
            menu_keyboard_begin(tr("Name of the save"), g_picks[cur].name.c_str(), SP_NAME_MAX);
            g_kbd_for = KBD_RENAME;
        } else if (own && ((ks & K_Y) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false) ||
                           (foot && mx >= change_x[1][0] && mx < change_x[1][1]))) {
            g_pick_msg.clear();
            g_ask = true, g_ask_sel = 0, g_ask_in = 0;
        } else if (a || (ImGui::IsMouseClicked(0) && hover >= 0 && hover == cur)) pick_take();
        else if (b) pick_back();
        if (!g_pick) return;  // (picked: the co-op screen is drawn, this very frame)
    }
    int n = (int)g_picks.size(), cur = g_pick_sel;
    float max_scroll = n > vis ? (float)(n - vis) : 0, want = g_pick_scroll;
    if (cur < want + 1) want = cur - 1.f;
    if (cur > want + vis - 2) want = cur - vis + 2.f;
    want = floorf(fmaxf(0, fminf(want, max_scroll)) + .5f);
    g_pick_scroll += (want - g_pick_scroll) * fminf(1, dt * 16);
    if (fabsf(want - g_pick_scroll) < .01f) g_pick_scroll = want;

    backdrop(v, W, H);
    itext(v, 640, 52, 32, C_TEXT, tr(g_pick == PICK_NEW ? "New save" : "Multiplayer save"), .5f);
    image(v, T_I_ROOM, 78, 50, 58, 58, C_TEXT);
    itext(v, 112, 52, 21, C_TEXT, tr("Multiplayer"));

    bool may_load = true;
    dl->PushClipRect(v.p(0, ly - 8), v.p(690, ly + vis * lp + 2), true);
    for (int i = 0; i < n; i++) {
        const PickItem &p = g_picks[i];
        float y0 = ly + (i - g_pick_scroll) * lp, y1 = y0 + bh, cy = (y0 + y1) / 2, x0 = lx, x1 = lx + lw;
        if (y1 < ly - lp || y0 > ly + vis * lp) continue;
        float a = y0 < ly - 1 ? fmaxf(0, 1 - (ly - y0) / lp) : y0 > ly + (vis - 1) * lp + 1 ? fmaxf(0, 1 - (y0 - ly - (vis - 1) * lp) / lp) : 1;
        bool sel = i == cur;
        box(v, x0, y0, x1, y1, sel, false, pulse, a);
        const float px0 = x0 + 7, py0 = y0 + 7, pw = 142, ph = 80, tx = px0 + pw + 22, tw = x1 - tx - 16;
        dl->AddRectFilled(v.p(px0, py0), v.p(px0 + pw, py0 + ph), alpha(IM_COL32(24, 26, 24, 255), a));
        const Tex *t = p.has ? shot_of(p.info, &may_load) : nullptr;
        if (t) dl->AddImage(t->id, v.p(px0, py0), v.p(px0 + pw, py0 + ph), ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, (int)(255 * a)));
        else if (p.kind == P_NEW) {
            dl->AddRectFilled(v.p(px0 + pw / 2 - 15, cy - 1.5f), v.p(px0 + pw / 2 + 15, cy + 1.5f), alpha(C_TEXT, a));
            dl->AddRectFilled(v.p(px0 + pw / 2 - 1.5f, cy - 15), v.p(px0 + pw / 2 + 1.5f, cy + 15), alpha(C_TEXT, a));
        } else image(v, T_EYE, px0 + pw / 2, cy, 52, 52, alpha(C_TEXT, .7f * a));
        if (p.kind == P_NEW || p.kind == P_EMPTY) {
            itext(v, tx, cy - 13, 24, alpha(C_TEXT, a), tr(p.kind == P_NEW ? "New save" : "From the beginning"), 0, tw);
            text(v, tx, cy + 17, 16, alpha(C_DIM, a), tr(p.kind == P_NEW ? "From a solo save, or from the beginning" : "A new adventure, for everyone"), 0, tw);
            continue;
        }
        itext(v, tx, y0 + 21, 17, alpha(C_TEXT, .8f * a), p.has ? date_of(p.info.saved).c_str() : "", 0, tw);
        std::string tag = p.kind == P_SAVE ? p.name : p.info.autosave ? tr("Autosave") : "";
        if (p.info.hard) tag += (tag.empty() ? "" : "  -  ") + std::string(tr("Master Mode"));
        itext(v, tx, y0 + 49, 24, alpha(C_TEXT, a), p.has ? place_of(p).c_str() : tr("Not played yet"), 0, tw);
        text(v, tx, y0 + 75, 15, alpha(p.kind == P_SAVE ? C_BLUE : C_DIM, a), tag.c_str(), 0, tw);
    }
    dl->PopClipRect();
    if (max_scroll > 0) {
        float sy0 = ly + 4, sh = vis * lp - 18, h = sh * vis / n, by = sy0 + (sh - h) * (g_pick_scroll / max_scroll);
        dl->AddRectFilled(v.p(70, sy0), v.p(74, sy0 + sh), IM_COL32(0, 0, 0, 150), 2 * v.s);
        dl->AddRectFilled(v.p(70, by), v.p(74, by + h), alpha(C_TEXT, .8f), 2 * v.s);
    }

    // ---- the picked one
    PickItem &p = g_picks[cur];
    const float rx0 = 700, rx1 = 1200, iy0 = 114, iy1 = iy0 + 281;
    dl->AddRectFilled(v.p(rx0, iy0), v.p(rx1, iy1), IM_COL32(0, 0, 0, 170));
    const Tex *t = p.has ? big_shot(p.info) : nullptr;
    if (t) dl->AddImage(t->id, v.p(rx0, iy0), v.p(rx1, iy1));
    else if (p.has && (view_load(), g_tex[T_VIEW].id)) dl->AddImage(g_tex[T_VIEW].id, v.p(rx0, iy0), v.p(rx1, iy1));
    else image(v, p.kind == P_NEW ? T_I_ROOM : T_EYE, (rx0 + rx1) / 2, (iy0 + iy1) / 2, 130, 130, alpha(C_TEXT, .55f));
    window(v, T_BOX_LINE, rx0, iy0, rx1, iy1, 8, alpha(C_TEXT, .35f));
    float y0 = iy1 + 14, y1 = 632;
    info_panel(v, rx0, y0, rx1, y1);
    std::string head = p.kind == P_NEW ? tr("New save") : p.kind == P_EMPTY ? tr("From the beginning") : p.has ? place_of(p) : p.name;
    itext(v, rx0 + 20, y0 + 25, 24, C_TEXT, head.c_str(), 0, rx1 - rx0 - 40);
    hline(v, rx0 + 16, rx1 - 14, y0 + 47, alpha(C_TEXT, .35f));
    float y = y0 + 66;
    if (p.has) {
        if (!p.played) p.play = coop_saves_play_seconds(&p.info), p.played = true;
        auto line = [&](const char *label, const std::string &val) {
            if (val.empty()) return;
            text(v, rx0 + 20, y, 17, C_DIM, label);
            text(v, rx1 - 20, y, 18, C_TEXT, val.c_str(), 1, 300);
            y += 26;
        };
        line(tr("Region"), p.info.region);
        line(tr("Last saved"), date_of(p.info.saved));
        char b[48] = "";
        if (p.play >= 0) snprintf(b, sizeof b, "%d h %02d min", (int)(p.play / 3600), (int)(p.play / 60 % 60));
        line(tr("Play time"), b);
        y += 2;
        hline(v, rx0 + 16, rx1 - 14, y - 12, alpha(C_TEXT, .18f));
    } else {
        y -= 10;
    }
    const char *d = p.kind == P_NEW ? "Makes another multiplayer save: next, pick what it begins from."
                  : p.kind == P_EMPTY ? "The room begins at the very start of the game."
                  : p.kind == P_SLOT ? "The room begins from this solo save. It is a copy: your solo save stays as it is."
                  : g_pick_host ? "Opens the room with this save." : "The room will be created with this save.";
    para(v, rx0 + 20, y, rx1 - rx0 - 40, 17, g_pick_msg.empty() ? alpha(C_TEXT, .9f) : C_ORANGE, tr(g_pick_msg.empty() ? d : g_pick_msg.c_str()));
    float x = 1206;
    foot_guide(v, &x, tr("Back"), 0xe041);
    foot_guide(v, &x, tr("Select"), 0xe040);
    if (p.kind == P_SAVE)
        for (int i = 0; i < 2; i++) {
            change_x[i][1] = x;
            if (input_last_device() == DEVICE_KEYBOARD) foot_guide_key(v, &x, tr(i ? "Delete" : "Rename"), i ? tr("Del") : "F2");
            else foot_guide(v, &x, tr(i ? "Delete" : "Rename"), i ? 0xe043 : 0xe042);
            change_x[i][0] = x + 24;
        }
    if (asking) ask_draw(v, W, H, ask_input, ks, mouse_moved, pulse, dt);
}

// Who is in the room and how it stands, at the right of every tab
void players_panel(const View &v, float x0, float y0, float x1, float y1, bool lobby, float pulse) {
    info_panel(v, x0, y0, x1, y1);
    CoopLobbyEntry pl[COOP_MAX_PLAYERS];
    int np = lobby ? coop_net_lobby(pl, COOP_MAX_PLAYERS) : 0, nready = 0, nhere = 0;
    for (int i = 0; i < np; i++) nhere += !away(pl[i]), nready += (pl[i].me ? coop_room_ready() : pl[i].ready) ? 1 : 0;
    bool asks = lobby && coop_room_active() && !coop_room_open() && !connecting();  // (ready counts until the game starts)
    const char *main = !lobby ? tr("Offline") : connecting() ? tr("Joining the room...") : nhere < 2 ? tr("Waiting for players...")
                     : asks ? (nready < nhere ? tr("Waiting for everyone to be ready...") : tr("Everyone is ready!")) : tr("Playing together");
    float eh = 38;
    image(v, T_EYE_GLOW, x0 + 38, y0 + 29, eh * 1.28f * 314 / 358, eh * 1.28f, alpha(C_BLUE, lobby ? .3f + .4f * pulse : 0));
    image(v, T_EYE, x0 + 38, y0 + 29, eh * 245 / 279, eh, lobby ? C_BLUE : C_DIM);
    itext(v, x0 + 66, y0 + 29, 22, C_TEXT, main, 0, x1 - x0 - 90);
    hline(v, x0 + 16, x1 - 14, y0 + 54, alpha(C_TEXT, .35f));
    float y = y0 + 62, foot = 0;
    char t[200], st[240] = "";
    ImU32 sc = C_DIM;
    // the line at the foot: why it failed, or what is going on
    const char *err = coop_menu_error_text(), *note = coop_room_notice();
    if (err && *err) snprintf(st, sizeof st, "%s", err), sc = C_RED;
    else if (!lobby && note && *note) snprintf(st, sizeof st, "%s", tr(note)), sc = C_ORANGE;
    else if (lobby) {
        int a = 0, b = 0;
        coop_room_status(st, sizeof st);
        if (!strncmp(st, "No answer", 9)) sc = C_ORANGE;
        if (sscanf(st, "Ready: %d / %d", &a, &b) == 2) snprintf(t, sizeof t, "%s : %d / %d", tr("Ready"), nready, nhere);
        else if (sscanf(st, "Getting the host's world: %d%%", &a) == 1) snprintf(t, sizeof t, tr("Getting the host's world: %d%%"), a);
        else snprintf(t, sizeof t, "%s", *st ? tr(st) : "");
        snprintf(st, sizeof st, "%s", coop_room_open() || (!asks && !connecting()) ? "" : t);
    }
    if (lobby && asks && nhere < 2 && sc != C_RED && coop_net_is_host()) {  // (alone in one's room: can the friends come at all?)
        CoopUpnpStatus up;
        coop_upnp_status(&up);
        if (up.state == COOP_UPNP_CGNAT)
            snprintf(st, sizeof st, "%s", tr("Your internet provider shares your address: to be joined from outside, use Tailscale, or let a friend create the room.")), sc = C_ORANGE;
    }
    if (*st) {
        ImFont *f = g_font ? g_font : ImGui::GetFont();
        foot = f->CalcTextSizeA(17 * v.s, FLT_MAX, (x1 - x0 - 40) * v.s, st).y / v.s + 10;
        para(v, x0 + 20, y1 - foot, x1 - x0 - 40, 17, sc, st);
    }
    if (!lobby) {
        para(v, x0 + 20, y + 4, x1 - x0 - 40, 18, C_TEXT, tr("Create a room, or join the room of a friend."));
        para(v, x0 + 20, y + 58, x1 - x0 - 40, 16, C_DIM, tr("You play in the host's world. Chests are for everyone; the rest is one of each."));
        return;
    }
    float rh = fminf(42, (y1 - foot - y - 4) / (np > 0 ? np : 1));
    for (int i = 0; i < np; i++, y += rh) {
        const CoopLobbyEntry &e = pl[i];
        float cy = y + rh / 2, tx = x0 + 60;
        bool waiting = away(e), ready = e.me ? coop_room_ready() : e.ready;
        image(v, T_I_MARKS, x0 + 36, cy, 30, 30, waiting ? C_DIM : e.me ? C_TEXT : C_BLUE);
        std::string nm = e.name[0] ? e.name : e.me ? g_settings.coop_name : e.host ? tr("The host") : "?";
        if (e.me) nm += std::string(" (") + tr("you") + ")";
        text(v, tx, cy, 20, waiting ? C_DIM : C_TEXT, nm.c_str(), 0, 210);
        if (e.host) image(v, T_I_ROOM, tx + fminf(text_w(v, 20, nm.c_str()), 210) + 24, cy, 34, 34, C_ORANGE);  // (the crest: the host)
        const char *s = waiting ? tr("Waiting") : connecting() ? tr("Connecting...") : asks ? (ready ? tr("Ready") : tr("Not ready")) : tr("Online");
        ImU32 c = waiting || connecting() ? C_DIM : asks && !ready ? C_ORANGE : C_GREEN;
        float rx = x1 - 52;
        text(v, rx, cy, 17, c, s, 1);
        if (waiting || connecting() || (asks && !ready)) image(v, T_CLOCK, x1 - 30, cy, 24, 24, c);
        else if (asks) image(v, T_CHECK, x1 - 30, cy, 34, 34, c);
        else image(v, T_I_NET, x1 - 30, cy, 28, 28, e.me || e.ping_ms < 0 || e.ping_ms < 120 ? C_GREEN : e.ping_ms < 220 ? C_ORANGE : C_RED);
        if (!e.me && !waiting && e.ping_ms >= 0 && !asks) {
            snprintf(t, sizeof t, "%d ms", e.ping_ms);
            text(v, rx - text_w(v, 17, s) - 12, cy, 15, C_DIM, t, 1);
        }
    }
}

#include "lobby_preview.inc"

}  // namespace

uint64_t coop_heart_picture(void) {
    static uint64_t tex;
    static bool tried;
#ifndef SW_METAL
    if (!tried) {
        tried = true;
        const uint8_t *b = nullptr;
        size_t bn = 0;
        if (uint8_t *arc = g_romfs_dir ? game_layout_bntx("Pack/Bootup.pack", "Layout/Common.sblarc", &b, &bn) : nullptr) {
            int w = 0, h = 0;
            std::vector<uint8_t> px = game_bntx_rgba(b, bn, "Nt_HeartNew_00", &w, &h);
            if (!px.empty()) tex = vk_imgui_texture_rgba(px.data(), w, h);
            free(arc);
        }
    }
#endif
    return tex;
}

void coop_lobby_fonts(ImFontAtlas *atlas) {
    g_font = g_icons = nullptr;
    if (!g_romfs_dir) return;
    std::vector<unsigned> chars;
    for (unsigned c = 32; c < 127; c++) chars.push_back(c);
    for (unsigned c = 0xa0; c <= 0xff; c++) chars.push_back(c);
    for (unsigned c : {0x2013u, 0x2019u, 0x2026u, 0x0152u, 0x0153u, 0x00abu, 0x00bbu}) chars.push_back(c);
    for (unsigned c : {0xe040u, 0xe041u, 0xe042u, 0xe043u, 0xe044u, 0xe045u}) chars.push_back(c);  // (External_00's: A, B, X, Y, L, R)
    static const char *const fonts[] = {"Normal_00.bffnt", "External_00.bffnt"};
    ImFont *got[2] = {nullptr, nullptr};
    game_fonts_add(atlas, fonts, 2, chars.data(), (int)chars.size(), got);
    g_font = got[0], g_icons = got[1];
}

ImFont *coop_lobby_font(void) { return g_font; }

// (test: coop menu state) the tab and the line the cursor is on, tab * 100 + line; -1: a text is being typed
int coop_lobby_cursor(void) { return g_note ? -2 : g_kbd_for >= 0 ? -1 : g_pick ? g_pick * 1000 + g_pick_sel : g_tab * 100 + g_sel[g_tab]; }

// (any thread) A key of the keyboard while the screen is up: the player's own keys for A, B, L, R and the left stick
bool coop_lobby_scancode(int sc) {
    static const int fixed[] = {SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_RETURN,
                                SDL_SCANCODE_KP_ENTER, SDL_SCANCODE_ESCAPE, SDL_SCANCODE_SPACE, SDL_SCANCODE_PAGEUP, SDL_SCANCODE_PAGEDOWN};
    if (sc == SDL_SCANCODE_F2 || sc == SDL_SCANCODE_DELETE) {  // (X and Y are Space and a click there: these instead)
        g_keys.fetch_or(sc == SDL_SCANCODE_F2 ? K_X : K_Y);
        return true;
    }
    for (int f : fixed)
        if (sc == f) return false;  // (coop_lobby_draw reads these itself)
    static const struct { int slot; unsigned bit; } m[] = {{BIND_A, K_A}, {BIND_B, K_B}, {BIND_L, K_L}, {BIND_R, K_R},
        {BIND_LS_UP, K_UP}, {BIND_LS_DOWN, K_DOWN}, {BIND_LS_LEFT, K_LEFT}, {BIND_LS_RIGHT, K_RIGHT}};
    for (const auto &e : m)
        if (sc > 0 && (g_bind_key[e.slot] == sc || g_bind_key2[e.slot] == sc)) {
            g_keys.fetch_or(e.bit);
            return true;
        }
    return false;
}

void coop_lobby_opened(void) {
    coop_menu_setup(64);  // (the multiplayer saves)
    coop_menu_refresh(true);
    g_kbd_for = -1;
    if (g_pick) g_pick = PICK_OFF, g_picks.clear();  // (its pictures stay for the next time)
    g_quiet_until = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() + 3 : 0;
    g_keys = 0;
    g_tab = 0, g_scroll = g_slide = 0, g_had_ready = false;
    for (int i = 0; i < NTABS; i++) g_sel[i] = g_key[i] = 0;
    g_note = g_note_only = false;
    note_look(framepace_title_ui());
    fprintf(stderr, "[lobby] the multiplayer lobby screen is up%s\n", g_note ? " (a message)" : "");
}

int coop_lobby_draw(float W, float H, bool kbd) {
    if (!g_tex_tried) load_textures();
    if (g_kbd_for >= 0) keyboard_done();
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    float s = fminf(W / 1280.f, H / 720.f);
    View v{dl, s, (W - 1280 * s) * .5f, (H - 720 * s) * .5f};
    ImGuiIO &io = ImGui::GetIO();
    float pulse = .5f + .5f * sinf((float)ImGui::GetTime() * 3.2f), dt = fminf(io.DeltaTime, .1f);
    bool lobby = coop_menu_lobby();
    static bool was_lobby;
    if (lobby != was_lobby) {
        coop_menu_setup(64), coop_menu_refresh(true), g_tab = 0, g_scroll = 0, was_lobby = lobby, g_had_ready = false;
        for (int i = 0; i < NTABS; i++) g_sel[i] = g_key[i] = 0;
    }
    coop_menu_refresh(false);
    if (!lobby && g_settings.coop_mode != COOP_MODE_HOST) g_settings.coop_mode = COOP_MODE_HOST;  // (the rules here are those of our own room)
    if (!tab_on(g_tab, lobby)) g_tab = 0;

    // ---- input
    bool input = !kbd && g_kbd_for < 0 && ImGui::GetFrameCount() > g_quiet_until;
    unsigned ks = g_keys.exchange(0);
    if (!input) ks = 0;
    int result = 0;
    bool mouse_moved = io.MousePos.x != g_last_mouse.x || io.MousePos.y != g_last_mouse.y;
    g_last_mouse = io.MousePos;
    float mx = (io.MousePos.x - v.ox) / s, my = (io.MousePos.y - v.oy) / s;
    note_look(false);
    const bool note = g_note, note_input = input;
    const unsigned note_ks = ks;
    if (note && g_note_only) {
        if (!note_draw(v, W, H, input, ks, pulse, dt)) return 0;
        g_note = false;
        return 1;
    }
    if (note) input = false, ks = 0;
    auto finish = [&](int r) {
        if (note && note_draw(v, W, H, note_input, note_ks, pulse, dt)) g_note = false, g_quiet_until = ImGui::GetFrameCount() + 1;
        if (r == 1) link_view_rest(), figure_drop(), big_drop();
        return r;
    };
    if (g_pick && lobby) pick_close();
    if (g_pick) {
        pick_draw(v, W, H, input, ks, mouse_moved, pulse, dt);
        if (g_pick) return finish(0);
        input = false, ks = 0;
        lobby = coop_menu_lobby();
    }
    bool click = input && ImGui::IsMouseClicked(0);
    int shown[NTABS], nshown = 0, at = 0;
    for (int i = 0; i < NTABS; i++)
        if (tab_on(i, lobby)) at = i == g_tab ? nshown : at, shown[nshown++] = i;
    const float ty = 126, tp = 62, tx0 = 640 - (nshown - 1) * tp / 2;  // the icons' line
    if (input) {
        int was = g_tab, d = 0;
        if ((ks & K_L) || ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadL2, false) || key(ImGuiKey_PageUp)) d = -1;
        if ((ks & K_R) || ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadR2, false) || key(ImGuiKey_PageDown)) d = 1;
        if (click && fabsf(my - 58) < 26 && mx > 330 && mx < 500) d = -1;
        if (click && fabsf(my - 58) < 26 && mx > 780 && mx < 950) d = 1;
        if (d) g_tab = next_tab(g_tab, d, lobby);
        for (int i = 0; i < nshown && click; i++)
            if (fabsf(mx - (tx0 + i * tp)) < tp / 2 && fabsf(my - ty) < 26) d = shown[i] > g_tab ? 1 : -1, g_tab = shown[i];
        if (g_tab != was) {
            g_slide = (float)d, g_scroll = 0, mouse_moved = click = false;
            for (int i = 0; i < nshown; i++)
                if (shown[i] == g_tab) at = i;
        }
    }
    std::vector<Item> list = items(k_tabs[g_tab].tab, lobby);
    int n = (int)list.size(), &cur = g_sel[g_tab];
    auto keep = [&] {  // (the same line as before, wherever it is now; "I'm ready" takes the cursor when it comes)
        bool ready = n && list[0].act == A_READY;
        if (g_tab == 0 && ready && !g_had_ready) g_key[0] = 0, cur = 0;
        if (g_tab == 0) g_had_ready = ready;
        for (int i = 0; i < n && g_key[g_tab]; i++)
            if (item_key(list[i]) == g_key[g_tab]) cur = i;
        cur = cur >= n ? n - 1 : cur < 0 ? 0 : cur;
        g_key[g_tab] = n ? item_key(list[cur]) : 0;
    };
    keep();
    // the list: 9 lines of the Options screen's size
    const float lx = 92, lw = 566, ly = 176, lp = 50, vw = 262;
    const int vis = 9;
    float max_scroll = n > vis ? (float)(n - vis) : 0;
    int hover = -1;
    if (mx >= lx && mx < lx + lw && my >= ly && my < ly + vis * lp) hover = (int)floorf((my - ly) / lp + g_scroll);
    if (hover >= n) hover = -1;
    if (input && n) {
        if (hover >= 0 && mouse_moved) cur = hover;
        if ((ks & K_UP) || key(ImGuiKey_GamepadDpadUp, ImGuiKey_UpArrow, ImGuiKey_GamepadLStickUp)) cur = (cur + n - 1) % n;
        if ((ks & K_DOWN) || key(ImGuiKey_GamepadDpadDown, ImGuiKey_DownArrow, ImGuiKey_GamepadLStickDown)) cur = (cur + 1) % n;
        if (io.MouseWheel != 0) cur = cur - (int)(io.MouseWheel > 0 ? ceilf(io.MouseWheel) : floorf(io.MouseWheel)), cur = cur < 0 ? 0 : cur >= n ? n - 1 : cur;
        Item it = list[cur];
        if ((ks & K_LEFT) || key(ImGuiKey_GamepadDpadLeft, ImGuiKey_LeftArrow, ImGuiKey_GamepadLStickLeft)) step(it, -1);
        if ((ks & K_RIGHT) || key(ImGuiKey_GamepadDpadRight, ImGuiKey_RightArrow, ImGuiKey_GamepadLStickRight)) step(it, 1);
        bool on_it = click && hover >= 0 && hover == cur;
        if (on_it && it.act == A_ROW && (it.kind == COOP_ROW_CHOICE || it.kind == COOP_ROW_TOGGLE)) {
            float bx = lx + lw - vw;  // (its left half: the value before / Yes)
            if (mx >= bx) step(it, mx < bx + vw / 2 ? -1 : 1);
            else step(it, it.kind == COOP_ROW_TOGGLE ? 0 : 1);
        } else if (on_it || (ks & K_A) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                   ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) || ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
            activate(it);
        }
        g_key[g_tab] = item_key(list[cur]);
    }
    if (input && ((ks & K_B) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsMouseClicked(1)))
        result = 1;
    // (keep the picked line in view, one more shown past it)
    float want = g_scroll;
    if (cur < want + 1) want = cur - 1.f;
    if (cur > want + vis - 2) want = cur - vis + 2.f;
    want = floorf(fmaxf(0, fminf(want, max_scroll)) + .5f);
    g_scroll += (want - g_scroll) * fminf(1, dt * 16);
    if (fabsf(want - g_scroll) < .01f) g_scroll = want;
    g_slide -= g_slide * fminf(1, dt * 14);
    if (fabsf(g_slide) < .01f) g_slide = 0;
    list = items(k_tabs[g_tab].tab, lobby);  // (as they are after the press)
    n = (int)list.size();
    keep();

    // ---- the picture: the title's landscape out of focus, black over it, the pause menu's frame
    backdrop(v, W, H);

    // ---- the header: the tab's name, its neighbours and the L / R buttons, as the pause menu's
    itext(v, 640, 52, 32, C_TEXT, tr(k_tabs[g_tab].name), .5f);
    if (nshown > 1) {
        const char *pl = tr(k_tabs[next_tab(g_tab, -1, lobby)].name), *pr = tr(k_tabs[next_tab(g_tab, 1, lobby)].name);
        key_icon(v, 415, 42, 32, 0xe044), key_icon(v, 865, 42, 32, 0xe045);
        itext(v, 415, 69, 18, alpha(C_TEXT, .8f), pl, .5f, 170), itext(v, 865, 69, 18, alpha(C_TEXT, .8f), pr, .5f, 170);
    }
    image(v, T_I_ROOM, 78, 50, 58, 58, C_TEXT);
    itext(v, 112, 52, 21, C_TEXT, tr("Multiplayer"));
    {
        char t[96];
        CoopLobbyEntry pl[COOP_MAX_PLAYERS];
        int np = lobby ? coop_net_lobby(pl, COOP_MAX_PLAYERS) : 0, nhere = 0;
        for (int i = 0; i < np; i++) nhere += !away(pl[i]);
        snprintf(t, sizeof t, "%d / %d", nhere, COOP_MAX_PLAYERS);
        itext(v, 1206, 52, 21, C_TEXT, t, 1);
        image(v, T_I_MARKS, 1206 - text_w(v, 21, t) - 20, 51, 30, 30, lobby ? C_TEXT : C_DIM);
    }

    // ---- the tabs' icons (PaCategoryBtnS_00)
    hline(v, tx0 - 60, tx0 + (nshown - 1) * tp + 60, ty + 27, alpha(C_TEXT, .22f));
    for (int i = 0; i < nshown; i++) {
        float x = tx0 + i * tp, size = i == at ? 52 : 44;
        bool hot = fabsf(mx - x) < tp / 2 && fabsf(my - ty) < 26;
        int ic = k_tabs[shown[i]].icon;
        float k = ic == T_I_ROOM ? 1.25f : ic == T_I_NET || ic == T_I_MARKS || ic == T_I_SPLIT ? .82f : 1;  // (they fill their pictures differently)
        if (i == at) image(v, T_GLOW, x, ty, 74, 60, alpha(C_TEXT, .10f + .06f * pulse));
        image(v, ic, x + 1.2f, ty + 1.2f, size * k, size * k, IM_COL32(0, 0, 0, 160));
        image(v, ic, x, ty, size * k, size * k, alpha(C_TEXT, i == at ? 1 : hot ? .75f : .38f));
        if (i == at) {
            hline(v, x - 24, x + 24, ty + 27, C_TEXT);
            image(v, T_TRI, x, ty + 33, 13, 13, C_TEXT);
        }
    }

    // ---- the list
    float off_x = g_slide * 60, fade = 1 - fminf(1, fabsf(g_slide) * 1.2f);
    dl->PushClipRect(v.p(0, ly - 6), v.p(690, ly + vis * lp + 4), true);
    for (int i = 0; i < n; i++) {
        const Item &it = list[i];
        float y = ly + (i - g_scroll) * lp, cy = y + lp / 2;
        if (y < ly - lp || y > ly + vis * lp) continue;
        float a = fade * (y < ly - 1 ? fmaxf(0, 1 - (ly - y) / lp) : y > ly + (vis - 1) * lp + 1 ? fmaxf(0, 1 - (y - ly - (vis - 1) * lp) / lp) : 1);
        float x0 = lx + off_x, x1 = x0 + lw;
        bool sel = i == cur;
        if (it.act != A_ROW && it.act != A_WORLD) {  // (a large button: PaCommonBtnThin_00)
            box(v, x0, cy - 21, x1, cy + 21, sel, it.off, pulse, a);
            itext(v, (x0 + x1) / 2, cy, 23, alpha(C_TEXT, (it.off ? .3f : 1) * a), it.label.c_str(), .5f, lw - 40);
            continue;
        }
        ImU32 b0 = alpha(C_TEXT, (sel ? .20f : .06f) * a), b1 = alpha(C_TEXT, (sel ? .07f : .02f) * a);
        dl->AddRectFilledMultiColor(v.p(x0, cy - 22), v.p(x1, cy + 22), b0, b1, b1, b0);
        float ta = (it.off ? .32f : 1) * a, in = it.indent * 20.f;
        if (it.indent) hline(v, x0 + 10, x0 + 24, cy, alpha(C_TEXT, .35f * a));
        float lmax = lw - vw - 24 - in, lsize = 19;
        while (lsize > 15 && text_w(v, lsize, it.label.c_str()) > lmax) lsize -= .5f;  // (a long name: a little smaller)
        itext(v, x0 + 14 + in, cy, lsize, alpha(C_TEXT, ta), it.label.c_str(), 0, lmax);
        float bx0 = x1 - vw, bx1 = x1 - 2;
        box(v, bx0, cy - 20, bx1, cy + 20, sel, it.off, pulse, a);
        if (it.kind == COOP_ROW_TOGGLE) {  // (PaOptionBtnL_00: both words, the one in use lit)
            bool on = coop_menu_get(it.id) != 0;
            float mid = (bx0 + bx1) / 2;
            window(v, T_BOX, on ? bx0 + 4 : mid, cy - 16, on ? mid : bx1 - 4, cy + 16, 8, alpha(C_TEXT, (sel ? .30f : .17f) * ta), true);
            text(v, (bx0 + mid) / 2 + 2, cy, 19, alpha(C_TEXT, (on ? 1 : .35f) * ta), tr("Yes"), .5f);
            text(v, (bx1 + mid) / 2 - 2, cy, 19, alpha(C_TEXT, (on ? .35f : 1) * ta), tr("No"), .5f);
        } else if (it.kind == COOP_ROW_CHOICE) {
            float nudge = sel ? 1.5f * pulse : 0;
            image(v, T_CHEVRON, bx0 + 18 - nudge, cy, 12, 20, alpha(C_TEXT, (sel ? 1 : .5f) * ta));
            image(v, T_CHEVRON, bx1 - 18 + nudge, cy, -12, 20, alpha(C_TEXT, (sel ? 1 : .5f) * ta));
            text(v, (bx0 + bx1) / 2, cy, 19, alpha(C_TEXT, ta), it.value.c_str(), .5f, vw - 66);
        } else {
            text(v, (bx0 + bx1) / 2, cy, 19, alpha(C_TEXT, ta), it.value.c_str(), .5f, vw - 24);
        }
    }
    dl->PopClipRect();
    if (max_scroll > 0) {  // (more above / below, and the game's scroll bar beside the list)
        float sy0 = ly + 4, sh = vis * lp - 8, bh = sh * vis / n, by = sy0 + (sh - bh) * (g_scroll / max_scroll);
        dl->AddRectFilled(v.p(70, sy0), v.p(74, sy0 + sh), IM_COL32(0, 0, 0, 150), 2 * s);
        dl->AddRectFilled(v.p(70, by), v.p(74, by + bh), alpha(C_TEXT, .8f), 2 * s);
    }

    // ---- the right: the players, then what the picked line is
    const float rx0 = 700, rx1 = 1200;
    int elem;
    if (n && list[cur].act == A_ROW && coop_menu_preview(list[cur].id, &elem) == COOP_PV_LINK) {  // (his Link, as in the inventory)
        const Item &it = list[cur];
        info_panel(v, rx0, 180, rx1, 622);
        const float fx1 = rx0 + 262;
        image(v, T_GLOW, (rx0 + fx1) / 2 + 4, 586, 230, 60, alpha(C_TEXT, .10f));
        figure(v, rx0 + 6, 184, fx1, 618, .93f, 2.08f, fade, nullptr, nullptr);
        const float tx = fx1 + 4, tw = rx1 - tx - 16;
        float ls = fminf(22, 22 * (tw - 6) / fmaxf(1, text_w(v, 22, it.label.c_str())));
        itext(v, tx, 212, ls, alpha(C_TEXT, fade), it.label.c_str(), 0, tw);
        hline(v, tx, rx1 - 14, 234, alpha(C_TEXT, .35f));
        text(v, tx, 258, 20, alpha(C_BLUE, fade), it.value.c_str(), 0, tw);
        float y = 280 + para(v, tx, 280, tw, 17, alpha(C_TEXT, .9f * fade), it.desc.c_str());
        if (const PvSave &p = pv_save(); p.has && p.info.place[0]) para(v, tx, y + 14, tw, 15, C_DIM, p.info.place);
        para(v, tx, 574, tw, 15, C_DIM, tr("Right stick or mouse: turn"));
    } else if (n) {
        const Item &it = list[cur];
        bool world = lobby && k_tabs[g_tab].tab == COOP_TAB_ROOM && coop_room_active() && !connecting();
        bool pv = it.act == A_WORLD ? !connecting() && world_picture(v, rx0, 180, rx1, 461) : preview(v, it, rx0, 180, rx1, 461, pulse);
        if (!pv) players_panel(v, rx0, 180, rx1, 408, lobby, pulse);
        float y0 = pv ? 473 : 424, y1 = 622;
        info_panel(v, rx0, y0, rx1, y1);
        if (world && it.act == A_WORLD) world_facts(v, rx0, y0, rx1, y1);
        else if (world) world_card(v, rx0, y0, rx1, y1, it);
        else {
        itext(v, rx0 + 20, y0 + 25, 22, alpha(C_TEXT, fade), it.label.c_str(), 0, rx1 - rx0 - 40);
        hline(v, rx0 + 16, rx1 - 14, y0 + 47, alpha(C_TEXT, .35f));
        float y = y0 + 56;
        if (it.act == A_ROW && it.kind != COOP_ROW_TOGGLE && text_w(v, 19, it.value.c_str()) > vw - (it.kind == COOP_ROW_CHOICE ? 66 : 24))
            y += para(v, rx0 + 20, y, rx1 - rx0 - 40, 18, alpha(C_BLUE, fade), it.value.c_str()) + 4;  // (cut in its box: whole here)
        dl->PushClipRect(v.p(rx0, y0), v.p(rx1, y1 - 4), true);
        float size = 18;
        ImFont *f = g_font ? g_font : ImGui::GetFont();
        while (size > 14 && f->CalcTextSizeA(size * s, FLT_MAX, (rx1 - rx0 - 40) * s, it.desc.c_str()).y / s > y1 - 6 - y) size -= .5f;
        para(v, rx0 + 20, y, rx1 - rx0 - 40, size, alpha(C_TEXT, .9f * fade), it.desc.c_str());
        dl->PopClipRect();
        }
    }

    // ---- the foot: the buttons (PaGuideKeyNormal_00: the word, then its button)
    {
        float x = 1206;
        auto guide = [&](const char *word, unsigned code) { foot_guide(v, &x, word, code); };
        guide(tr("Back"), 0xe041);
        if (n && !list[cur].off && list[cur].act != A_WORLD) {
            const Item &it = list[cur];
            guide(tr(it.act == A_ROW && it.kind != COOP_ROW_BUTTON ? "Change" : "Select"), 0xe040);
        }
        if (lobby && k_tabs[g_tab].tab != COOP_TAB_ROOM)  // (there it is a line of the list)
            if (const char *code = coop_net_room_code(); code && *code) {
                std::string r = std::string(tr("Room code")) + " : " + code;
                itext(v, 76, 680, 19, C_DIM, r.c_str(), 0, 500);
            }
    }
    return finish(result);
}
