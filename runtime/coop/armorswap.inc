// armorswap.inc: part of sharedinv.inc (same translation unit, included there).
// (ARMORSWAP, 2026-12-25, GitHub #178: "armor duplication after upgrading equipped armor") With Shared inventory, a Great
// Fairy's upgrade in one game goes out as "+1 upgraded piece, -1 old piece". The other player got the new piece, but the
// old one stayed when it was being worn: the game's plain removal (A_POUCH_REMOVE1) skips worn entries, and only weapons
// had a second way. Now a worn piece is taken off and out by the game's own item removal (its "worn too" flag, which
// puts the bare slot back), and the upgraded piece that came with it is put on with the old one's dye, as the upgrade
// does for the player who paid. A worn piece the partner sold goes too. SAVAGEWIND_COOP_ARMORSWAP=0: as before.
#define A_EQUIP_MGR 0x7001e0c998ull        // *: the player's equipment manager
#define A_EQUIP_ITEM 0x7000e88fb0ull       // (pouch item): put this entry on (creates the armor or weapon actor)
#define A_EQUIP_HEAD_B 0x7000b254c0ull     // (equipment mgr, SafeString* head, dye): the head's variant that fits the upper
#define A_HEAD_NEEDS_B 0x7000b24078ull     // (SafeString* head, SafeString* upper): that variant is the right one
#define A_EQUIP_READY 0x7000b249d4ull      // (equipment mgr): 1 when no requested piece is still loading
#define A_PLAYER_WEAR 0x7000cdba80ull      // (player), one of its virtual functions: attach the loaded pieces, drop the old ones
#define EQUIP_STATE(slot) (0x98 + (3 + (slot)) * 0x68 + 0x50)  // equipment mgr: 0 nothing, 1 loading, 2 loaded, not on the player yet
#define ARMOR_PAIR_NS 10000000000ull       // the two halves of an upgrade come at most this far apart

static struct { char name[64]; uint64_t ns; } armor_got[3];     // head, upper, lower: the partner's latest gain put in our pouch
static struct { int32_t dye; uint64_t ns; } armor_lost[3];      // ... and the worn piece last taken off for the partner

