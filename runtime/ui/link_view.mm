// The player's Link for the co-op screen: see link_view.h.
//
// The models are BFRES 0.5.0.3 (Switch) files, their textures BNTX in a .Tex file beside them. What is read of them:
// FMDL (a model: skeleton, shapes, materials), FSKL (bones; the matrix table's inverse bind matrices), FVTX (vertices),
// FSHP (a shape: its first mesh, the most detailed), FMAT (the albedo's name) and FSKA (the pose's curves).
#include "link_view.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <memory>
#include <string>

#include "game_pics.h"

extern "C" {
extern const char *g_romfs_dir;  // (rt.h, which is C)
#include "../services/archive.h"
bool fs_coop_look_file(int look, const char *path, char *out, size_t cap);  // services/fs.c
}

namespace {

typedef std::vector<uint8_t> Bytes;

// ---- the file, read with every offset checked ------------------------------------------------------------------
struct Bin {
    const uint8_t *d = nullptr;
    size_t n = 0;
    const uint8_t *at(uint64_t o, uint64_t len) const { return o <= n && len <= n - o ? d + o : nullptr; }
    uint8_t u8(uint64_t o) const { const uint8_t *p = at(o, 1); return p ? *p : 0; }
    uint16_t u16(uint64_t o) const { const uint8_t *p = at(o, 2); return p ? (uint16_t)(p[0] | p[1] << 8) : 0; }
    uint32_t u32(uint64_t o) const { uint32_t v = 0; if (const uint8_t *p = at(o, 4)) memcpy(&v, p, 4); return v; }
    uint64_t u64(uint64_t o) const { uint64_t v = 0; if (const uint8_t *p = at(o, 8)) memcpy(&v, p, 8); return v; }
    float f32(uint64_t o) const { float v = 0; if (const uint8_t *p = at(o, 4)) memcpy(&v, p, 4); return v; }
    std::string str(uint64_t o) const {
        uint16_t len = u16(o);
        const uint8_t *p = at(o + 2, len);
        return o && p ? std::string((const char *)p, len) : std::string();
    }
    bool magic(uint64_t o, const char *m) const { const uint8_t *p = at(o, 4); return p && !memcmp(p, m, 4); }
};

struct M34 { float m[3][4]; };
struct V3 { float x, y, z; };
M34 mul(const M34 &a, const M34 &b) {
    M34 r;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + (j == 3 ? a.m[i][3] : 0);
    return r;
}
V3 point(const M34 &m, V3 v) {
    return {m.m[0][0] * v.x + m.m[0][1] * v.y + m.m[0][2] * v.z + m.m[0][3], m.m[1][0] * v.x + m.m[1][1] * v.y + m.m[1][2] * v.z + m.m[1][3],
            m.m[2][0] * v.x + m.m[2][1] * v.y + m.m[2][2] * v.z + m.m[2][3]};
}
V3 dir(const M34 &m, V3 v) {
    return {m.m[0][0] * v.x + m.m[0][1] * v.y + m.m[0][2] * v.z, m.m[1][0] * v.x + m.m[1][1] * v.y + m.m[1][2] * v.z,
            m.m[2][0] * v.x + m.m[2][1] * v.y + m.m[2][2] * v.z};
}
V3 norm(V3 v) { float l = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z); return l > 1e-8f ? V3{v.x / l, v.y / l, v.z / l} : V3{0, 0, 1}; }

struct Srt { float s[3], r[4], t[3]; bool quat; };  // r: Euler x y z, or a quaternion
M34 matrix(const Srt &k) {
    M34 r;
    if (k.quat) {
        float x = k.r[0], y = k.r[1], z = k.r[2], w = k.r[3];
        r = {{{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), 0},
              {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), 0},
              {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y), 0}}};
    } else {
        float cx = cosf(k.r[0]), sx = sinf(k.r[0]), cy = cosf(k.r[1]), sy = sinf(k.r[1]), cz = cosf(k.r[2]), sz = sinf(k.r[2]);
        r = {{{cy * cz, sx * sy * cz - cx * sz, cx * sy * cz + sx * sz, 0},
              {cy * sz, sx * sy * sz + cx * cz, cx * sy * sz - sx * cz, 0},
              {-sy, sx * cy, cx * cy, 0}}};
    }
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) r.m[i][j] *= k.s[j];
        r.m[i][3] = k.t[i];
    }
    return r;
}

