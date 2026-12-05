"""(2026-12-04, twilight dye) Give an armor the game cannot dye (no dye animations: the Twilight set Armor_210) the
same dye data the game's dyeable armors carry, built from the player's OWN game files into the co-op overlay:

* Model/Armor_210.sbfres gets three material animations (FMAA) "Head_ftp", "Upper_ftp", "Lower_ftp", laid out like
  Armor_001's: a texture-pattern curve on sampler "_a0" of each material that uses that part's albedo, frames 0..15
  (= StainColor) picking texture 0..15 of a 16-name list ("<albedo>" for frame 0, "<albedo>.1" .. ".15" after it,
  in the game's sorted order .0 .1 .10 .. .15 .2 .. .9). runtime/coop/avatar.inc armor_native_dye finds them by part
  name (type 3, "Head"/"Upper"/"Lower"), plays them and loads the frame's texture from the model's .Tex file.
* Model/Armor_210.Tex.sbfres gets the 45 textures "<albedo>.1" .. ".15" (BC1, recoloured copies of the albedo):
  only the green cloth changes (each BC1 block's two endpoint colours are remapped; hue/saturation-weighted, so
  skin, hair, leather, metal and chain mail stay), to the colour the game's own dye textures have for that StainColor
  (DYE_LINEAR, measured from Armor_001_Upper_Alb.k and Armor_006_Head_Alb.k), keeping the cloth's shading.

Both files are patched in place, never rewritten from scratch: new data is inserted at the end of the CPU section
(section 0 of the relocation table), the GPU data after it moves by a multiple of 0x1000 (every relocated pointer into
it moves with it), and the new pointers are added to the relocation table (_RLT) next to the file's own entries.
(2026-12-05 all-dye) The same for EVERY armor model without material animations (amiibo/DLC sets, Champion's Tunic,
masks...) and the character looks' copies: per part (the model's FMDL named *_Head/_Upper/_Lower) the albedo with the
most cloth gets the animation; the cloth is found per texture (cloth_band: the dominant band of saturated, non-warm
hues; skin, leather, wood, gold and greys are never cloth; a texture under MIN_COVER or mostly skin is left alone).
Armor_210 and its look copies keep the green-only Twilight detector (byte-identical output).

Nothing here is shipped: build_overlay.py runs it on the player's PC. `python armor_dye.py <romfs> <out dir>
[Armor_NNN ...]` builds the files alone (a test)."""
import math
import os
import re
import struct
from array import array

import bfres_rename

ARMOR = 'Armor_210'
PARTS = ('Head', 'Upper', 'Lower')
# The game's dye colours (linear RGB, StainColor 1..15): the mean cloth colour of Armor_001_Upper_Alb.k and
# Armor_006_Head_Alb.k over blocks that change between dyes (measured 2026-12-04, local/twdye/measure2.py).
DYE_LINEAR = {
    1: (0.0152, 0.0373, 0.0801), 2: (0.1006, 0.0240, 0.0224), 3: (0.2114, 0.1243, 0.0188),
    4: (0.1278, 0.1331, 0.1309), 5: (0.0143, 0.0170, 0.0193), 6: (0.0284, 0.0216, 0.0445),
    7: (0.0157, 0.0455, 0.0237), 8: (0.0434, 0.1004, 0.1335), 9: (0.0099, 0.0206, 0.0302),
    10: (0.1765, 0.0665, 0.0108), 11: (0.1869, 0.0721, 0.0912), 12: (0.0565, 0.0167, 0.0199),
    13: (0.1095, 0.0956, 0.0497), 14: (0.0421, 0.0307, 0.0206), 15: (0.0458, 0.0505, 0.0532),
}
# The texture-name order of the game's dye animations (Armor_001 *_ftp): sorted as strings; the curve maps frame k to
# the index of ".k" in it.
SUFFIX_ORDER = (0, 1, 10, 11, 12, 13, 14, 15, 2, 3, 4, 5, 6, 7, 8, 9)
# The texture-pattern curve of every Armor_001 *_ftp material (0x30 bytes after its pointers: flags 0x4a (u8 frames,
# s8 keys), 16 keys, frames 0..15, key offset 7), its 16 frames and 16 keys (index = 7 + key).
CURVE_TAIL = bytes.fromhex('4a00100000000000' '0000000000007041' '0000000007000000' '0000e04000000000')
CURVE_FRAMES = bytes(range(16))
CURVE_KEYS = bytes((SUFFIX_ORDER.index(k) - 7) & 0xff for k in range(16))


def _u16(d, o): return struct.unpack_from('<H', d, o)[0]
def _u32(d, o): return struct.unpack_from('<I', d, o)[0]
def _u64(d, o): return struct.unpack_from('<Q', d, o)[0]


def _string(d, o):
    return bfres_rename._string_at(d, o)


# ---------------------------------------------------------------------------------------------------------------
# Relocation table (nn::util::RelocationTable): header '_RLT', u32 position, u32 section count, u32 0; sections of
# {u64 ptr, u32 position, u32 size, s32 first entry, u32 entry count}; entries of {u32 position, u16 struct count,
# u8 pointers, u8 padding words}. Pointers are file offsets; a pointer is listed under the section it points INTO.

