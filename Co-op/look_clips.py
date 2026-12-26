"""(2026-12-01, Zelda's Ballad) A character mod that brings its own clips in extra animation sets (Zelda: Model/
Custom_Girly_Animations*.sbfres, added by its GameROMPlayer AS list) disables the player's originals in
Player_Animation by prefixing their names with '___' (___Nml_Move_Walk, ___Nml_Move_Run, ___Nml_Wait...: 46 of them).
Since za2 (below) the look keeps the mod's own AS list and sets, so those clips stay disabled and her own play.
enable_disabled_clips() is the fallback when the sets cannot be used (SAVAGEWIND_COOP_LOOKANIMSETS=0, a set missing,
a loose GameROMPlayer): it gives the '___' clips their plain names back, in place (the name shrinks by 3: shorter
length prefix, zero padding) and rebuilds the name dictionaries, so the player uses the game's own walk/run clips.
SAVAGEWIND_COOP_LOOKCLIPS=0 (when building the overlay): off."""
import os
import struct
import zlib

import oead

import bfres_rename


def enable_disabled_clips(raw, log=print):
    """raw: an .sbfres (Yaz0 or not). Returns the file with the '___' clips renamed, or raw unchanged."""
    if os.environ.get('SAVAGEWIND_COOP_LOOKCLIPS') == '0':
        return raw
    raw = bytes(raw)
    yaz = raw[:4] == b'Yaz0'
    d = bytearray(oead.yaz0.decompress(raw) if yaz else raw)
    if d[:4] != b'FRES' or b'___' not in d:
        return raw
    dicts = bfres_rename.find_dicts(d)
    if not dicts:
        return raw
    for off, _base, ns in dicts:
        if not bfres_rename.tree_matches(d, off, ns):
            return raw  # (not a file the tree builder reproduces: leave it)
    existing = set()
    for _off, _base, ns in dicts:
        existing.update(ns)
    names = sorted(n for n in existing if n.startswith(b'___') and len(n) > 3)
    done = 0
    for s in names:
        t = s[3:]
        if t in existing:
            continue  # (the plain name is taken: keep it disabled)
        pat = struct.pack('<H', len(s)) + s + b'\0'
        i = d.find(pat)
        while i >= 0:
            d[i:i + 2] = struct.pack('<H', len(t))
            d[i + 2:i + 2 + len(s) + 1] = t + b'\0' * (len(s) - len(t) + 1)
            done += 1
            i = d.find(pat, i + len(pat))
    if not done:
        return raw
    bfres_rename.rebuild(d, dicts)
    log(f'look animation: {len(names)} disabled clip(s) ("___" prefix) given their plain names back')
    if yaz:
        align = struct.unpack_from('>I', raw, 8)[0]
        return bytes(oead.yaz0.compress(bytes(d), data_alignment=align, level=6))
    return bytes(d)


# ---- (2026-12-01, za2) a look's own extra animation sets ------------------------------------------------------------
# Zelda's Ballad loads its clips from six extra sets (Model/Custom_Girly_Animations{,_H,_P,_R,_S,_T}.sbfres) named by
# extra AddReses in its GameROMPlayer AS list. That list used to leave the game on the loading screen for ever: NOT
# because of the extra entries, but because the co-op overlay served the game's ResourceSizeTable while the mod's
# GameROMPlayer carries bigger AS files (Player_Wait.bas, Player_Move.bas, ...): their parse heap (sized from the
# table) is too small, the load fails and the stage waits on it. A missing resource (an AddRes naming a file nobody
# serves) stalls the same way. So: keep the mod's GameROMPlayer in the look's pack, serve the sets as plain new files
# (Model/<set>.sbfres at the overlay root, where the partner figures find them too), give every file the mod changed
# or added the mod's own table entry (or an estimate), and leave the mod's '___'-disabled clips disabled (her sets
# carry those names). SAVAGEWIND_COOP_LOOKANIMSETS=0 (when building the overlay): off, back to the game's AS list.
RSTB_REL = 'System/Resource/ResourceSizeTable.product.srsizetable'
GP_REL = 'Actor/Pack/GameROMPlayer.sbactorpack'


def anim_sets_enabled():
    return os.environ.get('SAVAGEWIND_COOP_LOOKANIMSETS') != '0'


def _unyaz(b):
    b = bytes(b)
    return bytes(oead.yaz0.decompress(b)) if b[:4] == b'Yaz0' else b