// ---- what is drawn ---------------------------------------------------------------------------------------------
struct Picture { int w = 0, h = 0; Bytes px; };
struct Bone { std::string name; int parent; Srt bind, now; M34 world; };
struct Vert { V3 p, n; float u, v; uint16_t b[4]; float w[4]; };
struct Shape {
    std::vector<Vert> v;
    std::vector<uint32_t> i;
    std::vector<M34> *inv = nullptr;
    std::vector<int> joint;     // the matrix table: the figure's bone of each
    std::vector<M34> bind_inv;  // and its inverse bind matrix (the smooth ones)
    int mode = 0;               // 0: on one bone, 1: each vertex on a bone, 2: blended
    int bone = 0;
    std::shared_ptr<Picture> tex;
    bool cloth = false;         // (it takes the co-op colour)
    bool cut = false;           // clear texels aren't drawn
    bool two = false;           // both sides are seen
};
struct Curve { int bone, channel; float start, end, scale, offset; int type; std::vector<float> frame, key; };
struct Figure {
    std::vector<Bone> bones;
    std::vector<Shape> shapes;
    std::vector<Curve> curves;
    float frames = 1;
    float ear[3] = {0, 0, 0};  // the head armour folds them (degrees)
    bool ok = false;
};

struct Model { Bytes file, tex; Bin b, t; };  // (a .sbfres unpacked, and its .Tex)

Bytes unpack(const uint8_t *d, size_t n) {
    Bytes out;
    if (n > 16 && !memcmp(d, "Yaz0", 4)) {
        size_t m = 0;
        if (uint8_t *u = yaz0_unpack(d, n, &m)) out.assign(u, u + m), free(u);
    } else out.assign(d, d + n);
    return out;
}

// Model/<name>: the look's, the game's own, or the one in the title pack
Bytes model_file(const Bytes &pack, int look, const std::string &name) {
    char path[1400];
    std::string rel = "Model/" + name;
    if (look > 0 && fs_coop_look_file(look, rel.c_str(), path, sizeof path)) {
        Bytes f = game_read_file(path);
        if (f.size() > 16) return unpack(f.data(), f.size());
    }
    snprintf(path, sizeof path, "%s/%s", g_romfs_dir, rel.c_str());
    Bytes f = game_read_file(path);
    if (f.size() > 16) return unpack(f.data(), f.size());
    uint32_t off, lo, hi;
    if (!pack.empty() && sarc_find(pack.data(), pack.size(), rel.c_str(), &off, &lo, &hi) >= 0 && lo <= hi && (uint64_t)off + hi <= pack.size())
        return unpack(pack.data() + off + lo, hi - lo);
    return {};
}

bool load_model(Model *m, const Bytes &pack, int look, const std::string &name) {
    m->file = model_file(pack, look, name + ".sbfres");
    m->tex = model_file(pack, look, name + ".Tex.sbfres");
    m->b = {m->file.data(), m->file.size()};
    if (!m->b.magic(0, "FRES") || m->b.u32(8) != 0x50003) return false;
    for (size_t i = 0; i + 4 <= m->tex.size(); i += 8)
        if (!memcmp(&m->tex[i], "BNTX", 4)) { m->t = {&m->tex[i], m->tex.size() - i}; break; }
    return true;
}

int bone_named(const Figure &f, const std::string &n) {
    for (size_t i = 0; i < f.bones.size(); i++)
        if (f.bones[i].name == n) return (int)i;
    return -1;
}

float half(uint16_t h) {
    int e = h >> 10 & 31, m = h & 1023;
    float v = e == 0 ? ldexpf((float)m, -24) : e == 31 ? 0 : ldexpf((float)(m | 1024), e - 25);
    return h & 0x8000 ? -v : v;
}
// One attribute of one vertex as 4 floats
bool attribute(const uint8_t *p, size_t left, unsigned fmt, float o[4]) {
    o[0] = o[1] = o[2] = 0, o[3] = 1;
    unsigned kind = fmt & 255, size = fmt >> 8;  // kind 1 unorm, 2 snorm, 3 uint, 5 float
    int nc = size == 0x02 ? 1 : size == 0x09 ? 2 : size == 0x0b ? 4 : size == 0x12 ? 2 : size == 0x15 ? 4 : size == 0x17 ? 2 : size == 0x18 ? 3 : size == 0x0e ? 4 : 0;
    int bytes = size == 0x02 ? 1 : size == 0x09 || size == 0x0b ? 1 : size == 0x12 || size == 0x15 ? 2 : 4;
    if (!nc || (size == 0x0e ? 4u : (size_t)nc * bytes) > left) return false;
    if (size == 0x0e) {
        uint32_t v;
        memcpy(&v, p, 4);
        for (int i = 0; i < 3; i++) {
            int c = (int)(v >> (10 * i) & 1023);
            if (c > 511) c -= 1024;
            o[i] = fmaxf(-1, c / 511.f);
        }
        return true;
    }
    for (int i = 0; i < nc; i++) {
        if (bytes == 1) o[i] = kind == 1 ? p[i] / 255.f : kind == 2 ? fmaxf(-1, (int8_t)p[i] / 127.f) : p[i];
        else if (bytes == 2) {
            uint16_t v = (uint16_t)(p[2 * i] | p[2 * i + 1] << 8);
            o[i] = kind == 1 ? v / 65535.f : kind == 2 ? fmaxf(-1, (int16_t)v / 32767.f) : kind == 5 ? half(v) : v;
        } else memcpy(&o[i], p + 4 * i, 4);
    }
    return true;
}