def rlt_read(d):
    r = _u32(d, 0x18)
    if d[r:r + 4] != b'_RLT':
        raise ValueError('no _RLT')
    ns = _u32(d, r + 8)
    secs = [list(struct.unpack_from('<QIIiI', d, r + 0x10 + s * 0x18)) for s in range(ns)]
    es = r + 0x10 + ns * 0x18
    entries, ptrs = [], {}
    for s, (_p, _pos, _size, ei, ec) in enumerate(secs):
        ent = [struct.unpack_from('<IHBB', d, es + e * 8) for e in range(ei, ei + ec)]
        entries.append(ent)
        for pos, sc, oc, pc in ent:
            a = pos
            for _k in range(sc):
                for j in range(oc):
                    ptrs[a + j * 8] = s
                a += (oc + pc) * 8
    return secs, entries, ptrs


def _runs(positions):
    out, ps = [], sorted(positions)
    i = 0
    while i < len(ps):
        j = i
        while j + 1 < len(ps) and ps[j + 1] == ps[j] + 8 and j + 1 - i < 255:
            j += 1
        out.append((ps[i], 1, j - i + 1, 0))
        i = j + 1
    return out


def rlt_write(pos, secs, entries, new_ptrs):
    """The table at pos: the file's own entries per section, then the new pointers (new_ptrs: {position: section})."""
    ents = []
    for s in range(len(secs)):
        add = _runs([p for p, sec in new_ptrs.items() if sec == s])
        secs[s][3], secs[s][4] = len(ents), len(entries[s]) + len(add)
        ents += list(entries[s]) + add
    out = bytearray(b'_RLT' + struct.pack('<III', pos, len(secs), 0))
    for sec in secs:
        out += struct.pack('<QIIiI', 0, sec[1], sec[2], sec[3], sec[4])
    for e in ents:
        out += struct.pack('<IHBB', *e)
    return bytes(out)


def _align(x, a):
    return (x + a - 1) // a * a


class Blob:
    """New data placed at file offset base: bytes plus the pointers in it ({position: section})."""

    def __init__(self, base):
        self.base, self.b, self.ptrs = base, bytearray(), {}
        self._strings = {}

    def at(self):
        return self.base + len(self.b)

    def pad(self, a):
        self.b += bytes(_align(len(self.b), a) - len(self.b))

    def add(self, data):
        o = self.at()
        self.b += data
        return o

    def ptr(self, off, value, section=0):
        """Write a relocated pointer at file offset off (inside the blob)."""
        struct.pack_into('<Q', self.b, off - self.base, value)
        self.ptrs[off] = section

    def string(self, s):
        if s not in self._strings:
            self.pad(2)
            e = s.encode('ascii')
            self._strings[s] = self.add(struct.pack('<H', len(e)) + e + b'\0')
        return self._strings[s]

    def dict(self, names, name_ptrs, root_ptr, magic=b'\0\0\0\0'):
        """A ResDic: magic, count, root + one node per name (ref bit, left, right, name pointer)."""
        self.pad(8)
        o = self.add(magic + struct.pack('<i', len(names)) + bytes(16 * (len(names) + 1)))
        bfres_rename.write_tree(self.b, o - self.base, [n.encode('ascii') for n in names])
        self.ptr(o + 8 + 8, root_ptr)
        for k, p in enumerate(name_ptrs):
            self.ptr(o + 8 + (k + 1) * 16 + 8, p)
        return o


def _insert(d, secs, ptrs, blob, gpu_at, fix_u32=()):
    """Insert blob (based at its own .base, >= the end of section 0) and move everything from gpu_at on by a multiple
    of 0x1000. Returns (new bytes without the RLT, shift). fix_u32: header u32 file offsets to move too."""
    end = blob.at()
    shift = _align(end - gpu_at, 0x1000) if end > gpu_at else 0
    for p in ptrs:
        if p >= gpu_at:
            raise ValueError(f'a relocated pointer at {p:#x} lies in the moved data')
    out = bytearray(d[:blob.base]) + blob.b + bytes(gpu_at + shift - end) + d[gpu_at:]
    for p in ptrs:
        v = _u64(out, p)
        if v >= gpu_at:
            struct.pack_into('<Q', out, p, v + shift)
    for sec in secs:
        if sec[1] >= gpu_at:
            sec[1] += shift
    return out, shift


def _blocks_fix(d, first, gpu_at, shift):
    """Grow every block (u32 next at +4, size at +8) that spans the moved point."""
    o = first
    while o:
        nxt, size = _u32(d, o + 4), _u32(d, o + 8)
        if o < gpu_at <= o + size:
            struct.pack_into('<I', d, o + 8, size + shift)
        if nxt and o < gpu_at <= o + nxt:
            struct.pack_into('<I', d, o + 4, nxt + shift)
        o = o + nxt if nxt else 0


def _finish(d, secs, entries, new_ptrs, old_ptrs, file_align=8):
    """Append the relocation table and set the header's RLT offset and file size. A new pointer the file's table
    already lists (Armor_210's header lists its null material-animation dictionary) is not listed twice: the loader
    would relocate it twice."""
    new_ptrs = {p: s for p, s in new_ptrs.items() if p not in old_ptrs}
    rlt = _align(len(d), file_align)
    d = bytearray(d) + bytes(rlt - len(d))
    d += rlt_write(rlt, secs, entries, new_ptrs)
    struct.pack_into('<II', d, 0x18, rlt, len(d))
    return d