def _addres_anims(gp_sarc):
    f = gp_sarc.get_file('Actor/ASList/Player.baslist')
    if f is None:
        return None, []
    al = oead.aamp.ParameterIO.from_binary(bytes(f.data))
    if 'AddReses' not in al.lists:
        return al, []
    out = []
    for _k, o in al.lists['AddReses'].objects.items():
        if 'Anim' in o.params:
            out.append(str(o.params['Anim'].v))
    return al, out


def read_rstb(path):
    """{crc32: size} of a ResourceSizeTable file (names section included), or {} when unreadable."""
    try:
        d = _unyaz(open(path, 'rb').read())
    except OSError:
        return {}
    if d[:4] != b'RSTB':
        return {}
    nc, nn = struct.unpack_from('<II', d, 4)
    t = {}
    for i in range(nc):
        c, s = struct.unpack_from('<II', d, 12 + i * 8)
        t[c] = s
    o = 12 + nc * 8
    for i in range(nn):
        name = d[o:o + 128].split(b'\0')[0]
        t[zlib.crc32(name) & 0xffffffff] = struct.unpack_from('<I', d, o + 128)[0]
        o += 132
    return t


def rstb_name(rel):
    """Model/X.sbfres -> Model/X.bfres (the table keys a Yaz0 file by its plain extension)."""
    dot = rel.rfind('.')
    if dot >= 0 and rel[dot + 1:dot + 2] == 's' and rel[dot + 1:] not in ('sarc',):
        return rel[:dot + 1] + rel[dot + 2:]
    return rel