// The model an armour item shows: Armor_002_Head is Armor_001_Head_A of Model/Armor_001 (its actor's ModelList)
bool armor_model(const std::string &item, std::string *file, std::string *unit) {
    char path[1400];
    snprintf(path, sizeof path, "%s/Actor/Pack/%s.sbactorpack", g_romfs_dir, item.c_str());
    Bytes z = game_read_file(path);
    if (z.empty()) return false;
    Bytes d = unpack(z.data(), z.size());
    d.resize(d.size() + 80);  // (small packs end with these names)
    for (size_t i = 0; i + 80 < d.size(); i++) {  // ("Armor_001", then "Armor_001_Head_A")
        const char *p = (const char *)&d[i];
        if (d[i] != 'A' || memcmp(p, "Armor_", 6) || memchr(p, 0, 10) != p + 9) continue;
        for (int k = 10; k < 64; k++)
            if (!memcmp(p + k, p, 9) && p[k + 9] == '_') {
                *file = std::string(p, 9), *unit = std::string(p + k, strnlen(p + k, 40));
                return true;
            }
    }
    return false;
}

bool has(const std::string &s, const char *t) { return s.find(t) != std::string::npos; }

// Model `want` of the file into the figure. skip: the materials another piece covers
// body: Link's own file, which has the pictures his clothes' files name but don't hold (skin, hair, belts)
bool add_model(Figure *f, const Model &m, const Model &body, const std::string &want, const std::vector<std::string> &skip, int dye,
               std::map<std::string, std::shared_ptr<Picture>> *pics) {
    const Bin &b = m.b;
    uint64_t mo = 0;
    for (int i = 0, n = b.u16(0xbc); i < n && i < 64; i++)
        if (uint64_t o = b.u64(0x28) + 0x78ull * i; b.magic(o, "FMDL") && b.str(b.u64(o + 0x10)) == want) mo = o;
    if (!mo) return false;
    // the bones: the figure's own where it has them, else new ones on them (hoods, skirts, straps)
    uint64_t sk = b.u64(mo + 0x20), bo = b.u64(sk + 0x18), tab = b.u64(sk + 0x20), inv = b.u64(sk + 0x28);
    int nb = b.u16(sk + 0x3c), ns = b.u16(sk + 0x3e), nr = b.u16(sk + 0x40);
    std::vector<int> to(nb, 0);
    for (int i = 0; i < nb; i++) {
        uint64_t o = bo + 0x50ull * i;
        std::string name = b.str(b.u64(o));
        int k = bone_named(*f, name);
        if (k < 0) {
            Bone x;
            x.name = name;
            int par = (int16_t)b.u16(o + 0x1a);
            x.parent = par >= 0 && par < i ? to[par] : -1;
            for (int c = 0; c < 3; c++) x.bind.s[c] = b.f32(o + 0x28 + 4 * c), x.bind.t[c] = b.f32(o + 0x44 + 4 * c);
            for (int c = 0; c < 4; c++) x.bind.r[c] = b.f32(o + 0x34 + 4 * c);
            x.bind.quat = !(b.u32(o + 0x24) & 0x1000);
            x.now = x.bind;
            k = (int)f->bones.size();
            f->bones.push_back(x);
        }
        to[i] = k;
    }
    std::vector<int> joint;
    std::vector<M34> binv;
    for (int i = 0; i < ns + nr; i++) {
        int k = b.u16(tab + 2ull * i);
        joint.push_back(k < nb ? to[k] : 0);
        M34 x = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
        if (i < ns)
            for (int c = 0; c < 12; c++) x.m[c / 4][c % 4] = b.f32(inv + 48ull * i + 4 * c);
        binv.push_back(x);
    }
    uint64_t data = b.u64(b.u64(0x90) + 8);
    int nshape = b.u16(mo + 0x6a), nmat = b.u16(mo + 0x6c);
    for (int i = 0; i < nshape; i++) {
        uint64_t so = b.u64(mo + 0x30) + 0x70ull * i, vo = b.u64(so + 0x18), me = b.u64(so + 0x20);
        if (!b.magic(so, "FSHP") || !b.magic(vo, "FVTX")) continue;
        int mi = b.u16(so + 0x5e);
        uint64_t ma = b.u64(mo + 0x40) + 0xb8ull * mi;
        if (mi >= nmat || !b.magic(ma, "FMAT")) continue;
        std::string mat = b.str(b.u64(ma + 0x10));
        bool covered = false;
        for (const std::string &x : skip) covered |= x == mat;
        if (covered) continue;
        Shape s;
        int skin = b.u8(so + 0x66);
        s.mode = skin > 1 ? 2 : skin;
        s.bone = b.u16(so + 0x60) < nb ? to[b.u16(so + 0x60)] : 0;
        s.joint = joint, s.bind_inv = binv;
        // the vertices
        uint32_t nv = b.u32(vo + 0x58), base = b.u32(vo + 0x50);
        int na = b.u8(vo + 0x54), nbuf = b.u8(vo + 0x55);
        if (nv > 200000 || nbuf > 16) continue;
        uint64_t start[16], stride[16], size[16], at = data + base;
        for (int k = 0; k < nbuf; k++) {
            size[k] = b.u32(b.u64(vo + 0x38) + 16ull * k), stride[k] = b.u32(b.u64(vo + 0x40) + 16ull * k);
            at = (at + 7) & ~7ull, start[k] = at, at += size[k];
        }
        s.v.resize(nv);
        for (Vert &x : s.v) memset(&x, 0, sizeof x), x.w[0] = 1;
        bool uv = false;
        for (int k = 0; k < na; k++) {
            uint64_t ao = b.u64(vo + 0x10) + 16ull * k;
            std::string an = b.str(b.u64(ao));
            unsigned fmt = b.u16(ao + 8), off = b.u16(ao + 12), buf = b.u16(ao + 14);
            int what = an == "_p0" ? 0 : an == "_n0" ? 1 : an == "_u0" ? 2 : an == "_i0" ? 3 : an == "_w0" ? 4 : -1;
            if (what < 0 || buf >= (unsigned)nbuf) continue;
            const uint8_t *p = b.at(start[buf], size[buf]);
            if (!p) continue;
            for (uint32_t q = 0; q < nv; q++) {
                uint64_t a = q * stride[buf] + off;
                float o[4];
                if (a >= size[buf] || !attribute(p + a, size[buf] - a, fmt, o)) break;
                Vert &x = s.v[q];
                if (what == 0) x.p = {o[0], o[1], o[2]};
                else if (what == 1) x.n = {o[0], o[1], o[2]};
                else if (what == 2) x.u = o[0], x.v = o[1], uv = true;
                else if (what == 3) for (int c = 0; c < 4; c++) x.b[c] = (uint16_t)o[c];
                else {
                    unsigned sz = fmt >> 8;
                    int nc = sz == 0x02 ? 1 : sz == 0x09 || sz == 0x12 ? 2 : 4;
                    if (skin < nc) nc = skin > 0 ? skin : 1;  // (three bones: the fourth weight is filling)
                    for (int c = 0; c < 4; c++) x.w[c] = c < nc ? o[c] : 0;
                }
            }
        }
        // its triangles
        uint64_t ib = data + b.u32(me + 0x20);
        uint32_t prim = b.u32(me + 0x24), it = b.u32(me + 0x28), ni = b.u32(me + 0x2c);
        if (prim != 3 || ni > 600000) { fprintf(stderr, "[link] %s: primitives %u, %u\n", mat.c_str(), prim, ni); continue; }
        for (uint32_t q = 0; q < ni; q++) {
            uint32_t v = it == 2 ? b.u32(ib + 4ull * q) : it == 1 ? b.u16(ib + 2ull * q) : b.u8(ib + q);
            s.i.push_back(v < nv ? v : 0);
        }
        // its colours
        uint64_t sd = b.u64(ma + 0x50), names = b.u64(ma + 0x38);
        std::string alb;
        for (uint32_t q = 0, n = b.u32(sd + 4); q < n && q < 32; q++)
            if (b.str(b.u64(sd + 8 + 16ull * (q + 1) + 8)) == "_a0") alb = b.str(b.u64(names + 8ull * q));
        std::string plain = alb;
        if (dye > 0 && alb.size() > 2 && alb.compare(alb.size() - 2, 2, ".0") == 0) alb = alb.substr(0, alb.size() - 1) + std::to_string(dye);
        else if (!has(mat, "Skin") && !has(mat, "Hair") && !has(mat, "Face") && !has(mat, "Head") && !has(mat, "Eye") && !has(mat, "Earring") && !has(mat, "Belt"))
            s.cloth = !(alb.size() > 2 && alb.compare(alb.size() - 2, 2, ".0") == 0);
        std::shared_ptr<Picture> &pic = (*pics)[alb];
        for (const Model *from : {&m, &body}) {
            if (pic || alb.empty() || !from->t.d) continue;
            pic = std::make_shared<Picture>();
            pic->px = game_bntx_rgba(from->t.d, from->t.n, alb.c_str(), &pic->w, &pic->h);
            if (pic->px.empty()) pic.reset();
        }
        if (!pic && alb != plain) {  // (not made in that colour)
            pic = std::make_shared<Picture>();
            pic->px = game_bntx_rgba(m.t.d, m.t.n, plain.c_str(), &pic->w, &pic->h);
            if (pic->px.empty()) pic.reset();
        }
        if (!pic) fprintf(stderr, "[link] %s: no picture %s\n", mat.c_str(), alb.c_str());
        s.tex = pic;
        s.cut = has(mat, "Eyelash") || has(mat, "Hair");
        s.two = has(mat, "Hair") || has(mat, "kusari") || has(mat, "Mant");
        (void)uv;
        f->shapes.push_back(std::move(s));
    }
    return true;
}

