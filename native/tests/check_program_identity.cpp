// Use the runtime's hash and memoization with a synthetic guest memory window.
#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {
std::array<uint8_t, 4096> guest{};
unsigned reads = 0;
const uint8_t* ppc_ptr(uint32_t address) {
    assert(address == 0x10000);
    ++reads;
    return guest.data();
}
#include "program_identity.inc"
}

int main() {
    for (uint32_t size : {392u, 872u, 1488u, 2760u}) {
        for (uint32_t i = 0; i < size; ++i) guest[i] = uint8_t(i * 19u + 7);
        ProgramHash entry;
        const uint64_t original = hash_bytes(guest.data(), size);
        reads = 0;
        assert(program_hash_at(entry, 0x10000, size, 1) == original);
        // Same address and length, new program. Every byte must participate,
        // including words skipped by a 32-word sample.
        for (uint32_t i = 0; i < size; ++i) {
            guest[i] ^= 0x80;
            const uint64_t expected = hash_bytes(guest.data(), size);
            assert(expected != original);
            const uint64_t frame = i + 2;
            if (program_hash_at(entry, 0x10000, size, frame) != expected) {
                std::fprintf(stderr, "Stale program identity: size=%u byte=%u\n", size, i);
                return 1;
            }
            for (int draw = 0; draw < 4; ++draw)
                assert(program_hash_at(entry, 0x10000, size, frame) == expected);
            assert(reads == frame);
            guest[i] ^= 0x80;
        }
        assert(program_hash_at(entry, 0x10000, size, size + 2) == original);
    }
}
