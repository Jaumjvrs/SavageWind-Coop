// The host's world as files: see coop_world.h.
#include "coop_world.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <zlib.h>

#include "platform.h"  // (Windows: mkdir with a mode)
#include "services/save_profiles.h"

#define PATH 1200
#define FILE_MAX (16u << 20)

bool world_id_valid(const char *id) {
    for (int k = 0; k < WORLD_ID_CAP - 1; k++)
        if (!isxdigit((unsigned char)id[k])) return false;
    return id[WORLD_ID_CAP - 1] == 0;
}

static bool id_path(const char *save_dir, char *out, size_t cap) {
    return snprintf(out, cap, "%s.world", save_dir) < (int)cap;
}

static bool id_read(const char *save_dir, char id[WORLD_ID_CAP]) {
    char p[PATH];
    memset(id, 0, WORLD_ID_CAP);
    FILE *f = id_path(save_dir, p, sizeof p) ? fopen(p, "rb") : NULL;
    if (!f) return false;
    size_t n = fread(id, 1, WORLD_ID_CAP - 1, f);
    fclose(f);
    return n == WORLD_ID_CAP - 1 && world_id_valid(id);
}

static bool id_write(const char *save_dir, const char *id) {
    char p[PATH];
    FILE *f = id_path(save_dir, p, sizeof p) ? fopen(p, "wb") : NULL;
    if (!f) return false;
    bool ok = fprintf(f, "%s\n", id) > 0;
    return fclose(f) == 0 && ok;
}

bool world_id_set(const char *save_dir, const char *id) { return world_id_valid(id) && id_write(save_dir, id); }

bool world_id(const char *save_dir, char id[WORLD_ID_CAP]) {
    if (id_read(save_dir, id)) return true;
    uint64_t v = plat_now_ns() ^ (uint64_t)time(NULL) << 20 ^ (uint64_t)(uintptr_t)id;
    v = (v ^ v >> 31) * 0x9e3779b97f4a7c15ull;
    snprintf(id, WORLD_ID_CAP, "%08x", (unsigned)(v >> 32));
    return id_write(save_dir, id);
}

// ------------------------------------------------------------------ names
// A plain file name: letters, digits, _ and ., not starting with a dot (no separator, drive or parent can be in it)
static bool plain(const char *s, size_t n) {
    if (!n || n > 40 || s[0] == '.') return false;
    for (size_t k = 0; k < n; k++)
        if (!isalnum((unsigned char)s[k]) && s[k] != '_' && s[k] != '.') return false;
    return true;
}
static bool folder_ok(const char *s, size_t n) {  // a slot, or the tracker's
    return (n == 1 && s[0] >= '0' && s[0] <= '7') || (n == 7 && !memcmp(s, "tracker", 7));
}
// "<folder>/<file>.sav or .jpg" and nothing else: what comes from the network is written nowhere but there
static bool name_ok(const char *s) {
    const char *sl = strchr(s, '/');
    if (!sl || !folder_ok(s, (size_t)(sl - s)) || !plain(sl + 1, strlen(sl + 1)) || strlen(sl + 1) <= 4) return false;
    const char *ext = s + strlen(s) - 4;
    return !strcmp(ext, ".sav") || !strcmp(ext, ".jpg");
}

void world_profile(const char *host, const char *id, char *out, size_t cap) {
    char n[16];
    int k = 0;
    for (; *host && k < 14; host++)
        if ((unsigned char)*host < 128 && isalnum((unsigned char)*host)) n[k++] = *host;
    n[k] = 0;
    snprintf(out, cap, "World %s%s%s", n, k ? " " : "", id);
}

bool world_have(const char *profile) {
    char dir[PATH], id[WORLD_ID_CAP];
    return sp_save_dir(NULL, profile, dir, sizeof dir) && id_read(dir, id);
}

// ------------------------------------------------------------------ packing
typedef struct { uint8_t *p; size_t n, cap; } Buf;
static bool put(Buf *b, const void *d, size_t n) {
    if (b->n + n > WORLD_RAW_MAX) return false;
    if (b->n + n > b->cap) {
        size_t c = b->cap ? b->cap : 1u << 20;
        while (c < b->n + n) c *= 2;
        uint8_t *q = realloc(b->p, c);
        if (!q) return false;
        b->p = q, b->cap = c;
    }
    memcpy(b->p + b->n, d, n);
    b->n += n;
    return true;
}