// ---- the pose --------------------------------------------------------------------------------------------------
// len: its length is the figure's (the face's goes over the body's)
void load_pose(Figure *f, const Bin &b, const char *want, bool len) {
    if (!b.magic(0, "FRES")) return;
    uint64_t an = 0;
    for (int i = 0, n = b.u16(0xbe); i < n; i++)
        if (uint64_t o = b.u64(0x38) + 0x60ull * i; b.magic(o, "FSKA") && b.str(b.u64(o + 0x10)) == want) { an = o; break; }
    if (!an) return;
    if (len) f->frames = fmaxf(1, (float)b.u32(an + 0x4c));
    for (int i = 0, n = b.u16(an + 0x58); i < n; i++) {
        uint64_t o = b.u64(an + 0x30) + 0x28ull * i;
        int k = bone_named(*f, b.str(b.u64(o)));
        if (k < 0) continue;
        uint32_t fl = b.u32(o + 0x18);
        uint64_t bd = b.u64(o + 0x10), cu = b.u64(o + 8);
        Srt &p = f->bones[k].bind;  // (the curves add nothing to it: they replace what they move)
        if (fl & 8) { for (int c = 0; c < 3; c++) p.s[c] = b.f32(bd + 4 * c); bd += 12; }
        if (fl & 16) { for (int c = 0; c < 4; c++) p.r[c] = b.f32(bd + 4 * c); bd += 16; }
        if (fl & 32) { for (int c = 0; c < 3; c++) p.t[c] = b.f32(bd + 4 * c); bd += 12; }
        for (int c = 0, nc = b.u8(o + 0x1e); c < nc; c++) {
            uint64_t q = cu + 0x30ull * c;
            unsigned cf = b.u16(q + 0x10), nk = b.u16(q + 0x12), to = b.u32(q + 0x14);
            Curve x;
            x.bone = k;
            x.channel = to >= 4 && to < 0x10 ? (int)(to - 4) / 4 : to >= 0x10 && to < 0x1c ? 7 + (int)(to - 0x10) / 4 : to >= 0x20 && to < 0x30 ? 3 + (int)(to - 0x20) / 4 : -1;
            x.start = b.f32(q + 0x18), x.end = b.f32(q + 0x1c), x.scale = b.f32(q + 0x20), x.offset = b.f32(q + 0x24);
            x.type = cf >> 4 & 7;
            int per = x.type == 0 ? 4 : x.type == 1 ? 2 : 1, ft = cf & 3, kt = cf >> 2 & 3;
            uint64_t fp = b.u64(q), kp = b.u64(q + 8);
            if (x.channel < 0 || x.type > 2) continue;
            for (unsigned j = 0; j < nk; j++) {
                x.frame.push_back(ft == 0 ? b.f32(fp + 4 * j) : ft == 1 ? (int16_t)b.u16(fp + 2 * j) / 32.f : b.u8(fp + j));
                for (int e = 0; e < per; e++) {
                    uint64_t y = (uint64_t)j * per + e;
                    x.key.push_back(kt == 0 ? b.f32(kp + 4 * y) : kt == 1 ? (int16_t)b.u16(kp + 2 * y) : (int8_t)b.u8(kp + y));
                }
            }
            if (nk) f->curves.push_back(x);
        }
    }
}

