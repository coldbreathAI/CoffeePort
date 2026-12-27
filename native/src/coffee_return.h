// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "coffee_game_dir.h"
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace coffee_return {
// The launcher only opts in executables advertising this protocol in their
// build string. Old launchers and direct starts retain all original controls.
inline constexpr char marker[] = ", build %s %s, CP_RETURN_V1";
// Keep the V1 prefix so earlier launchers still opt into the safe handoff.
inline constexpr char short_marker[] = ", build %s %s, CP_RETURN_V1, CP_SHORT_EXIT";
inline constexpr char launcher[] = "sdmc:/switch/CoffeePort/CoffeePort.nro";
inline constexpr char english[] = "--coffee-return-v1-en";
inline constexpr char spanish[] = "--coffee-return-v1-es";
inline constexpr char selected[] = "--coffee-resume-v1";
inline std::string arguments(const std::string& file, bool supported, bool es) {
    std::string result = "\"" + file + "\"";
    if (supported) result += std::string(" \"") + (es ? spanish : english) + "\"";
    return result;
}
inline std::string resume(std::string_view base) {
    // Use the linker-supplied folder only as a selection hint. The target
    // path is fixed even if the NRO was started with foreign arguments.
    if (!coffee_game_dir::matches(base)) return {};
    if (base.ends_with('/')) base.remove_suffix(1);
    return std::string("\"") + launcher + "\" \"" + selected + "\" \"" +
           std::string(base.substr(base.rfind('/') + 1)) + "\"";
}
inline std::string_view selection(int argc, char** argv) {
    if (argc != 3 || !argv || !argv[1] || !argv[2] || std::strcmp(argv[1], selected) ||
        !coffee_game_dir::valid_folder(argv[2])) return {};
    return argv[2];
}

// Detect an accidentally moved, truncated or replaced launcher. NACP fields
// identify the application, not the authenticity of arbitrary SD contents.
inline bool is_launcher(FILE* f) {
    if (!f || std::fseek(f, 0, SEEK_END)) return false;
    const auto end = std::ftell(f);
    if (end < 128) return false;
    auto read = [&](uint64_t at, void* dest, size_t count) {
        return at <= uint64_t(end) && count <= uint64_t(end) - at &&
               !std::fseek(f, long(at), SEEK_SET) && std::fread(dest, 1, count, f) == count;
    };
    uint32_t header[16]{};
    uint64_t assets[5]{};
    if (!read(0, header, sizeof header) || std::memcmp(header + 4, "NRO0", 4) ||
        header[6] < 128 || !read(header[6], assets, sizeof assets) ||
        std::memcmp(assets, "ASET", 4) || assets[3] < sizeof assets ||
        assets[3] > uint64_t(end) - header[6]) return false;
    const auto nacp = header[6] + assets[3];
    char name[sizeof("CoffeePort Launcher")], author[sizeof("CoffeePort")];
    return assets[4] >= 0x3070 && assets[4] <= uint64_t(end) - nacp &&
           read(nacp, name, sizeof name) && !std::memcmp(name, "CoffeePort Launcher", sizeof name) &&
           read(nacp + 0x200, author, sizeof author) && !std::memcmp(author, "CoffeePort", sizeof author);
}
inline bool installed() {
    auto* f = std::fopen(launcher, "rb");
    if (!f) return false;
    const bool valid = is_launcher(f);
    std::fclose(f);
    return valid;
}

enum class Status { idle, three, two, one, busy, retry, unavailable, leaving };
inline std::atomic<Status> progress{Status::idle};
inline bool enabled = false, es = false;
inline void init(int argc, char** argv) {
    enabled = argc == 2 && argv && argv[1] &&
              (!std::strcmp(argv[1], english) || !std::strcmp(argv[1], spanish));
    es = enabled && !std::strcmp(argv[1], spanish);
}

// Called from the host input loop. The guest FS service checks its queue and
// active writers under lock before making this transition irreversible.
Status schedule(bool (*next_load)());

struct Gesture {
    static constexpr uint64_t second = 1000000000;
    uint64_t started = 0, last = 0;
    unsigned source = 0;
    bool legacy = false;
    bool wait_release = true, consumed = false;
    Status status = Status::idle;

    // 'device' is nonzero only for a complete chord on one controller.
    // Missing focus, changing pads or a suspended input loop cancels a hold.
    template<class Next>
    Status poll(uint64_t now, bool focused, bool released, unsigned device, Next next, bool four = false) {
        if (status == Status::leaving) return status;
        if (!focused || released) {
            source = 0;
            wait_release = !focused;
            consumed = false;
            return status = Status::idle;
        }
        if (wait_release) return status;
        if (source && (device != source || four != legacy || now < last || now - last > second / 3)) {
            wait_release = true;
            return status = Status::idle;
        }
        if (!device) return status = Status::idle;
        if (!source) {
            source = device;
            legacy = four;
            started = now;
            consumed = true;
        }
        last = now;
        const auto elapsed = now - started;
        const auto hold = (legacy ? 3 : 2) * second;
        if (elapsed + 2 * second < hold) return status = Status::three;
        if (elapsed + second < hold) return status = Status::two;
        if (elapsed < hold) return status = Status::one;
        // Never start later on a timer after release. Accommodate brief SD
        // reads while held but force a fresh gesture for a longer operation.
        if (elapsed >= hold + 2 * second) status = Status::retry;
        else status = next();
        if (status != Status::busy) wait_release = true;
        return status;
    }

    // Inspect each physical pad independently. Never join buttons from
    // different controllers, and preserve the original four-button shortcut.
    template<class Next>
    Status buttons(uint64_t now, bool focused, uint64_t handheld, uint64_t player,
                   uint64_t pair, uint64_t shoulders, Next next) {
        const auto complete = [=](uint64_t pad) { return pad == pair || pad == (pair | shoulders); };
        const unsigned device = complete(handheld) ? 1 : complete(player) ? 2 : 0;
        const bool four = (device == 1 ? handheld : player) == (pair | shoulders);
        return poll(now, focused, !((handheld | player) & pair), device, next, four);
    }
};
} // namespace coffee_return
