// (LOBBYUI, user 2026-12-22) What the picked line changes, shown at the right of the co-op screen (coop_lobby.mm
// includes this): the player's Link in the clothes of the save and the tunic colour picked, his name over his head, and
// the game's HUD over the save's own picture, at the sizes picked.

// ---- whose save: the room's, or the one a room would be made with
struct PvSave { CoopSaveInfo info; CoopSaveOutfit fit; bool has; int64_t play; };
const PvSave &pv_save(void) {
    static PvSave p;
    static std::string key;
    static int looked = -1000;
    static CoopSaveInfo s[COOP_SAVE_SLOTS];
    const char *now = "";
    int what = coop_room_in_save() ? 100 : coop_menu_room_picked(&now);
    std::string k = std::to_string(what) + now;
    if (k == key && ImGui::GetFrameCount() - looked < 600) return p;
    looked = ImGui::GetFrameCount();
    char mine[SP_NAME_MAX + 1];
    sp_active(NULL, mine, sizeof mine);
    int n = what == COOP_PICK_EMPTY ? 0 : coop_saves_slots(what == COOP_PICK_SAVE ? now : mine, s, COOP_SAVE_SLOTS);
    const CoopSaveInfo *f = nullptr;
    for (int i = 0; i < n && !f; i++)
        if (what != COOP_PICK_COPY || !*now || !strcmp(s[i].slot, now)) f = &s[i];
    if (k == key && p.has == (f != nullptr) && (!f || (f->saved == p.info.saved && !strcmp(f->dir, p.info.dir)))) return p;
    key = k;
    memset(&p, 0, sizeof p);
    p.fit.hearts = 3;
    if (f) p.info = *f, p.has = true, coop_saves_outfit(f, &p.fit), p.play = coop_saves_play_seconds(f);
    return p;
}

// ---- the figure, drawn on another thread (link_view.mm), its newest picture in one of a few textures
enum { PV_RING = 5 };
struct PvFigure { uint64_t tex[PV_RING]; int w, h, at, seen; float yaw, spin; double asked; bool drag; } g_fig = {{}, 0, 0, 0, -1000, .35f, 0, 0, false};

