// Linear GX2 index lists only. The guest and the current frame's write-only
// stream are disjoint. Never read back from uncached GPU memory.
#pragma once
#include <stdint.h>
#include <string.h>
#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace index_stream {
template<int Type>
inline void write(const uint8_t* __restrict src, void* __restrict output, uint32_t count,
                  uint32_t& minIndex, uint32_t& maxIndex) {
    static_assert(Type == 0 || Type == 1 || Type == 4 || Type == 9);
    constexpr bool narrow = Type == 0 || Type == 4;
    constexpr unsigned width = narrow ? 2 : 4;
    auto* dst = static_cast<uint8_t*>(output);
    uint32_t lo = ~0u, hi = 0;
    uint32_t i = 0;
#if defined(__aarch64__) && defined(__ARM_NEON)
    // Only whole vectors. The scalar tail also handles short lists without
    // touching a byte in the next allocation. Byte loads allow unaligned input.
    if constexpr (narrow) {
        if (count >= 8) {
            uint16x8_t mn = vdupq_n_u16(0xffff), mx = vdupq_n_u16(0);
            for (; i < (count & ~7u); i += 8) {
                uint8x16_t bytes = vld1q_u8(src + i * width);
                if constexpr (Type == 4) bytes = vrev16q_u8(bytes);
                vst1q_u8(dst + i * width, bytes);
                mn = vminq_u16(mn, vreinterpretq_u16_u8(bytes));
                mx = vmaxq_u16(mx, vreinterpretq_u16_u8(bytes));
            }
            lo = vminvq_u16(mn);
            hi = vmaxvq_u16(mx);
        }
    } else {
        if (count >= 4) {
            uint32x4_t mn = vdupq_n_u32(~0u), mx = vdupq_n_u32(0);
            for (; i < (count & ~3u); i += 4) {
                uint8x16_t bytes = vld1q_u8(src + i * width);
                if constexpr (Type == 9) bytes = vrev32q_u8(bytes);
                vst1q_u8(dst + i * width, bytes);
                mn = vminq_u32(mn, vreinterpretq_u32_u8(bytes));
                mx = vmaxq_u32(mx, vreinterpretq_u32_u8(bytes));
            }
            lo = vminvq_u32(mn);
            hi = vmaxvq_u32(mx);
        }
    }
#endif
    for (; i < count; ++i) {
        uint32_t v;
        if constexpr (narrow) {
            uint16_t x;
            memcpy(&x, src + i * width, width);
            if constexpr (Type == 4) x = __builtin_bswap16(x);
            memcpy(dst + i * width, &x, width);
            v = x;
        } else {
            memcpy(&v, src + i * width, width);
            if constexpr (Type == 9) v = __builtin_bswap32(v);
            memcpy(dst + i * width, &v, width);
        }
        lo = v < lo ? v : lo;
        hi = v > hi ? v : hi;
    }
    // Same sentinel as build_indices, including all-ones 32-bit lists.
    minIndex = lo == ~0u ? 0 : lo;
    maxIndex = hi;
}
}  // namespace index_stream
