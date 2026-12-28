// Part of runtime/coop.c (included there, same translation unit).
// Guest scratch memory that lives until the next restart. hle_alloc never frees, so a buffer is allocated once and its
// address kept in a static; but an in-place restart (Leave co-op, Apply look, a language change) wipes that memory and
// hands the same addresses out again. An address kept over it then points into another buffer, and writing there damages it.
// boot_mem remembers every static it filled and clears them all at the restart, so there is no list to keep up by hand.
// For plain scratch memory only: with a flag beside it ("a sound plays with this handle") that flag needs a reset too.
#define BOOT_MEM_MAX 64
static uint64_t *boot_mem_at[BOOT_MEM_MAX];
static int boot_mem_n;
static pthread_mutex_t boot_mem_lock = PTHREAD_MUTEX_INITIALIZER;

// *p, allocated first when it is 0 (zeroed). 0: no room, the caller goes without.
static uint64_t boot_mem(uint64_t *p, uint64_t size) {
    pthread_mutex_lock(&boot_mem_lock);
    if (!*p) {
        if (boot_mem_n < BOOT_MEM_MAX) {
            boot_mem_at[boot_mem_n++] = p;
            *p = (uint64_t)(uintptr_t)hle_alloc(size);
        } else LOG("[coop] boot_mem: full, raise BOOT_MEM_MAX\n");
    }
    uint64_t a = *p;
    pthread_mutex_unlock(&boot_mem_lock);
    return a;
}

RT_ON_RESET(coop_boot_mem_reset) {  // (the guest threads are stopped)
    if (boot_mem_n) LOG("[coop] restart: %d scratch buffers forgotten\n", boot_mem_n);
    for (int i = 0; i < boot_mem_n; i++) *boot_mem_at[i] = 0;
    boot_mem_n = 0;
}
