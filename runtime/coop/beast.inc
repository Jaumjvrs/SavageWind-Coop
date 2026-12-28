// Part of runtime/coop.c (included there, same translation unit): the Divine Beasts (2026-11-12).
// A beast's interior is its own area "MainFieldDungeon/Remains<Water|Fire|Wind|Electric>". Its per-object flags are
// "MainFieldDungeon_<actor>_<HashId>" (gate.inc builds them; the 5 terminals FldObj_Terminal_A_01 are shared there like
// chests), and any flag from a partner inside the same beast is taken at any distance (gate.inc whole_beast).
// The terminal count: each terminal's event (Demo044_0 Access00..04) turns its own bool on and lowers the s32
// Counter_Terminal<Beast> (5 at the start); at 0 the main control unit opens (Access_AllTerminal<Beast>, shared as a
// named flag). A terminal the other player activated only reaches us as its bool, so here the counter is put back to
// "5 - terminals on" whenever it disagrees for 2 s and no event runs (an event may be between the bool and the
// counter). The terminal events themselves are not replayed for the partner (story.inc: they would count twice).
// SAVAGEWIND_COOP_BEAST=0 turns the beast parts off (flag prefix fix stays: it is just the right name).
static bool beast_on(void) {
    static int on = -1;
    if (on < 0) on = sw_on(BEAST);
    return on;
}
static const struct { const char *name; uint32_t term[5]; } beast_tab[] = {
    {"Water", {1474232055u, 2841367266u, 969080608u, 3878009531u, 2418182701u}},
    {"Fire", {2189178038u, 830334165u, 114051416u, 2028699826u, 2019624366u}},
    {"Wind", {346006798u, 3082533551u, 646222239u, 260772032u, 2384676482u}},
    {"Electric", {2032252909u, 2536494785u, 1770834567u, 1283068278u, 1285400923u}},
};
// index into beast_tab of the beast we are inside, or -1
static int beast_here(void) {
    char area[96];
    local_area(area, sizeof area);
    if (strncmp(area, "MainFieldDungeon/Remains", 24)) return -1;
    for (int b = 0; b < 4; b++)
        if (!strcmp(area + 24, beast_tab[b].name)) return b;
    return -1;
}
static bool event_running(void) {
    uint64_t mgr = g_site.event_mgr ? LD64(g_site.event_mgr) : 0;
    return in_guest(mgr) && in_guest(LD64(mgr + 0x1d2b8));
}

// (GDTQ, 2026-12-22, on GitHub PR #168 by Jesswjj, #126) A game flag the co-op writes while the game saves waits here
// and is written once the save is done (gdtq_frame). Dropping it lost things for good: many callers write once (a tower,
// the flags given back after a reload, "carrying is forbidden" taken off again). Until then gdt_get_bool / gdt_get_s32
// answer with the waiting value, so nobody writes or counts twice. Same flag again: the newer value replaces it. Full, or
// a save longer than coop_save_busy's 15 s: written at once, as before.
#define GDTQ_MAX 256
static struct GdtQ { char name[96]; int32_t val; bool s32; } gdtq[GDTQ_MAX];
static int gdtq_n;
static bool coop_save_busy(void);  // (hostsave.inc)
static struct GdtQ *gdtq_find(const char *name, bool s32) {
    for (int i = 0; i < gdtq_n; i++)
        if (gdtq[i].s32 == s32 && !strcmp(gdtq[i].name, name)) return &gdtq[i];
    return NULL;
}
static bool gdtq_put(const char *name, bool s32, int32_t val) {  // false: write it now
    struct GdtQ *q = gdtq_find(name, s32);
    if (!coop_save_busy()) {
        if (q) *q = gdtq[--gdtq_n];  // (the direct write is the newer one)
        return false;
    }
    if (!q) {
        if (gdtq_n >= GDTQ_MAX || strlen(name) >= sizeof gdtq[0].name) return false;
        q = &gdtq[gdtq_n++];
        q->s32 = s32;
        snprintf(q->name, sizeof q->name, "%s", name);
    }
    q->val = val;
    return true;
}

// A bool flag's value by name (-1: no such flag). Same store as world_flags: mgr+0xc00, bools count +0x08, ptrs +0x10.
static int gdt_get_bool(const char *name) {
    uint64_t mgr = LD64(A_GDT_MGR), tp = in_guest(mgr) ? LD64(mgr + 0xc00) : 0;
    if (!in_guest(tp)) return -1;
    uint32_t count = LD32(tp + 0x08), crc = crc_of(name);
    uint64_t ptrs = LD64(tp + 0x10);
    for (uint32_t i = 0; i < count && i < FLAG_MAX && in_guest(ptrs); i++) {
        uint64_t f = LD64(ptrs + 8ull * i);
        if (in_guest(f) && LD32(f + 0xc) == crc) {
            const struct GdtQ *q = gdtq_n ? gdtq_find(name, false) : NULL;
            return q ? q->val : LD8(f + 0xb) & 1;
        }
    }
    return -1;
}
// The s32 flags: count +0x18, ptrs +0x20 (FUN_7101138e00 indexes the s32 list there). The value offset inside a flag
// object: GDT_S32_VALUE (found with `coop s32 <name>`, which logs the first bytes).
#define GDT_S32_VALUE 0x18  // (seen 2026-11-12: +0x18 value, +0x1c name crc32, +0x14 initial value)
static uint64_t gdt_s32_obj(const char *name) {
    uint64_t mgr = LD64(A_GDT_MGR), tp = in_guest(mgr) ? LD64(mgr + 0xc00) : 0;
    if (!in_guest(tp)) return 0;
    uint32_t count = LD32(tp + 0x18), crc = crc_of(name);
    uint64_t ptrs = LD64(tp + 0x20);
    for (uint32_t i = 0; i < count && i < 20000 && in_guest(ptrs); i++) {
        uint64_t f = LD64(ptrs + 8ull * i);
        if (in_guest(f) && LD32(f + 0x1c) == crc) return f;
    }
    return 0;
}
static bool gdt_get_s32(const char *name, int32_t *out) {
    uint64_t f = gdt_s32_obj(name);
    if (!f) return false;
    const struct GdtQ *q = gdtq_n ? gdtq_find(name, true) : NULL;
    *out = q ? q->val : (int32_t)LD32(f + GDT_S32_VALUE);
    return true;
}
// GameDataMgr setS32 internal helper (0x7000d3b46c, the s32 twin of A_GDT_SET_BOOL_EX: same arguments).
#define A_GDT_SET_S32_EX 0x7000d3b46cull
static bool gdt_set_s32(Cpu *c, const char *name, int32_t val) {
    // (the wallet and the hearts change by themselves meanwhile: a waiting value would be old, so they are written at once)
    if (strcmp(name, "CurrentRupee") && strcmp(name, "CurrentHart") && gdt_s32_obj(name) && gdtq_put(name, true, val)) return true;
    uint64_t mgr = LD64(A_GDT_MGR), s = world_safestring(name);
    if (!in_guest(mgr) || !s) return false;
    Cpu saved = *c;
    c->x[0] = mgr + 0xbb0;
    c->x[1] = (uint64_t)(uint32_t)val;
    c->x[2] = s;
    c->x[3] = 1;
    c->x[4] = 1;
    guest_call(c, A_GDT_SET_S32_EX);
    bool ok = (c->x[0] & 1) != 0;
    *c = saved;
    return ok;
}