# ---------------------------------------------------------------------------------------------------------------
# The model: three FMAA "<part>_ftp" (Switch BFRES 0.5, as Armor_001.sbfres has them)

def _materials(d, ptrs):
    """{material name: [texture names]} of every FMAT (+0x10 name, +0x38 texture name array)."""
    out = {}
    i = d.find(b'FMAT')
    while i >= 0:
        name = _string(d, _u64(d, i + 0x10)) if i + 0x10 in ptrs else None
        arr = _u64(d, i + 0x38) if i + 0x38 in ptrs else 0
        texs = []
        for k in range(32):
            if not arr or arr + k * 8 not in ptrs:
                break
            t = _string(d, _u64(d, arr + k * 8))
            if t is None:
                break
            texs.append(t.decode('ascii'))
        if name:
            out.setdefault(name.decode('ascii'), texs)
        i = d.find(b'FMAT', i + 4)
    return out


def anims_for(d, ptrs, armor=ARMOR):
    """[(part, albedo, [materials])]: each part's albedo and the materials that use it as their first texture."""
    mats = _materials(d, ptrs)
    out = []
    for part in PARTS:
        alb = f'{armor}_{part}_Alb'
        users = sorted(m for m, t in mats.items() if t and t[0] == alb)
        if users:
            out.append((part, alb, users))
    return sorted(out)  # (array and dictionary in name order, as Armor_001: Head, Lower, Upper)


def patch_model(raw_model, anims):
    """The model with its FMAAs added (anims from anims_for). Raises ValueError when the file is not as expected."""
    d = bytearray(raw_model)
    if d[:4] != b'FRES' or _u32(d, 8) != 0x00050003:
        raise ValueError('not a BFRES 0.5 model')
    if _u64(d, 0x48) or _u64(d, 0x50) or _u16(d, 0xc0):
        raise ValueError('the model already has material animations')
    secs, entries, ptrs = rlt_read(d)
    s0_end = secs[0][1] + secs[0][2]
    gpu_at = min(s[1] for s in secs[1:] if s[2]) if len(secs) > 1 else _u32(d, 0x18)
    if any(d[s0_end:gpu_at]):
        raise ValueError('data between section 0 and the GPU data')
    empty = _u64(d, 0xb0)  # (the string table pointer is its first string, "": Armor_001's FMAA path / dict root)
    blob = Blob(_align(s0_end, 8))
    if _string(d, empty) != b'':
        # (2026-12-04, look models: a character look's copy of the set, e.g. Linkle's, was written by another tool
        # whose pool starts with "-1" and has no "": the FMAAs get their own empty string in the new data)
        empty = blob.string('')
    n = len(anims)
    heads = blob.add(bytes(0x78 * n))  # (contiguous: the header's array)
    names = []
    for i, (part, alb, mats) in enumerate(anims):
        h = heads + i * 0x78
        m = len(mats)
        blob.pad(8)
        bind = blob.add(b'\xff\xff' * m + bytes(_align(2 * m, 8) - 2 * m))
        blob.pad(8)
        mdata = blob.add(bytes(0x40 * m))
        for j, mat in enumerate(mats):
            md = mdata + j * 0x40
            blob.pad(8)
            info = blob.add(bytes(0x10))
            blob.ptr(info, blob.string('_a0'))
            blob.b[info + 8 - blob.base:info + 0x10 - blob.base] = bytes.fromhex('0000ffffff000000')
            curve = blob.add(bytes(0x10) + CURVE_TAIL)
            frames = blob.add(CURVE_FRAMES)
            keys = blob.add(CURVE_KEYS)
            blob.ptr(curve, frames)
            blob.ptr(curve + 8, keys)
            blob.ptr(md, blob.string(mat))
            blob.ptr(md + 0x10, info)
            blob.ptr(md + 0x18, curve)
            tail = bytes.fromhex('ffff') + struct.pack('<H', j) + bytes.fromhex('ffffffff' 'ffff000001000000'
                                                                                 '0100000000000000')
            blob.b[md + 0x28 - blob.base:md + 0x40 - blob.base] = tail
        blob.pad(8)
        runtime = blob.add(bytes(16 * 8))
        desc = blob.add(b'\xff' * (16 * 8))
        texnames = blob.add(bytes(16 * 8))
        for k, suf in enumerate(SUFFIX_ORDER):
            blob.ptr(texnames + k * 8, blob.string(alb if suf == 0 else f'{alb}.{suf}'))
        blob.b[h - blob.base:h + 4 - blob.base] = b'FMAA'
        name = f'{part}_ftp'
        names.append(name)
        blob.ptr(h + 0x10, blob.string(name))
        blob.ptr(h + 0x18, empty)
        blob.ptr(h + 0x28, bind)
        blob.ptr(h + 0x30, mdata)
        blob.ptr(h + 0x38, runtime)
        blob.ptr(h + 0x40, texnames)
        blob.ptr(h + 0x50, 0)  # (null user-data dictionary, listed in the table as Armor_001's is)
        blob.ptr(h + 0x58, desc)
        struct.pack_into('<HHHHIIHHHH', blob.b, h + 0x60 - blob.base, 0, 0, m, m, 15, 0x20 * m, 0, m, 0, 16)
    # (dictionary order = array order, as Armor_001: Head, Lower, Upper sorted the same way here)
    dic = blob.dict(names, [blob.string(x) for x in names], empty)
    old_rlt = _u32(d, 0x18)
    out, shift = _insert(d, secs, ptrs, blob, gpu_at)
    del out[old_rlt + shift:]  # (the old table; _finish writes the new one)
    secs[0][2] = blob.at() - secs[0][1]
    new = dict(blob.ptrs)
    struct.pack_into('<Q', out, 0x48, heads)
    struct.pack_into('<Q', out, 0x50, dic)
    struct.pack_into('<H', out, 0xc0, n)
    new[0x48] = new[0x50] = 0
    _blocks_fix(out, _u16(out, 0x16), gpu_at, shift)
    return bytes(_finish(out, secs, entries, new, ptrs))