void pose(Figure *f, float t) {
    for (Bone &b : f->bones) b.now = b.bind;
    for (const Curve &c : f->curves) {
        size_t n = c.frame.size(), k = 0;
        float x = fmaxf(c.frame[0], fminf(t, c.frame[n - 1]));
        while (k + 1 < n && c.frame[k + 1] <= x) k++;
        float span = k + 1 < n ? c.frame[k + 1] - c.frame[k] : 1, u = span > 0 ? (x - c.frame[k]) / span : 0, v;
        const float *q = &c.key[k * (c.type == 0 ? 4 : c.type == 1 ? 2 : 1)];
        v = c.type == 0 ? q[0] + u * (q[1] + u * (q[2] + u * q[3])) : c.type == 1 ? q[0] + u * q[1] : q[0];
        v = v * c.scale + c.offset;
        Srt &s = f->bones[c.bone].now;
        (c.channel < 3 ? s.s[c.channel] : c.channel < 7 ? s.r[c.channel - 3] : s.t[c.channel - 7]) = v;
    }
    const float rad = 3.14159265f / 180;
    Srt fold = {{1, 1, 1}, {f->ear[0] * rad, f->ear[1] * rad, f->ear[2] * rad, 0}, {0, 0, 0}, false};
    for (Bone &b : f->bones) {
        M34 l = matrix(b.now);
        if (b.name == "Ear_L" || b.name == "Ear_R") l = mul(l, matrix(fold));
        b.world = b.parent >= 0 ? mul(f->bones[b.parent].world, l) : l;
    }
}

