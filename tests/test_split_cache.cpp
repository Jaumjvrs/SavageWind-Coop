// runtime/coop_split_cache.h: player 1's shader cache for another player. make test-split-cache
#include <signal.h>
#include <stdio.h>
#include <sys/resource.h>
#include <unistd.h>

#include <fstream>
#include <string>

#include "coop_split_cache.h"

namespace fs = std::filesystem;
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static void put(const fs::path &p, size_t size) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << std::string(size, 'x');
}
static size_t size_of(const fs::path &p) {
    std::error_code e;
    auto n = fs::file_size(p, e);
    return e ? 0 : (size_t)n;
}

int main() {
    char dir[] = "/tmp/split-cache-XXXXXX";
    if (!mkdtemp(dir)) return 1;
    const fs::path one = fs::path(dir) / "one/cache", two = fs::path(dir) / "two/cache";
    fs::create_directories(two.parent_path());
    CHECK(!split_cache_poor(one, two));  // (player 1 has none)
    put(one / "vk_pipelines.list", 500), put(one / "vk_pipelines.bin", 900), put(one / "text/a.gly", 30);
    put(one / "xlate/9e91/pack.bin", 4000), put(one / "xlate/9e91/pack.idx", 320);
    put(one / "spirv/689d/pack.bin", 8000), put(one / "spirv/689d/pack.idx", 320);
    put(one / "gamecode/ab/part.o", 7000), put(one / "codemods/m.so", 70);
    fs::create_symlink("/etc/hostname", one / "link");

    // the first time: the shaders' and the texts' files, not the pieces of the game code's build, not a link
    CHECK(split_cache_poor(one, two) && split_cache_copy(one, two) == 7);
    CHECK(size_of(two / "xlate/9e91/pack.bin") == 4000 && size_of(two / "spirv/689d/pack.idx") == 320 && size_of(two / "text/a.gly") == 30);
    CHECK(size_of(two / "vk_pipelines.list") == 500 && !fs::exists(two / "gamecode") && !fs::exists(two / "codemods") &&
          !fs::exists(fs::symlink_status(two / "link")));
    CHECK(!split_cache_poor(one, two));

    // what each adds by playing is their own, until player 1 has more than twice as much
    put(two / "xlate/9e91/pack.idx", 640), put(one / "spirv/689d/pack.idx", 600);
    CHECK(!split_cache_poor(one, two));
    put(one / "spirv/689d/pack.idx", 700);
    CHECK(split_cache_poor(one, two));

    // a cache made by an older version: the files beside the packs, and the few shaders this player's game made itself
    fs::remove_all(two);
    put(two / "vk_pipelines.list", 500), put(two / "xlate/9e91/pack.idx", 32), put(two / "own", 1);
    CHECK(split_cache_poor(one, two) && split_cache_copy(one, two) == 7 && size_of(two / "xlate/9e91/pack.idx") == 320);
    CHECK(!fs::exists(two / "own") && !split_cache_poor(one, two));
    // after an update: new packs, the old ones gone
    fs::remove_all(one / "xlate/9e91");
    put(one / "xlate/77aa/pack.bin", 100), put(one / "xlate/77aa/pack.idx", 64);
    CHECK(split_cache_poor(one, two) && split_cache_copy(one, two) == 7 && !fs::exists(two / "xlate/9e91") && !split_cache_poor(one, two));

    // a pack without its second file is no pack
    fs::remove(two / "spirv/689d/pack.bin");
    CHECK(split_cache_poor(one, two) && split_cache_copy(one, two) == 7 && size_of(two / "spirv/689d/pack.bin") == 8000);

    // the disk full (here: no file over 6000 bytes): the player's cache stays as it is, and it is tried again next time
    put(two / "own", 1), fs::remove(two / "xlate/77aa/pack.idx");
    struct rlimit was, small;
    getrlimit(RLIMIT_FSIZE, &was), small = was, small.rlim_cur = 6000;
    signal(SIGXFSZ, SIG_IGN), setrlimit(RLIMIT_FSIZE, &small);
    int full = split_cache_copy(one, two);
    setrlimit(RLIMIT_FSIZE, &was);
    CHECK(full == -1 && fs::exists(two / "own") && size_of(two / "spirv/689d/pack.bin") == 8000 && split_cache_poor(one, two));
    CHECK(split_cache_copy(one, two) == 7 && !fs::exists(two / "own"));

    // a file that can't be read is left out, the rest is there; nothing stays beside the folder
    if (geteuid()) {
        fs::permissions(one / "text/a.gly", fs::perms::none);
        fs::remove_all(two);
        CHECK(split_cache_copy(one, two) == 6 && size_of(two / "spirv/689d/pack.bin") == 8000);
    }
    put(two.parent_path() / "cache.new/half", 5);  // (the game closed during a copy)
    CHECK(split_cache_copy(one, two) >= 6 && !fs::exists(two / "half"));
    CHECK(!fs::exists(two.parent_path() / "cache.new") && !fs::exists(two.parent_path() / "cache.old"));
    fs::remove_all(dir);
    if (fails) return 1;
    printf("split cache: ok\n");
    return 0;
}