void figure_drop(void) {
#ifndef SW_METAL
    for (uint64_t &t : g_fig.tex)
        if (t) vk_imgui_texture_free(t), t = 0;
#endif
    g_fig.w = g_fig.h = 0;
}
// In the box (layout units); cam_y, cam_h: the camera's middle and height in metres. The top of his head in *hx, *hy
bool figure(const View &v, float x0, float y0, float x1, float y1, float cam_y, float cam_h, float a, float *hx, float *hy) {
#ifdef SW_METAL
    return false;
#else
    ImGuiIO &io = ImGui::GetIO();
    if (ImGui::GetFrameCount() - g_fig.seen > 20) g_fig.yaw = .35f, g_fig.spin = 0;  // (another line was picked: facing us again)
    g_fig.seen = ImGui::GetFrameCount();
    bool in = io.MousePos.x >= v.p(x0, 0).x && io.MousePos.x < v.p(x1, 0).x && io.MousePos.y >= v.p(0, y0).y && io.MousePos.y < v.p(0, y1).y;
    if (ImGui::IsMouseClicked(0)) g_fig.drag = in;
    if (!ImGui::IsMouseDown(0)) g_fig.drag = false;
    if (g_fig.drag) g_fig.yaw += io.MouseDelta.x / v.s * .012f;
    float st = ImGui::GetKeyData(ImGuiKey_GamepadRStickRight)->AnalogValue - ImGui::GetKeyData(ImGuiKey_GamepadRStickLeft)->AnalogValue;
    g_fig.yaw += st * 2.6f * fminf(io.DeltaTime, .1f);
    int w = (int)((x1 - x0) * v.s), h = (int)((y1 - y0) * v.s);
    if (h > 900) w = w * 900 / h, h = 900;  // (large windows: drawn a little smaller, the pose stays fluid)
    double now = ImGui::GetTime();
    if (now - g_fig.asked > .045) {
        g_fig.asked = now;
        const PvSave &p = pv_save();
        LinkOutfit o;
        memset(&o, 0, sizeof o);
        memcpy(o.armor, p.fit.armor, sizeof o.armor);
        int tint = g_settings.coop_tint > 0 && g_settings.coop_tint < COOP_TINT_COUNT ? g_settings.coop_tint : 0;
        // (coop/looks.inc: the game's dye of that colour, and the colour for what can't be dyed)
        static const int stain[COOP_TINT_COUNT] = {0, 2, 1, 7, 3, 6, 5, 4};
        static const float rgb[COOP_TINT_COUNT][3] = {{0, 0, 0}, {.82f, .10f, .08f}, {.10f, .28f, .90f}, {.08f, .62f, .16f},
                                                      {.92f, .78f, .08f}, {.52f, .14f, .82f}, {.02f, .02f, .03f}, {.95f, .95f, .95f}};
        for (int i = 0; i < 3; i++) o.dye[i] = tint ? stain[tint] : p.fit.dye[i], o.tint[i] = rgb[tint][i];
        o.tint[3] = tint ? .18f : 0;
        o.look = g_settings.coop_look;
        LinkCamera c = {g_fig.yaw, cam_y, cam_h};
        link_view_want(o, c, w, h, now);
    }
    static std::vector<uint8_t> px;
    int pw, ph;
    if (link_view_take(&px, &pw, &ph)) {
        if (pw != g_fig.w || ph != g_fig.h) figure_drop();
        g_fig.w = pw, g_fig.h = ph, g_fig.at = (g_fig.at + 1) % PV_RING;
        uint64_t &t = g_fig.tex[g_fig.at];
        if (!t) t = vk_imgui_texture_rgba(px.data(), pw, ph);
        else vk_imgui_texture_update(t, px.data(), pw, ph);
    }
    if (!g_fig.tex[g_fig.at] || !g_fig.w) return false;
    v.dl->AddImage((ImTextureID)g_fig.tex[g_fig.at], v.p(x0, y0), v.p(x1, y1), ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, (int)(255 * a)));
    float fx, fy;
    link_view_head(&fx, &fy);
    if (hx) *hx = x0 + (x1 - x0) * fx, *hy = y0 + (y1 - y0) * fy;
    return true;
#endif
}

// ---- the picture box: the save's picture, a part of the screen (cx, cy: its top left corner, cw its width, of 1280)
View scene(const View &v, float x0, float y0, float w, float cx, float cy, float cw) {
    float z = w / cw;
    return View{v.dl, v.s * z, v.ox + (x0 - cx * z) * v.s, v.oy + (y0 - cy * z) * v.s};
}
void scene_back(const View &sv, const View &v, float x0, float y0, float x1, float y1, float dark) {
    const PvSave &p = pv_save();
    bool fine = false;
    const Tex *t = p.has ? big_shot(p.info, &fine) : nullptr;
#ifndef SW_METAL
    if (!fine) view_load();
#endif
    if (fine && t) sv.dl->AddImage(t->id, sv.p(0, 0), sv.p(1280, 720));
    else if (g_tex[T_VIEW].id) v.dl->AddImage(g_tex[T_VIEW].id, v.p(x0, y0), v.p(x1, y1));  // (whole, not the part: it is smaller)
    else if (t) sv.dl->AddImage(t->id, sv.p(0, 0), sv.p(1280, 720));
    else if (g_tex[T_BLUR].id) sv.dl->AddImage(g_tex[T_BLUR].id, sv.p(0, 0), sv.p(1280, 720));
    if (dark > 0) sv.dl->AddRectFilled(sv.p(0, 0), sv.p(1280, 720), IM_COL32(0, 0, 0, (int)(255 * dark)));
}
View zoomed(const View &v, float ax, float ay, float k) {  // (scaled about a point, as the HUD sizes do)
    return View{v.dl, v.s * k, v.ox + ax * v.s * (1 - k), v.oy + ay * v.s * (1 - k)};
}

