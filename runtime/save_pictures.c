// (LOBBYUI) Large pictures of the saves: save_pictures.h
#include "save_pictures.h"

#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "imageload.h"
#include "paths.h"
#include "rt.h"

#define KEPT 3          // the last pictures taken: an autosave may come between the save dialog's picture and its save
#define FILES_MAX 300   // on disk (about 0.4 MB each), the oldest go first
#define SMALL_W 32      // the size two pictures are compared at
#define SMALL_H 18

typedef struct { uint8_t *px; uint8_t small[SMALL_W * SMALL_H * 3]; unsigned at; } Taken;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER, file_lock = PTHREAD_MUTEX_INITIALIZER;
static Taken taken[KEPT];
static unsigned taken_n;

bool save_pictures_on(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("SAVAGEWIND_SAVE_PICTURES"); on = !e || atoi(e) != 0; }
    return on;
}

// Means of the blocks of a picture
static void shrink(const uint8_t *px, int w, int h, uint8_t *out) {
    for (int y = 0; y < SMALL_H; y++)
        for (int x = 0; x < SMALL_W; x++) {
            int x0 = x * w / SMALL_W, x1 = (x + 1) * w / SMALL_W, y0 = y * h / SMALL_H, y1 = (y + 1) * h / SMALL_H, n = 0;
            unsigned c[3] = {0};
            int sx = w > 512 ? 4 : 1;  // (every fourth texel of a large one)
            for (int j = y0; j < y1; j += sx)
                for (int i = x0; i < x1; i += sx, n++)
                    for (int k = 0; k < 3; k++) c[k] += px[(j * w + i) * 4 + k];
            for (int k = 0; k < 3; k++) out[(y * SMALL_W + x) * 3 + k] = (uint8_t)(c[k] / (n ? n : 1));
        }
}
static float apart(const uint8_t *a, const uint8_t *b) {
    unsigned d = 0;
    for (int i = 0; i < SMALL_W * SMALL_H * 3; i++) d += (unsigned)abs(a[i] - b[i]);
    return (float)d / (SMALL_W * SMALL_H * 3);
}

void save_picture_taken(const uint8_t *rgba) {
    size_t n = (size_t)SAVE_PIC_W * SAVE_PIC_H * 4;
    uint8_t *px = malloc(n);
    if (!px) return;
    memcpy(px, rgba, n);
    Taken t = {.px = px};
    shrink(px, SAVE_PIC_W, SAVE_PIC_H, t.small);
    pthread_mutex_lock(&lock);
    t.at = ++taken_n;
    Taken *o = &taken[t.at % KEPT];
    free(o->px);
    *o = t;
    pthread_mutex_unlock(&lock);
}

static bool folder(char *out, size_t cap) {
    int n = snprintf(out, cap, "%s/save-pictures", rt_data_root());
    return n > 0 && (size_t)n < cap;
}
// The name for a caption.jpg: its content's (FNV-1a, 64 bits)
static bool name_of(const char *caption, char *out, size_t cap) {
    FILE *f = fopen(caption, "rb");
    if (!f) return false;
    uint64_t h = 0xcbf29ce484222325ull;
    uint8_t buf[4096];
    size_t n, all = 0;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0 && all < (4u << 20)) {
        for (size_t i = 0; i < n; i++) h = (h ^ buf[i]) * 0x100000001b3ull;
        all += n;
    }
    fclose(f);
    char dir[1100];
    if (all < 64 || !folder(dir, sizeof dir)) return false;
    int k = snprintf(out, cap, "%s/%016llx.jpg", dir, (unsigned long long)h);
    return k > 0 && (size_t)k < cap;
}

bool save_picture_find(const char *caption, char *out, size_t cap) { return name_of(caption, out, cap) && !access(out, R_OK); }

static void prune(void) {
    char dir[1100], p[1400], old[1400] = "";
    if (!folder(dir, sizeof dir)) return;
    DIR *d = opendir(dir);
    if (!d) return;
    int n = 0;
    time_t oldest = 0;
    for (struct dirent *e; (e = readdir(d));) {
        size_t l = strlen(e->d_name);
        if (l != 20 || strcmp(e->d_name + 16, ".jpg")) continue;  // (only those made here)
        struct stat sb;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (stat(p, &sb)) continue;
        if (!n++ || sb.st_mtime < oldest) oldest = sb.st_mtime, snprintf(old, sizeof old, "%s", p);
    }
    closedir(d);
    if (n > FILES_MAX && *old) remove(old);
}

static void *keep(void *arg) {
    char *caption = arg, out[1400], tmp[1410], dir[1100];
    pthread_mutex_lock(&file_lock);
    int w = 0, h = 0;
    uint8_t *px = NULL, *small = NULL;
    if (name_of(caption, out, sizeof out) && access(out, F_OK) && (small = rt_image_rgba(caption, &w, &h)) && w >= SMALL_W && h >= SMALL_H) {
        uint8_t s[SMALL_W * SMALL_H * 3];
        shrink(small, w, h, s);
        float best = 1e9f;
        pthread_mutex_lock(&lock);
        const Taken *b = NULL;
        for (int i = 0; i < KEPT; i++)
            if (taken[i].px) {
                float a = apart(s, taken[i].small);
                if (a < best || (a == best && taken[i].at > b->at)) best = a, b = &taken[i];
            }
        size_t n = (size_t)SAVE_PIC_W * SAVE_PIC_H * 4;
        if (b && best < 8 && (px = malloc(n))) memcpy(px, b->px, n);  // (the same picture, but for the JPEG's losses)
        pthread_mutex_unlock(&lock);
        bool ok = false;
        if (px && folder(dir, sizeof dir)) {
            mkdir(dir, 0755);  // (there already: fine)
            snprintf(tmp, sizeof tmp, "%s.tmp", out);
            ok = rt_save_jpg(tmp, px, SAVE_PIC_W, SAVE_PIC_H, 88) && !rename(tmp, out);
            if (!ok) remove(tmp);
            else prune();
        }
        LOG("[save-picture] %s: %s (apart %.1f)\n", caption, ok ? out : "no large one", best > 1e8f ? -1.0 : best);
    }
    rt_image_free(small);
    free(px);
    pthread_mutex_unlock(&file_lock);
    free(caption);
    return NULL;
}

void save_picture_wrote(const char *caption_path) {
    if (!save_pictures_on()) return;
    char *p = strdup(caption_path);
    pthread_t t;
    if (!p) return;
    if (pthread_create(&t, NULL, keep, p)) free(p);
    else pthread_detach(t);
}