// Every co-op frame: the waiting writes, once the game has finished saving (coop.c, before the other flag work).
static void gdtq_frame(Cpu *c) {
    if (!gdtq_n || coop_save_busy()) return;
    int n = gdtq_n, ok = 0;
    static struct GdtQ now_q[GDTQ_MAX];
    memcpy(now_q, gdtq, (size_t)n * sizeof *gdtq);
    gdtq_n = 0;
    for (int i = 0; i < n; i++)
        ok += now_q[i].s32 ? gdt_set_s32(c, now_q[i].name, now_q[i].val) : gdt_set_bool(c, now_q[i].name, now_q[i].val != 0);
    LOG("[coop] gdtq: the game's save is done: %d of %d waiting flags written (first %s)\n", ok, n, now_q[0].name);
}

// (PLATEAUKING, 2026-12-10, GitHub #82 / #107) The old man's next scenes wait for Dungeon_Clear_1 and Dungeon_Clear_4
// (the LinkTags outside the plateau shrines that place Npc_King_Parasail004 / 005). Only a blessing scene sets them, and
// only when ITS +1 makes the counter exactly 1 or 4. When the partner's shrine is the first or the fourth, our counter
// is raised above without a scene, so the flag stayed off and the quest stopped for us. Once the counter is there, set
// them too: the old man then waits outside the next plateau shrine we walk by. In order: the fourth only after his
// first scene, and neither before the quest began. SAVAGEWIND_COOP_PLATEAUKING=0: off.
static void shrine_king_flags(Cpu *c, int32_t count) {
    static int on_c = -1;
    if (count < 1 || !sw_on_c(PLATEAUKING, &on_c) || gdt_get_bool("FindDungeon_Ready") != 1) return;
    if (gdt_get_bool("Dungeon_Clear_1") == 0) {
        bool ok = gdt_set_bool(c, "Dungeon_Clear_1", true);
        LOG("[coop] shrine count: %d shrines cleared but Dungeon_Clear_1 was off (a partner's shrine): set (%s)\n", count,
            ok ? "ok" : "failed");
    }
    if (count >= 4 && gdt_get_bool("FindDungeon_1stClear") == 1 && gdt_get_bool("Dungeon_Clear_4") == 0) {
        bool ok = gdt_set_bool(c, "Dungeon_Clear_4", true);
        LOG("[coop] shrine count: %d shrines cleared but Dungeon_Clear_4 was off (a partner's shrine): set (%s)\n", count,
            ok ? "ok" : "failed");
    }
}

// (#72, 2026-12-05) The old man on the plateau decides "how many shrines are done" by the saved s32
// DungeonClearCounter (event flow Npc_King_Vagrant006: >= 1 / 2 / 3 branches), not by the Clear_DungeonNNN flags. Only
// the monk's blessing scene (Demo033_0) adds 1 to it. A shrine shared by a partner (flag set, we were not inside)
// never raised it, so he kept saying one shrine was missing and gave no paraglider. Repair: in the overworld, with no
// event running (never between a blessing's flag and its +1), raise the counter to the number of Clear_DungeonNNN
// flags that are on. Never lowers it. SAVAGEWIND_COOP_SHRINECOUNT=0: off.
static void shrine_count_frame(Cpu *c) {
    static uint64_t next_ns;
    static int on_c = -1;
    static uint32_t crcs[120];
    static int ncrc;
    if (!sw_on_c(SHRINECOUNT, &on_c) || !local_in_world()) { next_ns = 0; return; }
    char area[96];
    local_area(area, sizeof area);
    if (strcmp(area, "MainField")) { next_ns = 0; return; }  // (run immediately on stepping out of a shrine)
    if (event_running() || coop_save_busy()) return;
    uint64_t now = plat_now_ns();
    if (now < next_ns) return;
    next_ns = now + 1000000000ull;
    if (!ncrc) {
        char nm[32];
        // Only the 120 base-game shrines (Dungeon000..Dungeon119) increment DungeonClearCounter;
        // the 16 DLC Champions' Ballad shrines (Dungeon120..Dungeon135) do not.
        for (int i = 0; i < 120; i++) snprintf(nm, sizeof nm, "Clear_Dungeon%03d", i), crcs[ncrc++] = crc_of(nm);
    }
    uint64_t mgr = LD64(A_GDT_MGR), tp = in_guest(mgr) ? LD64(mgr + 0xc00) : 0;
    if (!in_guest(tp)) return;
    uint32_t count = LD32(tp + 0x08);
    uint64_t ptrs = LD64(tp + 0x10);
    int cleared = 0;
    for (uint32_t i = 0; i < count && i < FLAG_MAX && in_guest(ptrs); i++) {
        uint64_t f = LD64(ptrs + 8ull * i);
        if (!in_guest(f) || !(LD8(f + 0xb) & 1)) continue;
        uint32_t crc = LD32(f + 0xc);
        for (int k = 0; k < ncrc; k++)
            if (crcs[k] == crc) { cleared++; break; }
    }
    int32_t have = 0;
    if (!gdt_get_s32("DungeonClearCounter", &have)) return;
    if (have < cleared) {
        bool ok = gdt_set_s32(c, "DungeonClearCounter", cleared);  // (the store shows it from the next frame)
        LOG("[coop] shrine count: %d shrines cleared but the shrine counter was %d (a partner's shrine): set to %d (%s)\n",
            cleared, have, cleared, ok ? "ok" : "failed");
        have = cleared;
    }
    shrine_king_flags(c, have);
}