// ---- the game's HUD at 1280x720 (measured on the game's own screen)
void hud_hearts(const View &v, int n) {
    for (int i = 0; i < n && i < 30; i++) {
        float x = 66 + 20.f * (i % 15), y = 40 + 20.f * (i / 15);
        image(v, T_HEART, x + 1, y + 1.5f, 32, 32, IM_COL32(0, 0, 0, 120));
        image(v, T_HEART, x, y, 32, 32, IM_COL32(255, 48, 48, 255));
    }
}
void hud_stamina(const View &v, float cx, float cy) {
    auto arc = [&](float a0, float a1, ImU32 c) {
        v.dl->PathArcTo(v.p(cx, cy), 12 * v.s, (a0 - .25f) * 2 * IM_PI, (a1 - .25f) * 2 * IM_PI, 40);
        v.dl->PathStroke(c, 0, 11 * v.s);
    };
    arc(0, 1, IM_COL32(20, 28, 24, 215));
    arc(.42f, 1, IM_COL32(30, 235, 95, 255));
}
void hud_minimap(const View &v) {
    const float cx = 1150, cy = 600, r = 80;
    ImVec2 c = v.p(cx, cy);
    v.dl->AddCircleFilled(c, r * v.s, IM_COL32(6, 9, 12, 225), 64);
    float a = .48f, ca = cosf(a), sa = sinf(a);
    for (int k = -3; k <= 3; k++) {  // the grid, turned as the camera is
        float d = k * 22.f + 6, half = sqrtf(fmaxf(0, r * r - d * d));
        ImU32 col = IM_COL32(50, 110, 200, 90);
        v.dl->AddLine(v.p(cx + ca * d - sa * half, cy + sa * d + ca * half), v.p(cx + ca * d + sa * half, cy + sa * d - ca * half), col, fmaxf(1, v.s));
        v.dl->AddLine(v.p(cx - sa * d - ca * half, cy + ca * d - sa * half), v.p(cx - sa * d + ca * half, cy + ca * d + sa * half), col, fmaxf(1, v.s));
    }
    image(v, T_FOVY, cx, cy - 34, 96, 76, IM_COL32(255, 255, 255, 110));
    image(v, T_TRI, cx, cy, 15, -17, IM_COL32(255, 240, 40, 255));
    v.dl->AddCircle(c, r * v.s, IM_COL32(0, 0, 0, 120), 64, 1.5f * v.s);
    v.dl->AddCircleFilled(v.p(1145, 679), 6 * v.s, IM_COL32(60, 40, 0, 255), 20);
    v.dl->AddCircle(v.p(1145, 679), 5 * v.s, IM_COL32(255, 205, 30, 255), 20, 2 * v.s);
    v.dl->AddCircleFilled(v.p(1145, 679), 1.8f * v.s, IM_COL32(255, 205, 30, 255), 12);
}
void hud_sensors(const View &v) {
    ImU32 back = IM_COL32(12, 22, 26, 215);
    v.dl->AddCircleFilled(v.p(1032, 582), 18 * v.s, back, 32);  // the thermometer
    v.dl->PathArcTo(v.p(1032, 582), 14.5f * v.s, .75f * IM_PI, 1.32f * IM_PI, 16);
    v.dl->PathStroke(IM_COL32(120, 215, 245, 255), 0, 5 * v.s);
    v.dl->PathArcTo(v.p(1032, 582), 14.5f * v.s, 1.68f * IM_PI, 2.25f * IM_PI, 16);
    v.dl->PathStroke(IM_COL32(245, 130, 40, 255), 0, 5 * v.s);
    image(v, T_TEMP, 1032, 578, 32, 32, IM_COL32(120, 215, 245, 255));
    v.dl->AddCircleFilled(v.p(1032, 622), 18 * v.s, back, 32);  // the noise
    float t = (float)ImGui::GetTime();
    for (int i = -5; i <= 5; i++) {
        float x = i * 3.1f, top = sqrtf(17 * 17 - x * x), hh = fminf(top, 3 + 9 * fabsf(sinf(i * 1.9f + t * 5) * cosf(i * .7f - t * 3)));
        v.dl->AddLine(v.p(1032 + x, 622 - hh), v.p(1032 + x, 622 + hh), IM_COL32(225, 80, 225, 255), 1.8f * v.s);
    }
}
void hud_dpad(const View &v, float cx, float cy) {
    for (int k = 0; k < 2; k++) {
        float a = k ? 8 : 25, b = k ? 25 : 8;
        v.dl->AddRectFilled(v.p(cx - a, cy - b), v.p(cx + a, cy + b), IM_COL32(10, 12, 12, 190), 4 * v.s);
    }
    static const float d[4][3] = {{0, -17, 180}, {0, 17, 0}, {-17, 0, -90}, {17, 0, 90}};
    for (const auto &q : d) image_rot(v, T_TRI, cx + q[0], cy + q[1], 11, 11, q[2], C_TEXT);
}
void hud_prompts(const View &v) {
    const char *t = tr("Examine");
    float w = text_w(v, 22, t) + 62, x = 640 - w / 2;
    v.dl->AddRectFilled(v.p(x, 590), v.p(x + w, 624), IM_COL32(0, 0, 0, 165), 17 * v.s);
    key_icon(v, x + 22, 607, 32, 0xe040);
    itext(v, x + 44, 607, 22, C_TEXT, t);
}