static uint8_t *file_read(const char *path, uint32_t *size) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > (long long)FILE_MAX) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *d = malloc((size_t)st.st_size + 1);
    size_t got = d ? fread(d, 1, (size_t)st.st_size, f) : 0;
    fclose(f);
    if (!d || got != (size_t)st.st_size) { free(d); return NULL; }
    *size = (uint32_t)got;
    return d;
}

static bool pack_folder(const char *save_dir, const char *folder, Buf *b, int *files, int *saves, char *why, size_t cap) {
    char dir[PATH], path[PATH + 80], name[64];
    snprintf(dir, sizeof dir, "%s/save_0/%s", save_dir, folder);
    DIR *d = opendir(dir);
    if (!d) return true;  // (a slot never used)
    struct dirent *e;
    bool ok = true;
    while (ok && (e = readdir(d))) {
        if (strlen(e->d_name) > 40) continue;
        snprintf(name, sizeof name, "%s/%.40s", folder, e->d_name);
        if (!name_ok(name)) continue;
        snprintf(path, sizeof path, "%s/%.40s", dir, e->d_name);
        uint32_t size = 0;
        uint8_t *data = file_read(path, &size), nl = (uint8_t)strlen(name);
        if (!data) { snprintf(why, cap, "can't read %s", path); ok = false; break; }
        ok = ++*files <= WORLD_FILES_MAX && put(b, &nl, 1) && put(b, name, nl) && put(b, &size, 4) && put(b, data, size);
        if (!ok) snprintf(why, cap, "the save is too big");
        if (!strcmp(e->d_name, "game_data.sav")) ++*saves;
        free(data);
    }
    closedir(d);
    return ok;
}

static const char *const folders[] = {"0", "1", "2", "3", "4", "5", "6", "7", "tracker"};

uint64_t world_stamp(const char *save_dir, int64_t *newest) {
    uint64_t v = 1469598103934665603ull;
    *newest = 0;
    for (size_t k = 0; k < sizeof folders / sizeof *folders; k++) {
        char dir[PATH], path[PATH + 80];
        snprintf(dir, sizeof dir, "%s/save_0/%s", save_dir, folders[k]);
        DIR *d = opendir(dir);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            struct stat st;
            if (e->d_name[0] == '.' || strlen(e->d_name) > 40) continue;
            snprintf(path, sizeof path, "%s/%.40s", dir, e->d_name);
            if (stat(path, &st) != 0) continue;
            if ((int64_t)st.st_mtime > *newest) *newest = (int64_t)st.st_mtime;
            v = (v ^ (uint64_t)st.st_mtime) * 1099511628211ull;
            v = (v ^ (uint64_t)st.st_size) * 1099511628211ull;
        }
        if (d) closedir(d);
    }
    return v;
}

bool world_pack(const char *save_dir, WorldPack *p, char *why, size_t cap) {
    memset(p, 0, sizeof *p);
    Buf b = {0};
    int files = 0, saves = 0;
    bool ok = true;
    for (size_t k = 0; ok && k < sizeof folders / sizeof *folders; k++)
        ok = pack_folder(save_dir, folders[k], &b, &files, &saves, why, cap);
    if (ok && !saves) snprintf(why, cap, "no save in %s yet", save_dir), ok = false;
    uLongf n = ok ? compressBound((uLong)b.n) : 0;
    if (ok && !(p->data = malloc(n))) snprintf(why, cap, "out of memory"), ok = false;
    if (ok && compress2(p->data, &n, b.p, (uLong)b.n, 1) != Z_OK) snprintf(why, cap, "can't pack it"), ok = false;
    if (ok) p->n = (uint32_t)n, p->raw = (uint32_t)b.n, p->crc = (uint32_t)crc32(0, b.p, (uInt)b.n);
    else free(p->data), p->data = NULL;
    free(b.p);
    return ok;
}

