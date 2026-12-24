// The co-op's environment switches, read one way (2026-12-24). The list is coop_switches.def; NAME is without the
// SAVAGEWIND_COOP_ prefix. Nothing is remembered here: a place that runs every frame keeps its own cache (sw_on_c).
#ifndef COOP_SWITCH_H
#define COOP_SWITCH_H
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

enum {
#define SW_ON(n) SW_HAS_##n, SW_DEF_##n = 1,
#define SW_OFF(n) SW_HAS_##n, SW_DEF_##n = 0,
#define SW_VAL(n) SW_HAS_##n,
#include "coop_switches.def"
#undef SW_ON
#undef SW_OFF
#undef SW_VAL
    SW_LIST_END
};

static inline bool coop_sw_read(const char *name, bool normally_on) {
    const char *v = getenv(name);
    return normally_on ? !(v && !strcmp(v, "0")) : v && !strcmp(v, "1");
}
static inline bool coop_sw_cached(const char *name, bool normally_on, int *cache) {
    if (*cache < 0) *cache = coop_sw_read(name, normally_on);
    return *cache != 0;
}
static inline int coop_sw_number(const char *name, int fallback) {
    const char *v = getenv(name);
    return v ? atoi(v) : fallback;
}

// The sizeof is what refuses a name that is not in the list. (Written out in each: passed on through a second macro, a
// name that is also a #define, such as ICECOPY_AI_MS, would turn into its value.)
#define SW_NAME(n) (&("SAVAGEWIND_COOP_" #n)[0 * sizeof(char[SW_HAS_##n >= 0 ? 1 : 1])])
#define sw_on(n) coop_sw_read("SAVAGEWIND_COOP_" #n, SW_DEF_##n)               // SW_ON / SW_OFF
#define sw_on_c(n, cache) coop_sw_cached("SAVAGEWIND_COOP_" #n, SW_DEF_##n, cache)  // the same, read once (cache starts at -1)
#define sw_num(n, fallback) coop_sw_number(&("SAVAGEWIND_COOP_" #n)[0 * sizeof(char[SW_HAS_##n >= 0 ? 1 : 1])], fallback)  // not set: fallback
#define sw_text(n) getenv(&("SAVAGEWIND_COOP_" #n)[0 * sizeof(char[SW_HAS_##n >= 0 ? 1 : 1])])                           // not set: NULL
#endif
