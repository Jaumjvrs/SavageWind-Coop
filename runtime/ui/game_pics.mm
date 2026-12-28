// Pictures out of the player's own game files: see game_pics.h.
#include "game_pics.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" {
extern const char *g_romfs_dir;  // (rt.h, which is C)
#include "../services/archive.h"
#include "../nvn/tegra.h"
}

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }

std::vector<uint8_t> game_read_file(const char *path) {
    std::vector<uint8_t> v;
    FILE *f = fopen(path, "rb");
    if (!f) return v;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n > 0) {
        v.resize((size_t)n);
        if (fread(v.data(), 1, v.size(), f) != v.size()) v.clear();
    }
    fclose(f);
    return v;
}

// One BC1 colour block (8 bytes) into 16 RGBA pixels; four: always the four-colour mode (BC3's colour part)
static void bc1_block(const uint8_t *b, uint8_t out[16][4], bool four) {
    unsigned c0 = b[0] | b[1] << 8, c1 = b[2] | b[3] << 8;
    uint32_t bits = rd32(b + 4);
    uint8_t pal[4][4];
    for (int i = 0; i < 2; i++) {
        unsigned c = i ? c1 : c0;
        pal[i][0] = (uint8_t)((c >> 11 & 31) * 255 / 31);
        pal[i][1] = (uint8_t)((c >> 5 & 63) * 255 / 63);
        pal[i][2] = (uint8_t)((c & 31) * 255 / 31);
        pal[i][3] = 255;
    }
    for (int j = 0; j < 3; j++) {
        if (four || c0 > c1) {
            pal[2][j] = (uint8_t)((2 * pal[0][j] + pal[1][j]) / 3);
            pal[3][j] = (uint8_t)((pal[0][j] + 2 * pal[1][j]) / 3);
        } else {
            pal[2][j] = (uint8_t)((pal[0][j] + pal[1][j]) / 2);
            pal[3][j] = 0;
        }
    }
    pal[2][3] = 255;
    pal[3][3] = (four || c0 > c1) ? 255 : 0;
    for (int i = 0; i < 16; i++) memcpy(out[i], pal[bits >> (2 * i) & 3], 4);
}

// One BC4 block (8 bytes) into 16 values
static void bc4_block(const uint8_t *k, uint8_t out[16]) {
    unsigned r0 = k[0], r1 = k[1], pal[8] = {r0, r1};
    if (r0 > r1)
        for (int i = 1; i < 7; i++) pal[i + 1] = ((7 - i) * r0 + i * r1) / 7;
    else {
        for (int i = 1; i < 5; i++) pal[i + 1] = ((5 - i) * r0 + i * r1) / 5;
        pal[6] = 0, pal[7] = 255;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; i++) bits |= (uint64_t)k[2 + i] << (8 * i);
    for (int i = 0; i < 16; i++) out[i] = (uint8_t)pal[bits >> (3 * i) & 7];
}