// ------------------------------------------------------------------ unpacking
static bool file_write(const char *path, const void *d, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(d, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

// each file of the raw bytes: checked (dir NULL), then written under dir
static bool walk(const uint8_t *raw, size_t n, const char *dir, char *why, size_t cap) {
    size_t o = 0;
    int files = 0, saves = 0;
    while (o < n) {
        size_t nl = raw[o++];
        char name[64], path[PATH + 80];
        uint32_t size;
        if (!nl || nl >= sizeof name || n - o < nl + 4) { snprintf(why, cap, "a broken pack"); return false; }
        memcpy(name, raw + o, nl), name[nl] = 0, o += nl;
        memcpy(&size, raw + o, 4), o += 4;
        if (strlen(name) != nl || !name_ok(name) || size > FILE_MAX || n - o < size || ++files > WORLD_FILES_MAX) {
            snprintf(why, cap, "a file that isn't a save's in it");
            return false;
        }
        if (strstr(name, "/game_data.sav")) saves++;
        if (dir) {
            snprintf(path, sizeof path, "%s/%.*s", dir, (int)strcspn(name, "/"), name);
            mkdir(path, 0755);  // (there already: fine)
            snprintf(path, sizeof path, "%s/%s", dir, name);
            if (!file_write(path, raw + o, size)) {
                snprintf(why, cap, "can't write %s: %s", path, strerror(errno));
                return false;
            }
        }
        o += size;
    }
    if (!saves) snprintf(why, cap, "no save in it");
    return saves > 0;
}

// the raw bytes of a pack that is whole and holds a save's files alone (free it); NULL: refused
static uint8_t *checked(const WorldPack *p, char *why, size_t cap) {
    uint8_t *raw = p->raw && p->raw <= WORLD_RAW_MAX ? malloc(p->raw) : NULL;
    uLongf n = p->raw;
    bool ok = raw && uncompress(raw, &n, p->data, p->n) == Z_OK && n == p->raw && (uint32_t)crc32(0, raw, (uInt)n) == p->crc;
    if (!ok) snprintf(why, cap, "a broken pack");
    if (ok && walk(raw, n, NULL, why, cap)) return raw;
    free(raw);
    return NULL;
}

bool world_unpack(const WorldPack *p, const char *profile, const char *id, const char *own_save, char *why, size_t cap) {
    char dir[PATH], s0[PATH + 16], from[PATH + 32], to[PATH + 48];
    if (!world_id_valid(id)) { snprintf(why, cap, "a broken pack"); return false; }
    uint8_t *raw = checked(p, why, cap);  // (all of it looked at before anything here changes)
    size_t n = p->raw;
    bool ok = raw != NULL;
    if (ok && world_have(profile)) {
        char old[SP_NAME_MAX + 1];
        snprintf(old, sizeof old, "Old world %.8s %08x", id, (unsigned)time(NULL));
        if (sp_rename(NULL, profile, old) != SP_OK) snprintf(why, cap, "can't keep the one there: %s", sp_detail()), ok = false;
    } else if (ok) {
        SpCode c = sp_delete(NULL, profile);  // (one that never got whole: no id file in it, so never played)
        if (c != SP_OK && c != SP_NOT_FOUND) snprintf(why, cap, "can't clear a broken one: %s", sp_detail()), ok = false;
    }
    if (ok && (sp_create(NULL, profile) != SP_OK || !sp_save_dir(NULL, profile, dir, sizeof dir))) {
        snprintf(why, cap, "can't make the profile: %s", sp_detail());
        ok = false;
    } else if (ok) {
        snprintf(s0, sizeof s0, "%s/save_0", dir);
        ok = mkdir(s0, 0755) == 0;
        if (!ok) snprintf(why, cap, "can't make %s", s0);
        ok = ok && walk(raw, n, s0, why, cap);
        snprintf(from, sizeof from, "%s/save_0/option.sav", own_save);
        snprintf(to, sizeof to, "%s/option.sav", s0);
        uint32_t on = 0;
        uint8_t *o = ok ? file_read(from, &on) : NULL;  // (his own settings; none: the game makes them)
        if (o) file_write(to, o, on), free(o);
        if (ok && !id_write(dir, id)) snprintf(why, cap, "can't write in %s", dir), ok = false;  // (last: it is whole)
        if (!ok) sp_delete(NULL, profile);
    }
    free(raw);
    return ok;
}

// ------------------------------------------------------------------ the others' saves, at the host's
typedef struct { char magic[4]; uint32_t n, raw, crc; char name[24]; } GuestHead;

static bool guest_path(const char *id, const char *key, const char *end, char *out, size_t cap) {
    return world_id_valid(id) && world_id_valid(key) &&
           snprintf(out, cap, "coop-guests/%s/%s%s", id, key, end) < (int)cap;
}

bool world_guest_save(const char *id, const char *key, const char *name, const WorldPack *p, char *why, size_t cap) {
    char path[200], old[200], tmp[200], dir[64];
    if (!guest_path(id, key, ".world", path, sizeof path) || p->n > WORLD_GUEST_MAX) {
        snprintf(why, cap, "refused");
        return false;
    }
    uint8_t *raw = checked(p, why, cap);
    if (!raw) return false;
    free(raw);
    guest_path(id, key, ".old", old, sizeof old), guest_path(id, key, ".tmp", tmp, sizeof tmp);
    mkdir("coop-guests", 0755);
    snprintf(dir, sizeof dir, "coop-guests/%s", id);
    mkdir(dir, 0755);
    GuestHead h = {.magic = {'S', 'W', 'G', '1'}, .n = p->n, .raw = p->raw, .crc = p->crc};
    snprintf(h.name, sizeof h.name, "%s", name);
    FILE *f = fopen(tmp, "wb");
    bool ok = f && fwrite(&h, sizeof h, 1, f) == 1 && fwrite(p->data, 1, p->n, f) == p->n;
    if (f) ok = fclose(f) == 0 && ok;
    if (ok) {  // (at each moment a whole one is there, under one name or the other)
        struct stat st;
        if (stat(path, &st) == 0) remove(old), rename(path, old);
        ok = rename(tmp, path) == 0;
    }
    if (!ok) snprintf(why, cap, "can't write %s: %s", path, strerror(errno)), remove(tmp);
    return ok;
}

bool world_guest_load(const char *id, const char *key, WorldPack *p) {
    static const char *const ends[] = {".world", ".old"};
    memset(p, 0, sizeof *p);
    for (int k = 0; k < 2; k++) {
        char path[200], why[300];
        GuestHead h;
        FILE *f = guest_path(id, key, ends[k], path, sizeof path) ? fopen(path, "rb") : NULL;
        if (!f) continue;
        bool ok = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, "SWG1", 4) && h.n && h.n <= WORLD_GUEST_MAX &&
                  (p->data = malloc(h.n)) && fread(p->data, 1, h.n, f) == h.n;
        fclose(f);
        if (ok) {
            p->n = h.n, p->raw = h.raw, p->crc = h.crc;
            uint8_t *raw = checked(p, why, sizeof why);
            ok = raw != NULL;
            free(raw);
        }
        if (ok) return true;
        free(p->data);
        memset(p, 0, sizeof *p);
    }
    return false;
}

void world_guests_forget(const char *id) {
    char dir[64], p[400];
    if (!world_id_valid(id)) return;
    snprintf(dir, sizeof dir, "coop-guests/%s", id);
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {  // (only the files made here: a player's key and one of these ends)
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || (strcmp(dot, ".world") && strcmp(dot, ".old") && strcmp(dot, ".tmp"))) continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        remove(p);
    }
    closedir(d);
    rmdir(dir);
}

uint32_t world_kept(const char *save_dir) {
    char p[PATH];
    unsigned v = 0;
    snprintf(p, sizeof p, "%s.world-kept", save_dir);
    FILE *f = fopen(p, "rb");
    if (f && fscanf(f, "%8x", &v) != 1) v = 0;
    if (f) fclose(f);
    return v;
}
void world_set_kept(const char *save_dir, uint32_t crc) {
    char p[PATH];
    snprintf(p, sizeof p, "%s.world-kept", save_dir);
    FILE *f = fopen(p, "wb");
    if (f) fprintf(f, "%08x\n", (unsigned)crc), fclose(f);
}
