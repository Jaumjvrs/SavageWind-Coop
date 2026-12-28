// sword.inc (SWORDOWN, GitHub #181, rvsting 2026-12-26: "when one player pulls the Master Sword the other gets an empty weapon slot"):
// each player gets a Master Sword of their own. The sword in the pedestal is a placed map item, and the scenes around the pull
// (Demo300_0, Demo104_1, Demo109_1) give "the sword standing there". Shared like other things, the partner's copy was removed (one
// world) and the scene was then played again in their game: it gave an item without a name. Now neither the placed sword nor the
// scenes are shared (sword_flag_own, story.inc story_own). When the quest counts as done here through the partner
// (Get_MasterSword_Finish, by the usual rules for quests) and we never had the sword, it goes into our pouch by itself and the one in
// our pedestal is gone. With a full weapon pouch it waits for a free slot. Also helps saves that lost it before the fix.
// SAVAGEWIND_COOP_SWORDOWN=0: off.
#define SWORD_NAME "Weapon_Sword_070"
#define SWORD_HASH 2427157272u
#define SWORD_FLAG "MainField_Weapon_Sword_070_2427157272"
static bool sword_actor_name(const char *name) { return !strcmp(name, SWORD_NAME); }
// Pulling it also adds a weapon slot (WeaponPorchStockNum 8 -> 9, test_mastersword.sh). Shared as a bought slot it was the "empty weapon
// slot" of the report. 1: `raw` holds the slot of our own sword (sharedinv.inc: neither sent nor counted as sold by Hestu).
static int32_t sword_slot(int32_t raw) {
    return swordown_on() && raw > 8 && (gdt_get_bool("IsGet_" SWORD_NAME) == 1 || pouch_count_of(SWORD_NAME) > 0) ? 1 : 0;
}
// (Salon, 2026-12-27 test: a full weapon pouch) The refused gift still turned "had it once" on a moment later: the next look took
// the sword for ours and it was never given again. So it is only given when it fits: the slot that comes with it first, and
// with all 20 slots taken it waits until one is free.
static int sword_pouch_weapons(void) {
    uint64_t mgr = LD64(A_POUCH_MGR);
    if (!in_guest(mgr)) return -1;
    uint64_t head = mgr + 0x68, node = LD64(head + 8);
    int n = 0;
    for (int step = 0; step < 1000 && in_guest(node) && node != head; step++, node = LD64(node + 8))
        if (LD32(node - 8 + 0x18) == 0 && in_guest(LD64(node - 8 + 0x30))) n++;  // (type 0: one- and two-handed weapons, spears)
    return n;
}
static void sword_frame(Cpu *c) {
    static uint64_t next_ns, since;
    static bool full_told, slot_first;
    uint64_t now = plat_now_ns();
    if (now < next_ns) return;
    next_ns = now + 500000000ull;
    char area[96];
    local_area(area, sizeof area);
    if (!swordown_on() || !coop_net_on() || !local_in_world() || event_running() || coop_save_busy() || local_paused() ||
        strcmp(area, "MainField") || gdt_get_bool("Get_MasterSword_Finish") != 1 ||
        gdt_get_bool("IsGet_" SWORD_NAME) != 0 || pouch_count_of(SWORD_NAME) != 0) { since = 0; return; }
    if (!since) { since = now; return; }
    if (now - since < 3000000000ull) return;
    since = 0;
    int32_t slots = 0, slots_now = 0;
    bool sr = gdt_get_s32("WeaponPorchStockNum", &slots);
    int have = sword_pouch_weapons();
    bool room = sr && have >= 0 && have < slots;
    if (sr && have >= slots && slots < 20 && gdt_set_s32(c, "WeaponPorchStockNum", slots + 1)) {
        LOG("[coop] sword: weapon pouch full (%d): the Master Sword's own slot first\n", have);
        slot_first = true, next_ns = now + 1000000000ull, since = now;  // (the pouch knows of it a moment later)
        return;
    }
    if (room) wb_pouch_add(c, SWORD_NAME, 1, NULL, 0);
    if (pouch_count_of(SWORD_NAME) <= 0) {
        if (!full_told) LOG("[coop] sword: the Master Sword does not fit in our weapon pouch: waiting for a free slot (%d weapons, %d slots)\n", have, (int)slots);
        full_told = true, next_ns = now + 5000000000ull;
        return;
    }
    full_told = false;
    bool ok = gdt_set_bool(c, "IsGet_" SWORD_NAME, true);
    sr = sr && gdt_get_s32("WeaponPorchStockNum", &slots_now);
    LOG("[coop] sword: weapon slots %d -> %d with it\n", (int)slots, (int)slots_now);
    if (sr && slots_now == slots && slots < 20 && !slot_first) ok &= gdt_set_s32(c, "WeaponPorchStockNum", slots + 1);
    slot_first = false;
    ok &= gdt_set_bool(c, SWORD_FLAG, true);
    ok &= gdt_set_bool(c, "IsPlayed_Demo104_0", true);
    ok &= gdt_set_bool(c, "IsPlayed_Demo109_0", true);
    struct HashHit hit = {SWORD_HASH, 0};
    walk_actors(c, sword_actor_name, find_hashid, &hit);
    bool gone = hit.a && despawn_now(c, hit.a, ACTOR_DELETE_REASON);
    LOG("[coop] sword: the partner finished the Master Sword quest: ours is in the pouch now (flags %s, pedestal %s)\n",
        ok ? "set" : "FAILED", !hit.a ? "not loaded" : gone ? "emptied" : "NOT emptied");
    if (getdemo_mode() >= 0) getdemo_push(SWORD_NAME);
}
