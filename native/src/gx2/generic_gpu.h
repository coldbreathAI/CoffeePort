#pragma once
#ifdef NEXO_GENERIC
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace gx2::extra {
constexpr uint32_t max_inline = 1u << 20;
constexpr uint64_t marker = 1ull << 63;

struct Region {
    uint32_t sx, sy, dx, dy, width, height;
};
inline bool clip(Region& result, int32_t x, int32_t y, int32_t right, int32_t bottom,
                 int32_t dx, int32_t dy, uint32_t sw, uint32_t sh, uint32_t dw, uint32_t dh) {
    // All endpoints are signed guest values. Clip both sides simultaneously
    // in 64 bits, preserving the translation between the two rectangles.
    const int64_t ox = int64_t(dx) - x, oy = int64_t(dy) - y;
    const auto left = std::max<int64_t>({0, x, -ox});
    const auto top = std::max<int64_t>({0, y, -oy});
    const auto r = std::min<int64_t>({sw, right, int64_t(dw) - ox});
    const auto b = std::min<int64_t>({sh, bottom, int64_t(dh) - oy});
    if (r <= left || b <= top) return false;
    result = {uint32_t(left), uint32_t(top), uint32_t(left + ox), uint32_t(top + oy),
              uint32_t(r - left), uint32_t(b - top)};
    return true;
}
inline bool compare(uint32_t value, uint32_t mask, uint32_t op, uint32_t ref) {
    value &= mask;
    switch (op) {
    case 1: return value < ref;
    case 2: return value == ref;
    case 3: return value <= ref;
    case 4: return value > ref;
    case 5: return value != ref;
    case 6: return value >= ref;
    default: return true;
    }
}
// The GPU produces two little-endian 64-bit counters with a validity bit.
// Publish the end value last so a polling guest never sees a partial pair.
inline void publish(uint8_t* dst, uint64_t count) {
    auto* out = reinterpret_cast<uint64_t*>(dst);
    __atomic_store_n(out, marker | (count & ~marker), __ATOMIC_RELEASE);
}
inline void clear_query(uint8_t* data) {
    auto* out = reinterpret_cast<uint64_t*>(data);
    // Invalidate the end first. A reader must never combine an old end
    // counter with a begin from a newer use of this query buffer.
    for (int i = 7; i >= 0; --i) __atomic_store_n(out + i, uint64_t{0}, __ATOMIC_RELEASE);
}
inline bool samples(uint8_t* data, uint64_t& delta) {
    auto* input = reinterpret_cast<uint64_t*>(data);
    const auto last = __atomic_load_n(input + 1, __ATOMIC_ACQUIRE);
    const auto first = __atomic_load_n(input, __ATOMIC_ACQUIRE);
    if (!(last & first & marker) || __atomic_load_n(input + 1, __ATOMIC_ACQUIRE) != last) return false;
    delta = (last - first) & ~marker;
    return true;
}
// A stream-out report is two pairs, one at the beginning and one at
// the end. Count overflow only when all four words have been published.
// The final word is published last and invalidated first on reuse.
inline bool primitives(uint8_t* data, uint64_t& generated, uint64_t& written) {
    auto* words = reinterpret_cast<const uint64_t*>(data);
    const auto last_written = __atomic_load_n(words + 3, __ATOMIC_ACQUIRE);
    if (!(last_written & marker)) return false;
    const auto last_generated = __atomic_load_n(words + 2, __ATOMIC_ACQUIRE);
    const auto first_written = __atomic_load_n(words + 1, __ATOMIC_ACQUIRE);
    const auto first_generated = __atomic_load_n(words, __ATOMIC_ACQUIRE);
    if (!(first_generated & first_written & last_generated & marker) ||
        last_written != __atomic_load_n(words + 3, __ATOMIC_ACQUIRE)) return false;
    generated = (last_generated - first_generated) & ~marker;
    written = (last_written - first_written) & ~marker;
    return true;
}
// API reads differ from GPU reports: a game may ignore a result, read it
// twice, or poll guest memory directly before invoking the API.
struct QueryReads {
    std::atomic<uint64_t> visible{0}, zero{0}, deferred{0}, unresolved{0}, invalid{0};
};
inline QueryReads query_reads;
// Renderer-owned running total. Snapshot at query emission rather than
// retirement, as the guest may submit additional draws before waiting.
inline uint64_t software_primitives_written = 0;
inline bool read_samples(uint8_t* data, uint64_t& delta, bool retry) {
    if (!samples(data, delta)) {
        (retry ? query_reads.unresolved : query_reads.deferred).fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    (delta ? query_reads.visible : query_reads.zero).fetch_add(1, std::memory_order_relaxed);
    return true;
}
#ifdef __SWITCH__
void query_prepare(uint32_t ptr);
void query_mark(uint32_t ptr, uint32_t kind, bool end, bool prepared);
void query_collect(bool wait);
void query_poll_ready();
void copy_region(uint32_t src, uint32_t level, uint32_t slice, uint32_t dst, uint32_t dst_level,
                 uint32_t dst_slice, const Region& rect);
#endif
} // namespace gx2::extra
#endif