static struct { volatile int pending; char name[64]; int set; int32_t value; } s32_dev;  // `coop s32 <name> [value]`
static void s32_dev_frame(Cpu *c) {
    if (!s32_dev.pending) return;
    s32_dev.pending = 0;
    uint64_t f = gdt_s32_obj(s32_dev.name);
    if (!f) {
        uint64_t mgr = LD64(A_GDT_MGR), tp = in_guest(mgr) ? LD64(mgr + 0xc00) : 0;
        LOG("[coop] s32 %s: not found (crc %08x); store %llx:\n", s32_dev.name, crc_of(s32_dev.name),
            (unsigned long long)tp);
        if (in_guest(tp)) {  // where is the crc in an s32 flag object?
            uint32_t count = LD32(tp + 0x18), crc = crc_of(s32_dev.name);
            uint64_t ptrs = LD64(tp + 0x20);
            for (uint32_t i = 0; i < count && i < 20000 && in_guest(ptrs); i++) {
                uint64_t e = LD64(ptrs + 8ull * i);
                for (int o = 4; in_guest(e) && o < 0x40; o += 4)
                    if (LD32(e + o) == crc) {
                        char hex[200] = "";
                        for (int k = 0; k < 0x30; k += 4) {
                            size_t l = strlen(hex);
                            snprintf(hex + l, sizeof hex - l, " +%x=%08x", k, LD32(e + k));
                        }
                        LOG("[coop]   found: element %u at %llx, crc at +0x%x:%s\n", i, (unsigned long long)e, o, hex);
                    }
            }
        }
        if (in_guest(tp))
            for (int o = 8; o < 0x88; o += 0x10) {
                uint32_t n = LD32(tp + o);
                uint64_t p = LD64(tp + o + 8), e = in_guest(p) ? LD64(p) : 0;
                char hex[160] = "";
                for (int k = 0; in_guest(e) && k < 0x20; k += 4) {
                    size_t l = strlen(hex);
                    snprintf(hex + l, sizeof hex - l, " %08x", LD32(e + k));
                }
                LOG("[coop]   +%02x count %u ptrs %llx first %llx:%s\n", o, n, (unsigned long long)p,
                    (unsigned long long)e, hex);
            }
        return;
    }
    char hex[200] = "";
    for (int o = 0; o < 0x28; o += 4) {
        size_t n = strlen(hex);
        snprintf(hex + n, sizeof hex - n, " +%x=%08x", o, LD32(f + o));
    }
    int32_t now = -999;
    gdt_get_s32(s32_dev.name, &now);
    LOG("[coop] s32 %s at %llx:%s value %d\n", s32_dev.name, (unsigned long long)f, hex, now);
    if (s32_dev.set) {
        bool ok = gdt_set_s32(c, s32_dev.name, s32_dev.value);
        int32_t v = -999;
        gdt_get_s32(s32_dev.name, &v);
        LOG("[coop] s32 %s set %d: %s, reads %d\n", s32_dev.name, s32_dev.value, ok ? "ok" : "failed", v);
    }
}

// `coop watchai <actor hex> [seconds]` (dev, RE, 2026-11-12): the objects reachable from the actor that point back at it
// (its AI/actions, like aiobj), their first 0x100 bytes snapshotted; every frame, any 4-byte word that changes is
// logged (as hex and float), up to 400 lines. For finding where a beast's moving part keeps its state.
#define WATCH_MAX 48
static struct {
    volatile int pending;
    uint64_t actor, until_ns;
    int n, lines;
    uint64_t obj[WATCH_MAX];
    uint32_t off[WATCH_MAX];
    uint32_t snap[WATCH_MAX][128];
} watch_dev;
static void watch_collect(uint64_t o, int depth, uint32_t at) {
    for (uint32_t off = 0; off < 0x1000 && watch_dev.n < WATCH_MAX; off += 8) {
        uint64_t p = LD64(o + off);
        if (!in_guest(p) || (p & 7) || !in_guest(p + 0x200)) continue;
        uint64_t vt = LD64(p);
        if (LD64(p + 8) == watch_dev.actor && vt >= 0x7000000000ull && vt < 0x7003000000ull) {
            bool dup = false;
            for (int k = 0; k < watch_dev.n && !dup; k++) dup = watch_dev.obj[k] == p;
            if (!dup) {
                int k = watch_dev.n++;
                watch_dev.obj[k] = p, watch_dev.off[k] = depth ? at : off;
                for (int w = 0; w < 128; w++) watch_dev.snap[k][w] = LD32(p + 4u * w);
                LOG("[coop] watch obj %d: %llx (depth %d, +0x%x) vtable %llx\n", k, (unsigned long long)p, depth, off,
                    (unsigned long long)vt);
            }
        }
        if (depth < 1) watch_collect(p, depth + 1, off);
    }
}
static void watch_frame(void) {
    uint64_t now = plat_now_ns();
    if (watch_dev.pending == 1) {
        watch_dev.pending = 2;
        watch_dev.n = 0, watch_dev.lines = 0;
        if (in_guest(watch_dev.actor) && in_guest(watch_dev.actor + 0x1000)) watch_collect(watch_dev.actor, 0, 0);
        LOG("[coop] watch: %d objects\n", watch_dev.n);
    }
    if (watch_dev.pending != 2) return;
    if (now > watch_dev.until_ns || watch_dev.lines >= 400) {
        watch_dev.pending = 0;
        LOG("[coop] watch over (%d lines)\n", watch_dev.lines);
        return;
    }
    for (int k = 0; k < watch_dev.n; k++)
        for (int w = 0; w < 128; w++) {
            uint32_t v = LD32(watch_dev.obj[k] + 4u * w);
            if (v == watch_dev.snap[k][w]) continue;
            float fo, fn;
            memcpy(&fo, &watch_dev.snap[k][w], 4), memcpy(&fn, &v, 4);
            if (watch_dev.lines++ < 400)
                LOG("[coop] watch %d +0x%02x: %08x -> %08x (%g -> %g)\n", k, w * 4, watch_dev.snap[k][w], v, fo, fn);
            watch_dev.snap[k][w] = v;
        }
}