// One light rectangle round what is being changed
void mark(const View &v, float x0, float y0, float x1, float y1, float pulse) {
    window(v, T_BOX_LINE, x0, y0, x1, y1, 8, alpha(C_TEXT, .45f + .45f * pulse));
}

const ImU32 k_tag_rgb[COOP_TINT_COUNT] = {  // (the names' colours, menu.mm)
    IM_COL32(255, 255, 255, 255), IM_COL32(255, 120, 110, 255), IM_COL32(130, 170, 255, 255), IM_COL32(130, 240, 140, 255),
    IM_COL32(255, 230, 100, 255), IM_COL32(205, 150, 255, 255), IM_COL32(190, 190, 190, 255), IM_COL32(255, 255, 255, 255)};

void outlined(const View &v, float x, float y, float size, ImU32 c, const char *t) {
    ImFont *f = coop_name_font(t);  // (as the names in play)
    float fs = size * v.s;
    ImVec2 ts = f->CalcTextSizeA(fs, FLT_MAX, 0, t), p(v.p(x, y).x - ts.x / 2, v.p(x, y).y - ts.y);
    float o = fmaxf(1, fs / 16);
    for (int k = 0; k < 9; k++)
        if (k != 4) v.dl->AddText(f, fs, ImVec2(p.x + (k % 3 - 1) * o, p.y + (k / 3 - 1) * o), IM_COL32(0, 0, 0, 190), t);
    v.dl->AddText(f, fs, p, c, t);
}

// The other player: who is in the room, else a name for the example
const char *other_name(int *tint) {
    static char nm[COOP_NAME_LEN];
    CoopLobbyEntry pl[COOP_MAX_PLAYERS];
    int n = coop_menu_lobby() ? coop_net_lobby(pl, COOP_MAX_PLAYERS) : 0;
    *tint = 2;
    for (int i = 0; i < n; i++)
        if (!pl[i].me && pl[i].name[0]) {
            snprintf(nm, sizeof nm, "%s", pl[i].name);
            return nm;
        }
    return "Zelda";
}

