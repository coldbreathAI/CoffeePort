// Host regression for the Switch 2 vertex command path. Exercise the production
// binding helper with the SDK's public types and a bounded model of its writer.
#include "gfx/deko/vertex_commands.h"
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>

namespace {
constexpr uint32_t kIndexHeader = 0x200205f2u;
constexpr uint32_t kSlots = DK_MAX_VERTEX_BUFFERS;
static_assert(kSlots == 16);
}  // namespace

// Model two contiguous command chunks with the boundary at 'split'. The SDK
// callback in memory.cpp always adds at least 64 KiB. Only the first 100
// words of that refill can be needed in an individual test.
struct dk::detail::CmdBuf {
    std::array<uint32_t, 256> words{};
    uint32_t pos = 0, split = 0, end = 0;
    bool crossed = false;
    explicit CmdBuf(uint32_t left) : split(left), end(left) {}
    void reserve(uint32_t requested) {
        if (pos + requested >= end) {
            pos = split;
            end = words.size();
        }
    }
    void write(uint32_t data) {
        crossed |= pos >= end;
        words.at(pos++) = data;
    }
    void indices() {
        reserve(4);
        write(kIndexHeader);
        write(1);
        write(0x221000);
        write(0x800105f6u);
    }
};

// The pinned Ampere SDK reserves five words for each pair of commands.
// Each address and size needs one header, one high word and one low word.
extern "C" void dkCmdBufBindVtxBuffers(DkCmdBuf cmd, uint32_t first, const DkBufExtents* buffers, uint32_t n) {
    assert(first + n <= kSlots);
    cmd->reserve(5 * n);
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t slot = first + i;
        const DkGpuAddr addr = buffers[i].size ? buffers[i].addr : 0x1000;
        cmd->write(0x20020701u + 4 * slot);
        cmd->write(uint32_t(addr >> 32));
        cmd->write(uint32_t(addr));
        cmd->write(0x20020180u + 2 * slot);
        cmd->write(0);
        cmd->write(buffers[i].size);
    }
}

int main() {
    std::array<DkBufExtents, kSlots> buffers{};
    for (uint32_t i = 0; i < kSlots; ++i) {
        buffers[i].addr = 0x100050000ull + 256 * i;
        buffers[i].size = i == 7 ? 0u : (i + 1) * 32;
    }
    // Reproduce the observed signature: three slots with 16 words left. The next
    // header replaces the high word of VertexArraySize[2].
    dk::detail::CmdBuf legacy(16);
    dkCmdBufBindVtxBuffers(&legacy, 0, buffers.data(), 3);
    legacy.indices();
    assert(legacy.crossed);
    assert(legacy.words[15] == 0x20020184u);
    assert(legacy.words[16] == kIndexHeader);

    for (uint32_t first = 0; first < kSlots; ++first) {
        for (uint32_t n = 1; n <= kSlots - first; ++n) {
            // The GPU stream must be identical to one with abundant room.
            dk::detail::CmdBuf ref(120);
            dkCmdBufBindVtxBuffers(&ref, first, &buffers[first], n);
            ref.indices();
            for (uint32_t left = 0; left <= kSlots * 6 + 5; ++left) {
                dk::detail::CmdBuf actual(left);
                gfxdk::bind_vertex_run(&actual, first, &buffers[first], n);
                actual.indices();
                if (actual.crossed) {
                    std::fprintf(stderr, "Vertex command overrun: first=%u count=%u left=%u\n", first, n, left);
                    return 1;
                }
                // Skip unused space left at a chunk boundary.
                uint32_t pos = 0;
                for (uint32_t j = 0; j < ref.pos; ++j) {
                    if (pos < left && !actual.words[pos] && ref.words[j]) pos = left;
                    assert(actual.words.at(pos++) == ref.words[j]);
                }
                assert(actual.pos == pos);
            }
        }
    }
}
