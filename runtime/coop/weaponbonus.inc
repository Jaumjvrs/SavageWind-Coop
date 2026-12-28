// Part of runtime/coop.c (included there, same translation unit).
// (WEAPONBONUS, 2026-12-24, GitHub #176: "the shared weapon doesn't have the bonus") The bonus of a weapon, bow or shield
// (attack up, durability up, critical hit, long throw...) goes along when it is shared: Shared inventory (sharedinv.inc),
// chests and rewards (gate.inc), drops (drops.inc). SAVAGEWIND_COOP_WEAPONBONUS=0: off (the copy is a plain one, as before).
//
// Game facts (Ghidra): a pouch entry keeps the bonus at +0x88 (kind, one bit each: 0 attack, 1 durability, 2 critical,
// 3 long throw, 4 spread shot, 5 zoom, 6 quick shot, 7 shield surf, 8 guard; bit 31 the yellow, stronger one) and +0x80
// (its amount). The game's add function A_POUCH_ADD calls A_POUCH_ADD_EX(mgr, name, count, NULL, NULL); its last argument
// is a {kind, amount} pair, and a durability bonus is added to the weapon's durability there.
//
// On the wire: no layout change. The pair travels in the unused bytes behind the name's NUL (wb_pack), which every older
// version ignores: it gives the plain weapon, as it always did. A magic byte and a checksum tell it from leftovers.
//
// (WEAPONLIFE, 2026-12-25, #176: "46/47 here, 36/47 there") A pouch weapon's +0x20 is its durability in hundredths, but a
// durability bonus counts in whole points and the add function sums the two as they are: 35 + 12 became 35.12. The durability
// of every shared weapon, plain ones too, now follows in a second block behind the bonuses (0.7.6 does not look there) and is
// written into the new entry; without that block (an older sender) the entry gets base + bonus. Only when it is shared: each
// copy then wears on its own. SAVAGEWIND_COOP_WEAPONLIFE=0: off.
#define A_POUCH_ADD_EX 0x7000d94e88ull
#define POUCH_BONUS_VALUE 0x80
#define POUCH_BONUS_KIND 0x88
#define ACTOR_BONUS_KIND 0xf98   // a weapon actor (lying in the world): the same pair (live scan of drops, 2026-12-24)
#define ACTOR_BONUS_VALUE 0xf9c
#define WB_KINDS 0x1ffu
#define WB_MAX 4        // bonuses in one message
#define WB_SNAP_MAX 96  // (20 weapons, 14 bows, 20 shields at most)

#define WB_LIFE_MAX 0xfffffe  // (three bytes on the wire; 0xffffff: not known)

struct WBonus { uint32_t kind; int32_t value; int32_t life; };  // life: durability x 100, 0 = not known; kind 0: a plain one
struct WbSnap { int n; struct { char name[48]; struct WBonus b; } e[WB_SNAP_MAX]; };  // every weapon in our pouch
static struct WbSnap wb_gate;  // belongs to pouch_prev (gate.inc)
static struct WbSnap wb_sinv;  // belongs to sinv.prev (sharedinv.inc)

static bool wb_on(void) {
    static int on = -1;
    return sw_on_c(WEAPONBONUS, &on);
}
static bool wb_life_on(void) {
    static int on = -1;
    return sw_on_c(WEAPONLIFE, &on);
}
static bool wb_weapon(const char *name) { return !strncmp(name, "Weapon_", 7); }
static bool wb_ok(const struct WBonus *b) {
    return (b->kind & WB_KINDS) && !(b->kind & ~(WB_KINDS | 0x80000000u)) && b->value >= 0 && b->value <= 1000000;
}
static bool wb_same(const struct WBonus *a, const struct WBonus *b) { return a->kind == b->kind && a->value == b->value; }

