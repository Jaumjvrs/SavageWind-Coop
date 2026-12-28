// (LOBBYUI) The save slots as the game's Load list shows them: see coop_saves.h.
//
// caption.sav is a save like game_data.sav: a 12-byte header, then (CRC-32 of the flag's name, value) pairs, a string64
// as sixteen pairs of the same name, four letters each.
#include "coop_saves.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "game_place.h"
#include "hle.h"
#include "services/save_profiles.h"

#define H_TIME 0x0ba7cf40u      // LastSaveTime_Lower
#define H_LOCATION 0x46d266b6u  // SaveLocationName
#define H_DISTRICT 0xf26f1a02u  // SaveDistrictName
#define H_DUNGEON 0x12009552u   // SaveDungeonName
#define H_AUTO 0x4acb5004u      // IsSaveByAuto
#define H_HARD 0xe51256e2u      // AoC_HardMode_Enabled

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static uint32_t crc_name(const char *s) {
    uint32_t c = ~0u;
    for (; *s; s++) {
        c ^= (uint8_t)*s;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xedb88320u & -(c & 1));
    }
    return ~c;
}

// malloc'd; NULL: not there, or not a Switch save (little-endian)
static uint8_t *read_save(const char *path, size_t max, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = len >= 20 && (size_t)len <= max ? malloc((size_t)len) : NULL;
    if (d && (fread(d, 1, (size_t)len, f) != (size_t)len || rd32(d + 4) != 0xffffffffu || rd32(d + 8) != 1)) free(d), d = NULL;
    fclose(f);
    *n = d ? (size_t)len : 0;
    return d;
}

static bool read_caption(CoopSaveInfo *s) {
    char p[1240], loc[68] = "", area[68] = "", dun[68] = "";
    snprintf(p, sizeof p, "%s/caption.sav", s->dir);
    size_t n;
    uint8_t *d = read_save(p, 1 << 16, &n);
    if (!d) return false;
    size_t nl = 0, na = 0, nd = 0;
    for (size_t o = 12; o + 8 <= n; o += 8) {
        uint32_t h = rd32(d + o), v = rd32(d + o + 4);
        char *t = h == H_LOCATION ? loc : h == H_DISTRICT ? area : h == H_DUNGEON ? dun : NULL;
        size_t *k = h == H_LOCATION ? &nl : h == H_DISTRICT ? &na : &nd;
        if (t && *k < 64) memcpy(t + *k, d + o + 4, 4), *k += 4, t[*k] = 0;
        else if (h == H_TIME) s->saved = v;
        else if (h == H_AUTO) s->autosave = v != 0;
        else if (h == H_HARD) s->hard = v != 0;
    }
    free(d);
    if (!game_place_label(area, s->region, sizeof s->region)) s->region[0] = 0;
    if (!game_place_label(dun, s->place, sizeof s->place) && !game_place_label(loc, s->place, sizeof s->place)) {
        memcpy(s->place, s->region, sizeof s->place);
        s->region[0] = 0;
    }
    return true;
}

int coop_saves_slots(const char *profile, CoopSaveInfo *out, int cap) {
    char root[1100];
    int n = 0;
    if (!sp_save_dir(NULL, profile, root, sizeof root)) return 0;
    for (int i = 0; i < COOP_SAVE_SLOTS && n < cap; i++) {
        CoopSaveInfo s;
        memset(&s, 0, sizeof s);
        snprintf(s.profile, sizeof s.profile, "%s", profile);
        snprintf(s.slot, sizeof s.slot, "%d", i);
        snprintf(s.dir, sizeof s.dir, "%s/save_0/%d", root, i);
        char gd[1240];
        snprintf(gd, sizeof gd, "%s/game_data.sav", s.dir);
        if (access(gd, 0) || !read_caption(&s)) continue;
        int k = n++;
        for (; k > 0 && out[k - 1].saved < s.saved; k--) out[k] = out[k - 1];
        out[k] = s;
    }
    return n;
}