// The partner's arrow (menu.mm coop_tags_draw): x, y its middle, pointing at angle
void partner_arrow(const View &v, float x, float y, float angle, float size, const char *label) {
    float r = 13 * .667f * size, fx = cosf(angle), fy = sinf(angle);
    auto P = [&](float f, float sd) { return v.p(x + (fx * f - fy * sd) * r, y + (fy * f + fx * sd) * r); };
    static const ImU32 k_outline[4] = {IM_COL32(15, 15, 18, 230), IM_COL32(255, 255, 255, 245), IM_COL32(255, 230, 40, 245), IM_COL32(30, 235, 255, 245)};
    int o = g_settings.coop_arrow_outline;
    ImVec2 tip = P(1.2f, 0), lb = P(-.8f, -.78f), notch = P(-.32f, 0), rb = P(-.8f, .78f), poly[4] = {tip, rb, notch, lb};
    int tint;
    other_name(&tint);
    v.dl->AddTriangleFilled(tip, lb, notch, k_tag_rgb[tint]), v.dl->AddTriangleFilled(tip, notch, rb, k_tag_rgb[tint]);
    v.dl->AddPolyline(poly, 4, k_outline[o >= 0 && o < 4 ? o : 0], ImDrawFlags_Closed, fmaxf(1.2f, r * v.s * (o ? .24f : .15f)));
    if (label) outlined(v, x - fx * 46, y + 7, 16 * size, C_WHITE, label);
}

