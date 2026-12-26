// Part of runtime/coop.c (included by gate.inc, same translation unit; unit test: tests/test_coop_orbcatch.c).
// (ORBCATCH, GitHub discussion #143, 2026-12-19) Shared progression marks the partner's finished shrines as done here,
// also those finished before we joined or before the option went on, but those flags come without their spirit orb:
// the shrine was done and its orb lost (test_rewardonce.sh PART=J: 3 shrines, 0 orbs). Every shrine newly marked by a
// partner whose orb did not come with it counts one orb here. Hearts / stamina that rise to the partner's in the same
// catch-up were paid with 4 of them each (a Divine Beast's heart container was not). So both end with the orbs left
// over from all shrines done by either. Shared inventory has its own orb sync: off then. SAVAGEWIND_COOP_ORBCATCH=0: off.
#define ORBCATCH_N 256
#define ORBCATCH_SETTLE_NS 5000000000ull
static struct {
    bool due[ORBCATCH_N];   // marked by a partner, no orb seen for it
    bool got[ORBCATCH_N];   // the partner's orb of this shrine came (it can come before the clear flag)
    int32_t upgrades;       // hearts + stamina steps risen to a partner's
    int32_t beasts;         // Divine Beasts newly marked
    uint64_t last_ns;       // the last of any of these
} orbcatch;
static void orbcatch_drop(void) {
    memset(orbcatch.due, 0, sizeof orbcatch.due);
    orbcatch.upgrades = orbcatch.beasts = 0, orbcatch.last_ns = 0;
}
static void orbcatch_reset(void) { memset(&orbcatch, 0, sizeof orbcatch); }
static int orbcatch_num(const char *name) {  // "Dungeon038" -> 38, else -1
    if (strncmp(name, "Dungeon", 7) || strlen(name) != 10) return -1;
    int n = 0;
    for (int i = 7; i < 10; i++) {
        if (name[i] < '0' || name[i] > '9') return -1;
        n = n * 10 + name[i] - '0';
    }
    return n < ORBCATCH_N ? n : -1;
}
// A progress flag a partner just turned on here (it was off). `area`: where we are.
static void orbcatch_flag(const char *flag, const char *area, uint64_t now) {
    if (!strncmp(flag, "Clear_Remains", 13)) {
        orbcatch.beasts++, orbcatch.last_ns = now;
        return;
    }
    if (strncmp(flag, "Clear_Dungeon", 13)) return;
    int n = orbcatch_num(flag + 6);
    if (n < 0 || orbcatch.got[n]) return;
    if (!strncmp(area, "CDungeon/", 9) && !strcmp(area + 9, flag + 6)) return;  // (we are in it: our own monk gives ours)
    orbcatch.due[n] = true, orbcatch.last_ns = now;
}
// The partner's orb of this shrine ("DungeonNNN") came by the normal way.
static void orbcatch_orb(const char *name) {
    int n = orbcatch_num(name);
    if (n >= 0) orbcatch.got[n] = true, orbcatch.due[n] = false;
}
// Our max hearts (quarters) / stamina rose to a partner's without a payment here.
static void orbcatch_upgrade(int32_t life_up, int32_t stam_up, uint64_t now) {
    if (life_up > 0) orbcatch.upgrades += life_up / 4;
    if (stam_up > 0) orbcatch.upgrades += stam_up / 200;
    if (life_up > 0 || stam_up > 0) orbcatch.last_ns = now;
}
// Once nothing came for a while: the orbs to give now (0: none). Clears the batch. *shrines / *paid for the log.
static int32_t orbcatch_take(uint64_t now, int32_t *shrines, int32_t *paid) {
    *shrines = *paid = 0;
    if (!orbcatch.last_ns || now - orbcatch.last_ns < ORBCATCH_SETTLE_NS) return 0;
    for (int i = 0; i < ORBCATCH_N; i++) *shrines += orbcatch.due[i];
    int32_t up = orbcatch.upgrades - orbcatch.beasts;
    *paid = up > 0 ? up * 4 : 0;
    orbcatch_drop();
    return *shrines > *paid ? *shrines - *paid : 0;
}