// ---- the drawing -----------------------------------------------------------------------------------------------
float g_lin[256];
uint8_t g_srgb[4096];
void tables(void) {
    if (g_lin[255] > 0) return;
    for (int i = 0; i < 256; i++) g_lin[i] = powf(i / 255.f, 2.2f);
    for (int i = 0; i < 4096; i++) g_srgb[i] = (uint8_t)(powf(i / 4095.f, 1 / 2.2f) * 255 + .5f);
}
float smooth(float a, float b, float x) { x = fmaxf(0, fminf(1, (x - a) / (b - a))); return x * x * (3 - 2 * x); }

struct Out { float x, y, z, u, v; V3 n; };

void draw(const Figure &f, const LinkOutfit &o, const LinkCamera &cam, int w, int h, Bytes *out, float head[2]) {
    tables();
    const int A = 2, W = w * A, H = h * A;
    std::vector<float> depth((size_t)W * H, 1e9f);
    std::vector<float> col((size_t)W * H * 3, 0);
    float cs = cosf(cam.yaw), sn = sinf(cam.yaw), scale = H / cam.height;
    const float dist = 6.5f;  // (a long lens)
    auto project = [&](V3 p, Out *q) {
        float x = p.x * cs + p.z * sn, z = -p.x * sn + p.z * cs, k = dist / (dist - z);
        q->x = W * .5f + x * k * scale, q->y = H * .5f - (p.y - cam.y) * k * scale, q->z = -z;
    };
    V3 key = norm({-.45f, .75f, .75f}), fill = norm({.8f, .1f, .45f});  // (the lights stay with the viewer)
    std::vector<Out> t;
    for (const Shape &s : f.shapes) {
        std::vector<M34> pal;
        if (s.mode)
            for (size_t i = 0; i < s.joint.size(); i++) {
                const M34 &wm = f.bones[s.joint[i]].world;
                pal.push_back(s.mode == 2 ? mul(wm, s.bind_inv[i]) : wm);
            }
        t.resize(s.v.size());
        for (size_t i = 0; i < s.v.size(); i++) {
            const Vert &v = s.v[i];
            V3 p = {0, 0, 0}, n = {0, 0, 0};
            if (!s.mode) p = point(f.bones[s.bone].world, v.p), n = dir(f.bones[s.bone].world, v.n);
            else if (s.mode == 1) {
                if (v.b[0] < pal.size()) p = point(pal[v.b[0]], v.p), n = dir(pal[v.b[0]], v.n);
            } else {
                float sum = v.w[0] + v.w[1] + v.w[2] + v.w[3];
                for (int c = 0; c < 4; c++) {
                    if (v.w[c] <= 0 || v.b[c] >= pal.size()) continue;
                    float k = v.w[c] / sum;
                    V3 a = point(pal[v.b[c]], v.p), d = dir(pal[v.b[c]], v.n);
                    p.x += a.x * k, p.y += a.y * k, p.z += a.z * k, n.x += d.x * k, n.y += d.y * k, n.z += d.z * k;
                }
            }
            project(p, &t[i]);
            n = norm(n);
            t[i].n = {n.x * cs + n.z * sn, n.y, -n.x * sn + n.z * cs};
            t[i].u = v.u, t[i].v = v.v;
        }
        const Picture *tex = s.tex.get();
        for (size_t i = 0; i + 2 < s.i.size(); i += 3) {
            const Out &a = t[s.i[i]], &b = t[s.i[i + 1]], &c = t[s.i[i + 2]];
            float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            if (area == 0 || (area > 0 && !s.two)) continue;  // (away from us)
            int x0 = (int)fmaxf(0, floorf(fminf(a.x, fminf(b.x, c.x)))), x1 = (int)fminf(W - 1, ceilf(fmaxf(a.x, fmaxf(b.x, c.x))));
            int y0 = (int)fmaxf(0, floorf(fminf(a.y, fminf(b.y, c.y)))), y1 = (int)fminf(H - 1, ceilf(fmaxf(a.y, fmaxf(b.y, c.y))));
            float ia = 1 / area;
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++) {
                    float px = x + .5f, py = y + .5f;
                    float wb = ((px - a.x) * (c.y - a.y) - (py - a.y) * (c.x - a.x)) * ia, wc = ((b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x)) * ia, wa = 1 - wb - wc;
                    if (wa < 0 || wb < 0 || wc < 0) continue;
                    size_t at = (size_t)y * W + x;
                    float z = a.z * wa + b.z * wb + c.z * wc;
                    if (z >= depth[at]) continue;
                    float r = .5f, g = .5f, bl = .5f;
                    if (tex) {  // (repeats, blended between texels)
                        float u = a.u * wa + b.u * wb + c.u * wc, v = a.v * wa + b.v * wb + c.v * wc;
                        u = (u - floorf(u)) * tex->w - .5f, v = (v - floorf(v)) * tex->h - .5f;
                        int u0 = (int)floorf(u), v0 = (int)floorf(v);
                        float fu = u - u0, fv = v - v0, sum[4] = {0, 0, 0, 0};
                        for (int q = 0; q < 4; q++) {
                            int uu = (u0 + (q & 1) + tex->w) % tex->w, vv = (v0 + (q >> 1) + tex->h) % tex->h;
                            float k = (q & 1 ? fu : 1 - fu) * (q >> 1 ? fv : 1 - fv);
                            const uint8_t *e = &tex->px[((size_t)vv * tex->w + uu) * 4];
                            sum[0] += g_lin[e[0]] * k, sum[1] += g_lin[e[1]] * k, sum[2] += g_lin[e[2]] * k, sum[3] += e[3] * k;
                        }
                        if (s.cut && sum[3] < 110) continue;
                        r = sum[0], g = sum[1], bl = sum[2];
                    }
                    if (s.cloth && o.tint[3] > 0) {
                        float k = o.tint[3];
                        r += (o.tint[0] - r) * k, g += (o.tint[1] - g) * k, bl += (o.tint[2] - bl) * k;
                    }
                    V3 n = norm({a.n.x * wa + b.n.x * wb + c.n.x * wc, a.n.y * wa + b.n.y * wb + c.n.y * wc, a.n.z * wa + b.n.z * wb + c.n.z * wc});
                    if (n.z < 0 && s.two) n = {-n.x, -n.y, -n.z};
                    // the game's two tones: lit or in shade, a soft step between; a thin light at the edges
                    float d = n.x * key.x + n.y * key.y + n.z * key.z, e = fmaxf(0, n.x * fill.x + n.y * fill.y + n.z * fill.z);
                    float lit = .60f + .80f * smooth(-.02f, .22f, d) + .12f * e, rim = .22f * smooth(.62f, .95f, 1 - fabsf(n.z)) * (.4f + .6f * smooth(-.2f, .6f, n.y));
                    float cool = 1 - smooth(-.02f, .22f, d);
                    depth[at] = z;
                    float *q = &col[at * 3];
                    q[0] = r * lit * (1 - .07f * cool) + rim * (r + .12f), q[1] = g * lit + rim * (g + .12f), q[2] = bl * lit * (1 + .10f * cool) + rim * (bl + .12f);
                }
        }
    }
    out->assign((size_t)w * h * 4, 0);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float sum[3] = {0, 0, 0};
            int n = 0;
            for (int j = 0; j < A; j++)
                for (int i = 0; i < A; i++) {
                    size_t at = (size_t)(y * A + j) * W + x * A + i;
                    if (depth[at] > 1e8f) continue;
                    n++;
                    for (int c = 0; c < 3; c++) sum[c] += fminf(1, col[at * 3 + c]);
                }
            if (!n) continue;
            uint8_t *q = &(*out)[((size_t)y * w + x) * 4];
            for (int c = 0; c < 3; c++) q[c] = g_srgb[(int)(sum[c] / n * 4095)];
            q[3] = (uint8_t)(255 * n / (A * A));
        }
    int hb = bone_named(f, "Head");
    Out q = {W * .5f, 0, 0, 0, 0, {0, 0, 0}};
    if (hb >= 0) {
        const M34 &m = f.bones[hb].world;
        project({m.m[0][3], m.m[1][3] + .30f, m.m[2][3]}, &q);
    }
    head[0] = q.x / W, head[1] = q.y / H;
}

