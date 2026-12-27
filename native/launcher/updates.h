// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "library.h"
#ifdef COFFEE_LOCAL_UPDATES
#include <switch/crypto/sha256.h>
#include <memory>
#include <functional>

namespace local_updates {
using coffee_library::Game;
using std::string;
struct Pair {
    const char* title;
    const char* original;
    const char* update;
    const char* rpx;
    const char* guest;
};
// Generated in the local build directory only. No SD-supplied list is trusted.
inline constexpr Pair approved[] = {
#include "approved.inc"
};

inline std::array<unsigned,3> version(const string& s) {
    std::array<unsigned,3> v{};
    char extra;
    if (std::sscanf(s.c_str(), "%3u.%3u.%3u%c", &v[0], &v[1], &v[2], &extra) != 3) return {};
    return v;
}

// Report bytes across both executables of one title. A progress callback can
// abort on a system exit request. Never treat a partial read as verification.
struct Progress {
    std::function<bool(const string&, unsigned)> show;
    string title;
    uint64_t done = 0, total = 0;
    unsigned last = 0;
    bool stopped = false;
    bool begin(const string& name = {}, uint64_t length = 0) {
        title = name;
        done = last = 0;
        total = length;
        stopped = stopped || !show(title, 0);
        return !stopped;
    }
    bool advance(size_t count) {
        done += count;
        const auto percent = unsigned(std::min<uint64_t>(99, done * 100 / std::max<uint64_t>(total, 1)));
        if (percent > last) {
            last = percent;
            stopped = stopped || !show(title, percent);
        }
        return !stopped;
    }
    bool finish() {
        stopped = stopped || !show(title, 100);
        return !stopped;
    }
};

inline bool matching(FILE* f, const char* expected, const char* guest = nullptr, Progress* progress = nullptr) {
    if (std::fseek(f, 0, SEEK_SET)) return false;
    Sha256Context sha{};
    sha256ContextCreate(&sha);
    constexpr size_t block = 128 * 1024;
    std::vector<unsigned char> data(block + 64);
    size_t kept = 0;
    bool found = guest == nullptr;
    while (true) {
        const auto count = std::fread(data.data() + kept, 1, block, f);
        if (!count) break;
        sha256ContextUpdate(&sha, data.data() + kept, count);
        if (progress && !progress->advance(count)) return false;
        if (!found) {
            // The recompiler embeds the expected RPX digest as a C string.
            // The runtime still verifies the actual game before executing it.
            const size_t size = kept + count;
            found = std::search(data.begin(), data.begin() + size, guest, guest + 65) != data.begin() + size;
            kept = std::min<size_t>(64, size);
            std::memmove(data.data(), data.data() + size - kept, kept);
        }
    }
    if (std::ferror(f) || !std::feof(f) || !found) return false;
    unsigned char hash[32]{};
    sha256ContextGetHash(&sha, hash);
    constexpr auto digits = "0123456789abcdef";
    for (unsigned i = 0; i < sizeof hash; ++i)
        if (digits[hash[i] >> 4] != expected[i * 2] || digits[hash[i] & 15] != expected[i * 2 + 1])
            return false;
    return true;
}

inline bool regular(const string& name) {
    struct stat s{};
    return !stat(name.c_str(), &s) && S_ISREG(s.st_mode) && s.st_size > 0;
}
struct Close { void operator()(FILE* file) const { std::fclose(file); } };
using File = std::unique_ptr<FILE,Close>;

inline bool use(Game& g, const Pair& pair, const string& path, Progress* progress = nullptr) {
    // A title ID alone cannot distinguish revisions or installations.
    if (!g.ready() || !regular(path) || !regular(g.folder + "game/code/" + pair.rpx)) return false;
    File fresh(std::fopen(path.c_str(), "rb"));
    Game update;
    update.id = g.id;
    if (!fresh || !coffee_library::metadata(update, fresh.get()) || !update.ready() ||
        !update.supportsReturn || version(update.engine) <= version(g.engine)) return false;
    File original(std::fopen(g.file.c_str(), "rb"));
    if (!original) return false;
    if (progress) {
        struct stat a{}, b{};
        if (stat(g.file.c_str(), &a) || stat(path.c_str(), &b) || a.st_size <= 0 || b.st_size <= 0 ||
            !progress->begin(g.title, uint64_t(a.st_size) + uint64_t(b.st_size))) return false;
    }
    if (!matching(original.get(), pair.original, nullptr, progress) ||
        !matching(fresh.get(), pair.update, pair.guest, progress) ||
        (progress && !progress->finish())) return false;
    // Keep the installed folder, artwork and settings path. Only the executable
    // and the controls supported by that executable change.
    g.replacement = path;
    g.engine = update.engine;
    g.level = update.level;
    g.supportsReturn = update.supportsReturn;
    g.shortReturn = update.shortReturn;
    return true;
}

inline string executable(const Pair& pair) {
    return string("sdmc:/switch/CoffeePort/updates/") + pair.title + "/CoffeePort.nro";
}
inline void scan(std::vector<Game>& games, Progress* progress = nullptr) {
    for (auto& g : games)
        for (const auto& pair : approved) {
            if (progress && progress->stopped) return;
            if (use(g, pair, executable(pair), progress)) break;
        }
}

// A removed card or a replaced binary after a scan must not inherit approval.
// Drop the stale choice, refresh the UI, and require a new launch gesture.
inline bool recheck(Game& g, Progress* progress = nullptr) {
    if (g.replacement.empty()) return true;
    Game original;
    original.id = g.id;
    original.title = g.title;
    original.file = g.file;
    original.folder = g.folder;
    File src(std::fopen(g.file.c_str(), "rb"));
    if (src && coffee_library::metadata(original, src.get()) && original.ready()) {
        for (const auto& pair : approved)
            if (g.replacement == executable(pair) && use(original, pair, g.replacement, progress) &&
                original.engine == g.engine) return true;
    } else {
        original.expected.clear();
    }
    g.replacement.clear();
    g.engine = original.engine;
    g.level = original.level;
    g.expected = original.expected;
    g.supportsReturn = original.supportsReturn;
    g.shortReturn = original.shortReturn;
    return false;
}
} // namespace local_updates
#endif