# ---------------------------------------------------------------------------------------------------------------
# The textures: recoloured BC1 copies, added to the BNTX inside the .Tex file

def _srgb_to_lin(c):
    c /= 255.0
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def _lin_to_srgb(x):
    x = 0.0 if x < 0 else 1.0 if x > 1 else x
    return 255.0 * (12.92 * x if x <= 0.0031308 else 1.055 * x ** (1 / 2.4) - 0.055)


def _rgb565(c):
    return (((c >> 11) & 31) * 255 + 15) // 31, (((c >> 5) & 63) * 255 + 31) // 63, ((c & 31) * 255 + 15) // 31


def _to565(r, g, b):
    return (min(31, int(r * 31 / 255 + 0.5)) << 11) | (min(63, int(g * 63 / 255 + 0.5)) << 5) | min(31, int(b * 31 / 255 + 0.5))


def _hsv(r, g, b):
    """(hue degrees, saturation 0..1, value 0..1) of an sRGB colour (0..255); hue -1 for greys."""
    mx, mn = max(r, g, b), min(r, g, b)
    if mx == mn:
        return -1.0, 0.0, mx / 255.0
    if mx == r:
        hue = 60.0 * (((g - b) / (mx - mn)) % 6)
    elif mx == g:
        hue = 60.0 * ((b - r) / (mx - mn) + 2)
    else:
        hue = 60.0 * ((r - g) / (mx - mn) + 4)
    return hue, (mx - mn) / mx, mx / 255.0


def cloth_weight(r, g, b):
    """0..1: how much an sRGB colour is the green cloth (hue ~70-170 degrees, some saturation). The Twilight set's
    own detector (2026-12-04, confirmed by the user): kept as it is for Armor_210 and its look copies."""
    mx = max(r, g, b)
    if mx < 6 or mx == min(r, g, b):
        return 0.0
    hue, sat, _v = _hsv(r, g, b)
    hw = min(1.0, max(0.0, (hue - 62) / 18), max(0.0, (178 - hue) / 18))
    sw = min(1.0, max(0.0, (sat - 0.08) / 0.12))
    return hw * sw


# (2026-12-05 all-dye) Any armor's cloth, found per albedo: the dominant band of saturated hues. Warm hues (skin,
# leather, wood, brass, gold, blond hair) are never cloth; greys/whites/metal (low saturation) and near-black neither.
# A texture whose best band covers less than MIN_COVER of its colours has no clear cloth and is left alone.
WARM = (12.0, 58.0)
MIN_SAT, MIN_VAL = 0.18, 0.06
MIN_COVER = 0.22


def _warm_dist(h):
    """Degrees from h to the warm band (0 inside it)."""
    lo, hi = WARM
    if lo <= h <= hi:
        return 0.0
    return min(abs((h - lo + 180) % 360 - 180), abs((h - hi + 180) % 360 - 180))


def _leather(h, s, v):
    """Dark, dull reds and browns (leather, wood): never cloth."""
    return (h >= 335 or h < 12) and s * v < 0.2


def _skin(h, s, v):
    return 10 <= h <= 40 and 0.2 <= s <= 0.65 and v >= 0.45


MAX_SKIN = 0.35  # (a texture with more bright skin colour than this is a face: Fierce Deity's head)