def find_anim_sets(layer_dir, game_gp_sarc, log=print, game_model_dir=None, extra_model_dirs=None):
    """The look mod's extra animation sets, or None. Returns {'gp': the mod's GameROMPlayer pack bytes (as stored),
    'pack': 'Pack/TitleBG.pack' (where it sits), 'names': [extra set names], 'files': {name: .sbfres bytes},
    'rstb': {crc: size} of the mod's own table ({} when it has none), 'gp_sarc': the mod's pack (oead.Sarc)}."""
    if not anim_sets_enabled():
        return None
    _gal, game_anims = _addres_anims(game_gp_sarc)
    packs = {}
    pd = os.path.join(layer_dir, 'Pack')
    if os.path.isdir(pd):
        for f in sorted(os.listdir(pd)):
            if f.endswith('.pack'):
                try:
                    packs['Pack/' + f] = oead.Sarc(open(os.path.join(pd, f), 'rb').read())
                except (RuntimeError, ValueError, OSError):
                    pass
    gp_raw, gp_pack = None, None
    for rel, s in packs.items():
        g = s.get_file(GP_REL)
        if g is not None:
            gp_raw, gp_pack = bytes(g.data), rel
            break
    if gp_raw is None:
        if os.path.isfile(os.path.join(layer_dir, *GP_REL.split('/'))):
            log('look animation sets: a loose GameROMPlayer is not handled; the game\'s AS list stays')
        return None
    try:
        gp = oead.Sarc(_unyaz(gp_raw))
    except (RuntimeError, ValueError):
        return None
    _al, anims = _addres_anims(gp)
    extra = [a for a in anims if a not in game_anims]
    if not extra:
        # (2026-12-03, user report: as Linkle, head spins and body sinks in every NPC talk) A BNP
        # package's GameROMPlayer is a partial patch (Linkle's: only its cloth file); its AS list change sits in the
        # package's logs/aslist.aamp. Linkle's adds Linkle_Extra_Animation, where her talk clips (Nml_Talk*,
        # Nml_Wait_To_Talk) live: her Player_Animation no longer has them, so without the set every talk had no clip.
        built = _bnp_gp(layer_dir, gp_raw, gp, game_gp_sarc, game_anims, log)
        if built is None:
            return None
        gp_raw, gp, extra = built
    files = {}
    enable_clips = False  # (FOREIGNSETS: another mod's sets left out, so the look's disabled clips come back)
    for a in extra:
        rel = f'Model/{a}.sbfres'
        p = os.path.join(layer_dir, 'Model', a + '.sbfres')
        if os.path.isfile(p):
            files[a] = open(p, 'rb').read()
            continue
        for s in packs.values():
            f = s.get_file(rel)
            if f is not None:
                files[a] = bytes(f.data)
                break
    # (2026-12-08, Linkle under Zelda's Ballad in one SWMM profile) SWMM merges every mod's AS list into one
    # GameROMPlayer, so Linkle's names Zelda's Custom_Girly_Animations*; those files sit in SWMM's merged overlay, not in
    # Linkle's package. Without this the whole list was dropped and her figure kept Link's animations.
    # SAVAGEWIND_COOP_MERGEDSETS=0: off.
    if os.environ.get('SAVAGEWIND_COOP_MERGEDSETS') != '0':
        from_merged = []
        for a in extra:
            if a in files:
                continue
            for md in extra_model_dirs or ():
                p = os.path.join(md, a + '.sbfres')
                if os.path.isfile(p):
                    files[a] = open(p, 'rb').read()
                    from_merged.append(a)
                    break
        if from_merged:
            log(f'look animation sets: {", ".join(from_merged)} from SWMM\'s merged files or another look\'s')
        # (2026-12-09, FOREIGNSETS; user's split screen: stretched brown shapes on their own Linkle while sprinting)
        # Those sets are another character mod's (Zelda's Ballad & More's Custom_Girly_*): SWMM's one merged AS list
        # gave them to Linkle, and their clips pose bones her model uses otherwise. Without them she sprints cleanly
        # (local/ns_sheet.png vs nu_sheet.png). So a set the look's own files do not have is left out of its AS list,
        # and the AS files that differ from the game's go back to the game's (they are the other mod's, written for
        # those sets); the look's own sets (Linkle_Extra_Animation: her talk clips) stay.
        # SAVAGEWIND_COOP_FOREIGNSETS=0: kept, as on 2026-12-08.
        if (from_merged and os.environ.get('SAVAGEWIND_COOP_FOREIGNSETS') != '0' and
                os.environ.get('SAVAGEWIND_COOP_FOREIGNKEEPOWN') != '1'):
            # (2026-12-09 tests, local/fs*_sheet.png) with only Linkle_Extra_Animation kept her glider still opened
            # stretched while sprinting; with no extra set at all she sprints cleanly (ns_sheet.png). So such a look
            # keeps none: the game's AS list (look_gp_patch keeps its cloth / physics). SAVAGEWIND_COOP_FOREIGNKEEPOWN=1:
            # keep its own sets (the code below).
            log(f'look animation sets: {", ".join(from_merged)} are another mod\'s (SWMM merged them into this '
                f'look\'s list): no extra sets for this look, the game\'s AS list')
            return None
        if from_merged and os.environ.get('SAVAGEWIND_COOP_FOREIGNSETS') != '0':
            enable_clips = True
            al, _ = _addres_anims(gp)
            objs = al.lists['AddReses'].objects
            new = oead.aamp.ParameterObjectMap()
            i = 0
            for _k, o in list(objs.items()):
                if 'Anim' in o.params and str(o.params['Anim'].v) in from_merged:
                    continue
                new[f'AddRes_{i}'] = o
                i += 1
            al.lists['AddReses'].objects = new
            w = oead.SarcWriter.from_sarc(gp)
            reverted = []
            for f in gp.get_files():
                if not f.name.startswith('Actor/AS/'):
                    continue
                gf = game_gp_sarc.get_file(f.name)
                if gf is None:
                    del w.files[f.name]
                    reverted.append(f.name)
                elif _unyaz(gf.data) != _unyaz(f.data):
                    w.files[f.name] = bytes(gf.data)
                    reverted.append(f.name)
            w.files['Actor/ASList/Player.baslist'] = al.to_binary()
            merged = bytes(w.write()[1])
            gp = oead.Sarc(merged)
            gp_raw = bytes(oead.yaz0.compress(merged)) if bytes(gp_raw[:4]) == b'Yaz0' else merged
            for a in from_merged:
                files.pop(a, None)
            extra = [a for a in extra if a not in from_merged]
            log(f'look animation sets: {", ".join(from_merged)} are another mod\'s: left out of this look\'s AS list '
                f'({len(reverted)} AS file(s) back to the game\'s: {", ".join(n[9:-4] for n in reverted)})')
            if not extra:
                return None
    # (2026-12-08, discussion 15: Zelda's Ballad's "Replacement Animations" list the game's own female NPC set
    # UMii_Common_Body_W_Animation; the mod ships no copy) a set the game itself has is there for everyone: nothing to
    # serve. It counted as missing, so the partner's figure of her kept Link's animations.
    in_game = [a for a in extra if a not in files and game_model_dir
               and os.path.isfile(os.path.join(game_model_dir, a + '.sbfres'))]
    if in_game and os.environ.get('SAVAGEWIND_COOP_GAMESETS') != '0':
        log(f'look animation sets: {", ".join(in_game)} from the game itself')
    else:
        in_game = []
    missing = [a for a in extra if a not in files and a not in in_game]
    if missing:  # (an AddRes nobody serves keeps the game on the loading screen: leave the game's list)
        log(f'look animation sets: {", ".join(missing)} not found in the mod; the game\'s AS list stays')
        return None
    rstb = read_rstb(os.path.join(layer_dir, *RSTB_REL.split('/'))) or bnp_rstb(layer_dir)
    log(f'look animation sets: {len(extra)} extra set(s) kept ({", ".join(extra)}), the mod\'s GameROMPlayer in '
        f'{gp_pack}, {"its own size table" if rstb else "no size table in the mod: estimated sizes"}')
    return {'gp': gp_raw, 'pack': gp_pack, 'names': extra, 'files': files, 'rstb': rstb, 'gp_sarc': gp,
            'enable_clips': enable_clips}


