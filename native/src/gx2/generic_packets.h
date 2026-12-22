// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstdint>

// Guest-authored shader packets use big-endian Latte PM4 (Decaf's
// gx2_displaylist.cpp and Cemu's LattePM4.h). The CPU recorder instead
// emits host-endian register writes. Both carry the same register values.
namespace gx2::packets {
struct Context {
    uint32_t first, count;
};
inline Context context(const uint32_t* words, uint32_t available) {
    if (available < 3) return {};
    const uint32_t h = __builtin_bswap32(words[0]);
    if ((h & 0xc000ffffu) != 0xc0006900u) return {};
    const uint32_t n = (h >> 16) & 0x3fff;
    const uint32_t offset = __builtin_bswap32(words[1]);
    // The SQ program binding packets fit in 64 registers. Do not silently
    // truncate a packet or write outside the context register file.
    if (!n || n > 64 || n > available - 2 || offset > 0x400 - n) return {};
    return {0xa000 + offset, n};
}
inline void decode(uint32_t* dst, const uint32_t* src, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) dst[i] = __builtin_bswap32(src[i]);
}
} // namespace gx2::packets