// The overlay's list of the hoods and helmets that fold the ears (as coop/avatar.inc reads it for the partner)
void ears(Figure *f, const char *head) {
    const char *dir = getenv("SAVAGEWIND_ROMFS_OVERLAY");
    if (!dir || !*dir || !*head) return;
    char path[1200], line[160], n[64];
    snprintf(path, sizeof path, "%s/coop_ear_rotate.txt", dir);
    FILE *t = fopen(path, "r");
    float x, y, z;
    while (t && fgets(line, sizeof line, t))
        if (sscanf(line, "%63s %f %f %f", n, &x, &y, &z) == 4 && !strcmp(n, head)) f->ear[0] = x, f->ear[1] = y, f->ear[2] = z;
    if (t) fclose(t);
}

void build(Figure *f, const LinkOutfit &o) {
    char path[1200];
    snprintf(path, sizeof path, "%s/Pack/TitleBG.pack", g_romfs_dir);
    Bytes pack = game_read_file(path);
    Model body, bare;
    if (!load_model(&body, pack, o.look, "Link") || !load_model(&bare, pack, o.look, "Armor_Default")) return;
    static const char *const part[3] = {"Head", "Upper", "Lower"};
    std::unique_ptr<Model> piece[3];
    std::string set[3];
    for (int i = 0; i < 3; i++) {  // Armor_001_Head: the model Armor_001_Head (or _Head_A) of Model/Armor_001
        std::string a = o.armor[i];
        std::string file;
        if (a.compare(0, 6, "Armor_") || a.compare(0, 13, "Armor_Default") == 0 || !armor_model(a, &file, &set[i])) continue;
        std::unique_ptr<Model> m(new Model);
        if (load_model(m.get(), pack, o.look, file)) piece[i] = std::move(m);
    }
    std::vector<std::string> hide = {"Mt_Lower_Skin", "Mt_Underwear"};  // (the trousers', or the shorts' model has them)
    if (piece[1]) hide.insert(hide.end(), {"Mt_Upper_Skin", "Mt_Belt_A", "Mt_Belt_C"});
    std::map<std::string, std::shared_ptr<Picture>> pics;
    f->ok = add_model(f, body, body, "Link", hide, 0, &pics);
    for (int i = 0; i < 3; i++) {
        bool on = piece[i] && (add_model(f, *piece[i], body, set[i], {}, o.dye[i], &pics));
        if (!on) add_model(f, bare, body, std::string("Armor_Default_") + part[i], {}, 0, &pics);
    }
    ears(f, o.armor[0]);
    snprintf(path, sizeof path, "%s/Model/Player_Animation.sbfres", g_romfs_dir);
    Bytes z = game_read_file(path), d = z.empty() ? Bytes() : unpack(z.data(), z.size());
    Bin b = {d.data(), d.size()};
    load_pose(f, b, "Nml_Wait", true);
    load_pose(f, b, "Face_Default", false);
}