// The picture for a line; false: it has none
bool preview(const View &v, const Item &it, float x0, float y0, float x1, float y1, float pulse) {
    int elem = 0, kind = it.act == A_ROW ? coop_menu_preview(it.id, &elem) : COOP_PV_NONE;
    if (kind == COOP_PV_NONE || kind == COOP_PV_LINK) return false;
    ImDrawList *dl = v.dl;
    dl->AddRectFilled(v.p(x0, y0), v.p(x1, y1), IM_COL32(10, 12, 12, 255));
    dl->PushClipRect(v.p(x0, y0), v.p(x1, y1), true);
    float w = x1 - x0;
    if (kind == COOP_PV_NAME) {
        View sv = scene(v, x0, y0, w, 0, 0, 1280);
        scene_back(sv, v, x0, y0, x1, y1, .55f);
        float hx = (x0 + x1) / 2, hy = y0 + 70;
        figure(v, x0, y0, x1, y1, 1.38f, 1.12f, 1, &hx, &hy);
        bool own = it.kind != COOP_ROW_CHOICE && it.kind != COOP_ROW_TOGGLE;
        float size = g_settings.coop_name_size <= 0 ? .78f : g_settings.coop_name_size >= 2 ? 1.35f : 1;
        if (own || g_settings.coop_names) outlined(v, hx, fmaxf(hy - 6, y0 + 40), 27 * size, C_WHITE, g_settings.coop_name[0] ? g_settings.coop_name : "Link");
        else text(v, (x0 + x1) / 2, y0 + 24, 17, C_DIM, tr("Names hidden"), .5f);
    } else {
        // which part of the screen: all of it for "HUD size", else the quarter where that part is
        static const float at[7][2] = {{0, 0}, {0, 0}, {320, 150}, {640, 360}, {640, 360}, {640, 360}, {320, 360}};
        bool all = kind == COOP_PV_HUD && !elem, head = kind == COOP_PV_ARROW && elem;
        float cx = all ? 0 : head ? 320 : kind == COOP_PV_HUD ? at[elem][0] : kind == COOP_PV_ARROW ? 640 : 0, cy = all ? 0 : kind == COOP_PV_HUD ? at[elem][1] : kind == COOP_PV_ARROW ? 120 : 0;
        if (kind == COOP_PV_HUD && elem == 4) {  // (the guide goes up with the minimap's size and its own)
            float h = g_settings.hud_size / 100.f;
            cy = g_settings.hud_dpad_corner ? fmaxf(0, fminf(360, 720 - h * (2.f * g_settings.hud_size_minimap + 1.3f * g_settings.hud_size_dpad) - 20)) : 0;
            if (!g_settings.hud_dpad_corner) cx = 0;
        }
        View sv = scene(v, x0, y0, w, cx, cy, all ? 1280 : 640);
        scene_back(sv, v, x0, y0, x1, y1, .12f);
        float k = g_settings.hud_size / 100.f;
        auto part = [&](int size) { return k * size / 100.f; };
        float kh = part(g_settings.hud_size_hearts), ks = part(g_settings.hud_size_stamina), km = part(g_settings.hud_size_minimap),
              kd = part(g_settings.hud_size_dpad), ke = part(g_settings.hud_size_sensors), kp = part(g_settings.hud_size_prompts);
        int hearts = pv_save().fit.hearts;
        View a;
        if (kh > 0) {
            a = zoomed(sv, 0, 0, kh), hud_hearts(a, hearts);
            if (elem == 1) mark(a, 50, 24, 66 + 20.f * (hearts > 15 ? 15 : hearts), 56 + 20.f * ((hearts - 1) / 15), pulse);
        }
        if (km > 0) {
            a = zoomed(sv, 1280, 720, km), hud_minimap(a);
            if (elem == 3) mark(a, 1062, 512, 1238, 692, pulse);
        }
        if (ke > 0) {
            a = zoomed(sv, 1280, 720, ke), hud_sensors(a);
            if (elem == 5) mark(a, 1008, 558, 1056, 646, pulse);
        }
        if (ks > 0 && kind == COOP_PV_HUD && (!elem || elem == 2)) {  // (cut by the picture's edge otherwise)
            a = zoomed(sv, 588, 330, ks), hud_stamina(a, 588, 330);
            if (elem == 2) mark(a, 564, 306, 612, 354, pulse);
        }
        if (kd > 0 && kind != COOP_PV_ARROW) {
            bool corner = g_settings.hud_dpad_corner;  // (above the minimap: exec.c hud_moved)
            float px = corner ? 1280 - 130 * km : 86 * kd, py = corner ? 720 - 200 * km - 76 * kd : 114 * kd;
            a = zoomed(sv, px, py, kd), hud_dpad(a, px, py);
            if (elem == 4) mark(a, px - 34, py - 34, px + 34, py + 34, pulse);
        }
        if (kp > 0 && kind == COOP_PV_HUD && (!elem || elem == 6)) {
            a = zoomed(sv, 640, 720, kp), hud_prompts(a);
            if (elem == 6) mark(a, 550, 582, 730, 632, pulse);
        }
        if (kind == COOP_PV_HUD && k <= 0) text(v, (x0 + x1) / 2, y0 + 24, 17, C_TEXT, tr("HUD off"), .5f);
        int tint;
        const char *who = other_name(&tint);
        if ((kind == COOP_PV_PARTY && !g_settings.coop_party_hud) || (kind == COOP_PV_ARROW && !(head ? g_settings.coop_arrow_head : g_settings.coop_partner_arrow)))
            text(v, (x0 + x1) / 2, y0 + 24, 17, C_TEXT, tr("Not shown"), .5f);
        if (g_settings.coop_party_hud && (kind == COOP_PV_PARTY || (kind == COOP_PV_HUD && elem <= 1))) {  // (its size is our hearts')
            CoopPartyRow r = {};
            r.pid = 1, r.tint = tint, r.life = 9, r.life_max = 12, r.stamina = 700, r.stamina_max = 1000;
            snprintf(r.name, sizeof r.name, "%s", who);
            coop_party_paint(dl, &r, 1, sv.p(0, 0).x, sv.p(0, 0).y, sv.s, (hearts + 14) / 15);
        }
        if (head && g_settings.coop_arrow_head) {
            float size = g_settings.coop_arrow_size <= 0 ? .72f : g_settings.coop_arrow_size >= 2 ? 1.45f : 1;
            partner_arrow(sv, 640, 318, IM_PI / 2, size * 1.35f, nullptr);
        }
        if (kind == COOP_PV_ARROW && !head && g_settings.coop_partner_arrow) {
            float size = g_settings.coop_arrow_size <= 0 ? .72f : g_settings.coop_arrow_size >= 2 ? 1.45f : 1;
            float far = g_settings.coop_arrow_dist <= 0 ? .55f : g_settings.coop_arrow_dist >= 2 ? 1.12f : 1;
            char lbl[64];
            snprintf(lbl, sizeof lbl, "%s 24m", who);
            partner_arrow(sv, 640 + 500 * far, 330, 0, size * 1.35f, lbl);
        }
    }
    dl->PopClipRect();
    window(v, T_BOX_LINE, x0, y0, x1, y1, 8, alpha(C_TEXT, .35f));
    return true;
}

