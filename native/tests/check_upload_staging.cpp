// Use the renderer's real ring and overflow allocator. Device mappings and GPU progress are simulated.
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
constexpr uint32_t MiB = 1u << 20;
constexpr uint32_t DK_MEMBLOCK_ALIGNMENT = 4096;
constexpr uint32_t DkMemBlockFlags_CpuUncached = 1, DkMemBlockFlags_GpuCached = 2;
using DkGpuAddr = uint64_t;
constexpr DkGpuAddr DK_GPU_ADDR_INVALID = UINT64_MAX;
struct Block {
    uint8_t* cpu;
    DkGpuAddr gpu;
    uint32_t size;
};
using DkMemBlock = Block*;
struct DkMemBlockMaker { uint32_t size, flags; void* storage; };
struct {
    uint64_t frame = 0;
    int device = 0, queue = 0, cmd = 0;
    struct { uint64_t uploadNs = 0, uploads = 0, uploadBytes = 0; } perf;
} R;
uint64_t retired = 0;
bool frame_done(uint64_t f) { assert(f <= R.frame); return f <= retired; }
bool dkQueueIsInErrorState(int) { return false; }
struct Stage { explicit Stage(const char*) {} };
uint64_t now_ns() { return 0; }
[[noreturn]] void fatal(const char*, ...) { throw std::runtime_error("unexpected GPU wait"); }

unsigned creates = 0, destroyed = 0, flushes = 0;
std::vector<std::string> events;
template <typename... Args> void LOG(const char* fmt, Args... args) {
    char text[256];
    std::snprintf(text, sizeof text, fmt, args...);
    events.emplace_back(text);
}
void log_flush() { ++flushes; }
enum Failure { None, NoStorage, NoBlock, NoCpuAddress, NoGpuAddress } failure = None;
void* aligned_alloc(size_t alignment, size_t size) {
    assert(alignment == DK_MEMBLOCK_ALIGNMENT && size % alignment == 0 && size);
    return failure == NoStorage ? nullptr : std::malloc(size);
}
std::vector<DkMemBlock> mappings;
void dkMemBlockMakerDefaults(DkMemBlockMaker* m, int, uint32_t size) { *m = {size, 0, nullptr}; }
DkMemBlock dkMemBlockCreate(DkMemBlockMaker* m) {
    assert(m->flags == (DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached));
    if (failure == NoBlock) return nullptr;
    auto b = new Block{static_cast<uint8_t*>(m->storage), DkGpuAddr(++creates) << 32, m->size};
    mappings.push_back(b);
    return b;
}
void dkMemBlockDestroy(DkMemBlock b) {
    auto it = std::find(mappings.begin(), mappings.end(), b);
    assert(it != mappings.end());
    mappings.erase(it);
    ++destroyed;
    delete b;
}
void* dkMemBlockGetCpuAddr(DkMemBlock b) { return failure == NoCpuAddress ? nullptr : b->cpu; }
DkGpuAddr dkMemBlockGetGpuAddr(DkMemBlock b) { return failure == NoGpuAddress ? DK_GPU_ADDR_INVALID : b->gpu; }
uint8_t* mapped(DkGpuAddr gpu, uint32_t bytes) {
    assert(gpu % 256 == 0);
    for (auto b : mappings) {
        if (gpu < b->gpu || gpu - b->gpu >= b->size) continue;
        size_t offset = size_t(gpu - b->gpu);
        assert(bytes <= b->size - offset);
        return b->cpu + offset;
    }
    return nullptr;
}

#include "staging.inc"

struct Image { bool valid = true; };
struct Surface {
    Image img{};
    bool gpuWritten = false, dirty = true;
    uint64_t lastCheckedFrame = ~0ull, changedFrame = 0, contentHash = 0, sparseHash = 0;
    uint32_t addr = 1, dataSize = 100, mipAddr = 2, mips = 3;
    float scale = 1;
};
struct Layout {
    struct { uint32_t address; } levels[3]{};
    struct { uint32_t surfSize; } info[3] = {{100}, {50}, {20}};
} g_layout;
Layout& layout(Surface*) { return g_layout; }
struct ScopedTime { uint64_t ns; };
uint64_t sparse_hash(Surface*) { return 123; }
uint64_t fnv(const uint8_t*, size_t n) { return n; }
namespace mem { const uint8_t* ptr(uint32_t) { return nullptr; } }
int S = 0;
namespace guest_texture { bool reuse_invalidated(Surface&, int, uint64_t) { return false; } }
struct LevelGeom { uint32_t w, h, slices, bh; size_t rowBytes, bytes; };
constexpr uint32_t sizes[] = {1088, 272, 68};
LevelGeom level_geom(Surface*, uint32_t i) { return {sizes[i], 1, 1, 1, sizes[i], sizes[i]}; }
int failLevel = -1;
void decode_level(Surface*, uint32_t level, uint8_t* dest) {
    if (int(level) == failLevel) throw std::runtime_error("decode failure");
    std::memset(dest, int(level) + 1, sizes[level]);
}
int begun = 0, ended = 0, writes = 0;
void before_write(Surface*) {}
void rescale_surface(Surface*, float, bool) { assert(false); }
void upload_begin(Surface*) { ++begun; }
void upload_end() { ++ended; }
void depth_changed(Surface*) {}
void note_write(Surface*) { ++writes; }
struct DkImageView { uint32_t level; };
struct DkCopyBuf { DkGpuAddr gpu; uint32_t row, slice; };
struct DkImageRect { uint32_t x, y, z, w, h, slices; };
DkImageView transfer_view(Image&, uint32_t i) { return {i}; }
std::vector<DkGpuAddr> copies;
void dkCmdBufCopyBufferToImage(int, const DkCopyBuf* src, DkImageView* dst, const DkImageRect*, int) {
    auto bytes = sizes[dst->level];
    assert(src->row == bytes && src->slice == bytes);
    auto data = mapped(src->gpu, bytes);
    assert(data && data[0] == dst->level + 1 && data[bytes - 1] == data[0]);
    copies.push_back(src->gpu);
}

