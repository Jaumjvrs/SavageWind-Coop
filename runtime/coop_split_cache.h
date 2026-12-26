// Split screen: player 1's shader cache for another player's game (coop_split_linux.inc). Tests: make test-split-cache.
//
// cache/xlate/<id> and cache/spirv/<id> hold a pack each (nvn/vulkan/cache_pack.c), one build's translated shaders. Beside them
// are the driver's pipelines and the list of those to build at the next start: without the packs that list names shaders the
// player's game does not have, and its pre-warm builds nothing.
#pragma once
#include <cstdint>
#include <filesystem>
#include <system_error>

// Whether player 1's cache is worth copying over the player's own: there is none yet, or a pack in it is missing or has less
// than half of player 1's entries (up to 0.7.6.1 the packs were not copied; an update of the game starts new ones).
static inline bool split_cache_poor(const std::filesystem::path &from, const std::filesystem::path &to) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(from, ec))) return false;
    if (!fs::exists(to, ec)) return true;
    for (const char *kind : {"xlate", "spirv"})
        for (fs::directory_iterator it(from / kind, ec), end; !ec && it != end; it.increment(ec)) {
            const fs::path pack = fs::path(kind) / it->path().filename();
            std::error_code none1, none2;
            std::uintmax_t theirs = fs::file_size(from / pack / "pack.idx", none1), own = fs::file_size(to / pack / "pack.idx", none2);
            if (!none1 && theirs / 2 > (none2 || !fs::exists(to / pack / "pack.bin", none2) ? 0 : own)) return true;
        }
    return false;
}

// Player 1's cache in place of the player's, whose game is not running. The shaders' and the texts' files only: not
// cache/gamecode, the pieces of player 1's build of the game code. How many files were copied, -1: none (the disk is full),
// and the player's cache is as it was.
static inline int split_cache_copy(const std::filesystem::path &from, const std::filesystem::path &to) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path stage = to, old = to;
    stage += ".new", old += ".old";
    fs::remove_all(stage, ec), fs::remove_all(old, ec);
    if (!fs::create_directory(stage, ec)) return -1;
    int files = 0;
    bool failed = false;
    auto copy = [&](const fs::path &p) {
        std::error_code e;
        if (!fs::is_regular_file(fs::symlink_status(p, e))) return;
        const fs::path dst = stage / p.lexically_relative(from);
        fs::create_directories(dst.parent_path(), e);
        if (e) failed = true;
        else if (fs::copy_file(p, dst, e)) files++;
        // (player 1's game has just replaced it, or it can't be read: the others without it)
        else if (e != std::errc::no_such_file_or_directory && e != std::errc::permission_denied) failed = true;
    };
    for (fs::directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) copy(it->path());
    for (const char *kind : {"xlate", "spirv", "text"})
        for (fs::recursive_directory_iterator it(from / kind, ec), end; !ec && it != end; it.increment(ec)) copy(it->path());
    if (failed) {
        fs::remove_all(stage, ec);
        return -1;
    }
    std::error_code first, moved;
    fs::rename(to, old, first);  // (an error: there was none)
    fs::rename(stage, to, moved);
    if (moved) {
        if (!first) fs::rename(old, to, ec);
        fs::remove_all(stage, ec);
        return -1;
    }
    fs::remove_all(old, ec);
    return files;
}
