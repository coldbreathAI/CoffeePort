#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace gfxdk::shader_safety {

// A cached translation is a performance hint. Check it before letting it
// name registers, size the upload, or index the 64 KiB dirty bitmap.
inline bool valid_block(int size, int count) {
    return size >= 0 && size <= 65536 && count >= 0 && count <= 256;
}
inline bool valid_register(uint32_t source, uint32_t destination) {
    return source < 256 * 16 && destination < 65536 && !((source | destination) & 15u);
}
inline bool valid_bank(uint32_t id, uint32_t offset, uint32_t banks) {
    return id < banks && offset == id * 28;
}
inline bool readable_vector(uint32_t base, uint32_t offset) {
    return base && uint64_t(base) + offset + 16 <= (uint64_t{1} << 32);
}

// A waiting draw must only pay for its own stages. Leave unrelated results
// queued for frame start, even if a large batch finished while we waited.
template<class Result>
void take_stages(std::vector<Result>& results, std::vector<Result>& done,
                 uint64_t wanted, const uint64_t* partner) {
    for (size_t i = 0; i < results.size();) {
        auto& current = results[i];
        if (current.hash == wanted || (partner && current.hash == *partner)) {
            done.push_back(std::move(current));
            if (i + 1 != results.size()) current = std::move(results.back());
            results.pop_back();
        } else ++i;
    }
}
} // namespace gfxdk::shader_safety