bool coop_saves_picture(const CoopSaveInfo *s, char *path, size_t cap) {
    snprintf(path, cap, "%s/caption.jpg", s->dir);
    if (!access(path, 0)) return true;
    const char *end = strrchr(s->dir, '/');
    int64_t best = -1;
    for (int i = 0; end && i < COOP_SAVE_SLOTS; i++) {
        CoopSaveInfo o;
        char jpg[1240];
        memset(&o, 0, sizeof o);
        snprintf(o.dir, sizeof o.dir, "%.*s/%d", (int)(end - s->dir), s->dir, i);
        snprintf(jpg, sizeof jpg, "%s/caption.jpg", o.dir);
        if (access(jpg, 0) || !read_caption(&o) || strcmp(o.place, s->place) || o.saved <= best) continue;
        best = o.saved;
        snprintf(path, cap, "%s", jpg);
    }
    return best >= 0;
}

int64_t coop_saves_play_seconds(const CoopSaveInfo *s) {
    char p[1240];
    size_t n;
    int64_t sec = -1;
    snprintf(p, sizeof p, "%s/game_data.sav", s->dir);
    uint8_t *d = read_save(p, 1 << 24, &n);
    if (!d) return -1;
    uint32_t want = crc_name("PlayReport_PlayTime");
    for (size_t o = 12; o + 8 <= n; o += 8)
        if (rd32(d + o) == want) {
            int32_t v = (int32_t)rd32(d + o + 4);
            if (v >= 0 && v < 100000 * 3600) sec = v;
            break;
        }
    free(d);
    return sec;
}

bool coop_saves_outfit(const CoopSaveInfo *s, CoopSaveOutfit *out) {
    memset(out, 0, sizeof *out);
    out->hearts = 3;
    char p[1240];
    size_t n;
    snprintf(p, sizeof p, "%s/game_data.sav", s->dir);
    uint8_t *d = read_save(p, 1 << 24, &n);
    if (!d) return false;
    // (the pouch: a name of 64 bytes, a number and "worn" for each place, each list in the pouch's order)
    enum { PLACES = 420 };
    static const char *const part[3] = {"_Head", "_Upper", "_Lower"};
    char(*name)[68] = calloc(PLACES, sizeof *name);
    uint32_t h_item = crc_name("PorchItem"), h_val = crc_name("PorchItem_Value1"), h_worn = crc_name("PorchItem_EquipFlag"), h_life = crc_name("MaxHartValue");
    int32_t val[PLACES] = {0};
    bool worn[PLACES] = {0};
    size_t ni = 0, nv = 0, nw = 0;
    for (size_t o = 12; name && o + 8 <= n; o += 8) {
        uint32_t h = rd32(d + o), v = rd32(d + o + 4);
        if (h == h_item) { if (ni / 16 < PLACES) memcpy(name[ni / 16] + ni % 16 * 4, d + o + 4, 4); ni++; }
        else if (h == h_val) { if (nv < PLACES) val[nv] = (int32_t)v; nv++; }
        else if (h == h_worn) { if (nw < PLACES) worn[nw] = v != 0; nw++; }
        else if (h == h_life && v >= 4 && v <= 120) out->hearts = (int)v / 4;
    }
    for (int i = 0; name && i < PLACES; i++) {
        if (!worn[i] || strncmp(name[i], "Armor_", 6) || strlen(name[i]) >= sizeof out->armor[0]) continue;
        for (int k = 0; k < 3; k++)
            if (strstr(name[i], part[k])) {
                snprintf(out->armor[k], sizeof out->armor[k], "%s", name[i]);
                out->dye[k] = val[i] >= 0 && val[i] < 16 ? val[i] : 0;
            }
    }
    free(name), free(d);
    return true;
}

void coop_saves_keep_slot(const char *profile, const char *slot) {
    char root[1100], kept[1240];
    if (!slot || !*slot || !sp_save_dir(NULL, profile, root, sizeof root)) return;
    snprintf(kept, sizeof kept, "%s/save_0/%s/game_data.sav", root, slot);
    if (access(kept, 0)) return;  // (it isn't there: nothing goes)
    for (int i = 0; i < COOP_SAVE_SLOTS; i++) {
        char num[8], dir[1200], f[1240];
        snprintf(num, sizeof num, "%d", i);
        if (!strcmp(num, slot)) continue;
        snprintf(dir, sizeof dir, "%s/save_0/%d", root, i);
        static const char *const files[] = {"game_data.sav", "caption.sav", "caption.jpg"};
        for (int k = 0; k < 3; k++) snprintf(f, sizeof f, "%s/%s", dir, files[k]), remove(f);
        rmdir(dir);
    }
    LOG("[room] \"%s\" begins from the solo save's slot %s\n", profile, slot);
}
