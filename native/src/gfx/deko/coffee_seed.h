#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace coffee_seed {
// A read-only WGS1 subset produced by CoffeePort. Keep packed bytes in the
// executable and only copy a small batch to the compiler when requested.
struct Source {
    uint64_t hash;
    uint32_t bytes, plain;
    const uint8_t* payload;
    bool vertex;
};

inline bool read(const uint8_t* data, size_t size, std::vector<Source>& output) {
    output.clear();
    if (!data || size < 4 || size > (16u << 20) || std::memcmp(data, "WGS1", 4)) return false;
    std::vector<Source> validated;
    for (size_t i = 4; i < size; ) {
        if (size - i < 18 || data[i] != 1 || data[i+1] > 1 || validated.size() >= 4096)
            return false;
        Source s{};
        s.vertex = data[i+1] == 1;
        std::memcpy(&s.hash, data+i+2, 8);
        std::memcpy(&s.bytes, data+i+10, 4);
        std::memcpy(&s.plain, data+i+14, 4);
        i += 18;
        if (!s.hash || !s.bytes || s.bytes > size-i || !s.plain || s.plain > (2u<<20))
            return false;
        s.payload = data+i;
        i += s.bytes;
        validated.push_back(s);
    }
    output.swap(validated);
    return true;
}
} // namespace coffee_seed