// A name alone, everything behind it 0.
static void wb_name_set(char *dst, size_t cap, const char *name) {
    size_t len = strnlen(name, cap - 1);
    memmove(dst, name, len);
    memset(dst + len, 0, cap - len);
}
static uint8_t wb_sum(const uint8_t *p, size_t n) {
    uint8_t s = 0x5a;
    while (n--) s = (uint8_t)(s * 31 + *p++);
    return s;
}
// Put n weapons behind the name in dst (as many as fit): the bonuses, then the durabilities (the ones with a bonus first,
// then plain ones). Returns how many bonuses.
static int wb_pack(char *dst, size_t cap, const struct WBonus *all, int count) {
    struct WBonus b[2 * WB_MAX];
    int n = 0, m = 0;
    for (int i = 0; i < count && m < 2 * WB_MAX; i++) if (all[i].kind) b[m++] = all[i];
    n = m;
    for (int i = 0; i < count && m < 2 * WB_MAX; i++) if (!all[i].kind) b[m++] = all[i];
    size_t at = strnlen(dst, cap) + 1;
    if (at >= cap) return 0;
    memset(dst + at, 0, cap - at);
    int had = n;
    if (n > WB_MAX) n = WB_MAX;
    while (n > 0 && at + 2 + 6 * (size_t)n > cap) n--;
    uint8_t *p = (uint8_t *)dst + at;
    if (n < had) m = n;  // (bonuses left out: no plain ones either, the order would be lost)
    if (n > 0) p[0] = (uint8_t)(0xb0 | n);
    for (int i = 0; i < n; i++) {
        uint16_t k = (uint16_t)((b[i].kind & WB_KINDS) | (b[i].kind >> 31 << 15));
        memcpy(p + 1 + 6 * i, &k, 2);
        memcpy(p + 3 + 6 * i, &b[i].value, 4);
    }
    if (n > 0) p[1 + 6 * n] = wb_sum(p, 1 + 6 * (size_t)n), at += 2 + 6 * (size_t)n;
    if (m > WB_MAX) m = WB_MAX;
    while (m > 0 && at + 2 + 3 * (size_t)m > cap) m--;
    bool known = false;
    for (int i = 0; i < m; i++) known |= b[i].life > 0;
    if (!known) return n;
    p = (uint8_t *)dst + at;
    p[0] = (uint8_t)(0xd0 | m);
    for (int i = 0; i < m; i++) {
        uint32_t l = b[i].life > 0 && b[i].life <= WB_LIFE_MAX ? (uint32_t)b[i].life : 0xffffffu;
        p[1 + 3 * i] = (uint8_t)l, p[2 + 3 * i] = (uint8_t)(l >> 8), p[3 + 3 * i] = (uint8_t)(l >> 16);
    }
    p[1 + 3 * m] = wb_sum(p, 1 + 3 * (size_t)m);
    return n;
}
static int wb_unpack(const char *src, size_t cap, struct WBonus out[WB_MAX]) {
    size_t at = strnlen(src, cap) + 1;
    if (!wb_on() || at >= cap || !wb_weapon(src)) return 0;
    const uint8_t *p = (const uint8_t *)src + at;
    int n = p[0] & 0xf;
    if ((p[0] & 0xf0) == 0xd0) n = 0;  // (plain weapons only)
    else if ((p[0] & 0xf0) != 0xb0 || n < 1 || n > WB_MAX || at + 2 + 6 * (size_t)n > cap) return 0;
    else if (p[1 + 6 * n] != wb_sum(p, 1 + 6 * (size_t)n)) return 0;
    for (int i = 0; i < n; i++) {
        uint16_t k;
        memcpy(&k, p + 1 + 6 * i, 2);
        memcpy(&out[i].value, p + 3 + 6 * i, 4);
        out[i].kind = (k & 0x7fffu) | ((uint32_t)(k >> 15) << 31);
        out[i].life = 0;
        if (!wb_ok(&out[i])) return 0;
    }
    if (n) at += 2 + 6 * (size_t)n;
    p = (const uint8_t *)src + at;
    if (!wb_life_on() || at + 2 > cap || (p[0] & 0xf0) != 0xd0) return n;
    int m = p[0] & 0xf;
    if (m < 1 || m > WB_MAX || at + 2 + 3 * (size_t)m > cap || p[1 + 3 * m] != wb_sum(p, 1 + 3 * (size_t)m)) return n;
    for (int i = 0; i < m; i++) {
        if (i >= n) out[i].kind = 0, out[i].value = 0;
        int32_t l = p[1 + 3 * i] | p[2 + 3 * i] << 8 | p[3 + 3 * i] << 16;
        out[i].life = l > 0 && l <= WB_LIFE_MAX ? l : 0;
    }
    return m > n ? m : n;
}

