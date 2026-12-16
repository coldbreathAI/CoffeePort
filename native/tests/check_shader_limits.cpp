// Build with -std=c++17 -I native/src. Optionally pass real UAM2 .dksh files.
#include "gfx/deko/shader_limits.h"

#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>

namespace {
using namespace gfxdk::shader_limits;
using Bytes = std::vector<uint8_t>;

void put(Bytes& b, std::size_t offset, uint32_t value) {
    for (unsigned i = 0; i != 4; ++i) b.at(offset + i) = uint8_t(value >> (i * 8));
}

Bytes module(bool vertex, uint32_t local) {
    Bytes b(512);
    put(b, 0, 0x48534b44);
    put(b, 4, 24);
    put(b, 8, 256);
    put(b, 12, 256);
    put(b, 16, 24);
    put(b, 20, 1);
    put(b, 24, vertex ? 0 : 1);
    put(b, 32, 24);
    put(b, 44, local * 32);
    put(b, 256, vertex ? 0x02020481u : 0x00025482u);
    put(b, 260, local);
    return b;
}

void test_limits() {
    static_assert(kQueueScratchBytes == 32 * 128 * 16);
    static_assert(kQueueScratchBytes * 48 * 12 == 36u << 20);
    assert(inspect(nullptr, 512).error);
    for (bool vertex : {false, true}) {
        for (uint32_t local : {0u, 64u, 192u, 1024u, kQueueScratchBytes / 32}) {
            auto b = module(vertex, local);
            const auto v = inspect(b.data(), b.size());
            assert(!v.error && v.vertex == vertex && v.scratch == local * 32);
            b.insert(b.begin(), 0);
            assert(!inspect(b.data() + 1, b.size() - 1).error);
        }
        auto b = module(vertex, kQueueScratchBytes / 32 + 16);
        const auto excess = inspect(b.data(), b.size());
        assert(excess.error && excess.scratch > kQueueScratchBytes);
        put(b, 44, 0);  // lowered DKSH requirement, unchanged GPU program
        assert(inspect(b.data(), b.size()).error);
        b = module(vertex, 0);
        for (std::size_t n = 0; n < b.size(); ++n) assert(inspect(b.data(), n).error);
        for (auto off : {0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 48, 256, 260, 264, 268}) {
            auto bad = b;
            put(bad, off, 0xffffffffu);
            assert(inspect(bad.data(), bad.size()).error);
        }
        put(b, 24, vertex ? 1 : 0);
        assert(inspect(b.data(), b.size()).error);
    }

    auto b = module(false, 0);
    b.resize(768);
    put(b, 12, 512);
    put(b, 36, 256);
    put(b, 40, 256);
    put(b, 48, 0x01010100);
    assert(!inspect(b.data(), b.size()).error);
    for (uint32_t length : {0u, 257u, 0xffffffffu}) {
        put(b, 40, length);
        assert(inspect(b.data(), b.size()).error);
    }
    put(b, 40, 1);
    for (uint32_t offset : {0u, 128u, 257u, 512u, 0xffffff00u}) {
        put(b, 36, offset);
        assert(inspect(b.data(), b.size()).error);
    }
}
}  // namespace

int main(int argc, char** argv) {
    test_limits();
    for (int i = 1; i < argc; ++i) {
        std::ifstream input(argv[i], std::ios::binary);
        if (!input) return 2;
        const Bytes b{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        const auto v = gfxdk::shader_limits::inspect(b.data(), b.size());
        if (v.error) {
            std::fprintf(stderr, "%s: %s (%u bytes per warp)\n", argv[i], v.error, v.scratch);
            return 1;
        }
        std::printf("%s: %s, %u bytes per warp\n", argv[i], v.vertex ? "vertex" : "fragment", v.scratch);
    }
    std::printf("Shader limit checks passed for synthetic cases and %d supplied modules\n", argc - 1);
}
