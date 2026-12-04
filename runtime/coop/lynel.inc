// Part of runtime/coop.c (included there, same translation unit): (#23) the Coliseum Ruins Lynel is the same in every game.
//
// (2026-12-02, LYNELARENA, GitHub #23 "each player got their own Lynel") The Coliseum Ruins (D-6, -1146 152 1276) has
// FOUR Lynel placements on the same spot (TitleBG.pack Map/MainField/D-6/D-6_Static.smubin): Enemy_Lynel_Junior
// 4200912374, _Middle 1544805954, _Senior 237760997, _Dark 1578404536. Each is created by its own LinkTagAnd whose state
// is the save flag BattleArena_Level1..4; the Find_4Relic event moves that flag up one step per Divine Beast cleared
// after the first. So two players with different Divine Beast progress got different Lynels: different HashIds, never
// paired by the enemy sync, one Lynel per player. Now the host sends which level is on in its game (CoopNamePacket,
// protocol 111) and a guest's game sets the same BattleArena_LevelN flag (the others off): its own LinkTags then make
// the host's Lynel, same HashId, and the normal enemy sync shares it. The guest's flag stays changed in its save (it is
// only which Lynel the arena shows). SAVAGEWIND_COOP_LYNELARENA=0: off.
static bool lynelarena_on(void) {
    static int c = -1;
    return env_on("SAVAGEWIND_COOP_LYNELARENA", &c);
}
static int arena_level_here(void) {  // 1..4: the highest BattleArena_LevelN on in our game; 0 none; -1 not readable
    int lvl = 0;
    for (int i = 1; i <= COOP_ARENA_LEVELS; i++) {
        char f[24];
        snprintf(f, sizeof f, "BattleArena_Level%d", i);
        int v = gdt_get_bool(f);
        if (v < 0) return -1;
        if (v == 1) lvl = i;
    }
    return lvl;
}
static void lynel_frame(Cpu *c) {
    static uint64_t next_ns;
    static int said_host = -2;
    uint64_t now = plat_now_ns();
    if (!lynelarena_on() || !coop_net_on() || now < next_ns) return;
    next_ns = now + 2000000000ull;
    if (!local_in_world()) return;
    int here = arena_level_here();
    if (here < 0) return;
    if (coop_net_is_host()) {
        coop_net_set_arena(here);
        if (said_host != here) {
            said_host = here;
            LOG("[coop] lynel: our Coliseum Lynel level %d (sent to the guests)\n", here);
        }
        return;
    }
    int want = coop_net_arena();
    if (want <= 0 || want > COOP_ARENA_LEVELS || want == here) return;
    bool ok = true;
    for (int i = 1; i <= COOP_ARENA_LEVELS; i++) {
        char f[24];
        snprintf(f, sizeof f, "BattleArena_Level%d", i);
        ok = gdt_set_bool(c, f, i == want) && ok;
    }
    LOG("[coop] lynel: Coliseum Lynel level %d here, the host's is %d: set ours to the host's (%s)\n", here, want,
        ok ? "ok" : "a flag write failed");
}
