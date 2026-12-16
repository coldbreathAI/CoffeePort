// Native image allocator test. No real GPU memory or console data is needed.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <unordered_map>
#include <vector>

// Never display an interactive CRT assertion dialog on a failing build.
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); std::exit(1); } } while (0)

namespace {
using DkMemBlock = void*;
constexpr uint32_t MiB = 1u << 20, DK_MEMBLOCK_ALIGNMENT = 4096, kFrames = 4;
constexpr int DkMemBlockFlags_GpuCached = 8, DkMemBlockFlags_Image = 32;
struct { uint64_t frame = 6348; } R;
struct { uint64_t imageChunks, imageBytes; } g_stats;
size_t unused, attempts, pressure, urgent;
bool failAllocation;
size_t heap_never_used_mib() { return unused; }
void* fake_allocate(size_t, size_t) {
    ++attempts;
    return failAllocation ? nullptr : &unused;
}
DkMemBlock make_block(uint32_t, uint32_t, const char*, void* storage) { return storage; }
bool image_heap_pressure(uint32_t, uint64_t minIdle = 0);
#define LOG(...) ((void)0)
#define aligned_alloc fake_allocate
#include "allocator.inc"
#undef aligned_alloc

// Model one batch of old textures that can be discarded. Reaching it
// indicates whether early growth took place or pressure had priority.
bool image_heap_pressure(uint32_t, uint64_t minIdle) {
    if (minIdle) ++urgent;
    else ++pressure;
    CHECK(pressure == 1 && !urgent);
    chunk_free(g_chunks.front(), 0, 8 * MiB);
    return true;
}
void reset(size_t n, size_t spare) {
    g_chunks.assign(n, Chunk{&unused, 64 * MiB, {}});
    unused = spare;
    attempts = pressure = urgent = 0;
    failAllocation = false;
}
}

int main(int argc, char**) {
    reset(3, 5793);
    if (argc > 1) {
        CHECK(image_alloc(343 * 1024, 256).chunk == 0);
        CHECK(pressure == 1 && !attempts && g_chunks.size() == 3);
        return 0;
    }
    // Recorded transition budget: 192 MiB heap, 9.9 MiB free, 5793 MiB
    // untouched. Simulate a burst of 42.875 MiB in texture-sized requests.
    constexpr uint32_t freeBytes = 10138 * 1024;
    chunk_free(g_chunks.back(), 64 * MiB - freeBytes, freeBytes);
    for (unsigned i = 0; i < 128; ++i) {
        const auto image = image_alloc(343 * 1024, 256);
        CHECK(image.chunk == 2 || image.chunk == 3);
    }
    CHECK(!pressure && attempts == 1 && g_chunks.size() == 4);
    reset(4, 2048 + 64);
    CHECK(image_alloc(4096, 4096).chunk == 4);
    CHECK(!pressure && attempts == 1 && g_chunks.size() == 5);
    for (size_t spare : {0, 2048 + 63}) {
        reset(3, spare);
        CHECK(image_alloc(4096, 4096).chunk == 0);
        CHECK(pressure == 1 && !attempts);
    }
    reset(5, 5793);
    CHECK(image_alloc(4096, 4096).chunk == 0);
    CHECK(pressure == 1 && !attempts);
    reset(4, 5793);
    g_chunks.front().size += 4096; // a previous oversized allocation
    CHECK(image_alloc(4096, 4096).chunk == 0);
    CHECK(pressure == 1 && !attempts);
    reset(3, 5793);
    failAllocation = true;
    CHECK(image_alloc(4096, 4096).chunk == 0);
    CHECK(pressure == 1 && attempts == 1);
}