def _endpoint_counts(data):
    """{rgb565 colour: count} of the BC1 endpoint colours (two per 4x4 block): the texture's colours by area."""
    from collections import Counter
    words = array('H', bytes(data[:len(data) // 8 * 8]))
    cnt = Counter(words[0::4])
    cnt.update(words[1::4])
    return cnt, len(words) // 2


def cloth_band(data):
    """The cloth of a BC1 albedo: {'hue', 'half', 'cover'} (the dominant non-warm saturated hue band and the share of
    the texture's colours in it), or None when no band holds MIN_COVER."""
    cnt, total = _endpoint_counts(data)
    if not total:
        return None
    hist = [0.0] * 36
    skin = 0
    for c, n in cnt.items():
        h, s, v = _hsv(*_rgb565(c))
        if h >= 0 and _skin(h, s, v):
            skin += n
        if h >= 0 and s >= MIN_SAT and v >= MIN_VAL and not _leather(h, s, v):
            hist[int(h // 10) % 36] += n
    if skin > MAX_SKIN * total:
        return None
    best = None
    for b in range(36):
        window = [((b + k) % 36, hist[(b + k) % 36]) for k in range(-2, 3)]
        s = sum(n for _i, n in window)
        if not s:
            continue
        # circular mean of the window's bins
        x = sum(n * math.cos(math.radians(i * 10 + 5)) for i, n in window)
        y = sum(n * math.sin(math.radians(i * 10 + 5)) for i, n in window)
        centre = math.degrees(math.atan2(y, x)) % 360
        if _warm_dist(centre) < 4:
            continue
        if best is None or s > best[0]:
            best = (s, centre, b)
    if best is None or best[0] / total < MIN_COVER:
        return None
    s, centre, b = best
    peak = max(hist[(b + k) % 36] for k in range(-2, 3))
    half = 20.0
    for k in range(1, 6):  # (out to +-50 degrees while the neighbours still hold some of the cloth)
        for i in ((int(centre // 10) + k) % 36, (int(centre // 10) - k) % 36):
            if hist[i] >= 0.12 * peak:
                half = max(half, abs(((i * 10 + 5) - centre + 180) % 360 - 180) + 5)
    return {'hue': centre, 'half': min(half, 50.0), 'cover': s / total}


def band_weight_fn(band):
    """The 0..1 cloth weight of an sRGB colour for a band from cloth_band ('legacy': the Twilight detector)."""
    if band == 'legacy':
        return cloth_weight
    hue0, half = band['hue'], band['half']
    red_band = hue0 >= 335 or hue0 < 12

    def w(r, g, b):
        h, s, v = _hsv(r, g, b)
        if h < 0:
            return 0.0
        dh = abs((h - hue0 + 180) % 360 - 180)
        hw = min(1.0, max(0.0, (half + 12 - dh) / 12))
        if not hw:
            return 0.0
        hw *= min(1.0, _warm_dist(h) / 6)
        if not red_band and _leather(h, s, v):  # (a red cloth's own dark shading stays in)
            return 0.0
        sw = min(1.0, max(0.0, (s - 0.10) / 0.10))
        vw = min(1.0, max(0.0, (v - 0.03) / 0.05))
        return hw * sw * vw
    return w


def _lum(lr, lg, lb):
    return 0.2126 * lr + 0.7152 * lg + 0.0722 * lb


def recolour_plan(data, weight=cloth_weight):
    """(The cloth's mean luminance in a BC1 image (endpoint colours weighted by weight), its share), or None."""
    words = array('H', bytes(data[:len(data) // 8 * 8]))
    acc = wsum = 0.0
    cache = {}
    for i in range(0, len(words), 4):
        for c in (words[i], words[i + 1]):
            v = cache.get(c)
            if v is None:
                r, g, b = _rgb565(c)
                v = cache[c] = (weight(r, g, b), _lum(_srgb_to_lin(r), _srgb_to_lin(g), _srgb_to_lin(b)))
            acc += v[0] * v[1]
            wsum += v[0]
    return (acc / wsum, wsum / max(1, len(words) // 2)) if wsum else None


def recolour_bc1(data, stain, cloth_lum, weight=cloth_weight):
    """A copy of BC1 data (any swizzle: blocks stay whole) with the cloth recoloured to StainColor stain."""
    words = array('H', bytes(data[:len(data) // 8 * 8]))
    target = DYE_LINEAR[stain]
    lut = {}

    def mapc(c):
        v = lut.get(c)
        if v is None:
            r, g, b = _rgb565(c)
            w = weight(r, g, b)
            if w <= 0:
                v = c
            else:
                lr, lg, lb = _srgb_to_lin(r), _srgb_to_lin(g), _srgb_to_lin(b)
                k = _lum(lr, lg, lb) / cloth_lum
                o = [t * k for t in target]
                top = max(o)
                if top > 1:
                    o = [x / top for x in o]
                o = [_lin_to_srgb(x) for x in o]
                v = _to565(*(a + (b2 - a) * w for a, b2 in zip((r, g, b), o)))
            lut[c] = v
        return v

    for i in range(0, len(words), 4):
        c0, c1 = words[i], words[i + 1]
        n0, n1 = mapc(c0), mapc(c1)
        if n0 == c0 and n1 == c1:
            continue
        idx = words[i + 2] | words[i + 3] << 16
        if c0 > c1:  # (4-colour block: must stay c0 > c1)
            if n0 < n1:
                n0, n1, idx = n1, n0, idx ^ 0x55555555  # (0<->1, 2<->3)
            elif n0 == n1:
                idx = 0  # (all four colours the same now; 3 would be transparent)
        else:  # (3-colour + transparent block: must stay c0 <= c1)
            if n0 > n1:
                low = ~(idx >> 1) & 0x55555555  # (entries 0 and 1 swap; 2 and 3 stay)
                n0, n1, idx = n1, n0, idx ^ low
        words[i], words[i + 1], words[i + 2], words[i + 3] = n0, n1, idx & 0xffff, idx >> 16
    out = bytearray(words.tobytes())
    out += bytes(data[len(out):])
    return bytes(out)


def patch_bntx(bn, new_textures):
    """The BNTX with textures added. new_textures: [(source texture name, new name, image bytes of the source's
    size)]. Each copy keeps the source's BRTI (format, size, mips, layout)."""
    bn = bytearray(bn)
    if bn[:4] != b'BNTX' or bn[0x20:0x24] != b'NX  ':
        raise ValueError('not a BNTX')
    secs, entries, ptrs = rlt_read(bn)
    if len(secs) != 2:
        raise ValueError('BNTX relocation table not as expected')
    count, arr, data_blk, dic = _u32(bn, 0x24), _u64(bn, 0x28), _u64(bn, 0x30), _u64(bn, 0x38)
    if bn[data_blk:data_blk + 4] != b'BRTD' or secs[1][1] != data_blk:
        raise ValueError('BRTD not where expected')
    brti = [_u64(bn, arr + i * 8) for i in range(count)]
    by_name = {}
    for b in brti:
        by_name[_string(bn, _u64(bn, b + 0x60)).decode('ascii')] = b
    root_ptr = _u64(bn, dic + 0x10)
    s0_end = secs[0][1] + secs[0][2]
    if any(bn[s0_end:data_blk]):
        raise ValueError('data between section 0 and BRTD')
    brtd_size = _u32(bn, data_blk + 8)
    brtd_end = data_blk + brtd_size
    if brtd_end != _u32(bn, 0x18):
        raise ValueError('BRTD is not last')
    blob = Blob(_align(s0_end, 8))
    # the images go after BRTD's own data (moved by the shift later: offsets kept relative to data_blk)
    images = bytearray()
    new_brti, names = [], []
    for src_name, new_name, image in new_textures:
        src = by_name[src_name]
        size = _u32(bn, src + 8)
        mips = _u16(bn, src + 0x16)
        img_size = _u32(bn, src + 0x50)
        mip_arr = _u64(bn, src + 0x70)
        mip0 = _u64(bn, mip_arr)
        if len(image) != img_size or not (src < mip_arr < src + size):
            raise ValueError(f'{src_name}: unexpected layout')
        at = data_blk + brtd_size + len(images)  # (absolute: the shift keeps 0x1000 alignment)
        pad = _align(at, max(0x200, _u32(bn, src + 0x54))) - at
        images += bytes(pad)
        img_off = data_blk + brtd_size + len(images)  # (before the shift)
        images += image
        blob.pad(8)
        o = blob.add(bytes(bn[src:src + size]))
        for p, s in ptrs.items():
            if not (src <= p < src + size):
                continue
            v = _u64(bn, p)
            if s == 1:
                v = img_off + (v - mip0)
            elif src <= v < src + size:
                v = o + (v - src)
            blob.ptr(o + (p - src), v, s)
        blob.ptr(o + 0x60, blob.string(new_name))
        for k in range(mips):
            if o + (mip_arr - src) + k * 8 not in blob.ptrs:
                raise ValueError(f'{src_name}: mip {k} pointer not relocated')
        new_brti.append(o)
        names.append(new_name)
    all_brti = brti + new_brti
    blob.pad(8)
    new_arr = blob.add(bytes(8 * len(all_brti)))
    for i, b in enumerate(all_brti):
        blob.ptr(new_arr + i * 8, b)
    old_names = [_string(bn, _u64(bn, b + 0x60)).decode('ascii') for b in brti]
    name_ptrs = [_u64(bn, b + 0x60) for b in brti] + [_u64(blob.b, b + 0x60 - blob.base) for b in new_brti]
    new_dic = blob.dict(old_names + names, name_ptrs, root_ptr, magic=b'_DIC')
    blob.pad(8)
    # block chain: the last old BRTI -> the new ones -> BRTD (the last new one covers the arrays and padding)
    last_old = max(brti)
    gpu_at = data_blk
    out, shift = _insert(bn, secs, ptrs, blob, gpu_at)
    chain = [last_old] + new_brti
    for a, b in zip(chain, chain[1:]):
        struct.pack_into('<II', out, a + 4, b - a, b - a)
    nb = data_blk + shift
    struct.pack_into('<II', out, chain[-1] + 4, nb - chain[-1], nb - chain[-1])
    # the images: the BRTD block grows; their pointers (section 1) move with the shift
    for p, s in blob.ptrs.items():
        if s == 1:
            struct.pack_into('<Q', out, p, _u64(out, p) + shift)
    out = out[:nb + brtd_size] + images
    new_size = _align(len(out), 0x1000) - nb  # (BRTD ends on a 0x1000 boundary, as the game's files)
    out += bytes(nb + new_size - len(out))
    struct.pack_into('<I', out, nb + 8, new_size)
    secs[0][2] = blob.at() - secs[0][1]
    secs[1][2] = new_size
    struct.pack_into('<I', out, 0x24, len(all_brti))
    struct.pack_into('<Q', out, 0x28, new_arr)
    struct.pack_into('<Q', out, 0x38, new_dic)
    return bytes(_finish(out, secs, entries, blob.ptrs, ptrs))


def _tex_bntx(d):
    """(relocation data, embedded-file entry, BNTX offset, size, BNTX bytes, {texture name: BRTI offset})."""
    secs, entries, ptrs = rlt_read(d)
    if _u16(d, 0xc8) != 1 or 0x98 not in ptrs:
        raise ValueError('.Tex: not one embedded file')
    ext = _u64(d, 0x98)
    off, size = _u64(d, ext), _u32(d, ext + 8)
    bn = bytes(d[off:off + size])
    if bn[:4] != b'BNTX' or _u32(bn, 0x1c) != size:
        raise ValueError('.Tex: no BNTX')
    count, arr = _u32(bn, 0x24), _u64(bn, 0x28)
    found = {}
    for i in range(count):
        b = _u64(bn, arr + i * 8)
        found[_string(bn, _u64(bn, b + 0x60)).decode('ascii')] = b
    return (secs, entries, ptrs), ext, off, size, bn, found


def _bc1_image(bn, found, alb):
    """The mip-0 BC1 data of texture alb, or None (absent, not BC1, or already has dye copies)."""
    b = found.get(alb)
    if b is None or _u32(bn, b + 0x1c) not in (0x1a01, 0x1a06):
        return None
    if any(f'{alb}.{k}' in found for k in range(1, 16)):
        return None
    m0, isz = _u64(bn, _u64(bn, b + 0x70)), _u32(bn, b + 0x50)
    return bn[m0:m0 + isz]


def patch_tex(raw_tex, armor, parts):
    """The .Tex file with each albedo dyed 1..15. parts: [(albedo, band)] (band from cloth_band, or 'legacy' for
    the Twilight detector); an albedo listed twice is done once."""
    d = bytearray(raw_tex)
    (secs, entries, ptrs), ext, off, size, bn, found = _tex_bntx(d)
    new, report, seen = [], [], set()
    for alb, band in parts:
        if alb in seen:
            continue
        seen.add(alb)
        image = _bc1_image(bn, found, alb)
        if image is None:
            raise ValueError(f'{alb}: not a BC1 texture, or already dyed')
        weight = band_weight_fn(band)
        plan = recolour_plan(image, weight)
        if plan is None:
            raise ValueError(f'{alb}: no cloth colour found')
        report.append(f'{alb}: cloth {plan[1] * 100:.0f}%' +
                      ('' if band == 'legacy' else f' (hue {band["hue"]:.0f}+-{band["half"]:.0f})'))
        for k in range(1, 16):
            new.append((alb, f'{alb}.{k}', recolour_bc1(image, k, plan[0], weight)))
    nbn = patch_bntx(bn, new)
    if off + size > secs[-1][1] + secs[-1][2] or d[off + size:_u32(d, 0x18)].count(0) != _u32(d, 0x18) - off - size:
        raise ValueError('.Tex: data after the BNTX')
    out = bytearray(d[:off]) + nbn  # (the BNTX is the last section: everything after it is the RLT)
    out += bytes(_align(len(out), 0x1000) - len(out))
    for sec in secs:
        if sec[1] == off:
            sec[2] = len(out) - off
    struct.pack_into('<I', out, ext + 8, len(nbn))
    _blocks_fix_to(out, _u16(out, 0x16), len(out))
    return bytes(_finish(out, secs, entries, {}, ptrs)), report


def _blocks_fix_to(d, first, end):
    """The last block (the string pool, which spans the embedded file) ends where the RLT starts."""
    o, last = first, first
    while o:
        last = o
        nxt = _u32(d, o + 4)
        o = o + nxt if nxt else 0
    struct.pack_into('<I', d, last + 8, end - last)


# ---------------------------------------------------------------------------------------------------------------
# (2026-12-05 all-dye) Which albedo of which part is cloth, for any armor model

PART_RE = re.compile(r'_(Head|Upper|Lower)(?:_|$)')
NOT_CLOTH = re.compile(r'^Link_|Hair|Skin|Eye|Face|Emm|Glass', re.I)


def model_parts(d, ptrs):
    """{part: [(material name, [texture names])]} from each FMDL (+0x40 material array of 0xb8-byte FMATs, count
    u16 +0x6c) whose name ends in _Head/_Upper/_Lower (or has it before another suffix)."""
    out = {}
    i = d.find(b'FMDL')
    while i >= 0:
        if i + 0x10 in ptrs and i + 0x40 in ptrs:
            name = (_string(d, _u64(d, i + 0x10)) or b'').decode('ascii', 'replace')
            m = PART_RE.search(name)
            arr, n = _u64(d, i + 0x40), _u16(d, i + 0x6c)
            if m and 0 < n < 64 and d[arr:arr + 4] == b'FMAT':
                for k in range(n):
                    f = arr + k * 0xb8
                    if d[f:f + 4] != b'FMAT' or f + 0x10 not in ptrs:
                        break
                    mname = _string(d, _u64(d, f + 0x10))
                    texs = []
                    tarr = _u64(d, f + 0x38) if f + 0x38 in ptrs else 0
                    for t in range(32):
                        if not tarr or tarr + t * 8 not in ptrs:
                            break
                        s = _string(d, _u64(d, tarr + t * 8))
                        if s is None:
                            break
                        texs.append(s.decode('ascii', 'replace'))
                    if mname:
                        out.setdefault(m.group(1), []).append((mname.decode('ascii', 'replace'), texs))
        i = d.find(b'FMDL', i + 4)
    return out


def is_legacy(armor):
    """The Twilight set and its look copies (Armor_210, Coop<tag>_210) keep the green-only detector."""
    return re.match(r'^(Armor|Coop[A-Z]+)_210$', armor) is not None


def plan_anims(model, tex, armor, ptrs=None):
    """[(part, albedo, [materials], band)] for every part with clear cloth (the albedo with the most cloth texels of
    the part's materials' first textures), plus a list of skip notes."""
    if ptrs is None:
        ptrs = rlt_read(model)[2]
    legacy = is_legacy(armor)
    if legacy:  # (as 2026-12-04: the <armor>_<part>_Alb albedos, cloth or not)
        return [(p, a, m, 'legacy') for p, a, m in anims_for(model, ptrs, armor)], []
    _r, _e, _o, _s, bn, found = _tex_bntx(bytearray(tex))
    out, notes = [], []
    for part, mats in sorted(model_parts(model, ptrs).items()):
        best = None
        for alb in sorted({t[0] for _m, t in mats if t}):
            if not alb.endswith('_Alb') or '.' in alb or NOT_CLOTH.search(alb[len(armor):] if alb.startswith(armor)
                                                                         else alb):
                continue
            image = _bc1_image(bn, found, alb)
            if image is None:
                continue
            band = cloth_band(image)
            if band is None:
                notes.append(f'{alb}: no clear cloth')
                continue
            score = band['cover'] * len(image)
            if best is None or score > best[0]:
                best = (score, alb, band)
        if best:
            users = sorted({m for m, t in mats if t and t[0] == best[1]})
            out.append((part, best[1], users, best[2]))
    return sorted(out), notes


def has_dye_anims(model):
    """True when the (decompressed) model already has material animations (the game's dyeable armors)."""
    return model[:4] == b'FRES' and (_u16(model, 0xc0) != 0 or _u64(model, 0x48) != 0)


def dye_parts(model):
    """The parts (Head/Upper/Lower) a model's material animations dye (by name: <part>_ftp / ..._<part>_..._fsp)."""
    out = set()
    n, arr = _u16(model, 0xc0), _u64(model, 0x48)
    for k in range(min(n, 64)):
        s = _string(model, _u64(model, arr + k * 0x78 + 0x10))
        m = re.search(r'(?:^|_)(Head|Upper|Lower)_', (s or b'').decode('ascii', 'replace'))
        if m:
            out.add(m.group(1))
    return sorted(out)


# ---------------------------------------------------------------------------------------------------------------

def build(model_path, tex_path, out_dir, armor=ARMOR, log=print, info=None):
    """Write <out_dir>/Model/<armor>.sbfres and .Tex.sbfres with the dye data. Returns the written paths; info (a
    dict) gets 'parts': the parts that got dye animations. Raises ValueError when there is nothing to dye."""
    import oead

    def read(p):
        raw = open(p, 'rb').read()
        if raw[:4] == b'Yaz0':
            return bytes(oead.yaz0.decompress(raw)), struct.unpack_from('>I', raw, 8)[0]
        return raw, 0

    model, malign = read(model_path)
    if has_dye_anims(model):
        if info is not None:
            info['parts'] = dye_parts(model)
        raise ValueError('the model already has material animations')
    tex, talign = read(tex_path)
    _s, _e, ptrs = rlt_read(model)
    anims, notes = plan_anims(model, tex, armor, ptrs)
    if not anims:
        raise ValueError(f'{armor}: no cloth found' + (f' ({"; ".join(notes)})' if notes else ''))
    new_model = patch_model(model, [(p, a, m) for p, a, m, _b in anims])
    new_tex, report = patch_tex(tex, armor, [(a, b) for _p, a, _m, b in anims])
    os.makedirs(os.path.join(out_dir, 'Model'), exist_ok=True)
    paths = []
    for name, data, align in ((f'{armor}.sbfres', new_model, malign), (f'{armor}.Tex.sbfres', new_tex, talign)):
        p = os.path.join(out_dir, 'Model', name)
        tmp = p + '.tmp'
        with open(tmp, 'wb') as f:
            f.write(bytes(oead.yaz0.compress(data, data_alignment=align or 0x1000, level=COMPRESS_LEVEL)))
        os.replace(tmp, p)
        paths.append(p)
    if info is not None:
        info['parts'] = sorted({p for p, _a, _m, _b in anims})
    log(f'dye: {armor}: ' + '; '.join(f'{p}_ftp on {", ".join(m)}' for p, _a, m, _b in anims) + ' | ' +
        '; '.join(report + notes))
    return paths


COMPRESS_LEVEL = 6

if __name__ == '__main__':
    import sys
    romfs, out = sys.argv[1], sys.argv[2]
    for a in sys.argv[3:] or [ARMOR]:
        try:
            build(os.path.join(romfs, 'Model', a + '.sbfres'), os.path.join(romfs, 'Model', a + '.Tex.sbfres'), out,
                  armor=a)
        except ValueError as e:
            print(f'dye: {a}: skipped ({e})')