def bnp_logs_dir(layer_dir):
    """<package>/logs for a layer <package>/01007EF00011E000/romfs (the launcher's looks-cache keeps it), or None."""
    d = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(layer_dir))), 'logs')
    return d if os.path.isdir(d) else None


def _bnp_gp(layer_dir, gp_raw, mod_gp, game_gp_sarc, game_anims, log):
    """(gp stored bytes, gp Sarc, extra set names): the game's GameROMPlayer with the mod's changed files and its BNP
    AS list AddReses, or None when the package's logs add no set."""
    logs = bnp_logs_dir(layer_dir)
    if not logs or not os.path.isfile(os.path.join(logs, 'aslist.aamp')):
        return None
    try:
        pio = oead.aamp.ParameterIO.from_binary(open(os.path.join(logs, 'aslist.aamp'), 'rb').read())
    except (RuntimeError, ValueError, OSError):
        return None
    adds = []
    for _k, idx in pio.objects.items():
        for _h, v in idx.params.items():
            path = str(v.v)
            if not path.endswith('GameROMPlayer.sbactorpack//Actor/ASList/Player.baslist'):
                continue
            lst = pio.lists[path]
            if 'AddReses' in lst.lists:
                for _n, o in lst.lists['AddReses'].objects.items():
                    if 'Anim' in o.params and str(o.params['Anim'].v) not in game_anims:
                        adds.append(o)
    if not adds:
        return None
    al, _ = _addres_anims(game_gp_sarc)
    reses = al.lists['AddReses'].objects
    n = len(reses)
    extra = []
    for o in adds:
        a = str(o.params['Anim'].v)
        if a in extra:
            continue
        reses[f'AddRes_{n}'] = o
        n += 1
        extra.append(a)
    w = oead.SarcWriter.from_sarc(game_gp_sarc)
    for mf in mod_gp.get_files():
        gf = game_gp_sarc.get_file(mf.name)
        if gf is None or _unyaz(gf.data) != _unyaz(mf.data):
            w.files[mf.name] = bytes(mf.data)
    w.files['Actor/ASList/Player.baslist'] = al.to_binary()
    merged = bytes(w.write()[1])
    # (DEEPMERGE) the package's parameter changes inside GameROMPlayer (Linkle: Player_Link.bphysics + 1 AS file)
    dm = {k[1:]: v for k, v in bnp_deepmerge(layer_dir).items() if len(k) > 2 and k[1] == GP_REL}
    if dm:
        m2, done = apply_deepmerge_sarc(merged, dm, (GP_REL,))
        if m2 is not None:
            merged = m2
            log(f'look parameter patches: {len(done)} GameROMPlayer file(s) ({", ".join(n for n, _a, _b in done)})')
    stored = bytes(oead.yaz0.compress(merged)) if bytes(gp_raw[:4]) == b'Yaz0' else merged
    log(f'look animation sets: the package\'s AS list log adds {", ".join(extra)}; the game\'s GameROMPlayer with '
        f'the mod\'s files and those sets')
    return stored, oead.Sarc(merged), extra


