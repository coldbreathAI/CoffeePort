// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

// Cafe passes addresses of three writable heap handles to the optional
// __preinit_user export before invoking the application's normal entry point.
// See WUT's wut_preinit.c. No title-specific addresses or names are needed.
namespace cafe_startup {
constexpr uint32_t export_type = 0x80000001u;
constexpr uint32_t max_export_size = 16u << 20;
constexpr uint32_t first_code = 0x02000000u;
constexpr bool function_exports(uint32_t type, uint32_t flags) {
    return type == export_type && (flags & 4u) != 0;
}

inline uint32_t word(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

// Parse the uncompressed RPL export directory only. Ignore unrelated symbols,
// including non-C++ identifiers. The high bit of a name offset denotes TLS.
inline bool inspect(const uint8_t* bytes, size_t size, uint32_t code_end,
                    uint32_t entry, uint32_t& result) {
    if (!bytes || size < 8 || size > max_export_size) return false;
    const uint32_t count = word(bytes);
    if (count > (size-8)/8) return false;
    const size_t names = 8 + size_t(count)*8;
    constexpr char key[] = "__preinit_user";
    uint32_t found = result;
    for (size_t i = 0; i < count; ++i) {
        const auto* symbol = bytes + 8 + 8*i;
        const uint32_t off = word(symbol+4);
        if (off & 0x80000000u) continue;
        if (off < names || off >= size) return false;
        if (sizeof(key) > size-off || std::memcmp(bytes+off, key, sizeof(key))) continue;
        const auto fn = word(symbol);
        if (found || (fn & 3) || fn < first_code || fn >= code_end || entry == fn) return false;
        found = fn;
    }
    result = found;
    return true;
}

struct Heaps {
    // Separate the base handles visible to the game from the runtime's
    // original default allocator. A title can install its own allocator.
    std::atomic<uint32_t> mem1{0}, foreground{0}, mem2{0};
    void publish(uint32_t one, uint32_t fg, uint32_t two) {
        if (one) mem1.store(one, std::memory_order_release);
        if (fg) foreground.store(fg, std::memory_order_release);
        if (two) mem2.store(two, std::memory_order_release);
    }
    uint32_t get(uint32_t arena) const {
        switch (arena) {
            case 0: return mem1.load(std::memory_order_acquire);
            case 1: return mem2.load(std::memory_order_acquire);
            case 8: return foreground.load(std::memory_order_acquire);
            default: return 0;
        }
    }
};
inline Heaps base;

template<class Allocate, class Write, class Call, class Read>
inline void run(uint32_t& pending, Allocate alloc, Write write, Call call, Read read) {
    if (!pending) return;
    const uint32_t fn = pending;
    pending = 0;
    const uint32_t p = alloc();
    write(p, base.get(0));
    write(p+4, base.get(8));
    write(p+8, base.get(1));
    call(fn, p, p+4, p+8);
    base.publish(read(p), read(p+4), read(p+8));
}
} // namespace cafe_startup
