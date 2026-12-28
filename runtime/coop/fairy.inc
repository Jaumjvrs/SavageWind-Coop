// fairy.inc (FAIRYSHARE, GitHub #180, rvsting 2026-12-25: "my friend had to pay the rupees as well"): a Great Fairy Fountain one
// player paid for is open for both. RevivalGreatFairy1-4 (the armour fairies) and 5 (the horse god) are shared like quest flags
// (world.inc named_story: a partner nearby, or anywhere with Shared progression). Before only 3 was, as a quest needs it.
// The game keeps two more numbers, stepped by the scenes of the player who pays: FairyRevivalNum (how far armour can be
// upgraded) and AmountRupeeForNextRevivalFountain (100, 500, 1000, 10000). Here both follow the number of open fountains when
// they are behind it (also in a save that got fountain 3 without them). Never lowered. SAVAGEWIND_COOP_FAIRYSHARE=0: off.
static void fairy_frame(Cpu *c) {
    static const int32_t price[5] = {100, 500, 1000, 10000, 100};  // (by open fountains; the scene ends at 100 again)
    static uint64_t next_ns, behind_since;
    uint64_t now = plat_now_ns();
    if (now < next_ns) return;
    next_ns = now + 500000000ull;
    if (!fairyshare_on() || !coop_net_on() || !local_in_world() || event_running() || coop_save_busy()) { behind_since = 0; return; }
    int open = 0;
    char f[48];
    for (int i = 1; i <= 4; i++) {
        snprintf(f, sizeof f, "RevivalGreatFairy%d", i);
        if (gdt_get_bool(f) == 1) open++;
    }
    int32_t num, cost = 0;
    if (!gdt_get_s32("FairyRevivalNum", &num) || !gdt_get_s32("AmountRupeeForNextRevivalFountain", &cost) || num >= open) { behind_since = 0; return; }
    if (!behind_since) { behind_since = now; return; }
    if (now - behind_since < 3000000000ull) return;  // (the payer's own scenes set the flag and the number a moment apart)
    behind_since = 0;
    bool ok = gdt_set_s32(c, "FairyRevivalNum", open);
    if (num == 0) {  // (the first one: the other fairies know of it, as the paying scene sets it)
        for (int i = 1; i <= 4; i++) {
            snprintf(f, sizeof f, "IsOtherFairyRevivalForGreatFairy%d", i);
            ok &= gdt_set_bool(c, f, true);
        }
        if (open == 1 && gdt_get_bool("RevivalGreatFairy3") == 1) ok &= gdt_set_bool(c, "IsFirstFairyEqualsGreatFairy02", true);
    }
    ok &= gdt_set_s32(c, "AmountRupeeForNextRevivalFountain", price[open]);
    LOG("[coop] fairy: %d fountain(s) open (some paid by the other player): FairyRevivalNum %d -> %d, next price %d -> %d%s\n", open,
        (int)num, open, (int)cost, (int)price[open], ok ? "" : " - FAILED");
}