#include "upload.inc"

template <typename F> void must_fail(F test) {
    try { test(); } catch (const std::runtime_error&) { return; }
    assert(false);
}
void fill_ring() {
    auto a = staging_alloc(16 * MiB);
    auto b = staging_alloc(16 * MiB);
    assert(a.gpu == g_staging.base.gpu && b.gpu == a.gpu + 16 * MiB);
}

void burst() {
    R.frame = 6348;
    fill_ring();
    assert(creates == 1 && mappings.size() == 1);
    // Twenty small uploads from a level transition, then the same burst many more times.
    constexpr uint32_t kib[] = {32,64,4,256,128,32,8,4,4,4,4,4,4,4,4,4,16,32,8,4};
    struct Range { Staging st; uint32_t bytes; uint8_t tag; };
    std::vector<Range> ranges;
    for (unsigned repeat = 0; repeat < 64; ++repeat) {
        for (auto n : kib) {
            uint32_t bytes = n << 10;
            auto st = staging_alloc(bytes);
            assert(st.cpu == mapped(st.gpu, bytes));
            const uint8_t tag = uint8_t(ranges.size() % 251 + 1);
            st.cpu[0] = st.cpu[bytes - 1] = tag;
            ranges.push_back({st, bytes, tag});
        }
        if (repeat == 0) assert(creates == 2 && flushes == 2);
    }
    assert(g_spillFrame.slices == 1280 && g_spillFrame.pages == 5 && !g_spillFrame.reused);
    assert(creates == 6 && flushes == 6);
    assert(!g_stagingStats.waits);
    std::sort(ranges.begin(), ranges.end(), [](const Range& a, const Range& b) { return a.st.gpu < b.st.gpu; });
    DkGpuAddr end = 0;
    for (const auto& r : ranges) {
        assert(r.st.gpu >= end);
        end = r.st.gpu + r.bytes;
    }
    ++R.frame;
    staging_retire();
    assert(events.back().starts_with("[dk] upload pool: frame 6349, 1280 slices, "));
    assert(events.back().ends_with("5 pages, 0 reused"));
    // Old pages remain live despite advancing the CPU. A large request remains contiguous.
    auto huge = staging_alloc(17 * MiB + 1);
    assert(huge.cpu == mapped(huge.gpu, 17 * MiB + 1));
    assert(!destroyed && creates == 7);
    for (const auto& r : ranges) {
        assert(r.st.cpu == mapped(r.st.gpu, r.bytes));
        assert(r.st.cpu[0] == r.tag && r.st.cpu[r.bytes - 1] == r.tag);
    }
    retired = 6349;
    ++R.frame;
    staging_retire();
    assert(destroyed == 3 && g_spill.size() == 3 && mapped(huge.gpu, 1));
    fill_ring();
    staging_alloc(1024);
    assert(g_spillFrame.pages == 1 && g_spillFrame.reused == 1 && creates == 7);
    retired = ++R.frame;
    staging_retire();
    assert(!mapped(huge.gpu, 1) && g_spill.size() == 2);
    R.frame += 121;
    staging_retire();
    assert(g_spill.empty() && mappings.size() == 1);
}

void failures() {
    must_fail([] { staging_alloc(UINT32_MAX); });
    must_fail([] { staging_alloc(uint64_t{1} << 32); });
    assert(staging_size(0) == 256 && staging_size(257) == 512);
    fill_ring();
    Surface s;
    for (auto mode : {NoStorage, NoBlock, NoCpuAddress, NoGpuAddress}) {
        failure = mode;
        must_fail([&] { upload_surface(&s); });
        assert(g_spill.empty() && mappings.size() == 1 && copies.empty());
        assert(!s.dataSize && s.dirty && s.lastCheckedFrame != R.frame);
        assert(events.back().ends_with("allocation failed, 8192 KiB"));
    }
    failure = None;
    failLevel = 2;
    must_fail([&] { upload_surface(&s); });
    assert(!s.dataSize && s.dirty && s.lastCheckedFrame != R.frame);
    assert(!begun && !ended && !writes && copies.empty());
    failLevel = -1;
    upload_surface(&s);
    assert(s.dataSize && !s.dirty && s.lastCheckedFrame == R.frame && s.sparseHash == 123);
    assert(begun == 1 && ended == 1 && writes == 1 && copies.size() == 3);
    assert(copies[1] - copies[0] == 1280 && copies[2] - copies[1] == 512);
    upload_surface(&s);
    assert(copies.size() == 3 && g_spillFrame.slices == 2);
    // Lack of level zero must apply to the size, decode and copy passes.
    // The remaining levels retain their destination indices.
    Surface partial;
    partial.addr = 0;
    failLevel = 0;
    upload_surface(&partial);
    assert(partial.dataSize == 50 && !partial.dirty && copies.size() == 5);
    assert(copies[4] - copies[3] == 512);
    Surface absent;
    absent.addr = absent.mipAddr = 0;
    upload_surface(&absent);
    assert(absent.dirty && copies.size() == 5);
    failLevel = -1;
    retired = ++R.frame;
    R.frame += 121;
    staging_retire();
    assert(g_spill.empty() && g_stagingUsed.empty());
}
}  // namespace

int main() {
    burst();
    failures();
    g_staging.release();
    assert(mappings.empty() && creates == destroyed);
}