// A pouch entry's bonus and durability (the Master Sword's recharges by itself: not shared).
static struct WBonus wb_item_get(uint64_t item, const char *name) {
    struct WBonus b = {LD32(item + POUCH_BONUS_KIND), (int32_t)LD32(item + POUCH_BONUS_VALUE), 0};
    if (!wb_ok(&b)) b = (struct WBonus){0, 0, 0};
    int32_t life = (int32_t)LD32(item + 0x20);
    if (wb_life_on() && life > 0 && life <= WB_LIFE_MAX && strcmp(name, "Weapon_Sword_070")) b.life = life;
    return b;
}
static void wb_snap_read(struct WbSnap *s) {
    s->n = 0;
    uint64_t mgr = wb_on() ? LD64(A_POUCH_MGR) : 0;
    if (!in_guest(mgr)) return;
    uint64_t head = mgr + 0x68, node = LD64(head + 8);
    for (int step = 0; step < 1000 && in_guest(node) && node != head && s->n < WB_SNAP_MAX; step++, node = LD64(node + 8)) {
        uint64_t item = node - 8, np = LD64(item + 0x30);
        if (!in_guest(np) || !wb_weapon((const char *)(uintptr_t)np)) continue;
        struct WBonus b = wb_item_get(item, (const char *)(uintptr_t)np);
        snprintf(s->e[s->n].name, sizeof s->e[0].name, "%s", (const char *)(uintptr_t)np);
        s->e[s->n++].b = b;
    }
}
// The `name` weapons that are in a and not in b, with a bonus first (copies are paired one to one: first the ones with the same
// durability, then any with the same bonus, as a weapon wears between two looks; plain ones only when their durability is known).
static int wb_diff(const struct WbSnap *a, const struct WbSnap *b, const char *name, struct WBonus out[WB_MAX]) {
    bool used[WB_SNAP_MAX] = {false}, paired[WB_SNAP_MAX] = {false};
    int n = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < a->n; i++) {
            if (paired[i] || strcmp(a->e[i].name, name)) continue;
            int j = 0;
            while (j < b->n && (used[j] || strcmp(b->e[j].name, name) || !wb_same(&a->e[i].b, &b->e[j].b) ||
                                (!pass && a->e[i].b.life != b->e[j].b.life))) j++;
            if (j < b->n) used[j] = paired[i] = true;
        }
    for (int plain = 0; plain < 2; plain++)
        for (int i = 0; i < a->n && n < WB_MAX; i++)
            if (!paired[i] && !strcmp(a->e[i].name, name) && (a->e[i].b.kind ? 0 : 1) == plain && (!plain || a->e[i].b.life))
                out[n++] = a->e[i].b;
    return n;
}
// Our pouch's `name` weapons as they are now into both "before" snapshots (a received change is not ours to send).
static void wb_sync(const char *name) {
    if (!wb_on() || !wb_weapon(name)) return;
    static struct WbSnap cur;
    wb_snap_read(&cur);
    struct WbSnap *both[2] = {&wb_gate, &wb_sinv};
    for (int k = 0; k < 2; k++) {
        struct WbSnap *s = both[k];
        int n = 0;
        for (int i = 0; i < s->n; i++)
            if (strcmp(s->e[i].name, name)) s->e[n++] = s->e[i];
        for (int i = 0; i < cur.n && n < WB_SNAP_MAX; i++)
            if (!strcmp(cur.e[i].name, name)) s->e[n++] = cur.e[i];
        s->n = n;
    }
}
// What `name` gained since `before` goes behind the name in dst. add: next to the ones already there.
static void wb_note_gain(char *dst, size_t cap, const struct WbSnap *now, const struct WbSnap *before, bool add) {
    if (!wb_on() || !wb_weapon(dst)) return;
    struct WBonus all[2 * WB_MAX];
    int n = add ? wb_unpack(dst, cap, all) : 0;
    int got = wb_diff(now, before, dst, all + n);
    if (got) wb_pack(dst, cap, all, n + got);
}
static void wb_append(char *dst, size_t cap, const char *src, size_t src_cap) {  // src's bonuses next to dst's
    struct WBonus all[2 * WB_MAX];
    int n = wb_unpack(dst, cap, all), more = wb_unpack(src, src_cap, all + n);
    if (more) wb_pack(dst, cap, all, n + more);
}

// The bonus of a weapon lying in the world.
static bool wb_actor_get(uint64_t a, const char *name, struct WBonus *b) {
    if (!wb_on() || !wb_weapon(name) || !in_guest(a)) return false;
    *b = (struct WBonus){LD32(a + ACTOR_BONUS_KIND), (int32_t)LD32(a + ACTOR_BONUS_VALUE), 0};  // (its durability: CoopDrop.life)
    return wb_ok(b);
}
static void wb_actor_set(uint64_t a, const struct WBonus *b) {
    struct WBonus now = {LD32(a + ACTOR_BONUS_KIND), (int32_t)LD32(a + ACTOR_BONUS_VALUE), 0};
    if ((now.kind || now.value) && !wb_ok(&now)) return;  // (not what we expect there: left alone)
    ST32(a + ACTOR_BONUS_KIND, b->kind), ST32(a + ACTOR_BONUS_VALUE, (uint32_t)b->value);
}

static void wb_life_fix(Cpu *c, const char *name, const struct WBonus *b);  // (sharedinv.inc) the new entry's durability

