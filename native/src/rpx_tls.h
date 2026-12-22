// Cafe's ELF TLS index is a pair of big-endian words, not a native
// thread pointer. Only the main RPX is translated. Index zero is reserved.
#pragma once
#include <cstdint>
#include <vector>

namespace cafe_tls {
constexpr uint32_t main_module = 1;
struct Template {
    uint32_t alignment = 16;
    std::vector<uint8_t> bytes;
};
// Published by load_rpx before starting guest threads. Each thread receives
// a distinct copy on its first access, including zero-initialized .tbss.
inline Template image;
void release(Cpu* cpu);
}