// The texture called name (its name up to the '^' the layouts add) of a BNTX as RGBA; BC4 (the game's masks, which it
// colours): white, the value as alpha. Empty: not there or a format not read here.
std::vector<uint8_t> game_bntx_rgba(const uint8_t *d, size_t n, const char *name, int *ow, int *oh) {
    std::vector<uint8_t> out;
    if (n < 0x30 || memcmp(d, "BNTX", 4)) return out;
    uint32_t count = rd32(d + 0x24);
    uint64_t info = rd64(d + 0x28);
    size_t nl = strlen(name);
    for (uint32_t i = 0; i < count && info + 8ull * (i + 1) <= n; i++) {
        uint64_t b = rd64(d + info + 8ull * i);
        if (b + 0x78 > n || memcmp(d + b, "BRTI", 4)) continue;
        uint64_t name_a = rd64(d + b + 0x60), ptrs = rd64(d + b + 0x70);
        if (name_a + 2 > n) continue;
        unsigned len = d[name_a] | d[name_a + 1] << 8;
        const char *tn = (const char *)d + name_a + 2;
        if (name_a + 2 + len > n || len < nl || memcmp(tn, name, nl) || (len > nl && tn[nl] != '^')) continue;
        uint32_t fmt = rd32(d + b + 0x1c), w = rd32(d + b + 0x24), h = rd32(d + b + 0x28), bhl = rd32(d + b + 0x34);
        uint32_t size = rd32(d + b + 0x50);
        if (ptrs + 8 > n) return out;
        uint64_t data = rd64(d + ptrs);
        if (data + size > n || !w || !h || w > 4096 || h > 4096 || bhl > 5) return out;
        bool bc = fmt >> 8 == 0x1a || fmt >> 8 == 0x1c || fmt >> 8 == 0x1d || fmt >> 8 == 0x1e;
        uint32_t bpb = fmt >> 8 == 0x0b ? 4 : fmt >> 8 == 0x02 ? 1 : fmt >> 8 == 0x09 ? 2 : fmt >> 8 == 0x1a || fmt >> 8 == 0x1d ? 8 : fmt >> 8 == 0x1c || fmt >> 8 == 0x1e ? 16 : 0;
        if (!bpb) return out;
        uint32_t wb = bc ? (w + 3) / 4 : w, hb = bc ? (h + 3) / 4 : h;
        std::vector<uint8_t> lin((size_t)wb * hb * bpb);
        // (the swizzled size the deswizzle reads: rows of GOBs, 64 bytes wide, 8 << bhl rows high)
        uint64_t gob_rows = 8ull << bhl, rows = (hb + gob_rows - 1) / gob_rows * gob_rows;
        uint64_t need = ((uint64_t)wb * bpb + 63) / 64 * 64 * rows;
        if (need > size) return out;
        tegra_deswizzle(d + data, lin.data(), wb, hb, 1, bpb, bhl, 0);
        out.resize((size_t)w * h * 4);
        if (bpb == 1) {  // (R8, a mask as BC4)
            for (size_t k = 0; k < (size_t)w * h; k++) out[k * 4] = out[k * 4 + 1] = out[k * 4 + 2] = 255, out[k * 4 + 3] = lin[k];
        } else if (bpb == 2) {  // (R8G8: a grey and its alpha, as BC5)
            for (size_t k = 0; k < (size_t)w * h; k++) out[k * 4] = out[k * 4 + 1] = out[k * 4 + 2] = lin[k * 2], out[k * 4 + 3] = lin[k * 2 + 1];
        } else if (!bc) {
            memcpy(out.data(), lin.data(), out.size());
        } else {
            for (uint32_t by = 0; by < hb; by++)
                for (uint32_t bx = 0; bx < wb; bx++) {
                    const uint8_t *k = &lin[((size_t)by * wb + bx) * bpb];
                    uint8_t px[16][4], a[16];
                    if (fmt >> 8 == 0x1d) {
                        bc4_block(k, a);
                        for (int p = 0; p < 16; p++) px[p][0] = px[p][1] = px[p][2] = 255, px[p][3] = a[p];
                    } else if (fmt >> 8 == 0x1e) {
                        uint8_t l[16];
                        bc4_block(k, l), bc4_block(k + 8, a);
                        for (int p = 0; p < 16; p++) px[p][0] = px[p][1] = px[p][2] = l[p], px[p][3] = a[p];
                    } else if (fmt >> 8 == 0x1c) {
                        bc4_block(k, a);
                        bc1_block(k + 8, px, true);
                        for (int p = 0; p < 16; p++) px[p][3] = a[p];
                    } else {
                        bc1_block(k, px, false);
                    }
                    for (int p = 0; p < 16; p++) {
                        uint32_t x = bx * 4 + p % 4, y = by * 4 + p / 4;
                        if (x < w && y < h) memcpy(&out[((size_t)y * w + x) * 4], px[p], 4);
                    }
                }
        }
        *ow = (int)w, *oh = (int)h;
        return out;
    }
    return out;
}

// A layout archive's textures (pack: under the romfs; arc: in the pack), the BNTX of it in *bntx (malloc'd archive in
// the return value: free it)
uint8_t *game_layout_bntx(const char *pack, const char *arc, const uint8_t **bntx, size_t *bn) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", g_romfs_dir, pack);
    std::vector<uint8_t> p = game_read_file(path);
    uint32_t off, lo, hi;
    if (p.empty() || sarc_find(p.data(), p.size(), arc, &off, &lo, &hi) < 0 || (uint64_t)off + hi > p.size() || lo > hi)
        return nullptr;
    size_t n = 0;
    uint8_t *d = yaz0_unpack(p.data() + off + lo, hi - lo, &n);
    if (!d) return nullptr;
    if (sarc_find(d, n, "timg/__Combined.bntx", &off, &lo, &hi) < 0 || (uint64_t)off + hi > n || lo > hi) {
        free(d);
        return nullptr;
    }
    *bntx = d + off + lo, *bn = hi - lo;
    return d;
}