// `count` of `name` into our pouch, the first n as described (game thread).
static uint64_t wb_mem;
static void wb_pouch_add(Cpu *c, const char *name, int32_t count, const struct WBonus *b, int n) {
    uint64_t s = world_safestring(name), mgr = LD64(A_POUCH_MGR);
    if (!s || count <= 0) return;
    for (int i = 0; i < n && count > 0 && in_guest(mgr) && boot_mem(&wb_mem, 16); i++, count--) {
        ST32(wb_mem, b[i].kind), ST32(wb_mem + 4, (uint32_t)b[i].value);
        Cpu saved = *c;
        c->x[0] = mgr, c->x[1] = s, c->x[2] = 1, c->x[3] = 0, c->x[4] = b[i].kind ? wb_mem : 0;
        guest_call(c, A_POUCH_ADD_EX);
        *c = saved;
        LOG("[coop] bonus: %s with bonus %08x amount %d\n", name, b[i].kind, (int)b[i].value);
        wb_life_fix(c, name, &b[i]);
        s = world_safestring(name);
    }
    if (count <= 0) return;
    Cpu saved = *c;
    c->x[0] = s, c->x[1] = (uint64_t)(uint32_t)count;
    guest_call(c, A_POUCH_ADD);
    *c = saved;
}

// (dev) coop bonus give <weapon> <kind hex> <amount> [durability x 100] | list | scan <kind hex> <amount> (the weapons in the world: where is it)
static struct { volatile int op; char name[48]; struct WBonus b; } wb_dev;
static void wb_scan_seen(Cpu *c, uint64_t a, const char *name, void *ctx) {
    (void)c, (void)ctx;
    int hits = 0;
    for (uint64_t o = 0x100; o < 0x1200 && hits < 8; o += 4)
        if (LD32(a + o) == (uint32_t)wb_dev.b.value)
            LOG("[coop] bonus scan: %s amount at +0x%llx (before %08x, after %08x)\n", name, (unsigned long long)o,
                LD32(a + o - 4), LD32(a + o + 4)), hits++;
    if (!hits) LOG("[coop] bonus scan: %s: not found, +0xd40..: %08x %08x %08x %08x %08x %08x %08x %08x\n", name, LD32(a + 0xd40),
                   LD32(a + 0xd44), LD32(a + 0xd48), LD32(a + 0xd4c), LD32(a + 0xd50), LD32(a + 0xd54), LD32(a + 0xd58), LD32(a + 0xd5c));
}
static void wb_dev_frame(Cpu *c) {
    int op = __atomic_exchange_n(&wb_dev.op, 0, __ATOMIC_ACQ_REL);
    if (!op) return;
    if (op == 1) wb_pouch_add(c, wb_dev.name, 1, &wb_dev.b, wb_dev.b.kind || wb_dev.b.life ? 1 : 0);
    if (op == 2) {
        uint64_t mgr = LD64(A_POUCH_MGR), head = mgr + 0x68, node = in_guest(mgr) ? LD64(head + 8) : 0;
        for (int step = 0; step < 1000 && in_guest(node) && node != head; step++, node = LD64(node + 8)) {
            uint64_t item = node - 8, np = LD64(item + 0x30);
            if (in_guest(np) && wb_weapon((const char *)(uintptr_t)np))
                LOG("[coop] bonus list: %s value %d kind %08x amount %d%s\n", (const char *)(uintptr_t)np, (int)LD32(item + 0x20),
                    LD32(item + POUCH_BONUS_KIND), (int)LD32(item + POUCH_BONUS_VALUE), LD8(item + 0x24) ? " (equipped)" : "");
        }
        LOG("[coop] bonus list: done\n");
    }
    if (op == 3) {
        walk_actors(c, wb_weapon, wb_scan_seen, NULL);
        LOG("[coop] bonus scan: done\n");
    }
}
static void wb_cmd(int argc, char **argv, ControlReply *r) {
    int op = argc >= 6 && !strcmp(argv[2], "give") ? 1 : argc >= 3 && !strcmp(argv[2], "list") ? 2
           : argc >= 5 && !strcmp(argv[2], "scan") ? 3 : 0;
    if (!op) { control_fail(r, "Usage: coop bonus give <Weapon_...> <kind hex> <amount> | list | scan <kind hex> <amount>"); return; }
    if (op == 1) snprintf(wb_dev.name, sizeof wb_dev.name, "%s", argv[3]);
    if (op != 2) wb_dev.b.kind = (uint32_t)strtoul(argv[op == 1 ? 4 : 3], NULL, 16), wb_dev.b.value = atoi(argv[op == 1 ? 5 : 4]);
    wb_dev.b.life = op == 1 && argc >= 7 ? atoi(argv[6]) : 0;
    __atomic_store_n(&wb_dev.op, op, __ATOMIC_RELEASE);
}