static bool armorswap_on(void) {
    static int on = -1;
    return sw_on_c(ARMORSWAP, &on);
}
static int armor_slot(const char *name) {
    const char *part = !strncmp(name, "Armor_", 6) ? strrchr(name, '_') : NULL;
    return !part ? -1 : !strcmp(part, "_Head") ? 0 : !strcmp(part, "_Upper") ? 1 : !strcmp(part, "_Lower") ? 2 : -1;
}
// The new pieces load over some frames. The game then has the player put them on when it comes back from the pause menu;
// changed while playing, that step never came: the piece stood in its rest pose over the old one (seen: arms straight out).
static uint64_t armor_dress_ns;  // when we last asked for a piece (0: nothing to do)
static void armor_dress_frame(Cpu *c, uint64_t now) {
    if (!armor_dress_ns) return;
    if (!local_in_world()) return;  // (a load dresses Link by itself)
    uint64_t eq = LD64(A_EQUIP_MGR), info = player_info_ptr(), pa = in_guest(info) ? LD64(info + 0x60) : 0, vt = in_guest(pa) ? LD64(pa) : 0;
    bool loaded = false, any = false;
    for (int i = 0; in_guest(eq) && i < 3; i++) any |= LD32(eq + EQUIP_STATE(i)) != 0, loaded |= LD32(eq + EQUIP_STATE(i)) == 2;
    if (!any || now - armor_dress_ns > 20000000000ull) { armor_dress_ns = 0; return; }  // (on already: a menu or a load did it)
    if (!loaded || local_paused() || !(sinv_call(c, A_EQUIP_READY, eq, 0, 0) & 1)) return;
    static uint64_t vt_ok;
    for (uint64_t o = 0; vt_ok != vt && in_guest(vt) && o < 0x1200; o += 8)
        if (LD64(vt + o) == A_PLAYER_WEAR) vt_ok = vt, LOG("[coop] armorswap: the player's dressing step is its function +0x%llx\n", (unsigned long long)o);
    armor_dress_ns = 0;
    if (vt_ok != vt) { LOG("[coop] armorswap: no dressing step on this player: on after the next menu\n"); return; }
    sinv_call(c, A_PLAYER_WEAR, pa, 0, 0);
    LOG("[coop] armorswap: dressed (states %u %u %u)\n", LD32(eq + EQUIP_STATE(0)), LD32(eq + EQUIP_STATE(1)), LD32(eq + EQUIP_STATE(2)));
}
// Our pouch entry of an armor slot: worn or not, of this name (NULL: any).
static uint64_t armor_entry(int slot, const char *name, bool worn) {
    uint64_t mgr = LD64(A_POUCH_MGR);
    if (!in_guest(mgr)) return 0;
    uint64_t head = mgr + 0x68, node = LD64(head + 8);
    for (int step = 0; step < 1000 && in_guest(node) && node != head; step++, node = LD64(node + 8)) {
        uint64_t item = node - 8, np = LD64(item + 0x30);
        if ((int32_t)LD32(item + 0x18) != 4 + slot || !in_guest(np) || (LD8(item + 0x24) != 0) != worn) continue;
        if (!name || !strcmp((const char *)(uintptr_t)np, name)) return item;
    }
    return 0;
}
static bool armor_wear(Cpu *c, const char *name, int32_t dye) {
    int slot = armor_slot(name);
    uint64_t mgr = LD64(A_POUCH_MGR), eq = LD64(A_EQUIP_MGR);
    uint64_t item = slot >= 0 && in_guest(eq) ? armor_entry(slot, name, false) : 0;
    if (!item || armor_entry(slot, NULL, true)) return false;  // (not here, or something else was put on since)
    dish_call(c, A_DISH_LOCK, mgr + 0x28, 0);
    ST8(item + 0x24, 1);
    ST32(item + 0x20, (uint32_t)dye);
    dish_call(c, A_DISH_REBUILD, mgr, mgr + 0x68);
    dish_call(c, A_DISH_REINDEX, mgr, 0);
    dish_call(c, A_DISH_SAVE, mgr, mgr + 0x68);
    dish_call(c, A_DISH_UNLOCK, mgr + 0x28, 0);
    // (as the game dresses Link from a save, FUN_7100d93d74: a head may have a second shape for the upper worn with it)
    uint64_t head = armor_entry(0, NULL, true), upper = armor_entry(1, NULL, true);
    if (slot > 0) sinv_call(c, A_EQUIP_ITEM, armor_entry(slot, name, true), 0, 0);
    if (slot < 2 && head) {
        if (upper && (sinv_call(c, A_HEAD_NEEDS_B, head + 0x28, upper + 0x28, 0) & 1))
            sinv_call(c, A_EQUIP_HEAD_B, eq, head + 0x28, LD32(head + 0x20));
        else if (slot == 0) sinv_call(c, A_EQUIP_ITEM, head, 0, 0);
    }
    armor_dress_ns = plat_now_ns();
    return true;
}
// The partner lost `name` and our last one is worn: off and out, and the upgrade that came with it on.
static bool armor_lose_worn(Cpu *c, const char *name, uint64_t now) {
    static uint64_t flag_mem;
    int slot = armor_slot(name);
    uint64_t item = armorswap_on() && slot >= 0 ? armor_entry(slot, name, true) : 0;
    if (!item || !boot_mem(&flag_mem, 16)) return false;
    int32_t dye = (int32_t)LD32(item + 0x20);
    uint64_t s = world_safestring(name);
    if (!s) return false;
    ST8(flag_mem, 1);  // (worn ones too)
    Cpu saved = *c;
    c->x[0] = LD64(A_POUCH_MGR), c->x[1] = s, c->x[2] = (uint32_t)-1, c->x[3] = flag_mem, c->x[4] = 0;
    guest_call(c, A_POUCH_ADD_EX);
    *c = saved;
    if (armor_entry(slot, name, true)) { LOG("[coop] armorswap: %s would not come off\n", name); return false; }
    armor_dress_ns = now;
    armor_lost[slot].dye = dye, armor_lost[slot].ns = now;
    bool pair = armor_got[slot].ns && now - armor_got[slot].ns < ARMOR_PAIR_NS && strcmp(armor_got[slot].name, name);
    bool on = pair && armor_wear(c, armor_got[slot].name, dye);
    if (on) armor_got[slot].ns = armor_lost[slot].ns = 0;
    LOG("[coop] armorswap: worn %s taken out%s%s (dye %d)\n", name, on ? ", now wearing " : "", on ? armor_got[slot].name : "", (int)dye);
    return true;
}
// The partner's gain is in our pouch: worn at once when its old piece was just taken off us (the halves came the other way round).
static void armor_gained(Cpu *c, const char *name, uint64_t now) {
    int slot = armor_slot(name);
    if (!armorswap_on() || slot < 0) return;
    if (armor_lost[slot].ns && now - armor_lost[slot].ns < ARMOR_PAIR_NS && armor_wear(c, name, armor_lost[slot].dye)) {
        LOG("[coop] armorswap: now wearing %s (dye %d)\n", name, (int)armor_lost[slot].dye);
        armor_lost[slot].ns = 0;
        return;
    }
    snprintf(armor_got[slot].name, sizeof armor_got[slot].name, "%s", name), armor_got[slot].ns = now;
}

// (dev) coop worn list | wear <Armor_...> <dye>
static struct { volatile int op; char name[64]; int32_t dye; } worn_dev;
static void worn_dev_frame(Cpu *c) {
    armor_dress_frame(c, plat_now_ns());
    int op = __atomic_exchange_n(&worn_dev.op, 0, __ATOMIC_ACQ_REL);
    if (op == 2) LOG("[coop] worn: %s %s\n", worn_dev.name, armor_wear(c, worn_dev.name, worn_dev.dye) ? "put on" : "NOT put on");
    if (op == 1) {
        uint64_t mgr = LD64(A_POUCH_MGR), head = mgr + 0x68, node = in_guest(mgr) ? LD64(head + 8) : 0;
        for (int step = 0; step < 1000 && in_guest(node) && node != head; step++, node = LD64(node + 8)) {
            uint64_t item = node - 8, np = LD64(item + 0x30);
            if (in_guest(np) && armor_slot((const char *)(uintptr_t)np) >= 0)
                LOG("[coop] worn list: %s dye %d%s\n", (const char *)(uintptr_t)np, (int)LD32(item + 0x20), LD8(item + 0x24) ? " worn" : "");
        }
        LOG("[coop] worn list: done\n");
    }
}
static void worn_cmd(int argc, char **argv, ControlReply *r) {
    int op = argc >= 5 && !strcmp(argv[2], "wear") ? 2 : argc >= 3 && !strcmp(argv[2], "list") ? 1 : 0;
    if (!op) { control_fail(r, "Usage: coop worn list | wear <Armor_...> <dye>"); return; }
    if (op == 2) snprintf(worn_dev.name, sizeof worn_dev.name, "%s", argv[3]), worn_dev.dye = atoi(argv[4]);
    __atomic_store_n(&worn_dev.op, op, __ATOMIC_RELEASE);
    control_field_str(r, "state", "queued (see the log: [coop] worn ...)");
}