// ---- the room's world: made with the room, so only shown there (user, 2026-12-22)
std::string world_name(void) {
    const PvSave &p = pv_save();
    if (connecting()) return tr("The host's world");
    return !p.has ? tr("New adventure") : p.info.place[0] ? p.info.place : tr("Hyrule");
}
Item world_item(void) {
    return Item{A_WORLD, -2, COOP_ROW_BUTTON, 0, tr("World"), world_name(), "", false};
}
// Its picture in a box; false: there is none
bool world_picture(const View &v, float x0, float y0, float x1, float y1) {
    const PvSave &p = pv_save();
    const Tex *t = p.has && !connecting() ? big_shot(p.info) : nullptr;
    v.dl->AddRectFilled(v.p(x0, y0), v.p(x1, y1), IM_COL32(10, 12, 12, 255));
    if (!t && p.has && !connecting() && (view_load(), g_tex[T_VIEW].id)) t = &g_tex[T_VIEW];
    if (t) v.dl->AddImage(t->id, v.p(x0, y0), v.p(x1, y1));
    else image(v, T_EYE, (x0 + x1) / 2, (y0 + y1) / 2, (y1 - y0) * .42f, (y1 - y0) * .42f, alpha(C_TEXT, .55f));
    window(v, T_BOX_LINE, x0, y0, x1, y1, 8, alpha(C_TEXT, .35f));
    return true;
}
// Region, date, time played: a line each, the label then its value at the right; the y after them
float world_lines(const View &v, float x0, float x1, float y, float size, float dy, const char *saved) {
    const PvSave &p = pv_save();
    auto line = [&](const char *label, const std::string &val) {
        if (val.empty()) return;
        text(v, x0, y, size, C_DIM, label);
        text(v, x1, y, size, C_TEXT, val.c_str(), 1, x1 - x0 - text_w(v, size, label) - 12);
        y += dy;
    };
    if (connecting() || !p.has) return y;
    line(tr("Region"), p.info.region);
    line(saved, date_of(p.info.saved));
    char b[48] = "";
    if (p.play >= 0) snprintf(b, sizeof b, "%d h %02d min", (int)(p.play / 3600), (int)(p.play / 60 % 60));
    line(tr("Play time"), b);
    return y;
}
// Beside its large picture
void world_facts(const View &v, float x0, float y0, float x1, float y1) {
    itext(v, x0 + 20, y0 + 25, 22, C_TEXT, world_name().c_str(), 0, x1 - x0 - 40);
    hline(v, x0 + 16, x1 - 14, y0 + 47, alpha(C_TEXT, .35f));
    float y = world_lines(v, x0 + 20, x1 - 20, y0 + 66, 17, 23, tr("Last saved"));
    para(v, x0 + 20, fmaxf(y - 6, y0 + 56), x1 - x0 - 40, 15, C_DIM, tr("Chosen when the room was created."));
}
// Under the players, whatever line is picked: the world, then what the line does
void world_card(const View &v, float x0, float y0, float x1, float y1, const Item &it) {
    const float px0 = x0 + 14, py0 = y0 + 12, pw = 208, ph = 117, tx = px0 + pw + 16;
    world_picture(v, px0, py0, px0 + pw, py0 + ph);
    text(v, tx, py0 + 8, 14, C_BLUE, tr("World"));
    itext(v, tx, py0 + 30, 21, C_TEXT, world_name().c_str(), 0, x1 - tx - 14);
    hline(v, tx, x1 - 14, py0 + 47, alpha(C_TEXT, .35f));
    float y = world_lines(v, tx, x1 - 16, py0 + 62, 15, 21, tr("Saved on"));
    if (connecting() || !pv_save().has)
        para(v, tx, y - 6, x1 - tx - 16, 15, C_DIM, tr(connecting() ? "It arrives when the host lets you in." : "From the beginning"));
    v.dl->PushClipRect(v.p(x0, py0 + ph + 6), v.p(x1, y1 - 2), true);
    float size = 16;
    ImFont *f = g_font ? g_font : ImGui::GetFont();
    while (size > 12 && f->CalcTextSizeA(size * v.s, FLT_MAX, (x1 - x0 - 40) * v.s, it.desc.c_str()).y / v.s > y1 - py0 - ph - 14) size -= .5f;
    para(v, x0 + 16, py0 + ph + 10, x1 - x0 - 32, size, alpha(C_TEXT, .9f), it.desc.c_str());
    v.dl->PopClipRect();
}

