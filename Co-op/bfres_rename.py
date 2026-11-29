"""(2026-11-28, mod looks) Rename the textures of a bfres model + its .Tex file (same length: Armor_001_Hood_Alb.0 ->
CoopV_001_Hood_Alb.0) and rebuild every name dictionary (_DIC, a Patricia tree over the names' bits) that holds a
renamed name. The game keeps loaded textures by NAME across models, so a model copy whose textures keep the plain
names mixes them with the plain model's (a partner figure in another dye's colours, test_look.sh 2026-11-28).
Used by build_overlay.py look_copy. `python bfres_rename.py <file.sbfres>...` checks that the tree builder rebuilds
every dictionary of the files exactly as it is (no renaming)."""
import struct


def _bit(name, b):
    i = b >> 3
    if i >= len(name):
        return 0
    return (name[len(name) - 1 - i] >> (b & 7)) & 1


def _first_diff(a, b):
    for b_ in range(max(len(a), len(b)) * 8):
        if _bit(a, b_) != _bit(b, b_):
            return b_
    return -1


def build_tree(names):
    """[(ref bit, left, right)] for a root (empty name) + names, the way Nintendo's ResDict builds it."""
    nodes = [[-1, 0, 0, b'']]
    for k in names:
        prev, cur = 0, nodes[0][1]
        while nodes[cur][0] > nodes[prev][0]:
            prev, cur = cur, (nodes[cur][2] if _bit(k, nodes[cur][0]) else nodes[cur][1])
        bit = _first_diff(nodes[cur][3], k)
        prev, cur = 0, nodes[0][1]
        while nodes[cur][0] > nodes[prev][0] and nodes[cur][0] < bit:
            prev, cur = cur, (nodes[cur][2] if _bit(k, nodes[cur][0]) else nodes[cur][1])
        new = len(nodes)
        node = [bit, new, cur, k] if _bit(k, bit) == 0 else [bit, cur, new, k]
        nodes.append(node)
        if prev == 0:
            nodes[0][1] = new
        elif _bit(k, nodes[prev][0]):
            nodes[prev][2] = new
        else:
            nodes[prev][1] = new
    return [(n[0], n[1], n[2]) for n in nodes]


def _string_at(d, off):
    if off < 0 or off + 2 > len(d):
        return None
    n = struct.unpack_from('<H', d, off)[0]
    if off + 2 + n >= len(d) or d[off + 2 + n] != 0:
        return None
    s = bytes(d[off + 2:off + 2 + n])
    return s if all(32 <= c < 127 for c in s) else None


def find_dicts(d):
    """[(offset, base, [names])]: every _DIC whose name pointers resolve (from the file start or an inner BNTX)."""
    bases = [0] + [i for i in range(0, len(d) - 4, 8) if d[i:i + 4] == b'BNTX']
    # (BNTX writes the magic _DIC; this BFRES version writes 0 there: find those by their root node, ref bit -1)
    cands = set()
    i = d.find(b'_DIC')
    while i >= 0:
        cands.add(i)
        i = d.find(b'_DIC', i + 4)
    root = b'\xff\xff\xff\xff'
    i = d.find(root)
    while i >= 0:
        o = i - 8
        if o >= 0 and o % 4 == 0 and d[o:o + 4] == b'\0\0\0\0':
            cands.add(o)
        i = d.find(root, i + 1)
    out = []
    for i in sorted(cands):
        cnt = struct.unpack_from('<i', d, i + 4)[0]
        if 0 <= cnt < 100000 and i + 8 + (cnt + 1) * 16 <= len(d):
            for base in sorted(bases, key=lambda b: -b if b <= i else 1 << 62):
                names = []
                for k in range(cnt + 1):
                    ptr = struct.unpack_from('<Q', d, i + 8 + k * 16 + 8)[0]
                    s = _string_at(d, base + ptr) if ptr else (b'' if k == 0 else None)
                    if s is None:
                        break
                    names.append(s)
                if len(names) == cnt + 1 and names[0] == b'' and struct.unpack_from('<i', d, i + 8)[0] == -1:
                    if d[i:i + 4] == b'_DIC' or (cnt and tree_matches(d, i, names[1:])):
                        out.append((i, base, names[1:]))
                    break
    return out


def write_tree(d, off, names):
    for k, (ref, left, right) in enumerate(build_tree(names)):
        struct.pack_into('<iHH', d, off + 8 + k * 16, ref, left, right)


def tree_matches(d, off, names):
    want = build_tree(names)
    for k, t in enumerate(want):
        if struct.unpack_from('<iHH', d, off + 8 + k * 16) != t:
            return False
    return True


def dict_names(d, off, base):
    """The names of the dictionary at off (pointers from base), as the file has them now."""
    cnt = struct.unpack_from('<i', d, off + 4)[0]
    return [_string_at(d, base + struct.unpack_from('<Q', d, off + 8 + k * 16 + 8)[0]) for k in range(1, cnt + 1)]


def rebuild(d, dicts):
    """Rebuild the trees of dicts (find_dicts taken BEFORE an in-place rename) from their current names."""
    for off, base, _ns in dicts:
        names = dict_names(d, off, base)
        if any(n is None for n in names):
            raise ValueError(f'dictionary at {off:#x}: unreadable name after the rename')
        write_tree(d, off, names)


def texture_names(tex):
    """The texture names of a .Tex bfres (decompressed): the names in its BNTX's dictionaries."""
    names = set()
    for _off, base, ns in find_dicts(tex):
        if base:
            names.update(ns)
    return names


def rename(d, names, old, new):
    """Rename, in place in bytearray d, each length-prefixed string in names that starts with old (same length as
    new) and rebuild the dictionaries holding one. Returns the number of strings renamed; raises when a dictionary
    can't be rebuilt the way the file has it (the builder would then be wrong for this file)."""
    assert len(old) == len(new)
    dicts = find_dicts(d)
    for off, _base, ns in dicts:
        if not tree_matches(d, off, ns):
            raise ValueError(f'dictionary at {off:#x} is not rebuilt as the file has it')
    n = 0
    for s in names:
        if not s.startswith(old):
            continue
        t = new + s[len(old):]
        pat = struct.pack('<H', len(s)) + s + b'\0'
        i = d.find(pat)
        while i >= 0:
            d[i + 2:i + 2 + len(s)] = t
            n += 1
            i = d.find(pat, i + len(pat))
    for off, base, ns in find_dicts(d):
        write_tree(d, off, ns)
    return n


if __name__ == '__main__':
    import sys
    import oead
    for p in sys.argv[1:]:
        raw = open(p, 'rb').read()
        d = bytearray(oead.yaz0.decompress(raw) if raw[:4] == b'Yaz0' else raw)
        ds = find_dicts(d)
        bad = [hex(o) for o, _b, ns in ds if not tree_matches(d, o, ns)]
        print(p, f'{len(ds)} dictionaries, {sum(len(x[2]) for x in ds)} names, mismatched: {bad or "none"}')
