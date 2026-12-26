// Unit test of runtime/coop/orbcatch.inc (GitHub #143): the spirit orbs of shrines caught up with Shared progression.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../runtime/coop/orbcatch.inc"
static int fails;
static void is(const char *what, int32_t got, int32_t want) {
    printf("%s: %s: %d (want %d)\n", got == want ? "PASS" : "FAIL", what, (int)got, (int)want);
    fails += got != want;
}
static void clear(int from, int to) {
    char f[32];
    for (int n = from; n <= to; n++) snprintf(f, sizeof f, "Clear_Dungeon%03d", n), orbcatch_flag(f, "MainField", 1);
}
static int32_t take(void) { int32_t s, p; return orbcatch_take(1 + ORBCATCH_SETTLE_NS, &s, &p); }
int main(void) {
    int32_t s, p;
    orbcatch_reset(); clear(1, 3); is("not before it settled", orbcatch_take(2, &s, &p), 0); is("3 shrines", take(), 3);
    is("only once", take(), 0);
    orbcatch_reset(); orbcatch_upgrade(4, 0, 1); clear(1, 4); is("4 shrines, spent on a heart", take(), 0);
    orbcatch_reset(); orbcatch_upgrade(0, 200, 1); clear(1, 6); is("6 shrines, one stamina step", take(), 2);
    orbcatch_reset(); clear(1, 4); is("4 shrines, both already bought a heart", take(), 4);
    orbcatch_reset(); orbcatch_upgrade(8, 0, 1); orbcatch_flag("Clear_RemainsWater", "MainField", 1); clear(1, 5);
    is("5 shrines, a bought heart and a beast's heart", take(), 1);
    orbcatch_reset(); orbcatch_upgrade(12, 0, 1); clear(1, 2); is("never negative", take(), 0);
    orbcatch_reset(); clear(7, 7); orbcatch_orb("Dungeon007"); is("the orb came after the flag", take(), 0);
    orbcatch_reset(); orbcatch_orb("Dungeon007"); clear(7, 7); is("the orb came before the flag (#31)", take(), 0);
    orbcatch_reset(); orbcatch_flag("Clear_Dungeon038", "CDungeon/Dungeon038", 1); is("we are in that shrine", take(), 0);
    orbcatch_reset(); orbcatch_flag("CompleteTreasure_Dungeon038", "MainField", 1); orbcatch_flag("Clear_DungeonX", "MainField", 1);
    orbcatch_flag("Clear_Dungeon999", "MainField", 1); is("other flags", take(), 0);
    orbcatch_reset(); orbcatch_upgrade(4, 0, 1); is("a heart alone", take(), 0); clear(1, 4); is("and it does not count later", take(), 4);
    puts(fails ? "FAILED" : "PASS all orb catch-up tests");
    return fails != 0;
}