// ---- why this game is back at its title screen: a box over it, as the game's own messages
unsigned g_note_seen;
bool g_note, g_note_only;  // up; opened for it alone (the title screen behind, not the co-op screen)
float g_note_in;

int note_draw(const View &v, float W, float H, bool input, unsigned ks, float pulse, float dt) {
    g_note_in = fminf(1, g_note_in + dt * 4);
    float a = g_note_in * g_note_in * (3 - 2 * g_note_in);
    ImDrawList *dl = v.dl;
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, (int)(150 * a)));
    const float x0 = 360, x1 = 920, y0 = 248 + 10 * (1 - a), y1 = y0 + 224;
    dl->AddRectFilledMultiColor(v.p(x0, y0), v.p(x1, y1), IM_COL32(0, 0, 0, (int)(235 * a)), IM_COL32(0, 0, 0, (int)(235 * a)), IM_COL32(8, 10, 10, (int)(215 * a)), IM_COL32(8, 10, 10, (int)(215 * a)));
    window(v, T_FRAME, x0, y0, x1, y1, 48, alpha(C_TEXT, .8f * a));
    image(v, T_EYE_GLOW, 640, y0 + 2, 46 * 314 / 245.f, 52 * 358 / 279.f, alpha(C_BLUE, (.35f + .35f * pulse) * a));
    image(v, T_EYE, 640, y0 + 2, 46, 52, alpha(C_BLUE, a));
    itext(v, 640, y0 + 62, 27, alpha(C_TEXT, a), tr(coop_room_notice()), .5f, x1 - x0 - 40);
    hline(v, x0 + 60, x1 - 60, y0 + 86, alpha(C_TEXT, .3f * a));
    text(v, 640, y0 + 110, 18, alpha(C_TEXT, .85f * a), tr("You are back at your own title screen."), .5f);
    text(v, 640, y0 + 134, 18, alpha(C_TEXT, .85f * a), tr("Your solo saves are as you left them."), .5f);
    const float bx0 = 540, bx1 = 740, by0 = y1 - 62, by1 = y1 - 22;
    box(v, bx0, by0, bx1, by1, true, false, pulse, a);
    itext(v, 640, (by0 + by1) / 2, 22, alpha(C_TEXT, a), "OK", .5f);
    if (!input || g_note_in < .6f) return 0;
    ImVec2 m = ImGui::GetIO().MousePos, p0 = v.p(bx0, by0), p1 = v.p(bx1, by1);
    bool on = m.x >= p0.x && m.x < p1.x && m.y >= p0.y && m.y < p1.y;
    return (ks & (K_A | K_B)) || (on && ImGui::IsMouseClicked(0)) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) ||
           ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
           ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) || ImGui::IsKeyPressed(ImGuiKey_Space, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
}
void note_look(bool only) {  // (a new one since the last)
    unsigned id = coop_room_notice_id();
    if (!id || id == g_note_seen || coop_menu_lobby() || coop_room_restarting()) return;
    g_note_seen = id, g_note = true, g_note_only = only, g_note_in = 0;
}