// ---- moving parts (protocol 36). Vah Ruta's trunk is turned by the Slate's beast map ("move trunk"): the rotate tag
// actor DungeonRotateTagRemainsWater's AI (actor +0x558) has at +0x190 the turning action (vtable BEAST_ROT_VT) with
// the current angle at +0x80 (radians: 0 down, -0.349 up) and its speed at +0x84 (non-zero only while it turns; found
// with `coop watchai` 2026-11-12). Writing the angle moves the trunk (the beast map shows it) and it stays.
// Owner = the last mover: a game whose own tag turns (speed != 0) sends the angle (every 0.2 s while it turns, every
// 4 s after); the other game, while its own tag is still, swings its angle toward the received one at the game's own
// top speed. SAVAGEWIND_COOP_BEASTROT=0 turns only this off.
// 2026-11-12: Vah Rudania's tilt (DungeonRotateTagRemainsFire, Slate map "tilt 90 degrees") is a sibling class of the
// same base (vtable BEAST_ROT_VT_FIRE): same angle/axis/speed fields and the same apply call from its per-frame code
// (Ghidra FUN_71006327fc), only its target sits at +0xd8 instead of +0x110 (vtables read from main's relocations).
#define BEAST_ROT_VT 0x7001be4ab8ull
#define BEAST_ROT_VT_FIRE 0x7001be4d18ull
// 2026-12-08 (issue 92): Kam Urog's floor (shrine CDungeon/Dungeon014, actor DungeonRotateTag) is a third sibling
// (vtable BEAST_ROT_VT_SPIN, ctor Ghidra FUN_7100631b40): it never stops. Its per-frame code (FUN_7100631ba4) adds
// speed(+0x84) * frame time to the angle at +0x80 (sign from the int at *(action+0xc8), a fixed setting), wraps it
// to +-pi and applies it like the others. Each game started it at its own moment, so the two floors were out of step
// (~0.23 rad in a probe) and things on them disagreed. The host owns such a "spin" part: it sends the angle twice a
// second and the guest, when more than ~2 degrees off, writes it (its own per-frame code applies it).
#define BEAST_ROT_VT_SPIN 0x7001be4988ull
static uint32_t brot_target_off(uint64_t vt) { return vt == BEAST_ROT_VT ? 0x110 : vt == BEAST_ROT_VT_FIRE ? 0xd8 : 0; }
static bool brot_kind_ok(uint64_t vt) { return brot_target_off(vt) || vt == BEAST_ROT_VT_SPIN; }
static float brot_wrap(float d) {
    while (d > 3.14159265f) d -= 6.2831853f;
    while (d < -3.14159265f) d += 6.2831853f;
    return d;
}
static float LDF(uint64_t a) { float f; memcpy(&f, (const void *)(uintptr_t)a, 4); return f; }
static void STF(uint64_t a, float f) { memcpy((void *)(uintptr_t)a, &f, 4); }
#define BEAST_ROT_MAX 8
#define BEAST_ROT_STEP 0.00698f  // rad per frame (the action's own +0x88)
static bool beast_rot_on(void) {
    static int on = -1;
    if (on < 0) on = beast_on() && sw_on(BEASTROT);
    return on;
}
static struct BeastRot {
    uint64_t actor, unit, obj, vt;
    uint32_t id, hash, tgt;           // tgt: the action's target angle field (brot_target_off)
    bool mine, moving, have_remote, seen, spin, fresh_remote;  // spin: BEAST_ROT_VT_SPIN (host-owned)
    float remote, sent, last, wrote;  // last: the angle last frame; wrote: what we wrote there last frame (follower)
    int still;                        // frames the angle has not changed
    uint64_t sent_ns;
} brot[BEAST_ROT_MAX];
static int brot_n;
static uint32_t brot_area;
static bool brot_name(const char *n) { return !strncmp(n, "DungeonRotateTag", 16); }
static void brot_add(Cpu *c, uint64_t a, const char *name, void *ctx) {
    bool fresh = ctx && *(bool *)ctx;
    if (brot_n >= BEAST_ROT_MAX) return;
    uint64_t ai = LD64(a + 0x558), obj = in_guest(ai) ? LD64(ai + 0x190) : 0;
    if (!in_guest(obj) || !brot_kind_ok(LD64(obj)) || LD64(obj + 8) != a) return;
    struct BeastRot *r = &brot[brot_n++];
    memset(r, 0, sizeof *r);
    r->actor = a, r->obj = obj, r->vt = LD64(obj), r->tgt = brot_target_off(r->vt), r->unit = LD64(a + PROC_UNIT), r->id = LD32(r->unit + UNIT_ID), r->hash = actor_hash(c, a);
    r->spin = r->vt == BEAST_ROT_VT_SPIN;
    r->last = r->wrote = LDF(obj + 0x80);
    if (fresh) LOG("[coop] beast: moving part %s (hash %u) angle %.3f%s\n", name, r->hash, r->last, r->spin ? " (always turning: the host leads it)" : "");
}
static bool brot_alive(const struct BeastRot *r) {
    return in_guest(r->unit) && LD32(r->unit + UNIT_ID) == r->id && LD64(r->unit + UNIT_ACTOR) == r->actor &&
           LD8(r->actor + PROC_STATE) != 3 && LD64(r->obj) == r->vt;
}
static void brot_send(struct BeastRot *r, float ang, uint64_t now) {
    CoopBeastRot e = {r->hash, brot_area, ang};
    coop_net_send_event(COOP_EV_BEAST_ROT, &e, sizeof e);
    r->sent = ang, r->sent_ns = now;
}
// The angle alone is the action's bookkeeping: the trunk the player sees (scenery, physics) is moved by the action's
// per-frame code (Ghidra FUN_7100631ecc) only while it runs, through FUN_7100633638(action, angle * axis, past target)
// - found 2026-11-12 after the first two-game run showed the follower's map trunk still down. The axis (+0x70..+0x78)
// is set on the action's enter (FUN_7100632c1c): column *(int *)(action+0x20) of the actor's matrix rows at
// actor+0x3d0/+0x3e0/+0x3f0. The follower's action never entered, so it is computed here the same way.
#define A_BEAST_ROT_APPLY 0x7000633638ull
static uint64_t brot_mem;  // guest scratch: the rotation vector (reset on reboot)
static bool brot_apply(Cpu *c, const struct BeastRot *r, float ang) {
    uint64_t o = r->obj, a = r->actor, kp = LD64(o + 0x20);
    if (!LD64(o + 0x90) || !in_guest(kp)) return false;  // (the game skips it too without +0x90)
    uint32_t k = LD32(kp);
    if (k > 2) return false;
    float axis[3] = {LDF(a + 0x3d0 + 4 * k), LDF(a + 0x3e0 + 4 * k), LDF(a + 0x3f0 + 4 * k)};
    if (!brot_mem) brot_mem = (uint64_t)(uintptr_t)hle_alloc(0x40);
    if (!brot_mem) return false;
    for (int i = 0; i < 3; i++) STF(o + 0x70 + 4 * i, axis[i]);
    STF(o + 0x80, ang);
    float v[3] = {ang * axis[0], ang * axis[1], ang * axis[2]};
    memcpy((void *)(uintptr_t)brot_mem, v, 12);
    Cpu saved = *c;
    c->x[0] = o; c->x[1] = brot_mem; c->x[2] = LDF(o + r->tgt) < ang;
    guest_call(c, A_BEAST_ROT_APPLY);
    *c = saved;
    return true;
}
static void beast_rot_frame(Cpu *c, uint64_t now) {
    static uint64_t scan_ns;
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    if (!beast_rot_on() || (strncmp(area, "MainFieldDungeon/Remains", 24) && strncmp(area, "CDungeon/", 9)) ||
        !local_in_world()) {
        brot_n = 0, brot_area = 0;
        return;
    }
    if (here != brot_area || now > scan_ns) {  // (re-found every 5 s: cheap, and the actors may be reloaded)
        bool fresh = here != brot_area;
        struct BeastRot keep[BEAST_ROT_MAX];
        int kn = fresh ? 0 : brot_n;
        memcpy(keep, brot, sizeof keep);
        brot_n = 0, brot_area = here, scan_ns = now + 5000000000ull;
        walk_actors(c, brot_name, brot_add, &fresh);
        for (int i = 0; i < brot_n; i++)  // (keep what we knew about each part)
            for (int k = 0; k < kn; k++)
                if (keep[k].hash == brot[i].hash) {
                    struct BeastRot n = brot[i];
                    brot[i] = keep[k];
                    brot[i].actor = n.actor, brot[i].obj = n.obj, brot[i].unit = n.unit, brot[i].id = n.id;
                    brot[i].vt = n.vt, brot[i].tgt = n.tgt, brot[i].spin = n.spin;
                }
    }
    // (2026-11-12 first two-game run: the speed at +0x84 is not 0 at rest in a fresh game (0.00698 until the first
    // use), so "turning" is told from the angle itself: it changed, and not to the value we wrote.)
    for (int i = 0; i < brot_n; i++) {
        struct BeastRot *r = &brot[i];
        if (!brot_alive(r)) continue;
        float ang = LDF(r->obj + 0x80);
        if (!isfinite(ang)) continue;
        if (r->spin) {
            if (coop_net_is_host()) {
                if (now - r->sent_ns > 500000000ull) brot_send(r, ang, now);
            } else if (r->fresh_remote) {
                r->fresh_remote = false;
                float d = brot_wrap(r->remote - ang);
                if (fabsf(d) > 0.035f) {
                    if (r->still++ < 5) LOG("[coop] beast: turning part %u %.3f off the host's (%.3f): set\n", r->hash, d, r->remote);
                    STF(r->obj + 0x80, r->remote);
                }
            }
            continue;
        }
        bool ours = isfinite(r->wrote) && fabsf(ang - r->wrote) <= 1e-6f;
        bool changed = fabsf(ang - r->last) > 1e-6f && !ours;
        r->last = ang, r->wrote = NAN;
        if (changed) {  // our player turns it
            if (!r->moving) LOG("[coop] beast: part %u turning here (from %.3f): we lead it\n", r->hash, ang);
            r->mine = true, r->moving = true, r->have_remote = false, r->still = 0;
            if (now - r->sent_ns > 200000000ull) brot_send(r, ang, now);
            continue;
        }
        if (r->moving && ++r->still < 20) continue;  // (a turn may pause for a few frames)
        if (r->moving) {
            r->moving = false;
            brot_send(r, ang, now);
            LOG("[coop] beast: part %u stopped at %.3f: sent\n", r->hash, ang);
        } else if (r->mine && now - r->sent_ns > 4000000000ull) {
            brot_send(r, ang, now);
        }
        if (!r->have_remote || r->mine) continue;
        float d = r->remote - ang;
        if (fabsf(d) < 1e-5f) continue;
        float step = LDF(r->obj + 0x88);  // (the part's own top speed: Ruta 0.00698; Rudania turned ~0.004/frame)
        if (!(step > 1e-4f && step < 0.05f)) step = BEAST_ROT_STEP;
        float to = fabsf(d) <= step ? r->remote : ang + (d > 0 ? step : -step);
        if (!brot_apply(c, r, to)) STF(r->obj + 0x80, to);
        r->last = r->wrote = to;
        if (to == r->remote) LOG("[coop] beast: part %u now at the other player's angle %.3f\n", r->hash, to);
    }
}
static void beast_rot_ev(const uint8_t *data, int len) {
    if (len != (int)sizeof(CoopBeastRot) || !beast_rot_on()) return;
    CoopBeastRot e;
    memcpy(&e, data, sizeof e);
    if (!coop_beast_rot_ok(&e) || e.area != brot_area) return;
    for (int i = 0; i < brot_n; i++) {
        struct BeastRot *r = &brot[i];
        if (r->hash != e.hash) continue;
        if (r->spin) {
            r->have_remote = r->fresh_remote = true, r->remote = e.angle;
            continue;
        }
        if (r->moving) continue;  // (our own player turning it right now wins)
        if (!r->have_remote || fabsf(r->remote - e.angle) > 1e-4f)
            LOG("[coop] beast: the other player turned part %u to %.3f\n", r->hash, e.angle);
        r->mine = false, r->have_remote = true, r->remote = e.angle;
    }
}