// ---- the thread ------------------------------------------------------------------------------------------------
struct Order { LinkOutfit o; LinkCamera c; int w, h; double t; };
pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
Order g_order;
bool g_has_order, g_running, g_fresh, g_failed, g_drop;
Bytes g_done;
int g_dw, g_dh;
float g_head[2] = {.5f, .1f};

void *worker(void *) {
    std::unique_ptr<Figure> f;
    LinkOutfit worn;
    memset(&worn, 0, sizeof worn);
    pthread_mutex_lock(&g_m);
    for (;;) {
        while (!g_has_order && !g_drop) pthread_cond_wait(&g_cv, &g_m);
        if (g_drop) { g_drop = false, f.reset(); g_done = Bytes(); g_fresh = false; continue; }
        Order k = g_order;
        g_has_order = false;
        pthread_mutex_unlock(&g_m);
        LinkOutfit same = k.o;
        memcpy(same.tint, worn.tint, sizeof same.tint);
        if (!f || memcmp(&same, &worn, sizeof worn)) {
            f.reset(new Figure);
            build(f.get(), k.o);
            if (!f->ok) fprintf(stderr, "[link] no figure: the game's models aren't as expected\n");
        }
        worn = k.o;
        Bytes px;
        float head[2] = {.5f, .1f};
        if (f->ok) {
            pose(f.get(), (float)fmod(k.t * 30, f->frames));
            draw(*f, k.o, k.c, k.w, k.h, &px, head);
        }
        pthread_mutex_lock(&g_m);
        g_failed = !f->ok;
        if (f->ok) g_done.swap(px), g_dw = k.w, g_dh = k.h, g_fresh = true, g_head[0] = head[0], g_head[1] = head[1];
    }
    return nullptr;
}

}  // namespace

void link_view_want(const LinkOutfit &o, const LinkCamera &c, int w, int h, double seconds) {
    if (w < 8 || h < 8 || w > 2048 || h > 2048) return;
    pthread_mutex_lock(&g_m);
    if (!g_running) {
        pthread_t t;
        pthread_attr_t a;
        pthread_attr_init(&a);
        pthread_attr_setstacksize(&a, 1 << 20);
        g_running = !pthread_create(&t, &a, worker, nullptr);
        pthread_attr_destroy(&a);
        if (g_running) pthread_detach(t);
    }
    memset(&g_order, 0, sizeof g_order);
    g_order.o = o, g_order.c = c, g_order.w = w, g_order.h = h, g_order.t = seconds;
    g_has_order = true;
    pthread_cond_signal(&g_cv);
    pthread_mutex_unlock(&g_m);
}

bool link_view_take(std::vector<uint8_t> *rgba, int *w, int *h) {
    pthread_mutex_lock(&g_m);
    bool ok = g_fresh;
    if (ok) rgba->swap(g_done), *w = g_dw, *h = g_dh, g_fresh = false;
    pthread_mutex_unlock(&g_m);
    return ok;
}
bool link_view_failed(void) { return g_failed; }
void link_view_head(float *x, float *y) {
    pthread_mutex_lock(&g_m);
    *x = g_head[0], *y = g_head[1];
    pthread_mutex_unlock(&g_m);
}
void link_view_rest(void) {
    pthread_mutex_lock(&g_m);
    if (g_running) g_drop = true, g_has_order = false, pthread_cond_signal(&g_cv);
    pthread_mutex_unlock(&g_m);
}
