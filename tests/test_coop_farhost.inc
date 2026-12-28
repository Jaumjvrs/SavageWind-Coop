// (GitHub #145) `multi-farhost`: two guests fight the same enemies while the host is far away, with `busy` entries of its
// own (its enemies, animals, townspeople). Every enemy must be run by exactly one guest, the other must get its position.
static int farhost_case(const char *what, int busy, bool host_hurt, int foes) {
    uint64_t now = plat_now_ns();
    memset(wl, 0, sizeof wl); memset(relay_own, 0, sizeof relay_own); memset(local_enemies, 0, sizeof local_enemies);
    local_enemy_count = 0;
    for (int i = 0; i < busy; i++)
        local_enemies[local_enemy_count++] = (CoopEnemyDamage){.hash = 5000u + i, .flags = COOP_ENEMY_LOADED | COOP_ENEMY_POS};
    if (host_hurt)  // (the host hit them once, then left: damage only, not loaded)
        for (int i = 0; i < foes; i++) local_enemies[local_enemy_count++] = (CoopEnemyDamage){.hash = 100u + i, .damage = 3};
    for (int g = 1; g < 3; g++) {
        conn[g].used = true, conn[g].session = 10u + g, conn[g].last_ns = now;
        views[g].at_ns = now, views[g].st.pos[0] = g == 1 ? 1.0f : 12.0f;
        for (int i = 0; i < foes; i++) {
            wl[g].en[i] = (CoopEnemyDamage){.hash = 100u + i, .flags = COOP_ENEMY_LOADED | COOP_ENEMY_POS, .pos = {0, 0, (float)i}};
            wl[g].heard[i] = wl[g].pos_at[i] = now;
        }
        wl[g].n = foes;
    }
    partner_pid = 1;
    CoopEnemyPacket q[3];
    for (int g = 1; g < 3; g++) memset(&q[g], 0, sizeof q[g]), q[g].seq = 2, build_enemies_for(g, &q[g], now);
    int good = 0, missing = 0, two = 0;
    for (int i = 0; i < foes; i++) {
        int runs = 0, follows = 0, absent = 0;
        for (int g = 1; g < 3; g++) {
            const CoopEnemyDamage *e = NULL;
            for (int k = 0; k < q[g].count; k++) if (q[g].e[k].hash == 100u + i) e = &q[g].e[k];
            if (!e) absent++, runs++;                                  // (the guest then runs it itself)
            else if (!(e->flags & COOP_ENEMY_LOADED) || (e->flags & COOP_ENEMY_GUEST_RUNS)) runs++;
            else if (e->flags & COOP_ENEMY_POS) follows++;
        }
        good += runs == 1 && follows == 1, two += runs == 2, missing += absent > 0;
    }
    printf("%s: %s: %d of %d enemies run by one guest and followed by the other (%d run twice, %d missing)\n",
           good == foes ? "PASS" : "FAIL", what, good, foes, two, missing);
    return good != foes;
}
static int farhost_main(void) {
    host_mode = true, my_id = 0;
    int f = farhost_case("host alone", 0, false, 3);
    f += farhost_case("host near 10 townspeople", 10, false, 3);
    f += farhost_case("host near 14", 14, false, 3);
    f += farhost_case("host near 16", 16, false, 3);
    f += farhost_case("host near 40", 40, false, 3);
    f += farhost_case("host hit them earlier and left", 0, true, 3);
    f += farhost_case("host hit them earlier, now near 40", 40, true, 3);
    f += farhost_case("a big camp, host near 40", 40, false, 12);
    puts(f ? "FAILED" : "PASS all far-host tests");
    return f != 0;
}