// (BEASTCATCHUP, GitHub #124, 2026-12-14: split screen, Player 2 never saw Waterblight Ganon.) The terminals and
// Access_AllTerminal<Beast> reach a partner only when they change; a player who joins later (split screen's Player 2
// with an older save copy, or after a drop) came into the beast with none of them, so their own control unit flow
// (Demo044_0 ClearRemains<Beast>, played for them by the story share) found Counter_Terminal<Beast> > 0: no
// Appear_PGanon<Beast>, no boss in their world; the boss's intro copy (Demo162_0) then played around nothing and left
// a black screen. Now, while both players are in the same beast, each sends the progress it has (terminals on, all
// terminals on): on arriving together and again twice 10 s apart. The receiver takes it as any flag from the same beast
// (gate.inc whole_beast) and beast_frame below fixes its counter. SAVAGEWIND_COOP_BEASTCATCHUP=0: off.
//
// (BEASTASLEEP, GitHub #179, CarlosEvCode 2026-12-25: both died, and after the reload the guest did not see the boss) Appear_PGanon<Beast>
// is saved, Appear_PGanonAgain ("awake now", the map's Create signal of the boss) is not. After a reload the host's boss sleeps until
// somebody walks to the middle (Demo044_0 PGanonAppearAgain turns Again on). The guest's save can be older than the fight: the catch-up
// below then played it the FIRST intro around a sleeping boss, which used Again up, so the wake-up scene did nothing there. Now a
// partner whose boss sleeps says so (hashid of its Appear event; older versions ignore it) and we only take the saved flag: both
// games are then in the same state and the wake-up scene brings the boss in both. SAVAGEWIND_COOP_BEASTASLEEP=0: off.
#define BEAST_ASLEEP 1u
static void beast_catchup_frame(void) {
    static int on_c = -1;
    static uint32_t sent_area, prev_peers, ann_area, ann_peers;
    static uint64_t next_ns;
    static int rounds;
    if (!sw_on_c(BEASTCATCHUP, &on_c) || !beast_on() || !coop_net_on()) return;
    int b = beast_here();
    if (b < 0 || !local_in_world()) { sent_area = 0, prev_peers = 0, ann_area = 0, ann_peers = 0, rounds = 0; return; }
    char area[96];
    uint32_t here = local_area(area, sizeof area);
    uint64_t now = plat_now_ns();
    // (#114) While inside a Divine Beast, announce its map marker and travel point to any connected partner
    // (on entering and whenever a new player joins), even when Shared progression / Shared cutscenes are off.
    uint32_t live = coop_net_players(3.0);
    if (live && (ann_area != here || (live & ~ann_peers))) {
        ann_area = here, ann_peers = live;
        EvWorld aw;
        const char *prefixes[2] = {"Location_Remains", "Enter_Remains"};
        for (int k = 0; k < 2; k++) {
            memset(&aw, 0, sizeof aw);
            memcpy(aw.pos, (const void *)(uintptr_t)(player_info_ptr() + 0x88), 12);
            aw.area = here;
            snprintf(aw.flag, sizeof aw.flag, "%s%s", prefixes[k], beast_tab[b].name);
            coop_net_send_event(EV_WORLD, &aw, sizeof aw);
        }
        LOG("[coop] beast: announced %s map marker and travel point to connected players (mask %02x)\n",
            beast_tab[b].name, live);
    }
    // (#124) Track ALL remote players in the same Divine Beast (not just primary partner: fixes 3-4P & split-screen)
    uint32_t peers_here = 0;
    int me = coop_net_my_id();
    for (int pid = 0; pid < COOP_MAX_PLAYERS; pid++) {
        if (pid == me || !(live >> pid & 1)) continue;
        CoopState rs;
        double age = 99;
        coop_net_view(pid);
        bool ok = coop_net_get_remote(&rs, &age) && age < 2.0 && (rs.flags & COOP_FLAG_IN_WORLD) && rs.area == here;
        coop_net_view(-1);
        if (ok) peers_here |= 1u << pid;
    }
    if (!peers_here) { sent_area = 0, prev_peers = 0, rounds = 0; return; }
    if (sent_area != here || (peers_here & ~prev_peers)) rounds = 0;
    prev_peers = peers_here;
    if (sent_area == here && (rounds >= 3 || now < next_ns)) return;
    sent_area = here, next_ns = now + 10000000000ull, rounds++;
    EvWorld w;
    int sent = 0;
    for (int t = 0; t <= 8; t++) {
        memset(&w, 0, sizeof w);
        memcpy(w.pos, (const void *)(uintptr_t)(player_info_ptr() + 0x88), 12);
        w.area = here;
        if (t < 5) {
            w.hashid = beast_tab[b].term[t];
            snprintf(w.flag, sizeof w.flag, "MainFieldDungeon_FldObj_Terminal_A_01_%u", w.hashid);
        } else if (t == 5) {
            snprintf(w.flag, sizeof w.flag, "Access_AllTerminal%s", beast_tab[b].name);
        } else if (t == 6) {
            snprintf(w.flag, sizeof w.flag, "IsGet_App_%sRelic", beast_tab[b].name);
        } else if (t == 8) {
            // (Salon) The Blight is beaten here but the main unit isn't used yet: a partner who was loading, dead or not
            // connected at its death still had it alive - they fought it alone, unseen by us, and our own last scene
            // waited for them.
            snprintf(w.flag, sizeof w.flag, "Die_PGanon%s", beast_tab[b].name);
        } else {  // (the fight is on here: the partner starts its own, beast_appear_from_partner)
            char die[48];
            snprintf(die, sizeof die, "Die_PGanon%s", beast_tab[b].name);
            if (gdt_get_bool(die) == 1) continue;
            snprintf(w.flag, sizeof w.flag, "Appear_PGanon%s", beast_tab[b].name);
            if (gdt_get_bool("Appear_PGanonAgain") == 0) w.hashid = BEAST_ASLEEP;
        }
        if (gdt_get_bool(w.flag) != 1) continue;
        if (coop_net_send_event(EV_WORLD, &w, sizeof w)) sent++;
    }
    LOG("[coop] beast: catch-up %d/3 for partners (%02x) in the same beast (%s): %d progress flags sent\n", rounds,
        peers_here, beast_tab[b].name, sent);
}