def bnp_deepmerge(layer_dir):
    """(2026-12-03 DEEPMERGE) A BNP package's logs/deepmerge.aamp: {(pack rel, ..., inner file): ParameterList} - the
    changes it makes to the game's parameter files (Linkle: cloth/physics of 126 armor pieces, 61 support-bone files,
    her own Player_Link.bphysics with an extra Bust_Havok cloth). {} when none. SAVAGEWIND_COOP_DEEPMERGE=0: off."""
    if os.environ.get('SAVAGEWIND_COOP_DEEPMERGE') == '0':
        return {}
    logs = bnp_logs_dir(layer_dir)
    p = os.path.join(logs, 'deepmerge.aamp') if logs else ''
    if not p or not os.path.isfile(p):
        return {}
    try:
        pio = oead.aamp.ParameterIO.from_binary(open(p, 'rb').read())
    except (RuntimeError, ValueError, OSError):
        return {}
    out = {}
    for _k, idx in pio.objects.items():
        for _h, v in idx.params.items():
            path = str(v.v)
            parts = path.split('//')
            if 'romfs/' not in parts[0] or len(parts) < 2:
                continue
            parts[0] = parts[0].split('romfs/', 1)[1]
            try:
                out[tuple(parts)] = pio.lists[path]
            except (KeyError, RuntimeError):
                pass
    return out


def deep_merge_plist(base, patch):
    """BCML's deep merge: the patch's parameters win, its lists merge into the base's (new ones added)."""
    for k, o in patch.objects.items():
        if k in base.objects:
            bo = base.objects[k]
            for pk, pv in o.params.items():
                bo.params[pk] = pv
        else:
            base.objects[k] = o
    for k, sub in patch.lists.items():
        if k in base.lists:
            deep_merge_plist(base.lists[k], sub)
        else:
            base.lists[k] = sub


def apply_deepmerge_sarc(raw, entries, prefix=()):
    """raw: a pack (Yaz0 or not). entries: {(..., inner): plist} keyed from the pack's own level (prefix = the keys
    before it). Returns (new raw or None if nothing applied, [(inner name, new size, old size)])."""
    mine = {k[len(prefix):]: v for k, v in entries.items() if k[:len(prefix)] == prefix and len(k) > len(prefix)}
    if not mine:
        return None, []
    comp = bytes(raw[:4]) == b'Yaz0'
    s = oead.Sarc(_unyaz(raw))
    w = oead.SarcWriter.from_sarc(s)
    done = []
    for key, plist in mine.items():
        f = s.get_file(key[0])
        if f is None:
            continue
        old = bytes(f.data)
        if len(key) > 1:  # (a pack inside the pack)
            sub, sub_done = apply_deepmerge_sarc(old, {key: plist}, (key[0],))
            if sub is not None:
                w.files[key[0]] = sub
                done += sub_done
            continue
        try:
            io = oead.aamp.ParameterIO.from_binary(_unyaz(old))
        except (RuntimeError, ValueError):
            continue
        deep_merge_plist(io, plist)
        new = bytes(io.to_binary())
        w.files[key[0]] = new
        done.append((key[0], len(new), len(_unyaz(old))))
    if not done:
        return None, []
    out = bytes(w.write()[1])
    return (bytes(oead.yaz0.compress(out)) if comp else out), done


def bnp_rstb(layer_dir):
    """{crc32: size} from a BNP package's logs/rstb.json ({} when none)."""
    import json
    logs = bnp_logs_dir(layer_dir)
    try:
        j = json.load(open(os.path.join(logs, 'rstb.json'), encoding='utf-8')) if logs else {}
    except (OSError, ValueError):
        return {}
    t = {}
    if isinstance(j, dict):
        for k, v in j.items():
            if isinstance(v, int) and v > 0:
                t[zlib.crc32(k.encode()) & 0xffffffff] = v
    return t


def anim_set_sizes(sets, game_gp_sarc, game_entry):
    """{table name: size the loader needs} for the files the look's sets bring or change. game_entry(name) -> the
    game's table size or None. The mod's own table wins when it has the entry; otherwise an estimate."""
    want = {}
    mod = sets['rstb']

    def need(name, estimate):
        v = mod.get(zlib.crc32(name.encode()) & 0xffffffff)
        g = game_entry(name) or 0
        want[name] = max(v or 0, estimate, g)

    gfiles = {f.name: bytes(f.data) for f in game_gp_sarc.get_files()}
    for f in sets['gp_sarc'].get_files():
        b = bytes(f.data)
        old = gfiles.get(f.name)
        if old == b:
            continue
        name = rstb_name(f.name)
        g = game_entry(name)
        est = (g + 4 * max(0, len(b) - len(old)) + 0x1000) if (g and old is not None) else len(b) * 10 + 0x1000
        need(name, est)
    g = game_entry('Actor/Pack/GameROMPlayer.bactorpack') or 0
    need('Actor/Pack/GameROMPlayer.bactorpack', g + 0x10000 if g else 0)  # (the pack itself: a little room)
    for a, raw in sets['files'].items():
        need(f'Model/{a}.bfres', len(_unyaz(raw)) * 4 + 0x10000)
    return want