// A player who comes into the beast while the partner's boss fight is on (rejoined mid-fight) has no boss in their
// world: Appear_PGanon<Beast> is each game's own and set by its own control unit flow, and set raw it gives no boss body
// (2026-11-12 probes). So the partner's Appear_PGanon<Beast> (sent by the catch-up above or live) starts that flow here,
// Demo044_0 ClearRemains<Beast>, once our counter is 0 and no event runs: it plays the boss's intro and puts the boss in
// our world; the enemy sync then has it follow the partner's. Not sent back (story.inc: beast_join_quiet).
static struct { int b; bool pending; uint64_t since, quiet_until, retry_ns; bool again; } beast_join = {-1, false, 0, 0, 0, false};
static bool beast_join_quiet(void) { return beast_join.quiet_until && plat_now_ns() < beast_join.quiet_until; }
static bool beast_asleep_on(void) {
    static int on = -1;
    return sw_on_c(BEASTASLEEP, &on);
}
// The boss's AI only shows it and starts the fight once its intro film counts as seen (IsPlayed_DemoFlagName, saved): a guest whose
// save is older than the fight has a woken boss that stays invisible and still (seen in a two-game test 2026-12-25).
static void beast_intro_seen(Cpu *c, int b) {
    static const struct { const char *beast, *flag; } t[4] = {{"Water", "IsPlayed_Demo162_0"}, {"Wind", "IsPlayed_Demo155_0"},
                                                              {"Fire", "IsPlayed_Demo160_0"}, {"Electric", "IsPlayed_Demo158_0"}};
    for (int i = 0; i < 4; i++)
        if (!strcmp(t[i].beast, beast_tab[b].name) && gdt_get_bool(t[i].flag) == 0) {
            bool ok = gdt_set_bool(c, t[i].flag, true);
            LOG("[coop] beast: the boss's intro counts as seen here (%s): %d\n", t[i].flag, ok);
        }
}
// A sleeping boss (Appear on, Again off for 2 s: the first intro turns both on together) whose intro was never seen here: also saves
// that got into this state before the fix.
static void beast_asleep_frame(Cpu *c) {
    static uint64_t since;
    int b = beast_here();
    char f[48], die[48];
    if (b < 0 || !local_in_world() || !coop_net_on() || !beast_asleep_on()) { since = 0; return; }
    snprintf(f, sizeof f, "Appear_PGanon%s", beast_tab[b].name);
    snprintf(die, sizeof die, "Die_PGanon%s", beast_tab[b].name);
    if (gdt_get_bool(f) != 1 || gdt_get_bool("Appear_PGanonAgain") != 0 || gdt_get_bool(die) == 1) { since = 0; return; }
    if (!since) since = plat_now_ns();
    if (plat_now_ns() - since > 2000000000ull) beast_intro_seen(c, b);
}
// The wake-up scene is about to start here because the partner's did: it needs the saved flag.
static void beast_again_ready(Cpu *c, const char *flow, const char *entry) {
    int b = beast_here();
    char f[48], die[48];
    if (b < 0 || strcmp(flow, "Demo044_0") || strcmp(entry, "PGanonAppearAgain") || !beast_asleep_on()) return;
    snprintf(f, sizeof f, "Appear_PGanon%s", beast_tab[b].name);
    snprintf(die, sizeof die, "Die_PGanon%s", beast_tab[b].name);
    if (gdt_get_bool(die) == 1) return;
    beast_intro_seen(c, b);
    if (gdt_get_bool(f) != 0) return;
    beast_join.pending = false;
    bool ok = gdt_set_bool(c, f, true);
    LOG("[coop] beast: the partner's boss wakes up: %s set here first: %d\n", f, ok);
}
static bool beast_appear_from_partner(Cpu *c, const char *flag, uint32_t area, uint32_t hashid) {
    if (strncmp(flag, "Appear_PGanon", 13)) return false;
    int b = beast_here();
    char here_name[96], f[48];
    if (b < 0 || area != local_area(here_name, sizeof here_name) || strcmp(flag + 13, beast_tab[b].name)) {
        LOG("[coop] beast: the partner's %s: not in that beast here\n", flag);
        return true;
    }
    snprintf(f, sizeof f, "Die_PGanon%s", beast_tab[b].name);
    // (BEASTBACK, Salon 2026-12-27, two-game test) We were in this fight, left the beast and came back: Appear_ is saved,
    // Again went off with the load, so our boss slept in the middle while the partner fought it: our own wake-up scene.
    static int back = -1;
    bool again = gdt_get_bool(flag) == 1 && gdt_get_bool(f) == 0 && hashid != BEAST_ASLEEP &&
                 gdt_get_bool("Appear_PGanonAgain") == 0 && sw_on_c(BEASTBACK, &back);
    if (!again && (gdt_get_bool(flag) == 1 || gdt_get_bool(f) == 1)) return true;  // (our fight runs or is over)
    if (hashid == BEAST_ASLEEP && beast_asleep_on()) {
        if (!local_in_world()) return true;  // (sent again 10 s later)
        beast_join.pending = false;
        bool ok = gdt_set_bool(c, flag, true);
        LOG("[coop] beast: the partner's boss sleeps after a reload: %s set here, no first intro: %d\n", flag, ok);
        return true;
    }
    if (!beast_join.pending) LOG("[coop] beast: the partner's boss fight is on (%s): our own start waits for a calm moment\n", flag);
    if (!beast_join.pending) beast_join.since = plat_now_ns(), beast_join.retry_ns = 0;
    beast_join.b = b, beast_join.pending = true, beast_join.again = again;
    return true;
}
static void beast_join_frame(Cpu *c) {
    if (!beast_join.pending) return;
    uint64_t now = plat_now_ns();
    if (now < beast_join.retry_ns) return;
    int b = beast_here();
    char f[48], cnt[48];
    if (b != beast_join.b || now - beast_join.since > 60000000000ull) {
        LOG("[coop] beast: our own boss start dropped (%s)\n", b != beast_join.b ? "left the beast" : "no calm moment in 60 s");
        beast_join.pending = false;
        return;
    }
    snprintf(f, sizeof f, "Appear_PGanon%s", beast_tab[b].name);
    if (gdt_get_bool(beast_join.again ? "Appear_PGanonAgain" : f) == 1) { beast_join.pending = false; return; }  // (started here meanwhile)
    snprintf(cnt, sizeof cnt, "Counter_Terminal%s", beast_tab[b].name);
    int32_t n = 5;
    if (!local_in_world() || local_paused() || spawn_hold() || event_running() || !gdt_get_s32(cnt, &n) || n > 0)
        return;  // (the catch-up fixes the terminal counter and waits for a calm, unpaused frame)
    char entry[48];
    snprintf(entry, sizeof entry, "ClearRemains%s", beast_tab[b].name);
    if (beast_join.again) snprintf(entry, sizeof entry, "PGanonAppearAgain"), beast_intro_seen(c, b);
    beast_join.quiet_until = now + 90000000000ull;
    bool ok = event_start(c, LD64(player_info_ptr() + 0x60), "Demo044_0", entry);
    if (ok) {
        beast_join.pending = false;
    } else {
        beast_join.quiet_until = 0;
        beast_join.retry_ns = now + 500000000ull;  // (#124: retry instead of dropping the boss permanently)
    }
    LOG("[coop] beast: the partner's boss fight is on: our own start Demo044_0 / %s: %s\n", entry,
        ok ? "started" : "refused (will retry)");
}

static void beast_frame(Cpu *c) {
    s32_dev_frame(c);
    beast_catchup_frame();
    beast_join_frame(c);
    shrine_count_frame(c);
    watch_frame();
    beast_rot_frame(c, plat_now_ns());
    static uint64_t next_ns, wrong_since;
    uint64_t now = plat_now_ns();
    if (now < next_ns) return;
    next_ns = now + (beast_join.pending ? 250000000ull : 500000000ull);
    int b = beast_here();
    if (b < 0 || !beast_on() || !local_in_world() || event_running() || coop_save_busy()) { wrong_since = 0; return; }
    int on = 0;
    char flag[96];
    for (int t = 0; t < 5; t++) {
        snprintf(flag, sizeof flag, "MainFieldDungeon_FldObj_Terminal_A_01_%u", beast_tab[b].term[t]);
        if (gdt_get_bool(flag) == 1) on++;
    }
    char counter[48];
    snprintf(counter, sizeof counter, "Counter_Terminal%s", beast_tab[b].name);
    int32_t cur;
    if (!gdt_get_s32(counter, &cur)) return;
    int32_t want = 5 - on;
    if (cur == want) { wrong_since = 0; return; }
    if (!wrong_since) { wrong_since = now; return; }
    uint64_t settle = beast_join.pending ? 250000000ull : 2000000000ull;
    if (now - wrong_since < settle) return;
    wrong_since = 0;
    bool ok = gdt_set_s32(c, counter, want);
    LOG("[coop] beast: %d of 5 terminals on (some by the other player): %s %d -> %d%s\n", on, counter, cur, want,
        ok ? "" : " - FAILED");
}
